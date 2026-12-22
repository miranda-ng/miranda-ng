/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - modern message window for Miranda NG
//
// Layout like modern chat apps: chat list on the left, log on the right,
// input box at the bottom. Everything is drawn with Direct2D/DirectWrite only -
// no RichEdit for the log, no IEView, no browser engine.
//
// Concepts (service names, event hooks, send flow) follow TabSRMM.
//
// AI NOTICE: this source code was created with AI assistance (Claude, Anthropic) as a
// scaffold. It must be reviewed, completed and tested by responsible developers
// before use (see the list of open issues in README.md).
//
// This program is free software; you can redistribute it and/or modify it under the
// terms of the GNU General Public License as published by the Free Software Foundation;
// either version 2 of the License, or (at your option) any later version.
/////////////////////////////////////////////////////////////////////////////////////////

#pragma once

#define NOMINMAX

// Windows
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <time.h>
#include <math.h>
#include <cmath>
#include <shlwapi.h>
#include <shlobj.h>
#include <shobjidl.h>

// Direct2D / DirectWrite / WIC - part of Windows, no browser dependency
#include <d2d1_1.h>
#include <d2d1_1helper.h>
#include <dwrite.h>
#include <wincodec.h>

#include <vector>
#include <memory>
#include <algorithm>
#include <map>

// Miranda NG
#include <newpluginapi.h>
#include <m_avatars.h>
#include <m_chat_int.h>
#include <m_clist.h>
#include <m_clistint.h>
#include <m_contacts.h>
#include <m_database.h>
#include <m_file.h>
#include <m_gui.h>
#include <m_history.h>
#include <m_icolib.h>
#include <m_imgsrvc.h>
#include <m_json.h>
#include <m_langpack.h>
#include <m_message.h>
#include <m_metacontacts.h>
#include <m_options.h>
#include <m_popup.h>
#include <m_protocols.h>
#include <m_protosvc.h>
#include <m_skin.h>
#include <m_srmm_int.h>
#include <m_userinfo.h>
#include <m_utils.h>

#include "resource.h"
#include "version.h"

#define MODULENAME "TabNG"

/////////////////////////////////////////////////////////////////////////////////////////
// Plugin

struct CMPlugin : public PLUGIN<CMPlugin>
{
	CMOption<uint8_t>  iTheme;          // 0 = system, 1 = light, 2 = dark
	CMOption<bool>     bEnterSends;
	CMOption<bool>     bAutoPopup;
	CMOption<bool>     bShowSeconds;
	CMOption<uint16_t> iHistoryCount;   // events loaded when a chat is opened
	CMOption<uint16_t> iFontSize;       // point size of the log text
	CMOption<uint16_t> iSidebarWidth;   // width of the chat list in DIP
	CMOption<bool>     bEmojiReplace;   // replace text smileys like :) with emoji while typing

	CMPlugin();

	int Load() override;
	int Unload() override;
};

/////////////////////////////////////////////////////////////////////////////////////////
// internal window messages (forwarding into the UI thread)

#define WM_NG_FIRST         (WM_USER + 0x400)
#define WM_NG_EVENTADDED    (WM_NG_FIRST + 1)  // wParam = hContact, lParam = hDbEvent
#define WM_NG_EVENTEDITED   (WM_NG_FIRST + 2)  // wParam = hContact, lParam = hDbEvent
#define WM_NG_EVENTDELETED  (WM_NG_FIRST + 3)  // wParam = hContact, lParam = hDbEvent
#define WM_NG_DELIVERED     (WM_NG_FIRST + 4)  // wParam = hContact, lParam = hDbEvent
#define WM_NG_TYPING        (WM_NG_FIRST + 5)  // wParam = hContact, lParam = seconds (0 = off)
#define WM_NG_ACK           (WM_NG_FIRST + 6)  // lParam = NgAck* (freed by the receiver)
#define WM_NG_OPEN          (WM_NG_FIRST + 7)  // wParam = hContact, lParam = wchar_t* initial text (mir_free) or 0
#define WM_NG_CONTACTCHANGED (WM_NG_FIRST + 8) // wParam = hContact (status/nick changed)
#define WM_NG_REMOTEREAD    (WM_NG_FIRST + 9)  // wParam = hContact, lParam = hDbEvent
#define WM_NG_AVATAR        (WM_NG_FIRST + 10) // wParam = hContact
#define WM_NG_OPTIONS       (WM_NG_FIRST + 11) // options changed
#define WM_NG_ERROR         (WM_NG_FIRST + 12) // wParam = notice only, lParam = wchar_t* text (mir_free)
#define WM_NG_MEDIA         (WM_NG_FIRST + 13) // lParam = MediaResult* (freed by the receiver)
#define WM_NG_AUDIO         (WM_NG_FIRST + 14) // wParam = MF_MEDIA_ENGINE_EVENT, lParam = HRESULT on error
#define WM_NG_HIDDENGROUPEVENT (WM_NG_FIRST + 15) // wParam = hContact, lParam = hDbEvent

struct NgAck
{
	MCONTACT hContact;
	int      iSendId;
	int      result;
	CMStringA szMsgId;   // server id of the message (if supplied)
	CMStringW wszError;  // error message for ACKRESULT_FAILED
};

extern HWND g_hwndDispatcher;
extern bool g_bD2DReady;        // false if Direct2D/DirectWrite could not be initialised

/////////////////////////////////////////////////////////////////////////////////////////
// Project headers

#include "errors.h"
#include "d2d.h"
#include "theme.h"
#include "filesec.h"
#include "media.h"
#include "session.h"
#include "views.h"
#include "emoji.h"
#include "mainwnd.h"

// chat.cpp
void Chat_Load();

// options.cpp
int OptionsInitialise(WPARAM, LPARAM);

// utils.cpp
CMStringW FormatTime(time_t ts, bool bSeconds);
CMStringW FormatDay(time_t ts);
bool      IsSameDay(time_t a, time_t b);
CMStringW GetInitials(const wchar_t *pwszName);
uint32_t  ColorFromString(const wchar_t *pwszName);
COLORREF  ToColorRef(uint32_t rgb);
void      CopyTextToClipboard(HWND hwnd, const wchar_t *pwszText);

// receipts: the core only fires ME_DB_EVENT_DELIVERED, TabNG keeps the state in the
// JSON part of the own event so the double tick survives a restart
#define JSON_DELIVERED "dlv"
bool      IsEventDelivered(const DB::EventInfo &dbei);
void      StoreDelivered(MEVENT hEvent);
