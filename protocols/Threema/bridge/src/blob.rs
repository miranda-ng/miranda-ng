// SPDX-License-Identifier: AGPL-3.0-only
// Copyright © 2026 Miranda NG team
// AI-assisted (Claude, Anthropic). Based on libthreema (Threema GmbH, AGPL-3.0-only).
//
// Blob mirror server client for multi-device, as in Threema Desktop
// (`apps/desktop/src/common/dom/network/protocol/fetch-blob.ts`, `common/config.ts`).
//
// - Upload:   POST {upload template}?persist=0|1&deviceId=..&deviceGroupId=..&scope=..  (multipart "blob")
// - Download: GET  {download template}?deviceId=..&deviceGroupId=..&scope=..
// - Done:     POST {done template}?deviceId=..&deviceGroupId=..&scope=..
//
// The URL templates come from the libthreema configuration. We fill the placeholders ourselves
// because libthreema formats `{deviceGroupIdPrefix8}` / `{blobIdPrefix}` without a leading zero
// (`format!("{:x}")`), while Threema Desktop always uses two hex digits.

use anyhow::{Context as _, anyhow, bail};
use data_encoding::{HEXLOWER, HEXLOWER_PERMISSIVE};
use libthreema::common::{ClientInfo, config::Config};

use crate::crypto;

/// Length of a blob ID.
pub const BLOB_ID_LENGTH: usize = 16;

/// Nonce for the main file blob (see Desktop `BLOB_FILE_NONCE`). Only ever used with a random key.
pub const FILE_NONCE: [u8; crypto::NONCE_LENGTH] = {
    let mut nonce = [0_u8; crypto::NONCE_LENGTH];
    nonce[23] = 1;
    nonce
};

/// Nonce for the thumbnail blob (see Desktop `BLOB_THUMBNAIL_NONCE`). Only ever used with a random key.
pub const THUMBNAIL_NONCE: [u8; crypto::NONCE_LENGTH] = {
    let mut nonce = [0_u8; crypto::NONCE_LENGTH];
    nonce[23] = 2;
    nonce
};

pub type BlobId = [u8; BLOB_ID_LENGTH];

/// Scope of a blob request. `Public` makes the blob available to the recipient via the public blob
/// server, `Local` keeps it within the own device group.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Scope {
    Public,
    Local,
}

impl Scope {
    fn as_str(self) -> &'static str {
        match self {
            Scope::Public => "public",
            Scope::Local => "local",
        }
    }
}

pub fn parse_blob_id(hex: &str) -> anyhow::Result<BlobId> {
    HEXLOWER_PERMISSIVE
        .decode(hex.as_bytes())
        .context("Blob ID is not hex")?
        .try_into()
        .map_err(|_| anyhow!("Blob ID has wrong length"))
}

/// Public key of the device group path key (DGPK), the "device group ID" used in blob URLs.
pub fn device_group_id(device_group_key: &[u8; 32]) -> [u8; 32] {
    let secret = crypto::device_group_path_key(device_group_key);
    *x25519_dalek::PublicKey::from(&x25519_dalek::StaticSecret::from(secret)).as_bytes()
}

#[derive(Clone)]
pub struct BlobClient {
    http: reqwest::Client,
    upload_template: String,
    download_template: String,
    done_template: String,
    device_group_id: [u8; 32],
    device_id: u64,
}

impl BlobClient {
    pub fn new(
        http: reqwest::Client,
        config: &Config,
        device_group_key: &[u8; 32],
        device_id: u64,
    ) -> anyhow::Result<Self> {
        let multi_device = config
            .multi_device
            .as_ref()
            .context("Configuration without multi-device support")?;
        let server = &multi_device.blob_mirror_server;
        Ok(Self {
            http,
            upload_template: server.upload_url.as_str().to_owned(),
            download_template: server.download_url.as_str().to_owned(),
            done_template: server.done_url.as_str().to_owned(),
            device_group_id: device_group_id(device_group_key),
            device_id,
        })
    }

    /// Fills the URL placeholders like Threema Desktop (two hex digits for 8-bit prefixes).
    fn fill(&self, template: &str, blob_id: Option<&BlobId>) -> String {
        let mut url = crate::mediator::fill_device_group_template(template, &self.device_group_id);
        if let Some(blob_id) = blob_id {
            url = url
                .replace("{blobIdPrefix}", &format!("{:02x}", blob_id[0]))
                .replace("{blobId}", &HEXLOWER.encode(blob_id));
        }
        url
    }

    /// Appends the query parameters Threema Desktop sends with every blob request.
    fn with_query(&self, url: String, scope: Scope) -> String {
        let separator = if url.contains('?') { '&' } else { '?' };
        format!(
            "{url}{separator}deviceId={}&deviceGroupId={}&scope={}",
            HEXLOWER.encode(&self.device_id.to_le_bytes()),
            HEXLOWER.encode(&self.device_group_id),
            scope.as_str()
        )
    }

    fn user_agent() -> String {
        ClientInfo::Libthreema.to_user_agent()
    }

    pub fn upload_url(&self, scope: Scope, persist: bool) -> String {
        let url = format!("{}?persist={}", self.fill(&self.upload_template, None), u8::from(persist));
        self.with_query(url, scope)
    }

