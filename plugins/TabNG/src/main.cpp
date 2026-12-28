/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - plugin entry, services and event hooks
//
// Services as in TabSRMM (msgs.cpp): MS_MSG_SENDMESSAGE(W), MS_MSG_READMESSAGE,
// MS_MSG_TYPINGMESSAGE. All hooks forward their work through a message window to the
// UI thread, because database and protocol events may arrive from any
// thread.
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

CMPlugin g_plugin;
HWND g_hwndDispatcher = nullptr;
bool g_bD2DReady = false;
static HGENMENU g_hMenuItem = nullptr;

static const wchar_t DISPATCHER_CLASS[] = L"TabNG_Dispatcher";

/////////////////////////////////////////////////////////////////////////////////////////

PLUGININFOEX pluginInfoEx =
{
	sizeof(PLUGININFOEX),
	__PLUGIN_NAME,
	PLUGIN_MAKE_VERSION(__MAJOR_VERSION, __MINOR_VERSION, __RELEASE_NUM, __BUILD_NUM),
	__DESCRIPTION,
	__AUTHOR,
	__COPYRIGHT,
	__AUTHORWEB,
	UNICODE_AWARE,
	// {37EB7EF5-41F4-4FA7-8CC9-8319DEC7D251}
	{ 0x37eb7ef5, 0x41f4, 0x4fa7, { 0x8c, 0xc9, 0x83, 0x19, 0xde, 0xc7, 0xd2, 0x51 } }
};

CMPlugin::CMPlugin() :
	PLUGIN<CMPlugin>(MODULENAME, pluginInfoEx),
	iTheme(MODULENAME, "Theme", 0),
	bEnterSends(MODULENAME, "EnterSends", true),
	bAutoPopup(MODULENAME, "AutoPopup", false),
	bShowSeconds(MODULENAME, "ShowSeconds", false),
	iHistoryCount(MODULENAME, "HistoryCount", 50),
	iFontSize(MODULENAME, "FontSize", 11),
	iSidebarWidth(MODULENAME, "SidebarWidth", 340),
	bEmojiReplace(MODULENAME, "EmojiReplace", true)
{}

// TabNG replaces the message window -> mutually exclusive with StdMsg/TabSRMM/Scriver
extern "C" __declspec(dllexport) const MUUID MirandaInterfaces[] = { MIID_SRMM, MIID_LAST };

/////////////////////////////////////////////////////////////////////////////////////////
// find the session for a contact (also via metacontacts)

ChatSession* FindSessionForContact(MCONTACT hContact)
{
	auto *pWnd = CMainWindow::Get();
	if (pWnd == nullptr)
		return nullptr;

	if (auto *p = pWnd->FindSession(hContact))
		return p;

	if (MCONTACT hMeta = db_mc_getMeta(hContact))
		return pWnd->FindSession(hMeta);
	return nullptr;
}

/////////////////////////////////////////////////////////////////////////////////////////
// incoming event for which no chat is open yet

