/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - input area
//
// Background, rounded input field and send button are drawn with Direct2D.
// For the actual text input a standard EDIT control (not
// RichEdit) is used for now - it provides IME, clipboard, undo and accessibility.
// A fully custom-drawn input field (TSF) is planned as a later stage,
// see README.
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

#pragma comment(lib, "comctl32.lib") // SetWindowSubclass

#define IDC_INPUT 100

static const float PAD_X = 16.0f;
static const float PAD_Y = 10.0f;
static const float SEND_D = 42.0f;
static const float INPUT_PAD_X = 14.0f;
static const float EMOJI_D = 40.0f;
static const int   MAX_LINES = 6;

/////////////////////////////////////////////////////////////////////////////////////////
// image from the clipboard -> file send dialog

static std::vector<CMStringW> g_arTempFiles;

void Composer::CleanTempFiles()
{
	for (auto &it : g_arTempFiles)
		DeleteFileW(it);
	g_arTempFiles.clear();
}

static bool CreateTempImagePath(wchar_t *pwszPath)
{
	wchar_t wszDir[MAX_PATH];
	if (!GetTempPathW(_countof(wszDir), wszDir))
		return false;

	SYSTEMTIME st;
	GetLocalTime(&st);
	for (int i = 0; i < 100; i++) {
		CMStringW wszName(FORMAT, L"%simage_%04d%02d%02d_%02d%02d%02d", wszDir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
		if (i)
			wszName.AppendFormat(L"_%d", i);
		wszName.Append(L".png");

		if (GetFileAttributesW(wszName) == INVALID_FILE_ATTRIBUTES) {
			wcsncpy_s(pwszPath, MAX_PATH, wszName, _TRUNCATE);
			return true;
		}
	}
	return false;
}

// returns true if the clipboard content was taken over (the normal paste must not happen then)
static bool PasteImageAsFile(HWND hwndOwner)
{
	if (!IsClipboardFormatAvailable(CF_BITMAP))
		return false;

	// text that comes together with an image (spreadsheet cells etc.) is pasted as text
	if (IsClipboardFormatAvailable(CF_UNICODETEXT))
		return false;

	auto *pWnd = CMainWindow::Get();
	ChatSession *pSession = pWnd ? pWnd->GetActive() : nullptr;
	if (pSession == nullptr)
		return false;

	MCONTACT hContact = pSession->hContact;
	char *szProto = Proto_GetBaseAccountName(hContact);
	if (szProto == nullptr || !(CallProtoService(szProto, PS_GETCAPS, PFLAGNUM_1, 0) & PF1_FILESEND)) {
		ReportNotice(TranslateT("The protocol of this contact cannot send files."));
		return true;
	}

	if (Proto_GetStatus(szProto) == ID_STATUS_OFFLINE ||
		(Contact::GetStatus(hContact, szProto) == ID_STATUS_OFFLINE && !(CallProtoService(szProto, PS_GETCAPS, PFLAGNUM_4, 0) & PF4_OFFLINEFILES))) {
		ReportNotice(TranslateT("The image cannot be sent while the contact or your account is offline."));
		return true;
	}

	wchar_t wszFile[MAX_PATH];
	bool bSaved = false;
	if (OpenClipboard(hwndOwner)) {
		if (HBITMAP hBitmap = (HBITMAP)GetClipboardData(CF_BITMAP)) {
			if (CreateTempImagePath(wszFile)) {
				IMGSRVC_INFO ii = {};
				ii.cbSize = sizeof(ii);
				ii.hbm = hBitmap;
				ii.pwszName = wszFile;
				ii.dwMask = IMGI_HBITMAP;
				ii.fif = FIF_PNG;
				bSaved = Image_Save(&ii) != 0;
			}
		}
		CloseClipboard();
	}

	if (!bSaved) {
		ReportError(TranslateT("The image from the clipboard could not be saved."));
		return true;
	}

	g_arTempFiles.push_back(wszFile);

	wchar_t *ppFiles[2] = { wszFile, nullptr };
	File::Send(hContact, ppFiles);
	return true;
}

Composer::~Composer()
{
	if (m_hFont) DeleteObject(m_hFont);
	if (m_hBrush) DeleteObject(m_hBrush);
}

bool Composer::Init(HWND hwndParent)
{
	if (!Create(hwndParent))
		return false;

	m_hwndEdit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
		0, 0, 10, 10, m_hwnd, (HMENU)IDC_INPUT, g_plugin.getInst(), nullptr);
	if (m_hwndEdit == nullptr) {
		ReportError(TranslateT("TabNG: the input field could not be created (error %u)."), GetLastError());
		return false;
	}
	SetWindowSubclass(m_hwndEdit, EditSubclassProc, 0, (DWORD_PTR)this);

	ApplyTheme();
	return true;
}

