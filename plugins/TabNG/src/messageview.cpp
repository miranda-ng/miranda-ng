/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - message log with bubbles (Direct2D/DirectWrite)
//
// Replaces the RichEdit/IEView log of TabSRMM:
//  * bubbles on the left (incoming) and right (outgoing), grouping of consecutive
//    messages, day separators ("Today", "Yesterday" ...)
//  * timestamp and delivery ticks (sent / delivered / read) inside the bubble
//  * colour emoji via DirectWrite colour fonts, clickable links
//  * virtualised drawing, smooth scrolling, lazy loading of older messages
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

#define TIMER_SMOOTH   1
#define TIMER_SCROLLBAR 2
#define TIMER_AUDIO    3

#define CMD_COPY       1
#define CMD_QUOTE      2
#define CMD_RETRY      3
#define CMD_COPYLINK   4
#define CMD_FILE_OPEN       10
#define CMD_FILE_OPENEXT    11
#define CMD_FILE_FOLDER     12
#define CMD_FILE_DOWNLOAD   13
#define CMD_FILE_SAVEAS     14
#define CMD_FILE_COPYNAME   15

// Dimensions in DIP
static const float BUBBLE_PAD_X   = 9.0f;
static const float BUBBLE_PAD_TOP = 6.0f;
static const float BUBBLE_PAD_BOT = 8.0f;
static const float BUBBLE_RADIUS  = 7.5f;
static const float TAIL_W         = 8.0f;
static const float META_GAP       = 10.0f;
static const float TICK_W         = 18.0f;
static const float GAP_GROUP      = 10.0f;
static const float GAP_INNER      = 2.0f;
static const float DAY_CHIP_H     = 26.0f;
static const float LIST_PAD       = 12.0f;
static const float SCROLLBAR_W    = 10.0f;
static const float JUMP_D         = 42.0f;
static const int   LOAD_CHUNK     = 50;

// file messages
static const float MEDIA_PAD      = 3.0f;
static const float IMAGE_MAX      = 330.0f;
static const float IMAGE_MIN_W    = 140.0f;
static const float IMAGE_MIN_H    = 100.0f;
static const float PLACEHOLDER_W  = 260.0f;
static const float PLACEHOLDER_H  = 180.0f;
static const float AUDIO_W        = 300.0f;
static const float AUDIO_H        = 56.0f;
static const float CARD_W         = 320.0f;
static const float CARD_H         = 58.0f;
static const float META_LINE_H    = 17.0f;
static const uint32_t COLOR_CAUTION = 0xE59700;

static bool PtIn(const D2D1_RECT_F &rc, float x, float y)
{
	return x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom;
}

static CMStringW FormatDuration(double sec)
{
	int s = (int)(sec + 0.5);
	return CMStringW(FORMAT, L"%d:%02d", s / 60, s % 60);
}


static float SidePadding(float width)
{
	return std::max(16.0f, std::min(width * 0.06f, 64.0f));
}

/////////////////////////////////////////////////////////////////////////////////////////
// Resources

void MessageView::CreateFormats()
{
	// CreateFormat reports failures itself; all users of the formats accept nullptr
	float sizeDip = g_plugin.iFontSize * 96.0f / 72.0f;
	m_fmtText       = D2D::CreateFormat(sizeDip);
	m_fmtTextItalic = D2D::CreateFormat(sizeDip * 0.95f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_ITALIC);
	m_fmtMeta       = D2D::CreateFormat(11.0f);
	m_fmtDay        = D2D::CreateFormat(12.5f);
	m_fmtEmptyTitle = D2D::CreateFormat(30.0f, DWRITE_FONT_WEIGHT_LIGHT);
	m_fmtEmpty      = D2D::CreateFormat(14.0f);
	m_fmtSmall      = D2D::CreateFormat(12.5f);
	m_fmtFileName   = D2D::CreateFormat(14.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
	m_fmtFileExt    = D2D::CreateFormat(9.5f, DWRITE_FONT_WEIGHT_BOLD);
	if (m_fmtSmall)
		m_fmtSmall->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);

	if (m_fmtText)
		m_fmtText->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
}

void MessageView::EnsureDeviceResources()
{
	if (!m_linkBrush) {
		m_rt->CreateSolidColorBrush(D2D::Color(CurTheme().link), m_linkBrush.put());

		// existing layouts do not know the new brush yet
		if (m_pSession)
			for (auto &msg : m_pSession->messages)
				if (!msg->links.empty())
					msg->InvalidateLayout();
		m_bLayoutDirty = true;
	}

	// subtle dot pattern as background (drawn once into a tile)
	if (!m_patternBrush) {
		com_ptr<ID2D1BitmapRenderTarget> tile;
		if (SUCCEEDED(m_rt->CreateCompatibleRenderTarget(D2D1::SizeF(24, 24), tile.put()))) {
			com_ptr<ID2D1SolidColorBrush> br;
			tile->CreateSolidColorBrush(D2D::Color(CurTheme().chatPattern, CurTheme().bDark ? 0.9f : 0.7f), br.put());
			tile->BeginDraw();
			tile->Clear(D2D::Color(CurTheme().chatBg));
			tile->FillEllipse(D2D1::Ellipse(D2D1::Point2F(6, 6), 1.1f, 1.1f), br.get());
			tile->FillEllipse(D2D1::Ellipse(D2D1::Point2F(18, 18), 1.1f, 1.1f), br.get());
			tile->EndDraw();

			com_ptr<ID2D1Bitmap> bmp;
			if (SUCCEEDED(tile->GetBitmap(bmp.put())))
				m_rt->CreateBitmapBrush(bmp.get(), D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP), m_patternBrush.put());
		}
	}
}

void MessageView::OnDeviceLost()
{
	// links reference m_linkBrush as drawing effect -> drop the layouts
	m_linkBrush.reset();
	m_patternBrush.reset();
	InvalidateAllLayouts();

	// preview bitmaps belong to the old render target
	if (m_pSession)
		for (auto &msg : m_pSession->messages)
			if (msg->file)
				msg->file->bmp.reset();
}

void MessageView::InvalidateAllLayouts()
{
	m_fmtText.reset();
	m_linkBrush.reset();
	m_patternBrush.reset();
	if (m_pSession)
		for (auto &msg : m_pSession->messages)
			msg->InvalidateLayout();
	m_bLayoutDirty = true;
	Invalidate();
}

/////////////////////////////////////////////////////////////////////////////////////////
// Layout

CMStringW MessageView::MetaText(const ChatMessage &msg) const
{
	CMStringW ret;
	if (msg.state == MsgState::Failed)
		return TranslateT("not sent");
	if (msg.bEdited)
		ret.AppendFormat(L"%s ", TranslateT("edited"));
	ret += FormatTime(msg.ts, g_plugin.bShowSeconds);
	return ret;
}

