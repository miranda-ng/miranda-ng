/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - Direct2D/DirectWrite basics
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")

static com_ptr<ID2D1Factory> g_d2d;
static com_ptr<IDWriteFactory> g_dwrite;
static com_ptr<IWICImagingFactory> g_wic;
static com_ptr<ID2D1StrokeStyle> g_roundStroke;

// IMPORTANT: every Direct2D/DirectWrite/WIC object owned by a global must be released in
// D2D::Uninit(). Globals that are still alive when the DLL is unloaded would be released
// by the CRT inside DllMain(DLL_PROCESS_DETACH); at that point DXGI is already shutting
// down and raises DXGI_ERROR_INVALID_CALL (exception 0x087A) during Miranda's exit.
static const wchar_t *g_pwszFontFamily = L"Segoe UI";

static const wchar_t D2DWND_CLASS[] = L"TabNG_D2DWindow";

/////////////////////////////////////////////////////////////////////////////////////////

UINT GetWindowDpi(HWND hwnd)
{
	typedef UINT(WINAPI *pfnGetDpiForWindow)(HWND);
	static pfnGetDpiForWindow fn = (pfnGetDpiForWindow)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
	if (fn && hwnd)
		if (UINT dpi = fn(hwnd))
			return dpi;

	HDC hdc = GetDC(nullptr);
	UINT dpi = GetDeviceCaps(hdc, LOGPIXELSX);
	ReleaseDC(nullptr, hdc);
	return dpi ? dpi : 96;
}

/////////////////////////////////////////////////////////////////////////////////////////

bool D2D::Init()
{
	HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, g_d2d.put());
	if (FAILED(hr)) {
		ReportErrorSync(TranslateT("TabNG: Direct2D could not be initialised (HRESULT 0x%08X). The message window is disabled."), (unsigned)hr);
		return false;
	}

	hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)g_dwrite.put());
	if (FAILED(hr)) {
		ReportErrorSync(TranslateT("TabNG: DirectWrite could not be initialised (HRESULT 0x%08X). The message window is disabled."), (unsigned)hr);
		g_d2d.reset();
		return false;
	}

	// COM is initialised in Miranda's main thread; WIC is only needed for avatars,
	// so a failure is not fatal (initials are shown instead of pictures)
	hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(g_wic.put()));
	if (FAILED(hr))
		g_plugin.debugLogA("WIC is not available (HRESULT 0x%08X), avatars are disabled", (unsigned)hr);

	// prefer "Segoe UI Variable" (Windows 11) if installed
	com_ptr<IDWriteFontCollection> fonts;
	if (SUCCEEDED(g_dwrite->GetSystemFontCollection(fonts.put(), FALSE))) {
		UINT32 idx; BOOL bExists = FALSE;
		if (SUCCEEDED(fonts->FindFamilyName(L"Segoe UI Variable Text", &idx, &bExists)) && bExists)
			g_pwszFontFamily = L"Segoe UI Variable Text";
	}

	WNDCLASSEXW wc = {};
	wc.cbSize = sizeof(wc);
	wc.style = CS_DBLCLKS;
	wc.lpfnWndProc = D2DWindow::StaticWndProc;
	wc.hInstance = g_plugin.getInst();
	wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
	wc.lpszClassName = D2DWND_CLASS;
	if (!RegisterClassExW(&wc)) {
		ReportErrorSync(TranslateT("TabNG: the window class could not be registered (error %u). The message window is disabled."), GetLastError());
		return false;
	}
	return true;
}

void D2D::Uninit()
{
	UnregisterClassW(D2DWND_CLASS, g_plugin.getInst());

	// resources created by the factory first, then the factories themselves
	g_roundStroke.reset();
	g_wic.reset();
	g_dwrite.reset();
	g_d2d.reset();
}

ID2D1StrokeStyle* D2D::RoundStroke()
{
	if (!g_roundStroke && g_d2d) {
		auto props = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
		HRESULT hr = g_d2d->CreateStrokeStyle(props, nullptr, 0, g_roundStroke.put());
		if (FAILED(hr))
			ReportHResult("ID2D1Factory::CreateStrokeStyle", hr);
	}
	return g_roundStroke.get();   // nullptr is accepted by DrawLine (solid stroke)
}

ID2D1Factory* D2D::Factory() { return g_d2d.get(); }
IDWriteFactory* D2D::DWrite() { return g_dwrite.get(); }
IWICImagingFactory* D2D::Wic() { return g_wic.get(); }

com_ptr<IDWriteTextFormat> D2D::CreateFormat(float sizeDip, DWRITE_FONT_WEIGHT weight, DWRITE_FONT_STYLE style)
{
	com_ptr<IDWriteTextFormat> fmt;
	if (!g_dwrite)
		return fmt;

	HRESULT hr = g_dwrite->CreateTextFormat(g_pwszFontFamily, nullptr, weight, style, DWRITE_FONT_STRETCH_NORMAL, std::max(sizeDip, 1.0f), L"", fmt.put());
	if (FAILED(hr))
		ReportHResult("IDWriteFactory::CreateTextFormat", hr);
	return fmt;
}

