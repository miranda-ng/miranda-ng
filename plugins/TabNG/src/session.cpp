/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - chat session and message model
//
// Send flow as in TabSRMM (sendqueue.cpp): PSS_MESSAGE -> ACK -> event into the DB.
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

#define SEND_TIMEOUT_MS  60000
#define TYPING_IDLE_MS    5000

/////////////////////////////////////////////////////////////////////////////////////////
// simple URL detection for clickable links

static bool IsUrlChar(wchar_t c)
{
	return c > 32 && !wcschr(L"<>\"'`{}|\\^[]", c);
}

void ChatMessage::FindLinks()
{
	static const wchar_t *prefixes[] = { L"https://", L"http://", L"ftp://", L"mailto:", L"www." };

	links.clear();
	const wchar_t *p = wszText.c_str();
	int len = wszText.GetLength();

	for (int i = 0; i < len; i++) {
		if (i > 0 && IsUrlChar(p[i - 1]))
			continue; // only at the start of a word

		for (auto *pref : prefixes) {
			size_t plen = wcslen(pref);
			if (_wcsnicmp(p + i, pref, plen))
				continue;

			int end = i;
			while (end < len && IsUrlChar(p[end]))
				end++;

			// trailing punctuation is not part of the link
			while (end > i && wcschr(L".,;:!?)", p[end - 1]))
				end--;

			if (end - i > (int)plen) {
				links.push_back({ (UINT32)i, (UINT32)(end - i) });
				i = end;
			}
			break;
		}
	}
}

/////////////////////////////////////////////////////////////////////////////////////////

ChatSession::ChatSession(MCONTACT _hContact) :
	hContact(_hContact),
	bGroupChat(Contact::IsGroupChat(_hContact))
{
	tLastActivity = time(0);
	LoadDraft();
}

ChatSession::~ChatSession()
{
	if (bSelfTyping)
		SendTyping(false);
}

CMStringW ChatSession::GetName() const
{
	return Clist_GetContactDisplayName(hContact);
}

CMStringW ChatSession::GetStatusText() const
{
	int iStatus = Contact::GetStatus(hContact);
	return Clist_GetStatusModeDescription(iStatus, 0);
}

CMStringW ChatSession::GetPreview() const
{
	for (auto it = messages.rbegin(); it != messages.rend(); ++it) {
		auto &msg = **it;
		if (msg.bSystem)
			continue;

		CMStringW wszText(msg.wszText);
		if (msg.file) {
			switch (msg.file->check.kind) {
			case FileKind::Image:
				wszText = CMStringW(L"\U0001F4F7 ") + (msg.wszText.IsEmpty() ? CMStringW(TranslateT("Photo")) : msg.wszText);
				break;
			case FileKind::Audio:
				wszText = CMStringW(L"\U0001F3B5 ") + TranslateT("Audio");
				break;
			default:
				wszText = CMStringW(L"\U0001F4C4 ") + msg.file->check.wszDisplayName;
			}
		}
		int iPos = wszText.FindOneOf(L"\r\n");
		if (iPos != -1)
			wszText.Truncate(iPos);

		if (msg.bOutgoing)
			return CMStringW(FORMAT, L"%s %s", TranslateT("You:"), wszText.c_str());
		return wszText;
	}
	return CMStringW();
}

bool ChatSession::CanSend() const
{
	if (bGroupChat)
		return Chat_Find(hContact) != nullptr;

	char *szProto = Proto_GetBaseAccountName(hContact);
	if (szProto == nullptr)
		return false;
	return (CallProtoService(szProto, PS_GETCAPS, PFLAGNUM_1, 0) & PF1_IMSEND) != 0;
}

/////////////////////////////////////////////////////////////////////////////////////////
// Loading from the database

static CMStringW GetGroupChatSender(MCONTACT hContact, const char *szUserId)
{
	Utf2T wszUserId(szUserId);
	if (SESSION_INFO *si = Chat_Find(hContact))
		if (auto *pUser = g_chatApi.UM_FindUser(si, wszUserId.get()))
			if (pUser->pszNick && *pUser->pszNick)
				return pUser->pszNick;
	return wszUserId.get();
}

/////////////////////////////////////////////////////////////////////////////////////////
// quotes / replies

