# TabNG – modern message window for Miranda NG

*English · [Deutsch](README.de.md)*

> **AI notice:** this plugin was created with AI assistance (Claude, Anthropic) as a
> **scaffold**. Every source file carries a corresponding comment. The code is not a
> finished product: it must be reviewed, completed, built with MSVC and tested by
> responsible developers (see "Verification status" and "Open issues").

TabNG replaces the classic message window (TabSRMM, StdMsg, Scriver). The layout follows
modern chat apps:

```
┌──────────────────┬──────────────────────────────────────────┐
│ Chats            │ (●) Name                     🕓   ⋮      │  HeaderBar
│ [🔍 Search     ] ├──────────────────────────────────────────┤
│ (●) Anna   12:41 │               ┌ Today ┐                  │
│     See you  ②   │  ┌─────────────────┐                     │
│ (●) Team   11:02 │  │ Hello! 12:40    │                     │  MessageView
│     You: ok  ×   │  └─────────────────┘   ┌──────────────┐  │
│                  │                        │ Hi 12:41 ✓✓  │  │
│  ChatListView    │                        └──────────────┘  │
│                  ├──────────────────────────────────────────┤
│                  │ [ Type a message …                ]  (➤) │  Composer
└──────────────────┴──────────────────────────────────────────┘
```

Everything is drawn with **Direct2D and DirectWrite** (part of Windows). There is **no**
dependency on RichEdit (for the log), IEView, Internet Explorer, WebView2, Chromium or
any other browser engine. Avatars are converted into Direct2D bitmaps via WIC (also part
of Windows).

## Adding it to the Miranda NG source tree

1. Apply the patch in the root folder (`git apply TabNG-komplett.patch`). It creates
   `plugins/TabNG` and adds the project to `bin15`–`bin18/mir_full.sln`.
   The "trailing whitespace" warnings only concern the CRLF line endings of the
   langpacks and are harmless.
2. Open the solution (e.g. `bin15/mir_full.sln`); the project is in the same folder as
   TabSRMM and Scriver.
3. Build Release x64 → `Plugins\TabNG.dll`.
4. In Miranda NG **disable TabSRMM, StdMsg and Scriver** – TabNG declares `MIID_SRMM`
   and is mutually exclusive with the other message modules.
5. Langpacks: `langpacks/english/Plugins/TabNG.txt` (English template) and
   `langpacks/german/Plugins/TabNG.txt` (German) – in the format produced by `lpgen`.

Requirements: Windows 7 SP1 with Platform Update or newer. Colour emoji and the dark
title bar need Windows 10, rounded window corners Windows 11.

## Features

| Area | Implementation |
|---|---|
| Window | One main window for all chats; size/position and width of the chat list are saved; the splitter can be moved with the mouse; DPI aware (per monitor) |
| Chat list (left) | Avatar (picture or initials on a coloured circle), name, time, preview of the last message, "typing…", unread counter, × on hover to close, middle click closes, right click = contact menu + "Close chat", search box filters by name |
| Header | Avatar, name, status or "typing…"; buttons "History" (opens the history module) and "⋮" (contact menu); clicking the name opens the contact details |
| Log | Bubbles with tail, grouping, day separators (Today/Yesterday/weekday/date), timestamp inside the bubble, ticks for pending 🕓 / sent ✓ / delivered ✓✓ / read ✓✓ (blue) / error, clickable links, colour emoji, background pattern, overlay scrollbar, smooth scrolling, "jump to bottom" button with counter of new messages, older messages are loaded when scrolling up, only the visible area is drawn |
| Text selection | Select text with the mouse inside one or across several bubbles (also captions), double click selects a word, Shift+click extends, Ctrl+C copies, Ctrl+A selects all loaded messages; dragging above/below the log scrolls |
| Quotes / replies | Replies show the quoted message above the text (author + up to three lines). Recognised: Threema's `> quote #<id>` line and `DBEVENTINFO::szReplyId`; the id is looked up with `db_event_getById` (as stored, upper case, or as decimal number in both byte orders). A click on the quote jumps to the original message (older history is loaded if necessary) |
| Context menu | Copy (the selection if there is one), copy link, quote (via `Srmm_Quote`), send again on errors |
| Input | Rounded field, grows up to 6 lines, placeholder text, smiley button, send button, draft per chat (kept in the DB across restarts), typing notification to the protocol |
| Smileys | Text smileys such as `:)`, `:-D`, `;)`, `<3` are replaced by emoji while typing; the smiley button opens an emoji picker (see below) |
| Sending | Like TabSRMM: `PSS_MESSAGE` → `ME_PROTO_ACK` → `ME_MSG_PRECREATEEVENT` → `db_event_replace`; 60 s timeout |
| File sending | Drop one or more files (not folders) onto the active chat's header, log or input to open the standard file-send dialog; protocol and online status permitting |
| Events | `ME_DB_EVENT_ADDED/EDITED/DELETED/DELIVERED`, `ME_PROTO_CONTACTISTYPING`, `ME_PROTO_ACK`, `RemoteRead` setting (read receipt), status changes, avatar changes – all forwarded to the UI thread with `PostMessage` |
| No window open | Sound + flashing icon in the contact list (`Srmm_AddEvent`), opened via `MS_MSG_READMESSAGE`; optional automatic opening |
| Hidden groups | Incoming events do not automatically open hidden group contacts. Already-open sessions still update; the core may unhide a group on a highlight. |
| Metacontacts | Events of subcontacts are assigned to the metacontact |
| Colour scheme | Light / dark / same as Windows (switches live with the system setting) |
| Options | *Options → Message sessions → TabNG*: colour scheme, font size, seconds, Enter sends, open automatically, replace text smileys, number of loaded messages |

