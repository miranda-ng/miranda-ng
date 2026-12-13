// SPDX-License-Identifier: AGPL-3.0-only
// Copyright © 2026 Miranda NG team
// AI-assisted (Claude, Anthropic). Based on libthreema (Threema GmbH, AGPL-3.0-only).
//
// Running session as a multi-device device, like Threema Desktop 2.0:
//
// - WebSocket to the mediator (D2M), handshake via libthreema (`d2m`)
// - The chat server connection (CSP) is tunnelled through the mediator's `proxy` payloads (`csp`)
// - Incoming CSP messages are processed by libthreema (`csp_e2e::IncomingMessageTask`);
//   reflection and transactions are executed against the mediator here.
// - Messages reflected by other devices (`reflected`) are decrypted with the device group
//   reflect key and evaluated.
// - Outgoing 1:1 text messages: reflect OutgoingMessage -> send via CSP ->
//   reflect OutgoingMessageUpdate(sent) (same flow as Desktop's `OutgoingMessageTask`).
//
// Not implemented yet: groups, files/blobs, profile pictures, persistent nonces,
// sending read receipts, forward secrecy, Work/OnPrem.

use std::{
    collections::{HashMap, VecDeque},
    time::Duration,
};

use anyhow::{Context as _, anyhow, bail};
use data_encoding::BASE64;
use libthreema::{
    cli::FullIdentityConfig,
    common::{ClientInfo, FeatureMask, MessageFlags, MessageId, Nonce, ThreemaId, keys::PublicKey},
    csp::{
        CspProtocol, CspStateUpdate,
        payload::{
            EchoPayload, IncomingPayload as CspIncoming, MessageAck, MessageWithMetadataBox,
            OutgoingPayload as CspOutgoing,
        },
    },
    csp_e2e::{
        CspE2eProtocol, CspE2eProtocolContextInit, D2mRole, ReflectId,
        contacts::{
            create::{CreateContactsInstruction, CreateContactsResponse, CreateContactsTask},
            lookup::ContactsLookupResponse,
            update::{UpdateContactsInstruction, UpdateContactsResponse},
        },
        message::task::incoming::{IncomingMessageInstruction, IncomingMessageLoop, IncomingMessageResponse},
        reflect::{ReflectInstruction, ReflectPayload, ReflectResponse},
        transaction::{
            begin::{BeginTransactionInstruction, BeginTransactionReply, BeginTransactionResponse},
            commit::{CommitTransactionInstruction, CommitTransactionResponse},
        },
    },
    common::task::TaskLoop,
    d2m::{
        D2mProtocol, D2mStateUpdate,
        payload::{
            BeginTransaction as D2mBeginTransaction, IncomingPayload as D2mIncoming, OutgoingPayload as D2mOutgoing,
            Reflect as D2mReflect, ReflectFlags, Reflected, ReflectedAck,
        },
    },
    model::contact::Contact,
    protobuf::{self, common::CspE2eMessageType, d2d, d2d_sync::contact as pc},
};
use prost::Message as _;
use serde::Deserialize;
use tokio::sync::mpsc;

use crate::{
    blob::BlobClient,
    crypto,
    events::{Event, EventSink},
    file::{self, FILE_MESSAGE_TYPE, FileContext, FileJson, ReceivedFile},
    profile::{ContactInfo, Profile, SessionInit},
    providers::{Contacts, Conversations, MemoryNonceStorage, NoShortcuts, Settings, SharedStore, Store},
};

/// Time to wait for a server response before the connection is re-established.
const RESPONSE_TIMEOUT: Duration = Duration::from_secs(30);
/// Interval of the CSP echo requests (keepalive).
const ECHO_INTERVAL: Duration = Duration::from_secs(60);
/// Own reflect IDs start here so that they do not collide with libthreema's counter (from 0).
const OWN_REFLECT_ID_START: u32 = 0x8000_0000;

/// Commands from the plugin to the session.
pub enum Command {
    SendText { to: String, text: String, id: u64 },
    /// Upload a file and send it as file message (photo if it is an image).
    SendFile {
        to: String,
        path: std::path::PathBuf,
        caption: Option<String>,
        id: u64,
    },
    AddContact { identity: String },
    /// Internal: message body is ready (e.g. file uploaded), send it.
    SendPrepared {
        to: String,
        id: u64,
        message_type: CspE2eMessageType,
        body: Vec<u8>,
    },
    /// Internal: preparing a file message failed.
    FileFailed { to: String, id: u64, error: String },
}

impl Command {
    /// Rejects the command because there is no connection.
    fn reject(self, sink: EventSink) {
        match self {
            Command::SendText { to, id, .. } => sink.emit(&Event::MessageFailed {
                to,
                id: id.to_string(),
                error: "Not connected".to_owned(),
            }),
            Command::SendFile { to, id, .. } | Command::SendPrepared { to, id, .. } => sink.emit(&Event::FileFailed {
                to,
                id: id.to_string(),
                error: "Not connected".to_owned(),
            }),
            Command::FileFailed { to, id, error } => sink.emit(&Event::FileFailed {
                to,
                id: id.to_string(),
                error,
            }),
            Command::AddContact { identity } => sink.emit(&Event::Error {
                message: format!("Not connected, {identity} not added"),
            }),
        }
    }
}

/// Decrypted content of an incoming `message-with-metadata-box`.
#[derive(Debug)]
pub struct DecodedMessage {
    pub nonce: [u8; crypto::NONCE_LENGTH],
    pub created_at: u64,
    pub message_type: u8,
    pub body: Vec<u8>,
}

/// Decrypts an incoming `message-with-metadata-box` (layout see libthreema
/// `IncomingMessageWithMetadataBox`). Only used for message types libthreema cannot handle.
pub fn decode_incoming_message(
    bytes: &[u8],
    client_key: &[u8; 32],
    sender_public_key: &[u8; 32],
) -> anyhow::Result<DecodedMessage> {
    const HEADER_LENGTH: usize = 8 + 8 + 8 + 4 + 1 + 1 + 2 + 32;
    let header = bytes.get(..HEADER_LENGTH).context("Message too short")?;
    let legacy_created_at = u32::from_le_bytes(header[24..28].try_into().expect("4 bytes"));
    let metadata_length = usize::from(u16::from_le_bytes(header[30..32].try_into().expect("2 bytes")));
    let metadata_end = HEADER_LENGTH + metadata_length;
    let metadata_box = bytes.get(HEADER_LENGTH..metadata_end).context("Message too short")?;
    let nonce: [u8; crypto::NONCE_LENGTH] = bytes
        .get(metadata_end..metadata_end + crypto::NONCE_LENGTH)
        .context("Message too short")?
        .try_into()
        .expect("Nonce length");
    let message_box = &bytes[metadata_end + crypto::NONCE_LENGTH..];

    let shared_key = crypto::csp_e2e_shared_key(client_key, sender_public_key);
    let container = crypto::secretbox_open(&shared_key, &nonce, message_box).context("Decryption failed")?;
    let container = crypto::pkcs7_unpad(&container)?;
    let (&message_type, body) = container.split_first().context("Empty message container")?;

    let mut created_at = u64::from(legacy_created_at) * 1000;
    if metadata_length > 0 {
        let metadata = crypto::secretbox_open(&crypto::message_metadata_key(&shared_key), &nonce, metadata_box)
            .context("Metadata decryption failed")?;
        let metadata = protobuf::csp_e2e::MessageMetadata::decode(metadata.as_slice()).context("Invalid metadata")?;
        if metadata.created_at > 0 {
            created_at = metadata.created_at;
        }
    }
    Ok(DecodedMessage {
        nonce,
        created_at,
        message_type,
        body: body.to_vec(),
    })
}

enum Incoming {
    D2m(D2mIncoming),
    Csp(CspIncoming),
}

fn utc_now_ms() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|duration| u64::try_from(duration.as_millis()).unwrap_or(u64::MAX))
        .unwrap_or(0)
}

// ------------------------------------------------------------------------------------------------
// Connection (D2M + tunnelled CSP)
// ------------------------------------------------------------------------------------------------

struct Connection {
    ws: crate::ws::Ws,
    d2m: D2mProtocol,
    csp: CspProtocol,
    csp_authenticated: bool,
    /// Received payloads that have not yet been processed (order is preserved).
    deferred: VecDeque<Incoming>,
    /// Envelopes of `reflected` payloads, extracted by ourselves (see [`peek_reflected_envelope`]).
    reflected_envelopes: HashMap<u32, Vec<u8>>,
}

