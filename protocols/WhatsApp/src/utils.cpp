/*

WhatsApp plugin for Miranda NG
Copyright © 2019-26 George Hazan

*/

#include "stdafx.h"

WAJid::WAJid(const char *pszUser, int iDevice, int iAgent) :
	user(pszUser ? pszUser : ""),
	device(iDevice),
	agent(iAgent)
{
	switch (agent) {
	case 1: server = "lid"; break;
	case 128: server = "hosted"; break;
	case 129: server = "hosted.lid"; break;
	default:
		server = "s.whatsapp.net";
	}
}

WAJid::WAJid(WhatsAppProto *ppro, MCONTACT hContact)
{
	CMStringA jid(ppro->getMStringA(hContact, DBKEY_LID));
	if (jid.IsEmpty())
		parse(ppro->getMStringA(hContact, DBKEY_ID));
	else {
		user = jid;
		server = "lid";
		device = 0;
	}
}

WAJid::WAJid(const char *pszJid, int _id)	
{
	parse(pszJid);
	if (_id)
		device = _id;
}

void WAJid::parse(const char *pszJid)
{
	if (!mir_strlen(pszJid))
		return;

	auto *tmp = NEWSTR_ALLOCA(pszJid);
	auto *p = strrchr(tmp, '@');
	if (p) {
		*p = 0;
		server = p + 1;
	}

	if (p = strrchr(tmp, ':')) {
		*p = 0;
		device = atoi(p + 1);
	}
	else device = 0;

	if (p = strrchr(tmp, '_')) {
		*p = 0;
		agent = atoi(p + 1);
	}
	else agent = 0;

	user = tmp;
}

bool WAJid::isUser() const
{	return server == "s.whatsapp.net";
}

bool WAJid::isGroup() const
{	return server == "g.us";
}

bool WAJid::isBroadcast() const
{
	return server == "broadcast";
}

bool WAJid::isStatusBroadcast() const
{
	return isBroadcast() && user == "status";
}

CMStringA WAJid::toString() const
{
	CMStringA ret(user);
	if (agent > 0)
		ret.AppendFormat("_%d", agent);
	if (device > 0)
		ret.AppendFormat(":%d", device);
	ret.AppendFormat("@%s", server.c_str());
	return ret;
}

/////////////////////////////////////////////////////////////////////////////////////////

static uint8_t sttLtHashInfo[] = "WhatsApp Patch Integrity";

void LT_HASH::add(const void *pData, size_t len)
{
	uint16_t tmp[_countof(hash)];
	HKDF(EVP_sha256(), (BYTE *)"", 0, (BYTE*)pData, len, sttLtHashInfo, sizeof(sttLtHashInfo) - 1, (BYTE *)tmp, sizeof(tmp));

	for (int i = 0; i < _countof(hash); i++)
		hash[i] += tmp[i];
}

void LT_HASH::sub(const void *pData, size_t len)
{
	uint16_t tmp[_countof(hash)];
	HKDF(EVP_sha256(), (BYTE *)"", 0, (BYTE *)pData, len, sttLtHashInfo, sizeof(sttLtHashInfo) - 1, (BYTE *)tmp, sizeof(tmp));

	for (int i = 0; i < _countof(hash); i++)
		hash[i] -= tmp[i];
}

/////////////////////////////////////////////////////////////////////////////////////////

WAUser* WhatsAppProto::FindUser(const char *szId)
{
	if (szId == nullptr)
		return nullptr;

	auto *tmp = (WAUser *)_alloca(sizeof(WAUser));
	mir_cslock lck(m_csUsers);
	if (isLidUser(szId)) {
		tmp->lid = _atoi64(szId);
		return m_arLids.find(tmp);
	}
	else {
		tmp->szId = (char *)szId;
		return m_arUsers.find(tmp);
	}
}

WAUser* WhatsAppProto::FindUserByLid(const char *szLid)
{
	if (szLid == nullptr)
		return nullptr;

	mir_cslock lck(m_csUsers);
	auto *tmp = (WAUser *)_alloca(sizeof(WAUser));
	tmp->lid = _atoi64(szLid);
	return m_arLids.find(tmp);
}

