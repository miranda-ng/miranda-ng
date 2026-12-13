// SPDX-License-Identifier: AGPL-3.0-only
// Copyright © 2026 Miranda NG team
// AI-assisted (Claude, Anthropic). Based on libthreema (Threema GmbH, AGPL-3.0-only).
//
// Device linking as in Threema Desktop 2.0:
//
// 1. Open a rendezvous path via the WebSocket relay and show the join URI as a QR code
//    (`apps/desktop/src/common/dom/backend/index.ts`, `.../network/protocol/rendezvous.ts`).
// 2. Rendezvous handshake as RID using libthreema (`d2d_rendezvous`).
// 3. Device join protocol: receive `Begin`, `BlobData`, `EssentialData`
//    (`apps/desktop/src/common/dom/backend/join.ts`).
// 4. Register at the mediator (D2M handshake with device slot state _new_).
// 5. Send `Registered` to the existing device.

use anyhow::{Context as _, anyhow, bail};
use data_encoding::{BASE64URL, HEXLOWER_PERMISSIVE};
use libthreema::{
    common::{
        ClientInfo,
        config::{Config, ConfigEnvironment},
    },
    d2d_rendezvous::{RendezvousAuthenticationKey, RendezvousOutgoingFrame, RendezvousPathStateUpdate, RendezvousProtocol},
    d2m::{D2mProtocol, D2mStateUpdate},
    protobuf::{common::Unit, d2d::ProtocolVersion, d2d_rendezvous::rendezvous_init},
};
use prost::Message as _;
use rand::Rng as _;

use crate::{
    events::{Event, EventSink, LinkEmoji},
    profile::{ContactInfo, LinkInit, Profile},
    proto::{d2d_join, url},
    ws::Ws,
};

/// Path ID of the (only) relay WebSocket path, as in Threema Desktop.
const PATH_ID: u32 = 1;

fn frame_bytes(frame: &RendezvousOutgoingFrame) -> Vec<u8> {
    let (header, payload) = frame.encode();
    let mut bytes = header.to_vec();
    bytes.extend_from_slice(payload);
    bytes
}

/// Replaces the placeholders `{rendezvousPathPrefix4}` / `{rendezvousPathPrefix8}` and appends the
/// path (equivalent to `new URL(path, config.rendezvousServerUrl(path))` in Desktop).
fn rendezvous_url(template: &str, path_hex: &str) -> String {
    let mut base = template
        .replace("{rendezvousPathPrefix4}", &path_hex[..1])
        .replace("{rendezvousPathPrefix8}", &path_hex[..2]);
    if !base.ends_with('/') {
        base.push('/');
    }
    format!("{base}{path_hex}")
}

fn join_uri(ak: &[u8; 32], url: &str) -> String {
    use libthreema::protobuf::d2d_rendezvous::RendezvousInit;

    let request = url::DeviceGroupJoinRequestOrOffer {
        version: url::device_group_join_request_or_offer::Version::V10 as i32,
        d2d_protocol_version: ProtocolVersion::V02 as u32,
        variant: Some(url::device_group_join_request_or_offer::Variant {
            r#type: Some(url::device_group_join_request_or_offer::variant::Type::RequestToJoin(Unit {})),
        }),
        rendezvous_init: Some(RendezvousInit {
            version: rendezvous_init::Version::V10 as i32,
            ak: ak.to_vec(),
            relayed_web_socket: Some(rendezvous_init::RelayedWebSocket {
                path_id: PATH_ID,
                network_cost: rendezvous_init::NetworkCost::Unknown as i32,
                url: url.to_owned(),
            }),
            direct_tcp_server: None,
        }),
    };
    format!("threema://device-group/join#{}", BASE64URL.encode(&request.encode_to_vec()))
}

/// Connection over the nominated rendezvous path (ULP = upper layer protocol).
struct RendezvousConnection {
    ws: Ws,
    protocol: RendezvousProtocol,
    pending_ulp: std::collections::VecDeque<Vec<u8>>,
}

impl RendezvousConnection {
    async fn receive_ulp(&mut self) -> anyhow::Result<Vec<u8>> {
        loop {
            if let Some(data) = self.pending_ulp.pop_front() {
                return Ok(data);
            }
            let chunk = self.ws.receive().await?;
            self.protocol.add_chunks(PATH_ID, &[&chunk])?;
            while let Some(result) = self.protocol.process_frame(PATH_ID)? {
                if let Some(data) = result.incoming_ulp_data {
                    self.pending_ulp.push_back(data);
                }
            }
        }
    }