### Keyboard shortcuts

| Key | Action |
|---|---|
| Enter | Send (Shift+Enter = new line; can be switched to Ctrl+Enter) |
| Ctrl+Tab / Ctrl+Shift+Tab | next / previous chat |
| Ctrl+W | close chat |
| PgUp / PgDn | scroll the log (also while typing) |
| Ctrl+A | select all (input box), or all loaded messages when the log has the focus |
| Ctrl+C | copy the selected text of the log (also from the input box if nothing is selected there) |
| Esc (log) | clear the selection and go back to the input box |

## What was taken from TabSRMM

Not the code of the log or the container, but the **interfaces and flows**: service
names (`MS_MSG_SENDMESSAGE(W)`, `MS_MSG_READMESSAGE`, `MS_MSG_TYPINGMESSAGE`), the send
flow from `sendqueue.cpp` (ACK, `hevPreCreate`, `db_event_replace`), the handling of new
events from `mim.cpp` (`MessageEventAdded`) and the contact menu item "&Message". TabNG
deliberately does **not** use `CSrmmBaseDialog`, because that base class requires
RichEdit controls for the log and the input box.

## Structure

| File | Contents |
|---|---|
| `src/main.cpp` | Plugin entry, services, hooks, dispatcher window (thread switch) |
| `src/errors.*` | Error messages, SEH guard for all entry points |
| `src/filesec.*` | Security checks for files, virus scan, safe opening |
| `src/media.*` | Background checks, image previews, audio duration, audio player |
| `src/viewer.cpp` | Image viewer |
| `src/emoji.*`, `src/emoji_data.h` | Text smiley replacement, emoji picker, emoji tables (generated) |
| `src/chat.cpp` | Mandatory binding to the group chat API of the core |
| `src/mainwnd.*` | Main window, layout, session management, event distribution |
| `src/session.*` | Chat session: loading from the DB, sending/ACK, delivery state, draft, typing |
| `src/d2d.*` | Direct2D/DirectWrite/WIC factories, base class `D2DWindow`, avatar cache |
| `src/chatlist.cpp` | Chat list on the left |
| `src/header.cpp` | Header |
| `src/messageview.cpp` | Log with bubbles |
| `src/composer.cpp` | Input area |
| `src/theme.*` | Light/dark colour schemes, dark title bar |
| `src/options.cpp` | Options page |
| `src/utils.cpp` | Time/date formatting, initials, clipboard |

## Delivery and read receipts

Own messages show their state at the bottom right of the bubble:

| Symbol | Meaning | Source |
|---|---|---|
| 🕓 | handed over to the protocol, no answer yet | `PSS_MESSAGE` |
| ✓ grey | sent – the server accepted the message | `ME_PROTO_ACK` (success), event in the database |
| ✓✓ grey | delivered to the recipient's device | `db_event_delivered()` → `ME_DB_EVENT_DELIVERED` |
| ✓✓ blue | read by the recipient | contact setting `RemoteRead` (DWORD, protocol module) = last own event that was read |

