// SPDX-License-Identifier: AGPL-3.0-only
// Copyright © 2026 Miranda NG team
// AI-assisted (Claude, Anthropic). Based on libthreema (Threema GmbH, AGPL-3.0-only).
//
// Implementations of the libthreema provider traits. The state is kept in memory and is filled
// from the Miranda contacts when the session starts; changes are reported as events to Miranda,
// which stores them permanently.
//
// Limitation: nonce storage is volatile only (per session). Threema Desktop stores
// nonces persistently to detect replays across restarts.

use std::{
    cell::RefCell,
    collections::{HashMap, HashSet},
    rc::Rc,
};

use data_encoding::HEXLOWER_PERMISSIVE;
use libthreema::{
    common::{Delta, MessageId, Nonce, ThreemaId},
    model::{
        contact::{Contact, ContactUpdate},
        message::{ContactMessageBody, DeliveryReceiptType, IncomingMessage, IncomingMessageBody, WebSessionResumeMessage},
        provider::{
            ContactProvider, ConversationProvider, NonceStorage, ProfilePicture, ProviderError, SettingsProvider,
            ShortcutProvider,
        },
    },
};

use crate::{
    events::{Event, EventSink},
    profile::ContactInfo,
};

/// Shared in-memory state of a session.
pub struct Store {
    pub user_identity: ThreemaId,
    pub contacts: HashMap<ThreemaId, Contact>,
    pub blocked: HashSet<ThreemaId>,
    pub seen_messages: HashSet<(ThreemaId, MessageId)>,
    pub sink: EventSink,
}

pub type SharedStore = Rc<RefCell<Store>>;

fn own_identity_error() -> ProviderError {
    ProviderError::InvalidParameter("Unexpected encounter of user's identity in contact provider".to_owned())
}

/// Nonce storage (volatile, shared across reconnects).
#[derive(Clone, Default)]
pub struct MemoryNonceStorage(pub Rc<RefCell<HashSet<Nonce>>>);
impl NonceStorage for MemoryNonceStorage {
    fn has(&self, nonce: &Nonce) -> Result<bool, ProviderError> {
        Ok(self.0.borrow().contains(nonce))
    }

    fn add_many(&mut self, nonces: Vec<Nonce>) -> Result<(), ProviderError> {
        self.0.borrow_mut().extend(nonces);
        Ok(())
    }
}

/// Threema Web sessions are not supported.
pub struct NoShortcuts;
impl ShortcutProvider for NoShortcuts {
    fn handle_web_session_resume(&mut self, _message: WebSessionResumeMessage) -> Result<(), ProviderError> {
        Ok(())
    }
}

/// Unknown senders are not blocked.
pub struct Settings;
impl SettingsProvider for Settings {
    fn block_unknown_identities(&self) -> Result<bool, ProviderError> {
        Ok(false)
    }
}

pub struct Contacts(pub SharedStore);
impl ContactProvider for Contacts {
    fn is_explicitly_blocked(&self, identity: ThreemaId) -> Result<bool, ProviderError> {
        let store = self.0.borrow();
        if identity == store.user_identity {
            return Err(own_identity_error());
        }
        Ok(store.blocked.contains(&identity))
    }

    fn is_member_of_active_group(&self, identity: ThreemaId) -> Result<bool, ProviderError> {
        if identity == self.0.borrow().user_identity {
            return Err(own_identity_error());
        }
        // Groups are not managed yet.
        Ok(false)
    }

    fn has(&self, identity: ThreemaId) -> Result<bool, ProviderError> {
        let store = self.0.borrow();
        if identity == store.user_identity {
            return Err(own_identity_error());
        }
        Ok(store.contacts.contains_key(&identity))
    }

    fn has_many(&self, identities: &[ThreemaId]) -> Result<usize, ProviderError> {
        identities.iter().try_fold(0_usize, |count, identity| {
            Ok(count + usize::from(self.has(*identity)?))
        })
    }

    fn get(&self, identity: ThreemaId) -> Result<Option<Contact>, ProviderError> {
        let store = self.0.borrow();
        if identity == store.user_identity {
            return Err(own_identity_error());
        }
        Ok(store.contacts.get(&identity).cloned())
    }

    fn add(&mut self, contacts: Vec<Contact>) -> Result<(), ProviderError> {
        let mut store = self.0.borrow_mut();
        for contact in contacts {
            if contact.identity == store.user_identity {
                return Err(own_identity_error());
            }
            if store.contacts.contains_key(&contact.identity) {
                return Err(ProviderError::InvalidState("Contact to be added already exists".to_owned()));
            }
            store.sink.emit(&Event::Contact {
                contact: ContactInfo::from_contact(&contact),
            });
            let _ = store.contacts.insert(contact.identity, contact);
        }
        Ok(())
    }

    fn update(&mut self, contacts: Vec<ContactUpdate>) -> Result<(), ProviderError> {
        let mut store = self.0.borrow_mut();
        for update in contacts {
            if update.identity == store.user_identity {
                return Err(own_identity_error());
            }
            let Some(contact) = store.contacts.get_mut(&update.identity) else {
                return Err(ProviderError::InvalidState("Contact to be updated does not exist".to_owned()));
            };
            apply_update(contact, update);
            let info = ContactInfo::from_contact(contact);
            store.sink.emit(&Event::Contact { contact: info });
        }
        Ok(())
    }

    fn get_contact_defined_profile_picture(&self, identity: ThreemaId) -> Result<Option<ProfilePicture>, ProviderError> {
        if !self.has(identity)? {
            return Err(ProviderError::InvalidState("Contact does not exist".to_owned()));
        }
        Ok(None)
    }

