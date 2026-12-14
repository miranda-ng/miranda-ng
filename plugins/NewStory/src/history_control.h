#ifndef __history_control_h__
#define __history_control_h__

#define NEWSTORYLIST_CLASS "NewstoryList"

struct NewstoryListData;

class NSWebPage : public document_container
{
	typedef std::map<std::wstring, uint_ptr> images_map;

	mir_cs m_csImages;
	images_map m_images;
	fonts_map  m_fonts;

	HDC m_tmp_hdc;

	NewstoryListData &ctrl;

	std::string resolve_color(const std::string &color) const;
	uint_ptr	get_image(LPCWSTR url_or_path, bool redraw_on_ready);

	void get_viewport(litehtml::position &) const override;
	void import_css(std::string &text, const std::string &url, std::string &baseurl) override;
	void on_anchor_click(const char *url, const element::ptr &el) override;
	void set_base_url(const char *base_url) override;
	void set_caption(const char *caption) override;
	void set_cursor(const char *cursor) override;

	void draw_image(uint_ptr hdc, const background_layer &layer, uint_ptr image_id, const clipping *clip) override;
	void get_img_size(uint_ptr img, size &sz);

	// document_container members
	uint_ptr create_font(const font_description &descr, const document *doc, font_metrics *fm) override;
	void delete_font(uint_ptr hFont) override;
	const char* get_default_font_name() const override;
	pixel_t get_default_font_size() const override;
	
	void draw_text(uint_ptr hdc, const char *text, const draw_text_opt &opt) override;
	pixel_t text_width(const char *text, uint_ptr hFont) override;
	void transform_text(std::string &text, text_transform tt) override;

	void draw_borders(uint_ptr hdc, const borders &borders, const position &draw_pos, bool root, const clipping *clip) override;
	void draw_ellipse(HDC hdc, int x, int y, int width, int height, web_color color, int line_width);
	void draw_list_marker(uint_ptr hdc, const list_marker &marker, const clipping *clip) override;
	void draw_solid_fill(uint_ptr, const background_layer &, const web_color &, const clipping *clip) override;

	void draw_linear_gradient(uint_ptr, const background_layer &, const background_layer::linear_gradient &, const clipping *clip) override;
	void draw_radial_gradient(uint_ptr, const background_layer &, const background_layer::radial_gradient &, const clipping *clip) override;
	void draw_conic_gradient(uint_ptr, const background_layer &, const background_layer::conic_gradient &, const clipping *clip) override;

	void draw_combobox_marker(uint_ptr hdc, const position &pos, const web_color &color, const clipping *clip) override;
	void draw_checkbox_marker(uint_ptr hdc, const position &pos, const web_color &color, const clipping *clip) override;

	void fill_ellipse(HDC hdc, int x, int y, int width, int height, web_color color);
	void fill_rect(HDC hdc, int x, int y, int width, int height, web_color color);

	pixel_t pt_to_px(float pt) const override;

	void     add_image(LPCWSTR url, uint_ptr img);
	uint_ptr load_image(const std::string &src, const std::string &baseurl, bool redraw_on_ready) override;
	void     get_image_size(uint_ptr image_id, size &sz) override;

	element::ptr create_element(const char *tag_name, const string_map &attributes, const document::ptr &doc) override;
	void get_media_features(media_features &media) const override;
	void get_language(std::string &language, std::string &culture) const override;
	void link(const document::ptr &doc, const element::ptr &el) override;

	void on_mouse_event(const litehtml::element::ptr &, litehtml::mouse_event) override {}

	void clear_images();

public:
	NSWebPage(NewstoryListData &_1);
	~NSWebPage();

	Bitmap* find_image(const wchar_t *pwszUrl);
	Bitmap* load_image(const wchar_t *pwszUrl, ItemData *pItem);

	void draw();
};

struct NewstoryListData : public MZeroedObject
{
	NewstoryListData(HWND);
	~NewstoryListData();

	mir_cs m_csItems;
	HistoryArray items;
	std::map<std::string, HICON> m_protoIcons;

	int scrollTopItem; // topmost item
	int scrollTopPixel; // y coord of topmost item, this should be negative or zero
	int caret;
	int selStart = -1;
	int cachedMaxTopItem; // the largest ID of top item to avoid empty space
	int cachedMaxTopPixel;
	int cachedWindowWidth = -1, cachedWindowHeight = -1;
	int cachedMaxDrawnItem = -1;
	int cachedScrollbarPos = -1, cachedScrollbarMax = -1;
	int totalCount;
	int iLineHeigth;

	RECT rcLastPaint;
	MCONTACT m_hContact = INVALID_CONTACT_ID;

	bool bWasShift, bSortAscending, bWasAtBottom, bReadOnly;

	HWND m_hwnd;
	HWND hwndEditBox;

	CTimer redrawTimer;
	CSrmmBaseDialog *pMsgDlg = nullptr;

	NSWebPage webPage;
	simpledib::dib dib;

	void      OnContextMenu(int index, POINT pt);
	void      OnResize();
	
	void      onTimer_Draw(CTimer *pTimer);

	void      AddChatEvent(SESSION_INFO *si, const LOGINFO *lin);
	void      AddEvent(MCONTACT hContact, MEVENT hFirstEvent, int iCount, bool bNew = false);
	void      AddResults(const OBJLIST<SearchResult> &results);
	void      AddSelection(int iFirst, int iLast);
	bool      AtBottom(void) const;
	bool      AtTop(void) const;
	void      BeginEditItem();
	void      CalcBottom();
	void      Clear();
	void      ClearSelection(int iFirst, int iLast);
	void      Copy(bool bTextOnly = false);
	void      CopyPath();
	void      CopyUrl();
	void      DeleteItems(void);
	void      DeliverEvent(MCONTACT hContact, MEVENT hEvent);
	void      Download(int iOptions);
	void      EndEditItem(bool bAccept);
	void      EnsureVisible(int item);
	void      EventUp();
	void      EventDown();
	void      EventPageUp();
	void      EventPageDown();
	int       FindNext(const wchar_t *pwszText);
	int       FindPrev(const wchar_t *pwszText);
	void      FixScrollPosition(bool bForce = false);
	CMStringW GatherSelected(bool bTextOnly);
	CMStringA GatherSelectedRtf();
	ItemData* GetItem(int idx) const;
	int       GetItemFromPixel(int yPos);
	int       GetItemHeight(int index);
	int       GetItemHeight(ItemData *pItem);
	bool      HasSelection() const;
	void      HitTotal(int yCurr, int yTotal);
	void      LineUp(int iCount = 1);
	void      LineDown(int iCount = 1);
	ItemData* LoadItem(int idx);
	void      MarkRead(ItemData *pItem);
	void      OpenFolder();
	void      OpenUrl();
	void      PageUp();
	void      PageDown();
	void      EvictDocs();
	void      Paint(simpledib::dib &dib);
	void      Quote();
	void      RecalcScrollBar();
	void      RemoteRead(MCONTACT hContact, MEVENT hEvent);
	void      Reply();
	void      ScheduleDraw();
	void      ScrollBottom();
	void      ScrollDown(int deltaY);
	void      ScrollTop();
	void      ScrollUp(int deltaY);
	void      SetCaret(int idx, bool bEnsureVisible = true);
	void      SetPos(int pos);
	void      SetSelection(int iFirst, int iLast);
	void      ToggleBookmark();
	void      ToggleSelection(int iFirst, int iLast);
	void      TryUp(int iCount);
};

void InitNewstoryControl();

INT_PTR SvcFileReady(WPARAM wParam, LPARAM);

#endif // __history_control_h__
