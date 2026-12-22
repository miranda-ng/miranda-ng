/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - full size image viewer
//
// Opens over the main window when a picture is clicked. The thumbnail is shown at once,
// a larger version is decoded on the worker thread (same checks and limits as the
// preview). Esc, a click next to the picture or the X closes the viewer.
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

#define CMD_OPENEXT  1
#define CMD_FOLDER   2

static const float MARGIN = 40.0f;
static const float TITLE_H = 56.0f;

ImageViewer *ImageViewer::s_pInstance = nullptr;

/////////////////////////////////////////////////////////////////////////////////////////

void ImageViewer::Open(HWND hwndOwner, MCONTACT hContact, const ChatMessage &msg)
{
	if (!msg.file || msg.file->thumb.empty())
		return;

	Close();

	auto *p = new ImageViewer();
	p->m_hContact = hContact;
	p->m_hEvent = msg.hEvent;
	p->m_wszPath = msg.file->wszLocalPath;
	p->m_check = msg.file->check;
	p->m_bOutgoing = msg.bOutgoing;
	p->m_pixels = msg.file->thumb;
	p->m_w = msg.file->thumbW;
	p->m_h = msg.file->thumbH;

	if (!p->Create(hwndOwner, WS_POPUP | WS_CLIPCHILDREN)) {
		delete p;
		return;
	}
	s_pInstance = p;

	RECT rc;
	GetWindowRect(hwndOwner, &rc);
	SetWindowPos(p->m_hwnd, HWND_TOP, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top, SWP_SHOWWINDOW);
	SetFocus(p->m_hwnd);

	// larger version for the screen (bounded, same checks as the preview)
	HMONITOR hMon = MonitorFromWindow(hwndOwner, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi = { sizeof(mi) };
	GetMonitorInfoW(hMon, &mi);
	UINT maxSide = (UINT)std::max(mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top);

	auto *req = new MediaRequest();
	req->hContact = hContact;
	req->hEvent = msg.hEvent;
	req->wszPath = msg.file->wszLocalPath;
	req->wszName = msg.file->wszName;
	req->bIncoming = !msg.bOutgoing;
	req->bFull = true;
	req->maxSide = std::min(std::max(maxSide, 512u), 4096u);
	Media_Request(req);
}

void ImageViewer::Close()
{
	if (s_pInstance && s_pInstance->m_hwnd)
		DestroyWindow(s_pInstance->m_hwnd);   // WM_NCDESTROY deletes the object
}

void ImageViewer::OnMediaResult(MediaResult &res)
{
	auto *p = s_pInstance;
	if (p == nullptr || p->m_hEvent != res.hEvent || p->m_bFullLoaded)
		return;

	if (!res.check.CanPreview() || res.pixels.empty()) {
		// the file changed or was blocked in the meantime
		if (res.check.risk == FileRisk::Blocked) {
			Close();
			ReportError(L"%s", res.check.wszReason.c_str());
		}
		return;
	}

	p->m_pixels = std::move(res.pixels);
	p->m_w = res.width;
	p->m_h = res.height;
	p->m_bmp.reset();
	p->m_bFullLoaded = true;
	p->Invalidate();
}

/////////////////////////////////////////////////////////////////////////////////////////

void ImageViewer::OnDeviceLost()
{
	m_bmp.reset();
	m_fmtTitle.reset();
}

D2D1_RECT_F ImageViewer::ImageRect(const D2D1_SIZE_F &size) const
{
	if (m_w == 0 || m_h == 0)
		return D2D1::RectF(0, 0, 0, 0);

	float availW = std::max(10.0f, size.width - 2 * MARGIN), availH = std::max(10.0f, size.height - TITLE_H - MARGIN);
	// never enlarge beyond the native size (in device pixels)
	float s = std::min({ availW / m_w, availH / m_h, 1.0f / Scale() });
	float w = m_w * s, h = m_h * s;
	float x = (size.width - w) / 2, y = TITLE_H + (availH - h) / 2;
	return D2D1::RectF(x, y, x + w, y + h);
}

D2D1_RECT_F ImageViewer::CloseRect(const D2D1_SIZE_F &size) const
{
	return D2D1::RectF(size.width - 52, 8, size.width - 12, 48);
}

void ImageViewer::OnRender(ID2D1RenderTarget *rt, const D2D1_SIZE_F &size)
{
	if (!m_fmtTitle) {
		m_fmtTitle = D2D::CreateFormat(15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
		m_fmtHint = D2D::CreateFormat(12.5f);
	}

	rt->Clear(D2D::Color(0x0B0F12));

	if (!m_bmp && !m_pixels.empty())
		rt->CreateBitmap(D2D1::SizeU(m_w, m_h), m_pixels.data(), m_w * 4,
			D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), m_bmp.put());

	if (m_bmp)
		rt->DrawBitmap(m_bmp.get(), ImageRect(size), 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);

	// title (sanitised file name) and close button
	auto title = D2D::CreateSingleLine(m_check.wszDisplayName, m_fmtTitle.get(), size.width - 120);
	DrawLayout(20, 18, title.get(), 0xFFFFFF);

	auto rcClose = CloseRect(size);
	float cx = (rcClose.left + rcClose.right) / 2, cy = (rcClose.top + rcClose.bottom) / 2;
	if (m_bCloseHover)
		FillCircle(cx, cy, 20, 0xFFFFFF, 0.15f);
	rt->DrawLine(D2D1::Point2F(cx - 7, cy - 7), D2D1::Point2F(cx + 7, cy + 7), Brush(0xFFFFFF), 2.0f, D2D::RoundStroke());
	rt->DrawLine(D2D1::Point2F(cx + 7, cy - 7), D2D1::Point2F(cx - 7, cy + 7), Brush(0xFFFFFF), 2.0f, D2D::RoundStroke());

	CMStringW wszHint = m_bFullLoaded ? CMStringW(TranslateT("Esc closes the picture, right-click for more options"))
		: CMStringW(TranslateT("Loading..."));
	auto hint = D2D::CreateSingleLine(wszHint, m_fmtHint.get(), size.width - 40);
	if (hint) {
		hint->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
		DrawLayout(20, size.height - 28, hint.get(), 0xFFFFFF, 0.6f);
	}
}

void ImageViewer::ShowMenu(int x, int y)
{
	HMENU hMenu = CreatePopupMenu();
	AppendMenuW(hMenu, MF_STRING, CMD_OPENEXT, TranslateT("Open with the default program"));
	AppendMenuW(hMenu, MF_STRING, CMD_FOLDER, TranslateT("Show in folder"));

	// copies: the viewer may be closed while the menu is open
	CMStringW wszPath(m_wszPath);
	FileCheck chk(m_check);
	bool bOutgoing = m_bOutgoing;
	HWND hwnd = m_hwnd;

	POINT pt = { x, y };
	ClientToScreen(hwnd, &pt);
	int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
	DestroyMenu(hMenu);

	switch (cmd) {
	case CMD_OPENEXT:
		Close();
		SafeOpenFile(nullptr, wszPath, chk, bOutgoing);
		break;
	case CMD_FOLDER:
		Close();
		ShowFileInFolder(wszPath);
		break;
	}
}

LRESULT ImageViewer::WndProc(UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg) {
	case WM_KEYDOWN:
		if (wParam == VK_ESCAPE || wParam == VK_SPACE || wParam == VK_RETURN) {
			DestroyWindow(m_hwnd);
			return 0;
		}
		break;

	case WM_MOUSEMOVE:
		{
			auto rc = CloseRect(ClientSizeDip());
			bool bHover = ToDip(GET_X_LPARAM(lParam)) >= rc.left && ToDip(GET_Y_LPARAM(lParam)) < rc.bottom;
			if (bHover != m_bCloseHover) {
				m_bCloseHover = bHover;
				Invalidate();
			}
		}
		break;

	case WM_LBUTTONUP:
		{
			float x = ToDip(GET_X_LPARAM(lParam)), y = ToDip(GET_Y_LPARAM(lParam));
			auto rcImg = ImageRect(ClientSizeDip());
			bool bOnImage = x >= rcImg.left && x < rcImg.right && y >= rcImg.top && y < rcImg.bottom;
			if (m_bCloseHover || !bOnImage)
				DestroyWindow(m_hwnd);
		}
		return 0;

	case WM_RBUTTONUP:
		ShowMenu(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
		return 0;

	case WM_NCDESTROY:
		{
			HWND hwnd = m_hwnd;
			if (s_pInstance == this)
				s_pInstance = nullptr;
			SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
			m_hwnd = nullptr;
			delete this;
			return DefWindowProcW(hwnd, msg, wParam, lParam);
		}
	}

	return D2DWindow::WndProc(msg, wParam, lParam);
}