void MessageView::LayoutMessage(ChatMessage &msg, float maxBubble)
{
	msg.layoutMaxWidth = maxBubble;
	msg.layout.reset();
	msg.senderLayout.reset();
	msg.senderH = 0;

	if (msg.file) {
		LayoutFileMessage(msg, maxBubble);
		return;
	}
	msg.media = MediaLayout::None;

	float textMax = maxBubble - 2 * BUBBLE_PAD_X;
	IDWriteTextFormat *fmt = msg.bSystem ? m_fmtTextItalic.get() : m_fmtText.get();

	if (FAILED(D2D::DWrite()->CreateTextLayout(msg.wszText, msg.wszText.GetLength(), fmt, textMax, 100000.0f, msg.layout.put())))
		return;

	if (msg.bSystem)
		msg.layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);

	for (auto &link : msg.links) {
		DWRITE_TEXT_RANGE range = { link.start, link.length };
		msg.layout->SetUnderline(TRUE, range);
		if (m_linkBrush)
			msg.layout->SetDrawingEffect(m_linkBrush.get(), range);
	}

	DWRITE_TEXT_METRICS tm = {};
	msg.layout->GetMetrics(&tm);
	msg.textW = tm.widthIncludingTrailingWhitespace;
	msg.textH = tm.height;

	// author of a group chat message
	float senderW = 0;
	if (!msg.bSystem && !msg.wszSender.IsEmpty()) {
		msg.senderLayout = D2D::CreateSingleLine(msg.wszSender, m_fmtMeta.get(), textMax);
		if (msg.senderLayout) {
			DWRITE_TEXT_METRICS tmSender = {};
			msg.senderLayout->GetMetrics(&tmSender);
			msg.senderH = tmSender.height + 2;
			senderW = tmSender.width;
		}
	}

	if (msg.bSystem) {
		msg.bubbleW = std::min(maxBubble, msg.textW + 2 * BUBBLE_PAD_X + 8);
		msg.bubbleH = msg.textH + 12;
		msg.bMetaInline = true;
		return;
	}

	// width of the meta line (time + ticks)
	auto metaLayout = D2D::CreateSingleLine(MetaText(msg), m_fmtMeta.get(), 300);
	DWRITE_TEXT_METRICS tmMeta = {};
	if (metaLayout)
		metaLayout->GetMetrics(&tmMeta);
	float metaW = tmMeta.width + (msg.bOutgoing ? TICK_W + 3 : 0);

	// find the end of the last text line
	float lastLineW = msg.textW;
	if (msg.wszText.GetLength() > 0) {
		FLOAT px = 0, py = 0;
		DWRITE_HIT_TEST_METRICS htm = {};
		if (SUCCEEDED(msg.layout->HitTestTextPosition(msg.wszText.GetLength() - 1, TRUE, &px, &py, &htm)))
			lastLineW = px;
	}

	if (lastLineW + META_GAP + metaW <= textMax) {
		msg.bMetaInline = true;
		msg.bubbleW = std::max(msg.textW, lastLineW + META_GAP + metaW) + 2 * BUBBLE_PAD_X;
		msg.bubbleH = msg.textH + BUBBLE_PAD_TOP + BUBBLE_PAD_BOT;
	}
	else {
		msg.bMetaInline = false;
		msg.bubbleW = std::max(msg.textW, metaW) + 2 * BUBBLE_PAD_X;
		msg.bubbleH = msg.textH + tmMeta.height + BUBBLE_PAD_TOP + BUBBLE_PAD_BOT;
	}
	msg.bubbleH += msg.senderH;
	msg.bubbleW = std::max({ msg.bubbleW, senderW + 2 * BUBBLE_PAD_X, 60.0f });
}

void MessageView::EnsureLayout(float width)
{
	if (!m_fmtText)
		CreateFormats();
	if (m_rt)
		EnsureDeviceResources();

	if (!m_bLayoutDirty && width == m_layoutWidth)
		return;

	m_bLayoutDirty = false;
	m_layoutWidth = width;
	m_rows.clear();
	m_contentH = 0;
	if (m_pSession == nullptr)
		return;

	float pad = SidePadding(width);
	float maxBubble = std::max(120.0f, std::min((width - 2 * pad - SCROLLBAR_W) * 0.75f, 640.0f));

	float y = LIST_PAD;
	ChatMessage *pPrev = nullptr;
	time_t prevDay = 0;

	for (auto &it : m_pSession->messages) {
		ChatMessage &msg = *it;

		// day separator
		if (pPrev == nullptr || !IsSameDay(pPrev->ts, msg.ts)) {
			y += (pPrev ? GAP_GROUP : 0);
			m_rows.push_back({ nullptr, msg.ts, y, DAY_CHIP_H, false });
			y += DAY_CHIP_H + GAP_GROUP;
			prevDay = msg.ts;
			pPrev = nullptr;
		}

		if (msg.layoutMaxWidth != maxBubble || !msg.layout)
			LayoutMessage(msg, maxBubble);

		bool bFirst = pPrev == nullptr || pPrev->bOutgoing != msg.bOutgoing || pPrev->bSystem || msg.bSystem
			|| (msg.ts - pPrev->ts) > 300;
		if (pPrev)
			y += bFirst ? GAP_GROUP : GAP_INNER;

		m_rows.push_back({ &msg, prevDay, y, msg.bubbleH, bFirst });
		y += msg.bubbleH;
		pPrev = &msg;
	}

	m_contentH = y + LIST_PAD;
}

void MessageView::Rebuild(bool bKeepBottom)
{
	m_bLayoutDirty = true;
	if (!m_hwnd)
		return;

	EnsureLayout(ClientSizeDip().width);
	if (bKeepBottom || m_bStickToBottom)
		ScrollToBottom(false);
	else
		SetScroll(m_scroll, false);
	Invalidate();
}

/////////////////////////////////////////////////////////////////////////////////////////
// Session and scrolling

void MessageView::SetSession(ChatSession *pSession)
{
	m_pSession = pSession;
	m_iNewBelow = 0;
	m_bLayoutDirty = true;
	m_wszHoverUrl.Empty();
	if (!m_hwnd)
		return;

	EnsureLayout(ClientSizeDip().width);
	if (pSession && pSession->fScrollFromBottom > 1) {
		m_bStickToBottom = false;
		m_scroll = m_scrollTarget = std::max(0.0f, MaxScroll() - pSession->fScrollFromBottom);
	}
	else ScrollToBottom(false);
	Invalidate();
}

void MessageView::SaveScrollPos()
{
	if (m_pSession)
		m_pSession->fScrollFromBottom = m_bStickToBottom ? 0 : MaxScroll() - m_scroll;
}

float MessageView::MaxScroll() const
{
	return std::max(0.0f, m_contentH - ClientSizeDip().height);
}

bool MessageView::IsAtBottom() const
{
	return MaxScroll() - m_scrollTarget < 4.0f;
}

void MessageView::ScrollToBottom(bool bAnimate)
{
	m_bStickToBottom = true;
	m_iNewBelow = 0;
	SetScroll(MaxScroll(), bAnimate);
}

void MessageView::ScrollPage(int iDir)
{
	SetScroll(m_scrollTarget + iDir * ClientSizeDip().height * 0.85f, true);
}

void MessageView::OnNewIncoming()
{
	m_iNewBelow++;
	Invalidate();
}

void MessageView::SetScroll(float pos, bool bAnimate)
{
	m_scrollTarget = std::max(0.0f, std::min(pos, MaxScroll()));
	if (bAnimate) {
		SetTimer(m_hwnd, TIMER_SMOOTH, 15, nullptr);
	}
	else {
		m_scroll = m_scrollTarget;
		KillTimer(m_hwnd, TIMER_SMOOTH);
	}

	m_dwLastScrollTick = GetTickCount();
	SetTimer(m_hwnd, TIMER_SCROLLBAR, 1300, nullptr);
	OnScrolled();
	Invalidate();
}

void MessageView::OnScrolled()
{
	m_bStickToBottom = IsAtBottom();
	if (m_bStickToBottom)
		m_iNewBelow = 0;

	// load older messages when the top is reached
	if (m_pSession && !m_bLoadingOlder && m_scrollTarget < 200 && m_pSession->HasMoreHistory()) {
		m_bLoadingOlder = true;
		float oldH = m_contentH;
		if (m_pSession->LoadOlder(LOAD_CHUNK) > 0) {
			m_bLayoutDirty = true;
			EnsureLayout(ClientSizeDip().width);
			float delta = m_contentH - oldH;
			m_scroll += delta;
			m_scrollTarget += delta;
		}
		m_bLoadingOlder = false;
	}
}

/////////////////////////////////////////////////////////////////////////////////////////
// Geometry and hit testing

D2D1_RECT_F MessageView::BubbleRect(const Row &row, float width) const
{
	const ChatMessage &msg = *row.pMsg;
	float pad = SidePadding(width);

	if (msg.bSystem) {
		float x = (width - msg.bubbleW) / 2;
		return D2D1::RectF(x, row.y, x + msg.bubbleW, row.y + msg.bubbleH);
	}

	if (msg.bOutgoing) {
		float right = width - pad - SCROLLBAR_W / 2;
		return D2D1::RectF(right - msg.bubbleW, row.y, right, row.y + msg.bubbleH);
	}
	return D2D1::RectF(pad, row.y, pad + msg.bubbleW, row.y + msg.bubbleH);
}

