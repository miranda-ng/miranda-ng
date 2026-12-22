/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - custom-drawn areas of the main window
//
//   +----------------+------------------------------------+
//   | ChatListView   | HeaderBar                          |
//   |  (search,      +------------------------------------+
//   |   chats)       | MessageView (bubbles)              |
//   |                |                                    |
//   |                +------------------------------------+
//   |                | Composer (Eingabe + Senden)        |
//   +----------------+------------------------------------+
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#pragma once

/////////////////////////////////////////////////////////////////////////////////////////
// chat list on the left ("tabs")

class ChatListView : public D2DWindow
{
	HWND   m_hwndSearch = nullptr;
	HFONT  m_hSearchFont = nullptr;
	HBRUSH m_hSearchBrush = nullptr;

	std::vector<ChatSession*> m_items;   // filtered and sorted
	float  m_scroll = 0;
	int    m_iHover = -1;
	bool   m_bHoverClose = false;

	com_ptr<IDWriteTextFormat> m_fmtTitle, m_fmtName, m_fmtPreview, m_fmtTime, m_fmtBadge;

	float ContentTop() const;
	float MaxScroll() const;
	int   HitTest(float x, float y, bool *pbClose = nullptr) const;
	void  UpdateSearchControl();
	void  CreateFormats();

protected:
	void OnDeviceLost() override;
	void OnRender(ID2D1RenderTarget *rt, const D2D1_SIZE_F &size) override;
	LRESULT WndProc(UINT msg, WPARAM wParam, LPARAM lParam) override;
	const char* Name() const override { return "ChatListView"; }

public:
	~ChatListView();

	bool Init(HWND hwndParent);
	void Refresh();                       // re-read, sort and filter the sessions
	void EnsureVisible(ChatSession *pSession);
	void ApplyTheme();
};

/////////////////////////////////////////////////////////////////////////////////////////
// header above the message log (avatar, name, status / "typing...", buttons)

class HeaderBar : public D2DWindow
{
	enum { BTN_NONE = -1, BTN_HISTORY, BTN_MENU, BTN_COUNT };
	int m_iHoverBtn = BTN_NONE;

	com_ptr<IDWriteTextFormat> m_fmtName, m_fmtStatus;

	D2D1_RECT_F ButtonRect(int idx, const D2D1_SIZE_F &size) const;
	void DrawButtonIcon(int idx, const D2D1_RECT_F &rc);

protected:
	void OnDeviceLost() override;
	void OnRender(ID2D1RenderTarget *rt, const D2D1_SIZE_F &size) override;
	LRESULT WndProc(UINT msg, WPARAM wParam, LPARAM lParam) override;
	const char* Name() const override { return "HeaderBar"; }
};

/////////////////////////////////////////////////////////////////////////////////////////
// message log

class MessageView : public D2DWindow
{
	// one row of the log: day separator or message
	struct Row
	{
		ChatMessage *pMsg;         // nullptr = day separator
		time_t       day;
		float        y, h;         // position in DIP (content coordinates)
		bool         bFirstInGroup;
	};

	ChatSession *m_pSession = nullptr;
	std::vector<Row> m_rows;
	float m_contentH = 0;
	float m_layoutWidth = -1;
	bool  m_bLayoutDirty = true;

	float m_scroll = 0;              // current position (top, DIP)
	float m_scrollTarget = 0;        // target for smooth scrolling
	bool  m_bStickToBottom = true;
	bool  m_bLoadingOlder = false;

	// scrollbar
	bool  m_bThumbHover = false, m_bThumbDrag = false;
	float m_dragStartY = 0, m_dragStartScroll = 0;
	uint32_t m_dwLastScrollTick = 0;

	// "jump to bottom" button
	bool  m_bJumpHover = false;
	int   m_iNewBelow = 0;

	// text selection (positions inside ChatMessage::wszText)
	struct SelPoint
	{
		ChatMessage *msg = nullptr;
		UINT32 pos = 0;
	};
	SelPoint m_selAnchor, m_selFocus;
	bool  m_bSelecting = false, m_bSelMoved = false;
	POINT m_ptDown = {};
	float m_selAutoScroll = 0;      // DIP per tick while dragging above/below the view

