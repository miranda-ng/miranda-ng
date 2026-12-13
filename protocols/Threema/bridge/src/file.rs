// SPDX-License-Identifier: AGPL-3.0-only
// Copyright © 2026 Miranda NG team
// AI-assisted (Claude, Anthropic). Based on libthreema (Threema GmbH, AGPL-3.0-only).
//
// File messages (CSP E2E type `0x17`, photos and other files), as in Threema Desktop
// (`common/network/structbuf/validate/csp/e2e/file.ts`, `common/network/protocol/task/csp/common.ts`).
//
// The message body is UTF-8 JSON that references the encrypted file (and an optional thumbnail)
// on the blob server. Both blobs are encrypted with the same random key; the file uses the nonce
// `0…01`, the thumbnail `0…02`.
//
// libthreema does not support file messages yet, so they are handled here.

use std::path::{Path, PathBuf};

use anyhow::{Context as _, anyhow, bail};
use data_encoding::{HEXLOWER, HEXLOWER_PERMISSIVE};
use serde::{Deserialize, Deserializer, Serialize};

use crate::{
    blob::{self, BlobClient, Scope},
    crypto,
    events::{Event, EventSink},
};

/// Maximum file size accepted by Threema.
pub const MAX_FILE_SIZE: u64 = 100 * 1024 * 1024;

/// Maximum width / height of a thumbnail (same as Threema Desktop).
const THUMBNAIL_MAX_SIZE: u32 = 512;

/// CSP E2E message type of a file message.
pub const FILE_MESSAGE_TYPE: u8 = 0x17;

fn deserialize_size<'de, D: Deserializer<'de>>(deserializer: D) -> Result<u64, D::Error> {
    // Some clients encode the size as a floating point number.
    let value = serde_json::Number::deserialize(deserializer)?;
    value
        .as_u64()
        .or_else(|| value.as_f64().filter(|size| *size >= 0.0).map(|size| size as u64))
        .ok_or_else(|| serde::de::Error::custom("invalid file size"))
}

/// JSON body of a file message.
#[derive(Debug, Clone, PartialEq, Serialize, Deserialize)]
pub struct FileJson {
    /// Rendering type: 0 = file, 1 = media, 2 = sticker.
    #[serde(rename = "j", default)]
    pub rendering_type: u32,
    /// Deprecated rendering type (for older clients).
    #[serde(rename = "i", default, skip_serializing_if = "Option::is_none")]
    pub deprecated_rendering_type: Option<u32>,
    /// Blob encryption key (hex).
    #[serde(rename = "k")]
    pub key: String,
    /// File blob ID (hex).
    #[serde(rename = "b")]
    pub blob_id: String,
    /// Media type of the file.
    #[serde(rename = "m")]
    pub media_type: String,
    #[serde(rename = "n", default, skip_serializing_if = "Option::is_none")]
    pub file_name: Option<String>,
    #[serde(rename = "s", deserialize_with = "deserialize_size")]
    pub size: u64,
    /// Thumbnail blob ID (hex).
    #[serde(rename = "t", default, skip_serializing_if = "Option::is_none")]
    pub thumbnail_blob_id: Option<String>,
    /// Media type of the thumbnail (default `image/jpeg`).
    #[serde(rename = "p", default, skip_serializing_if = "Option::is_none")]
    pub thumbnail_media_type: Option<String>,
    #[serde(rename = "d", default, skip_serializing_if = "Option::is_none")]
    pub caption: Option<String>,
    #[serde(rename = "c", default, skip_serializing_if = "Option::is_none")]
    pub correlation_id: Option<String>,
    /// Metadata (e.g. `w`/`h` for images).
    #[serde(rename = "x", default, skip_serializing_if = "Option::is_none")]
    pub metadata: Option<serde_json::Value>,
}

impl FileJson {
    pub fn parse(body: &[u8]) -> anyhow::Result<Self> {
        serde_json::from_slice(body).context("Invalid file message JSON")
    }

    fn key_bytes(&self) -> anyhow::Result<[u8; 32]> {
        HEXLOWER_PERMISSIVE
            .decode(self.key.as_bytes())
            .context("Blob key is not hex")?
            .try_into()
            .map_err(|_| anyhow!("Blob key has wrong length"))
    }

    /// File name to display / store (generated from the media type if missing).
    pub fn display_name(&self, id: u64) -> String {
        match self.file_name.as_deref().map(sanitize_file_name) {
            Some(name) if !name.is_empty() => name,
            _ => format!("threema-{id:016x}.{}", extension_for(&self.media_type)),
        }
    }
}

// --- Media types ---------------------------------------------------------------------------