com_ptr<IDWriteTextFormat> D2D::CreateFormatFamily(const wchar_t *pwszFamily, float sizeDip)
{
	com_ptr<IDWriteTextFormat> fmt;
	if (!g_dwrite)
		return fmt;

	HRESULT hr = g_dwrite->CreateTextFormat(pwszFamily, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
		DWRITE_FONT_STRETCH_NORMAL, std::max(sizeDip, 1.0f), L"", fmt.put());
	if (FAILED(hr))
		ReportHResult("IDWriteFactory::CreateTextFormat", hr);
	return fmt;
}

com_ptr<IDWriteTextLayout> D2D::CreateSingleLine(const wchar_t *text, IDWriteTextFormat *fmt, float maxWidth)
{
	com_ptr<IDWriteTextLayout> layout;
	if (fmt == nullptr || !g_dwrite)
		return layout;
	if (text == nullptr)
		text = L"";

	if (FAILED(g_dwrite->CreateTextLayout(text, (UINT32)wcslen(text), fmt, std::max(maxWidth, 1.0f), 1000.0f, layout.put())))
		return layout;

	layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

	com_ptr<IDWriteInlineObject> ellipsis;
	if (SUCCEEDED(g_dwrite->CreateEllipsisTrimmingSign(fmt, ellipsis.put()))) {
		DWRITE_TRIMMING trim = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
		layout->SetTrimming(&trim, ellipsis.get());
	}
	return layout;
}

/////////////////////////////////////////////////////////////////////////////////////////
// D2DWindow

D2DWindow::~D2DWindow()
{
	Destroy();
}

bool D2DWindow::Create(HWND hwndParent, DWORD dwStyle)
{
	m_hwnd = CreateWindowExW(0, D2DWND_CLASS, L"", dwStyle, 0, 0, 10, 10, hwndParent, nullptr, g_plugin.getInst(), this);
	if (m_hwnd == nullptr) {
		ReportError(TranslateT("TabNG: the window \"%S\" could not be created (error %u)."), Name(), GetLastError());
		return false;
	}
	UpdateDpi();
	return true;
}

void D2DWindow::Destroy()
{
	if (m_hwnd) {
		SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, 0);
		DestroyWindow(m_hwnd);
		m_hwnd = nullptr;
	}
	DiscardTarget();
}

void D2DWindow::UpdateDpi()
{
	m_dpi = (float)GetWindowDpi(m_hwnd);
	if (m_rt)
		m_rt->SetDpi(m_dpi, m_dpi);
	OnDeviceLost(); // layouts are DIP based, but font sizes change relative to DPI
	Invalidate();
}

D2D1_SIZE_F D2DWindow::ClientSizeDip() const
{
	RECT rc;
	GetClientRect(m_hwnd, &rc);
	return D2D1::SizeF(ToDip(rc.right), ToDip(rc.bottom));
}

bool D2DWindow::EnsureTarget()
{
	if (m_rt)
		return true;

	RECT rc;
	GetClientRect(m_hwnd, &rc);

	auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
		D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), m_dpi, m_dpi);
	auto hwndProps = D2D1::HwndRenderTargetProperties(m_hwnd, D2D1::SizeU(std::max<LONG>(rc.right, 1), std::max<LONG>(rc.bottom, 1)));

	if (D2D::Factory() == nullptr)
		return false;

	HRESULT hr = D2D::Factory()->CreateHwndRenderTarget(props, hwndProps, m_rt.put());
	if (FAILED(hr)) {
		ReportHResult("ID2D1Factory::CreateHwndRenderTarget", hr);
		return false;
	}

	m_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
	hr = m_rt->CreateSolidColorBrush(D2D1::ColorF(0), m_brush.put());
	if (FAILED(hr)) {
		ReportHResult("ID2D1RenderTarget::CreateSolidColorBrush", hr);
		m_rt.reset();
		return false;
	}

	// colour emoji (Segoe UI Emoji) require Windows 8.1 / ID2D1DeviceContext
	com_ptr<ID2D1DeviceContext> dc;
	m_textOpts = SUCCEEDED(m_rt.as(dc)) ? D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT : D2D1_DRAW_TEXT_OPTIONS_NONE;

	// after an error: drop all resources of the view that belonged to the old target
	if (m_bResetResources) {
		m_bResetResources = false;
		OnDeviceLost();
	}
	return true;
}

void D2DWindow::DiscardTarget()
{
	m_avatars.clear();
	m_brush.reset();
	m_rt.reset();
}

