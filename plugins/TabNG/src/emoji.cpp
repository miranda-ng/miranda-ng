/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - text smileys -> emoji, emoji picker
//
// The emoji are plain Unicode characters; the message log draws them in colour through
// DirectWrite colour fonts (Segoe UI Emoji). The tables are generated (emoji_data.h).
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#include "emoji_data.h"

#define MAX_RECENT   27
#define MAX_CODE_LEN 5

// Dimensions in DIP
static const float PICKER_W = 9 * 38.0f + 16;
static const float PICKER_H = 340.0f;
static const float TITLE_H  = 34.0f;
static const float TABS_H   = 42.0f;
static const float CELL     = 38.0f;
static const int   COLUMNS  = 9;

/////////////////////////////////////////////////////////////////////////////////////////
// text smileys

static const wchar_t* FindCode(const wchar_t *pwszToken, int len)
{
	if (len <= 0 || len > MAX_CODE_LEN)
		return nullptr;

	for (auto &it : g_emojiCodes)
		if ((int)wcslen(it.code) == len && !wcsncmp(it.code, pwszToken, len))
			return it.emoji;
	return nullptr;
}

bool Emoji_ReplaceBeforeCaret(HWND hwndEdit)
{
	DWORD dwStart = 0, dwEnd = 0;
	SendMessageW(hwndEdit, EM_GETSEL, (WPARAM)&dwStart, (LPARAM)&dwEnd);
	if (dwStart != dwEnd || dwEnd == 0)
		return false;

	int len = GetWindowTextLengthW(hwndEdit);
	if (len <= 0 || (int)dwEnd > len)
		return false;

	std::vector<wchar_t> buf(len + 1);
	GetWindowTextW(hwndEdit, buf.data(), len + 1);

	// the word in front of the caret must be exactly a smiley code
	int caret = (int)dwEnd, start = caret;
	while (start > 0 && !iswspace(buf[start - 1]) && caret - start <= MAX_CODE_LEN)
		start--;

	const wchar_t *pwszEmoji = FindCode(buf.data() + start, caret - start);
	if (pwszEmoji == nullptr)
		return false;

	SendMessageW(hwndEdit, EM_SETSEL, start, caret);
	SendMessageW(hwndEdit, EM_REPLACESEL, TRUE, (LPARAM)pwszEmoji);
	return true;
}

CMStringW Emoji_ReplaceTrailing(const wchar_t *pwszText)
{
	CMStringW wszText(pwszText);
	wszText.TrimRight();

	int end = wszText.GetLength(), start = end;
	while (start > 0 && !iswspace(wszText[start - 1]) && end - start <= MAX_CODE_LEN)
		start--;

	if (const wchar_t *pwszEmoji = FindCode(wszText.c_str() + start, end - start)) {
		wszText.Truncate(start);
		wszText += pwszEmoji;
	}
	return wszText;
}

/////////////////////////////////////////////////////////////////////////////////////////
// emoji sequences in plain text

// BMP symbols that are shown as emoji by default (Unicode Emoji_Presentation)
static bool IsBmpEmoji(uint32_t cp)
{
	static const uint16_t list[] = {
		0x231A, 0x231B, 0x23E9, 0x23EA, 0x23EB, 0x23EC, 0x23F0, 0x23F3, 0x25FD, 0x25FE, 0x2614, 0x2615,
		0x2648, 0x2649, 0x264A, 0x264B, 0x264C, 0x264D, 0x264E, 0x264F, 0x2650, 0x2651, 0x2652, 0x2653,
		0x267F, 0x2693, 0x26A1, 0x26AA, 0x26AB, 0x26BD, 0x26BE, 0x26C4, 0x26C5, 0x26CE, 0x26D4, 0x26EA,
		0x26F2, 0x26F3, 0x26F5, 0x26FA, 0x26FD, 0x2705, 0x270A, 0x270B, 0x2728, 0x274C, 0x274E, 0x2753,
		0x2754, 0x2755, 0x2757, 0x2795, 0x2796, 0x2797, 0x27B0, 0x27BF, 0x2B1B, 0x2B1C, 0x2B50, 0x2B55
	};
	for (auto c : list)
		if (c == cp)
			return true;
	return false;
}

static bool IsEmojiBase(uint32_t cp)
{
	return (cp >= 0x1F000 && cp <= 0x1FAFF) || IsBmpEmoji(cp);
}

static uint32_t CodePointAt(const wchar_t *p, int cch, int i, int &len)
{
	if (i >= cch) {
		len = 0;
		return 0;
	}
	wchar_t c = p[i];
	if (IS_HIGH_SURROGATE(c) && i + 1 < cch && IS_LOW_SURROGATE(p[i + 1])) {
		len = 2;
		return 0x10000 + ((uint32_t)(c - 0xD800) << 10) + (p[i + 1] - 0xDC00);
	}
	len = 1;
	return c;
}

