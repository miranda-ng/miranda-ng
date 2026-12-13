/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - binding to the group chat API of the core (mir_app)
//
// Every SRMM plugin must call Chat_CustomizeApi() while loading. In
// ME_SYSTEM_MODULESLOADED the core calls LoadChatIcons() -> LoadMsgLogBitmaps(), which
// accesses g_Settings, which is only set by Chat_CustomizeApi(). Without this call
// Miranda crashes on startup with an access violation in mir_app.
// The core also calls g_chatApi.ShowRoom and g_chatApi.DbEventIsShown without a
// null check - both must be set.
//
// Reference: src/core/stdmsg/src/chat_manager.cpp (Load_ChatModule).
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

// must be static (i.e. zero-initialised): the core already reads the fields
// in Chat_CustomizeApi(), before ReloadSettings() fills them
static GlobalLogSettingsBase g_chatSettings;

// a room is opened exactly like a contact: as a session in the chat list
static void ShowRoom(SESSION_INFO *si)
{
	if (si && si->hContact)
		CallService(MS_MSG_SENDMESSAGEW, si->hContact, 0);
}

static bool DbEventIsShown(const DB::EventInfo &dbei)
{
	return dbei.isSrmm();
}

void Chat_Load()
{
	CHAT_MANAGER_INITDATA data = {
		&g_chatSettings,
		sizeof(MODULEINFO),
		(wchar_t *)LPGENW("Message sessions") L"/" LPGENW("Chat module"),
		FONTMODE_SKIP,   // TabNG has no own font for a RichEdit input box
		&g_plugin
	};
	Chat_CustomizeApi(&data);

	g_chatApi.ShowRoom = ShowRoom;
	g_chatApi.DbEventIsShown = DbEventIsShown;

	g_chatApi.ReloadSettings();
}
