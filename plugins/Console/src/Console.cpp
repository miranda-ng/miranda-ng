/*

Miranda NG: the free IM client for Microsoft* Windows*

Copyright (C) 2012-26 Miranda NG team (https://miranda-ng.org),
Copyright (c) 2000-08 Miranda ICQ/IM project,
all portions of this codebase are copyrighted to the people
listed in contributors.txt.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
*/

#include "stdafx.h"

#include <algorithm>
#include <vector>

#define MS_CONSOLE_SHOW_HIDE "Console/Show/Hide"

#define DEFAULT_WRAPLEN 90
#define MIN_WRAPLEN     25
#define MAX_WRAPLEN     255

#define MIN_LIMIT       1000
#define MAX_LIMIT       1000000

#define IMG_EMPTY       0
#define IMG_ARROW       1
#define IMG_IN          2
#define IMG_OUT         3
#define IMG_INFO        4

#define LOGICONX_SIZE  10
#define LOGICONY_SIZE  10

#define ICON_FIRST     3

#define ICON_NOSCROLL  1
#define ICON_PAUSED    2
#define ICON_SCROLL    3
#define ICON_STARTED   4

#define HM_DUMP        (WM_USER+10)
#define HM_ADD         (WM_USER+11)
#define HM_REMOVE      (WM_USER+12)
#define HM_SETFONT     (WM_USER+13)
#define HM_SETCOLOR    (WM_USER+14)
#define HM_PAUSEALL    (WM_USER+15)
#define HM_RESTART     (WM_USER+16)

// AI NOTICE: the search / highlight / filter feature of the console (all code marked
// "search" below) was created with AI assistance (Claude, Anthropic) - review before use.

#define TIMER_SEARCH   1
#define SEARCH_DELAY   200                // ms to wait after typing before searching

#define CLR_MATCH      RGB(255, 230, 120) // background of a search hit
#define CLR_CURRENT    RGB(255, 150, 50)  // background of hits in the current match line
#define CLR_NOMATCH    RGB(255, 215, 215) // search box background when nothing is found


typedef struct {
	const char *pszHead;
	const char *pszMsg;
} LOGMSG;


typedef struct {
	char szModule[128];
	wchar_t szMsg[1];
} DUMPMSG;


// one line of the log; the list view is virtual (LVS_OWNERDATA) and reads from these
struct LOGLINE
{
	wchar_t *text;
	int image;
};

struct LOGWIN
{
	~LOGWIN()
	{
		for (auto &it : lines)
			mir_free(it.text);
	}

	HWND hwnd = nullptr;
	HWND hList = nullptr;
	char *Module = nullptr;   // freed by HM_REMOVE, not by the destructor (see HM_DUMP)
	int Scroll = 0;
	int Paused = 0;
	int newline = 0;

	std::vector<LOGLINE> lines; // all lines of this tab
	std::vector<int> view;      // indices of the lines shown while the filter is active

	// search
	CMStringW wszPattern;       // search text, lower-cased unless bMatchCase is set
	bool bMatchCase = false;
	bool bFilter = false;
	bool bSearchPending = false;
	bool bNoMatchShown = false;
	int matchCount = 0;         // number of lines containing the search text
	int curLine = -1;           // line index of the current match, -1 = none
	int curRank = 0;            // 1-based position of curLine among the matching lines
};

static SortedList lModules = {};

static LOGWIN *pActive = nullptr;
static int tabCount = 0;
static RECT rcTabs = { 0 };
static HWND hTabs = nullptr;
static HWND hwndConsole = nullptr;

static HIMAGELIST gImg = nullptr;
static HFONT hfLogFont = nullptr;
static COLORREF colLogFont;
static COLORREF colBackground;

static int gIcons = 0;
static int gVisible = 0;
static int gSingleMode = 0;
static int gLimit = 0;
static int gSeparator = 0;

static uint32_t gWrapLen = DEFAULT_WRAPLEN;

static uint32_t OutMsgs = 0;
static uint32_t InMsgs = 0;

static HICON hIcons[15] = {};
static HGENMENU hMenu = nullptr;

static wchar_t *g_pLower = nullptr;     // case folding table for the whole BMP
static HFONT hfSearch = nullptr;        // UI font for the search bar
static HBRUSH hbrNoMatch = nullptr;

static void LoadSettings();
static void ShowConsole(int show);
static INT_PTR ShowHideConsole(WPARAM wParam, LPARAM lParam);
static int Openfile(wchar_t *outputFile, int selection);

////////////////////////////////////////////////////////////////////////////////

static HANDLE hTTBButt = nullptr;

static int OnTTBLoaded(WPARAM, LPARAM)
{
	int state = IsWindowVisible(hwndConsole);

	TTBButton ttb = {};
	ttb.hIconHandleUp = g_plugin.getIconHandle(IDI_BTN_UP);
	ttb.hIconHandleDn = g_plugin.getIconHandle(IDI_BTN_DN);
	ttb.dwFlags = (state ? TTBBF_PUSHED : 0) | TTBBF_VISIBLE | TTBBF_SHOWTOOLTIP;
	ttb.pszService = MS_CONSOLE_SHOW_HIDE;
	ttb.name = LPGEN("Show/Hide Console");
	ttb.pszTooltipDn = LPGEN("Hide Console");
	ttb.pszTooltipUp = LPGEN("Show Console");
	hTTBButt = g_plugin.addTTB(&ttb);
	return 0;
}

////////////////////////////////////////////////////////////////////////////////

void ScrollDown(LOGWIN *dat) {
	if (dat->Scroll)
		ListView_EnsureVisible(dat->hList, ListView_GetItemCount(dat->hList) - 1, FALSE);
}

////////////////////////////////////////////////////////////////////////////////
// Log storage & search (AI-assisted, see notice at the top of the file)

static bool IsSearching(const LOGWIN *dat)
{
	return !dat->wszPattern.IsEmpty();
}

static bool IsFiltering(const LOGWIN *dat)
{
	return dat->bFilter && IsSearching(dat);
}

// returns the position of the next hit in text at or after start, or -1
static int FindHit(const LOGWIN *dat, const wchar_t *text, int start)
{
	int plen = dat->wszPattern.GetLength();
	if (plen == 0 || text == nullptr)
		return -1;

	const wchar_t *pat = dat->wszPattern.c_str();
	int tlen = (int)mir_wstrlen(text);

	if (dat->bMatchCase) {
		for (int i = start; i + plen <= tlen; i++)
			if (text[i] == pat[0] && !wcsncmp(text + i, pat, plen))
				return i;
	}
	else {
		for (int i = start; i + plen <= tlen; i++) {
			int j = 0;
			while (j < plen && g_pLower[(uint16_t)text[i + j]] == pat[j])
				j++;
			if (j == plen)
				return i;
		}
	}
	return -1;
}

static bool LineMatches(const LOGWIN *dat, int line)
{
	return FindHit(dat, dat->lines[line].text, 0) >= 0;
}

static int RowCount(const LOGWIN *dat)
{
	return IsFiltering(dat) ? (int)dat->view.size() : (int)dat->lines.size();
}

static int RowToLine(const LOGWIN *dat, int row)
{
	if (row < 0)
		return -1;

	if (IsFiltering(dat))
		return (row < (int)dat->view.size()) ? dat->view[row] : -1;

	return (row < (int)dat->lines.size()) ? row : -1;
}

// bNearest: if the line is hidden by the filter, return the next visible row instead
static int LineToRow(const LOGWIN *dat, int line, bool bNearest)
{
	if (line < 0)
		return -1;

	if (!IsFiltering(dat))
		return (line < (int)dat->lines.size()) ? line : -1;

	auto it = std::lower_bound(dat->view.begin(), dat->view.end(), line);
	if (it != dat->view.end() && (*it == line || bNearest))
		return int(it - dat->view.begin());
	if (bNearest && !dat->view.empty())
		return (int)dat->view.size() - 1;
	return -1;
}

static void AddLine(LOGWIN *dat, const wchar_t *text, int image)
{
	LOGLINE line = { mir_wstrdup(text ? text : L""), image };
	dat->lines.push_back(line);

	int idx = (int)dat->lines.size() - 1;
	if (IsSearching(dat) && LineMatches(dat, idx)) {
		dat->matchCount++;
		if (dat->bFilter)
			dat->view.push_back(idx);
	}
}

// recalculates the hit count and the filtered view after the search or the lines changed
static void RebuildSearchIndex(LOGWIN *dat)
{
	dat->matchCount = 0;
	dat->view.clear();
	dat->curLine = -1;
	dat->curRank = 0;

	if (!IsSearching(dat))
		return;

	for (int i = 0; i < (int)dat->lines.size(); i++) {
		if (LineMatches(dat, i)) {
			dat->matchCount++;
			if (dat->bFilter)
				dat->view.push_back(i);
		}
	}
}