    fn get_user_defined_profile_picture(&self, identity: ThreemaId) -> Result<Option<ProfilePicture>, ProviderError> {
        if !self.has(identity)? {
            return Err(ProviderError::InvalidState("Contact does not exist".to_owned()));
        }
        Ok(None)
    }
}

fn apply_delta(target: &mut Option<String>, delta: Delta<String>) {
    match delta {
        Delta::Unchanged => {},
        Delta::Update(value) => *target = Some(value),
        Delta::Remove => *target = None,
    }
}

fn apply_delta_value<T>(target: &mut Option<T>, delta: Delta<T>) {
    match delta {
        Delta::Unchanged => {},
        Delta::Update(value) => *target = Some(value),
        Delta::Remove => *target = None,
    }
}

/// Re-implementation of `TryApply<ContactUpdate> for Contact` (crate-internal in libthreema).
fn apply_update(contact: &mut Contact, update: ContactUpdate) {
    let ContactUpdate {
        identity: _,
        first_name,
        last_name,
        nickname,
        verification_level,
        work_verification_level,
        identity_type,
        acquaintance_level,
        activity_state,
        feature_mask,
        sync_state,
        read_receipt_policy_override,
        typing_indicator_policy_override,
        notification_trigger_policy_override,
        conversation_category,
        conversation_visibility,
        work_availability_status,
        work_last_full_sync_at,
    } = update;
    apply_delta(&mut contact.first_name, first_name);
    apply_delta(&mut contact.last_name, last_name);
    apply_delta(&mut contact.nickname, nickname);
    if let Some(value) = verification_level {
        contact.verification_level = value;
    }
    if let Some(value) = work_verification_level {
        contact.work_verification_level = value;
    }
    if let Some(value) = identity_type {
        contact.identity_type = value;
    }
    if let Some(value) = acquaintance_level {
        contact.acquaintance_level = value;
    }
    if let Some(value) = activity_state {
        contact.activity_state = value;
    }
    if let Some(value) = feature_mask {
        contact.feature_mask = value;
    }
    if let Some(value) = sync_state {
        contact.sync_state = value;
    }
    apply_delta_value(&mut contact.read_receipt_policy_override, read_receipt_policy_override);
    apply_delta_value(&mut contact.typing_indicator_policy_override, typing_indicator_policy_override);
    apply_delta_value(
        &mut contact.notification_trigger_policy_override,
        notification_trigger_policy_override,
    );
    if let Some(value) = conversation_category {
        contact.conversation_category = value;
    }
    if let Some(value) = conversation_visibility {
        contact.conversation_visibility = value;
    }
    if work_availability_status.is_some() {
        contact.work_availability_status = work_availability_status;
    }
    if work_last_full_sync_at.is_some() {
        contact.work_last_full_sync_at = work_last_full_sync_at;
    }
}

/// Forwards processed incoming messages to Miranda.
pub struct Conversations(pub SharedStore);
impl ConversationProvider for Conversations {
    fn message_is_marked_used(&self, sender_identity: ThreemaId, id: MessageId) -> Result<bool, ProviderError> {
        Ok(self.0.borrow().seen_messages.contains(&(sender_identity, id)))
    }

    fn set_typing_indicator(&mut self, sender_identity: ThreemaId, is_typing: bool) -> Result<(), ProviderError> {
        let store = self.0.borrow();
        if !store.contacts.contains_key(&sender_identity) {
            return Err(ProviderError::InvalidState("Contact does not exist".to_owned()));
        }
        store.sink.emit(&Event::Typing {
            from: sender_identity.as_str().to_owned(),
            typing: is_typing,
        });
        Ok(())
    }

    fn add_or_update_incoming_message(&mut self, message: IncomingMessage) -> Result<(), ProviderError> {
        let mut store = self.0.borrow_mut();
        let IncomingMessageBody::Contact(body) = &message.body else {
            // Groups: not supported yet.
            store.sink.log("info", "Group message ignored (not supported)");
            return Ok(());
        };
        let Some(contact) = store.contacts.get(&message.sender_identity) else {
            return Err(ProviderError::InvalidState(
                "Contact the incoming message refers to does not exist".to_owned(),
            ));
        };
        if !matches!(
            contact.acquaintance_level,
            libthreema::protobuf::d2d_sync::contact::AcquaintanceLevel::Direct
        ) {
            return Ok(());
        }
        if !store.seen_messages.insert((message.sender_identity, message.id)) {
            return Ok(());
        }

        let from = message.sender_identity.as_str().to_owned();
        let id = message.id.0.to_string();
        let event = match body {
            ContactMessageBody::Text(text) => Event::Message {
                from,
                id,
                created_at: message.created_at,
                text: text.text.clone(),
                origin: "csp",
            },
            ContactMessageBody::DeliveryReceipt(receipt) => Event::Receipt {
                from,
                status: match receipt.receipt_type {
                    DeliveryReceiptType::Received => "received",
                    DeliveryReceiptType::Read => "read",
                },
                ids: receipt.message_ids.iter().map(|id| id.0.to_string()).collect(),
            },
            _ => Event::Unsupported {
                from,
                id,
                created_at: message.created_at,
                message_type: message.message_type() as u32,
            },
        };
        store.sink.emit(&event);
        Ok(())
    }
}

pub fn hex(bytes: &[u8]) -> String {
    HEXLOWER_PERMISSIVE.encode(bytes)
}