    async fn send_ulp(&mut self, data: Vec<u8>) -> anyhow::Result<()> {
        let result = self.protocol.create_ulp_frame(data)?;
        let frame = result.outgoing_frame.context("ULP frame missing")?;
        self.ws.send(frame_bytes(&frame)).await
    }
}

pub async fn run_link(init: LinkInit, sink: EventSink) -> anyhow::Result<()> {
    let environment = if init.environment == "sandbox" {
        ConfigEnvironment::Sandbox
    } else {
        ConfigEnvironment::Production
    };
    let config = Config::from(environment);
    let multi_device = config
        .multi_device
        .as_ref()
        .context("Configuration without multi-device support")?;

    // 1. Prepare the rendezvous path
    let path: [u8; 32] = rand::thread_rng().r#gen();
    let path_hex = HEXLOWER_PERMISSIVE.encode(&path);
    let ak: [u8; 32] = rand::thread_rng().r#gen();
    let url = rendezvous_url(multi_device.rendezvous_server_url.as_str(), &path_hex);

    let mut ws = Ws::connect(&url).await.context("Rendezvous server not reachable")?;
    sink.emit(&Event::LinkUri { uri: join_uri(&ak, &url) });
    sink.log("info", "Waiting for the QR code to be scanned in the Threema app");

    // 2. Rendezvous handshake (we are RID and not the nominator, like Desktop)
    let mut protocol = RendezvousProtocol::new_as_rid(false, RendezvousAuthenticationKey(ak), &[PATH_ID]);
    let mut pending_ulp = std::collections::VecDeque::new();
    let rph = 'nomination: loop {
        let chunk = ws
            .receive()
            .await
            .context("Rendezvous connection to the phone failed before confirmation")?;
        protocol.add_chunks(PATH_ID, &[&chunk])?;
        while let Some(result) = protocol.process_frame(PATH_ID)? {
            if let Some(frame) = result.outgoing_frame {
                ws.send(frame_bytes(&frame)).await?;
            }
            if let Some(data) = result.incoming_ulp_data {
                pending_ulp.push_back(data);
            }
            match result.state_update {
                Some(RendezvousPathStateUpdate::AwaitingNominate { .. }) => {
                    if protocol.is_nominator() {
                        let result = protocol.nominate_path(PATH_ID)?;
                        if let Some(frame) = result.outgoing_frame {
                            ws.send(frame_bytes(&frame)).await?;
                        }
                        if let Some(RendezvousPathStateUpdate::Nominated { rph }) = result.state_update {
                            break 'nomination rph;
                        }
                    }
                },
                Some(RendezvousPathStateUpdate::Nominated { rph }) => break 'nomination rph,
                None => {},
            }
        }
    };
    // Like Desktop (`ConfirmEmoji.svelte`): show three emoji derived from the RPH, which the user
    // compares with the ones shown on the phone before the app transfers any data.
    sink.emit(&Event::LinkConnected {
        rph: HEXLOWER_PERMISSIVE.encode(&rph.0),
        emoji: crate::emoji::confirmation_emoji(&rph.0)
            .into_iter()
            .map(|(text, name)| LinkEmoji { text, name })
            .collect(),
    });
    sink.log("info", "Waiting for the user to confirm the emoji on the phone");

    let mut connection = RendezvousConnection {
        ws,
        protocol,
        pending_ulp,
    };

    // 3. Device join protocol
    let mut began = false;
    let essential_data = loop {
        let data = connection
            .receive_ulp()
            .await
            .context("Connection to the phone lost while waiting for data after confirmation")?;
        let message = d2d_join::EdToNd::decode(data.as_slice()).context("Invalid EdToNd message")?;
        match message.content {
            Some(d2d_join::ed_to_nd::Content::Begin(_)) => {
                if began {
                    bail!("Begin received twice");
                }
                began = true;
                sink.emit(&Event::LinkSyncing);
                sink.log("info", "Begin received, phone is transferring data");
            },
            Some(d2d_join::ed_to_nd::Content::BlobData(_)) => {
                // Profile pictures etc. - currently discarded.
                if !began {
                    bail!("BlobData received before Begin");
                }
            },
            Some(d2d_join::ed_to_nd::Content::EssentialData(essential_data)) => {
                if !began {
                    bail!("EssentialData received before Begin");
                }
                break essential_data;
            },
            None => bail!("Empty EdToNd message"),
        }
    };

    let identity_data = essential_data.identity_data.context("IdentityData missing")?;
    let device_group_data = essential_data.device_group_data.context("DeviceGroupData missing")?;
    if essential_data.work_credentials.is_some() {
        sink.log(
            "warn",
            "The app is a Threema Work installation; this plugin only supports Threema (consumer).",
        );
    }
    if identity_data.ck.len() != 32 || device_group_data.dgk.len() != 32 {
        bail!("Keys in EssentialData have an invalid length");
    }

    let mut profile = Profile {
        environment: init.environment.clone(),
        identity: identity_data.identity.clone(),
        client_key: HEXLOWER_PERMISSIVE.encode(&identity_data.ck),
        server_group: identity_data.csp_server_group.clone(),
        device_group_key: HEXLOWER_PERMISSIVE.encode(&device_group_data.dgk),
        d2m_device_id: rand::thread_rng().r#gen(),
        csp_device_id: rand::thread_rng().r#gen(),
        device_cookie: HEXLOWER_PERMISSIVE.encode(&identity_data.csp_device_cookie),
        nickname: essential_data
            .user_profile
            .as_ref()
            .and_then(|profile| profile.nickname.clone())
            .unwrap_or_default(),
        registered: false,
    };
    let contacts: Vec<ContactInfo> = essential_data
        .contacts
        .iter()
        .filter_map(|augmented| augmented.contact.as_ref())
        .filter_map(ContactInfo::from_sync_contact)
        .collect();
    sink.log(
        "info",
        format!("EssentialData received: {} contacts", contacts.len()),
    );

    // 4. Register at the mediator
    sink.log("info", "Registering this device at the mediator");
    register_at_mediator(&profile, init.device_label.clone())
        .await
        .context("Registration at the mediator server failed")?;
    sink.log("info", "Registered at the mediator");
    profile.registered = true;

    // 5. Send `Registered` and close the connection
    let registered = d2d_join::NdToEd {
        content: Some(d2d_join::nd_to_ed::Content::Registered(d2d_join::Registered {})),
    };
    connection
        .send_ulp(registered.encode_to_vec())
        .await
        .context("Could not send 'Registered' to the phone")?;
    tokio::time::sleep(std::time::Duration::from_millis(500)).await;
    connection.ws.close().await;

    sink.emit(&Event::LinkDone {
        profile: Box::new(profile),
        contacts,
    });
    Ok(())
}