D2D1_RECT_F MessageView::ThumbRect(const D2D1_SIZE_F &size) const
{
	if (m_contentH <= size.height)
		return D2D1::RectF(0, 0, 0, 0);

	float thumbH = std::max(32.0f, size.height * size.height / m_contentH);
	float thumbY = (size.height - thumbH) * (m_scroll / std::max(1.0f, MaxScroll()));
	return D2D1::RectF(size.width - SCROLLBAR_W, thumbY, size.width - 2, thumbY + thumbH);
}

D2D1_RECT_F MessageView::JumpButtonRect(const D2D1_SIZE_F &size) const
{
	float right = size.width - SidePadding(size.width) / 2 - 10;
	float bottom = size.height - 16;
	return D2D1::RectF(right - JUMP_D, bottom - JUMP_D, right, bottom);
}

const MessageView::Row* MessageView::RowFromPoint(float x, float yView) const
{
	float y = yView + m_scroll;
	float width = ClientSizeDip().width;

	auto it = std::lower_bound(m_rows.begin(), m_rows.end(), y, [](const Row &r, float v) { return r.y + r.h < v; });
	for (; it != m_rows.end() && it->y <= y; ++it) {
		if (it->pMsg == nullptr)
			continue;
		auto rc = BubbleRect(*it, width);
		if (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom)
			return &*it;
	}
	return nullptr;
}

bool MessageView::LinkFromPoint(float x, float yView, CMStringW &wszUrl) const
{
	const Row *row = RowFromPoint(x, yView);
	if (row == nullptr || row->pMsg->links.empty() || !row->pMsg->layout)
		return false;
	if (row->pMsg->file)
		return false;   // TODO: links in file captions (caption sits below the media box)

	auto rc = BubbleRect(*row, ClientSizeDip().width);
	BOOL bTrailing = FALSE, bInside = FALSE;
	DWRITE_HIT_TEST_METRICS htm = {};
	float lx = x - rc.left - BUBBLE_PAD_X, ly = yView + m_scroll - rc.top - BUBBLE_PAD_TOP - row->pMsg->senderH;
	if (FAILED(row->pMsg->layout->HitTestPoint(lx, ly, &bTrailing, &bInside, &htm)) || !bInside)
		return false;

	for (auto &link : row->pMsg->links)
		if (htm.textPosition >= link.start && htm.textPosition < link.start + link.length) {
			wszUrl = row->pMsg->wszText.Mid(link.start, link.length);
			if (!_wcsnicmp(wszUrl, L"www.", 4))
				wszUrl.Insert(0, L"https://");
			return true;
		}

	return false;
}

/////////////////////////////////////////////////////////////////////////////////////////
// Drawing

void MessageView::DrawTicks(float x, float y, MsgState state, uint32_t color)
{
	auto *br = Brush(color);
	auto *ss = D2D::RoundStroke();

	switch (state) {
	case MsgState::Pending: // small clock
		m_rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x + 6, y + 6), 5, 5), br, 1.2f);
		m_rt->DrawLine(D2D1::Point2F(x + 6, y + 6), D2D1::Point2F(x + 6, y + 3), br, 1.2f, ss);
		m_rt->DrawLine(D2D1::Point2F(x + 6, y + 6), D2D1::Point2F(x + 8, y + 7), br, 1.2f, ss);
		break;

	case MsgState::Sent:
		m_rt->DrawLine(D2D1::Point2F(x + 2, y + 6.5f), D2D1::Point2F(x + 5, y + 9.5f), br, 1.4f, ss);
		m_rt->DrawLine(D2D1::Point2F(x + 5, y + 9.5f), D2D1::Point2F(x + 11, y + 2.5f), br, 1.4f, ss);
		break;

	case MsgState::Delivered:
	case MsgState::Read:
		for (float dx : { 0.0f, 4.5f }) {
			if (dx == 0)
				m_rt->DrawLine(D2D1::Point2F(x + 1, y + 6.5f), D2D1::Point2F(x + 4, y + 9.5f), br, 1.4f, ss);
			m_rt->DrawLine(D2D1::Point2F(x + 4 + dx, y + 9.5f), D2D1::Point2F(x + 10 + dx, y + 2.5f), br, 1.4f, ss);
		}
		break;

	case MsgState::Failed:
		FillCircle(x + 7, y + 6, 6, CurTheme().error);
		m_rt->DrawLine(D2D1::Point2F(x + 7, y + 3), D2D1::Point2F(x + 7, y + 6.5f), Brush(0xFFFFFF), 1.5f, ss);
		FillCircle(x + 7, y + 9, 0.9f, 0xFFFFFF);
		break;

	default:
		break;
	}
}

void MessageView::DrawDayChip(const Row &row, float width)
{
	const Theme &th = CurTheme();
	CMStringW wszDay = FormatDay(row.day);
	auto layout = D2D::CreateSingleLine(wszDay, m_fmtDay.get(), width);
	if (!layout)
		return;

	DWRITE_TEXT_METRICS tm = {};
	layout->GetMetrics(&tm);
	float w = tm.width + 24, x = (width - w) / 2;
	D2D1_RECT_F rc = D2D1::RectF(x, row.y, x + w, row.y + DAY_CHIP_H);
	FillRoundRect(rc, 7.5f, th.bubbleSystem, 0.95f);
	DrawLayout(x + 12, row.y + (DAY_CHIP_H - tm.height) / 2, layout.get(), th.textSecondary);
}

void MessageView::DrawBubble(const Row &row, float width)
{
	const Theme &th = CurTheme();
	ChatMessage &msg = *row.pMsg;
	D2D1_RECT_F rc = BubbleRect(row, width);

	if (msg.bSystem) {
		FillRoundRect(rc, 7.5f, th.bubbleSystem, 0.95f);
		DrawLayout(rc.left + BUBBLE_PAD_X, rc.top + 6, msg.layout.get(), th.textSecondary);
		return;
	}

	uint32_t bg = msg.bOutgoing ? th.bubbleOut : th.bubbleIn;

	// light shadow
	FillRoundRect(D2D1::RectF(rc.left, rc.top + 1, rc.right, rc.bottom + 1), BUBBLE_RADIUS, th.shadow, th.bDark ? 0.25f : 0.10f);
	FillRoundRect(rc, BUBBLE_RADIUS, bg);

	// tail on the first bubble of a group
	if (row.bFirstInGroup) {
		com_ptr<ID2D1PathGeometry> geo;
		if (SUCCEEDED(D2D::Factory()->CreatePathGeometry(geo.put()))) {
			com_ptr<ID2D1GeometrySink> sink;
			if (SUCCEEDED(geo->Open(sink.put()))) {
				if (msg.bOutgoing) {
					sink->BeginFigure(D2D1::Point2F(rc.right - BUBBLE_RADIUS, rc.top), D2D1_FIGURE_BEGIN_FILLED);
					sink->AddLine(D2D1::Point2F(rc.right + TAIL_W, rc.top));
					sink->AddLine(D2D1::Point2F(rc.right, rc.top + 13));
					sink->AddLine(D2D1::Point2F(rc.right, rc.top + BUBBLE_RADIUS));
				}
				else {
					sink->BeginFigure(D2D1::Point2F(rc.left + BUBBLE_RADIUS, rc.top), D2D1_FIGURE_BEGIN_FILLED);
					sink->AddLine(D2D1::Point2F(rc.left - TAIL_W, rc.top));
					sink->AddLine(D2D1::Point2F(rc.left, rc.top + 13));
					sink->AddLine(D2D1::Point2F(rc.left, rc.top + BUBBLE_RADIUS));
				}
				sink->EndFigure(D2D1_FIGURE_END_CLOSED);
				sink->Close();
				m_rt->FillGeometry(geo.get(), Brush(bg));
			}
		}
	}

	if (msg.file) {
		DrawFileContent(row, rc);
		DrawMeta(msg, rc, msg.bMetaInline);
		return;
	}

	// Text
	if (msg.senderLayout)
		DrawLayout(rc.left + BUBBLE_PAD_X, rc.top + BUBBLE_PAD_TOP, msg.senderLayout.get(), th.accent);
	DrawLayout(rc.left + BUBBLE_PAD_X, rc.top + BUBBLE_PAD_TOP + msg.senderH, msg.layout.get(), th.text);
	DrawMeta(msg, rc, false);
}