impl Connection {
    async fn open(
        config: &FullIdentityConfig,
        server_group: &str,
        device_label: Option<String>,
    ) -> anyhow::Result<Self> {
        let mut context = config.d2m_context().context("No D2M context")?;
        context.device_label = device_label;
        context.client_info = ClientInfo::Libthreema;

        let (mut d2m, url) = D2mProtocol::new(context);
        let template = config
            .minimal
            .common
            .config
            .multi_device
            .as_ref()
            .map(|multi_device| multi_device.mediator_server_url.as_str());
        let url = crate::mediator::fix_mediator_url(&url, server_group, template)?;
        let mut ws = crate::ws::Ws::connect(&url).await.context("Mediator not reachable")?;

        // D2M handshake. Payloads that arrive right after `server-info` in the same batch of
        // datagrams (e.g. reflected messages) are kept for later.
        let mut early = VecDeque::new();
        let mut reflected_envelopes = HashMap::new();
        let mut handshake_done = false;
        while !handshake_done {
            let datagram = tokio::time::timeout(RESPONSE_TIMEOUT, ws.receive())
                .await
                .context("Timeout during D2M handshake")??;
            peek_reflected_envelope(&datagram, &mut reflected_envelopes);
            d2m.add_datagrams(vec![datagram])?;
            while let Some(instruction) = d2m.poll()? {
                if let Some(datagram) = instruction.outgoing_datagram {
                    ws.send(datagram.0).await?;
                }
                if let Some(D2mStateUpdate::PostHandshake(server_info)) = instruction.state_update {
                    tracing::info!(?server_info, "D2M handshake completed");
                    handshake_done = true;
                }
                match instruction.incoming_payload {
                    Some(D2mIncoming::Proxy(_)) => bail!("CSP data before the CSP handshake"),
                    Some(payload) if handshake_done => early.push_back(Incoming::D2m(payload)),
                    Some(_) => bail!("Unexpected payload during D2M handshake"),
                    None => {},
                }
            }
        }

        // Start the CSP handshake through the proxy
        let (csp, client_hello) = CspProtocol::new(
            config
                .csp_context_init()
                .try_into()
                .map_err(|error| anyhow!("Invalid CSP context: {error:?}"))?,
        );
        let mut connection = Self {
            ws,
            d2m,
            csp,
            csp_authenticated: false,
            deferred: early,
            reflected_envelopes,
        };
        connection.send_d2m(D2mOutgoing::Proxy(client_hello.0)).await?;
        Ok(connection)
    }

    async fn send_d2m(&mut self, payload: D2mOutgoing) -> anyhow::Result<()> {
        let instruction = self.d2m.create_payload(payload)?;
        if let Some(datagram) = instruction.outgoing_datagram {
            self.ws.send(datagram.0).await?;
        }
        Ok(())
    }

    async fn send_csp(&mut self, payload: &CspOutgoing) -> anyhow::Result<()> {
        let instruction = self.csp.create_payload(payload)?;
        if let Some(frame) = instruction.outgoing_frame {
            self.send_d2m(D2mOutgoing::Proxy(frame.0)).await?;
        }
        Ok(())
    }

    /// Fully processes a received datagram (not cancel-safe, so never call it in a
    /// `select!` branch).
    async fn process_datagram(&mut self, datagram: Vec<u8>) -> anyhow::Result<()> {
        peek_reflected_envelope(&datagram, &mut self.reflected_envelopes);
        self.d2m.add_datagrams(vec![datagram])?;
        while let Some(instruction) = self.d2m.poll()? {
            if let Some(datagram) = instruction.outgoing_datagram {
                self.ws.send(datagram.0).await?;
            }
            match instruction.incoming_payload {
                Some(D2mIncoming::Proxy(bytes)) => self.process_csp_bytes(&bytes).await?,
                Some(payload) => self.deferred.push_back(Incoming::D2m(payload)),
                None => {},
            }
        }
        Ok(())
    }

    async fn process_csp_bytes(&mut self, bytes: &[u8]) -> anyhow::Result<()> {
        self.csp.add_chunks(&[bytes])?;
        while let Some(instruction) = self.csp.poll()? {
            if let Some(frame) = instruction.outgoing_frame {
                self.send_d2m(D2mOutgoing::Proxy(frame.0)).await?;
            }
            if let Some(CspStateUpdate::PostHandshake(login_ack)) = instruction.state_update {
                tracing::info!(?login_ack, "CSP login successful");
                self.csp_authenticated = true;
            }
            if let Some(payload) = instruction.incoming_payload {
                self.deferred.push_back(Incoming::Csp(payload));
            }
        }
        Ok(())
    }

    async fn pump(&mut self) -> anyhow::Result<()> {
        let datagram = self.ws.receive().await?;
        self.process_datagram(datagram).await
    }

    /// Selectively waits for a matching payload; others remain in the queue.
    async fn wait_for(&mut self, what: &str, predicate: impl Fn(&Incoming) -> bool) -> anyhow::Result<Incoming> {
        let deadline = tokio::time::Instant::now() + RESPONSE_TIMEOUT;
        let mut index = 0;
        loop {
            while index < self.deferred.len() {
                if predicate(&self.deferred[index]) {
                    return Ok(self.deferred.remove(index).expect("Index checked"));
                }
                index += 1;
            }
            tokio::time::timeout_at(deadline, self.pump())
                .await
                .with_context(|| format!("Timeout while waiting for {what}"))??;
        }
    }

    async fn wait_until_authenticated(&mut self) -> anyhow::Result<()> {
        let deadline = tokio::time::Instant::now() + RESPONSE_TIMEOUT;
        while !self.csp_authenticated {
            tokio::time::timeout_at(deadline, self.pump())
                .await
                .context("Timeout during CSP login")??;
        }
        Ok(())
    }

    // --- Reflection and transactions (execute instructions from libthreema) ---------------------

    async fn send_reflects(&mut self, payloads: Vec<ReflectPayload>) -> anyhow::Result<Vec<u32>> {
        let mut awaited = Vec::new();
        for payload in payloads {
            let ephemeral = payload.flags.ephemeral;
            if !ephemeral {
                awaited.push(payload.id.0);
            }
            self.send_d2m(D2mOutgoing::Reflect(D2mReflect {
                flags: ReflectFlags(if ephemeral { ReflectFlags::EPHEMERAL_MARKER } else { 0 }),
                reflect_id: payload.id.0,
                envelope: payload.envelope,
            }))
            .await?;
        }
        Ok(awaited)
    }

    async fn await_reflect_acks(&mut self, mut pending: Vec<u32>) -> anyhow::Result<Vec<ReflectId>> {
        let mut acknowledged = Vec::new();
        while !pending.is_empty() {
            let ids = pending.clone();
            let Incoming::D2m(D2mIncoming::ReflectAck(ack)) = self
                .wait_for("reflect-ack", |incoming| {
                    matches!(incoming, Incoming::D2m(D2mIncoming::ReflectAck(ack)) if ids.contains(&ack.reflect_id))
                })
                .await?
            else {
                unreachable!("Predicate guarantees ReflectAck");
            };
            pending.retain(|id| *id != ack.reflect_id);
            acknowledged.push(ReflectId(ack.reflect_id));
        }
        Ok(acknowledged)
    }

    async fn reflect(&mut self, instruction: ReflectInstruction) -> anyhow::Result<ReflectResponse> {
        let pending = self.send_reflects(instruction.reflect_messages).await?;
        Ok(ReflectResponse {
            acknowledged_reflect_ids: self.await_reflect_acks(pending).await?,
        })
    }

