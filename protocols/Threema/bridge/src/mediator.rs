// SPDX-License-Identifier: AGPL-3.0-only
// Copyright © 2026 Miranda NG team
// AI-assisted (Claude, Anthropic). Based on libthreema (Threema GmbH, AGPL-3.0-only).
//
// Workaround for the mediator WebSocket URL built by libthreema.
//
// The URL path contains the hex-encoded protobuf `ClientUrlInfo`, whose `server_group` must be the
// server group string exactly as assigned (e.g. "4a", see md-d2m.proto). libthreema
// (`D2mProtocol::new`) formats the parsed `ChatServerGroup(u8)` with `u8::to_string()`, i.e. as a
// decimal number ("74" instead of "4a"). Threema Desktop sends the original string, so we replace
// the value in the URL with the original string from `EssentialData` / the stored profile.
//
// In addition, libthreema fills `{deviceGroupIdPrefix8}` without a leading zero (`{:x}`), while
// Threema Desktop always uses two hex digits. We therefore rebuild the URL from the template.

use anyhow::Context as _;
use data_encoding::{HEXLOWER, HEXLOWER_PERMISSIVE};
use libthreema::protobuf::d2m::ClientUrlInfo;
use prost::Message as _;

/// Fills the device group ID placeholders of a mediator / blob mirror URL template like Threema
/// Desktop does (two hex digits for the 8-bit prefix).
pub fn fill_device_group_template(template: &str, device_group_id: &[u8]) -> String {
    let prefix = device_group_id.first().copied().unwrap_or_default();
    template
        .replace("{deviceGroupIdPrefix4}", &format!("{:x}", prefix >> 4))
        .replace("{deviceGroupIdPrefix8}", &format!("{prefix:02x}"))
}

/// Returns `url` with the `server_group` of the embedded `ClientUrlInfo` set to `server_group`.
///
/// If the mediator base URL `template` is given, the base part is rebuilt from it with correctly
/// padded device group ID prefixes.
pub fn fix_mediator_url(url: &str, server_group: &str, template: Option<&str>) -> anyhow::Result<String> {
    let (base, client_url_info) = url.rsplit_once('/').context("Unexpected mediator URL format")?;
    let bytes = HEXLOWER_PERMISSIVE
        .decode(client_url_info.as_bytes())
        .context("Unexpected mediator URL format (client-url-info is not hex)")?;
    let mut info = ClientUrlInfo::decode(bytes.as_slice()).context("Invalid client-url-info in mediator URL")?;
    if info.server_group != server_group {
        tracing::debug!(
            libthreema = %info.server_group,
            expected = %server_group,
            "Correcting server group in mediator URL"
        );
        info.server_group = server_group.to_owned();
    }
    let encoded = HEXLOWER.encode(&info.encode_to_vec());
    match template {
        Some(template) if template.ends_with('/') => {
            Ok(format!("{}{encoded}", fill_device_group_template(template, &info.device_group_id)))
        },
        _ => Ok(format!("{base}/{encoded}")),
    }
}

#[cfg(test)]
mod tests {
    use libthreema::d2m::D2mProtocol;

    use super::*;
    use crate::profile::Profile;

    fn server_group_of(url: &str) -> String {
        let (_, hex) = url.rsplit_once('/').unwrap();
        ClientUrlInfo::decode(HEXLOWER_PERMISSIVE.decode(hex.as_bytes()).unwrap().as_slice())
            .unwrap()
            .server_group
    }

    #[test]
    fn server_group_is_sent_as_assigned() {
        let profile = Profile {
            environment: "sandbox".to_owned(),
            identity: "TESTAAAA".to_owned(),
            client_key: "01".repeat(32),
            server_group: "4a".to_owned(),
            device_group_key: "02".repeat(32),
            d2m_device_id: 1,
            csp_device_id: 2,
            device_cookie: String::new(),
            nickname: String::new(),
            registered: false,
        };
        let context = profile.to_config().unwrap().d2m_context().unwrap();
        let (_, url) = D2mProtocol::new(context);

        // Documents the libthreema behaviour this module works around
        assert_eq!(server_group_of(&url), "74");

        let fixed = fix_mediator_url(&url, &profile.server_group, None).unwrap();
        assert_eq!(server_group_of(&fixed), "4a");
        // Everything except the client-url-info stays the same
        assert_eq!(fixed.rsplit_once('/').unwrap().0, url.rsplit_once('/').unwrap().0);
    }

    #[test]
    fn device_group_prefix_is_padded() {
        let template = "https://mediator.example/{deviceGroupIdPrefix4}/{deviceGroupIdPrefix8}/";
        let info = ClientUrlInfo {
            device_group_id: vec![0x0a; 32],
            server_group: "74".to_owned(),
        };
        // What libthreema produces for prefix 0x0a
        let url = format!("https://mediator.example/0/a/{}", HEXLOWER.encode(&info.encode_to_vec()));
        let fixed = fix_mediator_url(&url, "4a", Some(template)).unwrap();
        assert!(fixed.starts_with("https://mediator.example/0/0a/"), "{fixed}");
        assert_eq!(server_group_of(&fixed), "4a");
    }
}