// time + ticks at the bottom right; bOverlay = on top of an image (white on a dark pill)
void MessageView::DrawMeta(const ChatMessage &msg, const D2D1_RECT_F &rc, bool bOverlay)
{
	const Theme &th = CurTheme();
	bool bFailed = msg.state == MsgState::Failed;
	auto metaLayout = D2D::CreateSingleLine(MetaText(msg), m_fmtMeta.get(), 300);
	if (!metaLayout)
		return;

	DWRITE_TEXT_METRICS tm = {};
	metaLayout->GetMetrics(&tm);
	float tickW = msg.bOutgoing ? TICK_W + 3 : 0;

	if (bOverlay) {
		float right = rc.right - MEDIA_PAD - 6, bottom = rc.bottom - MEDIA_PAD - 5;
		float x = right - tickW - tm.width, y = bottom - tm.height;
		FillRoundRect(D2D1::RectF(x - 6, y - 2, right + 5, bottom + 2), 9, 0x000000, 0.38f);
		DrawLayout(x, y, metaLayout.get(), bFailed ? th.error : 0xFFFFFF);
		if (msg.bOutgoing)
			DrawTicks(x + tm.width + 4, y + (tm.height - 12) / 2, msg.state, msg.state == MsgState::Read ? th.tickRead : 0xFFFFFF);
		return;
	}

	float x = rc.right - BUBBLE_PAD_X - tickW - tm.width;
	float y = rc.bottom - BUBBLE_PAD_BOT + 3 - tm.height;
	DrawLayout(x, y, metaLayout.get(), bFailed ? th.error : th.textSecondary, 0.9f);

	if (msg.bOutgoing)
		DrawTicks(x + tm.width + 4, y + (tm.height - 12) / 2, msg.state,
			msg.state == MsgState::Read ? th.tickRead : th.textSecondary);
}

void MessageView::OnRender(ID2D1RenderTarget *rt, const D2D1_SIZE_F &size)
{
	const Theme &th = CurTheme();
	EnsureLayout(size.width);

	if (m_patternBrush)
		rt->FillRectangle(D2D1::RectF(0, 0, size.width, size.height), m_patternBrush.get());
	else
		rt->Clear(D2D::Color(th.chatBg));

	// no chat selected
	if (m_pSession == nullptr) {
		FillRect(D2D1::RectF(0, 0, size.width, size.height), th.headerBg);

		auto title = D2D::CreateSingleLine(L"TabNG", m_fmtEmptyTitle.get(), size.width);
		auto hint = D2D::CreateSingleLine(TranslateT("Select a chat on the left or double-click a contact in the contact list."),
			m_fmtEmpty.get(), size.width - 40);
		if (title && hint) {
			title->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
			hint->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
			DrawLayout(0, size.height / 2 - 44, title.get(), th.text);
			DrawLayout(20, size.height / 2 + 4, hint.get(), th.textSecondary);
		}
		FillRect(D2D1::RectF(0, size.height - 6, size.width, size.height), th.accent);
		return;
	}

	// draw the visible rows
	rt->SetTransform(D2D1::Matrix3x2F::Translation(0, -m_scroll));

	auto it = std::lower_bound(m_rows.begin(), m_rows.end(), m_scroll, [](const Row &r, float v) { return r.y + r.h < v; });
	for (; it != m_rows.end() && it->y < m_scroll + size.height; ++it) {
		if (it->pMsg)
			DrawBubble(*it, size.width);
		else
			DrawDayChip(*it, size.width);
	}

	rt->SetTransform(D2D1::Matrix3x2F::Identity());

	// keep the audio progress moving
	if (AudioPlayer::Get().IsPlaying())
		SetTimer(m_hwnd, TIMER_AUDIO, 200, nullptr);

	// hint for an empty chat
	if (m_rows.empty()) {
		auto hint = D2D::CreateSingleLine(TranslateT("No messages yet. Say hello!"), m_fmtEmpty.get(), size.width - 40);
		if (hint) {
			hint->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
			DrawLayout(20, size.height / 2 - 10, hint.get(), th.textSecondary);
		}
	}

	// overlay scrollbar (fades out after a short time)
	bool bShowBar = m_bThumbHover || m_bThumbDrag || (GetTickCount() - m_dwLastScrollTick < 1200);
	if (bShowBar && m_contentH > size.height) {
		auto rcThumb = ThumbRect(size);
		float w = (m_bThumbHover || m_bThumbDrag) ? 6.0f : 4.0f;
		rcThumb.left = rcThumb.right - w;
		FillRoundRect(rcThumb, w / 2, th.scrollThumb, m_bThumbDrag ? 0.9f : 0.6f);
	}

	// "jump to bottom" button
	if (MaxScroll() - m_scroll > 300) {
		auto rc = JumpButtonRect(size);
		float cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
		FillCircle(cx, cy + 1, JUMP_D / 2, th.shadow, 0.15f);
		FillCircle(cx, cy, JUMP_D / 2, th.bubbleIn, m_bJumpHover ? 0.9f : 1.0f);
		auto *br = Brush(th.textSecondary);
		rt->DrawLine(D2D1::Point2F(cx - 6, cy - 3), D2D1::Point2F(cx, cy + 3), br, 2.0f, D2D::RoundStroke());
		rt->DrawLine(D2D1::Point2F(cx, cy + 3), D2D1::Point2F(cx + 6, cy - 3), br, 2.0f, D2D::RoundStroke());

		if (m_iNewBelow > 0) {
			wchar_t buf[16];
			swprintf_s(buf, L"%d", std::min(m_iNewBelow, 99));
			auto lay = D2D::CreateSingleLine(buf, m_fmtMeta.get(), 40);
			DWRITE_TEXT_METRICS tm = {};
			if (lay)
				lay->GetMetrics(&tm);
			float bw = std::max(18.0f, tm.width + 10);
			D2D1_RECT_F rcB = D2D1::RectF(rc.right - bw + 4, rc.top - 6, rc.right + 4, rc.top + 12);
			FillRoundRect(rcB, 9, th.badge);
			DrawLayout(rcB.left + (bw - tm.width) / 2, rcB.top + (18 - tm.height) / 2, lay.get(), th.textOnAccent);
		}
	}
}

/////////////////////////////////////////////////////////////////////////////////////////
// Context menu