    async fn begin_transaction(
        &mut self,
        instruction: BeginTransactionInstruction,
    ) -> anyhow::Result<Option<BeginTransactionResponse>> {
        match instruction {
            BeginTransactionInstruction::TransactionRejected => {
                let _ = self
                    .wait_for("transaction-ended", |incoming| {
                        matches!(incoming, Incoming::D2m(D2mIncoming::TransactionEnded(_)))
                    })
                    .await?;
                Ok(None)
            },
            BeginTransactionInstruction::BeginTransaction { message } => {
                self.send_d2m(D2mOutgoing::BeginTransaction(D2mBeginTransaction {
                    encrypted_scope: message.encrypted_scope,
                    ttl: (message.ttl != 0).then(|| Duration::from_secs(u64::from(message.ttl))),
                }))
                .await?;
                let reply = match self
                    .wait_for("begin-transaction-ack", |incoming| {
                        matches!(
                            incoming,
                            Incoming::D2m(D2mIncoming::BeginTransactionAck | D2mIncoming::TransactionRejected(_))
                        )
                    })
                    .await?
                {
                    Incoming::D2m(D2mIncoming::TransactionRejected(rejected)) => {
                        BeginTransactionReply::TransactionRejected(protobuf::d2m::TransactionRejected {
                            device_id: rejected.device_id.0,
                            encrypted_scope: rejected.encrypted_scope,
                        })
                    },
                    _ => BeginTransactionReply::BeginTransactionAck(protobuf::d2m::BeginTransactionAck {}),
                };
                Ok(Some(BeginTransactionResponse::BeginTransactionReply(reply)))
            },
            BeginTransactionInstruction::AbortTransaction { .. } => {
                self.send_d2m(D2mOutgoing::CommitTransaction).await?;
                let _ = self
                    .wait_for("commit-transaction-ack", |incoming| {
                        matches!(incoming, Incoming::D2m(D2mIncoming::CommitTransactionAck))
                    })
                    .await?;
                Ok(Some(BeginTransactionResponse::AbortTransactionResponse(
                    protobuf::d2m::CommitTransactionAck {},
                )))
            },
        }
    }

    async fn reflect_and_commit(
        &mut self,
        instruction: CommitTransactionInstruction,
    ) -> anyhow::Result<CommitTransactionResponse> {
        let pending = self.send_reflects(instruction.reflect_messages).await?;
        self.send_d2m(D2mOutgoing::CommitTransaction).await?;
        let acknowledged = self.await_reflect_acks(pending).await?;
        let _ = self
            .wait_for("commit-transaction-ack", |incoming| {
                matches!(incoming, Incoming::D2m(D2mIncoming::CommitTransactionAck))
            })
            .await?;
        Ok(CommitTransactionResponse {
            acknowledged_reflect_ids: acknowledged,
            commit_transaction_ack: protobuf::d2m::CommitTransactionAck {},
        })
    }
}

// ------------------------------------------------------------------------------------------------
// Session
// ------------------------------------------------------------------------------------------------

struct ConnectionState {
    conn: Connection,
    e2e: CspE2eProtocol,
    leader: bool,
    unblocked: bool,
    announced: bool,
}

struct Session {
    sink: EventSink,
    store: SharedStore,
    csp_nonces: MemoryNonceStorage,
    d2d_nonces: MemoryNonceStorage,
    http: reqwest::Client,
    config: FullIdentityConfig,
    profile: Profile,
    device_label: Option<String>,
    own_identity: ThreemaId,
    client_key: [u8; 32],
    reflect_key: [u8; 32],
    next_reflect_id: u32,
    files: FileContext,
    /// Commands from background tasks (e.g. finished uploads).
    internal_tx: mpsc::UnboundedSender<Command>,
    internal_rx: mpsc::UnboundedReceiver<Command>,
}

#[derive(Deserialize)]
struct DirectoryIdentity {
    identity: String,
    #[serde(rename = "publicKey")]
    public_key: String,
    #[serde(rename = "featureMask", default)]
    feature_mask: u64,
    #[serde(rename = "type", default)]
    identity_type: u8,
}

#[derive(Deserialize)]
struct DirectoryIdentities {
    identities: Vec<DirectoryIdentity>,
}

impl Session {
    fn new(init: SessionInit, sink: EventSink) -> anyhow::Result<Self> {
        let profile = init.profile;
        let config = profile.to_config()?;
        let own_identity = profile.user_identity()?;
        let client_key = profile.client_key_bytes()?;
        let device_group_key = profile.device_group_key_bytes()?;
        let reflect_key = crypto::device_group_reflect_key(&device_group_key);
        let http = libthreema::https::cli::https_client_builder().build()?;
        let files = FileContext {
            blob: BlobClient::new(http.clone(), &config.minimal.common.config, &device_group_key, profile.d2m_device_id)?,
            sink,
            download_dir: init
                .download_dir
                .filter(|dir| !dir.is_empty())
                .map_or_else(|| std::env::temp_dir().join("threema-bridge"), std::path::PathBuf::from),
        };
        let (internal_tx, internal_rx) = mpsc::unbounded_channel();

        let mut contacts = std::collections::HashMap::new();
        for info in &init.contacts {
            match info.to_contact() {
                Ok(contact) if contact.identity != own_identity => {
                    let _ = contacts.insert(contact.identity, contact);
                },
                Ok(_) => {},
                Err(error) => sink.log("warn", format!("Contact {} skipped: {error:#}", info.identity)),
            }
        }
        let blocked = init
            .blocked
            .iter()
            .filter_map(|identity| ThreemaId::try_from(identity.as_str()).ok())
            .collect();

        let store = std::rc::Rc::new(std::cell::RefCell::new(Store {
            user_identity: own_identity,
            contacts,
            blocked,
            seen_messages: std::collections::HashSet::new(),
            sink,
        }));

        Ok(Self {
            sink,
            store,
            csp_nonces: MemoryNonceStorage::default(),
            d2d_nonces: MemoryNonceStorage::default(),
            http,
            config,
            profile,
            device_label: init.device_label,
            own_identity,
            client_key,
            reflect_key,
            next_reflect_id: OWN_REFLECT_ID_START,
            files,
            internal_tx,
            internal_rx,
        })
    }

    fn new_e2e_protocol(&self) -> CspE2eProtocol {
        CspE2eProtocol::new(CspE2eProtocolContextInit {
            client_info: ClientInfo::Libthreema,
            config: std::sync::Arc::clone(&self.config.minimal.common.config),
            csp_e2e: self
                .config
                .csp_e2e_context_init(Box::new(std::cell::RefCell::new(self.csp_nonces.clone()))),
            d2x: self
                .config
                .d2x_context_init(Box::new(std::cell::RefCell::new(self.d2d_nonces.clone()))),
            shortcut: Box::new(NoShortcuts),
            settings: Box::new(std::cell::RefCell::new(Settings)),
            contacts: Box::new(std::cell::RefCell::new(Contacts(self.store.clone()))),
            conversations: Box::new(std::cell::RefCell::new(Conversations(self.store.clone()))),
        })
    }

    async fn connect(&mut self) -> anyhow::Result<ConnectionState> {
        // The configuration maps `registered` to the expected device slot state.
        self.config = self.profile.to_config()?;
        let conn = Connection::open(&self.config, &self.profile.server_group, self.device_label.clone()).await?;
        if !self.profile.registered {
            self.profile.registered = true;
            self.sink.emit(&Event::ProfileUpdate {
                profile: Box::new(self.profile.clone()),
            });
        }
        Ok(ConnectionState {
            conn,
            e2e: self.new_e2e_protocol(),
            leader: false,
            unblocked: false,
            announced: false,
        })
    }

    /// Main loop of a connection. Only returns on error (-> reconnect) or when the command channel
    /// is closed.
    async fn run_connection(
        &mut self,
        state: &mut ConnectionState,
        commands: &mut mpsc::UnboundedReceiver<Command>,
    ) -> anyhow::Result<()> {
        let mut echo = tokio::time::interval(ECHO_INTERVAL);
        echo.tick().await;
        loop {
            self.after_progress(state).await?;

            if let Some(incoming) = state.conn.deferred.pop_front() {
                self.handle_incoming(state, incoming).await?;
                continue;
            }

            tokio::select! {
                datagram = state.conn.ws.receive() => {
                    state.conn.process_datagram(datagram?).await?;
                },
                command = commands.recv() => {
                    let Some(command) = command else { return Ok(()) };
                    self.handle_command(state, command).await?;
                },
                Some(command) = self.internal_rx.recv() => {
                    self.handle_command(state, command).await?;
                },
                _ = echo.tick() => {
                    if state.conn.csp_authenticated {
                        state.conn.send_csp(&CspOutgoing::EchoRequest(EchoPayload(Vec::new()))).await?;
                    }
                },
            }
        }
    }

    /// State transitions after each processing step.
    async fn after_progress(&mut self, state: &mut ConnectionState) -> anyhow::Result<()> {
        if state.conn.csp_authenticated && !state.announced {
            state.announced = true;
            self.sink.emit(&Event::State {
                state: "connected",
                reason: None,
            });
        }
        // Like Desktop: only unblock messages once CSP is authenticated AND we are the leader.
        if state.conn.csp_authenticated && state.leader && !state.unblocked {
            state.unblocked = true;
            state.conn.send_csp(&CspOutgoing::UnblockIncomingMessages).await?;
            self.sink.log("info", "Leader: incoming messages unblocked");
        }
        Ok(())
    }

