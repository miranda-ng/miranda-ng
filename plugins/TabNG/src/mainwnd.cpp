/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - main window
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

#define TIMER_HOUSEKEEPING 1

static const wchar_t MAINWND_CLASS[] = L"TabNG_Main";
static CMainWindow *g_pInstance = nullptr;

static LRESULT CALLBACK FileDropSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR dwRef)
{
	if (msg == WM_DROPFILES)
		return SendMessageW((HWND)dwRef, msg, wParam, lParam);

	if (msg == WM_NCDESTROY)
		RemoveWindowSubclass(hwnd, FileDropSubclassProc, 0);
	return DefSubclassProc(hwnd, msg, wParam, lParam);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Instance management

CMainWindow* CMainWindow::Get()
{
	return g_pInstance;
}

CMainWindow* CMainWindow::GetOrCreate()
{
	if (g_pInstance)
		return g_pInstance;

	if (!g_bD2DReady) {
		ReportError(TranslateT("TabNG cannot open the message window because Direct2D/DirectWrite is not available on this system."));
		return nullptr;
	}

	auto *p = new CMainWindow();
	g_pInstance = p;
	if (!p->Create()) {
		ReportError(TranslateT("TabNG: the message window could not be opened. See the previous messages or the log for details."));
		if (g_pInstance && p->m_hwnd)
			DestroyWindow(p->m_hwnd);   // WM_NCDESTROY deletes the object
		else if (g_pInstance)
			delete p;
		g_pInstance = nullptr;
	}
	return g_pInstance;
}

void CMainWindow::DestroyInstance()
{
	if (g_pInstance && g_pInstance->m_hwnd)
		DestroyWindow(g_pInstance->m_hwnd); // WM_NCDESTROY deletes the object
}

bool CMainWindow::RegisterWndClass()
{
	WNDCLASSEXW wc = {};
	wc.cbSize = sizeof(wc);
	wc.style = CS_DBLCLKS;
	wc.lpfnWndProc = StaticWndProc;
	wc.hInstance = g_plugin.getInst();
	wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
	wc.lpszClassName = MAINWND_CLASS;
	return RegisterClassExW(&wc) != 0;
}

void CMainWindow::UnregisterWndClass()
{
	UnregisterClassW(MAINWND_CLASS, g_plugin.getInst());
}

bool CMainWindow::Create()
{
	UINT dpi = GetWindowDpi(nullptr);
	int cx = MulDiv(1100, dpi, 96), cy = MulDiv(720, dpi, 96);

	m_hwnd = CreateWindowExW(WS_EX_APPWINDOW, MAINWND_CLASS, TranslateT("Chats"),
		WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, cx, cy,
		nullptr, nullptr, g_plugin.getInst(), this);
	if (m_hwnd == nullptr) {
		ReportError(TranslateT("TabNG: the main window could not be created (error %u)."), GetLastError());
		return false;
	}

	HICON hIcon = Skin_LoadIcon(SKINICON_EVENT_MESSAGE);
	SendMessage(m_hwnd, WM_SETICON, ICON_SMALL, (LPARAM)hIcon);
	SendMessage(m_hwnd, WM_SETICON, ICON_BIG, (LPARAM)hIcon);

	// every failing part reports its own error
	if (!m_list.Init(m_hwnd) || !m_header.Create(m_hwnd) || !m_view.Create(m_hwnd) || !m_composer.Init(m_hwnd))
		return false;

	HWND targets[] = { m_header.GetHwnd(), m_view.GetHwnd(), m_composer.GetHwnd(), m_composer.GetEditHwnd() };
	for (HWND hwnd : targets) {
		if (!SetWindowSubclass(hwnd, FileDropSubclassProc, 0, (DWORD_PTR)m_hwnd)) {
			ReportError(TranslateT("TabNG: file drag and drop could not be enabled."));
			return false;
		}
	}

	Theme_ApplyToWindow(m_hwnd);
	Utils_RestoreWindowPosition(m_hwnd, 0, MODULENAME, "main");
	Layout();

	for (MCONTACT hContact = db_find_first(); hContact; hContact = db_find_next(hContact))
		if (db_get_b(hContact, MODULENAME, "SessionOpen", 0))
			OpenSession(hContact, false);

	SetTimer(m_hwnd, TIMER_HOUSEKEEPING, 1000, nullptr);
	return true;
}

/////////////////////////////////////////////////////////////////////////////////////////
// Layout

int CMainWindow::SidebarWidthPx() const
{
	UINT dpi = GetWindowDpi(m_hwnd);
	RECT rc;
	GetClientRect(m_hwnd, &rc);

	int w = MulDiv(g_plugin.iSidebarWidth, dpi, 96);
	int wMin = MulDiv(240, dpi, 96), wMax = rc.right - MulDiv(320, dpi, 96);
	return std::max(wMin, std::min(w, std::max(wMin, wMax)));
}

void CMainWindow::Layout()
{
	if (!m_hwnd || IsIconic(m_hwnd))
		return;

	RECT rc;
	GetClientRect(m_hwnd, &rc);
	UINT dpi = GetWindowDpi(m_hwnd);

	int sw = SidebarWidthPx();
	int line = std::max(1, MulDiv(1, dpi, 96));
	int x = sw + line, w = std::max<int>(0, rc.right - x);

	bool bChat = m_pActive != nullptr;
	int hHeader = bChat ? MulDiv(60, dpi, 96) : 0;
	int hComposer = bChat ? m_composer.GetDesiredHeightPx() : 0;

	HDWP hdwp = BeginDeferWindowPos(4);
	hdwp = DeferWindowPos(hdwp, m_list.GetHwnd(), nullptr, 0, 0, sw, rc.bottom, SWP_NOZORDER | SWP_NOACTIVATE);
	hdwp = DeferWindowPos(hdwp, m_header.GetHwnd(), nullptr, x, 0, w, hHeader, SWP_NOZORDER | SWP_NOACTIVATE | (bChat ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
	hdwp = DeferWindowPos(hdwp, m_view.GetHwnd(), nullptr, x, hHeader, w, rc.bottom - hHeader - hComposer, SWP_NOZORDER | SWP_NOACTIVATE);
	hdwp = DeferWindowPos(hdwp, m_composer.GetHwnd(), nullptr, x, rc.bottom - hComposer, w, hComposer, SWP_NOZORDER | SWP_NOACTIVATE | (bChat ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
	EndDeferWindowPos(hdwp);

	// repaint the splitter line
	RECT rcLine = { sw, 0, x, rc.bottom };
	InvalidateRect(m_hwnd, &rcLine, FALSE);
}

void CMainWindow::BeginSplitDrag()
{
	m_bSplitDrag = true;
	SetCapture(m_hwnd);
}

bool CMainWindow::IsForeground() const
{
	return m_hwnd && GetForegroundWindow() == m_hwnd && !IsIconic(m_hwnd);
}

void CMainWindow::ApplyOptions()
{
	Theme_ApplyToWindow(m_hwnd);
	m_list.ApplyTheme();
	m_composer.ApplyTheme();
	m_view.InvalidateAllLayouts();
	m_header.Invalidate();
	RedrawWindow(m_hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
	Layout();
}

/////////////////////////////////////////////////////////////////////////////////////////
// sessions

ChatSession* CMainWindow::FindSession(MCONTACT hContact) const
{
	for (auto &p : m_sessions)
		if (p->hContact == hContact)
			return p.get();
	return nullptr;
}

ChatSession* CMainWindow::OpenSession(MCONTACT hContact, bool bActivate)
{
	ChatSession *pSession = FindSession(hContact);
	if (pSession == nullptr) {
		auto p = std::make_unique<ChatSession>(hContact);
		p->LoadInitial(g_plugin.iHistoryCount);
		pSession = p.get();
		m_sessions.push_back(std::move(p));
		if (!db_get_b(hContact, MODULENAME, "SessionOpen", 0) && db_set_b(hContact, MODULENAME, "SessionOpen", 1))
			ReportError(TranslateT("TabNG: the open chat could not be saved for the next window session."));
	}

	if (bActivate || m_pActive == nullptr)
		Activate(pSession);
	else
		m_list.Refresh();
	return pSession;
}

void CMainWindow::Activate(ChatSession *pSession)
{
	if (m_pActive == pSession) {
		m_composer.Focus();
		return;
	}

	if (m_pActive) {
		m_pActive->wszDraft = m_composer.GetText();
		m_pActive->SaveDraft();
		m_pActive->SendTyping(false);
		m_view.SaveScrollPos();
	}

	m_pActive = pSession;
	m_view.SetSession(pSession);
	m_header.Invalidate();
	SetFileDropEnabled(pSession != nullptr);

	if (pSession) {
		m_composer.SetText(pSession->wszDraft);
		if (IsForeground())
			pSession->MarkAllRead();

		CMStringW wszTitle(FORMAT, L"%s - %s", pSession->GetName().c_str(), TranslateT("Chats"));
		SetWindowTextW(m_hwnd, wszTitle);
	}
	else SetWindowTextW(m_hwnd, TranslateT("Chats"));

	Layout();
	m_list.Refresh();
	m_list.EnsureVisible(pSession);
	m_composer.Focus();
}

void CMainWindow::CloseSession(ChatSession *pSession)
{
	auto it = std::find_if(m_sessions.begin(), m_sessions.end(), [pSession](const auto &p) { return p.get() == pSession; });
	if (it == m_sessions.end())
		return;

	if (pSession == m_pActive) {
		pSession->wszDraft = m_composer.GetText();
		Activate(nullptr);
	}
	pSession->SaveDraft();
	if (db_get_b(pSession->hContact, MODULENAME, "SessionOpen", 0) && db_set_b(pSession->hContact, MODULENAME, "SessionOpen", 0))
		ReportError(TranslateT("TabNG: the closed chat could not be removed from the saved sessions."));
	m_sessions.erase(it);

	// activate the next chat (most recent first)
	if (m_pActive == nullptr && !m_sessions.empty()) {
		auto best = std::max_element(m_sessions.begin(), m_sessions.end(),
			[](const auto &a, const auto &b) { return a->tLastActivity < b->tLastActivity; });
		Activate(best->get());
	}
	else m_list.Refresh();
}

void CMainWindow::SwitchSession(int iDir)
{
	if (m_sessions.size() < 2)
		return;

	// same order as in the list (most recent first)
	std::vector<ChatSession*> order;
	for (auto &p : m_sessions)
		order.push_back(p.get());
	std::stable_sort(order.begin(), order.end(), [](auto *a, auto *b) { return a->tLastActivity > b->tLastActivity; });

	auto it = std::find(order.begin(), order.end(), m_pActive);
	int idx = (it == order.end()) ? 0 : int(it - order.begin());
	idx = (idx + iDir + (int)order.size()) % (int)order.size();
	Activate(order[idx]);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Actions

void CMainWindow::SetFileDropEnabled(bool bEnabled)
{
	HWND targets[] = { m_header.GetHwnd(), m_view.GetHwnd(), m_composer.GetHwnd(), m_composer.GetEditHwnd() };
	for (HWND hwnd : targets)
		DragAcceptFiles(hwnd, bEnabled);
}

void CMainWindow::NotifyIncoming(const wchar_t *pwszSender)
{
	if (pwszSender == nullptr || *pwszSender == 0 || IsForeground())
		return;

	CMStringW wszTitle(FORMAT, L"%s - %s", pwszSender, TranslateT("Chats"));
	SetWindowTextW(m_hwnd, wszTitle);

	FLASHWINFO fi = { sizeof(fi), m_hwnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0 };
	FlashWindowEx(&fi);
}

void CMainWindow::OnFileDrop(HDROP hDrop)
{
	std::unique_ptr<std::remove_pointer<HDROP>::type, decltype(&DragFinish)> drop(hDrop, DragFinish);
	if (m_pActive == nullptr) {
		ReportNotice(TranslateT("Select a chat before dropping files."));
		return;
	}

	MCONTACT hContact = m_pActive->hContact;
	char *szProto = Proto_GetBaseAccountName(hContact);
	if (szProto == nullptr || !(CallProtoService(szProto, PS_GETCAPS, PFLAGNUM_1, 0) & PF1_FILESEND)) {
		ReportNotice(TranslateT("The protocol of this contact cannot send files."));
		return;
	}
	if (Proto_GetStatus(szProto) == ID_STATUS_OFFLINE ||
		(Contact::GetStatus(hContact, szProto) == ID_STATUS_OFFLINE && !(CallProtoService(szProto, PS_GETCAPS, PFLAGNUM_4, 0) & PF4_OFFLINEFILES))) {
		ReportNotice(TranslateT("Files cannot be sent while the contact or your account is offline."));
		return;
	}

	UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
	if (count == 0) {
		ReportError(TranslateT("TabNG: the dropped files could not be read."));
		return;
	}

	std::vector<std::vector<wchar_t>> paths;
	paths.reserve(count);
	for (UINT i = 0; i < count; ++i) {
		UINT length = DragQueryFileW(hDrop, i, nullptr, 0);
		if (length == 0) {
			ReportError(TranslateT("TabNG: the dropped files could not be read."));
			return;
		}
		paths.emplace_back(length + 1);
		if (DragQueryFileW(hDrop, i, paths.back().data(), length + 1) != length) {
			ReportError(TranslateT("TabNG: the dropped files could not be read."));
			return;
		}
		DWORD attributes = GetFileAttributesW(paths.back().data());
		if (attributes == INVALID_FILE_ATTRIBUTES) {
			ReportError(TranslateT("TabNG: a dropped file could not be accessed."));
			return;
		}
		if (attributes & FILE_ATTRIBUTE_DIRECTORY) {
			ReportNotice(TranslateT("Please drop files rather than folders."));
			return;
		}
	}

	std::vector<wchar_t*> files;
	files.reserve(paths.size() + 1);
	for (auto &path : paths)
		files.push_back(path.data());
	files.push_back(nullptr);
	drop.reset();
	if (!File::Send(hContact, files.data()))
		ReportError(TranslateT("TabNG: the file send dialog could not be opened."));
}

void CMainWindow::SendText(const wchar_t *pwszText)
{
	if (m_pActive == nullptr || pwszText == nullptr || *pwszText == 0)
		return;

	m_pActive->Send(pwszText);
	m_pActive->wszDraft.Empty();
	m_pActive->SaveDraft();
	m_view.Rebuild(true);
	m_view.ScrollToBottom(true);
	m_list.Refresh();
}

void CMainWindow::InsertText(const wchar_t *pwszText, bool bQuote)
{
	if (!bQuote) {
		m_composer.InsertText(pwszText);
		return;
	}

	CMStringW wszQuote = Srmm_Quote(pwszText);
	m_composer.InsertText(wszQuote);
}

void CMainWindow::OnComposerTyping()
{
	if (m_pActive == nullptr)
		return;

	m_pActive->dwLastKey = GetTickCount();
	if (!m_pActive->bSelfTyping)
		m_pActive->SendTyping(true);
}

void CMainWindow::ShowContactMenu(MCONTACT hContact, int x, int y)
{
	HMENU hMenu = Menu_BuildContactMenu(hContact);
	if (hMenu == nullptr)
		return;

	int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, x, y, 0, m_hwnd, nullptr);
	if (cmd)
		Clist_MenuProcessCommand(cmd, MPCF_CONTACTMENU, hContact);
	DestroyMenu(hMenu);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Events

void CMainWindow::OnEventAdded(MCONTACT hContact, MEVENT hEvent)
{
	ChatSession *pSession = FindSessionForContact(hContact);
	if (pSession == nullptr)
		return;

	ChatMessage *pMsg = pSession->AddEvent(hEvent);
	if (pMsg == nullptr)
		return;

	bool bVisible = (pSession == m_pActive) && IsForeground();

	if (pSession == m_pActive) {
		bool bWasBottom = m_view.IsAtBottom();
		m_view.Rebuild(bWasBottom);
		if (!pMsg->bOutgoing && !bWasBottom)
			m_view.OnNewIncoming();
		if (bVisible)
			pSession->MarkAllRead();
		m_header.Invalidate();
	}

	if (!pMsg->bOutgoing && !bVisible) {
		if (!pSession->bGroupChat) // the core plays its own sounds for group chats
			Skin_PlaySound("AlertMsg");

		CMStringW wszSender = pSession->bGroupChat && !pMsg->wszSender.IsEmpty()
			? pMsg->wszSender : Clist_GetContactDisplayName(hContact);
		NotifyIncoming(wszSender);
	}

	m_list.Refresh();
}

void CMainWindow::OnEventEdited(MCONTACT hContact, MEVENT hEvent)
{
	ChatSession *pSession = FindSessionForContact(hContact);
	if (pSession && pSession->UpdateEvent(hEvent)) {
		if (pSession == m_pActive)
			m_view.Rebuild(m_view.IsAtBottom());
		m_list.Refresh();
	}
}

void CMainWindow::OnEventDeleted(MCONTACT hContact, MEVENT hEvent)
{
	ChatSession *pSession = FindSessionForContact(hContact);
	if (pSession && pSession->RemoveEvent(hEvent)) {
		if (pSession == m_pActive)
			m_view.Rebuild(m_view.IsAtBottom());
		m_list.Refresh();
	}
}

void CMainWindow::OnDelivered(MCONTACT hContact, MEVENT hEvent)
{
	if (ChatSession *pSession = FindSessionForContact(hContact)) {
		pSession->SetDelivered(hEvent);
		if (pSession == m_pActive)
			m_view.Rebuild(m_view.IsAtBottom());
	}
}

void CMainWindow::OnRemoteRead(MCONTACT hContact, MEVENT hEvent)
{
	if (ChatSession *pSession = FindSessionForContact(hContact)) {
		pSession->SetRemoteRead(hEvent);
		if (pSession == m_pActive)
			m_view.Rebuild(m_view.IsAtBottom());
	}
}

void CMainWindow::OnTyping(MCONTACT hContact, int iSeconds)
{
	if (ChatSession *pSession = FindSessionForContact(hContact)) {
		pSession->bTyping = iSeconds > 0;
		pSession->dwTypingUntil = GetTickCount() + (uint32_t)std::min(iSeconds, 3600) * 1000;
		m_header.Invalidate();
		m_list.Invalidate();
	}
}

void CMainWindow::OnAck(const NgAck &ack)
{
	ChatSession *pSession = FindSessionForContact(ack.hContact);
	if (pSession && pSession->OnAck(ack)) {
		if (pSession == m_pActive)
			m_view.Rebuild(m_view.IsAtBottom());
		m_list.Refresh();
	}
}

void CMainWindow::OnContactChanged(MCONTACT hContact)
{
	if (FindSessionForContact(hContact)) {
		m_header.Invalidate();
		m_list.Invalidate();
	}
}

void CMainWindow::OnMediaResult(MediaResult &res)
{
	ChatSession *pSession = FindSessionForContact(res.hContact);
	if (pSession == nullptr || !pSession->ApplyMediaResult(res))
		return;

	if (pSession == m_pActive)
		m_view.Rebuild(m_view.IsAtBottom());
	m_list.Invalidate();
}

void CMainWindow::OnAvatarChanged(MCONTACT hContact)
{
	m_list.ResetAvatar(hContact);
	m_header.ResetAvatar(hContact);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Window procedure

LRESULT CALLBACK CMainWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	CMainWindow *pThis;
	if (msg == WM_NCCREATE) {
		pThis = (CMainWindow *)((CREATESTRUCTW *)lParam)->lpCreateParams;
		pThis->m_hwnd = hwnd;
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)pThis);
	}
	else pThis = (CMainWindow *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

	if (pThis == nullptr)
		return DefWindowProcW(hwnd, msg, wParam, lParam);

	LRESULT res;
	if (GuardedCall("MainWindow", GuardedWndProc, pThis, hwnd, msg, wParam, lParam, res))
		return res;

	// the message was not handled completely; let Windows finish it
	if (msg == WM_PAINT) {
		ValidateRect(hwnd, nullptr);
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CMainWindow::GuardedWndProc(void *ctx, HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	auto *pThis = (CMainWindow *)ctx;
	if (msg == WM_NCDESTROY) {
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
		if (g_pInstance == pThis)
			g_pInstance = nullptr;
		pThis->m_hwnd = nullptr;
		delete pThis;
		return DefWindowProcW(hwnd, msg, wParam, lParam);
	}

	return pThis->WndProc(msg, wParam, lParam);
}

LRESULT CMainWindow::WndProc(UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg) {
	case WM_DROPFILES:
		OnFileDrop((HDROP)wParam);
		return 0;

	case WM_SIZE:
		Layout();
		return 0;

	case WM_GETMINMAXINFO:
		{
			UINT dpi = GetWindowDpi(m_hwnd);
			auto *mmi = (MINMAXINFO *)lParam;
			mmi->ptMinTrackSize.x = MulDiv(640, dpi, 96);
			mmi->ptMinTrackSize.y = MulDiv(420, dpi, 96);
		}
		return 0;

	case WM_DPICHANGED:
		{
			auto *rc = (RECT *)lParam;
			SetWindowPos(m_hwnd, nullptr, rc->left, rc->top, rc->right - rc->left, rc->bottom - rc->top, SWP_NOZORDER | SWP_NOACTIVATE);
			m_list.UpdateDpi();
			m_header.UpdateDpi();
			m_view.UpdateDpi();
			m_composer.UpdateDpi();
			m_composer.ApplyTheme(); // recreate the input font
			m_list.ApplyTheme();
			Layout();
		}
		return 0;

	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT:
		{
			// only the splitter line between list and log is visible
			PAINTSTRUCT ps;
			HDC hdc = BeginPaint(m_hwnd, &ps);
			uint32_t c = CurTheme().divider;
			HBRUSH hbr = CreateSolidBrush(RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF));
			FillRect(hdc, &ps.rcPaint, hbr);
			DeleteObject(hbr);
			EndPaint(m_hwnd, &ps);
		}
		return 0;

	case WM_MOUSEMOVE:
		if (m_bSplitDrag) {
			UINT dpi = GetWindowDpi(m_hwnd);
			g_plugin.iSidebarWidth = (uint16_t)std::max(0, MulDiv(GET_X_LPARAM(lParam), 96, dpi));
			Layout();
		}
		return 0;

	case WM_LBUTTONUP:
	case WM_CAPTURECHANGED:
		if (m_bSplitDrag) {
			m_bSplitDrag = false;
			if (msg == WM_LBUTTONUP)
				ReleaseCapture();
		}
		return 0;

	case WM_SETCURSOR:
		if (m_bSplitDrag) {
			SetCursor(LoadCursor(nullptr, IDC_SIZEWE));
			return TRUE;
		}
		break;

	case WM_ACTIVATE:
		if (LOWORD(wParam) != WA_INACTIVE) {
			FLASHWINFO fi = { sizeof(fi), m_hwnd, FLASHW_STOP, 0, 0 };
			FlashWindowEx(&fi);
			if (m_pActive) {
				CMStringW wszTitle(FORMAT, L"%s - %s", m_pActive->GetName().c_str(), TranslateT("Chats"));
				SetWindowTextW(m_hwnd, wszTitle);
				if (m_pActive->iUnread) {
					m_pActive->MarkAllRead();
					m_list.Invalidate();
				}
				m_composer.Focus();
			}
			else SetWindowTextW(m_hwnd, TranslateT("Chats"));
		}
		break;

	case WM_SETFOCUS:
		m_composer.Focus();
		return 0;

	case WM_TIMER:
		if (wParam == TIMER_HOUSEKEEPING) {
			bool bChanged = false;
			for (auto &p : m_sessions)
				if (p->CheckTimeouts())
					bChanged = true;
			if (bChanged) {
				m_header.Invalidate();
				m_list.Invalidate();
				m_view.Rebuild(m_view.IsAtBottom());
			}
		}
		return 0;

	case WM_DESTROY:
		KillTimer(m_hwnd, TIMER_HOUSEKEEPING);
		ImageViewer::Close();
		EmojiPicker::Close();
		AudioPlayer::Get().Stop();
		if (m_pActive) {
			m_pActive->wszDraft = m_composer.GetText();
			m_pActive->SaveDraft();
		}
		Utils_SaveWindowPosition(m_hwnd, 0, MODULENAME, "main");
		m_pActive = nullptr;
		m_view.SetSession(nullptr);
		m_sessions.clear();     // sends "typing stopped" if necessary
		return 0;
	}

	return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}