ID2D1SolidColorBrush* D2DWindow::Brush(uint32_t rgb, float alpha)
{
	m_brush->SetColor(D2D::Color(rgb, alpha));
	return m_brush.get();
}

void D2DWindow::FillRect(const D2D1_RECT_F &rc, uint32_t rgb, float alpha)
{
	m_rt->FillRectangle(rc, Brush(rgb, alpha));
}

void D2DWindow::FillRoundRect(const D2D1_RECT_F &rc, float radius, uint32_t rgb, float alpha)
{
	m_rt->FillRoundedRectangle(D2D1::RoundedRect(rc, radius, radius), Brush(rgb, alpha));
}

void D2DWindow::FillCircle(float cx, float cy, float r, uint32_t rgb, float alpha)
{
	m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), Brush(rgb, alpha));
}

void D2DWindow::DrawLayout(float x, float y, IDWriteTextLayout *layout, uint32_t rgb, float alpha)
{
	if (layout)
		m_rt->DrawTextLayout(D2D1::Point2F(x, y), layout, Brush(rgb, alpha), m_textOpts);
}

void D2DWindow::DrawTextLine(const wchar_t *text, IDWriteTextFormat *fmt, const D2D1_RECT_F &rc, uint32_t rgb, DWRITE_TEXT_ALIGNMENT align)
{
	auto layout = D2D::CreateSingleLine(text, fmt, rc.right - rc.left);
	if (!layout)
		return;

	layout->SetTextAlignment(align);
	DWRITE_TEXT_METRICS tm;
	layout->GetMetrics(&tm);
	float y = rc.top + ((rc.bottom - rc.top) - tm.height) / 2;
	DrawLayout(rc.left, y, layout.get(), rgb);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Avatars: HBITMAP from the avatar service -> WIC -> ID2D1Bitmap (cached per render target)

void D2DWindow::ResetAvatar(MCONTACT hContact)
{
	m_avatars.erase(hContact);
	Invalidate();
}

void D2DWindow::DrawAvatar(MCONTACT hContact, const wchar_t *pwszName, float cx, float cy, float radius)
{
	auto &entry = m_avatars[hContact];
	if (!entry.bChecked) {
		entry.bChecked = true;

		// Without the avatar plugin (AVS) CallService returns CALLSERVICE_NOTFOUND
		// (x64: 0x8000000000000000) - this is not a pointer and must never be dereferenced.
		INT_PTR res = ServiceExists(MS_AV_GETAVATARBITMAP) ? CallService(MS_AV_GETAVATARBITMAP, hContact, 0) : 0;
		auto *ace = (res == 0 || res == CALLSERVICE_NOTFOUND) ? nullptr : (AVATARCACHEENTRY *)res;
		if (ace && ace->hbmPic && D2D::Wic()) {
			com_ptr<IWICBitmap> wicBmp;
			auto alphaMode = (ace->dwFlags & AVS_PREMULTIPLIED) ? WICBitmapUsePremultipliedAlpha : WICBitmapIgnoreAlpha;
			if (SUCCEEDED(D2D::Wic()->CreateBitmapFromHBITMAP(ace->hbmPic, nullptr, alphaMode, wicBmp.put()))) {
				com_ptr<IWICFormatConverter> conv;
				if (SUCCEEDED(D2D::Wic()->CreateFormatConverter(conv.put())) &&
					SUCCEEDED(conv->Initialize(wicBmp.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeMedianCut)))
					m_rt->CreateBitmapFromWicBitmap(conv.get(), nullptr, entry.bmp.put());
			}
		}
	}

	auto ellipse = D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius);

	if (entry.bmp) {
		auto sz = entry.bmp->GetSize();
		float side = std::min(sz.width, sz.height);                 // crop to a centred square
		float scale = (radius * 2) / std::max(side, 1.0f);

		com_ptr<ID2D1BitmapBrush> bb;
		if (SUCCEEDED(m_rt->CreateBitmapBrush(entry.bmp.get(), bb.put()))) {
			bb->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
			bb->SetTransform(
				D2D1::Matrix3x2F::Translation(-(sz.width - side) / 2, -(sz.height - side) / 2) *
				D2D1::Matrix3x2F::Scale(scale, scale) *
				D2D1::Matrix3x2F::Translation(cx - radius, cy - radius));
			m_rt->FillEllipse(ellipse, bb.get());
			return;
		}
	}

	// fallback: initials on a coloured circle
	m_rt->FillEllipse(ellipse, Brush(ColorFromString(pwszName)));

	auto fmt = D2D::CreateFormat(radius * 0.8f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
	if (fmt) {
		fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
		fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
		CMStringW wszInit = GetInitials(pwszName);
		m_rt->DrawText(wszInit, wszInit.GetLength(), fmt.get(),
			D2D1::RectF(cx - radius, cy - radius, cx + radius, cy + radius), Brush(0xFFFFFF), m_textOpts);
	}
}

/////////////////////////////////////////////////////////////////////////////////////////
// Window procedure

LRESULT D2DWindow::GuardedWndProc(void *ctx, HWND, UINT msg, WPARAM wParam, LPARAM lParam)
{
	return ((D2DWindow *)ctx)->WndProc(msg, wParam, lParam);
}

LRESULT CALLBACK D2DWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	D2DWindow *pThis;
	if (msg == WM_NCCREATE) {
		pThis = (D2DWindow *)((CREATESTRUCTW *)lParam)->lpCreateParams;
		pThis->m_hwnd = hwnd;
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)pThis);
	}
	else pThis = (D2DWindow *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

	if (pThis == nullptr)
		return DefWindowProcW(hwnd, msg, wParam, lParam);

	// a view that hit an error only paints a notice until the user clicks to retry
	if (pThis->m_bFailed) {
		switch (msg) {
		case WM_ERASEBKGND:
			return 1;
		case WM_PAINT:
			pThis->PaintFailed();
			return 0;
		case WM_LBUTTONUP:
			pThis->m_bFailed = false;
			InvalidateRect(hwnd, nullptr, TRUE);
			return 0;
		case WM_MOUSEMOVE:
		case WM_LBUTTONDOWN:
		case WM_RBUTTONUP:
		case WM_MOUSEWHEEL:
		case WM_SETCURSOR:
			return DefWindowProcW(hwnd, msg, wParam, lParam);
		}
	}

	LRESULT res;
	if (GuardedCall(pThis->Name(), GuardedWndProc, pThis, hwnd, msg, wParam, lParam, res))
		return res;

	pThis->EnterFailedState();
	return (msg == WM_PAINT) ? 0 : DefWindowProcW(hwnd, msg, wParam, lParam);
}