static void UpdateMatchInfo(LOGWIN *dat)
{
	wchar_t buf[50] = L"", old[50] = L"";
	if (IsSearching(dat))
		mir_snwprintf(buf, L"%d/%d", dat->curRank, dat->matchCount);

	GetDlgItemTextW(dat->hwnd, IDC_MATCHES, old, _countof(old));
	if (mir_wstrcmp(old, buf))
		SetDlgItemTextW(dat->hwnd, IDC_MATCHES, buf);

	bool bNoMatch = IsSearching(dat) && dat->matchCount == 0;
	if (bNoMatch != dat->bNoMatchShown) {
		dat->bNoMatchShown = bNoMatch;
		InvalidateRect(GetDlgItem(dat->hwnd, IDC_SEARCH), nullptr, TRUE);
	}
}

// tells the virtual list view about new lines at the end
static void SyncList(LOGWIN *dat)
{
	ListView_SetItemCountEx(dat->hList, RowCount(dat), LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
	UpdateMatchInfo(dat);
}

// full refresh; selection is dropped because row numbers changed their meaning
static void ResetList(LOGWIN *dat)
{
	ListView_SetItemState(dat->hList, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
	ListView_SetItemCountEx(dat->hList, RowCount(dat), LVSICF_NOSCROLL);
	InvalidateRect(dat->hList, nullptr, FALSE);
	UpdateMatchInfo(dat);
}

static void ClearLines(LOGWIN *dat)
{
	for (auto &it : dat->lines)
		mir_free(it.text);
	dat->lines.clear();
	dat->newline = 0;
}

// drops the oldest lines when the log size limit is exceeded
static void TrimLines(LOGWIN *dat)
{
	int total = (int)dat->lines.size();
	if (total - 1 <= gLimit)
		return;

	int n = total - gLimit + gLimit / 4; // leave only 75% of LIMIT
	if (n > total)
		n = total;

	// rows (not lines) that disappear from the top of the list, and the hits among them
	int k = n, removedHits = 0;
	if (IsSearching(dat))
		for (int i = 0; i < n; i++)
			if (LineMatches(dat, i))
				removedHits++;

	if (IsFiltering(dat)) {
		auto it = std::lower_bound(dat->view.begin(), dat->view.end(), n);
		k = int(it - dat->view.begin());
		dat->view.erase(dat->view.begin(), it);
		for (auto &v : dat->view)
			v -= n;
	}

	for (int i = 0; i < n; i++)
		mir_free(dat->lines[i].text);
	dat->lines.erase(dat->lines.begin(), dat->lines.begin() + n);

	dat->matchCount -= removedHits;
	if (dat->curLine >= 0) {
		dat->curLine -= n;
		if (dat->curLine < 0)
			dat->curLine = -1, dat->curRank = 0;
		else
			dat->curRank -= removedHits;
	}

	// move selection, focus and scroll position along with the remaining lines
	HWND hList = dat->hList;
	std::vector<int> sel;
	for (int i = -1; (i = ListView_GetNextItem(hList, i, LVNI_SELECTED)) >= 0;)
		if (i >= k)
			sel.push_back(i - k);
	int focus = ListView_GetNextItem(hList, -1, LVNI_FOCUSED);
	int top = ListView_GetTopIndex(hList);

	ListView_SetItemState(hList, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
	ListView_SetItemCountEx(hList, RowCount(dat), LVSICF_NOSCROLL);
	for (int i : sel)
		ListView_SetItemState(hList, i, LVIS_SELECTED, LVIS_SELECTED);
	if (focus >= k)
		ListView_SetItemState(hList, focus - k, LVIS_FOCUSED, LVIS_FOCUSED);

	if (!dat->Scroll) {
		int want = (top > k) ? top - k : 0, now = ListView_GetTopIndex(hList);
		RECT rc;
		if (want != now && ListView_GetItemRect(hList, 0, &rc, LVIR_BOUNDS))
			ListView_Scroll(hList, 0, (want - now) * (rc.bottom - rc.top));
	}

	InvalidateRect(hList, nullptr, FALSE);
	UpdateMatchInfo(dat);
}

// reads the search bar and re-runs the search
static void ApplySearch(LOGWIN *dat)
{
	HWND hwnd = dat->hwnd, hList = dat->hList;

	KillTimer(hwnd, TIMER_SEARCH);
	dat->bSearchPending = false;

	// line to keep in view: current match, else focused row, else top row
	int anchor = dat->curLine;
	if (anchor < 0)
		anchor = RowToLine(dat, ListView_GetNextItem(hList, -1, LVNI_FOCUSED));
	if (anchor < 0)
		anchor = RowToLine(dat, ListView_GetTopIndex(hList));

	bool bWasFiltering = IsFiltering(dat);

	wchar_t buf[MAX_WRAPLEN + 1];
	GetDlgItemTextW(hwnd, IDC_SEARCH, buf, _countof(buf));

	dat->bMatchCase = IsDlgButtonChecked(hwnd, IDC_MATCHCASE) == BST_CHECKED;
	dat->bFilter = IsDlgButtonChecked(hwnd, IDC_FILTER) == BST_CHECKED;
	dat->wszPattern = buf;
	if (!dat->bMatchCase)
		for (int i = 0; i < dat->wszPattern.GetLength(); i++)
			dat->wszPattern.SetAt(i, g_pLower[(uint16_t)dat->wszPattern[i]]);

	RebuildSearchIndex(dat);

	if (bWasFiltering || IsFiltering(dat)) {
		ResetList(dat);
		if (dat->Scroll)
			ScrollDown(dat);
		else {
			int row = LineToRow(dat, anchor, true);
			if (row >= 0)
				ListView_EnsureVisible(hList, row, FALSE);
		}
	}
	else {
		InvalidateRect(hList, nullptr, FALSE);
		UpdateMatchInfo(dat);
	}
}

// jumps to the next (dir = 1) or previous (dir = -1) line containing the search text
static void GotoMatch(LOGWIN *dat, int dir)
{
	if (dat->bSearchPending)
		ApplySearch(dat);

	if (!IsSearching(dat)) {
		SetFocus(GetDlgItem(dat->hwnd, IDC_SEARCH));
		return;
	}
	if (dat->matchCount == 0) {
		MessageBeep(MB_OK);
		return;
	}

	HWND hList = dat->hList;
	int nLines = (int)dat->lines.size();

	// start after the current match, else at the focused row, else at the top row
	int line = dat->curLine;
	if (line < 0) {
		line = RowToLine(dat, ListView_GetNextItem(hList, -1, LVNI_FOCUSED));
		if (line < 0)
			line = RowToLine(dat, ListView_GetTopIndex(hList));
		if (line < 0)
			line = 0;
		line -= dir; // so that the start line itself is checked first
	}

	for (int i = 0; i < nLines; i++) {
		line += dir;
		if (line >= nLines)
			line = 0;
		else if (line < 0)
			line = nLines - 1;

		if (!LineMatches(dat, line))
			continue;

		dat->curLine = line;
		dat->curRank = 0;
		for (int j = 0; j <= line; j++)
			if (LineMatches(dat, j))
				dat->curRank++;

		// otherwise new log lines would immediately scroll the match away
		if (dat->Scroll)
			SendMessage(dat->hwnd, WM_COMMAND, IDC_SCROLL, 0);

		int row = LineToRow(dat, line, false);
		ListView_SetItemState(hList, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
		ListView_SetItemState(hList, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
		ListView_EnsureVisible(hList, row, FALSE);
		InvalidateRect(hList, nullptr, FALSE);
		UpdateMatchInfo(dat);
		return;
	}
}

// draws one list row with all search hits highlighted
static LRESULT DrawListItem(LOGWIN *dat, NMLVCUSTOMDRAW *cd)
{
	switch (cd->nmcd.dwDrawStage) {
	case CDDS_PREPAINT:
		return CDRF_NOTIFYITEMDRAW;
	case CDDS_ITEMPREPAINT:
		break;
	default:
		return CDRF_DODEFAULT;
	}

	HWND hList = dat->hList;
	int row = (int)cd->nmcd.dwItemSpec;
	int line = RowToLine(dat, row);
	if (line < 0)
		return CDRF_DODEFAULT;

	HDC hdc = cd->nmcd.hdc;
	RECT rcRow, rcIcon, rcLabel;
	if (!ListView_GetItemRect(hList, row, &rcRow, LVIR_BOUNDS) || !ListView_GetItemRect(hList, row, &rcIcon, LVIR_ICON) || !ListView_GetItemRect(hList, row, &rcLabel, LVIR_LABEL))
		return CDRF_DODEFAULT;

	UINT state = ListView_GetItemState(hList, row, LVIS_SELECTED | LVIS_FOCUSED);
	bool bFocus = GetFocus() == hList;

	COLORREF clBack = ListView_GetBkColor(hList), clText = ListView_GetTextColor(hList);
	if (clBack == CLR_NONE)
		clBack = GetSysColor(COLOR_WINDOW);
	if (state & LVIS_SELECTED) {
		clBack = GetSysColor(bFocus ? COLOR_HIGHLIGHT : COLOR_BTNFACE);
		clText = GetSysColor(bFocus ? COLOR_HIGHLIGHTTEXT : COLOR_BTNTEXT);
	}

	HBRUSH hbr = CreateSolidBrush(clBack);
	FillRect(hdc, &rcRow, hbr);
	DeleteObject(hbr);

	auto &L = dat->lines[line];
	ImageList_Draw(gImg, L.image, hdc, rcIcon.left, rcIcon.top + (rcIcon.bottom - rcIcon.top - LOGICONY_SIZE) / 2, ILD_TRANSPARENT);

	HFONT hOldFont = (HFONT)SelectObject(hdc, (HFONT)SendMessage(hList, WM_GETFONT, 0, 0));
	TEXTMETRIC tm;
	GetTextMetrics(hdc, &tm);
	int x = rcLabel.left + 2, y = rcLabel.top + (rcLabel.bottom - rcLabel.top - tm.tmHeight) / 2;
	int tlen = (int)mir_wstrlen(L.text), plen = dat->wszPattern.GetLength();
	SetBkMode(hdc, TRANSPARENT);

	HBRUSH hbrHit = CreateSolidBrush((line == dat->curLine) ? CLR_CURRENT : CLR_MATCH);
	SIZE sz;
	for (int start = 0; start < tlen;) {
		int pos = FindHit(dat, L.text, start);
		int end = (pos < 0) ? tlen : pos;
		if (end > start) {
			SetTextColor(hdc, clText);
			ExtTextOutW(hdc, x, y, ETO_CLIPPED, &rcLabel, L.text + start, end - start, nullptr);
			GetTextExtentPoint32W(hdc, L.text + start, end - start, &sz);
			x += sz.cx;
		}
		if (pos < 0)
			break;

		GetTextExtentPoint32W(hdc, L.text + pos, plen, &sz);
		RECT rcHit = { x, rcLabel.top, x + sz.cx, rcLabel.bottom };
		if (IntersectRect(&rcHit, &rcHit, &rcLabel))
			FillRect(hdc, &rcHit, hbrHit);
		SetTextColor(hdc, RGB(0, 0, 0));
		ExtTextOutW(hdc, x, y, ETO_CLIPPED, &rcLabel, L.text + pos, plen, nullptr);
		x += sz.cx;
		start = pos + plen;
	}
	DeleteObject(hbrHit);

	if (bFocus && (state & LVIS_FOCUSED))
		DrawFocusRect(hdc, &rcRow);

	SelectObject(hdc, hOldFont);
	return CDRF_SKIPDEFAULT;
}

////////////////////////////////////////////////////////////////////////////////

static void ShowConsole(int show)
{
	if (!hwndConsole || !pActive)
		return;

	gVisible = show;

	HWND hwnd = nullptr;
	if (show) {
		hwnd = GetForegroundWindow();
		if (InMsgs == OutMsgs)
			ScrollDown(pActive);
	}
	ShowWindow(hwndConsole, show ? SW_SHOW : SW_HIDE);
	g_plugin.setByte("Show", (uint8_t)(show ? 1 : 0));

	if (hwnd)
		SetForegroundWindow(hwnd);

	if (show)
		RedrawWindow(pActive->hList, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW | RDW_ERASE);

	if (hMenu)
		Menu_ModifyItem(hMenu, show ? LPGENW("Hide Console") : LPGENW("Show Console"));

	if (hTTBButt)
		CallService(MS_TTB_SETBUTTONSTATE, (WPARAM)hTTBButt, show ? TTBST_PUSHED : 0);
}

////////////////////////////////////////////////////////////////////////////////

static INT_PTR ShowHideConsole(WPARAM, LPARAM)
{
	if (hwndConsole)
		ShowConsole(!IsWindowVisible(hwndConsole));

	return 0;
}

////////////////////////////////////////////////////////////////////////////////

int LogResize(HWND hwnd, LPARAM, UTILRESIZECONTROL *urc)
{
	switch (urc->wId) {
	case IDC_LIST:
		ListView_SetColumnWidth(GetDlgItem(hwnd, IDC_LIST), 0, urc->dlgNewSize.cx - 25);
		return RD_ANCHORX_WIDTH | RD_ANCHORY_HEIGHT;
	case IDC_SEARCH:
		return RD_ANCHORX_WIDTH | RD_ANCHORY_TOP;
	case IDC_FINDPREV:
	case IDC_FINDNEXT:
	case IDC_MATCHCASE:
	case IDC_FILTER:
	case IDC_MATCHES:
	case IDC_STARTALL:
	case IDC_PAUSEALL:
	case IDC_CLOSE:
		return RD_ANCHORX_RIGHT | RD_ANCHORY_TOP;
	default:
		return RD_ANCHORX_LEFT | RD_ANCHORY_TOP;
	}
}

////////////////////////////////////////////////////////////////////////////////

typedef struct
{
	UINT control;
	UINT icon;
	int  type;
	wchar_t *tooltip;
} controlinfo;


static controlinfo ctrls[] =
{
	// IDC_SCROLL & IDC_PAUSE must be first
	{ IDC_SCROLL, IDI_SCROLL, BUTTONSETASFLATBTN, LPGENW("Scrolling (Ctrl+Q)") },
	{ IDC_PAUSE, IDI_STARTED, BUTTONSETASFLATBTN, LPGENW("Pause logging (Ctrl+P)") },
	{ IDC_SAVE, IDI_SAVE, BUTTONSETASFLATBTN, LPGENW("Save log to file (Ctrl+S)") },
	{ IDC_COPY, IDI_COPY, BUTTONSETASFLATBTN, LPGENW("Copy selected log (Ctrl+C)") },
	{ IDC_DELETE, IDI_DELETE, BUTTONSETASFLATBTN, LPGENW("Delete selected (Del)") },
	{ IDC_OPTIONS, IDI_OPTIONS, BUTTONSETASFLATBTN, LPGENW("Log options (Ctrl+O)") },
	{ IDC_STARTALL, IDI_START, BUTTONSETASFLATBTN, LPGENW("Start logging in all tabs") },
	{ IDC_PAUSEALL, IDI_PAUSE, BUTTONSETASFLATBTN, LPGENW("Pause logging in all tabs") },
	{ IDC_CLOSE, IDI_CLOSE, BUTTONSETASFLATBTN, LPGENW("Close tab (Ctrl+W)") },
};

// search bar buttons (text instead of icons)
static struct
{
	UINT control;
	bool bToggle;
	const wchar_t *text;
	const wchar_t *tooltip;
}
searchCtrls[] =
{
	{ IDC_FINDPREV, false, L"\x25B2", LPGENW("Previous match (Shift+F3)") },
	{ IDC_FINDNEXT, false, L"\x25BC", LPGENW("Next match (F3, Enter)") },
	{ IDC_MATCHCASE, true, L"Aa", LPGENW("Match case") },
	{ IDC_FILTER, true, LPGENW("Filter"), LPGENW("Show only matching lines") },
};

////////////////////////////////////////////////////////////////////////////////

static LRESULT CALLBACK SubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	int ctrl;

	switch (msg) {
	case WM_KEYDOWN:
		ctrl = GetKeyState(VK_CONTROL) & 0x8000;
		if (wParam == VK_DELETE && !ctrl) {
			SendMessage(GetParent(hwnd), WM_COMMAND, IDC_DELETE, 0);
			break;
		}

		if (wParam == VK_LEFT && ctrl) {
			NMHDR nmhdr = {};
			int tab = TabCtrl_GetCurSel(hTabs);

			if (tab == 0)
				tab = TabCtrl_GetItemCount(hTabs) - 1;
			else
				tab--;

			TabCtrl_SetCurSel(hTabs, tab);
			nmhdr.code = TCN_SELCHANGE;
			SendMessage(hwndConsole, WM_NOTIFY, IDC_TABS, (LPARAM)&nmhdr);
			break;
		}

		if (wParam == VK_RIGHT && ctrl) {
			NMHDR nmhdr = {};
			int tab = TabCtrl_GetCurSel(hTabs);
			int count = TabCtrl_GetItemCount(hTabs);
			tab = (tab + 1) % count;

			TabCtrl_SetCurSel(hTabs, tab);
			nmhdr.code = TCN_SELCHANGE;
			SendMessage(hwndConsole, WM_NOTIFY, IDC_TABS, (LPARAM)&nmhdr);
			break;
		}

		if (wParam == VK_F3) {
			SendMessage(GetParent(hwnd), WM_COMMAND, (GetKeyState(VK_SHIFT) & 0x8000) ? IDC_FINDPREV : IDC_FINDNEXT, 0);
			return 0;
		}

		break;

	case WM_CHAR:
		// CTRL
		if (!(GetKeyState(VK_CONTROL) & 0x8000))
			break;

		switch (wParam) {

		case 6: // Ctrl+F
			{
				HWND hSearch = GetDlgItem(GetParent(hwnd), IDC_SEARCH);
				SetFocus(hSearch);
				SendMessage(hSearch, EM_SETSEL, 0, -1);
			}
			return 0;

		case 1:	// Ctrl+A
			if (ListView_GetSelectedCount(hwnd) != (UINT)ListView_GetItemCount(hwnd))
				ListView_SetItemState(hwnd, -1, LVIS_SELECTED, LVIS_SELECTED);
			return 0;

		case 3: // Ctrl+D
			SendMessage(GetParent(hwnd), WM_COMMAND, IDC_COPY, 0);
			return 0;

		case 15: // Ctrl+O
			SendMessage(GetParent(hwnd), WM_COMMAND, IDC_OPTIONS, 0);
			return 0;

		case 16: // Ctrl+P
			SendMessage(GetParent(hwnd), WM_COMMAND, IDC_PAUSE, 0);
			return 0;

		case 17: // Ctrl+Q
			SendMessage(GetParent(hwnd), WM_COMMAND, IDC_SCROLL, 0);
			return 0;

		case 19: // Ctrl+S
			SendMessage(GetParent(hwnd), WM_COMMAND, IDC_SAVE, 0);
			return 0;

		case 23: // Ctrl+W
			SendMessage(GetParent(hwnd), WM_COMMAND, IDC_CLOSE, 0);
			return 0;
		}
		break;
	}
	return mir_callNextSubclass(hwnd, SubclassProc, msg, wParam, lParam);
}

// search box: Enter / Shift+Enter / F3 navigate, Esc clears the search or returns to the log
static LRESULT CALLBACK SearchEditProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg) {
	case WM_GETDLGCODE:
		if (wParam == VK_RETURN || wParam == VK_ESCAPE)
			return mir_callNextSubclass(hwnd, SearchEditProc, msg, wParam, lParam) | DLGC_WANTALLKEYS;
		break;

	case WM_KEYDOWN:
		switch (wParam) {
		case VK_RETURN:
		case VK_F3:
			SendMessage(GetParent(hwnd), WM_COMMAND, (GetKeyState(VK_SHIFT) & 0x8000) ? IDC_FINDPREV : IDC_FINDNEXT, 0);
			return 0;

		case VK_ESCAPE:
			if (GetWindowTextLengthW(hwnd))
				SetWindowTextW(hwnd, L"");
			else
				SetFocus(GetDlgItem(GetParent(hwnd), IDC_LIST));
			return 0;
		}
		break;

	case WM_CHAR:
		switch (wParam) {
		case '\r': case '\n': case 27: // handled in WM_KEYDOWN, avoid the beep
			return 0;
		case 1: // Ctrl+A
		case 6: // Ctrl+F
			SendMessage(hwnd, EM_SETSEL, 0, -1);
			return 0;
		}
		break;
	}
	return mir_callNextSubclass(hwnd, SearchEditProc, msg, wParam, lParam);
}

////////////////////////////////////////////////////////////////////////////////

static INT_PTR CALLBACK LogDlgProc(HWND hwndDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
	LOGWIN *dat = (LOGWIN *)GetWindowLongPtr(hwndDlg, GWLP_USERDATA);

	switch (message) {
	case WM_INITDIALOG:
	{
		dat = (LOGWIN *)lParam;

		dat->hwnd = hwndDlg;
		dat->Scroll = 1;
		dat->Paused = 0;
		dat->hList = GetDlgItem(hwndDlg, IDC_LIST);

		SetWindowLongPtr(hwndDlg, GWLP_USERDATA, (LONG_PTR)dat);
		mir_subclassWindow(dat->hList, SubclassProc);

		// init buttons
		for (int i = 0; i < _countof(ctrls); i++) {
			HWND hwnd = GetDlgItem(hwndDlg, ctrls[i].control);
			SendMessage(hwnd, ctrls[i].type, 0, 0);
			SendMessage(hwnd, BM_SETIMAGE, IMAGE_ICON, (LPARAM)hIcons[i + ICON_FIRST]);
			SendMessage(hwnd, BUTTONADDTOOLTIP, (WPARAM)TranslateW(ctrls[i].tooltip), BATF_UNICODE);
		}

		// init search bar
		for (auto &it : searchCtrls) {
			HWND hwnd = GetDlgItem(hwndDlg, it.control);
			SendMessage(hwnd, BUTTONSETASFLATBTN, TRUE, 0);
			if (it.bToggle)
				SendMessage(hwnd, BUTTONSETASPUSHBTN, TRUE, 0);
			SendMessage(hwnd, WM_SETFONT, (WPARAM)hfSearch, FALSE);
			SetWindowTextW(hwnd, (it.control == IDC_FILTER) ? TranslateW(it.text) : it.text);
			SendMessage(hwnd, BUTTONADDTOOLTIP, (WPARAM)TranslateW(it.tooltip), BATF_UNICODE);
		}
		{
			HWND hSearch = GetDlgItem(hwndDlg, IDC_SEARCH);
			SendMessage(hSearch, WM_SETFONT, (WPARAM)hfSearch, FALSE);
			SendMessage(hSearch, EM_LIMITTEXT, MAX_WRAPLEN, 0);
			SendMessage(hSearch, EM_SETCUEBANNER, TRUE, (LPARAM)TranslateT("Search (Ctrl+F)"));
			mir_subclassWindow(hSearch, SearchEditProc);
			SendDlgItemMessage(hwndDlg, IDC_MATCHES, WM_SETFONT, (WPARAM)hfSearch, FALSE);
		}

		CheckDlgButton(hwndDlg, IDC_SCROLL, dat->Scroll ? BST_CHECKED : BST_UNCHECKED);
		SendDlgItemMessage(hwndDlg, IDC_SCROLL, BM_SETIMAGE, IMAGE_ICON, (LPARAM)hIcons[(dat->Scroll ? ICON_SCROLL : ICON_NOSCROLL)]);

		if (gSingleMode) {
			ShowWindow(GetDlgItem(hwndDlg, IDC_PAUSEALL), SW_HIDE);
			ShowWindow(GetDlgItem(hwndDlg, IDC_STARTALL), SW_HIDE);
			ShowWindow(GetDlgItem(hwndDlg, IDC_CLOSE), SW_HIDE);
		}

		// init listview (virtual: the lines live in dat->lines)
		LVCOLUMN sLC;
		ListView_SetImageList(dat->hList, gImg, LVSIL_SMALL);
		sLC.mask = LVCF_FMT | LVCF_WIDTH;
		sLC.fmt = LVCFMT_LEFT;
		sLC.cx = 630;
		ListView_InsertColumn(dat->hList, 0, &sLC);
		ListView_SetExtendedListViewStyle(dat->hList, LVS_EX_FULLROWSELECT);

		AddLine(dat, TranslateT("*** Console started ***"), gIcons ? IMG_INFO : IMG_EMPTY);
		SyncList(dat);

		SendMessage(hwndDlg, WM_SIZE, 0, 0);
	}
	break;

	case HM_DUMP:
		if (!lParam) break;
		if (dat && !dat->Paused) {
			wchar_t szBreak;
			uint32_t len, tmplen;
			uint32_t wraplen = gWrapLen;
			wchar_t *str = ((DUMPMSG *)lParam)->szMsg;
			int image = IMG_EMPTY;

			str = wcstok(str, L"\n");

			if (gIcons && str != nullptr) {
				if (wcsstr(str, L"Data received")) {
					if (gSeparator) AddLine(dat, L"", IMG_EMPTY);
					image = IMG_IN;
				}
				else if (wcsstr(str, L"Data sent")) {
					if (gSeparator) AddLine(dat, L"", IMG_EMPTY);
					image = IMG_OUT;
				}
				else {
					if (gSeparator && dat->newline) {
						AddLine(dat, L"", IMG_EMPTY);
						dat->newline = 0;
					}
					image = IMG_INFO;
				}
			}

			while (str != nullptr) {
				wchar_t *pszText = &str[0];
				tmplen = len = (uint32_t)mir_wstrlen(pszText);

				while (len > wraplen) {
					szBreak = pszText[wraplen];
					pszText[wraplen] = 0;
					AddLine(dat, pszText, image);
					pszText[wraplen] = szBreak;
					len -= wraplen;
					pszText = &str[0] + tmplen - len;

					dat->newline = 1;
					image = IMG_EMPTY;
				}

				if (len && pszText[len - 1] == '\r')
					pszText[len - 1] = 0;

				AddLine(dat, pszText, image);

				str = wcstok(nullptr, L"\n");

				if (str) dat->newline = 1;
				image = IMG_EMPTY;
			}

			if ((int)dat->lines.size() - 1 > gLimit)
				TrimLines(dat);
			else
				SyncList(dat);

			if (gVisible && dat == pActive && dat->Scroll == 1 && RowCount(dat) > 0)
				ListView_EnsureVisible(dat->hList, RowCount(dat) - 1, FALSE);
		}

		mir_free((DUMPMSG *)lParam);
		return TRUE;

	case WM_SIZE:
		SetWindowPos(hwndDlg, HWND_TOP, rcTabs.left, rcTabs.top, rcTabs.right - rcTabs.left, rcTabs.bottom - rcTabs.top, SWP_SHOWWINDOW);
		Utils_ResizeDialog(hwndDlg, g_plugin.getInst(), MAKEINTRESOURCEA(IDD_LOG), LogResize);
		break;

	case WM_TIMER:
		if (dat && wParam == TIMER_SEARCH)
			ApplySearch(dat);
		break;

	case WM_CTLCOLOREDIT:
		if (dat && dat->bNoMatchShown && (HWND)lParam == GetDlgItem(hwndDlg, IDC_SEARCH)) {
			SetBkColor((HDC)wParam, CLR_NOMATCH);
			return (INT_PTR)hbrNoMatch;
		}
		break;

	case WM_NOTIFY:
		if (!dat)
			break;

		if (((LPNMHDR)lParam)->idFrom == IDC_LIST) {
			switch (((LPNMHDR)lParam)->code) {
			case LVN_GETDISPINFO:
			{
				NMLVDISPINFO *di = (NMLVDISPINFO *)lParam;
				int line = RowToLine(dat, di->item.iItem);
				if (line < 0)
					break;
				if ((di->item.mask & LVIF_TEXT) && di->item.pszText && di->item.cchTextMax > 0)
					mir_wstrncpy(di->item.pszText, dat->lines[line].text, di->item.cchTextMax);
				if (di->item.mask & LVIF_IMAGE)
					di->item.iImage = dat->lines[line].image;
				break;
			}
			case LVN_ODFINDITEM: // no type-ahead search in the log
				SetWindowLongPtr(hwndDlg, DWLP_MSGRESULT, -1);
				return TRUE;

			case NM_CUSTOMDRAW:
				if (IsSearching(dat)) {
					SetWindowLongPtr(hwndDlg, DWLP_MSGRESULT, DrawListItem(dat, (NMLVCUSTOMDRAW *)lParam));
					return TRUE;
				}
				break;
			}
		}
		break;

	case WM_COMMAND:
		if (!dat)
			break;

		switch (LOWORD(wParam)) {
		case IDC_SEARCH:
			if (HIWORD(wParam) == EN_CHANGE) {
				dat->bSearchPending = true;
				SetTimer(hwndDlg, TIMER_SEARCH, SEARCH_DELAY, nullptr);
			}
			break;
		case IDC_MATCHCASE:
		case IDC_FILTER:
			ApplySearch(dat);
			break;
		case IDC_FINDNEXT:
			GotoMatch(dat, 1);
			break;
		case IDC_FINDPREV:
			GotoMatch(dat, -1);
			break;

		case IDC_PAUSE:
			dat->Paused = !(dat->Paused);
			AddLine(dat, (dat->Paused) ? TranslateT("*** Console paused ***") : TranslateT("*** Console resumed ***"), IMG_INFO);
			SyncList(dat);
			CheckDlgButton(hwndDlg, IDC_PAUSE, (dat->Paused) ? BST_CHECKED : BST_UNCHECKED);
			SendDlgItemMessage(hwndDlg, IDC_PAUSE, BM_SETIMAGE, IMAGE_ICON, (LPARAM)hIcons[((dat->Paused) ? ICON_PAUSED : ICON_STARTED)]);
			break;

		case IDC_SCROLL:
			dat->Scroll = !(dat->Scroll);
			CheckDlgButton(hwndDlg, IDC_SCROLL, (dat->Scroll) ? BST_CHECKED : BST_UNCHECKED);
			SendDlgItemMessage(hwndDlg, IDC_SCROLL, BM_SETIMAGE, IMAGE_ICON, (LPARAM)hIcons[((dat->Scroll) ? ICON_SCROLL : ICON_NOSCROLL)]);
			break;

		case IDC_COPY:
		{
			// selected rows, or all visible rows (respects the filter)
			int flags = ListView_GetSelectedCount(dat->hList) ? LVNI_SELECTED : LVNI_ALL;
			CMStringW buf;
			for (int idx = -1; (idx = ListView_GetNextItem(dat->hList, idx, flags)) >= 0;) {
				int line = RowToLine(dat, idx);
				if (line >= 0)
					buf.AppendFormat(L"%s\r\n", dat->lines[line].text);
			}

			if (!buf.IsEmpty())
				Utils_ClipboardCopy(MClipUnicode(buf));
			break;
		}
		case IDC_DELETE:
		{
			int count = ListView_GetSelectedCount(dat->hList);
			if (!count) break;

			if (!IsFiltering(dat) && count == RowCount(dat)) {
				ClearLines(dat);
				AddLine(dat, TranslateT("*** Console cleared ***"), IMG_INFO);
			}
			else {
				std::vector<bool> del(dat->lines.size());
				for (int idx = -1; (idx = ListView_GetNextItem(dat->hList, idx, LVNI_SELECTED)) >= 0;) {
					int line = RowToLine(dat, idx);
					if (line >= 0)
						del[line] = true;
				}

				size_t out = 0;
				for (size_t i = 0; i < dat->lines.size(); i++) {
					if (del[i])
						mir_free(dat->lines[i].text);
					else
						dat->lines[out++] = dat->lines[i];
				}
				dat->lines.resize(out);
			}

			RebuildSearchIndex(dat);
			ResetList(dat);
		}
		break;

		case IDC_SAVE:
		{
			wchar_t szFile[MAX_PATH];

			if (!Openfile(szFile, ListView_GetSelectedCount(dat->hList))) break;

			FILE *fp = _wfopen(szFile, L"wt");
			if (fp) {
				int flags = ListView_GetSelectedCount(dat->hList) ? LVNI_SELECTED : LVNI_ALL;
				for (int idx = -1; (idx = ListView_GetNextItem(dat->hList, idx, flags)) >= 0;) {
					int line = RowToLine(dat, idx);
					if (line >= 0)
						fwprintf(fp, L"%s\n", dat->lines[line].text);
				}
				fclose(fp);
			}
			break;
		}
		case IDC_OPTIONS:
			CallServiceSync(MS_NETLIB_LOGWIN, 0, 0);
			break;
		case IDC_STARTALL:
			SendMessage(hwndConsole, HM_PAUSEALL, 0, 0);
			break;
		case IDC_PAUSEALL:
			SendMessage(hwndConsole, HM_PAUSEALL, 0, 1);
			break;
		case IDC_CLOSE:
			if (tabCount > 1)
				SendMessage(hwndDlg, WM_CLOSE, 0, 0);
			break;
		}
		break;

	case WM_CLOSE:
		DestroyWindow(hwndDlg);
		break;

	case WM_DESTROY:
		KillTimer(hwndDlg, TIMER_SEARCH);
		SendMessage(hwndConsole, HM_REMOVE, 0, (LPARAM)dat);
		break;
	}

	return FALSE;
}


////////////////////////////////////////////////////////////////////////////////

int ConsoleResize(HWND, LPARAM, UTILRESIZECONTROL *urc)
{
	switch (urc->wId) {
	case IDC_TABS:
		return RD_ANCHORX_WIDTH | RD_ANCHORY_HEIGHT;
	default:
		return RD_ANCHORX_LEFT | RD_ANCHORY_TOP;
	}
}


static INT_PTR CALLBACK ConsoleDlgProc(HWND hwndDlg, UINT message, WPARAM wParam, LPARAM lParam)
{
	switch (message) {
	case WM_INITDIALOG:
	{
		wchar_t title[MAX_PATH];
		wchar_t name[MAX_PATH] = { 0 };
		wchar_t path[MAX_PATH] = { 0 };

		hTabs = GetDlgItem(hwndDlg, IDC_TABS);

		// restore position
		Utils_RestoreWindowPosition(hwndDlg, NULL, MODULENAME, MODULENAME, RWPF_HIDDEN);

		Profile_GetNameW(_countof(name), name);
		Profile_GetPathW(_countof(path), path);

		mir_snwprintf(title, L"%s - %s\\%s", TranslateT("Miranda Console"), path, name);

		SetWindowText(hwndDlg, title);
		SendMessage(hwndDlg, WM_SETICON, ICON_BIG, (LPARAM)hIcons[0]);

		SendMessage(hwndDlg, HM_ADD, 0, 0);
		PostMessage(hwndDlg, WM_SIZE, 0, 0);
		break;
	}
	case HM_DUMP:
	{
		// lParam = DUMPMSG
		int idx;
		LOGWIN *lw;
		LOGWIN lw2; // search key only, Module is not owned
		DUMPMSG *dumpMsg = (DUMPMSG *)lParam;

		if (!pActive) {
			mir_free(dumpMsg);
			break;
		}

		if (!gSingleMode) {
			lw2.Module = dumpMsg->szModule;
			if (!List_GetIndex(&lModules, &lw2, &idx))
				SendMessage(hwndDlg, HM_ADD, (WPARAM)idx, (LPARAM)dumpMsg->szModule);

			lw = (LOGWIN *)lModules.items[idx];
		}
		else
			lw = pActive;

		if (lw->hwnd)
			SendMessage(lw->hwnd, HM_DUMP, wParam, lParam);
		else
			PostMessage(hwndDlg, HM_DUMP, wParam, lParam); // loop msg until window will be ready

		return TRUE;
	}
	case HM_ADD:
	{
		// wParam = index, lParam = module name
		LOGWIN *lw;
		COLORREF col;
		TCITEM tci = { 0 };
		int idx = (int)wParam;
		char *str = (char *)lParam;

		if (!str) str = ""; // startup window

		lw = new LOGWIN();
		lw->Module = (char *)mir_strdup(str);
		List_Insert(&lModules, lw, idx);

		if (!gSingleMode && lParam) {
			tci.mask = TCIF_PARAM | TCIF_TEXT;
			tci.lParam = (LPARAM)lw;

			tci.pszText = mir_a2u(lw->Module);
			idx = TabCtrl_InsertItem(hTabs, tabCount, &tci);
			mir_free(tci.pszText);

			tabCount++;
		}

		GetClientRect(hTabs, &rcTabs);
		TabCtrl_AdjustRect(hTabs, FALSE, &rcTabs);

		CreateDialogParam(g_plugin.getInst(), MAKEINTRESOURCE(IDD_LOG), hwndDlg, LogDlgProc, (LPARAM)lw);
		ShowWindow(lw->hwnd, (tabCount > 1) ? SW_HIDE : SW_SHOWNOACTIVATE);

		if (pActive)
		{
			col = ListView_GetBkColor(pActive->hList);
			ListView_SetBkColor(lw->hList, col);
			ListView_SetTextBkColor(lw->hList, col);

			col = ListView_GetTextColor(pActive->hList);
			ListView_SetTextColor(lw->hList, col);

			if (hfLogFont)
				SendMessage(lw->hList, WM_SETFONT, (WPARAM)hfLogFont, TRUE);
		}

		// hide startup window
		if (tabCount == 1) {
			ShowWindow(pActive->hwnd, SW_HIDE);
			PostMessage(pActive->hwnd, WM_CLOSE, 0, 0);
			pActive = lw;
		}

		if (!pActive)
			pActive = lw;

		return TRUE;
	}
	case HM_REMOVE:
	{
		// lParam = LOGWIN
		LOGWIN *lw = (LOGWIN *)lParam;

		if (!lw) break;

		if (lw == pActive) {
			int tab = TabCtrl_GetCurSel(hTabs);
			if (tab >= 0) {
				TCITEM tci = { 0 };

				TabCtrl_DeleteItem(hTabs, tab);
				tabCount--;
				if (tabCount) {
					tab--;
					if (tab < 0) tab = 0;
					TabCtrl_SetCurSel(hTabs, tab);

					tci.mask = TCIF_PARAM;
					TabCtrl_GetItem(hTabs, tab, &tci);
					pActive = (LOGWIN *)tci.lParam;
					SendMessage(pActive->hwnd, WM_SIZE, 0, 0);
					ScrollDown(pActive);
					ShowWindow(pActive->hwnd, SW_SHOWNOACTIVATE);
					SetFocus(pActive->hList);
				}
				else
					pActive = nullptr;
			}
		}

		List_RemovePtr(&lModules, lw);
		mir_free(lw->Module);
		delete lw;
		return TRUE;
	}
	case HM_SETFONT:
	{
		// wParam = font, lParam = font color
		int i;
		LOGWIN *lw;
		for (i = 0; i < lModules.realCount; i++) {
			lw = (LOGWIN *)lModules.items[i];
			ListView_SetTextColor(lw->hList, (COLORREF)lParam);
			if (wParam)
				SendMessage(lw->hList, WM_SETFONT, wParam, TRUE);
		}
		return TRUE;
	}
	case HM_SETCOLOR:
	{
		// wParam = font, lParam = background color
		int i;
		LOGWIN *lw;
		for (i = 0; i < lModules.realCount; i++) {
			lw = (LOGWIN *)lModules.items[i];
			ListView_SetBkColor(lw->hList, (COLORREF)lParam);
			ListView_SetTextBkColor(lw->hList, (COLORREF)lParam);
			if (wParam)
				SendMessage(lw->hList, WM_SETFONT, wParam, TRUE);
		}
		return TRUE;
	}
	case HM_PAUSEALL:
	{
		// lParam = 1 to pause, 0 to start
		int i;
		LOGWIN *lw;
		for (i = 0; i < lModules.realCount; i++) {
			lw = (LOGWIN *)lModules.items[i];
			if (lw->Paused != (int)lParam)
				SendMessage(lw->hwnd, WM_COMMAND, IDC_PAUSE, 0);
		}
		return TRUE;
	}
	case HM_RESTART:
	{
		if (pActive) {
			pActive = nullptr;
			PostMessage(hwndDlg, HM_RESTART, 0, 0);
			return TRUE;
		}
		// close all tabs
		if (!lParam) {
			LOGWIN *lw;
			TabCtrl_DeleteAllItems(hTabs);
			while (lModules.realCount) {
				lw = (LOGWIN *)lModules.items[0];
				SendMessage(lw->hwnd, WM_CLOSE, 0, 0);
			}
			tabCount = 0;
			PostMessage(hwndDlg, HM_RESTART, 0, 1);
			return TRUE;
		}

		LoadSettings();
		SendMessage(hwndDlg, HM_ADD, 0, 0);
		PostMessage(hwndDlg, WM_SIZE, 0, 0);
		SendMessage(hwndDlg, HM_SETFONT, (WPARAM)hfLogFont, (LPARAM)colLogFont);
		SendMessage(hwndDlg, HM_SETCOLOR, (WPARAM)hfLogFont, (LPARAM)colBackground);
		return TRUE;
	}
	case WM_SETFOCUS:
		if (pActive) {
			SetFocus(pActive->hList);
		}
		return TRUE;
	case WM_NOTIFY:
		switch (wParam) {
		case IDC_TABS:
		{
			LPNMHDR lpnmhdr = (LPNMHDR)lParam;
			if (lpnmhdr->code == TCN_SELCHANGE) {
				int newTab = TabCtrl_GetCurSel(hTabs);
				if (newTab >= 0) {
					TCITEM tci = { 0 };
					HWND hOld = pActive->hwnd;

					tci.mask = TCIF_PARAM;

					if (!TabCtrl_GetItem(hTabs, newTab, &tci)) break;

					pActive = (LOGWIN *)tci.lParam;

					SendMessage(pActive->hwnd, WM_SIZE, 0, 0);
					ScrollDown(pActive);
					ShowWindow(hOld, SW_HIDE);
					ShowWindow(pActive->hwnd, SW_SHOWNOACTIVATE);
					SetFocus(pActive->hList);
				}
				else
					SendMessage(pActive->hwnd, WM_SIZE, 0, 0);
			}
			break;
		}
		}
		break;
	case WM_SIZE:
		Utils_ResizeDialog(hwndDlg, g_plugin.getInst(), MAKEINTRESOURCEA(IDD_CONSOLE), ConsoleResize);
		GetClientRect(hTabs, &rcTabs);
		TabCtrl_AdjustRect(hTabs, FALSE, &rcTabs);

		if (pActive)
			SendMessage(pActive->hwnd, WM_SIZE, 0, 0);
		break;

	case WM_GETMINMAXINFO:
	{
		MINMAXINFO *mmi = (MINMAXINFO *)lParam;
		mmi->ptMinTrackSize.x = 400;
		mmi->ptMinTrackSize.y = 200;
		break;
	}
	case WM_CLOSE:
		if (lParam != 1) {
			Utils_SaveWindowPosition(hwndDlg, NULL, MODULENAME, MODULENAME);
			ShowConsole(0);
			return TRUE;
		}
		else
			DestroyWindow(hwndDlg);
		break;
	case WM_DESTROY:
		pActive = nullptr;
		if (hfLogFont) DeleteObject(hfLogFont);
		PostQuitMessage(0);
		break;
	}

	return FALSE;
}


////////////////////////////////////////////////////////////////////////////////

static void __cdecl ConsoleThread(void*)
{
	g_plugin.hConsoleThread = GetCurrentThread();
	MThreadLock threadLock(g_plugin.hConsoleThread);
	CoInitialize(nullptr);

	hwndConsole = CreateDialog(g_plugin.getInst(), MAKEINTRESOURCE(IDD_CONSOLE), nullptr, ConsoleDlgProc);
	if (!hwndConsole)
		return;

	MSG msg;
	while (GetMessage(&msg, nullptr, 0, 0) > 0) {
		switch (msg.message) {
		case HM_DUMP:
			OutMsgs++;
			break;
		}

		if (hwndConsole != nullptr && IsDialogMessage(hwndConsole, &msg)) /* Wine fix. */
			continue;

		TranslateMessage(&msg);
		DispatchMessage(&msg);
	}

	hwndConsole = nullptr;
}

///////////////////////////////////////////////////////////////////////////////

static int OnFastDump(WPARAM wParam, LPARAM lParam)
{
	if (pActive) {
		LOGMSG *logMsg = (LOGMSG *)lParam;
		uint32_t headlen = (uint32_t)mir_strlen(logMsg->pszHead);
		uint32_t msglen = (uint32_t)mir_strlen(logMsg->pszMsg);
		uint32_t len = (headlen + msglen + 1) * sizeof(wchar_t) + sizeof(DUMPMSG);
		DUMPMSG *dumpMsg = (DUMPMSG *)mir_alloc(len);
		wchar_t *str = dumpMsg->szMsg;

		char *szModule = (wParam) ? ((NETLIBUSER *)wParam)->szDescriptiveName.a : "[Core]";
		mir_strncpy(dumpMsg->szModule, szModule, _countof(dumpMsg->szModule));

		wchar_t *ucs2 = mir_a2u(logMsg->pszHead);
		mir_wstrcpy(str, ucs2);
		mir_free(ucs2);

		// try to detect utf8
		ucs2 = mir_utf8decodeW(logMsg->pszMsg);
		if (!ucs2)
			ucs2 = mir_a2u(logMsg->pszMsg);

		mir_wstrcat(str, ucs2);
		mir_free(ucs2);

		InMsgs++;
		PostMessage(hwndConsole, HM_DUMP, 0, (LPARAM)dumpMsg);
	}
	return 0;
}

///////////////////////////////////////////////////////////////////////////////

static void LoadSettings()
{
	gIcons = g_plugin.getByte("ShowIcons", 1);
	gSeparator = g_plugin.getByte("Separator", 1);
	gSingleMode = g_plugin.getByte("SingleMode", 0);

	gWrapLen = g_plugin.getByte("Wrap", DEFAULT_WRAPLEN);
	if (gWrapLen < MIN_WRAPLEN)
		gWrapLen = DEFAULT_WRAPLEN;

	gLimit = g_plugin.getDword("Limit", MIN_LIMIT);
	if (gLimit > MAX_LIMIT) gLimit = MAX_LIMIT;
	if (gLimit < MIN_LIMIT) gLimit = MIN_LIMIT;
}


static void SaveSettings(HWND hwndDlg)
{
	int len = GetDlgItemInt(hwndDlg, IDC_WRAP, nullptr, FALSE);
	if (len < MIN_WRAPLEN)
		len = MIN_WRAPLEN;
	else if (len > MAX_WRAPLEN)
		len = MAX_WRAPLEN;

	gWrapLen = len;
	SetDlgItemInt(hwndDlg, IDC_WRAP, gWrapLen, FALSE);
	g_plugin.setByte("Wrap", (uint8_t)len);

	len = GetDlgItemInt(hwndDlg, IDC_LIMIT, nullptr, FALSE);
	if (len < MIN_LIMIT)
		len = MIN_LIMIT;
	else if (len > MAX_LIMIT)
		len = MAX_LIMIT;

	gLimit = len;
	SetDlgItemInt(hwndDlg, IDC_LIMIT, gLimit, FALSE);
	g_plugin.setDword("Limit", len);

	g_plugin.setByte("SingleMode", (uint8_t)IsDlgButtonChecked(hwndDlg, IDC_SINGLE));
	g_plugin.setByte("Separator", (uint8_t)IsDlgButtonChecked(hwndDlg, IDC_SEPARATOR));
	g_plugin.setByte("ShowIcons", (uint8_t)IsDlgButtonChecked(hwndDlg, IDC_SHOWICONS));

	g_plugin.setByte("ShowAtStart", (uint8_t)IsDlgButtonChecked(hwndDlg, IDC_START));
}


static INT_PTR CALLBACK OptDlgProc(HWND hwndDlg, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg) {
	case WM_INITDIALOG:
		TranslateDialogDefault(hwndDlg);
		CheckDlgButton(hwndDlg, IDC_START, g_plugin.getByte("ShowAtStart", 0) ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(hwndDlg, IDC_SINGLE, gSingleMode ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(hwndDlg, IDC_SHOWICONS, gIcons ? BST_CHECKED : BST_UNCHECKED);
		CheckDlgButton(hwndDlg, IDC_SEPARATOR, gSeparator ? BST_CHECKED : BST_UNCHECKED);
		SetDlgItemInt(hwndDlg, IDC_WRAP, gWrapLen, FALSE);
		SetDlgItemInt(hwndDlg, IDC_LIMIT, gLimit, FALSE);
		break;
	case WM_COMMAND:
		switch (LOWORD(wParam)) {
		case IDC_RESTART:
		{
			if (!pActive) break;
			SaveSettings(hwndDlg);
			PostMessage(hwndConsole, HM_RESTART, 0, 0);
			break;
		}
		case IDC_LIMIT:
		case IDC_WRAP:
			if (HIWORD(wParam) != EN_CHANGE || (HWND)lParam != GetFocus())
				return FALSE;
			SendMessage(GetParent(hwndDlg), PSM_CHANGED, 0, 0);
			break;
		case IDC_START:
		case IDC_SEPARATOR:
		case IDC_SHOWICONS:
		case IDC_SINGLE:
			SendMessage(GetParent(hwndDlg), PSM_CHANGED, 0, 0);
			break;
		}
		break;
	case WM_NOTIFY:
		switch (((LPNMHDR)lParam)->idFrom) {
		case 0:
			switch (((LPNMHDR)lParam)->code) {
			case PSN_APPLY:
			{
				SaveSettings(hwndDlg);
				break;
			}
			}
			break;
		}
		break;
	}
	return FALSE;
}


static int OptInit(WPARAM wParam, LPARAM)
{
	OPTIONSDIALOGPAGE odp = {};
	odp.pszTemplate = MAKEINTRESOURCEA(IDD_OPTIONS);
	odp.szGroup.a = LPGEN("Services");
	odp.szTitle.a = LPGEN("Console");
	odp.pfnDlgProc = OptDlgProc;
	odp.flags = ODPF_BOLDGROUPS;
	g_plugin.addOptions(wParam, &odp);
	return 0;
}

///////////////////////////////////////////////////////////////////////////////

static int OnColourChange(WPARAM, LPARAM)
{
	if (hwndConsole) {
		colBackground = Colour_Get(MODULENAME, "Background");
		if (colBackground != -1)
			SendMessage(hwndConsole, HM_SETCOLOR, (WPARAM)hfLogFont, (LPARAM)colBackground);
	}
	return 0;
}


static int OnFontChange(WPARAM, LPARAM)
{
	if (hwndConsole) {
		HFONT hf = nullptr;
		LOGFONT LogFont = { 0 };
		colLogFont = Font_GetW(L"Console", L"Text", &LogFont);

		if (LogFont.lfHeight != 0) {
			hf = CreateFontIndirectW(&LogFont);

			SendMessageW(hwndConsole, HM_SETFONT, (WPARAM)hf, (LPARAM)colLogFont);

			if (hfLogFont)
				DeleteObject(hfLogFont);
			hfLogFont = hf;
		}
	}
	return 0;
}

static int OnSystemModulesLoaded(WPARAM, LPARAM)
{
	CreateServiceFunction(MS_CONSOLE_SHOW_HIDE, ShowHideConsole);

	FontIDW fid = {};
	mir_wstrncpy(fid.group, LPGENW("Console"), _countof(fid.group));
	mir_wstrncpy(fid.name, LPGENW("Text"), _countof(fid.name));
	mir_strncpy(fid.dbSettingsGroup, MODULENAME, _countof(fid.dbSettingsGroup));
	mir_strncpy(fid.setting, "ConsoleFont", _countof(fid.setting));
	mir_wstrncpy(fid.backgroundGroup, LPGENW("Console"), _countof(fid.backgroundGroup));
	mir_wstrncpy(fid.backgroundName, LPGENW("Background"), _countof(fid.backgroundName));
	fid.flags = FIDF_DEFAULTVALID;
	fid.deffontsettings.charset = DEFAULT_CHARSET;
	fid.deffontsettings.colour = RGB(0, 0, 0);
	fid.deffontsettings.size = 10;
	fid.deffontsettings.style = 0;
	mir_wstrncpy(fid.deffontsettings.szFace, L"Courier", _countof(fid.deffontsettings.szFace));
	g_plugin.addFont(&fid);

	HookEvent(ME_FONT_RELOAD, OnFontChange);

	ColourIDW cid = {};
	mir_wstrncpy(cid.group, LPGENW("Console"), _countof(cid.group));
	mir_wstrncpy(cid.name, LPGENW("Background"), _countof(cid.name));
	mir_strncpy(cid.dbSettingsGroup, MODULENAME, _countof(cid.dbSettingsGroup));
	mir_strncpy(cid.setting, "BgColor", _countof(cid.setting));
	cid.defcolour = RGB(255, 255, 255);
	g_plugin.addColor(&cid);

	HookEvent(ME_COLOUR_RELOAD, OnColourChange);

	HOTKEYDESC hkd = {};
	hkd.pszName = "Console_Show_Hide";
	hkd.szSection.a = "Main";
	hkd.szDescription.a = LPGEN("Show/Hide Console");
	hkd.pszService = MS_CONSOLE_SHOW_HIDE;
	hkd.DefHotKey = HOTKEYCODE(HOTKEYF_EXT, 'C');
	g_plugin.addHotkey(&hkd);

	HookTemporaryEvent(ME_TTB_MODULELOADED, OnTTBLoaded);

	CMenuItem mi(&g_plugin);
	SET_UID(mi, 0x6d97694e, 0x2024, 0x4560, 0xbb, 0xbc, 0x20, 0x62, 0x7e, 0x5, 0xdf, 0xb3);
	mi.flags = CMIF_UNICODE;
	mi.hIcolibItem = hIcons[0];
	mi.position = 1900000000;
	mi.name.w = (IsWindowVisible(hwndConsole)) ? LPGENW("Hide Console") : LPGENW("Show Console");
	mi.pszService = MS_CONSOLE_SHOW_HIDE;
	hMenu = Menu_AddMainMenuItem(&mi);

	OnFontChange(0, 0);
	OnColourChange(0, 0);

	if (g_plugin.getByte("ShowAtStart", 0) || g_plugin.getByte("Show", 1))
		ShowConsole(1);
	else
		ShowConsole(0);

	return 0;
}

static int PreshutdownConsole(WPARAM, LPARAM)
{
	if (hwndConsole)
		PostMessage(hwndConsole, WM_CLOSE, 0, 1);

	return 0;
}

///////////////////////////////////////////////////////////////////////////////

static int stringCompare(LOGWIN *lw1, LOGWIN *lw2)
{
	return mir_strcmp(lw1->Module, lw2->Module);
}

///////////////////////////////////////////////////////////////////////////////

static UINT logicons[] = { IDI_EMPTY, IDI_ARROW, IDI_IN, IDI_OUT, IDI_INFO };

void InitConsole()
{
	lModules.sortFunc = (FSortFunc)stringCompare;
	lModules.increment = 5;

	hIcons[0] = LoadIcon(g_plugin.getInst(), MAKEINTRESOURCE(IDI_CONSOLE));
	hIcons[1] = (HICON)LoadImage(g_plugin.getInst(), MAKEINTRESOURCE(IDI_NOSCROLL), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
	hIcons[2] = (HICON)LoadImage(g_plugin.getInst(), MAKEINTRESOURCE(IDI_PAUSED), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);

	for (int i = 0; i < _countof(ctrls); i++)
		hIcons[i + ICON_FIRST] = (HICON)LoadImage(g_plugin.getInst(), MAKEINTRESOURCE(ctrls[i].icon), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);

	gImg = ImageList_Create(LOGICONX_SIZE, LOGICONY_SIZE, ILC_COLOR24 | ILC_MASK, _countof(logicons), 0);

	for (auto &it : logicons) {
		HICON hIcon = (HICON)LoadImage(g_plugin.getInst(), MAKEINTRESOURCE(it), IMAGE_ICON, LOGICONX_SIZE, LOGICONY_SIZE, 0);
		if (hIcon) {
			ImageList_AddIcon(gImg, hIcon);
			DestroyIcon(hIcon);
		}
	}

	// search: case folding table, search bar font and "no match" brush
	g_pLower = (wchar_t *)mir_alloc(65536 * sizeof(wchar_t));
	for (int i = 0; i < 65536; i++)
		g_pLower[i] = (wchar_t)i;
	CharLowerBuffW(g_pLower + 1, 65535);

	NONCLIENTMETRICSW ncm = {};
	ncm.cbSize = sizeof(ncm);
	if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0))
		hfSearch = CreateFontIndirectW(&ncm.lfMessageFont);
	if (!hfSearch)
		hfSearch = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

	hbrNoMatch = CreateSolidBrush(CLR_NOMATCH);

	LoadSettings();

	mir_forkthread(ConsoleThread);

	HookEvent(ME_SYSTEM_PRESHUTDOWN, PreshutdownConsole);
	HookEvent(ME_SYSTEM_MODULESLOADED, OnSystemModulesLoaded);
	HookEvent(ME_OPT_INITIALISE, OptInit);
	HookEvent(ME_NETLIB_FASTDUMP, OnFastDump);
}

void ShutdownConsole(void)
{
	List_Destroy(&lModules);

	if (gImg)
		ImageList_Destroy(gImg);

	for (int i = 0; i < _countof(hIcons); i++)
		if (hIcons[i])
			DestroyIcon(hIcons[i]);

	if (hwndConsole) {
		EndDialog(hwndConsole, TRUE);
		return; // the console thread may still paint, keep the search resources alive
	}

	if (hbrNoMatch)
		DeleteObject(hbrNoMatch);
	if (hfSearch && hfSearch != (HFONT)GetStockObject(DEFAULT_GUI_FONT))
		DeleteObject(hfSearch);
	mir_free(g_pLower);
	hbrNoMatch = nullptr;
	hfSearch = nullptr;
	g_pLower = nullptr;
}

////////////////////////////////////////////////////////////////////////////////

static int Openfile(wchar_t *outputFile, int selection)
{
	CMStringW wszFilter(FORMAT, L"%s%c*.txt%c%s%c*%c", TranslateT("Text files (*.txt)"), 0, 0, TranslateT("All files"), 0, 0);

	wchar_t *title, filename[MAX_PATH + 2] = L"";
	if (selection)
		title = TranslateT("Save selection to file");
	else
		title = TranslateT("Save log to file");

	OPENFILENAME ofn = { 0 };
	ofn.lStructSize = sizeof(ofn);
	ofn.hwndOwner = hwndConsole;
	ofn.lpstrFile = filename;
	ofn.lpstrFilter = wszFilter;
	ofn.Flags = OFN_HIDEREADONLY | OFN_SHAREAWARE | OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT;
	ofn.lpstrTitle = title;
	ofn.nMaxFile = MAX_PATH;
	ofn.lpstrDefExt = L"txt";
	if (!GetSaveFileNameW(&ofn))
		return 0;

	mir_wstrcpy(outputFile, filename);
	return 1;
}