WAUser* WhatsAppProto::AddUser(const char *szId, bool bTemporary)
{
	auto *pUser = FindUser(szId);
	if (pUser != nullptr)
		return pUser;

	MCONTACT hContact = db_add_contact(m_szModuleName, bTemporary ? DBAC_NOTINLIST : 0);
	setString(hContact, DBKEY_ID, szId);

	pUser = new WAUser(hContact, mir_strdup(szId));
	pUser->bIsGroupChat = WAJid(szId).isGroup();

	if (pUser->bIsGroupChat) {
		setByte(hContact, "ChatRoom", 1);
	}
	else if (m_wszDefaultGroup)
		Clist_SetGroup(hContact, m_wszDefaultGroup);

	mir_cslock lck(m_csUsers);
	m_arUsers.insert(pUser);
	return pUser;
}

bool WhatsAppProto::IsOwnJid(const char *address)
{
	WAJid candidate(address);
	if (candidate.user.IsEmpty())
		return false;

	WAJid own(m_szJid);
	if (candidate.isUser())
		return candidate.user == own.user && own.isUser();
	if (candidate.server == "lid" || candidate.server == "hosted.lid")
		return !m_szOwnLid.IsEmpty() && candidate.user == m_szOwnLid;
	
	return false;
};

/////////////////////////////////////////////////////////////////////////////////////////

WA_PKT_HANDLER WhatsAppProto::FindPersistentHandler(const WANode &pNode)
{
	auto *pChild = pNode.getFirstChild();
	CMStringA szChild = (pChild) ? pChild->title : "";
	CMStringA szTitle = pNode.title;
	CMStringA szType = pNode.getAttr("type");
	CMStringA szXmlns = pNode.getAttr("xmlns");

	for (auto &it : m_arPersistent) {
		if (it->pszTitle && szTitle != it->pszTitle)
			continue;
		if (it->pszType && szType != it->pszType)
			continue;
		if (it->pszXmlns && szXmlns != it->pszXmlns)
			continue;
		if (it->pszChild && szChild != it->pszChild)
			continue;
		return it->pHandler;
	}

	return nullptr;
}

/////////////////////////////////////////////////////////////////////////////////////////

CMStringA WhatsAppProto::GenerateMessageId()
{
	return CMStringA(FORMAT, "%d.%d-%d", m_wMsgPrefix[0], m_wMsgPrefix[1], m_iPacketId++);
}

CMStringA WhatsAppProto::GetAppVersionString() const
{
	return CMStringA(FORMAT, "%d,%d,%u", WA_PROTO_MAJOR, WA_PROTO_MINOR, m_waProtoBuild);
}

void WhatsAppProto::UpdateWaWebVersion()
{
	// we were here today, no need to do that again
	if (m_waProtoBuild)
		return;

	m_waProtoBuild = WA_PROTO_BUILD;

	MHttpRequest req(REQUEST_GET);
	req.flags = NLHRF_HTTP11 | NLHRF_SSL | NLHRF_NODUMP;
	req.m_szUrl = "https://web.whatsapp.com/sw.js";
	req.AddHeader("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36");
	req.AddHeader("Sec-Fetch-Site", "none");

	NLHR_PTR pResp(Netlib_HttpTransaction(m_hNetlibUser, &req));
	if (pResp == nullptr || pResp->resultCode != 200) {
		debugLogA("Unable to fetch WhatsApp Web version, using %s", GetAppVersionString().c_str());
		return;
	}

	const char *pRevision = strstr(pResp->body.c_str(), "client_revision");
	if (pRevision == nullptr) {
		debugLogA("Unable to find WhatsApp Web client_revision, using %s", GetAppVersionString().c_str());
		return;
	}

	pRevision = strchr(pRevision, ':');
	if (pRevision == nullptr) {
		debugLogA("Unable to parse WhatsApp Web client_revision, using %s", GetAppVersionString().c_str());
		return;
	}

	while (*pRevision && !isdigit((uint8_t)*pRevision))
		pRevision++;

	uint32_t dwBuild = atoi(pRevision);
	if (*pRevision == 0 || dwBuild == 0) {
		debugLogA("Unable to parse WhatsApp Web client_revision, using %s", GetAppVersionString().c_str());
		return;
	}

	m_waProtoBuild = dwBuild;
	debugLogA("Using WhatsApp Web version %s", GetAppVersionString().c_str());
}

/////////////////////////////////////////////////////////////////////////////////////////

bool isLidUser(const char *jid)
{
	if (auto *p = strchr(jid, '@'))
		return !strcmp(p+1, "lid");
	return false;
}