// Threema quote format (v2): "> quote #<16 hex digits>\n\n<reply text>"
static bool ParseThreemaQuote(CMStringW &wszText, CMStringA &szId)
{
	static const wchar_t PREFIX[] = L"> quote #";
	const int cchPrefix = _countof(PREFIX) - 1;
	if (wcsncmp(wszText, PREFIX, cchPrefix))
		return false;

	int i = cchPrefix;
	while (i < wszText.GetLength() && iswxdigit(wszText[i]))
		i++;
	if (i - cchPrefix != 16)
		return false;
	if (i < wszText.GetLength() && wszText[i] != '\n')
		return false;

	szId = _T2A(wszText.Mid(cchPrefix, 16)).get();
	szId.MakeLower();

	while (i < wszText.GetLength() && wszText[i] == '\n')
		i++;
	wszText.Delete(0, i);
	return true;
}

// the hex id of a quote may be stored in different forms by the protocol
static MEVENT FindQuotedEvent(const char *szModule, const CMStringA &szId)
{
	if (szModule == nullptr || szId.IsEmpty())
		return 0;

	if (MEVENT h = db_event_getById(szModule, szId))
		return h;

	CMStringA szUpper(szId);
	szUpper.MakeUpper();
	if (MEVENT h = db_event_getById(szModule, szUpper))
		return h;

	// 16 hex digits = 8 byte message id, possibly stored as decimal number (both byte orders)
	if (szId.GetLength() == 16) {
		uint64_t be = 0, le = 0;
		for (int i = 0; i < 8; i++) {
			unsigned b = 0;
			if (sscanf(szId.c_str() + i * 2, "%2x", &b) != 1)
				return 0;
			be = (be << 8) | b;
			le |= (uint64_t)b << (8 * i);
		}
		char buf[32];
		for (uint64_t v : { be, le }) {
			mir_snprintf(buf, "%llu", (unsigned long long)v);
			if (MEVENT h = db_event_getById(szModule, buf))
				return h;
		}
	}
	return 0;
}

void ChatSession::ResolveQuote(ChatMessage &msg, const char *szModule)
{
	msg.hQuoted = FindQuotedEvent(szModule, msg.szQuoteId);
	if (msg.hQuoted == 0) {
		msg.wszQuoteText = TranslateT("Original message not available");
		return;
	}

	DB::EventInfo q(msg.hQuoted);
	if (!q) {
		msg.hQuoted = 0;
		msg.wszQuoteText = TranslateT("Original message not available");
		return;
	}

	if (q.bSent)
		msg.wszQuoteAuthor = TranslateT("You");
	else if (bGroupChat && q.szUserId && *q.szUserId)
		msg.wszQuoteAuthor = GetGroupChatSender(hContact, q.szUserId);
	else
		msg.wszQuoteAuthor = GetName();

	if (q.eventType == EVENTTYPE_FILE) {
		DB::FILE_BLOB blob(q);
		FileCheck chk = CheckFileName(blob.getName());
		const wchar_t *pwszIcon = (chk.kind == FileKind::Image) ? L"\U0001F4F7 " : (chk.kind == FileKind::Audio) ? L"\U0001F3B5 " : L"\U0001F4C4 ";
		msg.wszQuoteText = CMStringW(pwszIcon) + ((blob.getDescr() && *blob.getDescr()) ? blob.getDescr() : chk.wszDisplayName.c_str());
	}
	else {
		ptrW wszText(q.getText());
		msg.wszQuoteText = wszText ? wszText.get() : L"";
		msg.wszQuoteText.Replace(L"\r\n", L"\n");
		CMStringA szNested;
		ParseThreemaQuote(msg.wszQuoteText, szNested);   // do not show quotes of quotes
		msg.wszQuoteText.Trim();
	}

	if (msg.wszQuoteText.GetLength() > 300)
		msg.wszQuoteText = msg.wszQuoteText.Left(300) + L"\x2026";
}

ChatMessage* ChatSession::FindOrLoadEvent(MEVENT hEvent, int iMaxLoad)
{
	int iLoaded = 0;
	while (true) {
		if (auto *p = FindEvent(hEvent))
			return p;
		if (iLoaded >= iMaxLoad || !HasMoreHistory())
			return nullptr;
		int n = LoadOlder(50);
		if (n <= 0)
			return nullptr;
		iLoaded += n;
	}
}