void MessageView::ShowContextMenu(int x, int y)
{
	const Row *row = RowFromPoint(ToDip(x), ToDip(y));
	if (row == nullptr)
		return;

	ChatSession *pSession = m_pSession;
	ChatMessage *pMsg = row->pMsg;
	CMStringW wszUrl, wszText(pMsg->wszText);  // copies: the message may vanish while the menu is open
	bool bLink = LinkFromPoint(ToDip(x), ToDip(y), wszUrl);

	HMENU hMenu = CreatePopupMenu();
	if (pMsg->state == MsgState::Failed && !pMsg->wszError.IsEmpty()) {
		AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, pMsg->wszError);
		AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
	}

	// file entries; copies of everything needed afterwards, see the comment below
	MEVENT hEvent = pMsg->hEvent;
	bool bFile = pMsg->file != nullptr, bOutgoing = pMsg->bOutgoing;
	CMStringW wszPath, wszFileName;
	FileCheck chk;
	if (bFile) {
		const FileInfo &f = *pMsg->file;
		wszPath = f.wszLocalPath;
		wszFileName = f.check.wszDisplayName;
		chk = f.check;

		bool bReady = f.state == FileState::Ready;
		bool bLocal = IsLocalFile(f.wszLocalPath);
		bool bRefused = chk.risk == FileRisk::Blocked || (chk.risk == FileRisk::Dangerous && !bOutgoing);

		if (!chk.wszReason.IsEmpty() && (int)chk.risk >= (int)FileRisk::Caution) {
			CMStringW wszInfo(FORMAT, L"\x26A0 %s", chk.wszReason.c_str());
			if (wszInfo.GetLength() > 90)
				wszInfo = wszInfo.Left(88) + L"\x2026";
			AppendMenuW(hMenu, MF_STRING | MF_GRAYED, 0, wszInfo);
			AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
		}

		if (f.state == FileState::Remote)
			AppendMenuW(hMenu, MF_STRING, CMD_FILE_DOWNLOAD, TranslateT("Download"));
		AppendMenuW(hMenu, MF_STRING | ((bReady && bLocal && !bRefused) ? 0 : MF_GRAYED), CMD_FILE_OPEN, TranslateT("Open"));
		if (chk.CanPreview())
			AppendMenuW(hMenu, MF_STRING | ((bReady && bLocal) ? 0 : MF_GRAYED), CMD_FILE_OPENEXT, TranslateT("Open with the default program"));
		AppendMenuW(hMenu, MF_STRING | (bLocal ? 0 : MF_GRAYED), CMD_FILE_FOLDER, TranslateT("Show in folder"));
		if (f.bOffline)
			AppendMenuW(hMenu, MF_STRING, CMD_FILE_SAVEAS, TranslateT("Save as..."));
		AppendMenuW(hMenu, MF_STRING, CMD_FILE_COPYNAME, TranslateT("Copy file name"));
		AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
	}

	if (bLink)
		AppendMenuW(hMenu, MF_STRING, CMD_COPYLINK, TranslateT("Copy link"));
	AppendMenuW(hMenu, MF_STRING, CMD_COPY, TranslateT("Copy"));
	AppendMenuW(hMenu, MF_STRING, CMD_QUOTE, TranslateT("Quote"));
	if (pMsg->state == MsgState::Failed) {
		AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
		AppendMenuW(hMenu, MF_STRING, CMD_RETRY, TranslateT("Send again"));
	}

	POINT pt = { x, y };
	ClientToScreen(m_hwnd, &pt);
	auto *pWnd = CMainWindow::Get();
	int cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, m_hwnd, nullptr);
	DestroyMenu(hMenu);

	// TrackPopupMenu runs a modal message loop: incoming events may have changed or
	// deleted the message, switched the chat or even closed the window in the meantime
	if (cmd == 0 || CMainWindow::Get() != pWnd || m_pSession != pSession)
		return;

	switch (cmd) {
	case CMD_COPY:
		wszText.Replace(L"\n", L"\r\n");
		CopyTextToClipboard(m_hwnd, wszText);
		break;

	case CMD_COPYLINK:
		CopyTextToClipboard(m_hwnd, wszUrl);
		break;

	case CMD_QUOTE:
		if (pWnd)
			pWnd->InsertText(wszText, true);
		break;

	case CMD_RETRY:
		if (pSession && pSession->Contains(pMsg) && pMsg->state == MsgState::Failed) {
			pSession->Resend(pMsg);
			Rebuild(IsAtBottom());
		}
		break;

	case CMD_FILE_OPEN:
		// the message may have been replaced: look it up again by its event
		if (pSession)
			if (auto *p = pSession->FindEvent(hEvent))
				if (p->file) {
					if (p->media == MediaLayout::Image)
						ImageViewer::Open(pWnd ? pWnd->GetHwnd() : m_hwnd, pSession->hContact, *p);
					else if (p->media == MediaLayout::Audio) {
						AudioPlayer::Get().Toggle(hEvent, p->file->wszLocalPath);
						Invalidate();
					}
					else SafeOpenFile(m_hwnd, p->file->wszLocalPath, p->file->check, p->bOutgoing);
				}
		break;

	case CMD_FILE_OPENEXT:
		SafeOpenFile(m_hwnd, wszPath, chk, bOutgoing);
		break;

	case CMD_FILE_FOLDER:
		ShowFileInFolder(wszPath);
		break;

	case CMD_FILE_DOWNLOAD:
	case CMD_FILE_SAVEAS:
		if (pSession)
			if (auto *p = pSession->FindEvent(hEvent))
				if (p->file)
					StartDownload(*p, cmd == CMD_FILE_SAVEAS ? OFD_SAVEAS : OFD_DOWNLOAD);
		break;

	case CMD_FILE_COPYNAME:
		CopyTextToClipboard(m_hwnd, wszFileName);
		break;
	}
	(void)bFile;
}

/////////////////////////////////////////////////////////////////////////////////////////
// Window procedure

LRESULT MessageView::WndProc(UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg) {
	case WM_SIZE:
		{
			float oldFromBottom = MaxScroll() - m_scroll;
			LRESULT res = D2DWindow::WndProc(msg, wParam, lParam);
			EnsureLayout(ToDip(LOWORD(lParam)));
			if (m_bStickToBottom)
				m_scroll = m_scrollTarget = MaxScroll();
			else
				m_scroll = m_scrollTarget = std::max(0.0f, MaxScroll() - oldFromBottom);
			return res;
		}

	case WM_TIMER:
		if (wParam == TIMER_SMOOTH) {
			float diff = m_scrollTarget - m_scroll;
			if (fabsf(diff) < 0.5f) {
				m_scroll = m_scrollTarget;
				KillTimer(m_hwnd, TIMER_SMOOTH);
			}
			else m_scroll += diff * 0.3f;
			Invalidate();
		}
		else if (wParam == TIMER_SCROLLBAR) {
			KillTimer(m_hwnd, TIMER_SCROLLBAR);
			Invalidate();
		}
		else if (wParam == TIMER_AUDIO) {
			if (!AudioPlayer::Get().IsPlaying())
				KillTimer(m_hwnd, TIMER_AUDIO);
			Invalidate();
		}
		return 0;

	case WM_MOUSEWHEEL:
		{
			UINT lines = 3;
			SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
			float step = (lines == WHEEL_PAGESCROLL) ? ClientSizeDip().height : 24.0f * lines;
			SetScroll(m_scrollTarget - GET_WHEEL_DELTA_WPARAM(wParam) / (float)WHEEL_DELTA * step, true);
		}
		return 0;

	case WM_KEYDOWN:
		switch (wParam) {
		case VK_PRIOR: ScrollPage(-1); return 0;
		case VK_NEXT:  ScrollPage(1); return 0;
		case VK_HOME:  SetScroll(0, true); return 0;
		case VK_END:   ScrollToBottom(true); return 0;
		}
		break;

	case WM_SETCURSOR:
		if (LOWORD(lParam) == HTCLIENT && !m_wszHoverUrl.IsEmpty()) {
			SetCursor(LoadCursor(nullptr, IDC_HAND));
			return TRUE;
		}
		break;

	case WM_MOUSEMOVE:
		{
			float x = ToDip(GET_X_LPARAM(lParam)), y = ToDip(GET_Y_LPARAM(lParam));
			auto size = ClientSizeDip();

			if (m_bThumbDrag) {
				auto rcThumb = ThumbRect(size);
				float track = size.height - (rcThumb.bottom - rcThumb.top);
				if (track > 0)
					SetScroll(m_dragStartScroll + (y - m_dragStartY) * MaxScroll() / track, false);
				return 0;
			}

			bool bThumb = x >= size.width - SCROLLBAR_W - 4 && m_contentH > size.height;
			auto rcJump = JumpButtonRect(size);
			bool bJump = MaxScroll() - m_scroll > 300 && x >= rcJump.left && x < rcJump.right && y >= rcJump.top && y < rcJump.bottom;

			CMStringW wszUrl;
			LinkFromPoint(x, y, wszUrl);

			if (bThumb != m_bThumbHover || bJump != m_bJumpHover || wszUrl != m_wszHoverUrl) {
				m_bThumbHover = bThumb;
				m_bJumpHover = bJump;
				m_wszHoverUrl = wszUrl;
				Invalidate();
			}
		}
		break;

	case WM_MOUSELEAVE:
		m_bThumbHover = m_bJumpHover = false;
		m_wszHoverUrl.Empty();
		Invalidate();
		break;

	case WM_LBUTTONDOWN:
		{
			SetFocus(m_hwnd);
			float x = ToDip(GET_X_LPARAM(lParam)), y = ToDip(GET_Y_LPARAM(lParam));
			auto size = ClientSizeDip();

			if (m_bJumpHover) {
				ScrollToBottom(true);
				return 0;
			}

			if (m_bThumbHover) {
				auto rcThumb = ThumbRect(size);
				if (y >= rcThumb.top && y < rcThumb.bottom) {
					m_bThumbDrag = true;
					m_dragStartY = y;
					m_dragStartScroll = m_scroll;
					SetCapture(m_hwnd);
				}
				else ScrollPage(y < rcThumb.top ? -1 : 1);
				Invalidate();
				return 0;
			}

			(void)x;
		}
		return 0;

	case WM_LBUTTONUP:
		if (m_bThumbDrag) {
			m_bThumbDrag = false;
			ReleaseCapture();
			Invalidate();
			return 0;
		}
		if (!m_wszHoverUrl.IsEmpty())
			Utils_OpenUrlW(m_wszHoverUrl);
		else {
			float x = ToDip(GET_X_LPARAM(lParam)), y = ToDip(GET_Y_LPARAM(lParam));
			if (const Row *row = RowFromPoint(x, y))
				if (row->pMsg->file && OnFileClick(*row, x, y + m_scroll))
					return 0;
		}

		// give the focus back to the input box so the user can keep typing
		if (auto *pWnd = CMainWindow::Get())
			SetFocus(pWnd->GetHwnd());
		return 0;

	case WM_CAPTURECHANGED:
		m_bThumbDrag = false;
		break;

	case WM_RBUTTONUP:
		ShowContextMenu(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
		return 0;
	}

	return D2DWindow::WndProc(msg, wParam, lParam);
}

