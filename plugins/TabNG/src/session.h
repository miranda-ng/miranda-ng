/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - chat session (one entry of the left list) and message model
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#pragma once

enum class MsgState
{
	None,       // incoming / unknown
	Pending,    // handed over to the protocol, ACK pending
	Sent,       // ACK received, stored in the database
	Delivered,  // server reports delivery (ME_DB_EVENT_DELIVERED)
	Read,       // read by the other side ("RemoteRead")
	Failed      // error or timeout
};

struct LinkRange
{
	UINT32 start, length;
};

enum class FileState
{
	Remote,       // cloud file, not downloaded yet
	Downloading,  // transfer running
	Waiting,      // local file present, content not inspected yet
	Checking,     // inspection / virus scan running
	Ready,        // inspected, see FileInfo::check
	Missing       // transfer finished, but the local file is gone
};

// how a file message is laid out in the log
enum class MediaLayout { None, Image, ImagePlaceholder, Audio, Generic };

struct FileInfo
{
	CMStringW wszName;           // as sent by the other side (untrusted!)
	CMStringW wszLocalPath;
	int64_t   iSize = -1, iTransferred = -1;
	bool      bOffline = false, bCompleted = false;
	FileState state = FileState::Waiting;
	FileCheck check;             // name check until the content was inspected
	bool      bRequested = false;

	// image preview (32bpp PBGRA) and its Direct2D bitmap (bound to the MessageView target)
	std::vector<uint8_t> thumb;
	UINT      thumbW = 0, thumbH = 0;
	com_ptr<ID2D1Bitmap> bmp;

	double    duration = 0;      // audio, seconds

	void TakeResultsFrom(FileInfo &old);
};

struct ChatMessage
{
	MEVENT    hEvent = 0;
	int       iSendId = 0;          // only for pending messages
	uint32_t  dwSendTick = 0;
	bool      bOutgoing = false;
	bool      bSystem = false;      // displayed centred (status messages etc.)
	bool      bUnread = false;
	bool      bEdited = false;
	time_t    ts = 0;
	MsgState  state = MsgState::None;
	CMStringW wszText;           // message text or caption of a file
	CMStringW wszError;
	CMStringW wszSender;         // author of an incoming group chat message
	std::unique_ptr<FileInfo> file;

	// layout cache (managed by MessageView)
	com_ptr<IDWriteTextLayout> layout;
	com_ptr<IDWriteTextLayout> senderLayout;
	float senderH = 0;              // height of the author line above the text

	// quoted message ("> quote #id" of Threema or DBEVENTINFO::szReplyId)
	CMStringA szQuoteId;            // server id of the quoted message, empty = no quote
	MEVENT    hQuoted = 0;          // quoted event, 0 = not found in the database
	CMStringW wszQuoteAuthor;
	CMStringW wszQuoteText;
	com_ptr<IDWriteTextLayout> quoteAuthorLayout, quoteTextLayout;
	float quoteH = 0;               // height of the quote box incl. the gap below it
	std::vector<LinkRange> links;
	float layoutMaxWidth = -1;      // width the layout was created for
	float bubbleW = 0, bubbleH = 0; // bubble size in DIP
	float textW = 0, textH = 0;
	bool  bMetaInline = true;       // timestamp fits into the last text line
	MediaLayout media = MediaLayout::None;
	float mediaW = 0, mediaH = 0;   // size of the image / card inside the bubble
	com_ptr<IDWriteTextLayout> reasonLayout;  // warning text below a file card

	void InvalidateLayout() { layout.reset(); senderLayout.reset(); reasonLayout.reset(); quoteAuthorLayout.reset(); quoteTextLayout.reset(); layoutMaxWidth = -1; }
	void FindLinks();
};

class ChatSession
{
	MEVENT m_hOldest = 0;            // oldest loaded event
	bool   m_bHistoryComplete = false;

	// read receipt of the other side: last own event read ("RemoteRead") and its time
	MEVENT m_hRemoteRead = 0;
	time_t m_tRemoteRead = 0;
	void   ApplyRemoteRead();

	std::unique_ptr<ChatMessage> CreateFromEvent(MEVENT hEvent);
	void ResolveQuote(ChatMessage &msg, const char *szModule);

public:
	explicit ChatSession(MCONTACT hContact);
	~ChatSession();

	const MCONTACT hContact;
	const bool bGroupChat;          // chat room handled by the chat API of the core
	std::vector<std::unique_ptr<ChatMessage>> messages; // sorted chronologically

	int       iUnread = 0;
	time_t    tLastActivity = 0;
	bool      bTyping = false;      // the other side is typing
	uint32_t  dwTypingUntil = 0;    // GetTickCount() timestamp
	bool      bSelfTyping = false;  // we have sent PROTOTYPE_SELFTYPING_ON
	uint32_t  dwLastKey = 0;
	CMStringW wszDraft;             // draft kept when switching between chats
	float     fScrollFromBottom = 0;// remembered scroll position (distance to the end)

	CMStringW GetName() const;
	CMStringW GetStatusText() const;
	CMStringW GetPreview() const;
	bool      CanSend() const;
	bool      HasMoreHistory() const { return !m_bHistoryComplete; }

	void         LoadInitial(int iCount);
	int          LoadOlder(int iCount);  // returns the number of newly loaded messages
	ChatMessage* AddEvent(MEVENT hEvent);
	bool         UpdateEvent(MEVENT hEvent);
	bool         RemoveEvent(MEVENT hEvent);
	ChatMessage* FindEvent(MEVENT hEvent);
	ChatMessage* FindOrLoadEvent(MEVENT hEvent, int iMaxLoad);   // loads older history if needed
	ChatMessage* FindSendId(int iSendId);
	bool         Contains(const ChatMessage *pMsg) const;
	bool         ApplyMediaResult(MediaResult &res);   // true if a message was updated

	ChatMessage* Send(const wchar_t *pwszText);
	bool         Resend(ChatMessage *pMsg);
	bool         OnAck(const NgAck &ack);
	bool         CheckTimeouts();
	void         SetDelivered(MEVENT hEvent);
	void         SetRemoteRead(MEVENT hEvent);
	void         MarkAllRead();

	void SendTyping(bool bOn);
	void SaveDraft();
	void LoadDraft();
};