void Composer::ApplyTheme()
{
	if (m_hFont) DeleteObject(m_hFont);
	if (m_hBrush) DeleteObject(m_hBrush);

	m_hFont = CreateFontW(-ToPx(15), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
	m_hBrush = CreateSolidBrush(ToColorRef(CurTheme().inputBg));
	SendMessageW(m_hwndEdit, WM_SETFONT, (WPARAM)m_hFont, TRUE);

	PositionEdit();
	InvalidateRect(m_hwndEdit, nullptr, TRUE);
	Invalidate();
}

void Composer::OnDeviceLost()
{
	m_fmtHint.reset();
	m_dcrt.reset();
	m_fmtOverlay.reset();
}

/////////////////////////////////////////////////////////////////////////////////////////
// Geometry

int Composer::GetDesiredHeightPx() const
{
	TEXTMETRICW tm = {};
	HDC hdc = GetDC(m_hwndEdit);
	HGDIOBJ hOld = SelectObject(hdc, m_hFont);
	GetTextMetricsW(hdc, &tm);
	SelectObject(hdc, hOld);
	ReleaseDC(m_hwndEdit, hdc);

	int editH = m_iLines * tm.tmHeight;
	int pillH = std::max(ToPx(42), editH + ToPx(20));
	return pillH + ToPx(2 * PAD_Y);
}

D2D1_RECT_F Composer::SendButtonRect(const D2D1_SIZE_F &size) const
{
	float right = size.width - PAD_X;
	float bottom = size.height - PAD_Y;
	return D2D1::RectF(right - SEND_D, bottom - SEND_D, right, bottom);
}

// smiley button left of the input field, aligned with the send button
D2D1_RECT_F Composer::EmojiButtonRect(const D2D1_SIZE_F &size) const
{
	auto rcSend = SendButtonRect(size);
	float cy = (rcSend.top + rcSend.bottom) / 2;
	return D2D1::RectF(PAD_X - 4, cy - EMOJI_D / 2, PAD_X - 4 + EMOJI_D, cy + EMOJI_D / 2);
}

D2D1_RECT_F Composer::InputRect(const D2D1_SIZE_F &size) const
{
	return D2D1::RectF(EmojiButtonRect(size).right + 6, PAD_Y, SendButtonRect(size).left - 10, size.height - PAD_Y);
}

void Composer::PositionEdit()
{
	if (!m_hwndEdit)
		return;

	auto rc = InputRect(ClientSizeDip());
	int x = ToPx(rc.left + INPUT_PAD_X), right = ToPx(rc.right - INPUT_PAD_X);
	int y = ToPx(rc.top + 10), bottom = ToPx(rc.bottom - 10);
	SetWindowPos(m_hwndEdit, nullptr, x, y, std::max(10, right - x), std::max(10, bottom - y), SWP_NOZORDER | SWP_NOACTIVATE);
}

void Composer::UpdateHeight()
{
	int iLines = (int)SendMessageW(m_hwndEdit, EM_GETLINECOUNT, 0, 0);
	iLines = std::max(1, std::min(iLines, MAX_LINES));
	if (iLines != m_iLines) {
		m_iLines = iLines;
		if (auto *pWnd = CMainWindow::Get())
			pWnd->Layout();
	}
}

/////////////////////////////////////////////////////////////////////////////////////////
// Text

CMStringW Composer::GetText() const
{
	int len = GetWindowTextLengthW(m_hwndEdit);
	if (len <= 0)
		return CMStringW();

	std::vector<wchar_t> buf(len + 1);
	GetWindowTextW(m_hwndEdit, buf.data(), len + 1);
	return buf.data();
}

void Composer::SetText(const wchar_t *pwszText)
{
	SetWindowTextW(m_hwndEdit, pwszText ? pwszText : L"");
	int len = GetWindowTextLengthW(m_hwndEdit);
	SendMessageW(m_hwndEdit, EM_SETSEL, len, len);
	UpdateHeight();
	Invalidate();
}

void Composer::InsertText(const wchar_t *pwszText, bool bFocus)
{
	CMStringW wszText(pwszText);
	wszText.Replace(L"\r\n", L"\n");
	wszText.Replace(L"\n", L"\r\n");
	SendMessageW(m_hwndEdit, EM_REPLACESEL, TRUE, (LPARAM)wszText.c_str());
	UpdateHeight();
	if (bFocus)
		Focus();
}

/////////////////////////////////////////////////////////////////////////////////////////
// colour emoji in the input box
//
// The EDIT control draws text with GDI, which shows emoji only in black and white. After
// the EDIT has painted, the emoji cells (EM_POSFROMCHAR + GDI width) are painted again
// with Direct2D/DirectWrite colour fonts through a DC render target. Needs Windows 8.1+
// (ID2D1DeviceContext); otherwise the black and white emoji stay.

void Composer::UpdateHasEmoji()
{
	m_bHasEmoji = false;
	int len = GetWindowTextLengthW(m_hwndEdit);
	if (len <= 0)
		return;

	std::vector<wchar_t> buf(len + 1);
	GetWindowTextW(m_hwndEdit, buf.data(), len + 1);
	for (int i = 0; i < len; i++)
		if (Emoji_ClusterLength(buf.data() + i, len - i) > 0) {
			m_bHasEmoji = true;
			break;
		}
}

void Composer::PaintColorEmoji()
{
	if (!m_bHasEmoji || m_bOverlayUnavailable || !m_hwndEdit || D2D::Factory() == nullptr)
		return;

	int len = GetWindowTextLengthW(m_hwndEdit);
	if (len <= 0)
		return;
	std::vector<wchar_t> buf(len + 1);
	GetWindowTextW(m_hwndEdit, buf.data(), len + 1);

	if (!m_dcrt) {
		auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
			D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);
		com_ptr<ID2D1DeviceContext> dc;
		if (FAILED(D2D::Factory()->CreateDCRenderTarget(&props, m_dcrt.put())) || FAILED(m_dcrt.as(dc))) {
			m_dcrt.reset();
			m_bOverlayUnavailable = true;   // no colour fonts on this system
			return;
		}
	}

	HDC hdc = GetDC(m_hwndEdit);
	if (hdc == nullptr)
		return;

	RECT rcClient, rcFormat;
	GetClientRect(m_hwndEdit, &rcClient);
	SendMessageW(m_hwndEdit, EM_GETRECT, 0, (LPARAM)&rcFormat);
	HGDIOBJ hOldFont = SelectObject(hdc, m_hFont);
	TEXTMETRICW tm = {};
	GetTextMetricsW(hdc, &tm);

	float em = (float)(tm.tmHeight - tm.tmInternalLeading);
	if (!m_fmtOverlay || em != m_overlayEm) {
		m_fmtOverlay = D2D::CreateFormatFamily(L"Segoe UI Emoji", std::max(em, 6.0f));
		m_overlayEm = em;
		if (m_fmtOverlay) {
			m_fmtOverlay->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
			m_fmtOverlay->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
			m_fmtOverlay->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
		}
	}

	DWORD dwSelStart = 0, dwSelEnd = 0;
	SendMessageW(m_hwndEdit, EM_GETSEL, (WPARAM)&dwSelStart, (LPARAM)&dwSelEnd);
	bool bFocused = GetFocus() == m_hwndEdit;
	COLORREF crBack = ToColorRef(CurTheme().inputBg), crSel = GetSysColor(COLOR_HIGHLIGHT);

	auto toColor = [](COLORREF cr) { return D2D1::ColorF(GetRValue(cr) / 255.0f, GetGValue(cr) / 255.0f, GetBValue(cr) / 255.0f); };

	HideCaret(m_hwndEdit);
	if (m_fmtOverlay && SUCCEEDED(m_dcrt->BindDC(hdc, &rcClient))) {
		m_dcrt->BeginDraw();
		m_dcrt->PushAxisAlignedClip(D2D1::RectF((float)rcFormat.left, (float)rcFormat.top, (float)rcFormat.right, (float)rcFormat.bottom), D2D1_ANTIALIAS_MODE_ALIASED);

		com_ptr<ID2D1SolidColorBrush> br;
		m_dcrt->CreateSolidColorBrush(toColor(ToColorRef(CurTheme().text)), br.put());

		for (int i = 0; i < len && br;) {
			int n = Emoji_ClusterLength(buf.data() + i, len - i);
			if (n == 0) {
				i++;
				continue;
			}

			LRESULT pos = SendMessageW(m_hwndEdit, EM_POSFROMCHAR, i, 0);
			SIZE sz = {};
			if (pos != -1 && GetTextExtentPoint32W(hdc, buf.data() + i, n, &sz)) {
				float x = (float)(short)LOWORD(pos), y = (float)(short)HIWORD(pos);
				D2D1_RECT_F cell = D2D1::RectF(x, y, x + sz.cx, y + (float)tm.tmHeight);
				if (cell.bottom > rcFormat.top && cell.top < rcFormat.bottom) {
					bool bSel = bFocused && (DWORD)i >= dwSelStart && (DWORD)i < dwSelEnd;
					br->SetColor(toColor(bSel ? crSel : crBack));
					m_dcrt->FillRectangle(cell, br.get());
					br->SetColor(toColor(ToColorRef(CurTheme().text)));
					m_dcrt->DrawText(buf.data() + i, n, m_fmtOverlay.get(), cell, br.get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
				}
			}
			i += n;
		}

		m_dcrt->PopAxisAlignedClip();
		if (m_dcrt->EndDraw() == (HRESULT)D2DERR_RECREATE_TARGET)
			m_dcrt.reset();
	}
	ShowCaret(m_hwndEdit);

	SelectObject(hdc, hOldFont);
	ReleaseDC(m_hwndEdit, hdc);
}

void Composer::OpenEmojiPicker()
{
	auto rc = EmojiButtonRect(ClientSizeDip());
	POINT pt = { ToPx(rc.left), ToPx(rc.top) };
	ClientToScreen(m_hwnd, &pt);

	HWND hwndOwner = GetAncestor(m_hwnd, GA_ROOT);
	EmojiPicker::Toggle(this, hwndOwner, pt);
}

void Composer::DrawSmileyIcon(float cx, float cy, uint32_t color)
{
	auto *br = Brush(color);
	m_rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 10, 10), br, 1.7f);
	m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 3.6f, cy - 2.8f), 1.5f, 1.7f), br);
	m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 3.6f, cy - 2.8f), 1.5f, 1.7f), br);

	com_ptr<ID2D1PathGeometry> geo;
	if (SUCCEEDED(D2D::Factory()->CreatePathGeometry(geo.put()))) {
		com_ptr<ID2D1GeometrySink> sink;
		if (SUCCEEDED(geo->Open(sink.put()))) {
			sink->BeginFigure(D2D1::Point2F(cx - 5, cy + 2.5f), D2D1_FIGURE_BEGIN_HOLLOW);
			sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(cx + 5, cy + 2.5f), D2D1::SizeF(5.5f, 5.0f), 0,
				D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
			sink->EndFigure(D2D1_FIGURE_END_OPEN);
			sink->Close();
			m_rt->DrawGeometry(geo.get(), br, 1.7f, D2D::RoundStroke());
		}
	}
}