const MEDIA_TYPES: &[(&str, &str)] = &[
    ("jpg", "image/jpeg"),
    ("jpeg", "image/jpeg"),
    ("png", "image/png"),
    ("gif", "image/gif"),
    ("webp", "image/webp"),
    ("bmp", "image/bmp"),
    ("heic", "image/heic"),
    ("mp4", "video/mp4"),
    ("mov", "video/quicktime"),
    ("mp3", "audio/mpeg"),
    ("m4a", "audio/mp4"),
    ("aac", "audio/aac"),
    ("ogg", "audio/ogg"),
    ("opus", "audio/ogg"),
    ("pdf", "application/pdf"),
    ("txt", "text/plain"),
    ("zip", "application/zip"),
];

pub fn media_type_for(path: &Path) -> &'static str {
    let extension = path
        .extension()
        .and_then(|extension| extension.to_str())
        .map(str::to_ascii_lowercase)
        .unwrap_or_default();
    MEDIA_TYPES
        .iter()
        .find(|(candidate, _)| *candidate == extension)
        .map_or("application/octet-stream", |(_, media_type)| media_type)
}

fn extension_for(media_type: &str) -> &'static str {
    MEDIA_TYPES
        .iter()
        .find(|(_, candidate)| candidate.eq_ignore_ascii_case(media_type))
        .map_or("bin", |(extension, _)| extension)
}

/// Removes characters that are not allowed in Windows file names (and path separators).
pub fn sanitize_file_name(name: &str) -> String {
    let name: String = name
        .chars()
        .map(|character| match character {
            '<' | '>' | ':' | '"' | '/' | '\\' | '|' | '?' | '*' => '_',
            character if character.is_control() => '_',
            character => character,
        })
        .collect();
    let name = name.trim().trim_matches('.').trim();
    // Limit the length (characters, not bytes), keep the extension
    if name.chars().count() <= 120 {
        return name.to_owned();
    }
    let (stem, extension) = match name.rsplit_once('.') {
        Some((stem, extension)) if extension.chars().count() <= 10 => (stem, format!(".{extension}")),
        _ => (name, String::new()),
    };
    format!("{}{extension}", stem.chars().take(110).collect::<String>())
}

/// Returns a path in `dir` for `name` that does not exist yet.
fn unique_path(dir: &Path, name: &str) -> PathBuf {
    let candidate = dir.join(name);
    if !candidate.exists() {
        return candidate;
    }
    let (stem, extension) = match name.rsplit_once('.') {
        Some((stem, extension)) => (stem, format!(".{extension}")),
        None => (name, String::new()),
    };
    (1..)
        .map(|counter| dir.join(format!("{stem} ({counter}){extension}")))
        .find(|path| !path.exists())
        .expect("Infinite iterator")
}

// --- Receiving -----------------------------------------------------------------------------

/// Everything needed by the background tasks.
#[derive(Clone)]
pub struct FileContext {
    pub blob: BlobClient,
    pub sink: EventSink,
    pub download_dir: PathBuf,
}

/// A file message whose file must be downloaded.
pub struct ReceivedFile {
    /// `in` or `out` (sent by another own device).
    pub direction: &'static str,
    pub peer: String,
    pub id: u64,
    pub created_at: u64,
    pub json: FileJson,
}

impl ReceivedFile {
    /// Blob scope for download and done (see Threema Desktop `BlobDownloadScope`): files of
    /// incoming messages come from the public blob server, files sent by another own device
    /// are only mirrored within the device group.
    fn scope(&self) -> Scope {
        if self.direction == "in" { Scope::Public } else { Scope::Local }
    }
}

/// Downloads, decrypts and stores the file, then emits [`Event::File`].
pub async fn download(context: FileContext, file: ReceivedFile) {
    let result = download_inner(&context, &file).await;
    let (path, error) = match result {
        Ok(path) => (Some(path.to_string_lossy().into_owned()), None),
        Err(error) => {
            context.sink.log("warn", format!("File {:016x} could not be downloaded: {error:#}", file.id));
            (None, Some(format!("{error:#}")))
        },
    };
    context.sink.emit(&Event::File {
        direction: file.direction,
        peer: file.peer.clone(),
        id: file.id.to_string(),
        created_at: file.created_at,
        file_name: file.json.display_name(file.id),
        media_type: file.json.media_type.clone(),
        size: file.json.size,
        caption: file.json.caption.clone().filter(|caption| !caption.is_empty()),
        path,
        error,
    });
}