std::unique_ptr<ChatMessage> ChatSession::CreateFromEvent(MEVENT hEvent)
{
	DB::EventInfo dbei(hEvent);
	if (!dbei || !dbei.isSrmm())
		return nullptr;

	auto msg = std::make_unique<ChatMessage>();
	msg->hEvent = hEvent;
	msg->bOutgoing = dbei.bSent;
	msg->bUnread = !dbei.bSent && !dbei.bRead;
	msg->bEdited = dbei.bEdited;
	msg->ts = dbei.getUnixtime();
	msg->bSystem = (dbei.eventType != EVENTTYPE_MESSAGE && dbei.eventType != EVENTTYPE_FILE);
	msg->state = MsgState::None;
	if (dbei.bSent) {
		// receipts: "delivered" is stored in the event (see StoreDelivered), "read" is the
		// contact setting RemoteRead = last own event the other side has read
		msg->state = IsEventDelivered(dbei) ? MsgState::Delivered : MsgState::Sent;
		if (m_hRemoteRead && (hEvent == m_hRemoteRead || msg->ts < m_tRemoteRead))
			msg->state = MsgState::Read;
	}

	if (bGroupChat && !dbei.bSent && dbei.szUserId && *dbei.szUserId)
		msg->wszSender = GetGroupChatSender(hContact, dbei.szUserId);

	if (dbei.eventType == EVENTTYPE_FILE) {
		DB::FILE_BLOB blob(dbei);
		auto f = std::make_unique<FileInfo>();
		f->wszName = blob.getName() ? blob.getName() : L"";
		f->wszLocalPath = blob.getLocalName() ? blob.getLocalName() : L"";
		f->iSize = blob.getSize();
		f->iTransferred = blob.getTransferred();
		f->bOffline = blob.isOffline();
		f->bCompleted = blob.isCompleted();
		f->check = CheckFileName(f->wszName);

		bool bLocal = IsLocalFile(f->wszLocalPath);
		if (f->bCompleted || (dbei.bSent && bLocal))
			f->state = bLocal ? FileState::Waiting : (f->bOffline ? FileState::Remote : FileState::Missing);
		else if (f->iTransferred > 0)
			f->state = FileState::Downloading;
		else
			f->state = f->bOffline ? FileState::Remote : FileState::Downloading;

		msg->wszText = blob.getDescr() ? blob.getDescr() : L"";   // caption
		msg->file = std::move(f);
	}
	else {
		ptrW wszText(dbei.getText());
		msg->wszText = wszText ? wszText.get() : L"";
	}

	msg->wszText.Replace(L"\r\n", L"\n");

	// replies: the protocol either sets szReplyId or (Threema) puts a quote line into the text
	if (!msg->bSystem && !msg->file) {
		CMStringA szQuoteId;
		if (ParseThreemaQuote(msg->wszText, szQuoteId))
			msg->szQuoteId = szQuoteId;
		else if (dbei.szReplyId && *dbei.szReplyId)
			msg->szQuoteId = dbei.szReplyId;

		if (!msg->szQuoteId.IsEmpty())
			ResolveQuote(*msg, dbei.szModule);
	}

	msg->wszText.TrimRight();
	msg->FindLinks();
	return msg;
}

/////////////////////////////////////////////////////////////////////////////////////////
// files

void FileInfo::TakeResultsFrom(FileInfo &old)
{
	if (wszLocalPath != old.wszLocalPath || state != FileState::Waiting)
		return;

	if (old.state == FileState::Ready) {
		state = FileState::Ready;
		check = old.check;
		thumb = std::move(old.thumb);
		thumbW = old.thumbW;
		thumbH = old.thumbH;
		bmp = old.bmp;
		duration = old.duration;
		bRequested = true;
	}
	else if (old.state == FileState::Checking) {
		state = FileState::Checking;   // the result will arrive for the same event
		bRequested = true;
	}
}

bool ChatSession::ApplyMediaResult(MediaResult &res)
{
	for (auto &msg : messages) {
		if (msg->hEvent != res.hEvent || !msg->file)
			continue;

		FileInfo &f = *msg->file;
		if (f.wszLocalPath != res.wszPath)
			return false;   // the event was edited meanwhile, a new check will follow

		f.check = res.check;
		f.state = FileState::Ready;
		f.thumb = std::move(res.pixels);
		f.thumbW = res.width;
		f.thumbH = res.height;
		f.duration = res.duration;
		f.bmp.reset();
		msg->InvalidateLayout();
		return true;
	}
	return false;
}