bool isHostedLiUser(const char *jid)
{
	if (auto *p = strchr(jid, '@'))
		return !strcmp(p+1, "hosted.lid");
	return false;
}

bool isPnUser(const char *jid)
{
	if (auto *p = strchr(jid, '@'))
		return !strcmp(p+1, "s.whatsapp.net");
	return false;
}

/////////////////////////////////////////////////////////////////////////////////////////
// sends a piece of JSON to a server via a websocket, masked

int WhatsAppProto::WSSend(const ProtobufCMessage &msg)
{
	if (m_ws == nullptr)
		return -1;

	MBinBuffer buf(proto::Serialize(&msg));
	debugLogA("Sending node:\n%s", protobuf_c_text_to_string(&msg).c_str());

	mir_cslock lck(m_csSend);
	MBinBuffer payload = m_noise->encodeFrame(buf.data(), buf.length());
	m_ws->sendBinary(payload.data(), payload.length());
	return 0;
}

/////////////////////////////////////////////////////////////////////////////////////////

int WhatsAppProto::WSSendNode(WANode &node)
{
	if (m_ws == nullptr)
		return 0;

	CMStringA szText;
	node.print(szText);
	debugLogA("Sending binary node:\n%s", szText.c_str());

	WAWriter writer;
	writer.writeNode(&node);

	// sent from the network thread and from the keep-alive timer: encrypt and send in one go
	mir_cslock lck(m_csSend);
	MBinBuffer encData = m_noise->encrypt(writer.body.data(), writer.body.length());
	MBinBuffer payload = m_noise->encodeFrame(encData.data(), encData.length());
	m_ws->sendBinary(payload.data(), payload.length());
	return 1;
}

int WhatsAppProto::WSSendNode(WANode &node, WA_PKT_HANDLER pHandler)
{
	if (m_ws == nullptr)
		return 0;

	CMStringA id(GenerateMessageId());
	node.addAttr("id", id);
	{
		mir_cslock lck(m_csPacketQueue);
		m_arPacketQueue.insert(new WARequestSimple(id, pHandler));
	}

	return WSSendNode(node);
}

int WhatsAppProto::WSSendNode(WANode &node, WA_PKT_HANDLER_FULL pHandler, void *pUserInfo)
{
	if (m_ws == nullptr)
		return 0;

	CMStringA id(GenerateMessageId());
	node.addAttr("id", id);
	{
		mir_cslock lck(m_csPacketQueue);
		m_arPacketQueue.insert(new WARequestParam(id, pHandler, pUserInfo));
	}

	return WSSendNode(node);
}

/////////////////////////////////////////////////////////////////////////////////////////

std::string decodeBinStr(const std::string &buf)
{
	size_t cbLen;
	void *pData = mir_base64_decode(buf.c_str(), &cbLen);
	if (pData == nullptr)
		return "";

	std::string res((char *)pData, cbLen);
	mir_free(pData);
	return res;
}

MBinBuffer decodeBufStr(const std::string &buf)
{
	MBinBuffer res;
	size_t cbLen;
	void *pData = mir_base64_decode(buf.c_str(), &cbLen);
	if (pData == nullptr)
		return res;

	res.assign(pData, cbLen);
	mir_free(pData);
	return res;
}

uint32_t decodeBigEndian(const uint8_t *buf, size_t len)
{
	uint32_t ret = 0;
	for (size_t i = 0; i < len; i++) {
		ret <<= 8;
		ret += buf[i];
	}

	return ret;
}

std::string encodeBigEndian(uint32_t num, size_t len)
{
	std::string res;
	for (size_t i = 0; i < len; i++) {
		char c = num & 0xFF;
		res = c + res;
		num >>= 8;
	}
	return res;
}

void generateIV(uint8_t *iv, uint32_t &pVar)
{
	auto counter = encodeBigEndian(pVar);
	memset(iv, 0, 8);
	memcpy(iv + 8, counter.c_str(), sizeof(uint32_t));
	
	pVar++;
}

/////////////////////////////////////////////////////////////////////////////////////////
// Padding

void padBuffer16(MBinBuffer &buf)
{
	uint8_t c = 16 - buf.length() % 16;

	for (uint8_t i = 0; i < c; i++)
		buf.append(&c, 1);
}

