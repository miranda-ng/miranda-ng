// SPDX-License-Identifier: AGPL-3.0-only
// Copyright © 2026 Miranda NG team
// AI-assisted (Claude, Anthropic). Based on libthreema (Threema GmbH, AGPL-3.0-only).
//
// Stored device profile and contact exchange format between bridge and plugin.
//
// WARNING: The profile contains the client key (private key of the Threema ID) and the
// device group key. Miranda must store it encrypted.

use std::sync::Arc;

use anyhow::Context as _;
use data_encoding::HEXLOWER_PERMISSIVE;
use libthreema::{
    cli::{CommonConfig, D2xConfig, FullIdentityConfig, MinimalIdentityConfig},
    common::{
        ChatServerGroup, CspDeviceId, D2xDeviceId, DeviceCookie, FeatureMask, ThreemaId,
        config::{Config, ConfigEnvironment, Flavor},
        keys::{PublicKey, RawClientKey, RawDeviceGroupKey},
    },
    model::contact::Contact,
    protobuf::{d2d_sync, d2d_sync::contact as pc, d2m::DeviceSlotState},
};
use serde::{Deserialize, Serialize};

fn u64_string<S: serde::Serializer>(value: &u64, serializer: S) -> Result<S::Ok, S::Error> {
    serializer.serialize_str(&value.to_string())
}
fn u64_from_string<'de, D: serde::Deserializer<'de>>(deserializer: D) -> Result<u64, D::Error> {
    let string = String::deserialize(deserializer)?;
    string.parse().map_err(serde::de::Error::custom)
}

#[derive(Clone, Serialize, Deserialize)]
pub struct Profile {
    /// `production` or `sandbox`.
    pub environment: String,
    pub identity: String,
    /// Client key (hex).
    pub client_key: String,
    /// CSP server group (hex, as in `EssentialData`).
    pub server_group: String,
    /// Device group key (hex).
    pub device_group_key: String,
    #[serde(serialize_with = "u64_string", deserialize_with = "u64_from_string")]
    pub d2m_device_id: u64,
    #[serde(serialize_with = "u64_string", deserialize_with = "u64_from_string")]
    pub csp_device_id: u64,
    /// CSP device cookie (hex, may be empty).
    #[serde(default)]
    pub device_cookie: String,
    #[serde(default)]
    pub nickname: String,
    /// `true` once the device slot has been registered at the mediator.
    #[serde(default)]
    pub registered: bool,
}

impl Profile {
    pub fn user_identity(&self) -> anyhow::Result<ThreemaId> {
        ThreemaId::try_from(self.identity.as_str()).context("Invalid Threema ID in profile")
    }

    pub fn client_key_bytes(&self) -> anyhow::Result<[u8; 32]> {
        hex32(&self.client_key).context("Invalid client key in profile")
    }

    pub fn device_group_key_bytes(&self) -> anyhow::Result<[u8; 32]> {
        hex32(&self.device_group_key).context("Invalid device group key in profile")
    }

    fn environment(&self) -> ConfigEnvironment {
        if self.environment == "sandbox" {
            ConfigEnvironment::Sandbox
        } else {
            ConfigEnvironment::Production
        }
    }

    /// Builds the libthreema configuration (server URLs come from libthreema itself).
    pub fn to_config(&self) -> anyhow::Result<FullIdentityConfig> {
        let device_cookie = if self.device_cookie.is_empty() {
            None
        } else {
            let bytes = HEXLOWER_PERMISSIVE
                .decode(self.device_cookie.as_bytes())
                .context("Invalid device cookie")?;
            Some(DeviceCookie(
                bytes.try_into().map_err(|_| anyhow::anyhow!("Device cookie has wrong length"))?,
            ))
        };
        Ok(FullIdentityConfig {
            minimal: MinimalIdentityConfig {
                common: CommonConfig {
                    config: Arc::new(Config::from(self.environment())),
                    flavor: Flavor::Consumer,
                },
                user_identity: self.user_identity()?,
                client_key: RawClientKey::from_hex(&self.client_key)?,
            },
            csp_server_group: ChatServerGroup::try_from(self.server_group.as_str())
                .context("Invalid server group")?,
            csp_device_cookie: device_cookie,
            d2x_config: Some(D2xConfig {
                d2x_device_id: D2xDeviceId(self.d2m_device_id),
                csp_device_id: CspDeviceId(self.csp_device_id),
                device_group_key: RawDeviceGroupKey::from_hex(&self.device_group_key)?,
                expected_device_slot_state: if self.registered {
                    DeviceSlotState::Existing
                } else {
                    DeviceSlotState::New
                },
            }),
        })
    }
}

pub fn hex32(value: &str) -> anyhow::Result<[u8; 32]> {
    HEXLOWER_PERMISSIVE
        .decode(value.as_bytes())?
        .try_into()
        .map_err(|_| anyhow::anyhow!("Expected 32 bytes"))
}

