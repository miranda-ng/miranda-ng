// SPDX-License-Identifier: AGPL-3.0-only
// Copyright © 2026 Miranda NG team
// AI-assisted (Claude, Anthropic). Based on libthreema (Threema GmbH, AGPL-3.0-only).
//
// Events reported by the bridge to the Miranda plugin. They are delivered as a JSON string
// via the C callback (see include/threema_bridge.h).
//
// 64-bit IDs are transferred as decimal strings because JSON parsers (including libjson in
// Miranda) would otherwise lose large integers as doubles.

use std::ffi::{CString, c_void};

use serde::Serialize;

use crate::profile::{ContactInfo, Profile};

/// C callback type: `void cb(void *ctx, const char *json)`.
pub type EventCallback = extern "C" fn(ctx: *mut c_void, json: *const std::ffi::c_char);

/// Event target. The caller (Miranda) guarantees that `callback` is thread-safe and that `ctx`
/// remains valid until the associated handle has been released.
#[derive(Clone, Copy)]
pub struct EventSink {
    callback: EventCallback,
    ctx: *mut c_void,
}

// SAFETY: According to the header contract, the callback is invoked from a foreign thread; the
// C++ part is responsible for ensuring that this is permissible.
unsafe impl Send for EventSink {}
// SAFETY: The sink only calls the C callback, which must be thread-safe according to the header
// (the Miranda plugin marshals every event to the main thread).
unsafe impl Sync for EventSink {}

impl EventSink {
    pub fn new(callback: EventCallback, ctx: *mut c_void) -> Self {
        Self { callback, ctx }
    }

    pub fn emit(&self, event: &Event) {
        let json = match serde_json::to_string(event) {
            Ok(json) => json,
            Err(error) => format!(r#"{{"type":"error","message":"serialisation failed: {error}"}}"#),
        };
        // JSON contains no NUL bytes (strings are escaped).
        if let Ok(json) = CString::new(json) {
            (self.callback)(self.ctx, json.as_ptr());
        }
    }

    pub fn log(&self, level: &'static str, message: impl Into<String>) {
        self.emit(&Event::Log {
            level,
            message: message.into(),
        });
    }
}

/// One confirmation emoji for device linking.
#[derive(Serialize)]
pub struct LinkEmoji {
    /// Emoji as UTF-8 text (may consist of several code points).
    pub text: &'static str,
    /// English description, e.g. "monkey face".
    pub name: &'static str,
}

#[derive(Serialize)]
#[serde(tag = "type", rename_all = "snake_case")]
pub enum Event {
    /// Diagnostic message for the Netlib log.
    Log { level: &'static str, message: String },

    // --- Device linking ------------------------------------------------------------------------
    /// URI that must be displayed as a QR code and scanned with the Threema app.
    LinkUri { uri: String },
    /// Rendezvous connection established. The user must confirm on the phone that the three
    /// `emoji` shown in Miranda match the ones shown in the app (same as Threema Desktop).
    /// `rph` is the rendezvous path hash (hex) they are derived from.
    LinkConnected { rph: String, emoji: Vec<LinkEmoji> },
    /// The app has started transferring data.
    LinkSyncing,
    /// Linking succeeded: profile (secret!) and contacts to be stored.
    LinkDone {
        profile: Box<Profile>,
        contacts: Vec<ContactInfo>,
    },
    LinkFailed { message: String },

    // --- Session -------------------------------------------------------------------------------
    /// Connection state: `connecting`, `connected`, `leader`, `disconnected`.
    State {
        state: &'static str,
        #[serde(skip_serializing_if = "Option::is_none")]
        reason: Option<String>,
    },
    /// New or changed contact.
    Contact { contact: ContactInfo },
    /// Incoming text message (directly from the chat server or reflected by another device).
    Message {
        from: String,
        id: String,
        created_at: u64,
        text: String,
        origin: &'static str,
    },
    /// Text message sent by another device of the group.
    MessageOut {
        to: String,
        id: String,
        created_at: u64,
        text: String,
    },
    /// Own message was acknowledged by the chat server.
    MessageSent { to: String, id: String },
    /// Own message could not be sent.
    MessageFailed { to: String, id: String, error: String },
    /// Delivery receipt (`received` / `read`).
    Receipt {
        from: String,
        status: &'static str,
        ids: Vec<String>,
    },
    /// Typing indicator.
    Typing { from: String, typing: bool },
    /// Unsupported message type (shown as a notice).
    Unsupported {
        from: String,
        id: String,
        created_at: u64,
        message_type: u32,
    },
    /// File/photo message (incoming, or sent by another device of the group). The file has
    /// already been downloaded and decrypted to `path`; on failure `path` is missing and `error`
    /// describes the problem.
    File {
        /// `in` (received from `peer`) or `out` (sent to `peer` by another own device).
        direction: &'static str,
        peer: String,
        id: String,
        created_at: u64,
        file_name: String,
        media_type: String,
        size: u64,
        #[serde(skip_serializing_if = "Option::is_none")]
        caption: Option<String>,
        #[serde(skip_serializing_if = "Option::is_none")]
        path: Option<String>,
        #[serde(skip_serializing_if = "Option::is_none")]
        error: Option<String>,
    },
    /// Own file message has been uploaded and acknowledged by the chat server.
    FileSent { to: String, id: String },
    /// Own file message could not be sent.
    FileFailed { to: String, id: String, error: String },
    /// Profile has changed (e.g. device slot now registered) and should be stored.
    ProfileUpdate { profile: Box<Profile> },
    Error { message: String },
}