	// briefly highlighted message (after jumping to a quoted message)
	ChatMessage *m_pFlash = nullptr;

	com_ptr<IDWriteTextFormat> m_fmtText, m_fmtTextItalic, m_fmtMeta, m_fmtDay, m_fmtEmptyTitle, m_fmtEmpty;
	com_ptr<IDWriteTextFormat> m_fmtSmall, m_fmtFileName, m_fmtFileExt, m_fmtQuoteAuthor, m_fmtQuote;
	com_ptr<ID2D1SolidColorBrush> m_linkBrush;   // drawing effect for links (bound to the render target)
	com_ptr<ID2D1BitmapBrush> m_patternBrush;    // subtle background pattern
	CMStringW m_wszHoverUrl;

	void  CreateFormats();
	void  EnsureLayout(float width);
	void  LayoutMessage(ChatMessage &msg, float maxBubble);
	float MaxScroll() const;
	void  SetScroll(float pos, bool bAnimate);
	void  OnScrolled();
	D2D1_RECT_F BubbleRect(const Row &row, float width) const;
	D2D1_RECT_F ThumbRect(const D2D1_SIZE_F &size) const;
	D2D1_RECT_F JumpButtonRect(const D2D1_SIZE_F &size) const;
	const Row* RowFromPoint(float x, float yView) const;
	bool  LinkFromPoint(float x, float yView, CMStringW &wszUrl) const;

	void  DrawBubble(const Row &row, float width);
	void  DrawMeta(const ChatMessage &msg, const D2D1_RECT_F &rc, bool bOverlay);

	// files (images, audio, other files)
	struct MediaGeom
	{
		D2D1_RECT_F media, button, bar, reason, caption;
	};
	void  LayoutFileMessage(ChatMessage &msg, float maxBubble);
	MediaGeom GetMediaGeom(const Row &row, float width) const;
	void  DrawFileContent(const Row &row, const D2D1_RECT_F &rc);
	void  DrawProgressRing(float cx, float cy, float r, float fraction, uint32_t color);
	void  DrawFileIcon(const D2D1_RECT_F &rc, const FileInfo &f);
	bool  OnFileClick(const Row &row, float x, float yContent);
	void  RequestInspection(ChatMessage &msg);
	void  StartDownload(ChatMessage &msg, int iCommand);
	void  DrawDayChip(const Row &row, float width);
	void  DrawTicks(float x, float y, MsgState state, uint32_t color);
	void  ShowContextMenu(int x, int y);
	void  EnsureDeviceResources();

	// text selection
	bool  TextOrigin(const Row &row, float width, D2D1_POINT_2F &pt) const;
	int   RowIndexOf(const ChatMessage *pMsg) const;
	bool  HitTextPos(float x, float yContent, bool bClamp, SelPoint &out) const;
	bool  OrderedSelection(SelPoint &start, SelPoint &end) const;
	bool  GetSelRange(const ChatMessage *pMsg, UINT32 &s, UINT32 &e) const;
	void  DrawSelection(const ChatMessage &msg, const D2D1_POINT_2F &origin);
	void  SelectWord(const SelPoint &pt);
	void  ValidateSelection();

	// quotes
	void  LayoutQuote(ChatMessage &msg, float textMax, float &quoteW);
	D2D1_RECT_F QuoteRect(const Row &row, float width) const;
	void  DrawQuote(const ChatMessage &msg, const D2D1_RECT_F &rc);
	void  JumpToMessage(MEVENT hEvent);
	CMStringW MetaText(const ChatMessage &msg) const;

protected:
	void OnDeviceLost() override;
	void OnRender(ID2D1RenderTarget *rt, const D2D1_SIZE_F &size) override;
	LRESULT WndProc(UINT msg, WPARAM wParam, LPARAM lParam) override;
	const char* Name() const override { return "MessageView"; }

public:
	void SetSession(ChatSession *pSession);
	ChatSession* GetSession() const { return m_pSession; }

