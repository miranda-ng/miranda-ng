/*
Copyright © 2026 Miranda NG team

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.

AI-assisted (Claude, Anthropic).

Device linking: shows the join URI as a QR code, which is scanned in the Threema app under
"Threema Desktop/Web" or "Linked devices".
*/

#include "stdafx.h"

#include <d2d1.h>  // colour emoji rendering
#include <dwrite.h>

/////////////////////////////////////////////////////////////////////////////////////////
// Dialog

CLinkDlg::CLinkDlg(CThreemaProto *ppro) :
	CThreemaDlgBase(ppro, IDD_LINK),
	m_status(this, IDC_LINK_STATUS)
{}

bool CLinkDlg::OnInitDialog()
{
	SetStatusText(TranslateT("Connecting to the rendezvous server..."));
	return true;
}

void CLinkDlg::OnDestroy()
{
	HBITMAP hBmp = (HBITMAP)SendDlgItemMessage(m_hwnd, IDC_QRPIC, STM_SETIMAGE, IMAGE_BITMAP, 0);
	if (hBmp)
		DeleteObject(hBmp);

	m_proto->m_pLinkDlg = nullptr;
	if (!m_bSucceeded)
		m_proto->StopLink();
}

void CLinkDlg::SetStatusText(const wchar_t *pwszText)
{
	m_status.SetText(pwszText);
}

// Renders the QR code directly into a 24-bit DIB section (black on white, 4-module quiet zone).
void CLinkDlg::SetQrCode(const char *pszUri)
{
	QRcode *pQR = QRcode_encodeString(pszUri, 0, QR_ECLEVEL_M, QR_MODE_8, 1);
	if (pQR == nullptr)
		return;

	RECT rc;
	GetClientRect(GetDlgItem(m_hwnd, IDC_QRPIC), &rc);
	const int quiet = 4, modules = pQR->width + 2 * quiet;
	int avail = (rc.right - rc.left < rc.bottom - rc.top) ? rc.right - rc.left : rc.bottom - rc.top;
	int scale = avail / modules;
	if (scale < 2)
		scale = 2;
	const int size = modules * scale;

	BITMAPINFO bmi = {};
	bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
	bmi.bmiHeader.biWidth = size;
	bmi.bmiHeader.biHeight = -size; // top-down
	bmi.bmiHeader.biPlanes = 1;
	bmi.bmiHeader.biBitCount = 24;
	bmi.bmiHeader.biCompression = BI_RGB;

	uint8_t *pBits = nullptr;
	HBITMAP hBmp = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, (void **)&pBits, nullptr, 0);
	if (hBmp == nullptr) {
		QRcode_free(pQR);
		return;
	}

	const int stride = ((size * 3) + 3) & ~3;
	memset(pBits, 0xFF, stride * size);
	for (int my = 0; my < pQR->width; my++)
		for (int mx = 0; mx < pQR->width; mx++) {
			if (!(pQR->data[my * pQR->width + mx] & 1))
				continue;
			for (int y = 0; y < scale; y++) {
				uint8_t *row = pBits + ((my + quiet) * scale + y) * stride + (mx + quiet) * scale * 3;
				memset(row, 0, scale * 3);
			}
		}
	QRcode_free(pQR);

	HBITMAP hOld = (HBITMAP)SendDlgItemMessage(m_hwnd, IDC_QRPIC, STM_SETIMAGE, IMAGE_BITMAP, (LPARAM)hBmp);
	if (hOld)
		DeleteObject(hOld);

	SetStatusText(TranslateT("Open Threema on your phone, go to Settings > Threema 2.0 for Desktop/Linked devices and scan this code."));
	SetForegroundWindow(m_hwnd);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Confirmation emoji (like Threema Desktop's "Confirm images on your mobile device" step)

void CLinkDlg::SetEmoji(const JSONNode &emoji)
{
	int i = 0;
	for (auto &it : emoji) {
		if (i == 3)
			break;
		m_wszEmoji[i] = Utf2T(it["text"].as_string().c_str()).get();
		m_wszEmojiName[i] = TranslateW(Utf2T(it["name"].as_string().c_str()).get());
		i++;
	}
	if (i != 3) {
		// Old bridge without emoji support: tell the user instead of silently waiting
		SetStatusText(TranslateT("Confirm on your phone. (No emoji received - is threema_bridge.lib up to date?)"));
		return;
	}

	m_bShowEmoji = true;
	ShowWindow(GetDlgItem(m_hwnd, IDC_QRPIC), SW_HIDE);
	HWND hwndEmoji = GetDlgItem(m_hwnd, IDC_EMOJI);
	ShowWindow(hwndEmoji, SW_SHOW);
	InvalidateRect(hwndEmoji, nullptr, TRUE);

	SetStatusText(TranslateT("Confirm images on your mobile device."));
	SetForegroundWindow(m_hwnd);
}

INT_PTR CLinkDlg::DlgProc(UINT msg, WPARAM wParam, LPARAM lParam)
{
	if (msg == WM_DRAWITEM && wParam == IDC_EMOJI) {
		DrawEmoji((const DRAWITEMSTRUCT *)lParam);
		return TRUE;
	}
	return CThreemaDlgBase::DlgProc(msg, wParam, lParam);
}

// Draws one emoji in colour via Direct2D/DirectWrite (GDI can only draw colour fonts in monochrome).
static bool DrawColourEmoji(HDC hdc, const RECT &rc, const wchar_t *pwszText, float fontSize, COLORREF clrBack)
{
	bool bResult = false;
	ID2D1Factory *pFactory = nullptr;
	IDWriteFactory *pWriteFactory = nullptr;
	IDWriteTextFormat *pFormat = nullptr;
	ID2D1DCRenderTarget *pTarget = nullptr;
	ID2D1SolidColorBrush *pBrush = nullptr;

	if (SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &pFactory))
		&& SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&pWriteFactory))
		&& SUCCEEDED(pWriteFactory->CreateTextFormat(L"Segoe UI Emoji", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
			DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, fontSize, L"en-us", &pFormat))) {
		pFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
		pFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

		// 96 DPI: one DIP equals one pixel of the bound DC rectangle
		D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
			D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE), 96.0f, 96.0f);

		if (SUCCEEDED(pFactory->CreateDCRenderTarget(&props, &pTarget))
			&& SUCCEEDED(pTarget->BindDC(hdc, &rc))
			&& SUCCEEDED(pTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black), &pBrush))) {
			pTarget->BeginDraw();
			pTarget->Clear(D2D1::ColorF(GetRValue(clrBack) / 255.0f, GetGValue(clrBack) / 255.0f, GetBValue(clrBack) / 255.0f));
			D2D1_RECT_F rcText = D2D1::RectF(0, 0, float(rc.right - rc.left), float(rc.bottom - rc.top));
			pTarget->DrawText(pwszText, (UINT32)mir_wstrlen(pwszText), pFormat, rcText, pBrush,
				D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
			bResult = SUCCEEDED(pTarget->EndDraw());
		}
	}

	if (pBrush) pBrush->Release();
	if (pTarget) pTarget->Release();
	if (pFormat) pFormat->Release();
	if (pWriteFactory) pWriteFactory->Release();
	if (pFactory) pFactory->Release();
	return bResult;
}