    pub fn download_url(&self, blob_id: &BlobId, scope: Scope) -> String {
        self.with_query(self.fill(&self.download_template, Some(blob_id)), scope)
    }

    pub fn done_url(&self, blob_id: &BlobId, scope: Scope) -> String {
        self.with_query(self.fill(&self.done_template, Some(blob_id)), scope)
    }

    /// Uploads already encrypted data and returns the blob ID.
    pub async fn upload(&self, encrypted: Vec<u8>, scope: Scope, persist: bool) -> anyhow::Result<BlobId> {
        let form = reqwest::multipart::Form::new().part(
            "blob",
            reqwest::multipart::Part::bytes(encrypted)
                .file_name("blob")
                .mime_str("application/octet-stream")?,
        );
        let response = self
            .http
            .post(self.upload_url(scope, persist))
            .header("user-agent", Self::user_agent())
            .header("accept", "text/plain")
            .multipart(form)
            .send()
            .await
            .context("Blob upload request failed")?;
        if response.status() != reqwest::StatusCode::OK {
            bail!("Could not upload blob, status {}", response.status());
        }
        parse_blob_id(response.text().await?.trim()).context("Blob server returned an invalid blob ID")
    }

    /// Downloads the (still encrypted) blob.
    pub async fn download(&self, blob_id: &BlobId, scope: Scope) -> anyhow::Result<Vec<u8>> {
        let response = self
            .http
            .get(self.download_url(blob_id, scope))
            .header("user-agent", Self::user_agent())
            .header("accept", "application/octet-stream")
            .send()
            .await
            .context("Blob download request failed")?;
        match response.status() {
            reqwest::StatusCode::OK => Ok(response.bytes().await?.to_vec()),
            reqwest::StatusCode::NOT_FOUND => bail!("Blob not found (expired or already deleted)"),
            status => bail!("Could not download blob, status {status}"),
        }
    }

    /// Marks a blob as downloaded.
    pub async fn done(&self, blob_id: &BlobId, scope: Scope) -> anyhow::Result<()> {
        let response = self
            .http
            .post(self.done_url(blob_id, scope))
            .header("user-agent", Self::user_agent())
            .send()
            .await
            .context("Blob done request failed")?;
        if response.status() != reqwest::StatusCode::NO_CONTENT {
            bail!("Could not mark blob as done, status {}", response.status());
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Test vectors from Threema Desktop
    /// (`apps/desktop/src/test/mocha/common/data/device-group-key-derivation-test-vectors.ts`).
    #[test]
    fn path_key_matches_desktop_vectors() {
        for (dgk, dgpk) in [
            (
                "1b35ed7e1ba9993171fe4a7eed30c2831905c3a583616d61e93782da900bf8ba",
                "60c0ed9098902c0b6093be4a819bf344900bc7473504ccdb61004b1b58aa2233",
            ),
            (
                "7cf1c4847fb32d6c3702747018d0cccdc2f724c115bfca1036ae6208d2b7c68c",
                "2b59e83e5a93ce4a09eeb4db91ec30e63cc3f173385742dd4a27ef83e5bef4f3",
            ),
        ] {
            let dgk: [u8; 32] = HEXLOWER.decode(dgk.as_bytes()).unwrap().try_into().unwrap();
            assert_eq!(HEXLOWER.encode(&crypto::device_group_path_key(&dgk)), dgpk);
        }
    }

    fn client(device_group_id: [u8; 32]) -> BlobClient {
        BlobClient {
            http: reqwest::Client::new(),
            upload_template: "https://blob.example/{deviceGroupIdPrefix4}/{deviceGroupIdPrefix8}/upload".to_owned(),
            download_template: "https://blob.example/{deviceGroupIdPrefix8}/{blobId}".to_owned(),
            done_template: "https://blob.example/{deviceGroupIdPrefix8}/{blobId}/done".to_owned(),
            device_group_id,
            device_id: 0x0102_0304_0506_0708,
        }
    }

    #[test]
    fn urls_are_filled_like_desktop() {
        let mut dgid = [0xab_u8; 32];
        dgid[0] = 0x0a; // needs a leading zero
        let client = client(dgid);
        let blob_id = [0x05_u8; 16];

        let upload = client.upload_url(Scope::Public, false);
        assert!(upload.starts_with("https://blob.example/0/0a/upload?persist=0&deviceId=0807060504030201&deviceGroupId=0aabab"), "{upload}");
        assert!(upload.ends_with("&scope=public"), "{upload}");

        let download = client.download_url(&blob_id, Scope::Local);
        assert!(download.starts_with(&format!("https://blob.example/0a/{}?deviceId=", "05".repeat(16))), "{download}");
        assert!(download.ends_with("&scope=local"), "{download}");

        let done = client.done_url(&blob_id, Scope::Public);
        assert!(done.contains(&format!("/0a/{}/done?deviceId=", "05".repeat(16))), "{done}");
    }

    #[test]
    fn blob_encryption_roundtrip() {
        let key = [7_u8; 32];
        let sealed = crypto::secretbox_seal(&key, &FILE_NONCE, b"image").unwrap();
        assert_eq!(crypto::secretbox_open(&key, &FILE_NONCE, &sealed).unwrap(), b"image");
        assert!(crypto::secretbox_open(&key, &THUMBNAIL_NONCE, &sealed).is_err());
    }
}