void ChatSession::LoadInitial(int iCount)
{
	messages.clear();
	m_bHistoryComplete = false;
	m_hOldest = 0;

	std::vector<MEVENT> events;
	for (MEVENT h = db_event_last(hContact); h && (int)events.size() < iCount; h = db_event_prev(hContact, h))
		events.push_back(h);

	if (events.empty()) {
		m_bHistoryComplete = true;
		return;
	}

	m_hOldest = events.back();
	if (db_event_prev(hContact, m_hOldest) == 0)
		m_bHistoryComplete = true;

	for (auto it = events.rbegin(); it != events.rend(); ++it)
		if (auto msg = CreateFromEvent(*it))
			messages.push_back(std::move(msg));

	iUnread = 0;
	for (auto &msg : messages)
		if (msg->bUnread)
			iUnread++;

	if (!messages.empty())
		tLastActivity = messages.back()->ts;

	// read receipt of the other side (stored by the protocol as a contact setting)
	if (char *szProto = Proto_GetBaseAccountName(hContact))
		if (MEVENT hRead = db_get_dw(hContact, szProto, "RemoteRead"))
			SetRemoteRead(hRead);
}

int ChatSession::LoadOlder(int iCount)
{
	if (m_bHistoryComplete || m_hOldest == 0)
		return 0;

	std::vector<std::unique_ptr<ChatMessage>> older;
	MEVENT h = db_event_prev(hContact, m_hOldest);
	for (int i = 0; h && i < iCount; i++) {
		m_hOldest = h;
		if (auto msg = CreateFromEvent(h))
			older.push_back(std::move(msg));
		h = db_event_prev(hContact, h);
	}
	if (h == 0)
		m_bHistoryComplete = true;

	std::reverse(older.begin(), older.end());
	int iLoaded = (int)older.size();
	messages.insert(messages.begin(), std::make_move_iterator(older.begin()), std::make_move_iterator(older.end()));
	ApplyRemoteRead();
	return iLoaded;
}

ChatMessage* ChatSession::AddEvent(MEVENT hEvent)
{
	if (FindEvent(hEvent))
		return nullptr; // already present (e.g. own sent message)

	auto msg = CreateFromEvent(hEvent);
	if (!msg)
		return nullptr;

	if (msg->bUnread)
		iUnread++;
	tLastActivity = std::max<time_t>(tLastActivity, msg->ts);
	if (!msg->bOutgoing)
		bTyping = false;

	// insert by timestamp (offline messages may arrive "older")
	auto pos = std::upper_bound(messages.begin(), messages.end(), msg->ts,
		[](time_t ts, const std::unique_ptr<ChatMessage> &m) { return ts < m->ts; });

	// pending own messages always stay at the end
	while (pos != messages.begin() && (*(pos - 1))->state == MsgState::Pending)
		--pos;

	auto *pRet = msg.get();
	messages.insert(pos, std::move(msg));
	return pRet;
}

bool ChatSession::UpdateEvent(MEVENT hEvent)
{
	for (auto &msg : messages) {
		if (msg->hEvent != hEvent)
			continue;

		auto fresh = CreateFromEvent(hEvent);
		if (!fresh)
			return false;

		fresh->state = msg->state;
		if (msg->file && fresh->file)
			fresh->file->TakeResultsFrom(*msg->file);
		msg = std::move(fresh);
		return true;
	}
	return false;
}

bool ChatSession::RemoveEvent(MEVENT hEvent)
{
	auto it = std::find_if(messages.begin(), messages.end(), [hEvent](const auto &m) { return m->hEvent == hEvent; });
	if (it == messages.end())
		return false;

	if ((*it)->bUnread && iUnread > 0)
		iUnread--;
	messages.erase(it);
	return true;
}

ChatMessage* ChatSession::FindEvent(MEVENT hEvent)
{
	for (auto &msg : messages)
		if (msg->hEvent == hEvent)
			return msg.get();
	return nullptr;
}

bool ChatSession::Contains(const ChatMessage *pMsg) const
{
	for (auto &msg : messages)
		if (msg.get() == pMsg)
			return true;
	return false;
}