void CLinkDlg::DrawEmoji(const DRAWITEMSTRUCT *dis)
{
	HDC hdc = dis->hDC;
	RECT rc = dis->rcItem;
	COLORREF clrBack = GetSysColor(COLOR_BTNFACE);
	FillRect(hdc, &rc, GetSysColorBrush(COLOR_BTNFACE));
	if (!m_bShowEmoji)
		return;

	const int width = rc.right - rc.left, height = rc.bottom - rc.top;
	const int cell = width / 3;
	const int emojiSize = (cell - 8 < height / 2) ? cell - 8 : height / 2;
	const int top = rc.top + (height - emojiSize) / 2 - 20;

	// Label font: dialog font, slightly larger
	LOGFONTW lf = {};
	GetObjectW((HFONT)SendMessage(m_hwnd, WM_GETFONT, 0, 0), sizeof(lf), &lf);
	lf.lfHeight = lf.lfHeight * 5 / 4;
	HFONT hLabelFont = CreateFontIndirectW(&lf);

	for (int i = 0; i < 3; i++) {
		RECT rcEmoji = { rc.left + i * cell + (cell - emojiSize) / 2, top, 0, 0 };
		rcEmoji.right = rcEmoji.left + emojiSize;
		rcEmoji.bottom = rcEmoji.top + emojiSize;

		if (!DrawColourEmoji(hdc, rcEmoji, m_wszEmoji[i], emojiSize * 0.75f, clrBack)) {
			// Fallback: monochrome glyph via GDI
			HFONT hEmojiFont = CreateFontW(-emojiSize * 3 / 4, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
				CLEARTYPE_QUALITY, 0, L"Segoe UI Emoji");
			HFONT hOld = (HFONT)SelectObject(hdc, hEmojiFont);
			SetBkMode(hdc, TRANSPARENT);
			DrawTextW(hdc, m_wszEmoji[i], -1, &rcEmoji, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
			SelectObject(hdc, hOld);
			DeleteObject(hEmojiFont);
		}

		RECT rcLabel = { rc.left + i * cell, rcEmoji.bottom + 6, rc.left + (i + 1) * cell, rcEmoji.bottom + 46 };
		HFONT hOld = (HFONT)SelectObject(hdc, hLabelFont);
		SetBkMode(hdc, TRANSPARENT);
		SetTextColor(hdc, GetSysColor(COLOR_BTNTEXT));
		DrawTextW(hdc, m_wszEmojiName[i], -1, &rcLabel, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
		SelectObject(hdc, hOld);
	}
	DeleteObject(hLabelFont);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Linking control

void CThreemaProto::StartLink()
{
	if (m_pLinkDlg) {
		SetForegroundWindow(m_pLinkDlg->GetHwnd());
		return;
	}
	if (m_hLink != nullptr)
		return;

	m_pLinkDlg = new CLinkDlg(this);
	m_pLinkDlg->Show();

	JSONNode init;
	init << CHAR_PARAM("environment", getBool(DB_KEY_SANDBOX) ? "sandbox" : "production")
		<< WCHAR_PARAM("device_label", m_wszDeviceLabel);

	m_iLinkGen++;
	m_hLink = tb_link_start(init.write().c_str(), &CThreemaProto::LinkCallback, this);
	if (m_hLink == nullptr && m_pLinkDlg)
		m_pLinkDlg->SetStatusText(TranslateT("Linking could not be started."));
}

void CThreemaProto::StopLink()
{
	if (m_hLink == nullptr)
		return;

	TbHandle *h = m_hLink;
	m_hLink = nullptr;
	m_iLinkGen++;
	tb_stop(h);
}

void CThreemaProto::Unlink()
{
	SetStatus(ID_STATUS_OFFLINE);
	delSetting(DB_KEY_PROFILE);
	delSetting(DB_KEY_ID);
	debugLogA("Device unlinked (local data deleted)");
}

/////////////////////////////////////////////////////////////////////////////////////////
// Linking events (main thread)

void CThreemaProto::OnLinkEvent(const JSONNode &root)
{
	CMStringA szType(root["type"].as_string().c_str());

	if (szType == "log") {
		debugLogA("[link/%s] %s", root["level"].as_string().c_str(), root["message"].as_string().c_str());
	}
	else if (szType == "link_uri") {
		if (m_pLinkDlg)
			m_pLinkDlg->SetQrCode(root["uri"].as_string().c_str());
	}
	else if (szType == "link_connected") {
		debugLogA("Rendezvous path nominated, RPH=%s", root["rph"].as_string().c_str());
		if (m_pLinkDlg)
			m_pLinkDlg->SetEmoji(root["emoji"]);
	}
	else if (szType == "link_syncing") {
		if (m_pLinkDlg)
			m_pLinkDlg->SetStatusText(TranslateT("Receiving data from your phone..."));
	}
	else if (szType == "link_done") {
		const JSONNode &profile = root["profile"];
		setString(DB_KEY_PROFILE, profile.write().c_str());
		setString(DB_KEY_ID, profile["identity"].as_string().c_str());
		CMStringW wszNick(profile["nickname"].as_mstring());
		if (!wszNick.IsEmpty())
			setWString("Nick", wszNick);

		int nContacts = 0;
		for (auto &it : root["contacts"]) {
			StoreContact(it);
			nContacts++;
		}
		debugLogA("Linking completed, %d contacts received from the phone", nContacts);

		StopLink();
		if (m_pLinkDlg) {
			m_pLinkDlg->SetSucceeded();
			m_pLinkDlg->Close();
		}
		SetStatus(ID_STATUS_ONLINE);
	}
	else if (szType == "link_failed" || szType == "error") {
		CMStringW wszMsg(root["message"].as_mstring());
		debugLogW(L"Linking failed: %s", wszMsg.c_str());
		if (m_pLinkDlg) {
			CMStringW wszText(FORMAT, TranslateT("Linking failed: %s"), wszMsg.c_str());
			m_pLinkDlg->SetStatusText(wszText);
		}
		StopLink();
	}
}
