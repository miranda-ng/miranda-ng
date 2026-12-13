// SPDX-License-Identifier: AGPL-3.0-only
// Copyright © 2026 Miranda NG team
// AI-assisted (Claude, Anthropic). Based on libthreema (Threema GmbH, AGPL-3.0-only).
//
// Cryptographic helpers that libthreema only provides crate-internally. The derivations
// correspond 1:1 to `libthreema/lib/src/common/keys.rs`:
//
// - CSP E2E key: X25519 + HSalsa20 (NaCl `crypto_box_beforenm`)
// - Message-Metadata-Key (MMK): BLAKE2b-256-MAC(key = Shared Secret, salt = "mm", personal = "3ma-csp")
// - Device-Group-Reflect-Key (DGRK): BLAKE2b-256-MAC(key = DGK, salt = "r", personal = "3ma-mdev")

use anyhow::{Context as _, anyhow};
use blake2::{Blake2bMac, digest::{FixedOutput as _, consts::U32}};

type Blake2bMac256 = Blake2bMac<U32>;
use crypto_secretbox::{KeyInit as _, XSalsa20Poly1305, aead::Aead as _};
use rand::Rng as _;
use salsa20::cipher::{consts::U10, generic_array::GenericArray};

/// Length of a nonce (XSalsa20).
pub const NONCE_LENGTH: usize = 24;

/// Derives the shared key of two identities (NaCl box beforenm).
pub fn csp_e2e_shared_key(client_key: &[u8; 32], public_key: &[u8; 32]) -> [u8; 32] {
    let secret = x25519_dalek::StaticSecret::from(*client_key);
    let shared = secret.diffie_hellman(&x25519_dalek::PublicKey::from(*public_key));
    let key = salsa20::hsalsa::<U10>(GenericArray::from_slice(shared.as_bytes()), &GenericArray::default());
    key.into()
}

fn blake2b_mac256(key: &[u8], salt: &[u8], personal: &[u8]) -> [u8; 32] {
    Blake2bMac256::new_with_salt_and_personal(Some(key), salt, personal)
        .expect("BLAKE2b parameters are valid")
        .finalize_fixed()
        .into()
}

/// Message metadata key from the shared key.
pub fn message_metadata_key(shared_key: &[u8; 32]) -> [u8; 32] {
    blake2b_mac256(shared_key, b"mm", b"3ma-csp")
}

/// Device group path key (DGPK, secret part) from the device group key.
pub fn device_group_path_key(device_group_key: &[u8; 32]) -> [u8; 32] {
    blake2b_mac256(device_group_key, b"p", b"3ma-mdev")
}

/// Device group reflect key from the device group key.
pub fn device_group_reflect_key(device_group_key: &[u8; 32]) -> [u8; 32] {
    blake2b_mac256(device_group_key, b"r", b"3ma-mdev")
}

/// Encrypts `plaintext` with XSalsa20-Poly1305 and the given nonce.
pub fn secretbox_seal(key: &[u8; 32], nonce: &[u8; NONCE_LENGTH], plaintext: &[u8]) -> anyhow::Result<Vec<u8>> {
    XSalsa20Poly1305::new(key.into())
        .encrypt(nonce.into(), plaintext)
        .map_err(|_| anyhow!("Encryption failed"))
}

/// Decrypts `ciphertext` with XSalsa20-Poly1305 and the given nonce.
pub fn secretbox_open(key: &[u8; 32], nonce: &[u8; NONCE_LENGTH], ciphertext: &[u8]) -> anyhow::Result<Vec<u8>> {
    XSalsa20Poly1305::new(key.into())
        .decrypt(nonce.into(), ciphertext)
        .map_err(|_| anyhow!("Decryption failed"))
}

/// Encrypts with a random nonce and prepends the nonce (format of D2D envelopes).
pub fn secretbox_seal_nonce_ahead(key: &[u8; 32], plaintext: &[u8]) -> anyhow::Result<Vec<u8>> {
    let nonce = random_nonce();
    let mut out = nonce.to_vec();
    out.extend(secretbox_seal(key, &nonce, plaintext)?);
    Ok(out)
}

/// Decrypts data in the format `nonce || ciphertext`.
pub fn secretbox_open_nonce_ahead(key: &[u8; 32], data: &[u8]) -> anyhow::Result<Vec<u8>> {
    let (nonce, ciphertext) = data
        .split_at_checked(NONCE_LENGTH)
        .context("Data shorter than a nonce")?;
    let nonce: [u8; NONCE_LENGTH] = nonce.try_into().expect("Length checked");
    secretbox_open(key, &nonce, ciphertext)
}