    async fn handle_incoming(&mut self, state: &mut ConnectionState, incoming: Incoming) -> anyhow::Result<()> {
        match incoming {
            Incoming::Csp(CspIncoming::MessageWithMetadataBox(message)) => {
                if let Some(message) = self.try_handle_file_message(state, message).await? {
                    self.run_incoming_message(state, message).await?;
                }
            },
            Incoming::Csp(CspIncoming::MessageAck(ack)) => {
                tracing::debug!(?ack, "Unmatched message-ack");
            },
            Incoming::Csp(CspIncoming::ServerAlert(alert)) => {
                self.sink.log("warn", format!("Server alert: {alert:?}"));
            },
            Incoming::Csp(CspIncoming::CloseError(error)) => {
                let _ = error;
                bail!("Chat server closed the connection with an error");
            },
            Incoming::Csp(other) => {
                tracing::trace!(?other, "CSP payload ignored");
            },
            Incoming::D2m(D2mIncoming::Reflected(reflected)) => {
                self.handle_reflected(state, reflected).await?;
            },
            Incoming::D2m(D2mIncoming::ReflectionQueueDry) => {
                self.sink.log("info", "Reflection queue drained");
            },
            Incoming::D2m(D2mIncoming::RolePromotedToLeader) => {
                state.leader = true;
                state
                    .e2e
                    .update_d2m_state(D2mRole::Leader)
                    .map_err(|error| anyhow!("{error:?}"))?;
                self.sink.emit(&Event::State {
                    state: "leader",
                    reason: None,
                });
            },
            Incoming::D2m(other) => {
                tracing::trace!(?other, "D2M payload ignored");
            },
        }
        Ok(())
    }

    async fn handle_command(&mut self, state: &mut ConnectionState, command: Command) -> anyhow::Result<()> {
        match command {
            Command::SendText { to, text, id } => {
                match self
                    .send_message(state, &to, CspE2eMessageType::Text, text.into_bytes(), id)
                    .await
                {
                    Ok(()) => self.sink.emit(&Event::MessageSent {
                        to,
                        id: id.to_string(),
                    }),
                    Err(error) => {
                        self.sink.emit(&Event::MessageFailed {
                            to,
                            id: id.to_string(),
                            error: format!("{error:#}"),
                        });
                        // An error in the middle of the flow may corrupt the protocol state -> reconnect.
                        return Err(error);
                    },
                }
            },
            Command::SendFile { to, path, caption, id } => {
                // Encrypt and upload in the background, then continue with `SendPrepared`
                let context = self.files.clone();
                let internal = self.internal_tx.clone();
                drop(tokio::spawn(async move {
                    let command = match file::prepare_upload(&context, path, caption).await {
                        Ok(body) => Command::SendPrepared {
                            to,
                            id,
                            message_type: CspE2eMessageType::File,
                            body,
                        },
                        Err(error) => Command::FileFailed {
                            to,
                            id,
                            error: format!("{error:#}"),
                        },
                    };
                    let _ = internal.send(command);
                }));
            },
            Command::SendPrepared {
                to,
                id,
                message_type,
                body,
            } => match self.send_message(state, &to, message_type, body, id).await {
                Ok(()) => self.sink.emit(&Event::FileSent {
                    to,
                    id: id.to_string(),
                }),
                Err(error) => {
                    self.sink.emit(&Event::FileFailed {
                        to,
                        id: id.to_string(),
                        error: format!("{error:#}"),
                    });
                    return Err(error);
                },
            },
            Command::FileFailed { to, id, error } => {
                self.sink.emit(&Event::FileFailed {
                    to,
                    id: id.to_string(),
                    error,
                });
            },
            Command::AddContact { identity } => {
                let result = match ThreemaId::try_from(identity.as_str()) {
                    Ok(identity) => self.ensure_contact(state, identity).await.map(|_| ()),
                    Err(error) => Err(anyhow!("Invalid Threema ID: {error}")),
                };
                if let Err(error) = result {
                    self.sink.emit(&Event::Error {
                        message: format!("Contact {identity} could not be added: {error:#}"),
                    });
                }
            },
        }
        Ok(())
    }

    // --- Incoming messages from the chat server (leader only) ----------------------------------

    /// libthreema discards (and acknowledges) message types it does not know, which would lose
    /// file messages. They are therefore decrypted and handled here; everything else is
    /// returned to be processed by libthreema.
    async fn try_handle_file_message(
        &mut self,
        state: &mut ConnectionState,
        message: MessageWithMetadataBox,
    ) -> anyhow::Result<Option<MessageWithMetadataBox>> {
        let sender = message.sender_identity;
        let known = {
            let store = self.store.borrow();
            if store.blocked.contains(&sender) || store.seen_messages.contains(&(sender, message.id)) {
                // libthreema takes care of blocked senders and duplicates
                return Ok(Some(message));
            }
            store.contacts.get(&sender).map(|contact| *contact.public_key.0.as_bytes())
        };
        let public_key = match known {
            Some(public_key) => public_key,
            None => {
                // Only look up unknown senders if it is a file message (peek without the key is
                // not possible), so try the directory and let libthreema handle failures.
                match self.lookup_directory(sender).await {
                    Ok(contact) => *contact.public_key.0.as_bytes(),
                    Err(_) => return Ok(Some(message)),
                }
            },
        };
        let decoded = match decode_incoming_message(&message.bytes, &self.client_key, &public_key) {
            Ok(decoded) if decoded.message_type == FILE_MESSAGE_TYPE => decoded,
            _ => return Ok(Some(message)),
        };
        if self.csp_nonces.0.borrow().contains(&Nonce(decoded.nonce)) {
            // Replayed nonce: libthreema discards it
            return Ok(Some(message));
        }
        let json = match FileJson::parse(&decoded.body) {
            Ok(json) => json,
            Err(error) => {
                self.sink.log("warn", format!("Invalid file message from {sender}: {error:#}"));
                return Ok(Some(message));
            },
        };
        if known.is_none() {
            // Create the contact (reflected as ContactSync) before storing its message
            let _ = self.ensure_contact(state, sender).await?;
        }

        // 1. Reflect to the other devices, 2. acknowledge at the chat server (like Desktop)
        let _ = self.csp_nonces.0.borrow_mut().insert(Nonce(decoded.nonce));
        let _ = self.store.borrow_mut().seen_messages.insert((sender, message.id));
        self.reflect_own(
            &mut state.conn,
            d2d::envelope::Content::IncomingMessage(d2d::IncomingMessage {
                sender_identity: sender.to_string(),
                message_id: message.id.0,
                created_at: decoded.created_at,
                r#type: CspE2eMessageType::File as i32,
                body: decoded.body,
                nonce: decoded.nonce.to_vec(),
            }),
        )
        .await?;
        if message.flags.0 & MessageFlags::NO_SERVER_ACKNOWLEDGEMENT == 0 {
            state
                .conn
                .send_csp(&CspOutgoing::MessageAck(MessageAck {
                    sender_identity: sender,
                    id: message.id,
                }))
                .await?;
        }
        self.sink.log("info", format!("File message {:016x} received", message.id.0));

        self.spawn_download(ReceivedFile {
            direction: "in",
            peer: sender.to_string(),
            id: message.id.0,
            created_at: decoded.created_at,
            json,
        });
        Ok(None)
    }

    fn spawn_download(&self, file: ReceivedFile) {
        drop(tokio::spawn(file::download(self.files.clone(), file)));
    }

