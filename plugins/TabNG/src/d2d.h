/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - Direct2D/DirectWrite basics
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#pragma once

/////////////////////////////////////////////////////////////////////////////////////////
// lean COM smart pointer (avoids a dependency on ATL/WRL)

template <class T>
class com_ptr
{
	T *p = nullptr;

public:
	com_ptr() = default;
	com_ptr(T *_p) : p(_p) {}                     // takes over an existing reference
	com_ptr(const com_ptr &o) : p(o.p) { if (p) p->AddRef(); }
	com_ptr(com_ptr &&o) noexcept : p(o.p) { o.p = nullptr; }
	~com_ptr() { reset(); }

	com_ptr& operator=(const com_ptr &o)
	{
		if (o.p) o.p->AddRef();
		reset();
		p = o.p;
		return *this;
	}

	com_ptr& operator=(com_ptr &&o) noexcept
	{
		if (this != &o) {
			reset();
			p = o.p;
			o.p = nullptr;
		}
		return *this;
	}

	void reset() { if (p) { p->Release(); p = nullptr; } }

	T* get() const { return p; }
	T* operator->() const { return p; }
	explicit operator bool() const { return p != nullptr; }
	T** put() { reset(); return &p; }

	template <class U>
	HRESULT as(com_ptr<U> &out) const
	{
		return p ? p->QueryInterface(__uuidof(U), (void**)out.put()) : E_POINTER;
	}
};

/////////////////////////////////////////////////////////////////////////////////////////
// global factories

namespace D2D
{
	bool Init();
	void Uninit();

	ID2D1Factory*       Factory();
	IDWriteFactory*     DWrite();
	IWICImagingFactory* Wic();
	ID2D1StrokeStyle*   RoundStroke();   // round caps and joins, shared by all views

	// text format with the system font (Segoe UI / Segoe UI Variable, automatic emoji fallback)
	com_ptr<IDWriteTextFormat> CreateFormat(float sizeDip,
		DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
		DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL);

	// text format with an explicit font family (e.g. "Segoe UI Emoji")
	com_ptr<IDWriteTextFormat> CreateFormatFamily(const wchar_t *pwszFamily, float sizeDip);

	// helper: text layout with ellipsis (single-line texts in lists)
	com_ptr<IDWriteTextLayout> CreateSingleLine(const wchar_t *text, IDWriteTextFormat *fmt, float maxWidth);

	inline D2D1_COLOR_F Color(uint32_t rgb, float alpha = 1.0f)
	{
		return D2D1::ColorF(rgb, alpha);
	}
}

/////////////////////////////////////////////////////////////////////////////////////////
// base class for all custom-drawn child windows

class D2DWindow
{
	bool EnsureTarget();
	void DiscardTarget();

	struct AvatarEntry
	{
		com_ptr<ID2D1Bitmap> bmp;
		bool bChecked = false;
	};
	std::map<MCONTACT, AvatarEntry> m_avatars;

protected:
	HWND m_hwnd = nullptr;
	float m_dpi = 96.0f;
	bool  m_bMouseTracked = false;
	bool  m_bFailed = false;        // an error occurred, the view only shows a notice
	bool  m_bResetResources = false;// call OnDeviceLost() once the target exists again

	static LRESULT GuardedWndProc(void *ctx, HWND, UINT msg, WPARAM wParam, LPARAM lParam);
	void EnterFailedState();
	void PaintFailed();

	com_ptr<ID2D1HwndRenderTarget> m_rt;
	com_ptr<ID2D1SolidColorBrush>  m_brush;
	D2D1_DRAW_TEXT_OPTIONS         m_textOpts = D2D1_DRAW_TEXT_OPTIONS_NONE;

	// called after the render target was lost/recreated
	virtual void OnDeviceLost() {}
	virtual void OnRender(ID2D1RenderTarget *rt, const D2D1_SIZE_F &size) = 0;
	virtual const char* Name() const = 0;    // used in error messages
	virtual LRESULT WndProc(UINT msg, WPARAM wParam, LPARAM lParam);

	// drawing helpers (coordinates in DIP)
	ID2D1SolidColorBrush* Brush(uint32_t rgb, float alpha = 1.0f);
	void FillRect(const D2D1_RECT_F &rc, uint32_t rgb, float alpha = 1.0f);
	void FillRoundRect(const D2D1_RECT_F &rc, float radius, uint32_t rgb, float alpha = 1.0f);
	void FillCircle(float cx, float cy, float r, uint32_t rgb, float alpha = 1.0f);
	void DrawLayout(float x, float y, IDWriteTextLayout *layout, uint32_t rgb, float alpha = 1.0f);
	void DrawTextLine(const wchar_t *text, IDWriteTextFormat *fmt, const D2D1_RECT_F &rc, uint32_t rgb,
		DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);

	// avatar as a circle; without a picture a coloured circle with initials
	void DrawAvatar(MCONTACT hContact, const wchar_t *pwszName, float cx, float cy, float radius);

public:
	static LRESULT CALLBACK StaticWndProc(HWND, UINT, WPARAM, LPARAM);

	virtual ~D2DWindow();

	bool Create(HWND hwndParent, DWORD dwStyle = WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN);
	void Destroy();

	HWND GetHwnd() const { return m_hwnd; }
	void Invalidate() { if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE); }

	float Scale() const { return m_dpi / 96.0f; }
	float ToDip(int px) const { return px / Scale(); }
	int   ToPx(float dip) const { return (int)(dip * Scale() + 0.5f); }
	D2D1_SIZE_F ClientSizeDip() const;

	void ResetAvatar(MCONTACT hContact);
	void UpdateDpi();
};

// DPI of a window (Windows 10 1607+, otherwise system DPI)
UINT GetWindowDpi(HWND hwnd);