/// Performs a D2M handshake with device slot state _new_ and disconnects afterwards.
async fn register_at_mediator(profile: &Profile, device_label: Option<String>) -> anyhow::Result<()> {
    let config = profile.to_config()?;
    let mut context = config.d2m_context().ok_or_else(|| anyhow!("No D2M context"))?;
    context.device_label = device_label;
    context.client_info = ClientInfo::Libthreema;

    let (mut protocol, url) = D2mProtocol::new(context);
    let template = config
        .minimal
        .common
        .config
        .multi_device
        .as_ref()
        .map(|multi_device| multi_device.mediator_server_url.as_str());
    let url = crate::mediator::fix_mediator_url(&url, &profile.server_group, template)?;
    let mut ws = Ws::connect(&url).await.context("Mediator not reachable")?;
    loop {
        let datagram = ws.receive().await?;
        protocol.add_datagrams(vec![datagram])?;
        while let Some(instruction) = protocol.poll()? {
            if let Some(datagram) = instruction.outgoing_datagram {
                ws.send(datagram.0).await?;
            }
            if let Some(D2mStateUpdate::PostHandshake(_server_info)) = instruction.state_update {
                ws.close().await;
                return Ok(());
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn url_placeholders() {
        let url = rendezvous_url("wss://rendezvous-{rendezvousPathPrefix4}.example/{rendezvousPathPrefix8}", "ab01");
        assert_eq!(url, "wss://rendezvous-a.example/ab/ab01");
    }

    #[test]
    fn join_uri_roundtrip() {
        let uri = join_uri(&[1_u8; 32], "wss://relay.example/ab/ab01");
        let payload = uri.strip_prefix("threema://device-group/join#").unwrap();
        let decoded = url::DeviceGroupJoinRequestOrOffer::decode(BASE64URL.decode(payload.as_bytes()).unwrap().as_slice()).unwrap();
        let init = decoded.rendezvous_init.unwrap();
        assert_eq!(init.ak, vec![1_u8; 32]);
        assert_eq!(init.relayed_web_socket.unwrap().path_id, PATH_ID);
    }
}