void Composer::Focus()
{
	if (m_hwndEdit && IsWindowVisible(m_hwnd))
		SetFocus(m_hwndEdit);
}

void Composer::DoSend()
{
	CMStringW wszText = GetText();
	wszText.Trim();
	if (wszText.IsEmpty())
		return;

	// a smiley as the very last word has not been followed by a space yet
	if (g_plugin.bEmojiReplace)
		wszText = Emoji_ReplaceTrailing(wszText);

	if (auto *pWnd = CMainWindow::Get()) {
		SetText(L"");
		pWnd->SendText(wszText);
	}
}

/////////////////////////////////////////////////////////////////////////////////////////
// Drawing

void Composer::OnRender(ID2D1RenderTarget *rt, const D2D1_SIZE_F &size)
{
	const Theme &th = CurTheme();
	rt->Clear(D2D::Color(th.composerBg));

	FillRoundRect(InputRect(size), 8, th.inputBg);

	// smiley button
	auto rcEmoji = EmojiButtonRect(size);
	float ex = (rcEmoji.left + rcEmoji.right) / 2, ey = (rcEmoji.top + rcEmoji.bottom) / 2;
	if (m_bEmojiHover)
		FillCircle(ex, ey, EMOJI_D / 2, th.textSecondary, 0.15f);
	DrawSmileyIcon(ex, ey, th.textSecondary);

	// send button: circle with paper plane
	auto rc = SendButtonRect(size);
	float cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
	bool bHasText = GetWindowTextLengthW(m_hwndEdit) > 0;

	FillCircle(cx, cy, SEND_D / 2, bHasText ? th.accent : th.textSecondary, bHasText ? (m_bSendHover ? 0.85f : 1.0f) : 0.25f);

	com_ptr<ID2D1PathGeometry> geo;
	if (SUCCEEDED(D2D::Factory()->CreatePathGeometry(geo.put()))) {
		com_ptr<ID2D1GeometrySink> sink;
		if (SUCCEEDED(geo->Open(sink.put()))) {
			sink->BeginFigure(D2D1::Point2F(cx - 8, cy - 8), D2D1_FIGURE_BEGIN_FILLED);
			sink->AddLine(D2D1::Point2F(cx + 10, cy));
			sink->AddLine(D2D1::Point2F(cx - 8, cy + 8));
			sink->AddLine(D2D1::Point2F(cx - 5, cy));
			sink->EndFigure(D2D1_FIGURE_END_CLOSED);
			sink->Close();
			rt->FillGeometry(geo.get(), Brush(bHasText ? th.textOnAccent : th.textSecondary));
		}
	}
}

