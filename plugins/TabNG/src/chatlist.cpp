/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - chat list on the left (replaces the tabs of TabSRMM)
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

// Dimensions in DIP
static const float TITLE_H  = 60.0f;
static const float SEARCH_H = 50.0f;
static const float ROW_H    = 72.0f;
static const float PAD_X    = 16.0f;
static const float AVATAR_R = 24.5f;
static const float EDGE_W   = 5.0f;   // grip area for the splitter

#define IDC_SEARCH  100
#define CMD_CLOSE   1                  // outside CLISTMENUIDMIN..CLISTMENUIDMAX

/////////////////////////////////////////////////////////////////////////////////////////

static CMStringW ListTime(time_t ts)
{
	if (ts == 0)
		return CMStringW();

	time_t now = time(0);
	if (IsSameDay(ts, now))
		return FormatTime(ts, false);
	if (IsSameDay(ts, now - 86400))
		return TranslateT("Yesterday");

	// short date
	ULARGE_INTEGER uli;
	uli.QuadPart = ((uint64_t)ts + 11644473600ull) * 10000000ull;
	FILETIME ft = { uli.LowPart, uli.HighPart };
	SYSTEMTIME stUtc, st;
	wchar_t buf[64] = {};
	if (FileTimeToSystemTime(&ft, &stUtc) && SystemTimeToTzSpecificLocalTime(nullptr, &stUtc, &st))
		GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, nullptr, buf, _countof(buf), nullptr);
	return buf;
}

static void DrawMagnifier(ID2D1RenderTarget *rt, ID2D1Brush *br, float cx, float cy)
{
	rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 1.5f, cy - 1.5f), 5.5f, 5.5f), br, 1.6f);
	rt->DrawLine(D2D1::Point2F(cx + 2.5f, cy + 2.5f), D2D1::Point2F(cx + 7, cy + 7), br, 1.6f);
}

/////////////////////////////////////////////////////////////////////////////////////////

ChatListView::~ChatListView()
{
	if (m_hSearchFont) DeleteObject(m_hSearchFont);
	if (m_hSearchBrush) DeleteObject(m_hSearchBrush);
}

bool ChatListView::Init(HWND hwndParent)
{
	if (!Create(hwndParent))
		return false;

	m_hwndSearch = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
		0, 0, 10, 10, m_hwnd, (HMENU)IDC_SEARCH, g_plugin.getInst(), nullptr);
	if (m_hwndSearch == nullptr)
		ReportError(TranslateT("TabNG: the search field could not be created (error %u)."), GetLastError());
	SendMessageW(m_hwndSearch, EM_SETCUEBANNER, TRUE, (LPARAM)TranslateT("Search chats"));

	ApplyTheme();
	return true;
}

