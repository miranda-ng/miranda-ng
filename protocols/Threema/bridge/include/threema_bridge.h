/*
 * SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright © 2026 Miranda NG team
 * AI-assisted (Claude, Anthropic).
 *
 * C interface of the Rust bridge (bridge/src/lib.rs) to libthreema.
 *
 * Contract:
 *  - All strings are UTF-8 and NUL-terminated.
 *  - Events arrive as JSON via `tb_event_cb` - from background threads of the bridge, the
 *    callback must therefore be thread-safe.
 *    The JSON pointer is only valid during the call.
 *  - `tb_stop` stops, waits for the thread and releases the handle. No callbacks occur
 *    afterwards. `tb_stop` must not be called from within the callback (deadlock).
 *
 * Event types ("type"): log, link_uri, link_connected, link_syncing, link_done, link_failed,
 * state, contact, message, message_out, message_sent, message_failed, file, file_sent,
 * file_failed, receipt, typing, unsupported, profile_update, error. For fields see bridge/src/events.rs.
 */

#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct TbHandle TbHandle;
typedef void (*tb_event_cb)(void *ctx, const char *json);

/* Version string (static). */
const char *tb_version(void);

/* Write the libthreema diagnostic log to a file. filter e.g. "info". 0 = ok. */
int tb_init_logging(const char *path, const char *filter);

/* Start linking. init_json: {"environment":"production","device_label":"Miranda NG"} */
TbHandle *tb_link_start(const char *init_json, tb_event_cb cb, void *ctx);

/* Start a session. init_json: {"profile":{...},"contacts":[...],"blocked":[...],"device_label":"...",
 *                              "download_dir":"<folder for received files>"} */
TbHandle *tb_session_start(const char *init_json, tb_event_cb cb, void *ctx);

/* Queue a text message; the message ID is written to *out_id. 0 = queued. */
int tb_session_send_text(TbHandle *handle, const char *to, const char *text, uint64_t *out_id);

/* Queue a file (sent as photo if it is an image); path and caption (may be NULL) are UTF-8.
 * The message ID is written to *out_id; the result arrives as file_sent / file_failed. 0 = queued. */
int tb_session_send_file(TbHandle *handle, const char *to, const char *path, const char *caption, uint64_t *out_id);

/* Add a contact by Threema ID (directory lookup). 0 = queued. */
int tb_session_add_contact(TbHandle *handle, const char *identity);

/* Stop and release. */
void tb_stop(TbHandle *handle);

#ifdef __cplusplus
}
#endif