/////////////////////////////////////////////////////////////////////////////////////////
// File messages: images, audio and other files

static MediaLayout ChooseLayout(const FileInfo &f)
{
	const FileCheck &c = f.check;
	if (f.state == FileState::Ready) {
		if (c.kind == FileKind::Image && c.CanPreview() && f.thumbW && f.thumbH && !f.thumb.empty())
			return MediaLayout::Image;
		if (c.kind == FileKind::Audio && c.CanPreview())
			return MediaLayout::Audio;
		return MediaLayout::Generic;
	}

	// not inspected yet: the name decides how the placeholder looks
	if (c.kind == FileKind::Image && f.state != FileState::Missing && (int)c.risk <= (int)FileRisk::Low)
		return MediaLayout::ImagePlaceholder;
	return MediaLayout::Generic;
}

void MessageView::LayoutFileMessage(ChatMessage &msg, float maxBubble)
{
	FileInfo &f = *msg.file;
	msg.media = ChooseLayout(f);
	msg.reasonLayout.reset();
	msg.textW = msg.textH = 0;

	float maxInner = std::max(80.0f, maxBubble - 2 * MEDIA_PAD);
	switch (msg.media) {
	case MediaLayout::Image:
		{
			float w = f.thumbW / Scale(), h = f.thumbH / Scale();
			float s = std::min({ 1.0f, std::min(maxInner, IMAGE_MAX) / w, IMAGE_MAX / h });
			msg.mediaW = std::max(w * s, IMAGE_MIN_W);
			msg.mediaH = std::max(h * s, IMAGE_MIN_H);
		}
		break;
	case MediaLayout::ImagePlaceholder:
		msg.mediaW = std::min(PLACEHOLDER_W, maxInner);
		msg.mediaH = PLACEHOLDER_H;
		break;
	case MediaLayout::Audio:
		msg.mediaW = std::min(AUDIO_W, maxInner);
		msg.mediaH = AUDIO_H;
		break;
	default:
		msg.mediaW = std::min(CARD_W, maxInner);
		msg.mediaH = CARD_H;
		break;
	}

	float h = MEDIA_PAD + msg.mediaH;
	float textMax = msg.mediaW + 2 * MEDIA_PAD - 2 * BUBBLE_PAD_X;

	// warning below the card for dangerous or blocked files
	if (msg.media == MediaLayout::Generic && (int)f.check.risk >= (int)FileRisk::Dangerous && !f.check.wszReason.IsEmpty() && m_fmtSmall) {
		if (SUCCEEDED(D2D::DWrite()->CreateTextLayout(f.check.wszReason, f.check.wszReason.GetLength(), m_fmtSmall.get(), textMax, 1000.0f, msg.reasonLayout.put()))) {
			DWRITE_TEXT_METRICS tm = {};
			msg.reasonLayout->GetMetrics(&tm);
			h += 5 + tm.height;
		}
	}

	// caption
	if (!msg.wszText.IsEmpty() && m_fmtText &&
		SUCCEEDED(D2D::DWrite()->CreateTextLayout(msg.wszText, msg.wszText.GetLength(), m_fmtText.get(), textMax, 100000.0f, msg.layout.put()))) {
		for (auto &link : msg.links) {
			DWRITE_TEXT_RANGE range = { link.start, link.length };
			msg.layout->SetUnderline(TRUE, range);
			if (m_linkBrush)
				msg.layout->SetDrawingEffect(m_linkBrush.get(), range);
		}
		DWRITE_TEXT_METRICS tm = {};
		msg.layout->GetMetrics(&tm);
		msg.textW = tm.widthIncludingTrailingWhitespace;
		msg.textH = tm.height;
		h += BUBBLE_PAD_TOP + msg.textH;
	}

	// time: on top of an image without caption, otherwise in its own line
	msg.bMetaInline = (msg.media == MediaLayout::Image || msg.media == MediaLayout::ImagePlaceholder) && msg.textH == 0;
	h += msg.bMetaInline ? MEDIA_PAD : META_LINE_H + BUBBLE_PAD_BOT - 3;

	msg.bubbleW = msg.mediaW + 2 * MEDIA_PAD;
	msg.bubbleH = h;
}

MessageView::MediaGeom MessageView::GetMediaGeom(const Row &row, float width) const
{
	const ChatMessage &msg = *row.pMsg;
	D2D1_RECT_F rc = BubbleRect(row, width);

	MediaGeom g = {};
	g.media = D2D1::RectF(rc.left + MEDIA_PAD, rc.top + MEDIA_PAD, rc.left + MEDIA_PAD + msg.mediaW, rc.top + MEDIA_PAD + msg.mediaH);
	float y = g.media.bottom;

	if (msg.reasonLayout) {
		DWRITE_TEXT_METRICS tm = {};
		msg.reasonLayout->GetMetrics(&tm);
		g.reason = D2D1::RectF(rc.left + BUBBLE_PAD_X, y + 5, rc.right - BUBBLE_PAD_X, y + 5 + tm.height);
		y = g.reason.bottom;
	}
	if (msg.textH > 0)
		g.caption = D2D1::RectF(rc.left + BUBBLE_PAD_X, y + BUBBLE_PAD_TOP, rc.right - BUBBLE_PAD_X, y + BUBBLE_PAD_TOP + msg.textH);

	float cy = (g.media.top + g.media.bottom) / 2;
	switch (msg.media) {
	case MediaLayout::Audio:
		g.button = D2D1::RectF(g.media.left + 8, cy - 20, g.media.left + 48, cy + 20);
		g.bar = D2D1::RectF(g.button.right + 12, cy - 8, g.media.right - 12, cy + 2);
		break;
	case MediaLayout::Generic:
		g.button = D2D1::RectF(g.media.left + 10, g.media.top + 9, g.media.left + 42, g.media.bottom - 9);   // file icon
		g.bar = D2D1::RectF(g.media.right - 44, cy - 16, g.media.right - 12, cy + 16);                       // download / state
		break;
	case MediaLayout::ImagePlaceholder:
		{
			float cx = (g.media.left + g.media.right) / 2;
			g.button = D2D1::RectF(cx - 26, cy - 34, cx + 26, cy + 18);
		}
		break;
	default:
		break;
	}
	return g;
}