/// Random nonce.
pub fn random_nonce() -> [u8; NONCE_LENGTH] {
    rand::thread_rng().r#gen()
}

/// PKCS#7 padding for a CSP E2E container: 1-255 random bytes, total length at least 32.
pub fn pkcs7_pad(data: &mut Vec<u8>) {
    let mut padding_length: u8 = rand::thread_rng().gen_range(1..=255);
    let min_total = 32usize;
    if data.len() + usize::from(padding_length) < min_total {
        padding_length = u8::try_from(min_total - data.len()).unwrap_or(u8::MAX);
    }
    data.extend(std::iter::repeat_n(padding_length, usize::from(padding_length)));
}

/// Removes PKCS#7 padding.
pub fn pkcs7_unpad(data: &[u8]) -> anyhow::Result<&[u8]> {
    let padding_length = usize::from(*data.last().context("Empty container")?);
    if padding_length == 0 || padding_length > data.len() {
        return Err(anyhow!("Invalid padding"));
    }
    Ok(&data[..data.len() - padding_length])
}

/// Encodes a protobuf message with random padding (field `padding`, tag 1),
/// analogous to `encode_to_vec_padded` in libthreema.
///
/// `set_padding` sets the padding field of the message.
pub fn encode_padded<M: prost::Message>(
    mut message: M,
    minimum_total_length: usize,
    maximum_padding_length: u16,
    set_padding: impl Fn(&mut M, Vec<u8>),
) -> Vec<u8> {
    let mut padding_length = usize::from(rand::thread_rng().gen_range(0..maximum_padding_length));
    let message_length = message.encoded_len();
    if message_length + padding_length < minimum_total_length {
        padding_length = minimum_total_length - message_length;
    }
    set_padding(&mut message, vec![0_u8; padding_length]);
    message.encode_to_vec()
}

#[cfg(test)]
mod tests {
    use super::*;

    /// Checks our beforenm derivation against the reference implementation (crypto_box).
    #[test]
    fn shared_key_matches_crypto_box() {
        use crypto_box::{SalsaBox, SecretKey, aead::Aead as _};

        let alice: [u8; 32] = rand::thread_rng().r#gen();
        let bob: [u8; 32] = rand::thread_rng().r#gen();
        let bob_public = *x25519_dalek::PublicKey::from(&x25519_dalek::StaticSecret::from(bob)).as_bytes();

        let key = csp_e2e_shared_key(&alice, &bob_public);
        let nonce = random_nonce();
        let ours = secretbox_seal(&key, &nonce, b"hello threema").unwrap();

        let reference = SalsaBox::new(&crypto_box::PublicKey::from(bob_public), &SecretKey::from(alice))
            .encrypt((&nonce).into(), &b"hello threema"[..])
            .unwrap();
        assert_eq!(ours, reference);
    }

    /// Test vectors from Threema Desktop
    /// (`apps/desktop/src/test/mocha/common/data/device-group-key-derivation-test-vectors.ts`).
    #[test]
    fn reflect_key_matches_desktop_vectors() {
        use data_encoding::HEXLOWER;
        for (dgk, dgrk) in [
            (
                "1b35ed7e1ba9993171fe4a7eed30c2831905c3a583616d61e93782da900bf8ba",
                "a4bf34ff67ed3b731a2aa6e023335f7eba6c914e877da3d15bff41d84f7f75f8",
            ),
            (
                "7cf1c4847fb32d6c3702747018d0cccdc2f724c115bfca1036ae6208d2b7c68c",
                "fa33785f528439c2bfd9b7220ff03ebca919c1c127aca91878f2038b65a79c73",
            ),
        ] {
            let dgk: [u8; 32] = HEXLOWER.decode(dgk.as_bytes()).unwrap().try_into().unwrap();
            assert_eq!(HEXLOWER.encode(&device_group_reflect_key(&dgk)), dgrk);
        }
    }

    #[test]
    fn padding_roundtrip() {
        for len in [0usize, 1, 31, 32, 200] {
            let mut data = vec![7_u8; len];
            pkcs7_pad(&mut data);
            assert!(data.len() >= 32);
            assert_eq!(pkcs7_unpad(&data).unwrap().len(), len);
        }
    }

    #[test]
    fn nonce_ahead_roundtrip() {
        let key = [3_u8; 32];
        let sealed = secretbox_seal_nonce_ahead(&key, b"envelope").unwrap();
        assert_eq!(secretbox_open_nonce_ahead(&key, &sealed).unwrap(), b"envelope");
    }
}
