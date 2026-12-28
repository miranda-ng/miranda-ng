/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - main window (one window for all chats, like modern chat apps)
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#pragma once

class CMainWindow
{
	HWND m_hwnd = nullptr;

	ChatListView m_list;
	HeaderBar    m_header;
	MessageView  m_view;
	Composer     m_composer;

	std::vector<std::unique_ptr<ChatSession>> m_sessions;
	ChatSession *m_pActive = nullptr;

	bool m_bSplitDrag = false;
	int  m_iSplitDragOffset = 0;

	static LRESULT CALLBACK StaticWndProc(HWND, UINT, WPARAM, LPARAM);
	static LRESULT GuardedWndProc(void *ctx, HWND, UINT, WPARAM, LPARAM);
	LRESULT WndProc(UINT msg, WPARAM wParam, LPARAM lParam);

	CMainWindow() = default;
	bool Create();
	void SetFileDropEnabled(bool bEnabled);
	void OnFileDrop(HDROP hDrop);

	int  SidebarWidthPx() const;

public:
	static CMainWindow* Get();              // nullptr if not open
	static CMainWindow* GetOrCreate();
	static void DestroyInstance();
	static bool RegisterWndClass();
	static void UnregisterWndClass();

	HWND GetHwnd() const { return m_hwnd; }
	MessageView& View() { return m_view; }
	bool IsForeground() const;

	// sessions
	const std::vector<std::unique_ptr<ChatSession>>& Sessions() const { return m_sessions; }
	ChatSession* FindSession(MCONTACT hContact) const;
	ChatSession* OpenSession(MCONTACT hContact, bool bActivate);
	ChatSession* GetActive() const { return m_pActive; }
	void Activate(ChatSession *pSession);
	void CloseSession(ChatSession *pSession);
	void NotifyIncoming(const wchar_t *pwszSender);

	// actions triggered by the child windows
	void SendText(const wchar_t *pwszText);
	void InsertText(const wchar_t *pwszText, bool bQuote);
	void SwitchSession(int iDir);   // Ctrl+Tab / Ctrl+Shift+Tab
	void BeginSplitDrag();
	void OnComposerTyping();
	void ShowContactMenu(MCONTACT hContact, int x, int y);
	void Layout();
	void ApplyOptions();

	// events (already in the UI thread)
	void OnEventAdded(MCONTACT hContact, MEVENT hEvent);
	void OnEventEdited(MCONTACT hContact, MEVENT hEvent);
	void OnEventDeleted(MCONTACT hContact, MEVENT hEvent);
	void OnDelivered(MCONTACT hContact, MEVENT hEvent);
	void OnRemoteRead(MCONTACT hContact, MEVENT hEvent);
	void OnTyping(MCONTACT hContact, int iSeconds);
	void OnAck(const NgAck &ack);
	void OnContactChanged(MCONTACT hContact);
	void OnAvatarChanged(MCONTACT hContact);
	void OnMediaResult(MediaResult &res);
};

// main.cpp
ChatSession* FindSessionForContact(MCONTACT hContact);