    async fn run_incoming_message(
        &mut self,
        state: &mut ConnectionState,
        message: MessageWithMetadataBox,
    ) -> anyhow::Result<()> {
        let mut task = state.e2e.handle_incoming_message(message);
        loop {
            let step = match task.poll(state.e2e.context()) {
                Ok(step) => step,
                Err(error) => {
                    // The message remains unacknowledged and will be redelivered by the server.
                    self.sink.log("error", format!("Incoming message could not be processed: {error:?}"));
                    return Ok(());
                },
            };
            let response = match step {
                IncomingMessageLoop::Done(result) => {
                    if let Some(ack) = result.outgoing_message_ack {
                        state.conn.send_csp(&CspOutgoing::MessageAck(ack)).await?;
                    }
                    return Ok(());
                },
                IncomingMessageLoop::Instruction(IncomingMessageInstruction::FetchSender(instruction)) => {
                    let directory_result = instruction.directory_request.send(&self.http).await;
                    let work_directory_result = match instruction.work_directory_request {
                        Some(request) => Some(request.send(&self.http).await),
                        None => None,
                    };
                    Some(IncomingMessageResponse::FetchSender(ContactsLookupResponse {
                        directory_result,
                        work_directory_result,
                    }))
                },
                IncomingMessageLoop::Instruction(IncomingMessageInstruction::CreateContact(instruction)) => {
                    match instruction {
                        CreateContactsInstruction::BeginTransaction(instruction) => state
                            .conn
                            .begin_transaction(instruction)
                            .await?
                            .map(|response| {
                                IncomingMessageResponse::CreateContact(CreateContactsResponse::BeginTransactionResponse(
                                    response,
                                ))
                            }),
                        CreateContactsInstruction::ReflectAndCommitTransaction(instruction) => {
                            Some(IncomingMessageResponse::CreateContact(
                                CreateContactsResponse::CommitTransactionResponse(
                                    state.conn.reflect_and_commit(instruction).await?,
                                ),
                            ))
                        },
                    }
                },
                IncomingMessageLoop::Instruction(IncomingMessageInstruction::UpdateContact(instruction)) => {
                    match instruction {
                        UpdateContactsInstruction::BeginTransaction(instruction) => state
                            .conn
                            .begin_transaction(instruction)
                            .await?
                            .map(|response| {
                                IncomingMessageResponse::UpdateContact(UpdateContactsResponse::BeginTransactionResponse(
                                    response,
                                ))
                            }),
                        UpdateContactsInstruction::ReflectAndCommitTransaction(instruction) => {
                            Some(IncomingMessageResponse::UpdateContact(
                                UpdateContactsResponse::CommitTransactionResponse(
                                    state.conn.reflect_and_commit(instruction).await?,
                                ),
                            ))
                        },
                    }
                },
                IncomingMessageLoop::Instruction(IncomingMessageInstruction::ReflectMessage(instruction)) => Some(
                    IncomingMessageResponse::ReflectMessage(state.conn.reflect(instruction).await?),
                ),
            };
            if let Some(response) = response {
                task.response(response).map_err(|error| anyhow!("{error:?}"))?;
            }
        }
    }

    // --- Data reflected by other devices ---------------------------------------------------------

    async fn handle_reflected(&mut self, state: &mut ConnectionState, reflected: Reflected) -> anyhow::Result<()> {
        let ephemeral = reflected.flags.0 & ReflectFlags::EPHEMERAL_MARKER != 0;

        // Prefer the envelope we extracted ourselves (libthreema drops its first byte), fall back to
        // libthreema's in case a future version fixes this.
        let own_envelope = state.conn.reflected_envelopes.remove(&reflected.reflect_id);
        let decrypted = own_envelope
            .as_deref()
            .map(|envelope| crypto::secretbox_open_nonce_ahead(&self.reflect_key, envelope))
            .filter(Result::is_ok)
            .unwrap_or_else(|| crypto::secretbox_open_nonce_ahead(&self.reflect_key, &reflected.envelope));
        match decrypted.and_then(|plaintext| d2d::Envelope::decode(plaintext.as_slice()).context("Invalid envelope")) {
            Ok(envelope) => {
                if envelope.device_id != self.profile.d2m_device_id {
                    self.handle_envelope(envelope, reflected.timestamp);
                }
            },
            Err(error) => self.sink.log("warn", format!("Reflected message discarded: {error:#}")),
        }
        if !ephemeral {
            state
                .conn
                .send_d2m(D2mOutgoing::ReflectedAck(ReflectedAck {
                    reflect_id: reflected.reflect_id,
                }))
                .await?;
        }
        Ok(())
    }