MBinBuffer unpadBuffer16(const MBinBuffer &buf)
{
	size_t len = buf.length();
	auto p = buf.data() + len - 1;
	if (*p <= 0x10) {
		MBinBuffer res;
		res.assign(buf.data(), len - *p);
		return res;
	}

	return buf;
}

/////////////////////////////////////////////////////////////////////////////////////////
// Popups

void WhatsAppProto::InitPopups(void)
{
	g_plugin.addPopupOption(CMStringW(FORMAT, TranslateT("%s error notifications"), m_tszUserName), m_bUsePopups);

	char name[256];
	mir_snprintf(name, "%s_%s", m_szModuleName, "Error");

	wchar_t desc[256];
	mir_snwprintf(desc, L"%s/%s", m_tszUserName, TranslateT("Errors"));

	POPUPCLASS ppc = {};
	ppc.flags = PCF_UNICODE;
	ppc.pszName = name;
	ppc.pszDescription.w = desc;
	ppc.hIcon = IcoLib_GetIconByHandle(m_hProtoIcon);
	ppc.colorBack = RGB(191, 0, 0); //Red
	ppc.colorText = RGB(255, 245, 225); //Yellow
	ppc.iSeconds = 60;
	m_hPopupClass = Popup_RegisterClass(&ppc);

	IcoLib_ReleaseIcon(ppc.hIcon);
}

void WhatsAppProto::Popup(MCONTACT hContact, const wchar_t *szMsg, const wchar_t *szTitle)
{
	if (!m_bUsePopups)
		return;

	char name[256];
	mir_snprintf(name, "%s_%s", m_szModuleName, "Error");

	CMStringW wszTitle(szTitle);
	if (hContact == 0) {
		wszTitle.Insert(0, L": ");
		wszTitle.Insert(0, m_tszUserName);
	}

	POPUPDATACLASS ppd = {};
	ppd.szTitle.w = wszTitle;
	ppd.szText.w = szMsg;
	ppd.pszClassName = name;
	ppd.hContact = hContact;
	Popup_AddClass(&ppd);
}

/////////////////////////////////////////////////////////////////////////////////////////

void bin2file(const MBinBuffer &buf, const wchar_t *pwszFileName)
{
	int fileId = _wopen(pwszFileName, _O_WRONLY | _O_TRUNC | _O_BINARY | _O_CREAT, _S_IREAD | _S_IWRITE);
	if (fileId != -1) {
		write(fileId, buf.data(), (unsigned)buf.length());
		close(fileId);
	}
}

void string2file(const std::string &str, const wchar_t *pwszFileName)
{
	int fileId = _wopen(pwszFileName, _O_WRONLY | _O_TRUNC | _O_BINARY | _O_CREAT, _S_IREAD | _S_IWRITE);
	if (fileId != -1) {
		write(fileId, str.c_str(), (unsigned)str.size());
		close(fileId);
	}
}