void MessageView::RequestInspection(ChatMessage &msg)
{
	FileInfo &f = *msg.file;
	if (f.bRequested || m_pSession == nullptr)
		return;

	f.bRequested = true;
	f.state = FileState::Checking;

	auto *req = new MediaRequest();
	req->hContact = m_pSession->hContact;
	req->hEvent = msg.hEvent;
	req->wszPath = f.wszLocalPath;
	req->wszName = f.wszName;
	req->bIncoming = !msg.bOutgoing;
	req->maxSide = (UINT)ToPx(IMAGE_MAX);
	Media_Request(req);
}

void MessageView::StartDownload(ChatMessage &msg, int iCommand)
{
	if (m_pSession == nullptr || !msg.file || msg.hEvent == 0)
		return;

	// never OFD_RUN: the core would open the file without any of the checks above
	Srmm_DownloadOfflineFile(m_pSession->hContact, msg.hEvent, iCommand & (OFD_DOWNLOAD | OFD_SAVEAS));

	if (iCommand == OFD_DOWNLOAD) {
		msg.file->state = FileState::Downloading;
		msg.file->iTransferred = 0;
		msg.InvalidateLayout();
		Rebuild(IsAtBottom());
	}
}

void MessageView::DrawProgressRing(float cx, float cy, float r, float fraction, uint32_t color)
{
	m_rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), Brush(color, 0.3f), 3.0f);

	fraction = std::max(0.0f, std::min(fraction, 0.999f));
	if (fraction <= 0)
		return;

	com_ptr<ID2D1PathGeometry> geo;
	if (FAILED(D2D::Factory()->CreatePathGeometry(geo.put())))
		return;

	com_ptr<ID2D1GeometrySink> sink;
	if (FAILED(geo->Open(sink.put())))
		return;

	float a = fraction * 2 * 3.14159265f;
	sink->BeginFigure(D2D1::Point2F(cx, cy - r), D2D1_FIGURE_BEGIN_HOLLOW);
	sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(cx + r * sinf(a), cy - r * cosf(a)), D2D1::SizeF(r, r), 0,
		D2D1_SWEEP_DIRECTION_CLOCKWISE, fraction > 0.5f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
	sink->EndFigure(D2D1_FIGURE_END_OPEN);
	sink->Close();
	m_rt->DrawGeometry(geo.get(), Brush(color), 3.0f, D2D::RoundStroke());
}

static void DrawArrowDown(ID2D1RenderTarget *rt, ID2D1Brush *br, float cx, float cy, float s)
{
	rt->DrawLine(D2D1::Point2F(cx, cy - s), D2D1::Point2F(cx, cy + s), br, 2.2f, D2D::RoundStroke());
	rt->DrawLine(D2D1::Point2F(cx - s * 0.6f, cy + s * 0.4f), D2D1::Point2F(cx, cy + s), br, 2.2f, D2D::RoundStroke());
	rt->DrawLine(D2D1::Point2F(cx + s * 0.6f, cy + s * 0.4f), D2D1::Point2F(cx, cy + s), br, 2.2f, D2D::RoundStroke());
}

void MessageView::DrawFileIcon(const D2D1_RECT_F &rc, const FileInfo &f)
{
	const Theme &th = CurTheme();
	uint32_t color = th.accent;
	if (f.check.risk == FileRisk::Caution)
		color = COLOR_CAUTION;
	else if ((int)f.check.risk >= (int)FileRisk::Dangerous)
		color = th.error;

	// sheet with a folded corner
	float fold = 9;
	com_ptr<ID2D1PathGeometry> geo;
	if (SUCCEEDED(D2D::Factory()->CreatePathGeometry(geo.put()))) {
		com_ptr<ID2D1GeometrySink> sink;
		if (SUCCEEDED(geo->Open(sink.put()))) {
			sink->BeginFigure(D2D1::Point2F(rc.left, rc.top), D2D1_FIGURE_BEGIN_FILLED);
			sink->AddLine(D2D1::Point2F(rc.right - fold, rc.top));
			sink->AddLine(D2D1::Point2F(rc.right, rc.top + fold));
			sink->AddLine(D2D1::Point2F(rc.right, rc.bottom));
			sink->AddLine(D2D1::Point2F(rc.left, rc.bottom));
			sink->EndFigure(D2D1_FIGURE_END_CLOSED);
			sink->Close();
			m_rt->FillGeometry(geo.get(), Brush(color));
		}
	}
	m_rt->FillRectangle(D2D1::RectF(rc.right - fold, rc.top, rc.right, rc.top + fold), Brush(0xFFFFFF, 0.35f));

	if ((int)f.check.risk >= (int)FileRisk::Dangerous) {
		// exclamation mark instead of the extension
		float cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2 + 2;
		m_rt->DrawLine(D2D1::Point2F(cx, cy - 8), D2D1::Point2F(cx, cy + 2), Brush(0xFFFFFF), 2.6f, D2D::RoundStroke());
		m_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy + 7), 1.6f, 1.6f), Brush(0xFFFFFF));
		return;
	}

	CMStringW wszExt(f.check.wszExt);
	wszExt.MakeUpper();
	if (wszExt.GetLength() > 4)
		wszExt.Truncate(4);
	auto lay = D2D::CreateSingleLine(wszExt, m_fmtFileExt.get(), rc.right - rc.left);
	if (lay) {
		lay->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
		DrawLayout(rc.left, rc.bottom - 16, lay.get(), 0xFFFFFF);
	}
}