    fn handle_envelope(&mut self, envelope: d2d::Envelope, _timestamp: u64) {
        use d2d::envelope::Content;

        // Diagnostics: log only the kind of reflected data, never its content
        let kind = match &envelope.content {
            Some(Content::IncomingMessage(_)) => "incoming message",
            Some(Content::OutgoingMessage(_)) => "outgoing message",
            Some(Content::IncomingMessageUpdate(_)) => "incoming message update",
            Some(Content::OutgoingMessageUpdate(_)) => "outgoing message update",
            Some(Content::ContactSync(sync)) => match sync.action {
                Some(d2d::contact_sync::Action::Create(_)) => "contact created",
                Some(d2d::contact_sync::Action::Update(_)) => "contact updated",
                None => "contact sync (empty)",
            },
            Some(_) => "other (not supported)",
            None => "empty envelope",
        };
        self.sink.log("info", format!("Reflected from another device: {kind}"));

        let contact_identity = |conversation: &Option<d2d::ConversationId>| match conversation
            .as_ref()
            .and_then(|conversation| conversation.id.as_ref())
        {
            Some(d2d::conversation_id::Id::Contact(identity)) => Some(identity.clone()),
            _ => None,
        };

        match envelope.content {
            Some(Content::IncomingMessage(message)) => {
                let from = message.sender_identity.clone();
                if let Ok(identity) = ThreemaId::try_from(from.as_str()) {
                    let _ = self
                        .store
                        .borrow_mut()
                        .seen_messages
                        .insert((identity, MessageId(message.message_id)));
                }
                let event = match CspE2eMessageType::try_from(message.r#type) {
                    Ok(CspE2eMessageType::Text) => Event::Message {
                        from,
                        id: message.message_id.to_string(),
                        created_at: message.created_at,
                        text: String::from_utf8_lossy(&message.body).into_owned(),
                        origin: "reflected",
                    },
                    Ok(CspE2eMessageType::DeliveryReceipt) => {
                        let Some((status, ids)) = message.body.split_first() else { return };
                        Event::Receipt {
                            from,
                            status: if *status == 2 { "read" } else { "received" },
                            ids: ids
                                .chunks_exact(8)
                                .map(|chunk| u64::from_le_bytes(chunk.try_into().expect("8 Bytes")).to_string())
                                .collect(),
                        }
                    },
                    Ok(CspE2eMessageType::TypingIndicator) => return,
                    Ok(CspE2eMessageType::File) => {
                        match FileJson::parse(&message.body) {
                            Ok(json) => self.spawn_download(ReceivedFile {
                                direction: "in",
                                peer: from,
                                id: message.message_id,
                                created_at: message.created_at,
                                json,
                            }),
                            Err(error) => self.sink.log("warn", format!("Invalid file message: {error:#}")),
                        }
                        return;
                    },
                    _ => Event::Unsupported {
                        from,
                        id: message.message_id.to_string(),
                        created_at: message.created_at,
                        message_type: u32::try_from(message.r#type).unwrap_or_default(),
                    },
                };
                self.sink.emit(&event);
            },
            Some(Content::OutgoingMessage(message)) => {
                let Some(to) = contact_identity(&message.conversation) else { return };
                match CspE2eMessageType::try_from(message.r#type) {
                    Ok(CspE2eMessageType::Text) => self.sink.emit(&Event::MessageOut {
                        to,
                        id: message.message_id.to_string(),
                        created_at: message.created_at,
                        text: String::from_utf8_lossy(&message.body).into_owned(),
                    }),
                    Ok(CspE2eMessageType::File) => match FileJson::parse(&message.body) {
                        Ok(json) => self.spawn_download(ReceivedFile {
                            direction: "out",
                            peer: to,
                            id: message.message_id,
                            created_at: message.created_at,
                            json,
                        }),
                        Err(error) => self.sink.log("warn", format!("Invalid file message: {error:#}")),
                    },
                    _ => {},
                }
            },
            Some(Content::ContactSync(sync)) => self.handle_contact_sync(sync),
            Some(other) => tracing::debug!(?other, "Reflected content ignored"),
            None => {},
        }
    }

    fn handle_contact_sync(&mut self, sync: d2d::ContactSync) {
        use d2d::contact_sync::Action;

        let mut store = self.store.borrow_mut();
        let (sync_contact, is_create) = match &sync.action {
            Some(Action::Create(create)) => (create.contact.as_ref(), true),
            Some(Action::Update(update)) => (update.contact.as_ref(), false),
            None => return,
        };
        let Some(sync_contact) = sync_contact else { return };
        let Ok(identity) = ThreemaId::try_from(sync_contact.identity.as_str()) else { return };

        let info = match store.contacts.get(&identity) {
            Some(existing) => {
                let mut info = ContactInfo::from_contact(existing);
                info.merge_sync_update(sync_contact);
                info
            },
            None if is_create || sync_contact.public_key.is_some() => {
                let Some(info) = ContactInfo::from_sync_contact(sync_contact) else { return };
                info
            },
            None => return,
        };
        if let Ok(contact) = info.to_contact() {
            let _ = store.contacts.insert(identity, contact);
        }
        store.sink.emit(&Event::Contact { contact: info });
    }

    // --- Outgoing messages -----------------------------------------------------------------------

    fn next_reflect_id(&mut self) -> u32 {
        let id = self.next_reflect_id;
        self.next_reflect_id = self.next_reflect_id.wrapping_add(1).max(OWN_REFLECT_ID_START);
        id
    }

    /// Reflects own content to the other devices and waits for the reflect-ack.
    async fn reflect_own(&mut self, conn: &mut Connection, content: d2d::envelope::Content) -> anyhow::Result<()> {
        let envelope = crypto::encode_padded(
            d2d::Envelope {
                #[expect(deprecated, reason = "Set by encode_padded")]
                padding: Vec::new(),
                device_id: self.profile.d2m_device_id,
                protocol_version: d2d::ProtocolVersion::V03 as u32,
                content: Some(content),
            },
            64,
            512,
            #[expect(deprecated, reason = "Padding field")]
            |envelope, padding| envelope.padding = padding,
        );
        let reflect_id = self.next_reflect_id();
        conn.send_d2m(D2mOutgoing::Reflect(D2mReflect {
            flags: ReflectFlags(0),
            reflect_id,
            envelope: crypto::secretbox_seal_nonce_ahead(&self.reflect_key, &envelope)?,
        }))
        .await?;
        let _ = conn.await_reflect_acks(vec![reflect_id]).await?;
        Ok(())
    }

    /// Sends a 1:1 message: reflect `OutgoingMessage`, send via CSP, wait for the message-ack,
    /// reflect `OutgoingMessageUpdate` (sent).
    async fn send_message(
        &mut self,
        state: &mut ConnectionState,
        to: &str,
        message_type: CspE2eMessageType,
        body: Vec<u8>,
        id: u64,
    ) -> anyhow::Result<()> {
        let receiver = ThreemaId::try_from(to).map_err(|error| anyhow!("Invalid Threema ID: {error}"))?;
        let public_key = self.ensure_contact(state, receiver).await?;
        state.conn.wait_until_authenticated().await?;

        let created_at = utc_now_ms();
        let nonce = crypto::random_nonce();
        let flags = MessageFlags::SEND_PUSH_NOTIFICATION;
        let bytes = encode_outgoing_message(&OutgoingText {
            sender: self.own_identity,
            receiver,
            client_key: &self.client_key,
            receiver_public_key: &public_key,
            nickname: &self.profile.nickname,
            id,
            created_at,
            flags,
            nonce,
            message_type,
            body: &body,
        })?;
        self.csp_nonces.0.borrow_mut().insert(Nonce(nonce));

        let conversation = Some(d2d::ConversationId {
            id: Some(d2d::conversation_id::Id::Contact(to.to_owned())),
        });

        // 1. Reflect OutgoingMessage to the other devices
        self.reflect_own(
            &mut state.conn,
            d2d::envelope::Content::OutgoingMessage(d2d::OutgoingMessage {
                conversation: conversation.clone(),
                message_id: id,
                thread_message_id: None,
                created_at,
                r#type: message_type as i32,
                body,
                nonces: vec![nonce.to_vec()],
            }),
        )
        .await?;

        // 2. Send via the chat server and wait for message-ack
        state
            .conn
            .send_csp(&CspOutgoing::MessageWithMetadataBox(MessageWithMetadataBox {
                sender_identity: self.own_identity,
                id: MessageId(id),
                flags: MessageFlags(flags),
                bytes,
            }))
            .await?;
        let _ = state
            .conn
            .wait_for("message-ack", |incoming| {
                matches!(incoming, Incoming::Csp(CspIncoming::MessageAck(ack))
                    if ack.sender_identity == receiver && ack.id.0 == id)
            })
            .await?;

        // 3. Mark as sent and reflect
        self.reflect_own(
            &mut state.conn,
            d2d::envelope::Content::OutgoingMessageUpdate(d2d::OutgoingMessageUpdate {
                updates: vec![d2d::outgoing_message_update::Update {
                    conversation,
                    message_id: id,
                    update: Some(d2d::outgoing_message_update::update::Update::Sent(
                        d2d::outgoing_message_update::Sent {},
                    )),
                }],
            }),
        )
        .await?;
        Ok(())
    }

    /// Returns the public key of a contact. Unknown contacts are looked up at the directory
    /// server and created via libthreema's `CreateContactsTask` (transaction + ContactSync
    /// reflection).
    async fn ensure_contact(&mut self, state: &mut ConnectionState, identity: ThreemaId) -> anyhow::Result<[u8; 32]> {
        if identity == self.own_identity {
            bail!("Messages to the own ID are not possible");
        }
        if let Some(contact) = self.store.borrow().contacts.get(&identity) {
            return Ok(*contact.public_key.0.as_bytes());
        }

        let contact = self.lookup_directory(identity).await?;
        let public_key = *contact.public_key.0.as_bytes();
        let mut task = CreateContactsTask::new(vec![contact]);
        loop {
            let step = task.poll(state.e2e.context()).map_err(|error| anyhow!("{error:?}"))?;
            let response = match step {
                TaskLoop::Done(_) => break,
                TaskLoop::Instruction(CreateContactsInstruction::BeginTransaction(instruction)) => state
                    .conn
                    .begin_transaction(instruction)
                    .await?
                    .map(CreateContactsResponse::BeginTransactionResponse),
                TaskLoop::Instruction(CreateContactsInstruction::ReflectAndCommitTransaction(instruction)) => Some(
                    CreateContactsResponse::CommitTransactionResponse(state.conn.reflect_and_commit(instruction).await?),
                ),
            };
            if let Some(response) = response {
                task.response(response).map_err(|error| anyhow!("{error:?}"))?;
            }
        }
        Ok(public_key)
    }

    async fn lookup_directory(&self, identity: ThreemaId) -> anyhow::Result<Contact> {
        let base = self.config.minimal.common.config.directory_server_url.as_str();
        let url = format!("{}/identity/fetch_bulk", base.trim_end_matches('/'));
        let response = self
            .http
            .post(url)
            .header("user-agent", ClientInfo::Libthreema.to_user_agent())
            .header("accept", "application/json")
            .header("content-type", "application/json")
            .timeout(RESPONSE_TIMEOUT)
            .body(serde_json::to_vec(&serde_json::json!({ "identities": [identity.as_str()] }))?)
            .send()
            .await?
            .error_for_status()?;
        let identities: DirectoryIdentities = serde_json::from_slice(&response.bytes().await?)?;
        let found = identities
            .identities
            .into_iter()
            .find(|entry| entry.identity == identity.as_str())
            .with_context(|| format!("{} is unknown to the directory server", identity.as_str()))?;
        let public_key: [u8; 32] = BASE64
            .decode(found.public_key.as_bytes())?
            .try_into()
            .map_err(|_| anyhow!("Public key has wrong length"))?;

        let mut contact = ContactInfo {
            identity: identity.as_str().to_owned(),
            public_key: data_encoding::HEXLOWER.encode(&public_key),
            first_name: String::new(),
            last_name: String::new(),
            nickname: String::new(),
            direct: true,
            blocked: false,
        }
        .to_contact()?;
        contact.public_key = PublicKey::from(public_key);
        contact.created_at = utc_now_ms();
        contact.feature_mask = FeatureMask(found.feature_mask);
        contact.identity_type = if found.identity_type == 1 {
            pc::IdentityType::Work
        } else {
            pc::IdentityType::Regular
        };
        Ok(contact)
    }
}

/// D2M container type of a `reflected` payload.
const D2M_TYPE_REFLECTED: u8 = 0x82;
/// Length of the D2M container header (type + 3 reserved bytes).
const D2M_CONTAINER_HEADER_LENGTH: usize = 4;

/// Extracts the encrypted envelope of a `reflected` datagram according to md-d2m.struct.yml.
///
/// Workaround: libthreema's `Reflected::decode` skips `header-length` bytes *after* having read the
/// `header-length` byte, although `header-length` covers all fields prior to the envelope including
/// itself ("16 at the moment"). The envelope it returns therefore lacks its first byte (the first
/// nonce byte) and cannot be decrypted. Threema Desktop reads the envelope at offset 16.
fn peek_reflected_envelope(datagram: &[u8], envelopes: &mut HashMap<u32, Vec<u8>>) {
    let Some((&container_type, rest)) = datagram.split_first() else { return };
    if container_type != D2M_TYPE_REFLECTED {
        return;
    }
    let Some(payload) = rest.get(D2M_CONTAINER_HEADER_LENGTH - 1..) else { return };
    let Some(&header_length) = payload.first() else { return };
    let header_length = usize::from(header_length);
    if header_length < 16 || payload.len() < header_length {
        return;
    }
    let reflect_id = u32::from_le_bytes(payload[4..8].try_into().expect("4 bytes"));
    let _ = envelopes.insert(reflect_id, payload[header_length..].to_vec());
}

/// Parameters for [`encode_outgoing_message`].
pub struct OutgoingText<'a> {
    pub sender: ThreemaId,
    pub receiver: ThreemaId,
    pub client_key: &'a [u8; 32],
    pub receiver_public_key: &'a [u8; 32],
    pub nickname: &'a str,
    pub id: u64,
    pub created_at: u64,
    pub flags: u8,
    pub nonce: [u8; crypto::NONCE_LENGTH],
    pub message_type: CspE2eMessageType,
    pub body: &'a [u8],
}