int Emoji_ClusterLength(const wchar_t *p, int cch)
{
	int l1 = 0, l2 = 0;
	uint32_t cp = CodePointAt(p, cch, 0, l1);
	if (l1 == 0)
		return 0;

	uint32_t next = CodePointAt(p, cch, l1, l2);
	if (!IsEmojiBase(cp)) {
		// text style symbols (e.g. U+2764) become emoji with the variation selector 16
		bool bSymbol = (cp >= 0x2000 && cp < 0x3300) || cp == 0xA9 || cp == 0xAE;
		if (!bSymbol || next != 0xFE0F)
			return 0;
	}

	// flags: two regional indicators
	if (cp >= 0x1F1E6 && cp <= 0x1F1FF && next >= 0x1F1E6 && next <= 0x1F1FF)
		return l1 + l2;

	int i = l1;
	while (true) {
		next = CodePointAt(p, cch, i, l2);
		if (l2 == 0)
			break;
		if (next == 0xFE0F || next == 0x20E3 || (next >= 0x1F3FB && next <= 0x1F3FF)) {
			i += l2;
			continue;
		}
		if (next == 0x200D) {
			int l3 = 0;
			uint32_t after = CodePointAt(p, cch, i + l2, l3);
			if (l3 && (IsEmojiBase(after) || (after >= 0x2600 && after <= 0x27BF))) {
				i += l2 + l3;
				continue;
			}
		}
		break;
	}
	return i;
}

/////////////////////////////////////////////////////////////////////////////////////////
// recently used

std::vector<CMStringW> Emoji_GetRecent()
{
	std::vector<CMStringW> ret;
	ptrW wszList(db_get_wsa(0, MODULENAME, "RecentEmoji"));
	if (wszList == nullptr)
		return ret;

	// the list is only trusted as far as it is a sequence of short space separated items
	CMStringW wszAll(wszList.get());
	int pos = 0;
	CMStringW tok = wszAll.Tokenize(L" ", pos);
	while (pos >= 0 && (int)ret.size() < MAX_RECENT) {
		if (!tok.IsEmpty() && tok.GetLength() <= 8)
			ret.push_back(tok);
		tok = wszAll.Tokenize(L" ", pos);
	}
	return ret;
}

void Emoji_AddRecent(const wchar_t *pwszEmoji)
{
	auto list = Emoji_GetRecent();
	list.erase(std::remove_if(list.begin(), list.end(), [&](const CMStringW &s) { return s == pwszEmoji; }), list.end());
	list.insert(list.begin(), pwszEmoji);
	if ((int)list.size() > MAX_RECENT)
		list.resize(MAX_RECENT);

	CMStringW wszAll;
	for (auto &s : list) {
		if (!wszAll.IsEmpty())
			wszAll.AppendChar(' ');
		wszAll += s;
	}
	db_set_ws(0, MODULENAME, "RecentEmoji", wszAll);
}

/////////////////////////////////////////////////////////////////////////////////////////
// picker

EmojiPicker *EmojiPicker::s_pInstance = nullptr;
uint32_t EmojiPicker::s_dwClosedTick = 0;

void EmojiPicker::Toggle(Composer *pComposer, HWND hwndOwner, POINT ptAnchor)
{
	if (s_pInstance) {
		Close();
		return;
	}

	// a click on the button first deactivates (and closes) the picker - do not reopen it
	if (GetTickCount() - s_dwClosedTick < 250)
		return;

	auto *p = new EmojiPicker();
	p->m_pComposer = pComposer;
	p->m_recent = Emoji_GetRecent();
	p->m_iTab = p->m_recent.empty() ? 1 : 0;

	if (!p->Create(hwndOwner, WS_POPUP | WS_CLIPCHILDREN)) {
		delete p;
		return;
	}
	s_pInstance = p;
	Theme_ApplyToWindow(p->m_hwnd);

	int w = p->ToPx(PICKER_W), h = p->ToPx(PICKER_H);
	int x = ptAnchor.x, y = ptAnchor.y - h - p->ToPx(8);

	// keep it on the monitor
	MONITORINFO mi = { sizeof(mi) };
	GetMonitorInfoW(MonitorFromPoint(ptAnchor, MONITOR_DEFAULTTONEAREST), &mi);
	x = std::max<int>(mi.rcWork.left, std::min<int>(x, mi.rcWork.right - w));
	y = std::max<int>(mi.rcWork.top, std::min<int>(y, mi.rcWork.bottom - h));

	SetWindowPos(p->m_hwnd, HWND_TOP, x, y, w, h, SWP_SHOWWINDOW);
	SetForegroundWindow(p->m_hwnd);
	SetFocus(p->m_hwnd);
}