void D2DWindow::EnterFailedState()
{
	m_bFailed = true;
	m_bMouseTracked = false;
	if (GetCapture() == m_hwnd)
		ReleaseCapture();

	// the render target may still be inside BeginDraw(); dropping it is the safest way out.
	// This runs outside the guard, so it only does the bare minimum; the view's own
	// resources are reset on the next (guarded) paint, see EnsureTarget().
	DiscardTarget();
	m_bResetResources = true;
	InvalidateRect(m_hwnd, nullptr, TRUE);
}

void D2DWindow::PaintFailed()
{
	PAINTSTRUCT ps;
	HDC hdc = BeginPaint(m_hwnd, &ps);

	RECT rc;
	GetClientRect(m_hwnd, &rc);
	const Theme &th = CurTheme();
	HBRUSH hbr = CreateSolidBrush(ToColorRef(th.sidebarBg));
	::FillRect(hdc, &rc, hbr);
	DeleteObject(hbr);

	InflateRect(&rc, -12, -12);
	SetBkMode(hdc, TRANSPARENT);
	SetTextColor(hdc, ToColorRef(th.error));
	HGDIOBJ hOld = SelectObject(hdc, GetStockObject(DEFAULT_GUI_FONT));
	DrawTextW(hdc, TranslateT("This area could not be displayed because of an internal error. Click here to try again."),
		-1, &rc, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
	SelectObject(hdc, hOld);

	EndPaint(m_hwnd, &ps);
}

LRESULT D2DWindow::WndProc(UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg) {
	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT:
		{
			if (!EnsureTarget()) {
				EnterFailedState();  // shows the GDI notice; the HRESULT was reported already
				return 0;
			}

			PAINTSTRUCT ps;
			BeginPaint(m_hwnd, &ps);
			{
				m_rt->BeginDraw();
				m_rt->SetTransform(D2D1::Matrix3x2F::Identity());
				OnRender(m_rt.get(), m_rt->GetSize());
				if (m_rt->EndDraw() == (HRESULT)D2DERR_RECREATE_TARGET) {
					DiscardTarget();
					OnDeviceLost();
					InvalidateRect(m_hwnd, nullptr, FALSE);
				}
			}
			EndPaint(m_hwnd, &ps);
		}
		return 0;

	case WM_SIZE:
		if (m_rt)
			m_rt->Resize(D2D1::SizeU(std::max<int>(LOWORD(lParam), 1), std::max<int>(HIWORD(lParam), 1)));
		Invalidate();
		return 0;

	case 0x02E3: // WM_DPICHANGED_AFTERPARENT
		UpdateDpi();
		return 0;

	case WM_MOUSEMOVE:
		if (!m_bMouseTracked) {
			TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, m_hwnd, 0 };
			m_bMouseTracked = TrackMouseEvent(&tme) != FALSE;
		}
		break;

	case WM_MOUSELEAVE:
		m_bMouseTracked = false;
		break;
	}

	return DefWindowProcW(m_hwnd, msg, wParam, lParam);
}