void MessageView::DrawFileContent(const Row &row, const D2D1_RECT_F &rc)
{
	const Theme &th = CurTheme();
	ChatMessage &msg = *row.pMsg;
	FileInfo &f = *msg.file;
	MediaGeom g = GetMediaGeom(row, m_layoutWidth);
	(void)rc;

	// inspect visible files lazily (virus scan, preview)
	if (f.state == FileState::Waiting && !f.bRequested)
		RequestInspection(msg);

	float cx = (g.media.left + g.media.right) / 2, cy = (g.media.top + g.media.bottom) / 2;
	float fraction = (f.iSize > 0 && f.iTransferred > 0) ? (float)((double)f.iTransferred / f.iSize) : 0.0f;

	switch (msg.media) {
	case MediaLayout::Image:
		if (!f.bmp && !f.thumb.empty())
			m_rt->CreateBitmap(D2D1::SizeU(f.thumbW, f.thumbH), f.thumb.data(), f.thumbW * 4,
				D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), f.bmp.put());

		FillRoundRect(g.media, 6, 0x000000, th.bDark ? 0.3f : 0.06f);
		if (f.bmp) {
			// fit the picture into the media box (letterbox for very small/narrow images)
			float bw = (float)f.thumbW, bh = (float)f.thumbH;
			float s = std::min((g.media.right - g.media.left) / bw, (g.media.bottom - g.media.top) / bh);
			float dw = bw * s, dh = bh * s;
			D2D1_RECT_F dst = D2D1::RectF(cx - dw / 2, cy - dh / 2, cx + dw / 2, cy + dh / 2);

			com_ptr<ID2D1BitmapBrush> bb;
			if (SUCCEEDED(m_rt->CreateBitmapBrush(f.bmp.get(), bb.put()))) {
				bb->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
				bb->SetTransform(D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(dst.left, dst.top));
				m_rt->FillRoundedRectangle(D2D1::RoundedRect(dst, 6, 6), bb.get());
			}
		}
		break;

	case MediaLayout::ImagePlaceholder:
		{
			FillRoundRect(g.media, 6, th.textSecondary, th.bDark ? 0.25f : 0.18f);
			float bcy = cy - 8;
			FillCircle(cx, bcy, 26, 0x000000, 0.45f);

			CMStringW wszState;
			switch (f.state) {
			case FileState::Remote:
				DrawArrowDown(m_rt.get(), Brush(0xFFFFFF), cx, bcy, 9);
				wszState = f.iSize > 0 ? FormatFileSize(f.iSize) : CMStringW(TranslateT("Download"));
				break;
			case FileState::Downloading:
				DrawProgressRing(cx, bcy, 17, fraction, 0xFFFFFF);
				wszState.Format(L"%d%%", (int)(fraction * 100));
				break;
			default:
				DrawProgressRing(cx, bcy, 17, (GetTickCount() % 1000) / 1000.0f, 0xFFFFFF);
				wszState = TranslateT("Checking file...");
				SetTimer(m_hwnd, TIMER_AUDIO, 200, nullptr);   // animate while checking
				break;
			}

			auto lay = D2D::CreateSingleLine(wszState, m_fmtMeta.get(), g.media.right - g.media.left - 16);
			if (lay) {
				lay->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
				DrawLayout(g.media.left + 8, bcy + 34, lay.get(), th.text);
			}
		}
		break;

	case MediaLayout::Audio:
		{
			auto &player = AudioPlayer::Get();
			bool bCurrent = player.Current() == msg.hEvent;
			bool bPlaying = bCurrent && player.IsPlaying();
			double duration = (bCurrent && player.Duration() > 0) ? player.Duration() : f.duration;
			double pos = bCurrent ? player.Position() : 0;

			// play / pause button
			float bx = (g.button.left + g.button.right) / 2, by = (g.button.top + g.button.bottom) / 2;
			FillCircle(bx, by, 20, th.accent);
			if (bPlaying) {
				FillRect(D2D1::RectF(bx - 6, by - 7, bx - 2, by + 7), 0xFFFFFF);
				FillRect(D2D1::RectF(bx + 2, by - 7, bx + 6, by + 7), 0xFFFFFF);
			}
			else {
				com_ptr<ID2D1PathGeometry> geo;
				if (SUCCEEDED(D2D::Factory()->CreatePathGeometry(geo.put()))) {
					com_ptr<ID2D1GeometrySink> sink;
					if (SUCCEEDED(geo->Open(sink.put()))) {
						sink->BeginFigure(D2D1::Point2F(bx - 5, by - 8), D2D1_FIGURE_BEGIN_FILLED);
						sink->AddLine(D2D1::Point2F(bx + 8, by));
						sink->AddLine(D2D1::Point2F(bx - 5, by + 8));
						sink->EndFigure(D2D1_FIGURE_END_CLOSED);
						sink->Close();
						m_rt->FillGeometry(geo.get(), Brush(0xFFFFFF));
					}
				}
			}

			// progress bar with knob
			float barY = (g.bar.top + g.bar.bottom) / 2;
			FillRoundRect(D2D1::RectF(g.bar.left, barY - 1.5f, g.bar.right, barY + 1.5f), 1.5f, th.textSecondary, 0.35f);
			float p = (duration > 0) ? (float)std::min(1.0, pos / duration) : 0.0f;
			float kx = g.bar.left + (g.bar.right - g.bar.left) * p;
			FillRoundRect(D2D1::RectF(g.bar.left, barY - 1.5f, kx, barY + 1.5f), 1.5f, th.accent);
			FillCircle(kx, barY, 6, th.accent);

			CMStringW wszTime = (bCurrent && pos > 0) ? FormatDuration(pos) : (duration > 0 ? FormatDuration(duration) : CMStringW(L"--:--"));
			auto lay = D2D::CreateSingleLine(wszTime, m_fmtMeta.get(), 80);
			DrawLayout(g.bar.left, barY + 8, lay.get(), th.textSecondary);
		}
		break;

	default: // generic file card
		{
			FillRoundRect(g.media, 6, 0x000000, th.bDark ? 0.18f : 0.05f);
			DrawFileIcon(g.button, f);

			float tx = g.button.right + 12, tr = g.bar.left - 6;
			auto layName = D2D::CreateSingleLine(f.check.wszDisplayName, m_fmtFileName.get(), tr - tx);
			DrawLayout(tx, g.media.top + 10, layName.get(), th.text);

			CMStringW wszSub = FormatFileSize(f.iSize);
			auto add = [&](const wchar_t *p) { if (!wszSub.IsEmpty()) wszSub += L" \x00B7 "; wszSub += p; };
			switch (f.state) {
			case FileState::Remote:      add(TranslateT("Click to download")); break;
			case FileState::Downloading: add(CMStringW(FORMAT, L"%d%%", (int)(fraction * 100))); break;
			case FileState::Waiting:
			case FileState::Checking:    add(TranslateT("Checking file...")); break;
			case FileState::Missing:     add(TranslateT("File not available")); break;
			case FileState::Ready:
				if (f.check.risk == FileRisk::Blocked)        add(TranslateT("Blocked"));
				else if (f.check.risk == FileRisk::Dangerous) add(TranslateT("Potentially dangerous"));
				break;
			}
			auto laySub = D2D::CreateSingleLine(wszSub, m_fmtMeta.get(), tr - tx);
			DrawLayout(tx, g.media.top + 32, laySub.get(), ((int)f.check.risk >= (int)FileRisk::Dangerous) ? th.error : th.textSecondary);

			float sx = (g.bar.left + g.bar.right) / 2, sy = (g.bar.top + g.bar.bottom) / 2;
			if (f.state == FileState::Remote) {
				m_rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), 14, 14), Brush(th.textSecondary, 0.6f), 1.5f);
				DrawArrowDown(m_rt.get(), Brush(th.textSecondary), sx, sy, 6);
			}
			else if (f.state == FileState::Downloading)
				DrawProgressRing(sx, sy, 12, fraction, th.accent);
			else if (f.state == FileState::Waiting || f.state == FileState::Checking) {
				DrawProgressRing(sx, sy, 12, (GetTickCount() % 1000) / 1000.0f, th.textSecondary);
				SetTimer(m_hwnd, TIMER_AUDIO, 200, nullptr);
			}
		}
		break;
	}

	if (msg.reasonLayout)
		DrawLayout(g.reason.left, g.reason.top, msg.reasonLayout.get(), th.error);
	if (msg.layout && msg.textH > 0)
		DrawLayout(g.caption.left, g.caption.top, msg.layout.get(), th.text);
}

bool MessageView::OnFileClick(const Row &row, float x, float yContent)
{
	ChatMessage &msg = *row.pMsg;
	FileInfo &f = *msg.file;
	MediaGeom g = GetMediaGeom(row, m_layoutWidth);
	if (!PtIn(g.media, x, yContent))
		return false;

	switch (f.state) {
	case FileState::Remote:
		StartDownload(msg, OFD_DOWNLOAD);
		return true;

	case FileState::Missing:
		ReportNotice(TranslateT("The file does not exist (any more)."));
		return true;

	case FileState::Ready:
		break;

	default:
		return true;   // transfer or check still running
	}

	switch (msg.media) {
	case MediaLayout::Image:
		if (auto *pWnd = CMainWindow::Get())
			ImageViewer::Open(pWnd->GetHwnd(), m_pSession ? m_pSession->hContact : 0, msg);
		return true;

	case MediaLayout::Audio:
		{
			auto &player = AudioPlayer::Get();
			D2D1_RECT_F bar = g.bar;
			bar.top -= 8; bar.bottom += 8;
			if (player.Current() == msg.hEvent && PtIn(bar, x, yContent))
				player.Seek((x - g.bar.left) / std::max(1.0f, g.bar.right - g.bar.left));
			else if (PtIn(g.button, x, yContent))
				player.Toggle(msg.hEvent, f.wszLocalPath);
			Invalidate();
		}
		return true;

	default:
		SafeOpenFile(m_hwnd, f.wszLocalPath, f.check, msg.bOutgoing);
		return true;
	}
}