/// Encodes and encrypts a 1:1 message as `message-with-metadata-box`
/// (counterpart of libthreema's `OutgoingMessageWithMetadataBox::encode_into`, which is not yet
/// public there, see TODO(LIB-51)).
pub fn encode_outgoing_message(message: &OutgoingText<'_>) -> anyhow::Result<Vec<u8>> {
    // Container: type + data + PKCS#7 padding, encrypted with the shared key
    let shared_key = crypto::csp_e2e_shared_key(message.client_key, message.receiver_public_key);
    let mut container = vec![message.message_type as u8];
    container.extend_from_slice(message.body);
    crypto::pkcs7_pad(&mut container);
    let message_box = crypto::secretbox_seal(&shared_key, &message.nonce, &container)?;

    // Metadata (nickname, ID, timestamp), encrypted with the MMK and the same nonce
    let metadata = crypto::encode_padded(
        protobuf::csp_e2e::MessageMetadata {
            #[expect(deprecated, reason = "Set by encode_padded")]
            padding: Vec::new(),
            nickname: (!message.nickname.is_empty()).then(|| message.nickname.to_owned()),
            message_id: message.id,
            created_at: message.created_at,
        },
        32,
        64,
        #[expect(deprecated, reason = "Padding field")]
        |metadata, padding| metadata.padding = padding,
    );
    let metadata_box = crypto::secretbox_seal(&crypto::message_metadata_key(&shared_key), &message.nonce, &metadata)?;

    let mut bytes = Vec::with_capacity(96 + metadata_box.len() + message_box.len());
    bytes.extend_from_slice(&message.sender.to_bytes());
    bytes.extend_from_slice(&message.receiver.to_bytes());
    bytes.extend_from_slice(&message.id.to_le_bytes());
    bytes.extend_from_slice(&u32::try_from(message.created_at / 1000).unwrap_or(u32::MAX).to_le_bytes());
    bytes.push(message.flags);
    bytes.push(0); // reserved
    bytes.extend_from_slice(&u16::try_from(metadata_box.len())?.to_le_bytes());
    bytes.extend_from_slice(&[0_u8; 32]); // Legacy nickname (only relevant for gateway IDs)
    bytes.extend_from_slice(&metadata_box);
    bytes.extend_from_slice(&message.nonce);
    bytes.extend_from_slice(&message_box);
    Ok(bytes)
}

/// Entry point: runs until the command channel is closed. On connection errors it reconnects
/// with an increasing delay.
pub async fn run_session(
    init: SessionInit,
    sink: EventSink,
    mut commands: mpsc::UnboundedReceiver<Command>,
) -> anyhow::Result<()> {
    let mut session = Session::new(init, sink)?;
    let mut backoff = Duration::from_secs(5);
    loop {
        sink.emit(&Event::State {
            state: "connecting",
            reason: None,
        });
        let result = match session.connect().await {
            Ok(mut state) => {
                backoff = Duration::from_secs(5);
                session.run_connection(&mut state, &mut commands).await
            },
            Err(error) => Err(error),
        };
        match result {
            Ok(()) => {
                sink.emit(&Event::State {
                    state: "disconnected",
                    reason: None,
                });
                return Ok(());
            },
            Err(error) => {
                sink.emit(&Event::State {
                    state: "disconnected",
                    reason: Some(format!("{error:#}")),
                });
            },
        }

        // Wait; reject commands immediately in the meantime.
        let wake = tokio::time::Instant::now() + backoff;
        loop {
            tokio::select! {
                () = tokio::time::sleep_until(wake) => break,
                command = commands.recv() => match command {
                    None => return Ok(()),
                    Some(command) => command.reject(sink),
                },
                Some(command) = session.internal_rx.recv() => command.reject(sink),
            }
        }
        backoff = (backoff * 2).min(Duration::from_secs(300));
    }
}

#[cfg(test)]
mod tests {
    use std::{
        cell::RefCell,
        collections::{HashMap, HashSet},
        ffi::{CStr, c_char, c_void},
        rc::Rc,
        sync::{Arc, Mutex},
    };

    use libthreema::{
        common::{
            ClientInfo, MessageFlags, MessageId, ThreemaId,
            config::{Config, ConfigEnvironment, Flavor},
            keys::ClientKey,
        },
        common::{D2xDeviceId, keys::DeviceGroupKey},
        csp::payload::MessageWithMetadataBox,
        csp_e2e::{
            CspE2eContextInit, CspE2eProtocol, CspE2eProtocolContextInit, D2mRole, D2xContextInit,
            message::task::incoming::{IncomingMessageInstruction, IncomingMessageLoop, IncomingMessageResponse},
            contacts::update::{UpdateContactsInstruction, UpdateContactsResponse},
            reflect::ReflectResponse,
            transaction::{
                begin::{BeginTransactionInstruction, BeginTransactionReply, BeginTransactionResponse},
                commit::CommitTransactionResponse,
            },
        },
        protobuf::{common::CspE2eMessageType, d2d},
    };
    use prost::Message as _;

    const DGK: [u8; 32] = [9_u8; 32];

    /// A `reflected` datagram built exactly as specified (header-length 16 incl. itself) must yield
    /// an envelope that decrypts with the DGRK.
    #[test]
    fn reflected_envelope_is_extracted_per_spec() {
        let reflect_key = crate::crypto::device_group_reflect_key(&DGK);
        let envelope = d2d::Envelope {
            #[expect(deprecated, reason = "Padding field")]
            padding: Vec::new(),
            device_id: 7,
            protocol_version: d2d::ProtocolVersion::V03 as u32,
            content: None,
        }
        .encode_to_vec();
        let sealed = crate::crypto::secretbox_seal_nonce_ahead(&reflect_key, &envelope).unwrap();

        let mut datagram = vec![super::D2M_TYPE_REFLECTED, 0, 0, 0]; // container
        datagram.push(16); // header-length
        datagram.push(0); // reserved
        datagram.extend_from_slice(&0_u16.to_le_bytes()); // flags
        datagram.extend_from_slice(&4711_u32.to_le_bytes()); // reflected-id
        datagram.extend_from_slice(&1_765_000_000_000_u64.to_le_bytes()); // timestamp
        datagram.extend_from_slice(&sealed);

        let mut envelopes = HashMap::new();
        super::peek_reflected_envelope(&datagram, &mut envelopes);
        let extracted = envelopes.remove(&4711).expect("envelope extracted");
        assert_eq!(extracted, sealed);
        let plaintext = crate::crypto::secretbox_open_nonce_ahead(&reflect_key, &extracted).unwrap();
        assert_eq!(d2d::Envelope::decode(plaintext.as_slice()).unwrap().device_id, 7);

        // What libthreema currently hands us (one byte short) cannot be decrypted
        assert!(crate::crypto::secretbox_open_nonce_ahead(&reflect_key, &sealed[1..]).is_err());
    }
    use rand::Rng as _;

    use super::{OutgoingText, decode_incoming_message, encode_outgoing_message};
    use crate::{
        events::EventSink,
        profile::ContactInfo,
        providers::{Contacts, Conversations, MemoryNonceStorage, NoShortcuts, Settings, Store},
    };

    static EVENTS: Mutex<Vec<String>> = Mutex::new(Vec::new());

    extern "C" fn collect(_ctx: *mut c_void, json: *const c_char) {
        // SAFETY: EventSink delivers valid C strings.
        let json = unsafe { CStr::from_ptr(json) }.to_string_lossy().into_owned();
        EVENTS.lock().unwrap().push(json);
    }

