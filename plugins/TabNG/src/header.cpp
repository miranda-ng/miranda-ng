/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - header above the message log
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

static const float PAD_X = 16.0f;
static const float AVATAR_R = 20.0f;
static const float BTN_SIZE = 40.0f;

void HeaderBar::OnDeviceLost()
{
	m_fmtName.reset();
}

D2D1_RECT_F HeaderBar::ButtonRect(int idx, const D2D1_SIZE_F &size) const
{
	// from the right: menu, history
	float right = size.width - PAD_X - (BTN_COUNT - 1 - idx) * (BTN_SIZE + 8);
	float top = (size.height - BTN_SIZE) / 2;
	return D2D1::RectF(right - BTN_SIZE, top, right, top + BTN_SIZE);
}

void HeaderBar::DrawButtonIcon(int idx, const D2D1_RECT_F &rc)
{
	const Theme &th = CurTheme();
	float cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;

	if (idx == m_iHoverBtn)
		FillCircle(cx, cy, BTN_SIZE / 2, th.textSecondary, 0.15f);

	auto *br = Brush(th.textSecondary);
	switch (idx) {
	case BTN_HISTORY: // clock
		m_rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 9, 9), br, 1.8f);
		m_rt->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx, cy - 5.5f), br, 1.8f);
		m_rt->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + 4, cy + 2), br, 1.8f);
		break;

	case BTN_MENU: // three dots
		for (int i = -1; i <= 1; i++)
			m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + i * 6.0f), 2, 2), br);
		break;
	}
}

void HeaderBar::OnRender(ID2D1RenderTarget *rt, const D2D1_SIZE_F &size)
{
	if (!m_fmtName) {
		m_fmtName = D2D::CreateFormat(16.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
		m_fmtStatus = D2D::CreateFormat(13.0f);
	}

	const Theme &th = CurTheme();
	rt->Clear(D2D::Color(th.headerBg));

	auto *pWnd = CMainWindow::Get();
	ChatSession *p = pWnd ? pWnd->GetActive() : nullptr;
	if (p == nullptr)
		return;

	CMStringW wszName = p->GetName();
	DrawAvatar(p->hContact, wszName, PAD_X + AVATAR_R, size.height / 2, AVATAR_R);

	float x0 = PAD_X + AVATAR_R * 2 + 15;
	float right = ButtonRect(0, size).left - 8;

	auto layName = D2D::CreateSingleLine(wszName, m_fmtName.get(), right - x0);
	DrawLayout(x0, size.height / 2 - 21, layName.get(), th.text);

	if (p->bTyping) {
		auto lay = D2D::CreateSingleLine(TranslateT("typing..."), m_fmtStatus.get(), right - x0);
		DrawLayout(x0, size.height / 2 + 1, lay.get(), th.accent);
	}
	else {
		auto lay = D2D::CreateSingleLine(p->GetStatusText(), m_fmtStatus.get(), right - x0);
		DrawLayout(x0, size.height / 2 + 1, lay.get(), th.textSecondary);
	}

	for (int i = 0; i < BTN_COUNT; i++)
		DrawButtonIcon(i, ButtonRect(i, size));
}

LRESULT HeaderBar::WndProc(UINT msg, WPARAM wParam, LPARAM lParam)
{
	auto *pWnd = CMainWindow::Get();
	ChatSession *p = pWnd ? pWnd->GetActive() : nullptr;

	switch (msg) {
	case WM_MOUSEMOVE:
		{
			auto size = ClientSizeDip();
			auto pt = D2D1::Point2F(ToDip(GET_X_LPARAM(lParam)), ToDip(GET_Y_LPARAM(lParam)));
			int iHover = BTN_NONE;
			for (int i = 0; i < BTN_COUNT; i++) {
				auto rc = ButtonRect(i, size);
				if (pt.x >= rc.left && pt.x < rc.right && pt.y >= rc.top && pt.y < rc.bottom)
					iHover = i;
			}
			if (iHover != m_iHoverBtn) {
				m_iHoverBtn = iHover;
				Invalidate();
			}
		}
		break;

	case WM_MOUSELEAVE:
		m_iHoverBtn = BTN_NONE;
		Invalidate();
		break;

	case WM_LBUTTONUP:
		if (p == nullptr)
			return 0;

		switch (m_iHoverBtn) {
		case BTN_HISTORY:
			CallService(MS_HISTORY_SHOWCONTACTHISTORY, p->hContact, 0);
			break;

		case BTN_MENU:
			{
				auto rc = ButtonRect(BTN_MENU, ClientSizeDip());
				POINT pt = { ToPx(rc.left), ToPx(rc.bottom) };
				ClientToScreen(m_hwnd, &pt);
				pWnd->ShowContactMenu(p->hContact, pt.x, pt.y);
			}
			break;

		default:
			// click on avatar/name -> contact details
			if (ToDip(GET_X_LPARAM(lParam)) < ButtonRect(0, ClientSizeDip()).left)
				CallService(MS_USERINFO_SHOWDIALOG, p->hContact, 0);
		}
		return 0;

	case WM_RBUTTONUP:
		if (p) {
			POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
			ClientToScreen(m_hwnd, &pt);
			pWnd->ShowContactMenu(p->hContact, pt.x, pt.y);
		}
		return 0;
	}

	return D2DWindow::WndProc(msg, wParam, lParam);
}