/// Contact in the exchange format with Miranda.
#[derive(Clone, Serialize, Deserialize)]
pub struct ContactInfo {
    pub identity: String,
    /// Public key (hex).
    pub public_key: String,
    #[serde(default)]
    pub first_name: String,
    #[serde(default)]
    pub last_name: String,
    #[serde(default)]
    pub nickname: String,
    /// `true` = visible contact (acquaintance level _direct_).
    #[serde(default = "default_true")]
    pub direct: bool,
    #[serde(default)]
    pub blocked: bool,
}

fn default_true() -> bool {
    true
}

impl ContactInfo {
    pub fn display_name(&self) -> String {
        let full = format!("{} {}", self.first_name, self.last_name).trim().to_owned();
        if !full.is_empty() {
            full
        } else if !self.nickname.is_empty() {
            self.nickname.clone()
        } else {
            self.identity.clone()
        }
    }

    /// Converts to the libthreema model.
    pub fn to_contact(&self) -> anyhow::Result<Contact> {
        Ok(Contact {
            identity: ThreemaId::try_from(self.identity.as_str())?,
            public_key: PublicKey::from(hex32(&self.public_key)?),
            created_at: 0,
            first_name: non_empty(&self.first_name),
            last_name: non_empty(&self.last_name),
            nickname: non_empty(&self.nickname),
            verification_level: pc::VerificationLevel::Unverified,
            work_verification_level: pc::WorkVerificationLevel::None,
            identity_type: pc::IdentityType::Regular,
            acquaintance_level: if self.direct {
                pc::AcquaintanceLevel::Direct
            } else {
                pc::AcquaintanceLevel::GroupOrDeleted
            },
            activity_state: pc::ActivityState::Active,
            feature_mask: FeatureMask(0),
            sync_state: pc::SyncState::Initial,
            work_last_full_sync_at: None,
            work_availability_status: None,
            read_receipt_policy_override: None,
            typing_indicator_policy_override: None,
            notification_trigger_policy_override: None,
            conversation_category: d2d_sync::ConversationCategory::Default,
            conversation_visibility: d2d_sync::ConversationVisibility::Normal,
        })
    }

    pub fn from_contact(contact: &Contact) -> Self {
        Self {
            identity: contact.identity.as_str().to_owned(),
            public_key: HEXLOWER_PERMISSIVE.encode(contact.public_key.0.as_bytes()),
            first_name: contact.first_name.clone().unwrap_or_default(),
            last_name: contact.last_name.clone().unwrap_or_default(),
            nickname: contact.nickname.clone().unwrap_or_default(),
            direct: matches!(contact.acquaintance_level, pc::AcquaintanceLevel::Direct),
            blocked: false,
        }
    }

    /// From a sync contact that was reflected or transferred via EssentialData.
    pub fn from_sync_contact(contact: &d2d_sync::Contact) -> Option<Self> {
        Some(Self {
            identity: contact.identity.clone(),
            public_key: HEXLOWER_PERMISSIVE.encode(contact.public_key.as_ref()?),
            first_name: contact.first_name.clone().unwrap_or_default(),
            last_name: contact.last_name.clone().unwrap_or_default(),
            nickname: contact.nickname.clone().unwrap_or_default(),
            direct: contact
                .acquaintance_level
                .is_none_or(|level| level == pc::AcquaintanceLevel::Direct as i32),
            blocked: false,
        })
    }

    /// Applies changes of a sync contact (update without public key).
    pub fn merge_sync_update(&mut self, contact: &d2d_sync::Contact) {
        if let Some(value) = &contact.first_name {
            self.first_name.clone_from(value);
        }
        if let Some(value) = &contact.last_name {
            self.last_name.clone_from(value);
        }
        if let Some(value) = &contact.nickname {
            self.nickname.clone_from(value);
        }
        if let Some(level) = contact.acquaintance_level {
            self.direct = level == pc::AcquaintanceLevel::Direct as i32;
        }
    }
}

fn non_empty(value: &str) -> Option<String> {
    if value.is_empty() { None } else { Some(value.to_owned()) }
}

/// Start parameters of a session (JSON from Miranda).
#[derive(Deserialize)]
pub struct SessionInit {
    pub profile: Profile,
    #[serde(default)]
    pub contacts: Vec<ContactInfo>,
    #[serde(default)]
    pub blocked: Vec<String>,
    #[serde(default)]
    pub device_label: Option<String>,
    /// Folder for received files (created if needed). Defaults to a temporary folder.
    #[serde(default)]
    pub download_dir: Option<String>,
}

/// Start parameters of a linking process.
#[derive(Deserialize)]
pub struct LinkInit {
    #[serde(default = "default_environment")]
    pub environment: String,
    #[serde(default)]
    pub device_label: Option<String>,
}

fn default_environment() -> String {
    "production".to_owned()
}