void ChatListView::ApplyTheme()
{
	if (m_hSearchFont) DeleteObject(m_hSearchFont);
	if (m_hSearchBrush) DeleteObject(m_hSearchBrush);

	m_hSearchFont = CreateFontW(-ToPx(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
	m_hSearchBrush = CreateSolidBrush(ToColorRef(CurTheme().searchBg));

	SendMessageW(m_hwndSearch, WM_SETFONT, (WPARAM)m_hSearchFont, TRUE);
	UpdateSearchControl();
	InvalidateRect(m_hwndSearch, nullptr, TRUE);
	Invalidate();
}

void ChatListView::CreateFormats()
{
	m_fmtTitle   = D2D::CreateFormat(22.0f, DWRITE_FONT_WEIGHT_BOLD);
	m_fmtName    = D2D::CreateFormat(16.0f);
	m_fmtPreview = D2D::CreateFormat(14.0f);
	m_fmtTime    = D2D::CreateFormat(12.0f);
	m_fmtBadge   = D2D::CreateFormat(12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
}

void ChatListView::OnDeviceLost()
{
	m_fmtTitle.reset();
}

void ChatListView::UpdateSearchControl()
{
	if (!m_hwndSearch)
		return;

	RECT rc;
	GetClientRect(m_hwnd, &rc);

	int x = ToPx(PAD_X + 40), right = rc.right - ToPx(PAD_X + 8);
	int h = ToPx(20);
	int y = ToPx(TITLE_H + 7 + 18) - h / 2;
	SetWindowPos(m_hwndSearch, nullptr, x, y, std::max(10, right - x), h, SWP_NOZORDER | SWP_NOACTIVATE);
}

float ChatListView::ContentTop() const
{
	return TITLE_H + SEARCH_H;
}

float ChatListView::MaxScroll() const
{
	auto size = ClientSizeDip();
	return std::max(0.0f, m_items.size() * ROW_H - (size.height - ContentTop()));
}

int ChatListView::HitTest(float x, float y, bool *pbClose) const
{
	if (y < ContentTop())
		return -1;

	int idx = (int)((y - ContentTop() + m_scroll) / ROW_H);
	if (idx < 0 || idx >= (int)m_items.size())
		return -1;

	if (pbClose) {
		auto size = ClientSizeDip();
		float rowTop = ContentTop() + idx * ROW_H - m_scroll;
		*pbClose = (x > size.width - PAD_X - 26 && x < size.width - PAD_X + 2 && y > rowTop + 36 && y < rowTop + 62);
	}
	return idx;
}

/////////////////////////////////////////////////////////////////////////////////////////

void ChatListView::Refresh()
{
	auto *pWnd = CMainWindow::Get();
	m_items.clear();
	if (pWnd == nullptr)
		return;

	CMStringW wszFilter;
	{
		int len = GetWindowTextLengthW(m_hwndSearch);
		if (len > 0) {
			std::vector<wchar_t> buf(len + 1);
			GetWindowTextW(m_hwndSearch, buf.data(), len + 1);
			wszFilter = buf.data();
			wszFilter.MakeLower();
		}
	}

	for (auto &p : pWnd->Sessions()) {
		if (!wszFilter.IsEmpty()) {
			CMStringW wszName = p->GetName();
			wszName.MakeLower();
			if (wszName.Find(wszFilter) == -1)
				continue;
		}
		m_items.push_back(p.get());
	}

	std::stable_sort(m_items.begin(), m_items.end(), [](auto *a, auto *b) { return a->tLastActivity > b->tLastActivity; });

	m_scroll = std::min(m_scroll, MaxScroll());
	Invalidate();
}

void ChatListView::EnsureVisible(ChatSession *pSession)
{
	auto it = std::find(m_items.begin(), m_items.end(), pSession);
	if (it == m_items.end())
		return;

	float top = (it - m_items.begin()) * ROW_H;
	float viewH = ClientSizeDip().height - ContentTop();
	if (top < m_scroll)
		m_scroll = top;
	else if (top + ROW_H > m_scroll + viewH)
		m_scroll = top + ROW_H - viewH;
	Invalidate();
}

/////////////////////////////////////////////////////////////////////////////////////////
// Drawing

void ChatListView::OnRender(ID2D1RenderTarget *rt, const D2D1_SIZE_F &size)
{
	if (!m_fmtTitle)
		CreateFormats();

	const Theme &th = CurTheme();
	auto *pWnd = CMainWindow::Get();
	ChatSession *pActive = pWnd ? pWnd->GetActive() : nullptr;

	rt->Clear(D2D::Color(th.sidebarBg));

	// title
	DrawTextLine(TranslateT("Chats"), m_fmtTitle.get(), D2D1::RectF(PAD_X + 4, 0, size.width - PAD_X, TITLE_H), th.text);

	// search box (the EDIT control lies on top)
	D2D1_RECT_F rcSearch = D2D1::RectF(12, TITLE_H + 7, size.width - 12, TITLE_H + 7 + 36);
	FillRoundRect(rcSearch, 8, th.searchBg);
	DrawMagnifier(rt, Brush(th.textSecondary), PAD_X + 18, TITLE_H + 7 + 18);

	// list
	D2D1_RECT_F rcList = D2D1::RectF(0, ContentTop(), size.width, size.height);
	rt->PushAxisAlignedClip(rcList, D2D1_ANTIALIAS_MODE_ALIASED);

	if (m_items.empty()) {
		auto layout = D2D::CreateSingleLine(TranslateT("No open chats"), m_fmtPreview.get(), size.width - 2 * PAD_X);
		if (layout) {
			layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
			DrawLayout(PAD_X, ContentTop() + 40, layout.get(), th.textSecondary);
		}
	}

	int iFirst = std::max(0, (int)(m_scroll / ROW_H));
	for (int i = iFirst; i < (int)m_items.size(); i++) {
		float y = ContentTop() + i * ROW_H - m_scroll;
		if (y > size.height)
			break;

		ChatSession *p = m_items[i];
		bool bSelected = (p == pActive), bHover = (i == m_iHover);

		if (bSelected)
			FillRect(D2D1::RectF(0, y, size.width, y + ROW_H), th.sidebarSelected);
		else if (bHover)
			FillRect(D2D1::RectF(0, y, size.width, y + ROW_H), th.sidebarHover);

		CMStringW wszName = p->GetName();
		DrawAvatar(p->hContact, wszName, PAD_X - 3 + AVATAR_R, y + ROW_H / 2, AVATAR_R);

		float x0 = PAD_X - 3 + AVATAR_R * 2 + 15, right = size.width - PAD_X;

		// time at the top right
		CMStringW wszTime = ListTime(p->tLastActivity);
		auto layTime = D2D::CreateSingleLine(wszTime, m_fmtTime.get(), 120);
		DWRITE_TEXT_METRICS tmTime = {};
		if (layTime) {
			layTime->GetMetrics(&tmTime);
			DrawLayout(right - tmTime.width, y + 16, layTime.get(), p->iUnread ? th.badge : th.textSecondary);
		}

		// Name
		auto layName = D2D::CreateSingleLine(wszName, m_fmtName.get(), right - x0 - tmTime.width - 8);
		DrawLayout(x0, y + 12, layName.get(), th.text);

		// preview or "typing..."
		float previewRight = right;
		if (bHover && !p->iUnread)
			previewRight -= 28;
		else if (p->iUnread)
			previewRight -= 30;

		if (p->bTyping) {
			auto lay = D2D::CreateSingleLine(TranslateT("typing..."), m_fmtPreview.get(), previewRight - x0);
			DrawLayout(x0, y + 38, lay.get(), th.accent);
		}
		else {
			auto lay = D2D::CreateSingleLine(p->GetPreview(), m_fmtPreview.get(), previewRight - x0);
			DrawLayout(x0, y + 38, lay.get(), th.textSecondary);
		}

		// badge with the number of unread messages
		if (p->iUnread) {
			wchar_t buf[16];
			swprintf_s(buf, L"%d", std::min(p->iUnread, 999));
			auto lay = D2D::CreateSingleLine(buf, m_fmtBadge.get(), 60);
			DWRITE_TEXT_METRICS tm = {};
			if (lay)
				lay->GetMetrics(&tm);
			float bw = std::max(20.0f, tm.width + 12), bh = 20;
			D2D1_RECT_F rcBadge = D2D1::RectF(right - bw, y + 40, right, y + 40 + bh);
			FillRoundRect(rcBadge, bh / 2, th.badge);
			DrawLayout(rcBadge.left + (bw - tm.width) / 2, rcBadge.top + (bh - tm.height) / 2, lay.get(), th.textOnAccent);
		}
		// close cross on hover
		else if (bHover) {
			float cx = right - 10, cy = y + 49;
			if (m_bHoverClose)
				FillCircle(cx, cy, 11, th.textSecondary, 0.18f);
			auto *br = Brush(th.textSecondary);
			rt->DrawLine(D2D1::Point2F(cx - 4.5f, cy - 4.5f), D2D1::Point2F(cx + 4.5f, cy + 4.5f), br, 1.6f);
			rt->DrawLine(D2D1::Point2F(cx + 4.5f, cy - 4.5f), D2D1::Point2F(cx - 4.5f, cy + 4.5f), br, 1.6f);
		}

		// divider
		if (!bSelected)
			FillRect(D2D1::RectF(x0, y + ROW_H - 1, size.width, y + ROW_H), th.divider);
	}

	// thin scrollbar
	float total = m_items.size() * ROW_H, viewH = size.height - ContentTop();
	if (total > viewH && viewH > 0) {
		float thumbH = std::max(30.0f, viewH * viewH / total);
		float thumbY = ContentTop() + (viewH - thumbH) * (m_scroll / std::max(1.0f, total - viewH));
		FillRoundRect(D2D1::RectF(size.width - 6, thumbY, size.width - 2, thumbY + thumbH), 2, th.scrollThumb, 0.5f);
	}

	rt->PopAxisAlignedClip();
}

/////////////////////////////////////////////////////////////////////////////////////////
// Input

LRESULT ChatListView::WndProc(UINT msg, WPARAM wParam, LPARAM lParam)
{
	auto *pWnd = CMainWindow::Get();

	switch (msg) {
	case WM_SIZE:
		UpdateSearchControl();
		break;

	case WM_COMMAND:
		if (LOWORD(wParam) == IDC_SEARCH && HIWORD(wParam) == EN_CHANGE) {
			m_scroll = 0;
			Refresh();
		}
		return 0;

	case WM_CTLCOLOREDIT:
		{
			const Theme &th = CurTheme();
			HDC hdc = (HDC)wParam;
			SetTextColor(hdc, ToColorRef(th.text));
			SetBkColor(hdc, ToColorRef(th.searchBg));
			return (LRESULT)m_hSearchBrush;
		}

	case WM_SETCURSOR:
		{
			POINT pt;
			GetCursorPos(&pt);
			ScreenToClient(m_hwnd, &pt);
			RECT rc;
			GetClientRect(m_hwnd, &rc);
			if (pt.x >= rc.right - ToPx(EDGE_W)) {
				SetCursor(LoadCursor(nullptr, IDC_SIZEWE));
				return TRUE;
			}
		}
		break;

	case WM_MOUSEMOVE:
		{
			bool bClose = false;
			int idx = HitTest(ToDip(GET_X_LPARAM(lParam)), ToDip(GET_Y_LPARAM(lParam)), &bClose);
			if (idx != m_iHover || bClose != m_bHoverClose) {
				m_iHover = idx;
				m_bHoverClose = bClose;
				Invalidate();
			}
		}
		break;

	case WM_MOUSELEAVE:
		m_iHover = -1;
		m_bHoverClose = false;
		Invalidate();
		break;

	case WM_LBUTTONDOWN:
		{
			RECT rc;
			GetClientRect(m_hwnd, &rc);
			if (GET_X_LPARAM(lParam) >= rc.right - ToPx(EDGE_W)) {
				if (pWnd) pWnd->BeginSplitDrag();
				return 0;
			}

			bool bClose = false;
			int idx = HitTest(ToDip(GET_X_LPARAM(lParam)), ToDip(GET_Y_LPARAM(lParam)), &bClose);
			if (idx >= 0 && pWnd) {
				ChatSession *p = m_items[idx];
				if (bClose && !p->iUnread)
					pWnd->CloseSession(p);
				else
					pWnd->Activate(p);
			}
		}
		return 0;

	case WM_MBUTTONUP:
		{
			int idx = HitTest(ToDip(GET_X_LPARAM(lParam)), ToDip(GET_Y_LPARAM(lParam)));
			if (idx >= 0 && pWnd)
				pWnd->CloseSession(m_items[idx]);
		}
		return 0;

	case WM_RBUTTONUP:
		{
			int idx = HitTest(ToDip(GET_X_LPARAM(lParam)), ToDip(GET_Y_LPARAM(lParam)));
			if (idx < 0 || !pWnd)
				return 0;

			ChatSession *p = m_items[idx];
			HMENU hMenu = Menu_BuildContactMenu(p->hContact);
			if (!hMenu)
				hMenu = CreatePopupMenu();
			InsertMenuW(hMenu, 0, MF_BYPOSITION | MF_SEPARATOR, 0, nullptr);
			InsertMenuW(hMenu, 0, MF_BYPOSITION | MF_STRING, CMD_CLOSE, TranslateT("Close chat"));

			POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
			ClientToScreen(m_hwnd, &pt);
			MCONTACT hContact = p->hContact;
			int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, m_hwnd, nullptr);
			DestroyMenu(hMenu);

			// the menu runs a modal loop: the window or the session may be gone now
			if (cmd == 0 || CMainWindow::Get() != pWnd)
				return 0;

			if (cmd == CMD_CLOSE) {
				if (auto *pSession = pWnd->FindSession(hContact))
					pWnd->CloseSession(pSession);
			}
			else if (cmd)
				Clist_MenuProcessCommand(cmd, MPCF_CONTACTMENU, hContact);
		}
		return 0;

	case WM_MOUSEWHEEL:
		m_scroll -= GET_WHEEL_DELTA_WPARAM(wParam) / 120.0f * ROW_H * 1.5f;
		m_scroll = std::max(0.0f, std::min(m_scroll, MaxScroll()));
		Invalidate();
		return 0;
	}

	return D2DWindow::WndProc(msg, wParam, lParam);
}