    fn public_key(secret: &[u8; 32]) -> [u8; 32] {
        *x25519_dalek::PublicKey::from(&x25519_dalek::StaticSecret::from(*secret)).as_bytes()
    }

    /// A message created with `encode_outgoing_message` must be decrypted by libthreema's
    /// receive path (IncomingMessageTask) and recognised as text.
    #[test]
    fn libthreema_decodes_our_outgoing_text() {
        run_roundtrip(false);
    }

    /// As above, but as multi-device leader: libthreema reflects the incoming message; the
    /// envelope must be decryptable and parseable with our DGRK.
    #[test]
    fn reflected_envelope_from_libthreema_is_readable() {
        run_roundtrip(true);
    }

    /// File messages are decrypted by ourselves (libthreema discards them).
    #[test]
    fn file_message_is_decoded() {
        let alice_key: [u8; 32] = rand::thread_rng().r#gen();
        let bob_key: [u8; 32] = rand::thread_rng().r#gen();
        let nonce = crate::crypto::random_nonce();
        let body = br#"{"j":1,"k":"00","b":"00","m":"image/jpeg","s":5}"#;
        let bytes = encode_outgoing_message(&OutgoingText {
            sender: ThreemaId::try_from("TESTAAAA").unwrap(),
            receiver: ThreemaId::try_from("TESTBBBB").unwrap(),
            client_key: &alice_key,
            receiver_public_key: &public_key(&bob_key),
            nickname: "Alice",
            id: 42,
            created_at: 1_765_000_000_123,
            flags: MessageFlags::SEND_PUSH_NOTIFICATION,
            nonce,
            message_type: CspE2eMessageType::File,
            body,
        })
        .unwrap();

        let decoded = decode_incoming_message(&bytes, &bob_key, &public_key(&alice_key)).unwrap();
        assert_eq!(decoded.message_type, crate::file::FILE_MESSAGE_TYPE);
        assert_eq!(decoded.body, body);
        assert_eq!(decoded.nonce, nonce);
        assert_eq!(decoded.created_at, 1_765_000_000_123);
        assert_eq!(crate::file::FileJson::parse(&decoded.body).unwrap().media_type, "image/jpeg");

        // Wrong key -> error (message is then left to libthreema)
        assert!(decode_incoming_message(&bytes, &alice_key, &public_key(&alice_key)).is_err());
    }

    fn run_roundtrip(multi_device: bool) {
        let alice = ThreemaId::try_from("TESTAAAA").unwrap();
        let bob = ThreemaId::try_from("TESTBBBB").unwrap();
        let alice_key: [u8; 32] = rand::thread_rng().r#gen();
        let bob_key: [u8; 32] = rand::thread_rng().r#gen();
        let id: u64 = rand::random();

        let bytes = encode_outgoing_message(&OutgoingText {
            sender: alice,
            receiver: bob,
            client_key: &alice_key,
            receiver_public_key: &public_key(&bob_key),
            nickname: "Alice",
            id,
            created_at: 1_765_000_000_000,
            flags: MessageFlags::SEND_PUSH_NOTIFICATION,
            nonce: crate::crypto::random_nonce(),
            message_type: CspE2eMessageType::Text,
            body: "Greetings from Miranda".as_bytes(),
        })
        .unwrap();

        // Bob knows Alice as a contact.
        let sink = EventSink::new(collect, std::ptr::null_mut());
        let alice_contact = ContactInfo {
            identity: "TESTAAAA".to_owned(),
            public_key: data_encoding::HEXLOWER.encode(&public_key(&alice_key)),
            first_name: String::new(),
            last_name: String::new(),
            nickname: String::new(),
            direct: true,
            blocked: false,
        }
        .to_contact()
        .unwrap();
        let store = Rc::new(RefCell::new(Store {
            user_identity: bob,
            contacts: HashMap::from([(alice, alice_contact)]),
            blocked: HashSet::new(),
            seen_messages: HashSet::new(),
            sink,
        }));

        let mut protocol = CspE2eProtocol::new(CspE2eProtocolContextInit {
            client_info: ClientInfo::Libthreema,
            config: Arc::new(Config::from(ConfigEnvironment::Sandbox)),
            csp_e2e: CspE2eContextInit {
                user_identity: bob,
                client_key: ClientKey::from(bob_key),
                flavor: Flavor::Consumer,
                nonce_storage: Box::new(RefCell::new(MemoryNonceStorage::default())),
            },
            d2x: multi_device.then(|| D2xContextInit {
                device_id: D2xDeviceId(42),
                device_group_key: DeviceGroupKey::from(DGK),
                nonce_storage: Box::new(RefCell::new(MemoryNonceStorage::default())),
            }),
            shortcut: Box::new(NoShortcuts),
            settings: Box::new(RefCell::new(Settings)),
            contacts: Box::new(RefCell::new(Contacts(Rc::clone(&store)))),
            conversations: Box::new(RefCell::new(Conversations(Rc::clone(&store)))),
        });

        if multi_device {
            protocol.update_d2m_state(D2mRole::Leader).unwrap();
        }
        let mut reflected_texts = Vec::new();
        let mut task = protocol.handle_incoming_message(MessageWithMetadataBox {
            sender_identity: alice,
            id: MessageId(id),
            flags: MessageFlags(MessageFlags::SEND_PUSH_NOTIFICATION),
            bytes,
        });
        let result = loop {
            match task.poll(protocol.context()).expect("libthreema must process the message") {
                IncomingMessageLoop::Done(result) => break result,
                IncomingMessageLoop::Instruction(IncomingMessageInstruction::ReflectMessage(instruction))
                    if multi_device =>
                {
                    let reflect_key = crate::crypto::device_group_reflect_key(&DGK);
                    let mut acknowledged = Vec::new();
                    for payload in instruction.reflect_messages {
                        let plaintext =
                            crate::crypto::secretbox_open_nonce_ahead(&reflect_key, &payload.envelope).unwrap();
                        let envelope = d2d::Envelope::decode(plaintext.as_slice()).unwrap();
                        assert_eq!(envelope.device_id, 42);
                        if let Some(d2d::envelope::Content::IncomingMessage(message)) = envelope.content {
                            reflected_texts.push(String::from_utf8(message.body).unwrap());
                        }
                        if !payload.flags.ephemeral {
                            acknowledged.push(payload.id);
                        }
                    }
                    task.response(IncomingMessageResponse::ReflectMessage(ReflectResponse {
                        acknowledged_reflect_ids: acknowledged,
                    }))
                    .unwrap();
                },
                // Nickname from the metadata -> contact update in a transaction (simulated mediator)
                IncomingMessageLoop::Instruction(IncomingMessageInstruction::UpdateContact(instruction))
                    if multi_device =>
                {
                    let response = match instruction {
                        UpdateContactsInstruction::BeginTransaction(BeginTransactionInstruction::BeginTransaction {
                            ..
                        }) => UpdateContactsResponse::BeginTransactionResponse(
                            BeginTransactionResponse::BeginTransactionReply(BeginTransactionReply::BeginTransactionAck(
                                libthreema::protobuf::d2m::BeginTransactionAck {},
                            )),
                        ),
                        UpdateContactsInstruction::ReflectAndCommitTransaction(instruction) => {
                            UpdateContactsResponse::CommitTransactionResponse(CommitTransactionResponse {
                                acknowledged_reflect_ids: instruction
                                    .reflect_messages
                                    .iter()
                                    .filter(|payload| !payload.flags.ephemeral)
                                    .map(|payload| payload.id)
                                    .collect(),
                                commit_transaction_ack: libthreema::protobuf::d2m::CommitTransactionAck {},
                            })
                        },
                        UpdateContactsInstruction::BeginTransaction(_) => panic!("Unexpected transaction instruction"),
                    };
                    task.response(IncomingMessageResponse::UpdateContact(response)).unwrap();
                },
                IncomingMessageLoop::Instruction(_) => panic!("Unexpected instruction"),
            }
        };
        assert!(result.outgoing_message_ack.is_some(), "Message must be acknowledged");
        if multi_device {
            assert_eq!(reflected_texts, vec!["Greetings from Miranda".to_owned()]);
        }

        let events = EVENTS.lock().unwrap();
        let message = events
            .iter()
            .find(|event| event.contains(r#""type":"message""#) && event.contains(&id.to_string()))
            .expect("message event expected");
        assert!(message.contains("Greetings from Miranda"), "{message}");
    }
}