The core only fires `ME_DB_EVENT_DELIVERED`, it does not store anything. TabNG therefore
writes the JSON field `"dlv": 1` into the own event (`db_event_setJson`) so the double tick
survives a restart. `RemoteRead` is cumulative: every own message up to this event (or, if it
is not loaded, up to its time) is shown as read.

A protocol only has to call `db_event_delivered()` for a delivery receipt and set `RemoteRead`
for a read receipt. WhatsApp and Threema need small patches for this (separate commits).
In group chats the first receipt of any member counts.

## Smileys and emoji

* **Text smileys** are replaced by Unicode emoji when the word ends, i.e. when a space,
  line break or punctuation mark follows, and when sending: `:)` `:-)` → 🙂, `:(` → 🙁,
  `:D` → 😃, `;)` → 😉, `:P` → 😛, `:O` → 😮, `:*` → 😘, `:'(` → 😢, `:|` → 😐, `:/` → 😕,
  `>:(` → 😠, `O:)` → 😇, `B-)` → 😎, `^^` → 😊, `xD` → 😆, `<3` → ❤️, `</3` → 💔,
  `(y)` → 👍 and a few more (table in `src/emoji_data.h`). Only whole words are replaced,
  so URLs or `:Daniel` stay untouched; text pasted from the clipboard is not changed.
  The replacement can be switched off in the options.
* The **smiley button** left of the input field opens an emoji picker above it: tabs for
  recently used, smileys, people, nature, food, activities, objects and symbols, scrolling
  with the mouse wheel. A click inserts the emoji at the cursor; the picker stays open for
  more emoji and closes with Esc, a click outside or the button.
* Emoji are sent as plain Unicode characters, so every protocol and client can show them.
  The log draws them in colour (Segoe UI Emoji). In the input box the emoji are painted
  in colour over the EDIT control (Direct2D DC render target, Windows 8.1+). The emoji
  tables are generated with
  escapes (`\U0001F642`), because the projects are compiled without `/utf-8`.

## Files, images and audio

File events (`EVENTTYPE_FILE`) are shown as bubbles of their own:

* **Images** (PNG, JPEG, GIF – first frame, BMP, WebP): preview inside the bubble (max.
  330 DIP, EXIF orientation is applied), time and ticks lie on top of the picture. A click
  opens the **image viewer** over the main window (Esc or a click next to the picture
  closes it; right click: open with the default program, show in folder).
* **Audio** (MP3, OGG/Opus, M4A, WAV, FLAC): play/pause button, progress bar (click to
  seek), duration. Playback via Media Foundation (Media Engine, audio only).
* **Other files**: card with icon (colour by risk), name, size and state.
* **Cloud files** are **never downloaded automatically** – only after a click
  (`Srmm_DownloadOfflineFile` with `OFD_DOWNLOAD`, never `OFD_RUN`). Progress as a ring.
* Context menu: download, open, open with the default program, show in folder, save as,
  copy file name; warnings are shown at the top of the menu.

### Security checks (`src/filesec.cpp`, `src/media.cpp`)

| Stage | Check |
|---|---|
| Name | Hidden direction characters (RTLO trick), invisible characters, double extensions (`invoice.pdf.exe`), many spaces before the extension, trailing dots/spaces, path components. Dangerous types from an own list **and** Windows' `AssocIsDangerous()` (programs, scripts, shortcuts, ISO/VHD, Office with macros, CHM …). Only the sanitised name is displayed. |
| Content | The first bytes are checked: Windows program (`MZ`), shortcut, script/HTA ⇒ **dangerous, whatever the file is called**. Previews only if extension **and** content are a supported image/audio format. |
| Virus scan | Every incoming file goes through `IAttachmentExecute::Save()`: Windows runs the installed virus scanner (e.g. Defender) and writes the *Mark of the Web* (Internet zone, without contact or server data). Blocked/removed files are shown as "Blocked". If the file cannot be scanned, there is no preview. |
| Opening | TabNG **never** opens dangerous or blocked files. Everything else goes through `IAttachmentExecute::CheckPolicy/Prompt/Execute` – Windows policies and warnings apply; for documents, archives and unknown types Windows always asks. |
| Previews | Worker thread with SEH guard; the file is read into memory once (max. 30 MB) and exactly these bytes are checked and decoded; max. 50 megapixels or 20,000 px per side; only decoders from Microsoft (WIC vendor check), no third-party codecs; the container format must match the detected format. |
| Audio | Only after the virus scan and only for detected formats, max. 100 MB. |
| Other | No network paths (UNC), no symlinks/reparse points, no folders. The worker thread holds a reference to the DLL so that a slow scan during shutdown cannot cause a crash. |