void EmojiPicker::Close()
{
	if (s_pInstance && s_pInstance->m_hwnd)
		DestroyWindow(s_pInstance->m_hwnd);   // WM_NCDESTROY deletes the object
}

int EmojiPicker::TabCount() const
{
	return 1 + (int)_countof(g_emojiCategories);
}

int EmojiPicker::ItemCount() const
{
	if (m_iTab == 0)
		return (int)m_recent.size();
	return g_emojiCategories[m_iTab - 1].count;
}

const wchar_t* EmojiPicker::Item(int idx) const
{
	if (idx < 0 || idx >= ItemCount())
		return nullptr;
	if (m_iTab == 0)
		return m_recent[idx].c_str();
	return g_emojiCategories[m_iTab - 1].items[idx];
}

D2D1_RECT_F EmojiPicker::GridRect(const D2D1_SIZE_F &size) const
{
	return D2D1::RectF(8, TITLE_H, size.width - 8, size.height - TABS_H);
}

D2D1_RECT_F EmojiPicker::CellRect(int idx, const D2D1_SIZE_F &size) const
{
	auto grid = GridRect(size);
	float x = grid.left + (idx % COLUMNS) * CELL;
	float y = grid.top + (idx / COLUMNS) * CELL - m_scroll;
	return D2D1::RectF(x, y, x + CELL, y + CELL);
}

D2D1_RECT_F EmojiPicker::TabRect(int tab, const D2D1_SIZE_F &size) const
{
	float w = (size.width - 16) / TabCount();
	float x = 8 + tab * w;
	return D2D1::RectF(x, size.height - TABS_H, x + w, size.height);
}

float EmojiPicker::MaxScroll() const
{
	auto size = ClientSizeDip();
	auto grid = GridRect(size);
	int rows = (ItemCount() + COLUMNS - 1) / COLUMNS;
	return std::max(0.0f, rows * CELL - (grid.bottom - grid.top));
}

int EmojiPicker::HitItem(float x, float y) const
{
	auto size = ClientSizeDip();
	auto grid = GridRect(size);
	if (x < grid.left || x >= grid.left + COLUMNS * CELL || y < grid.top || y >= grid.bottom)
		return -1;

	int col = (int)((x - grid.left) / CELL), row = (int)((y - grid.top + m_scroll) / CELL);
	int idx = row * COLUMNS + col;
	return (idx >= 0 && idx < ItemCount()) ? idx : -1;
}

int EmojiPicker::HitTab(float x, float y) const
{
	auto size = ClientSizeDip();
	for (int i = 0; i < TabCount(); i++) {
		auto rc = TabRect(i, size);
		if (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom)
			return i;
	}
	return -1;
}

void EmojiPicker::OnDeviceLost()
{
	m_fmtEmoji.reset();
}