	void Rebuild(bool bKeepBottom);       // after adding/removing messages
	void ScrollToBottom(bool bAnimate);
	bool IsAtBottom() const;
	void OnNewIncoming();                 // counter for the "jump to bottom" button
	void InvalidateAllLayouts();
	void SaveScrollPos();
	void ScrollPage(int iDir);            // PgUp/PgDn forwarded from the input box

	bool HasSelection() const;
	CMStringW GetSelectedText() const;
	bool CopySelection();
	void ClearSelection();
	void SelectAll();
};

/////////////////////////////////////////////////////////////////////////////////////////
// full size image viewer (popup over the main window)

class ImageViewer : public D2DWindow
{
	static ImageViewer *s_pInstance;

	MCONTACT  m_hContact = 0;
	MEVENT    m_hEvent = 0;
	CMStringW m_wszPath;
	FileCheck m_check;
	bool      m_bOutgoing = false;
	bool      m_bFullLoaded = false;
	bool      m_bCloseHover = false;

	std::vector<uint8_t> m_pixels;
	UINT      m_w = 0, m_h = 0;
	com_ptr<ID2D1Bitmap> m_bmp;
	com_ptr<IDWriteTextFormat> m_fmtTitle, m_fmtHint;

	D2D1_RECT_F ImageRect(const D2D1_SIZE_F &size) const;
	D2D1_RECT_F CloseRect(const D2D1_SIZE_F &size) const;
	void ShowMenu(int x, int y);

protected:
	void OnDeviceLost() override;
	void OnRender(ID2D1RenderTarget *rt, const D2D1_SIZE_F &size) override;
	LRESULT WndProc(UINT msg, WPARAM wParam, LPARAM lParam) override;
	const char* Name() const override { return "ImageViewer"; }

public:
	static void Open(HWND hwndOwner, MCONTACT hContact, const ChatMessage &msg);
	static void Close();
	static void OnMediaResult(MediaResult &res);
};

/////////////////////////////////////////////////////////////////////////////////////////
// input area at the bottom

class Composer : public D2DWindow
{
	HWND   m_hwndEdit = nullptr;
	HFONT  m_hFont = nullptr;
	HBRUSH m_hBrush = nullptr;
	int    m_iLines = 1;
	bool   m_bSendHover = false;
	bool   m_bSwallowPasteChar = false;   // Ctrl+V was already handled in WM_KEYDOWN
	bool   m_bEmojiHover = false;

	// colour emoji drawn over the EDIT control (GDI can only draw them in black and white)
	bool   m_bHasEmoji = false;
	bool   m_bOverlayUnavailable = false;
	float  m_overlayEm = 0;
	com_ptr<ID2D1DCRenderTarget> m_dcrt;
	com_ptr<IDWriteTextFormat> m_fmtOverlay;
	void   PaintColorEmoji();
	void   UpdateHasEmoji();

	com_ptr<IDWriteTextFormat> m_fmtHint;

	static LRESULT CALLBACK EditSubclassProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
	static LRESULT EditSubclassImpl(void *ctx, HWND, UINT, WPARAM, LPARAM);

	D2D1_RECT_F SendButtonRect(const D2D1_SIZE_F &size) const;
	D2D1_RECT_F EmojiButtonRect(const D2D1_SIZE_F &size) const;
	void DrawSmileyIcon(float cx, float cy, uint32_t color);
	void OpenEmojiPicker();
	D2D1_RECT_F InputRect(const D2D1_SIZE_F &size) const;
	void PositionEdit();
	void UpdateHeight();

protected:
	void OnDeviceLost() override;
	void OnRender(ID2D1RenderTarget *rt, const D2D1_SIZE_F &size) override;
	LRESULT WndProc(UINT msg, WPARAM wParam, LPARAM lParam) override;
	const char* Name() const override { return "Composer"; }

public:
	~Composer();

	static void CleanTempFiles();   // images that were pasted for sending

	bool Init(HWND hwndParent);
	void ApplyTheme();
	HWND GetEditHwnd() const { return m_hwndEdit; }

	CMStringW GetText() const;
	void SetText(const wchar_t *pwszText);
	void InsertText(const wchar_t *pwszText, bool bFocus = true);
	void Focus();
	void DoSend();

	int  GetDesiredHeightPx() const;     // depends on the number of lines
};
