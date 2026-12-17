/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - text smileys -> emoji, emoji picker
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#pragma once

// Replaces a text smiley (":)", ":-D", "<3" ...) directly in front of the caret of an EDIT
// control. Called before a space, Enter or punctuation mark is inserted, so the user can
// still type ":Daniel" or URLs. Users who do not want this can switch it off in the
// options (bEmojiReplace). Returns true if something was replaced.
bool Emoji_ReplaceBeforeCaret(HWND hwndEdit);

// length (UTF-16 units) of an emoji sequence starting at p, 0 if there is no emoji;
// handles surrogate pairs, VS16, skin tones, ZWJ sequences, keycaps and flags
int Emoji_ClusterLength(const wchar_t *p, int cch);

// replaces a smiley at the very end of a text (the last word when sending)
CMStringW Emoji_ReplaceTrailing(const wchar_t *pwszText);

// recently used emoji (stored in the database, newest first)
void Emoji_AddRecent(const wchar_t *pwszEmoji);
std::vector<CMStringW> Emoji_GetRecent();

/////////////////////////////////////////////////////////////////////////////////////////
// emoji picker (popup above the smiley button of the composer)

class Composer;

class EmojiPicker : public D2DWindow
{
	static EmojiPicker *s_pInstance;
	static uint32_t s_dwClosedTick;

	Composer *m_pComposer = nullptr;
	int   m_iTab = 0;              // 0 = recently used, 1.. = categories
	float m_scroll = 0;
	int   m_iHover = -1, m_iHoverTab = -1;
	std::vector<CMStringW> m_recent;

	com_ptr<IDWriteTextFormat> m_fmtEmoji, m_fmtTab, m_fmtTitle, m_fmtEmpty;

	int  ItemCount() const;
	const wchar_t* Item(int idx) const;
	D2D1_RECT_F GridRect(const D2D1_SIZE_F &size) const;
	D2D1_RECT_F CellRect(int idx, const D2D1_SIZE_F &size) const;
	D2D1_RECT_F TabRect(int tab, const D2D1_SIZE_F &size) const;
	int  TabCount() const;
	int  HitItem(float x, float y) const;
	int  HitTab(float x, float y) const;
	float MaxScroll() const;

protected:
	void OnDeviceLost() override;
	void OnRender(ID2D1RenderTarget *rt, const D2D1_SIZE_F &size) override;
	LRESULT WndProc(UINT msg, WPARAM wParam, LPARAM lParam) override;
	const char* Name() const override { return "EmojiPicker"; }

public:
	// opens the picker above ptAnchor (screen coordinates, bottom left of the button) or closes it
	static void Toggle(Composer *pComposer, HWND hwndOwner, POINT ptAnchor);
	static void Close();
};