ChatMessage* ChatSession::FindSendId(int iSendId)
{
	for (auto &msg : messages)
		if (msg->state == MsgState::Pending && msg->iSendId == iSendId)
			return msg.get();
	return nullptr;
}

/////////////////////////////////////////////////////////////////////////////////////////
// Sending

ChatMessage* ChatSession::Send(const wchar_t *pwszText)
{
	// the protocol stores the sent message itself, it then arrives like any other database event
	if (bGroupChat) {
		SESSION_INFO *si = Chat_Find(hContact);
		if (si == nullptr) {
			ReportNotice(L"%s: %s", GetName().c_str(), TranslateT("The chat room is not available."));
			return nullptr;
		}

		CMStringW wszSend(pwszText);
		wszSend.Replace(L"\n", L"\r\n");
		Chat_SendUserMessage(si, wszSend);
		tLastActivity = time(0);
		return nullptr;
	}

	auto msg = std::make_unique<ChatMessage>();
	msg->bOutgoing = true;
	msg->ts = time(0);
	msg->wszText = pwszText;
	msg->wszText.Replace(L"\r\n", L"\n");
	msg->FindLinks();

	auto *pRet = msg.get();
	messages.push_back(std::move(msg));
	tLastActivity = pRet->ts;

	Resend(pRet);
	if (bSelfTyping)
		SendTyping(false);
	return pRet;
}

bool ChatSession::Resend(ChatMessage *pMsg)
{
	CMStringW wszSend(pMsg->wszText);
	wszSend.Replace(L"\n", L"\r\n");
	T2Utf szUtf(wszSend);

	pMsg->wszError.Empty();
	pMsg->dwSendTick = GetTickCount();
	pMsg->InvalidateLayout();

	if (!CanSend()) {
		pMsg->state = MsgState::Failed;
		pMsg->wszError = TranslateT("The protocol of this contact cannot send messages.");
		ReportNotice(L"%s: %s", GetName().c_str(), pMsg->wszError.c_str());
		return false;
	}

	if (szUtf.get() == nullptr) {
		pMsg->state = MsgState::Failed;
		pMsg->wszError = TranslateT("The message could not be converted to UTF-8.");
		return false;
	}

	pMsg->state = MsgState::Pending;
	INT_PTR res = ProtoChainSend(hContact, PSS_MESSAGE, 0, (LPARAM)szUtf.get());
	if (res == CALLSERVICE_NOTFOUND) {
		pMsg->state = MsgState::Failed;
		pMsg->wszError = TranslateT("The protocol of this contact does not provide a send function.");
		ReportNotice(L"%s: %s", GetName().c_str(), pMsg->wszError.c_str());
		return false;
	}
	pMsg->iSendId = (int)res;

	// TODO: some protocols return 0 and never send an ACK (cf. SMODE_NOACK in TabSRMM).
	// Until clarified the message stays pending until the timeout.
	return true;
}

bool ChatSession::OnAck(const NgAck &ack)
{
	ChatMessage *pMsg = FindSendId(ack.iSendId);
	if (pMsg == nullptr)
		return false;

	pMsg->InvalidateLayout();

	if (ack.result == ACKRESULT_FAILED) {
		pMsg->state = MsgState::Failed;
		pMsg->wszError = ack.wszError.IsEmpty() ? CMStringW(TranslateT("The server rejected the message.")) : ack.wszError;
		Skin_PlaySound("SendError");
		ReportNotice(TranslateT("Message to %s was not delivered: %s"), GetName().c_str(), pMsg->wszError.c_str());
		return true;
	}

	// write the message to the database - like TabSRMM, incl. ME_MSG_PRECREATEEVENT
	CMStringW wszText(pMsg->wszText);
	wszText.Replace(L"\n", L"\r\n");

	DBEVENTINFO dbei = {};
	dbei.eventType = EVENTTYPE_MESSAGE;
	dbei.bSent = dbei.bUtf = true;
	dbei.szModule = Proto_GetBaseAccountName(hContact);
	dbei.iTimestamp = time(0);
	dbei.pBlob = mir_utf8encodeW(wszText);
	dbei.cbBlob = (int)mir_strlen(dbei.pBlob) + 1;
	dbei.szId = ack.szMsgId.IsEmpty() ? nullptr : ack.szMsgId.c_str();

	MessageWindowEvent evt = { ack.iSendId, hContact, &dbei };
	NotifyEventHooks(g_chatApi.hevPreCreate, 0, (LPARAM)&evt);

	pMsg->hEvent = db_event_replace(hContact, &dbei);
	pMsg->state = MsgState::Sent;
	if (pMsg->hEvent == 0)
		ReportError(TranslateT("TabNG: the sent message to %s could not be saved in the database."), GetName().c_str());
	pMsg->iSendId = 0;
	pMsg->ts = (time_t)dbei.iTimestamp;
	mir_free(dbei.pBlob);

	Skin_PlaySound("SendMsg");
	return true;
}