**Limits – please decide consciously:**

* Protection against malware depends on the installed virus scanner. Without a
  registered scanner Windows only writes the Mark of the Web.
* Image and audio decoders run inside the Miranda process. Media Foundation may also
  load third-party codecs for audio. The strongest next step would be a separate,
  restricted helper process (AppContainer/low integrity) for decoding.
* "Save as" is handled by the core; TabNG's checks only apply there when the file is
  opened through TabNG.
* Animated GIFs show only the first frame; videos, HEIC and SVG get no preview (SVG can
  contain scripts).

## Error handling

All entry points of TabNG – window procedures, hooks, services, the subclassed input
control – run through an SEH guard (`src/errors.cpp`). An access violation or similar
fault no longer terminates Miranda, instead it:

* produces an error message with location, exception code and `module+offset` (as a
  popup if a popup plugin is installed, otherwise as a message box; every message only
  once, at most five message boxes per session) and writes it to the TabNG log,
* switches the affected area into an error state with a notice; a click tries again.

In addition, failed Direct2D/DirectWrite calls report their HRESULT, and send errors
(protocol cannot send, server rejects the message, timeout) are shown in the context menu
of the message and as a notice. If Direct2D is missing, the plugin stays loaded (the core
keeps a pointer to its chat settings) and reports an error when a chat is opened.

Limitations: the project is built without C++ exception handling (`/EH` off). After a
caught exception the destructors of the interrupted functions do not run, so resources
may leak. That is why the message asks for a restart. Stack overflows and breakpoints are
deliberately not caught.

## Verification status

* All source files were **syntax checked without errors** with MinGW-w64 (GCC 13,
  `-std=c++17`, `-D_WINDOWS`, without `-fpermissive`) against the current Miranda NG
  headers. The SEH guard (`__try/__except`) is only active with MSVC and was therefore not
  checked. A copy of the headers needed adjustments for this (`typename` in `m_gui.h`,
  a forward declaration in `m_string.h`, an MSVC-specific template in `m_protoint.h`);
  the plugin itself did not.
* `mfmediaengine.h` is missing in MinGW; a substitute declaration was used for the check,
  so the Media Engine code was only checked against that declaration.
* All texts in the source code (comments, UI, messages) are English; the German UI comes
  from the langpack. This README exists in English (`README.md`) and German
  (`README.de.md`).
* **Not** built with MSVC, **not** linked, **not** tested at runtime.

## Open issues (for further development)

1. **Group chats**: rooms are opened like contacts (`ShowRoom` -> `MS_MSG_SENDMESSAGEW`) and
   their history is read from the database; messages are sent via `Chat_SendUserMessage`
   and appear once the protocol stores them. Not implemented yet: nick list, room
   topic/status events, author name above file messages.
2. **Input box**: currently a standard EDIT control (not RichEdit) under a Direct2D
   surface; colour emoji are painted over it. A fully custom-drawn field needs TSF
   (Text Services Framework) for IME, undo and accessibility – a bigger effort, plan it as
   a separate stage.
3. **Text selection in the log**: mouse only (no keyboard selection), quote boxes and
   sender names are not part of the selection. **Replies** are only displayed; sending a
   reply in the Threema format is not implemented yet.
4. **Protocols without ACK** (`SMODE_NOACK` in TabSRMM, `PSS_MESSAGE` returning 0):
   behaviour to be clarified, currently the timeout applies.
5. **SmileyAdd packs** (custom smiley images), emoji search and skin tones, a **file attachment button**,
   **replies/reactions** (`szReplyId`, `ME_DB_EVENT_REACTION`), **editing/deleting** own
   messages, animated GIFs, video previews, helper process for decoding.
6. **SRMM button bar** (`Srmm_GetNthButton`) and **status icons** of other plugins,
   **`ME_MSG_WINDOWEVENT`** for plugins like Typing Notify, Popups, Send Later, multisend.
7. **Accessibility**: UI Automation provider for the custom-drawn areas.
8. **Performance** with very long logs: text layouts are cached per message; with tens of
   thousands of loaded messages, layouts outside the visible area may have to be released.
9. Sessions are bound to the window – after closing it the chat list is empty (drafts are
   kept). Optional: restore open chats on startup.