void EmojiPicker::OnRender(ID2D1RenderTarget *rt, const D2D1_SIZE_F &size)
{
	if (!m_fmtEmoji) {
		m_fmtEmoji = D2D::CreateFormatFamily(L"Segoe UI Emoji", 23.0f);
		m_fmtTab = D2D::CreateFormatFamily(L"Segoe UI Emoji", 18.0f);
		m_fmtTitle = D2D::CreateFormat(13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
		m_fmtEmpty = D2D::CreateFormat(13.0f);
		for (auto *fmt : { m_fmtEmoji.get(), m_fmtTab.get() })
			if (fmt) {
				fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
				fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
			}
	}

	const Theme &th = CurTheme();
	rt->Clear(D2D::Color(th.bubbleIn));
	rt->DrawRectangle(D2D1::RectF(0.5f, 0.5f, size.width - 0.5f, size.height - 0.5f), Brush(th.divider), 1.0f);

	// title = name of the current tab
	const wchar_t *pwszTitle = (m_iTab == 0) ? TranslateT("Recently used") : TranslateW(g_emojiCategories[m_iTab - 1].name);
	DrawTextLine(pwszTitle, m_fmtTitle.get(), D2D1::RectF(14, 0, size.width - 14, TITLE_H), th.textSecondary);

	// grid
	auto grid = GridRect(size);
	rt->PushAxisAlignedClip(grid, D2D1_ANTIALIAS_MODE_ALIASED);
	if (ItemCount() == 0) {
		DrawTextLine(TranslateT("No recently used emoji yet"), m_fmtEmpty.get(), D2D1::RectF(grid.left, grid.top, grid.right, grid.top + 60), th.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
	}
	for (int i = 0; i < ItemCount(); i++) {
		auto rc = CellRect(i, size);
		if (rc.bottom < grid.top || rc.top > grid.bottom)
			continue;
		if (i == m_iHover)
			FillRoundRect(rc, 6, th.textSecondary, 0.18f);
		const wchar_t *p = Item(i);
		if (p && m_fmtEmoji)
			rt->DrawText(p, (UINT32)wcslen(p), m_fmtEmoji.get(), rc, Brush(th.text), m_textOpts);
	}
	rt->PopAxisAlignedClip();

	// tabs: clock for "recent", otherwise the first emoji of the category
	FillRect(D2D1::RectF(0, size.height - TABS_H, size.width, size.height - TABS_H + 1), th.divider);
	for (int t = 0; t < TabCount(); t++) {
		auto rc = TabRect(t, size);
		if (t == m_iHoverTab && t != m_iTab)
			FillRoundRect(D2D1::RectF(rc.left + 2, rc.top + 4, rc.right - 2, rc.bottom - 4), 6, th.textSecondary, 0.15f);

		const wchar_t *icon = (t == 0) ? L"\U0001F553" : g_emojiCategories[t - 1].items[0];
		if (m_fmtTab)
			rt->DrawText(icon, (UINT32)wcslen(icon), m_fmtTab.get(), rc, Brush(th.text, t == m_iTab ? 1.0f : 0.55f), m_textOpts);

		if (t == m_iTab)
			FillRect(D2D1::RectF(rc.left + 6, rc.bottom - 4, rc.right - 6, rc.bottom - 1), th.accent);
	}
}

LRESULT EmojiPicker::WndProc(UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg) {
	case WM_ACTIVATE:
		if (LOWORD(wParam) == WA_INACTIVE) {
			PostMessage(m_hwnd, WM_CLOSE, 0, 0);   // not inside the activation change
			s_dwClosedTick = GetTickCount();
		}
		break;

	case WM_CLOSE:
		DestroyWindow(m_hwnd);
		return 0;

	case WM_KEYDOWN:
		if (wParam == VK_ESCAPE) {
			DestroyWindow(m_hwnd);
			return 0;
		}
		if (wParam == VK_RETURN) {
			bool bCtrl = GetKeyState(VK_CONTROL) < 0, bShift = GetKeyState(VK_SHIFT) < 0;
			bool bSend = g_plugin.bEnterSends ? (!bShift && !bCtrl) : bCtrl;
			if (bSend && m_pComposer) {
				Composer *pComposer = m_pComposer;
				DestroyWindow(m_hwnd);
				pComposer->DoSend();
				return 0;
			}
		}
		break;

	case WM_MOUSEMOVE:
		{
			float x = ToDip(GET_X_LPARAM(lParam)), y = ToDip(GET_Y_LPARAM(lParam));
			int iHover = HitItem(x, y), iTab = HitTab(x, y);
			if (iHover != m_iHover || iTab != m_iHoverTab) {
				m_iHover = iHover;
				m_iHoverTab = iTab;
				Invalidate();
			}
		}
		break;

	case WM_MOUSELEAVE:
		m_iHover = m_iHoverTab = -1;
		Invalidate();
		break;

	case WM_MOUSEWHEEL:
		m_scroll -= GET_WHEEL_DELTA_WPARAM(wParam) / (float)WHEEL_DELTA * CELL * 2;
		m_scroll = std::max(0.0f, std::min(m_scroll, MaxScroll()));
		Invalidate();
		return 0;

	case WM_LBUTTONUP:
		{
			float x = ToDip(GET_X_LPARAM(lParam)), y = ToDip(GET_Y_LPARAM(lParam));
			int tab = HitTab(x, y);
			if (tab >= 0) {
				m_iTab = tab;
				m_scroll = 0;
				m_iHover = -1;
				if (tab == 0)
					m_recent = Emoji_GetRecent();
				Invalidate();
				return 0;
			}

			int idx = HitItem(x, y);
			if (const wchar_t *pwszEmoji = Item(idx)) {
				CMStringW wszEmoji(pwszEmoji);   // the recent list may change below
				if (m_pComposer)
					m_pComposer->InsertText(wszEmoji, false);   // keep the picker open
				Emoji_AddRecent(wszEmoji);
			}
		}
		return 0;

	case WM_NCDESTROY:
		{
			HWND hwnd = m_hwnd;
			Composer *pComposer = m_pComposer;
			if (s_pInstance == this)
				s_pInstance = nullptr;
			SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
			m_hwnd = nullptr;
			delete this;

			// back to the input box if the main window is still active
			if (pComposer && CMainWindow::Get() && CMainWindow::Get()->IsForeground())
				pComposer->Focus();
			return DefWindowProcW(hwnd, msg, wParam, lParam);
		}
	}

	return D2DWindow::WndProc(msg, wParam, lParam);
}