CMStringA file2string(const wchar_t *pwszFileName)
{
	CMStringA res;
		
	int fileId = _wopen(pwszFileName, _O_RDONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
	if (fileId != -1) {
		res.Truncate(filelength(fileId));
		read(fileId, res.GetBuffer(), res.GetLength());
		close(fileId);
	}
	return res;
}

/////////////////////////////////////////////////////////////////////////////////////////
// replies: every message type may carry a ContextInfo with the quoted message

static const Wa__ContextInfo* GetContextInfo(const Wa__Message *pMessage)
{
	if (pMessage == nullptr)
		return nullptr;

	if (pMessage->extendedtextmessage) return pMessage->extendedtextmessage->contextinfo;
	if (pMessage->imagemessage)        return pMessage->imagemessage->contextinfo;
	if (pMessage->videomessage)        return pMessage->videomessage->contextinfo;
	if (pMessage->audiomessage)        return pMessage->audiomessage->contextinfo;
	if (pMessage->documentmessage)     return pMessage->documentmessage->contextinfo;
	if (pMessage->stickermessage)      return pMessage->stickermessage->contextinfo;
	if (pMessage->locationmessage)     return pMessage->locationmessage->contextinfo;
	if (pMessage->contactmessage)      return pMessage->contactmessage->contextinfo;
	return nullptr;
}

// short text for a quoted message; never downloads anything
static CMStringA GetQuotePreview(const Wa__Message *pQuoted, int iDepth = 0)
{
	if (pQuoted == nullptr || iDepth > 3)
		return CMStringA();

	// wrappers (disappearing messages, view once, documents with caption)
	for (auto *pWrap : { pQuoted->ephemeralmessage, pQuoted->viewoncemessage, pQuoted->documentwithcaptionmessage })
		if (pWrap && pWrap->message)
			return GetQuotePreview(pWrap->message, iDepth + 1);

	if (mir_strlen(pQuoted->conversation))
		return pQuoted->conversation;

	if (auto *p = pQuoted->extendedtextmessage)
		if (mir_strlen(p->text))
			return p->text;

	auto withCaption = [](const char *pszWhat, const char *pszCaption) {
		CMStringA ret(FORMAT, "[%s]", TranslateU(pszWhat));
		if (mir_strlen(pszCaption))
			ret.AppendFormat(" %s", pszCaption);
		return ret;
	};

	if (auto *p = pQuoted->imagemessage)
		return withCaption(LPGEN("Photo"), p->caption);
	if (auto *p = pQuoted->videomessage)
		return withCaption(LPGEN("Video"), p->caption);
	if (auto *p = pQuoted->audiomessage)
		return withCaption(p->ptt ? LPGEN("Voice message") : LPGEN("Audio"), nullptr);
	if (auto *p = pQuoted->documentmessage)
		return withCaption(LPGEN("Document"), mir_strlen(p->filename) ? p->filename : p->title);
	if (pQuoted->stickermessage)
		return withCaption(LPGEN("Sticker"), nullptr);
	if (auto *p = pQuoted->locationmessage)
		return withCaption(LPGEN("Location"), mir_strlen(p->name) ? p->name : p->address);
	if (auto *p = pQuoted->contactmessage)
		return withCaption(LPGEN("Contact"), p->displayname);

	return CMStringA();
}

// pszReplyId receives the id of the quoted message if that message is in the database;
// then the message window shows the quote (DBEVENTINFO::szReplyId) and it is not copied
// into the text. Otherwise the quote is added as "> " lines in front of the text.
CMStringA WhatsAppProto::GetMessageText(const Wa__Message *pMessage, CMStringA *pszReplyId)
{
	CMStringA szMessageText, szQuote;

	if (auto *pCtx = GetContextInfo(pMessage)) {
		if (pCtx->quotedmessage) {
			if (pszReplyId && mir_strlen(pCtx->stanzaid) && db_event_getById(m_szModuleName, pCtx->stanzaid))
				*pszReplyId = pCtx->stanzaid;
			else {
				CMStringA szPreview(GetQuotePreview(pCtx->quotedmessage));
				szPreview.Trim();
				if (!szPreview.IsEmpty()) {
					szPreview.Replace("\r\n", "\n");
					szPreview.Replace("\n", "\n> ");
					szQuote.Format("> %s\n\n", szPreview.c_str());
				}
			}
		}
	}

	if (pMessage) {
		if (auto *pExt = pMessage->extendedtextmessage) {
			if (pExt->title) {
				if (m_bUseBbcodes)
					szMessageText.Append("[b]");
				szMessageText.Append(pExt->title);
				if (m_bUseBbcodes)
					szMessageText.Append("[/b]");
				szMessageText.Append("\n");
			}

			if (pExt->text)
				szMessageText.Append(pExt->text);
		}
		else if (pMessage->audiomessage || pMessage->videomessage || pMessage->imagemessage || pMessage->documentmessage
			|| pMessage->stickermessage || pMessage->documentwithcaptionmessage) {
			// media normally become file events (AddMediaEvent), this text is the fallback
			// when a message carries no download information, e.g. for status messages
			szMessageText = GetQuotePreview(pMessage);
		}
		else if (mir_strlen(pMessage->conversation))
			szMessageText = pMessage->conversation;
	}

	if (!szMessageText.IsEmpty() && !szQuote.IsEmpty())
		szMessageText.Insert(0, szQuote);
	return szMessageText;
}

/////////////////////////////////////////////////////////////////////////////////////////

void proto::CleanBinary(ProtobufCBinaryData &field)
{
	if (field.data) {
		free(field.data);
		field.data = nullptr;
	}
	field.len = 0;
}

ProtobufCBinaryData proto::SetBinary(const void *pData, size_t len)
{
	ProtobufCBinaryData res;
	if (pData == nullptr) {
		res.data = nullptr;
		res.len = 0;
	}
	else {
		res.data = (uint8_t *)malloc(res.len = len);
		memcpy(res.data, pData, len);
	}
	return res;
}

MBinBuffer proto::Serialize(const ProtobufCMessage *msg)
{
	MBinBuffer res(protobuf_c_message_get_packed_size(msg));
	protobuf_c_message_pack(msg, res.data());
	return res;
}

/////////////////////////////////////////////////////////////////////////////////////////

CMStringA directPath2url(const char *pszDirectPath)
{
	return CMStringA("https://mmg.whatsapp.net") + pszDirectPath;
}

WAMediaKeys::WAMediaKeys(const uint8_t *pKey, size_t keyLen, const char *pszMediaType)
{
	CMStringA pszHkdfString(FORMAT, "WhatsApp %s Keys", pszMediaType);

	HKDF(EVP_sha256(), (BYTE *)"", 0, pKey, (int)keyLen, (BYTE *)pszHkdfString.c_str(), pszHkdfString.GetLength(), (BYTE *)this, sizeof(*this));
}

MBinBuffer WhatsAppProto::DownloadEncryptedFile(const char *url, const ProtobufCBinaryData &mediaKeys, const char *pszMediaType)
{
	MHttpRequest req(REQUEST_GET);
	req.flags = NLHRF_NODUMP;
	req.m_szUrl = url;
	req.AddHeader("Origin", "https://web.whatsapp.com");

	MBinBuffer ret;
	auto *pResp = Netlib_HttpTransaction(m_hNetlibUser, &req);
	if (pResp) {
		if (pResp->resultCode == 200) {
			WAMediaKeys out(mediaKeys.data, mediaKeys.len, pszMediaType);
			ret = aesDecrypt(EVP_aes_256_cbc(), out.cipherKey, out.iv, pResp->body, pResp->body.GetLength());
		}
	}

	return ret;
}

CMStringW WhatsAppProto::GetTmpFileName(const char *pszClass, const char *pszAddition)
{
	CMStringW ret(VARSW(L"%miranda_userdata%"));
	ret.AppendFormat(L"/%S/%S_%S", m_szModuleName, pszClass, pszAddition);
	return ret;
}

/////////////////////////////////////////////////////////////////////////////////////////
// Incoming media
//
// AI NOTICE: receiving media was created with AI assistance (Claude, Anthropic) - review before use.
//
// A photo, video, audio/voice message, document or sticker becomes an offline file event.
// Nothing is downloaded here: the core (automatic download, size limit) or the message window
// asks for the file via PS_OFFLINEFILE, see OfflineFileThread() in files.cpp.
// Besides the usual file event fields the event JSON keeps:
//   "u"  (core field) direct path or URL on the WhatsApp media server
//   "mk" media key (base64), "mt" key type: Image, Video, Audio or Document
//   "fh" SHA-256 of the encrypted file (base64), checked after the download

struct WAMediaInfo
{
	const char *pszKeyType = nullptr;  // HKDF info, "WhatsApp <type> Keys"
	const char *pszPrefix = nullptr;   // file name prefix if the message carries no name
	const char *pszDirectPath = nullptr, *pszUrl = nullptr, *pszMime = nullptr;
	const char *pszCaption = nullptr, *pszFileName = nullptr;
	const ProtobufCBinaryData *pKey = nullptr, *pEncSha = nullptr;
	uint64_t size = 0;
};

#define MEDIA_INFO(p, type, prefix) \
	mi.pszKeyType = type; mi.pszPrefix = prefix; mi.pszDirectPath = p->directpath; mi.pszUrl = p->url; \
	mi.pszMime = p->mimetype; mi.pKey = &p->mediakey; mi.pEncSha = &p->fileencsha256; mi.size = p->filelength;

static bool GetMediaInfo(const Wa__Message *pMessage, WAMediaInfo &mi, int iDepth = 0)
{
	if (pMessage == nullptr || iDepth > 3)
		return false;

	for (auto *pWrap : { pMessage->ephemeralmessage, pMessage->viewoncemessage, pMessage->documentwithcaptionmessage })
		if (pWrap && pWrap->message)
			return GetMediaInfo(pWrap->message, mi, iDepth + 1);

	if (auto *pImage = pMessage->imagemessage) {
		MEDIA_INFO(pImage, "Image", "IMG");
		mi.pszCaption = pImage->caption;
	}
	else if (auto *pVideo = pMessage->videomessage) {
		MEDIA_INFO(pVideo, "Video", "VID");
		mi.pszCaption = pVideo->caption;
	}
	else if (auto *pAudio = pMessage->audiomessage) {
		MEDIA_INFO(pAudio, "Audio", pAudio->ptt ? "PTT" : "AUD");
	}
	else if (auto *pDocument = pMessage->documentmessage) {
		MEDIA_INFO(pDocument, "Document", "DOC");
		mi.pszCaption = pDocument->caption;
		mi.pszFileName = mir_strlen(pDocument->filename) ? pDocument->filename : pDocument->title;
	}
	else if (auto *pSticker = pMessage->stickermessage) {
		MEDIA_INFO(pSticker, "Image", "STK");
	}
	else return false;

	return (mir_strlen(mi.pszDirectPath) || mir_strlen(mi.pszUrl)) && mi.pKey->len == 32;
}

static const char* GetExtensionByMime(const char *pszMime)
{
	static const struct { const char *pszMime, *pszExt; } types[] = {
		{ "image/jpeg", ".jpg" }, { "image/png", ".png" }, { "image/webp", ".webp" }, { "image/gif", ".gif" },
		{ "video/mp4", ".mp4" }, { "video/3gpp", ".3gp" }, { "video/quicktime", ".mov" },
		{ "audio/ogg", ".ogg" }, { "audio/mpeg", ".mp3" }, { "audio/mp4", ".m4a" }, { "audio/aac", ".aac" },
		{ "audio/amr", ".amr" }, { "application/pdf", ".pdf" }, { "text/plain", ".txt" },
	};

	if (pszMime)
		for (auto &it : types)
			if (!strnicmp(pszMime, it.pszMime, mir_strlen(it.pszMime)))
				return it.pszExt;
	return ".bin";
}

// file name from the message, or prefix + message id + extension; never a path
static CMStringA GetMediaFileName(const WAMediaInfo &mi, const char *pszMsgId)
{
	CMStringA szName;
	if (mir_strlen(mi.pszFileName))
		szName = mi.pszFileName;
	else
		szName.Format("%s_%s%s", mi.pszPrefix, pszMsgId, GetExtensionByMime(mi.pszMime));

	for (int i = 0; i < szName.GetLength(); i++) {
		char c = szName[i];
		if ((uint8_t)c < 32 || strchr("\\/:*?\"<>|", c))
			szName.SetAt(i, '_');
	}
	szName.Trim(" .");
	if (szName.IsEmpty())
		szName.Format("%s_%s%s", mi.pszPrefix, pszMsgId, GetExtensionByMime(mi.pszMime));
	return szName;
}

// dbei: timestamp, id, flags and sender are filled by the caller
bool WhatsAppProto::AddMediaEvent(MCONTACT hContact, const Wa__Message *pMessage, DB::EventInfo &dbei)
{
	WAMediaInfo mi;
	if (!GetMediaInfo(pMessage, mi))
		return false;

	// already stored (e.g. history sync after a live message)
	if (dbei.szId && db_event_getById(m_szModuleName, dbei.szId))
		return true;

	// quoted message, as for text messages
	CMStringA szReplyId;
	if (auto *pCtx = GetContextInfo(pMessage))
		if (pCtx->quotedmessage && mir_strlen(pCtx->stanzaid) && db_event_getById(m_szModuleName, pCtx->stanzaid))
			szReplyId = pCtx->stanzaid;
	if (!szReplyId.IsEmpty())
		dbei.szReplyId = szReplyId;

	auto &root = dbei.setJson();
	root << CHAR_PARAM("mk", ptrA(mir_base64_encode(mi.pKey->data, mi.pKey->len))) << CHAR_PARAM("mt", mi.pszKeyType);
	if (mi.pEncSha->len == 32)
		root << CHAR_PARAM("fh", ptrA(mir_base64_encode(mi.pEncSha->data, mi.pEncSha->len)));

	DB::FILE_BLOB blob(nullptr, GetMediaFileName(mi, dbei.szId ? dbei.szId : "media"), mi.pszCaption);
	blob.setUrl(mir_strlen(mi.pszDirectPath) ? mi.pszDirectPath : mi.pszUrl);
	blob.setSize(mi.size);

	// "temporary" = no receive dialog; the core downloads it automatically if allowed by the options
	dbei.flags |= DBEF_TEMPORARY;
	ProtoChainRecvFile(hContact, blob, dbei);
	return true;
}