bool ChatSession::CheckTimeouts()
{
	bool bChanged = false;
	uint32_t dwNow = GetTickCount();
	for (auto &msg : messages) {
		if (msg->state == MsgState::Pending && dwNow - msg->dwSendTick > SEND_TIMEOUT_MS) {
			msg->state = MsgState::Failed;
			msg->wszError = TranslateT("Timeout: the message was not confirmed by the server.");
			msg->InvalidateLayout();
			bChanged = true;
		}
	}

	if (bTyping && (int)(dwNow - dwTypingUntil) > 0) {
		bTyping = false;
		bChanged = true;
	}

	if (bSelfTyping && dwNow - dwLastKey > TYPING_IDLE_MS)
		SendTyping(false);

	return bChanged;
}

void ChatSession::SetDelivered(MEVENT hEvent)
{
	if (auto *pMsg = FindEvent(hEvent))
		if (pMsg->bOutgoing && pMsg->state == MsgState::Sent) {
			pMsg->state = MsgState::Delivered;
			pMsg->InvalidateLayout();
		}
}

void ChatSession::SetRemoteRead(MEVENT hEvent)
{
	m_hRemoteRead = hEvent;
	m_tRemoteRead = 0;
	if (hEvent) {
		DB::EventInfo dbei(hEvent, false);
		if (dbei)
			m_tRemoteRead = dbei.getUnixtime();
	}
	ApplyRemoteRead();
}

// all own messages up to and including the remote read event count as read
void ChatSession::ApplyRemoteRead()
{
	if (m_hRemoteRead == 0)
		return;

	auto markRead = [](ChatMessage &msg) {
		if (msg.bOutgoing && (msg.state == MsgState::Sent || msg.state == MsgState::Delivered)) {
			msg.state = MsgState::Read;
			msg.InvalidateLayout();
		}
	};

	MEVENT hRead = m_hRemoteRead;
	auto it = std::find_if(messages.begin(), messages.end(), [hRead](const auto &m) { return m->hEvent == hRead; });
	if (it != messages.end()) {
		for (auto p = messages.begin(); p != it + 1; ++p)
			markRead(**p);
		return;
	}

	// the read event is not loaded (older history or not displayable): go by time
	if (m_tRemoteRead)
		for (auto &msg : messages)
			if (msg->hEvent && msg->ts <= m_tRemoteRead)
				markRead(*msg);
}

void ChatSession::MarkAllRead()
{
	for (auto &msg : messages) {
		if (!msg->bUnread)
			continue;

		msg->bUnread = false;
		if (msg->hEvent) {
			db_event_markRead(hContact, msg->hEvent);
			Clist_RemoveEvent(hContact, msg->hEvent);
		}
	}
	iUnread = 0;
}

/////////////////////////////////////////////////////////////////////////////////////////
// Typing notification and draft

void ChatSession::SendTyping(bool bOn)
{
	if (bGroupChat || bOn == bSelfTyping)
		return;

	bSelfTyping = bOn;
	CallContactService(hContact, PSS_USERISTYPING, hContact, bOn ? PROTOTYPE_SELFTYPING_ON : PROTOTYPE_SELFTYPING_OFF);
}

void ChatSession::SaveDraft()
{
	if (wszDraft.IsEmpty())
		db_unset(hContact, MODULENAME, "Draft");
	else
		db_set_ws(hContact, MODULENAME, "Draft", wszDraft);
}

void ChatSession::LoadDraft()
{
	ptrW wszText(db_get_wsa(hContact, MODULENAME, "Draft"));
	wszDraft = wszText ? wszText.get() : L"";
}