/////////////////////////////////////////////////////////////////////////////////////////
// Window procedures

LRESULT Composer::WndProc(UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg) {
	case WM_SIZE:
		PositionEdit();
		break;

	case WM_COMMAND:
		if (LOWORD(wParam) == IDC_INPUT && (HIWORD(wParam) == EN_VSCROLL || HIWORD(wParam) == EN_HSCROLL)) {
			if (m_bHasEmoji)
				InvalidateRect(m_hwndEdit, nullptr, FALSE);
			return 0;
		}
		if (LOWORD(wParam) == IDC_INPUT && HIWORD(wParam) == EN_CHANGE) {
			UpdateHeight();
			Invalidate();
			UpdateHasEmoji();
			if (m_bHasEmoji)
				InvalidateRect(m_hwndEdit, nullptr, FALSE);   // the EDIT draws typed text directly
			if (GetWindowTextLengthW(m_hwndEdit) > 0)
				if (auto *pWnd = CMainWindow::Get())
					pWnd->OnComposerTyping();
		}
		return 0;

	case WM_CTLCOLOREDIT:
		{
			HDC hdc = (HDC)wParam;
			SetTextColor(hdc, ToColorRef(CurTheme().text));
			SetBkColor(hdc, ToColorRef(CurTheme().inputBg));
			return (LRESULT)m_hBrush;
		}

	case WM_MOUSEMOVE:
		{
			auto size = ClientSizeDip();
			auto rc = SendButtonRect(size), rcEmoji = EmojiButtonRect(size);
			float x = ToDip(GET_X_LPARAM(lParam)), y = ToDip(GET_Y_LPARAM(lParam));
			bool bHover = x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom;
			bool bEmoji = x >= rcEmoji.left && x < rcEmoji.right && y >= rcEmoji.top && y < rcEmoji.bottom;
			if (bHover != m_bSendHover || bEmoji != m_bEmojiHover) {
				m_bSendHover = bHover;
				m_bEmojiHover = bEmoji;
				Invalidate();
			}
		}
		break;

	case WM_MOUSELEAVE:
		m_bSendHover = m_bEmojiHover = false;
		Invalidate();
		break;

	case WM_LBUTTONUP:
		if (m_bSendHover)
			DoSend();
		else if (m_bEmojiHover)
			OpenEmojiPicker();
		else
			Focus();
		return 0;
	}

	return D2DWindow::WndProc(msg, wParam, lParam);
}