async fn download_inner(context: &FileContext, file: &ReceivedFile) -> anyhow::Result<PathBuf> {
    if file.json.size > MAX_FILE_SIZE {
        bail!("File too large ({} bytes)", file.json.size);
    }
    let blob_id = blob::parse_blob_id(&file.json.blob_id)?;
    let key = file.json.key_bytes()?;
    let scope = file.scope();

    let encrypted = context.blob.download(&blob_id, scope).await?;
    let data = crypto::secretbox_open(&key, &blob::FILE_NONCE, &encrypted).context("File could not be decrypted")?;

    let dir = context.download_dir.join(sanitize_file_name(&file.peer));
    std::fs::create_dir_all(&dir).with_context(|| format!("Folder {} could not be created", dir.display()))?;
    let path = unique_path(&dir, &file.json.display_name(file.id));
    std::fs::write(&path, &data).with_context(|| format!("File {} could not be written", path.display()))?;
    context.sink.log(
        "info",
        format!("File {:016x} stored ({} bytes, {})", file.id, data.len(), file.json.media_type),
    );

    // Tell the blob server that the blob has been downloaded (errors are not critical)
    if let Err(error) = context.blob.done(&blob_id, scope).await {
        context.sink.log("warn", format!("Blob done request failed: {error:#}"));
    }
    Ok(path)
}

// --- Sending -------------------------------------------------------------------------------

struct PreparedBlobs {
    json_without_ids: FileJson,
    file: Vec<u8>,
    thumbnail: Option<Vec<u8>>,
}

/// Creates a JPEG thumbnail (max. 512 px) and returns it with the original dimensions.
fn make_thumbnail(data: &[u8]) -> anyhow::Result<(Vec<u8>, u32, u32)> {
    let image = image::load_from_memory(data).context("Image could not be decoded")?;
    let (width, height) = (image.width(), image.height());
    let thumbnail = if width > THUMBNAIL_MAX_SIZE || height > THUMBNAIL_MAX_SIZE {
        image.thumbnail(THUMBNAIL_MAX_SIZE, THUMBNAIL_MAX_SIZE)
    } else {
        image
    };
    let mut jpeg = Vec::new();
    thumbnail
        .to_rgb8()
        .write_to(&mut std::io::Cursor::new(&mut jpeg), image::ImageFormat::Jpeg)
        .context("Thumbnail could not be encoded")?;
    Ok((jpeg, width, height))
}

/// Reads the file, creates the thumbnail (images only) and encrypts both (blocking).
fn prepare_blobs(path: &Path, caption: Option<String>) -> anyhow::Result<PreparedBlobs> {
    let data = std::fs::read(path).with_context(|| format!("File {} could not be read", path.display()))?;
    let size = u64::try_from(data.len())?;
    if size == 0 {
        bail!("File is empty");
    }
    if size > MAX_FILE_SIZE {
        bail!("File too large ({size} bytes, max. {MAX_FILE_SIZE})");
    }
    let media_type = media_type_for(path);
    let file_name = path
        .file_name()
        .map(|name| name.to_string_lossy().into_owned())
        .filter(|name| !name.is_empty());

    let key: [u8; 32] = rand::random();

    // Images are sent as media (with thumbnail and dimensions) if they can be decoded,
    // everything else as a plain file.
    let image = media_type
        .starts_with("image/")
        .then(|| make_thumbnail(&data))
        .and_then(Result::ok);
    let (rendering_type, thumbnail, metadata) = match image {
        Some((thumbnail, width, height)) => (
            1,
            Some(crypto::secretbox_seal(&key, &blob::THUMBNAIL_NONCE, &thumbnail)?),
            Some(serde_json::json!({ "w": width, "h": height })),
        ),
        None => (0, None, None),
    };

    Ok(PreparedBlobs {
        json_without_ids: FileJson {
            rendering_type,
            deprecated_rendering_type: Some(rendering_type),
            key: HEXLOWER.encode(&key),
            blob_id: String::new(),
            media_type: media_type.to_owned(),
            file_name,
            size,
            thumbnail_blob_id: None,
            thumbnail_media_type: thumbnail.as_ref().map(|_| "image/jpeg".to_owned()),
            caption: caption.filter(|caption| !caption.is_empty()),
            correlation_id: None,
            metadata,
        },
        file: crypto::secretbox_seal(&key, &blob::FILE_NONCE, &data)?,
        thumbnail,
    })
}