static void HandleEventWithoutSession(MCONTACT hContact, MEVENT hEvent)
{
	DB::EventInfo dbei(hEvent, false);
	if (!dbei || dbei.bSent || dbei.bRead || !dbei.isSrmm())
		return;

	if (dbei.eventType == EVENTTYPE_AUTHREQUEST || dbei.eventType == EVENTTYPE_ADDED)
		return;

	if (!dbei.isAlertable())
		return;

	// the core already notifies about group chat events (sound, popup, clist event) and knows the mute state
	bool bGroupChat = Contact::IsGroupChat(hContact);
	if (bGroupChat && Chat_IsMuted(hContact))
		return;

	if (!bGroupChat)
		Skin_PlaySound("AlertMsg");

	auto *pWnd = CMainWindow::Get();
	if (pWnd || g_plugin.bAutoPopup) {
		// add the chat to the list, but do not steal the focus
		pWnd = CMainWindow::GetOrCreate();
		if (pWnd) {
			ChatSession *pSession = pWnd->OpenSession(hContact, pWnd->GetActive() == nullptr);
			if (!IsWindowVisible(pWnd->GetHwnd()))
				ShowWindow(pWnd->GetHwnd(), SW_SHOWNOACTIVATE);

			CMStringW wszSender;
			if (pSession && pSession->bGroupChat)
				if (ChatMessage *pMsg = pSession->FindEvent(hEvent))
					wszSender = pMsg->wszSender;
			if (wszSender.IsEmpty())
				wszSender = Clist_GetContactDisplayName(hContact);
			pWnd->NotifyIncoming(wszSender);
			return;
		}
	}

	// otherwise: hand the event to the contact list (flashing icon, MS_MSG_READMESSAGE opens)
	if (!bGroupChat)
		Srmm_AddEvent(hContact, hEvent);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Dispatcher (UI thread)

static LRESULT DispatcherImpl(void*, HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	MCONTACT hContact = (MCONTACT)wParam;
	auto *pWnd = CMainWindow::Get();

	switch (msg) {
	case WM_NG_EVENTADDED:
	case WM_NG_HIDDENGROUPEVENT:
		if (FindSessionForContact(hContact))
			pWnd->OnEventAdded(hContact, (MEVENT)lParam);
		else if (msg == WM_NG_EVENTADDED && hContact != 0 &&
			(!Contact::IsGroupChat(hContact) || !Contact::IsHidden(hContact)))
			HandleEventWithoutSession(hContact, (MEVENT)lParam);
		return 0;

	case WM_NG_EVENTEDITED:
		if (pWnd) pWnd->OnEventEdited(hContact, (MEVENT)lParam);
		return 0;

	case WM_NG_EVENTDELETED:
		if (pWnd) pWnd->OnEventDeleted(hContact, (MEVENT)lParam);
		return 0;

	case WM_NG_DELIVERED:
		StoreDelivered((MEVENT)lParam);
		if (pWnd) pWnd->OnDelivered(hContact, (MEVENT)lParam);
		return 0;

	case WM_NG_REMOTEREAD:
		if (pWnd) pWnd->OnRemoteRead(hContact, (MEVENT)lParam);
		return 0;

	case WM_NG_TYPING:
		if (pWnd) pWnd->OnTyping(hContact, (int)lParam);
		return 0;

	case WM_NG_ACK:
		{
			std::unique_ptr<NgAck> ack((NgAck *)lParam);
			if (pWnd) pWnd->OnAck(*ack);
		}
		return 0;

	case WM_NG_CONTACTCHANGED:
		if (pWnd) pWnd->OnContactChanged(hContact);
		return 0;

	case WM_NG_AVATAR:
		if (pWnd) pWnd->OnAvatarChanged(hContact);
		return 0;

	case WM_NG_OPTIONS:
		Theme_Reload();
		if (pWnd) pWnd->ApplyOptions();
		return 0;

	case WM_NG_OPEN:
		{
			ptrW wszInit((wchar_t *)lParam);
			if (auto *p = CMainWindow::GetOrCreate()) {
				p->OpenSession(hContact, true);
				ShowWindow(p->GetHwnd(), IsIconic(p->GetHwnd()) ? SW_RESTORE : SW_SHOW);
				SetForegroundWindow(p->GetHwnd());
				if (wszInit)
					p->InsertText(wszInit, false);
			}
		}
		return 0;

	case WM_NG_ERROR:
		ShowQueuedError((wchar_t *)lParam, wParam != 0);
		return 0;

	case WM_NG_MEDIA:
		{
			std::unique_ptr<MediaResult> res((MediaResult *)lParam);
			if (res->bFull)
				ImageViewer::OnMediaResult(*res);
			else if (pWnd)
				pWnd->OnMediaResult(*res);
		}
		return 0;

	case WM_NG_AUDIO:
		AudioPlayer::Get().OnEngineEvent((DWORD)wParam, lParam);
		if (pWnd)
			pWnd->View().Invalidate();
		return 0;

	case WM_SETTINGCHANGE:
		// system switched between light and dark
		if (lParam && !wcscmp((const wchar_t *)lParam, L"ImmersiveColorSet"))
			PostMessage(hwnd, WM_NG_OPTIONS, 0, 0);
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static LRESULT CALLBACK DispatcherWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	LRESULT res;
	if (GuardedCall("Dispatcher", DispatcherImpl, nullptr, hwnd, msg, wParam, lParam, res))
		return res;

	// the faulting message is dropped; free what it owned
	if (msg == WM_NG_ACK)
		delete (NgAck *)lParam;
	else if (msg == WM_NG_MEDIA)
		delete (MediaResult *)lParam;
	return 0;
}

/////////////////////////////////////////////////////////////////////////////////////////
// Hooks (any thread) -> PostMessage

static int OnDbEventAdded(WPARAM hContact, LPARAM hEvent)
{
	// The core may unhide a group on a highlight after this hook runs.
	UINT msg = (hContact && Contact::IsGroupChat(hContact) && Contact::IsHidden(hContact))
		? WM_NG_HIDDENGROUPEVENT : WM_NG_EVENTADDED;
	PostMessage(g_hwndDispatcher, msg, hContact, hEvent);
	return 0;
}

static int OnDbEventEdited(WPARAM hContact, LPARAM hEvent)
{
	PostMessage(g_hwndDispatcher, WM_NG_EVENTEDITED, hContact, hEvent);
	return 0;
}

static int OnDbEventDeleted(WPARAM hContact, LPARAM hEvent)
{
	PostMessage(g_hwndDispatcher, WM_NG_EVENTDELETED, hContact, hEvent);
	return 0;
}

static int OnDbEventDelivered(WPARAM hContact, LPARAM hEvent)
{
	PostMessage(g_hwndDispatcher, WM_NG_DELIVERED, hContact, hEvent);
	return 0;
}

static int OnContactIsTyping(WPARAM hContact, LPARAM nSecs)
{
	PostMessage(g_hwndDispatcher, WM_NG_TYPING, hContact, nSecs);
	return 0;
}

static int OnProtoAck(WPARAM, LPARAM lParam)
{
	auto *pAck = (ACKDATA *)lParam;
	if (pAck == nullptr || pAck->type != ACKTYPE_MESSAGE)
		return 0;

	// ACKDATA is only valid during the call -> send a copy to the UI thread
	auto *ack = new NgAck();
	ack->hContact = pAck->hContact;
	ack->iSendId = (int)(INT_PTR)pAck->hProcess;
	ack->result = pAck->result;
	if (pAck->lParam) {
		if (pAck->result == ACKRESULT_SUCCESS)
			ack->szMsgId = (const char *)pAck->lParam;
		else
			ack->wszError = (const wchar_t *)pAck->lParam;
	}
	if (!PostMessage(g_hwndDispatcher, WM_NG_ACK, 0, (LPARAM)ack))
		delete ack;
	return 0;
}

static int OnSettingChanged(WPARAM hContact, LPARAM lParam)
{
	if (hContact == 0)
		return 0;

	auto *cws = (DBCONTACTWRITESETTING *)lParam;
	if (!strcmp(cws->szSetting, "RemoteRead")) {
		if (cws->value.type == DBVT_DWORD)
			PostMessage(g_hwndDispatcher, WM_NG_REMOTEREAD, hContact, cws->value.dVal);
		return 0;
	}

	if (!strcmp(cws->szSetting, "Status") || !strcmp(cws->szSetting, "Nick") || !strcmp(cws->szSetting, "MyHandle"))
		PostMessage(g_hwndDispatcher, WM_NG_CONTACTCHANGED, hContact, 0);
	return 0;
}

static int OnAvatarChanged(WPARAM hContact, LPARAM)
{
	PostMessage(g_hwndDispatcher, WM_NG_AVATAR, hContact, 0);
	return 0;
}

static int OnPrebuildContactMenu(WPARAM hContact, LPARAM)
{
	bool bEnabled = false;
	if (char *szProto = Proto_GetBaseAccountName(hContact))
		if (!Contact::IsGroupChat(hContact, szProto))
			bEnabled = (CallProtoService(szProto, PS_GETCAPS, PFLAGNUM_1, 0) & PF1_IMSEND) != 0;

	Menu_ShowItem(g_hMenuItem, bEnabled);
	return 0;
}

static int OnPreShutdown(WPARAM, LPARAM)
{
	CMainWindow::DestroyInstance();
	AudioPlayer::Get().Shutdown();
	Media_Uninit();      // stop the file checks before the core shuts down
	return 0;
}

static int OnModulesLoaded(WPARAM, LPARAM)
{
	CMenuItem mi(&g_plugin);
	SET_UID(mi, 0x6daaadac, 0xd83d, 0x42ec, 0x90, 0x08, 0x96, 0x25, 0xe9, 0xf2, 0x34, 0xce);
	mi.position = -2000090000;
	mi.flags = CMIF_DEFAULT;
	mi.hIcolibItem = Skin_GetIconHandle(SKINICON_EVENT_MESSAGE);
	mi.name.a = LPGEN("&Message");
	mi.pszService = MS_MSG_SENDMESSAGEW;
	g_hMenuItem = Menu_AddContactMenuItem(&mi);
	return 0;
}

/////////////////////////////////////////////////////////////////////////////////////////
// Services

static INT_PTR OpenWorker(MCONTACT hContact, const wchar_t *pwszInit)
{
	if (hContact == 0)
		return 1;

	if (!g_bD2DReady) {
		ReportError(TranslateT("TabNG cannot open the message window because Direct2D/DirectWrite is not available on this system."));
		return 1;
	}

	PostMessage(g_hwndDispatcher, WM_NG_OPEN, hContact, (LPARAM)(pwszInit ? mir_wstrdup(pwszInit) : nullptr));
	return 0;
}

static INT_PTR svcSendMessage(WPARAM hContact, LPARAM lParam)
{
	return OpenWorker(hContact, lParam ? (const wchar_t *)_A2T((const char *)lParam) : nullptr);
}

static INT_PTR svcSendMessageW(WPARAM hContact, LPARAM lParam)
{
	return OpenWorker(hContact, (const wchar_t *)lParam);
}

static INT_PTR svcReadMessage(WPARAM, LPARAM lParam)
{
	auto *cle = (CLISTEVENT *)lParam;
	return cle ? OpenWorker(cle->hContact, nullptr) : 1;
}

static INT_PTR svcTypingMessage(WPARAM, LPARAM lParam)
{
	auto *cle = (CLISTEVENT *)lParam;
	return cle ? OpenWorker(cle->hContact, nullptr) : 1;
}

/////////////////////////////////////////////////////////////////////////////////////////

int CMPlugin::Load()
{
	// first: initialise the group chat API of the core (otherwise crash in mir_app!LoadMsgLogBitmaps).
	// From here on the plugin must stay loaded, because the core keeps a pointer to our settings.
	Chat_Load();

	// Without Direct2D the plugin stays loaded but refuses to open windows (with an error message)
	g_bD2DReady = D2D::Init();
	Media_Init();

	Theme_Reload();
	if (!CMainWindow::RegisterWndClass())
		ReportErrorSync(TranslateT("TabNG: the main window class could not be registered (error %u)."), GetLastError());

	WNDCLASSEXW wc = {};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = DispatcherWndProc;
	wc.hInstance = getInst();
	wc.lpszClassName = DISPATCHER_CLASS;
	RegisterClassExW(&wc);

	// invisible top-level window (not HWND_MESSAGE, so that WM_SETTINGCHANGE arrives)
	g_hwndDispatcher = CreateWindowExW(0, DISPATCHER_CLASS, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, getInst(), nullptr);
	if (g_hwndDispatcher == nullptr) {
		ReportErrorSync(TranslateT("TabNG: the internal dispatcher window could not be created (error %u). Incoming messages cannot be displayed."), GetLastError());
		g_bD2DReady = false;
	}

	// all entry points run through an exception guard (see errors.cpp)
	CreateServiceFunction(MS_MSG_SENDMESSAGE, SAFE_SERVICE(svcSendMessage));
	CreateServiceFunction(MS_MSG_SENDMESSAGEW, SAFE_SERVICE(svcSendMessageW));
	CreateServiceFunction(MS_MSG_READMESSAGE, SAFE_SERVICE(svcReadMessage));
	CreateServiceFunction(MS_MSG_TYPINGMESSAGE, SAFE_SERVICE(svcTypingMessage));

	HookEvent(ME_SYSTEM_MODULESLOADED, SAFE_HOOK(OnModulesLoaded));
	HookEvent(ME_SYSTEM_PRESHUTDOWN, SAFE_HOOK(OnPreShutdown));
	HookEvent(ME_DB_EVENT_ADDED, SAFE_HOOK(OnDbEventAdded));
	HookEvent(ME_DB_EVENT_EDITED, SAFE_HOOK(OnDbEventEdited));
	HookEvent(ME_DB_EVENT_DELETED, SAFE_HOOK(OnDbEventDeleted));
	HookEvent(ME_DB_EVENT_DELIVERED, SAFE_HOOK(OnDbEventDelivered));
	HookEvent(ME_DB_CONTACT_SETTINGCHANGED, SAFE_HOOK(OnSettingChanged));
	HookEvent(ME_PROTO_CONTACTISTYPING, SAFE_HOOK(OnContactIsTyping));
	HookEvent(ME_PROTO_ACK, SAFE_HOOK(OnProtoAck));
	HookEvent(ME_AV_AVATARCHANGED, SAFE_HOOK(OnAvatarChanged));
	HookEvent(ME_CLIST_PREBUILDCONTACTMENU, SAFE_HOOK(OnPrebuildContactMenu));
	HookEvent(ME_OPT_INITIALISE, SAFE_HOOK(OptionsInitialise));
	return 0;
}

int CMPlugin::Unload()
{
	CMainWindow::DestroyInstance();
	AudioPlayer::Get().Shutdown();
	Media_Uninit();
	Composer::CleanTempFiles();

	if (g_hwndDispatcher) {
		DestroyWindow(g_hwndDispatcher);
		g_hwndDispatcher = nullptr;
	}
	UnregisterClassW(DISPATCHER_CLASS, getInst());

	CMainWindow::UnregisterWndClass();
	D2D::Uninit();
	return 0;
}