LRESULT CALLBACK Composer::EditSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR dwRef)
{
	LRESULT res;
	if (GuardedCall("Composer/Edit", EditSubclassImpl, (void *)dwRef, hwnd, msg, wParam, lParam, res))
		return res;

	return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT Composer::EditSubclassImpl(void *ctx, HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	auto *pThis = (Composer *)ctx;
	auto *pWnd = CMainWindow::Get();
	bool bCtrl = GetKeyState(VK_CONTROL) < 0, bShift = GetKeyState(VK_SHIFT) < 0;

	switch (msg) {
	case WM_KEYDOWN:
		pThis->m_bSwallowPasteChar = false;
		if (((bCtrl && wParam == 'V') || (bShift && wParam == VK_INSERT)) && PasteImageAsFile(hwnd)) {
			pThis->m_bSwallowPasteChar = (wParam == 'V');
			return 0;
		}
		if (wParam == VK_RETURN) {
			bool bSend = g_plugin.bEnterSends ? (!bShift && !bCtrl) : bCtrl;
			if (bSend) {
				pThis->DoSend();
				return 0;
			}
		}
		if (bCtrl && wParam == VK_TAB && pWnd) {
			pWnd->SwitchSession(bShift ? -1 : 1);
			return 0;
		}
		if (bCtrl && wParam == 'W' && pWnd && pWnd->GetActive()) {
			pWnd->CloseSession(pWnd->GetActive());
			return 0;
		}
		// Ctrl+C without a selection in the input box copies the selection of the log
		if (bCtrl && (wParam == 'C' || wParam == VK_INSERT) && pWnd) {
			DWORD dwStart = 0, dwEnd = 0;
			SendMessageW(hwnd, EM_GETSEL, (WPARAM)&dwStart, (LPARAM)&dwEnd);
			if (dwStart == dwEnd && pWnd->View().HasSelection()) {
				pWnd->View().CopySelection();
				return 0;
			}
		}
		if (bCtrl && wParam == 'A') {
			SendMessageW(hwnd, EM_SETSEL, 0, -1);
			return 0;
		}
		if ((wParam == VK_PRIOR || wParam == VK_NEXT) && pWnd) {
			pWnd->View().ScrollPage(wParam == VK_PRIOR ? -1 : 1);
			return 0;
		}
		break;

	case WM_CHAR:
		if (wParam == 0x16 /*Ctrl+V*/ && pThis->m_bSwallowPasteChar) {
			pThis->m_bSwallowPasteChar = false;
			return 0;
		}

		// text smileys are replaced when the word ends: before a space, line break or punctuation
		if (g_plugin.bEmojiReplace && wcschr(L" \t\r.,!?", (wchar_t)wParam) && wParam != 0)
			Emoji_ReplaceBeforeCaret(hwnd);

		// swallow characters already handled in WM_KEYDOWN
		if (wParam == '\r' || wParam == '\n') {
			bool bSend = g_plugin.bEnterSends ? (!bShift && !bCtrl) : bCtrl;
			if (bSend)
				return 0;
		}
		if (wParam == 1 /*Ctrl+A*/ || wParam == 23 /*Ctrl+W*/ || wParam == 0x7F /*Ctrl+Backspace*/ || (wParam == '\t' && bCtrl))
			return 0;
		break;

	case WM_PASTE:   // e.g. from the context menu
		if (PasteImageAsFile(hwnd))
			return 0;
		break;

	case WM_PAINT:
		{
			// placeholder text while the field is empty
			LRESULT res = DefSubclassProc(hwnd, msg, wParam, lParam);
			pThis->PaintColorEmoji();
			if (GetWindowTextLengthW(hwnd) == 0) {
				HDC hdc = GetDC(hwnd);
				RECT rc;
				SendMessageW(hwnd, EM_GETRECT, 0, (LPARAM)&rc);
				HGDIOBJ hOld = SelectObject(hdc, pThis->m_hFont);
				SetBkMode(hdc, TRANSPARENT);
				SetTextColor(hdc, ToColorRef(CurTheme().textSecondary));
				DrawTextW(hdc, TranslateT("Type a message"), -1, &rc, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
				SelectObject(hdc, hOld);
				ReleaseDC(hwnd, hdc);
			}
			return res;
		}

	case WM_SETFOCUS:
	case WM_KILLFOCUS:
		InvalidateRect(hwnd, nullptr, TRUE);
		break;

	case WM_MOUSEMOVE:
	case WM_LBUTTONUP:
	case WM_KEYUP:
		// the selection may have changed: the EDIT repaints it without WM_PAINT
		if (pThis->m_bHasEmoji && (msg != WM_MOUSEMOVE || (wParam & MK_LBUTTON))) {
			LRESULT res = DefSubclassProc(hwnd, msg, wParam, lParam);
			InvalidateRect(hwnd, nullptr, FALSE);
			return res;
		}
		break;

	case WM_NCDESTROY:
		RemoveWindowSubclass(hwnd, EditSubclassProc, 0);
		break;
	}

	return DefSubclassProc(hwnd, msg, wParam, lParam);
}