/// Encrypts and uploads the file (and thumbnail) and returns the message body (JSON).
pub async fn prepare_upload(context: &FileContext, path: PathBuf, caption: Option<String>) -> anyhow::Result<Vec<u8>> {
    let prepared = tokio::task::spawn_blocking(move || prepare_blobs(&path, caption))
        .await
        .map_err(|error| anyhow!("File preparation aborted: {error}"))??;

    // Like Threema Desktop for contact messages: scope "public", not persistent
    let mut json = prepared.json_without_ids;
    if let Some(thumbnail) = prepared.thumbnail {
        let thumbnail_id = context.blob.upload(thumbnail, Scope::Public, false).await?;
        json.thumbnail_blob_id = Some(HEXLOWER.encode(&thumbnail_id));
    }
    let blob_id = context.blob.upload(prepared.file, Scope::Public, false).await?;
    json.blob_id = HEXLOWER.encode(&blob_id);
    context.sink.log(
        "info",
        format!("File uploaded ({} bytes, {})", json.size, json.media_type),
    );
    Ok(serde_json::to_vec(&json)?)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_desktop_file_json() {
        let json = FileJson::parse(
            br#"{"j":1,"i":1,"k":"0101010101010101010101010101010101010101010101010101010101010101",
                "b":"02020202020202020202020202020202","m":"image/jpeg","n":"photo.jpg","s":1234.0,
                "t":"03030303030303030303030303030303","d":"Caption","x":{"w":800,"h":600},"z":true}"#,
        )
        .unwrap();
        assert_eq!(json.rendering_type, 1);
        assert_eq!(json.size, 1234);
        assert_eq!(json.file_name.as_deref(), Some("photo.jpg"));
        assert_eq!(json.caption.as_deref(), Some("Caption"));
        assert_eq!(json.key_bytes().unwrap(), [1; 32]);
        assert_eq!(blob::parse_blob_id(&json.blob_id).unwrap(), [2; 16]);
        assert!(json.thumbnail_media_type.is_none());
    }

    #[test]
    fn minimal_json_and_generated_name() {
        let json = FileJson::parse(br#"{"k":"00","b":"00","m":"image/png","s":1}"#).unwrap();
        assert_eq!(json.rendering_type, 0);
        assert_eq!(json.display_name(0xab), "threema-00000000000000ab.png");
    }

    #[test]
    fn serialised_json_omits_empty_fields() {
        let json = FileJson {
            rendering_type: 0,
            deprecated_rendering_type: Some(0),
            key: "aa".to_owned(),
            blob_id: "bb".to_owned(),
            media_type: "application/pdf".to_owned(),
            file_name: Some("a.pdf".to_owned()),
            size: 3,
            thumbnail_blob_id: None,
            thumbnail_media_type: None,
            caption: None,
            correlation_id: None,
            metadata: None,
        };
        assert_eq!(
            serde_json::to_string(&json).unwrap(),
            r#"{"j":0,"i":0,"k":"aa","b":"bb","m":"application/pdf","n":"a.pdf","s":3}"#
        );
    }

    #[test]
    fn file_names_are_sanitised() {
        assert_eq!(sanitize_file_name("..\\evil/name?.jpg"), "_evil_name_.jpg");
        assert_eq!(sanitize_file_name(" photo.jpg "), "photo.jpg");
        let long = format!("{}.jpeg", "x".repeat(200));
        let short = sanitize_file_name(&long);
        assert!(short.ends_with(".jpeg") && short.chars().count() == 115, "{short}");
        assert_eq!(media_type_for(Path::new("C:\\a\\B.JPG")), "image/jpeg");
        assert_eq!(media_type_for(Path::new("noext")), "application/octet-stream");
    }

    #[test]
    fn image_gets_thumbnail_and_dimensions() {
        let dir = std::env::temp_dir().join(format!("tb-file-test-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("test.png");
        image::RgbImage::from_pixel(1024, 300, image::Rgb([200, 10, 10])).save(&path).unwrap();

        let prepared = prepare_blobs(&path, Some("Hi".to_owned())).unwrap();
        let json = &prepared.json_without_ids;
        assert_eq!(json.rendering_type, 1);
        assert_eq!(json.media_type, "image/png");
        assert_eq!(json.metadata, Some(serde_json::json!({"w": 1024, "h": 300})));
        assert_eq!(json.thumbnail_media_type.as_deref(), Some("image/jpeg"));

        let key: [u8; 32] = HEXLOWER.decode(json.key.as_bytes()).unwrap().try_into().unwrap();
        let file = crypto::secretbox_open(&key, &blob::FILE_NONCE, &prepared.file).unwrap();
        assert_eq!(file, std::fs::read(&path).unwrap());
        let thumbnail = crypto::secretbox_open(&key, &blob::THUMBNAIL_NONCE, &prepared.thumbnail.unwrap()).unwrap();
        let thumbnail = image::load_from_memory(&thumbnail).unwrap();
        assert_eq!((thumbnail.width(), thumbnail.height()), (512, 150));

        // A plain file has no thumbnail
        let text = dir.join("notes.txt");
        std::fs::write(&text, b"hello").unwrap();
        let prepared = prepare_blobs(&text, None).unwrap();
        assert_eq!(prepared.json_without_ids.rendering_type, 0);
        assert!(prepared.thumbnail.is_none());

        assert_eq!(unique_path(&dir, "notes.txt"), dir.join("notes (1).txt"));
        let _ = std::fs::remove_dir_all(&dir);
    }
}
