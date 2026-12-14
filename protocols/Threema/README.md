# Threema protocol for Miranda NG

> **AI-assisted (Claude, Anthropic).** The code was written with AI assistance; every file carries
> a corresponding header comment. Built and tested with Visual Studio 2026.

The plugin attaches Miranda NG to an existing Threema account as an **additional device** - exactly
the way Threema Desktop 2.0 does (multi-device protocol). The protocol logic comes from
**libthreema**, the Rust library located in the repository
[threema-ch/threema-desktop](https://github.com/threema-ch/threema-desktop) under
`packages/libthreema-wasm/libs/libthreema`.

## Architecture

```
Miranda NG -- Threema.dll (C++) --C ABI--> threema_bridge.lib (Rust) --> libthreema
                |                               |
                | JSON events <-----------------+  own thread + Tokio runtime
                |                               +- rendezvous/join (device linking, QR code)
                |                               +- D2M  (WebSocket to the mediator)
                |                               +- CSP  (chat server, tunnelled through the mediator)
                |                               +- CSP E2E (encryption/decryption, reflection)
                |                               +- blob mirror (HTTPS, encrypted files/photos)
```

| Path | Contents |
|---|---|
| `src/` | Miranda plugin (status, contacts, messages, linking dialog, options) |
| `bridge/` | Rust bridge with C interface (`include/threema_bridge.h`) |
| `bridge/src/link.rs` | Linking: rendezvous as RID, join protocol (`EssentialData`), registration at the mediator |
| `bridge/src/session.rs` | Session: D2M + CSP proxy, leader role, reflection, transactions, sending/receiving |
| `bridge/src/file.rs` | File/photo messages (JSON body, thumbnails, download/upload) |
| `bridge/src/blob.rs` | Blob mirror client (upload, download, done) and blob encryption nonces |
| `bridge/src/emoji.rs` | Confirmation emoji for linking (generated from Threema Desktop) |
| `bridge/src/crypto.rs` | Key derivations that libthreema only provides crate-internally |
| `libthreema/` | fetched via `fetch_libthreema.cmd` (not checked in) |

The flows follow Threema Desktop (`apps/desktop/src/common/dom/backend/join.ts`,
`.../network/protocol/rendezvous.ts`, `.../network/protocol/layer-3-codec.ts`).

## Features

Implemented:

- Link a device via QR code (Threema app -> Settings -> Threema 2.0 for Desktop / linked devices),
  including the confirmation step with three emoji (same images and mapping as Threema Desktop)
- Import contacts from the app (`EssentialData`) and contact synchronisation from other devices
- Receive 1:1 text messages - directly from the chat server (as leader) and reflected by other devices
- Send 1:1 text messages (reflect -> CSP -> reflect "sent"), delivery acknowledgement in Miranda
- Messages sent on other devices appear in the history
- Receive photos and other files (1:1) - directly as leader and reflected by other devices; files
  sent from the phone appear in the history as well. They are stored in
  `%miranda_userdata%\<account>\Files\<Threema ID>\` and shown in the message window.
- Send photos and other files (1:1, max. 100 MB) via Miranda's file transfer / drag & drop; images
  are sent as media with a JPEG thumbnail (max. 512 px) and their dimensions, the description is
  sent as caption
- Delivery and read receipts of the other side for own messages (`db_event_delivered()` and the
  contact setting `RemoteRead`, shown as grey / blue double ticks e.g. by TabNG); read receipts
  sent by another own device mark the incoming message as read
- Typing indicator (incoming), add a contact by Threema ID (directory lookup + sync)
- Automatic reconnect

Not implemented: groups, voice messages as such (they are received as audio files), stickers
(received as images), profile pictures, sending read receipts,
forward secrecy, calls, Threema Work/OnPrem, persistent nonce storage (per session only),
import of the nonces from `EssentialData`.

## Building (Windows)

Prerequisites:

- Visual Studio as usual for Miranda NG
- Rust (stable >= 1.94) with the targets `x86_64-pc-windows-msvc` and/or `i686-pc-windows-msvc`
  (`rustup target add x86_64-pc-windows-msvc i686-pc-windows-msvc`)
- `protoc` (Protocol Buffers compiler) in `PATH` or via the environment variable `PROTOC`
- Git

Installing Rust (provides `cargo`): download and run `rustup-init.exe` from https://rustup.rs
(or `winget install Rustlang.Rustup`) and keep the default MSVC toolchain. Restart Visual Studio
afterwards and check in a new command prompt that `cargo --version` works. For 32-bit builds also
run `rustup target add i686-pc-windows-msvc`.

Without rustup, the standalone `.msi` or `.tar.xz` from
https://forge.rust-lang.org/infra/other-installation-methods.html also works (64-bit only unless
you install the i686 package as well). When using the `.tar.xz` archive, copy the contents of its
folders `rustc`, `cargo` and `rust-std-x86_64-pc-windows-msvc` into one folder (e.g.
`D:\Tools\rust`) and add `D:\Tools\rust\bin` to `PATH`; `cargo` alone is not enough.

Steps:

1. Run `protocols\Threema\fetch_libthreema.cmd` (fetches libthreema in a fixed version).
2. Add `Threema.vcxproj` to the Miranda solution and build it. The pre-build step runs
   `cargo build --release --target ...` in the `bridge` folder.
   Alternatively CMake: enable the line `add_subdirectory(Threema)` in `protocols/CMakeLists.txt`.
3. `Threema.dll` is then located in the plugin output folder as usual.

Updating the sources: the project detects changes by file **content** (SHA-256), not only by
timestamp, because files unpacked from a ZIP archive may carry timestamps that are older than the
last build. "Rebuild" additionally cleans the Rust bridge (`cargo clean -p threema-bridge`).

Tests of the Rust bridge (also run on Linux):

```
cd protocols/Threema/bridge
cargo test
```

Among other things, the tests check the key derivation against the test vectors of Threema Desktop
and that libthreema's own receive path correctly decrypts the messages created by the plugin
(also in multi-device mode with reflection).

## Status icons

`proto_threema/Proto_Threema.vcxproj` builds the status icon pack `Icons\proto_Threema.dll`
(project `Proto_Threema` in `mir_icons.sln`). Threema has no presence, so it only contains
Online (resource ID 104) and Offline (105), matching Miranda's core status icon IDs. The icons are
original, neutral padlock symbols, not the Threema logo. To use other icons, replace
`proto_threema/res/Online.ico` and `Offline.ico` (16x16, 32x32 and 48x48, 32-bit) - provided
their use is permitted.

## Testing

1. Create a new account of type "Threema" in Miranda.
2. In the account settings choose "Link device..." (or simply go online).
3. Scan the QR code with the Threema app. Miranda then shows three emoji; confirm on the phone
   that they match the images shown there.
4. After the transfer the account connects; contacts appear in the group "Threema".

Please use a **test account** only: the plugin registers a real device in the device group of your
account. To remove it, choose "Unlink" in Miranda **and** delete the device in the app.

Optional diagnostic log: set the setting `BridgeLogFile` (string, in the account module) to a file
path. Caution: the log may contain Threema IDs.

## Security and privacy

- The device profile contains the **private client key** of the Threema ID and the device group key.
  It is stored in the setting `PasswordProfile`; Miranda stores settings with the prefix `password`
  encrypted. Without a database password this protection is limited.
- Server addresses are not stored in the plugin but taken from the libthreema configuration.
- TLS via the Windows certificate system (SChannel via `native-tls`). Miranda Netlib proxies are
  **not** used by the bridge.

## License

| Part | License |
|---|---|
| Plugin (`src/`, `res/`), status icons (`proto_threema/`), C interface header (`bridge/include/`) | GPL-2.0-or-later (like Miranda NG) |
| Rust bridge (`bridge/`) | AGPL-3.0-only (based on libthreema and on flows/data from Threema Desktop) |
| libthreema (fetched, not checked in) | AGPL-3.0-only, Threema GmbH |

`Threema.dll` statically links the Rust bridge and libthreema. The resulting binary as a whole is
therefore distributed under the terms of the **GNU AGPL v3**. This combination is permitted because
the plugin's own code is "GPL version 2 or (at your option) any later version" and GPLv3/AGPLv3
explicitly allow combining their works (section 13 of each). Please check with the Miranda NG
maintainers whether AGPL components are acceptable in the repository (this is not legal advice).

## Known limitations

- libthreema is still work in progress according to its own TODOs (e.g. `LIB-16`, `LIB-51`); the
  bridge implements missing parts (transaction/reflection flow, outgoing messages) itself and works
  around three libthreema issues (mediator server group, offset of reflected envelopes, missing
  leading zero of the `{deviceGroupIdPrefix8}` URL placeholder).
- Errors in the middle of a flow lead to a reconnect; a message may then arrive twice or not at all.
- Nonces are only kept per session (Threema Desktop stores them persistently).
- libthreema does not know file messages yet: as leader the bridge decrypts incoming messages of
  type `0x17` itself before libthreema would discard them, reflects them and acknowledges them. No
  delivery receipt is sent for received files.
- Received files are downloaded only once; if the local file is deleted it cannot be fetched again.
  Uploads cannot be cancelled.
