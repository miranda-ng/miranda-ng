/*

WhatsApp plugin for Miranda NG
Copyright Â© 2019-26 George Hazan

*/

#include "stdafx.h"

// Maximal size of a file we are able to send (the whole file is encrypted in memory)
#define WA_MAX_FILE_SIZE (100 * 1024 * 1024)

/////////////////////////////////////////////////////////////////////////////////////////

static const char *g_pszMediaAttr[] = { "image", "video", "audio", "document" };
static const char *g_pszMediaKeyInfo[] = { "Image", "Video", "Audio", "Document" };

static const struct
{
	const wchar_t *pwszExt;
	int type;
	const char *pszMime;
}
g_fileTypes[] = {
	{ L".jpg",  WA_MEDIA_IMAGE, "image/jpeg" },
	{ L".jpeg", WA_MEDIA_IMAGE, "image/jpeg" },
	{ L".png",  WA_MEDIA_IMAGE, "image/png" },
	{ L".webp", WA_MEDIA_IMAGE, "image/webp" },
	{ L".mp4",  WA_MEDIA_VIDEO, "video/mp4" },
	{ L".3gp",  WA_MEDIA_VIDEO, "video/3gpp" },
	{ L".mp3",  WA_MEDIA_AUDIO, "audio/mpeg" },
	{ L".ogg",  WA_MEDIA_AUDIO, "audio/ogg; codecs=opus" },
	{ L".opus", WA_MEDIA_AUDIO, "audio/ogg; codecs=opus" },
	{ L".m4a",  WA_MEDIA_AUDIO, "audio/mp4" },
	{ L".aac",  WA_MEDIA_AUDIO, "audio/aac" },
	{ L".amr",  WA_MEDIA_AUDIO, "audio/amr" },
	{ L".pdf",  WA_MEDIA_DOCUMENT, "application/pdf" },
	{ L".txt",  WA_MEDIA_DOCUMENT, "text/plain" },
	{ L".zip",  WA_MEDIA_DOCUMENT, "application/zip" },
};

static void ClassifyFile(WAFileTransfer *ft)
{
	const wchar_t *pwszExt = wcsrchr(ft->wszFile, '.');
	if (pwszExt == nullptr)
		return;

	for (auto &it : g_fileTypes)
		if (!mir_wstrcmpi(pwszExt, it.pwszExt)) {
			ft->mediaType = it.type;
			ft->pszMimeType = it.pszMime;
			return;
		}
}

static CMStringA Base64Url(const MBinBuffer &buf)
{
	ptrA tmp(mir_base64_encode(buf.data(), buf.length()));
	CMStringA ret(tmp.get());
	ret.Replace('+', '-');
	ret.Replace('/', '_');
	ret.TrimRight('=');
	return ret;
}

static CMStringA UrlEncode(const char *pszSrc)
{
	CMStringA ret;
	for (; *pszSrc; pszSrc++) {
		uint8_t c = *pszSrc;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~')
			ret.AppendChar(c);
		else
			ret.AppendFormat("%%%02X", c);
	}
	return ret;
}

/////////////////////////////////////////////////////////////////////////////////////////

WAFileTransfer* WhatsAppProto::FindTransfer(void *hTransfer)
{
	mir_cslock lck(m_csTransfers);
	for (auto &it : m_arTransfers)
		if (it == hTransfer)
			return it;

	return nullptr;
}

void WhatsAppProto::RemoveTransfer(WAFileTransfer *ft)
{
	mir_cslock lck(m_csTransfers);
	m_arTransfers.remove(ft);
}

void WhatsAppProto::FailTransfer(WAFileTransfer *ft, const char *pszReason)
{
	debugLogA("File transfer failed: %s", pszReason);
	ProtoBroadcastAsync(ft->hContact, ACKTYPE_FILE, ACKRESULT_FAILED, ft);
	RemoveTransfer(ft);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Step 1: request an upload host and an authorization token

HANDLE WhatsAppProto::SendFile(MCONTACT hContact, const wchar_t *pwszDescription, wchar_t **ppszFiles)
{
	if (!isOnline() || ppszFiles == nullptr || ppszFiles[0] == nullptr)
		return nullptr;

	WAJid jid(this, hContact);
	if (!jid.isValid())
		return nullptr;

	DWORD dwAttr = GetFileAttributesW(ppszFiles[0]);
	if (dwAttr == INVALID_FILE_ATTRIBUTES || (dwAttr & FILE_ATTRIBUTE_DIRECTORY))
		return nullptr;

	auto *ft = new WAFileTransfer(this, hContact, jid.toString(), ppszFiles[0], pwszDescription ? pwszDescription : L"");
	ClassifyFile(ft);
	{
		mir_cslock lck(m_csTransfers);
		m_arTransfers.insert(ft);
	}

	WANodeIq iq(IQ::SET, "w:m");
	iq << XCHILD("media_conn");
	if (!WSSendNode(iq, &WhatsAppProto::OnIqMediaConn, ft)) {
		RemoveTransfer(ft);
		return nullptr;
	}

	ProtoBroadcastAsync(hContact, ACKTYPE_FILE, ACKRESULT_INITIALISING, ft);
	return ft;
}

int WhatsAppProto::FileCancel(MCONTACT, HANDLE hTransfer)
{
	// the transfer is released at the end of its processing
	if (auto *ft = FindTransfer(hTransfer))
		ft->bCancelled = true;
	return 0;
}

void WhatsAppProto::OnIqMediaConn(const WANode &node, void *pUserInfo)
{
	auto *ft = FindTransfer(pUserInfo);
	if (ft == nullptr)
		return;

	if (ft->bCancelled) {
		RemoveTransfer(ft);
		return;
	}

	auto *pConn = node.getChild("media_conn");
	if (pConn == nullptr) {
		FailTransfer(ft, "media_conn is missing");
		return;
	}

	ft->szMediaAuth = pConn->getAttr("auth");
	if (auto *pHost = pConn->getChild("host"))
		ft->szMediaHost = pHost->getAttr("hostname");

	if (ft->szMediaAuth.IsEmpty() || ft->szMediaHost.IsEmpty()) {
		FailTransfer(ft, "no upload host available");
		return;
	}

	ForkThread(&WhatsAppProto::SendFileThread, ft);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Step 2: encrypt and upload the file

void __cdecl WhatsAppProto::SendFileThread(void *param)
{
	auto *ft = (WAFileTransfer *)param;

	struct _stat64 st;
	if (_wstat64(ft->wszFile, &st) != 0 || st.st_size <= 0) {
		FailTransfer(ft, "cannot access the file");
		return;
	}
	if (st.st_size > WA_MAX_FILE_SIZE) {
		FailTransfer(ft, "the file is too large");
		return;
	}

	MBinBuffer plain;
	{
		FILE *in = _wfopen(ft->wszFile, L"rb");
		if (in == nullptr) {
			FailTransfer(ft, "cannot open the file");
			return;
		}

		uint8_t buf[0x10000];
		while (size_t n = fread(buf, 1, sizeof(buf), in))
			plain.append(buf, n);
		fclose(in);
	}

	if (ft->bCancelled) {
		RemoveTransfer(ft);
		return;
	}

	ft->fileLength = plain.length();
	{
		uint8_t hash[MIR_SHA256_HASH_SIZE];
		mir_sha256_hash(plain.data(), plain.length(), hash);
		ft->fileSha256.assign(hash, sizeof(hash));
	}

	// the encrypted body is: AES-256-CBC(file) + first 10 bytes of HMAC-SHA256(iv + encrypted file)
	uint8_t mediaKey[32];
	Utils_GetRandom(mediaKey, sizeof(mediaKey));
	ft->mediaKey.assign(mediaKey, sizeof(mediaKey));

	WAMediaKeys keys(mediaKey, sizeof(mediaKey), g_pszMediaKeyInfo[ft->mediaType]);
	MBinBuffer body(aesEncrypt(EVP_aes_256_cbc(), keys.cipherKey, keys.iv, plain.data(), plain.length()));
	if (body.isEmpty()) {
		FailTransfer(ft, "encryption failed");
		return;
	}
	plain.assign(nullptr, 0);

	{
		uint8_t mac[EVP_MAX_MD_SIZE];
		unsigned int macLen = 0;
		HMAC_CTX *hmac = HMAC_CTX_new();
		bool bOk = hmac && HMAC_Init_ex(hmac, keys.macKey, 32, EVP_sha256(), nullptr) &&
			HMAC_Update(hmac, keys.iv, sizeof(keys.iv)) &&
			HMAC_Update(hmac, body.data(), body.length()) &&
			HMAC_Final(hmac, mac, &macLen);
		if (hmac)
			HMAC_CTX_free(hmac);
		if (!bOk || macLen < 10) {
			FailTransfer(ft, "cannot calculate MAC");
			return;
		}
		body.append(mac, 10);
	}

	{
		uint8_t hash[MIR_SHA256_HASH_SIZE];
		mir_sha256_hash(body.data(), body.length(), hash);
		ft->fileEncSha256.assign(hash, sizeof(hash));
	}

	CMStringA szToken(Base64Url(ft->fileEncSha256));

	MHttpRequest req(REQUEST_POST);
	req.flags = NLHRF_NODUMP | NLHRF_SSL | NLHRF_HTTP11;
	req.m_szUrl.Format("https://%s/mms/%s/%s?auth=%s&token=%s", ft->szMediaHost.c_str(), g_pszMediaAttr[ft->mediaType],
		szToken.c_str(), UrlEncode(ft->szMediaAuth).c_str(), szToken.c_str());
	req.AddHeader("Content-Type", "application/octet-stream");
	req.AddHeader("Origin", "https://web.whatsapp.com");
	req.SetData(body.data(), body.length());

	NLHR_PTR pResp(Netlib_HttpTransaction(m_hNetlibUser, &req));
	if (!pResp || pResp->resultCode != 200) {
		CMStringA szError(FORMAT, "upload failed, HTTP code %d", pResp ? pResp->resultCode : 0);
		FailTransfer(ft, szError);
		return;
	}

	JSONNode root = JSONNode::parse(pResp->body);
	ft->szUrl = root["url"].as_string().c_str();
	ft->szDirectPath = root["direct_path"].as_string().c_str();
	if (ft->szUrl.IsEmpty() || ft->szDirectPath.IsEmpty()) {
		FailTransfer(ft, "the upload reply is invalid");
		return;
	}

	if (ft->bCancelled)
		RemoveTransfer(ft);
	else
		CallFunctionAsync(&WhatsAppProto::OnUploadFinished, ft);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Step 3: send a message pointing to the uploaded file

void MIR_SYSCALL WhatsAppProto::OnUploadFinished(void *pParam)
{
	auto *ft = (WAFileTransfer *)pParam;
	ft->ppro->SendMediaMessage(ft);
}

void WhatsAppProto::SendMediaMessage(WAFileTransfer *ft)
{
	if (!isOnline()) {
		FailTransfer(ft, "offline");
		return;
	}

	T2Utf szCaption(ft->wszDescr);
	CMStringW wszName(wcsrchr(ft->wszFile, '\\') ? wcsrchr(ft->wszFile, '\\') + 1 : ft->wszFile.c_str());
	T2Utf szName(wszName);

	#define FILL_COMMON(msg) \
		msg.url = (char *)ft->szUrl.c_str(); \
		msg.directpath = (char *)ft->szDirectPath.c_str(); \
		msg.mimetype = (char *)ft->pszMimeType; \
		msg.filesha256.data = ft->fileSha256.data(); msg.filesha256.len = ft->fileSha256.length(); msg.has_filesha256 = true; \
		msg.fileencsha256.data = ft->fileEncSha256.data(); msg.fileencsha256.len = ft->fileEncSha256.length(); msg.has_fileencsha256 = true; \
		msg.mediakey.data = ft->mediaKey.data(); msg.mediakey.len = ft->mediaKey.length(); msg.has_mediakey = true; \
		msg.filelength = ft->fileLength; msg.has_filelength = true; \
		msg.mediakeytimestamp = (int64_t)time(0); msg.has_mediakeytimestamp = true;

	Wa__Message__ImageMessage image;
	Wa__Message__VideoMessage video;
	Wa__Message__AudioMessage audio;
	Wa__Message__DocumentMessage document;

	Wa__Message body;
	switch (ft->mediaType) {
	case WA_MEDIA_IMAGE:
		FILL_COMMON(image);
		if (*szCaption.get())
			image.caption = szCaption.get();
		body.imagemessage = &image;
		break;

	case WA_MEDIA_VIDEO:
		FILL_COMMON(video);
		if (*szCaption.get())
			video.caption = szCaption.get();
		body.videomessage = &video;
		break;

	case WA_MEDIA_AUDIO:
		FILL_COMMON(audio);
		body.audiomessage = &audio;
		break;

	default:
		FILL_COMMON(document);
		document.title = document.filename = szName.get();
		if (*szCaption.get())
			document.caption = szCaption.get();
		body.documentmessage = &document;
	}

	if (SendMessageBody(ft->szJid, body, g_pszMediaAttr[ft->mediaType], &ft->szMsgId) < 0) {
		FailTransfer(ft, "cannot send the message");
		return;
	}

	// OnSendOfflineFile() is called from within this ack, so the transfer must live until it returns
	ProtoBroadcastAck(ft->hContact, ACKTYPE_FILE, ACKRESULT_SUCCESS, ft);
	RemoveTransfer(ft);
}

void WhatsAppProto::OnSendOfflineFile(DB::EventInfo &dbei, DB::FILE_BLOB &blob, void *hTransfer)
{
	auto *ft = FindTransfer(hTransfer);
	if (ft == nullptr)
		return;

	dbei.szId = ft->szMsgId;

	struct _stat64 st;
	if (mir_wstrlen(blob.getName()) && _wstat64(blob.getName(), &st) == 0) {
		blob.setUrl(ft->szUrl);
		blob.setLocalName(blob.getName());
		blob.complete(st.st_size);

		// keep the media key: the file can be downloaded again if the local copy is gone
		auto &root = dbei.setJson();
		root << CHAR_PARAM("mk", ptrA(mir_base64_encode(ft->mediaKey.data(), ft->mediaKey.length())))
			<< CHAR_PARAM("mt", g_pszMediaKeyInfo[ft->mediaType]);
	}
}

/////////////////////////////////////////////////////////////////////////////////////////
// Receiving files (offline file events created by AddMediaEvent, see utils.cpp)
//
// AI NOTICE: media download was created with AI assistance (Claude, Anthropic) - review before use.

// encrypted media file: AES-256-CBC(file) + first 10 bytes of HMAC-SHA256(iv + ciphertext).
// The MAC (and the SHA-256 of the whole encrypted file, if known) is checked; returns the
// size of the decrypted file or -1
static int64_t DecryptMediaFile(const wchar_t *pwszIn, const wchar_t *pwszOut, const WAMediaKeys &keys, const MBinBuffer &encSha)
{
	FILE *in = _wfopen(pwszIn, L"rb");
	if (in == nullptr)
		return -1;

	_fseeki64(in, 0, SEEK_END);
	int64_t cbTotal = _ftelli64(in);
	_fseeki64(in, 0, SEEK_SET);
	if (cbTotal < 16 + 10 || (cbTotal - 10) % 16) {
		fclose(in);
		return -1;
	}

	FILE *out = _wfopen(pwszOut, L"wb");
	if (out == nullptr) {
		fclose(in);
		return -1;
	}

	HMAC_CTX *hmac = HMAC_CTX_new();
	EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
	EVP_MD_CTX *md = EVP_MD_CTX_new();
	bool bOk = hmac && ctx && md
		&& HMAC_Init_ex(hmac, keys.macKey, 32, EVP_sha256(), nullptr) && HMAC_Update(hmac, keys.iv, sizeof(keys.iv))
		&& EVP_DigestInit_ex(md, EVP_sha256(), nullptr)
		&& EVP_DecryptInit_ex(ctx, EVP_aes_256_cbc(), nullptr, keys.cipherKey, keys.iv);

	static const size_t CHUNK = 65536;
	std::vector<uint8_t> buf(CHUNK), plain(CHUNK + 32);
	int64_t cbLeft = cbTotal - 10, cbWritten = 0;
	while (bOk && cbLeft > 0) {
		size_t n = (cbLeft < (int64_t)CHUNK) ? (size_t)cbLeft : CHUNK;
		if (fread(buf.data(), 1, n, in) != n) {
			bOk = false;
			break;
		}
		cbLeft -= n;

		int cbOut = 0;
		bOk = HMAC_Update(hmac, buf.data(), n) && EVP_DigestUpdate(md, buf.data(), n)
			&& EVP_DecryptUpdate(ctx, plain.data(), &cbOut, buf.data(), (int)n);
		if (bOk && cbOut > 0)
			bOk = fwrite(plain.data(), 1, cbOut, out) == (size_t)cbOut;
		cbWritten += cbOut;
	}

	uint8_t mac[10], calc[EVP_MAX_MD_SIZE];
	unsigned cbCalc = 0;
	if (bOk)
		bOk = fread(mac, 1, sizeof(mac), in) == sizeof(mac) && EVP_DigestUpdate(md, mac, sizeof(mac));
	if (bOk)
		bOk = HMAC_Final(hmac, calc, &cbCalc) && cbCalc >= sizeof(mac) && !memcmp(calc, mac, sizeof(mac));

	if (bOk) {
		int cbOut = 0;
		bOk = EVP_DecryptFinal_ex(ctx, plain.data(), &cbOut) == 1;
		if (bOk && cbOut > 0)
			bOk = fwrite(plain.data(), 1, cbOut, out) == (size_t)cbOut;
		cbWritten += cbOut;
	}

	if (bOk && encSha.length() == 32) {
		uint8_t digest[EVP_MAX_MD_SIZE];
		unsigned cbDigest = 0;
		bOk = EVP_DigestFinal_ex(md, digest, &cbDigest) && cbDigest == 32 && !memcmp(digest, encSha.data(), 32);
	}

	if (md) EVP_MD_CTX_free(md);
	if (ctx) EVP_CIPHER_CTX_free(ctx);
	if (hmac) HMAC_CTX_free(hmac);
	fclose(out);
	fclose(in);
	return bOk ? cbWritten : -1;
}

struct DownloadProgress
{
	MEVENT hDbEvent;
	int64_t iSize;
};

static void __cdecl OnDownloadProgress(size_t iProgress, void *pParam)
{
	auto *p = (DownloadProgress *)pParam;

	// the encrypted file is a bit larger than the result: never report "complete" here
	int64_t iDone = (int64_t)iProgress;
	if (p->iSize > 0 && iDone >= p->iSize)
		iDone = p->iSize - 1;

	DBVARIANT dbv = { DBVT_DWORD };
	dbv.dVal = (uint32_t)iDone;
	db_event_setJson(p->hDbEvent, "ft", &dbv);
}

static void ResetProgress(MEVENT hDbEvent)
{
	DBVARIANT dbv = { DBVT_DWORD };
	dbv.dVal = 0;
	db_event_setJson(hDbEvent, "ft", &dbv);
}

static MBinBuffer DecodeBase64(const std::string &str)
{
	MBinBuffer ret;
	size_t cbLen = 0;
	if (void *p = mir_base64_decode(str.c_str(), &cbLen)) {
		ret.assign(p, cbLen);
		mir_free(p);
	}
	return ret;
}

void WhatsAppProto::OfflineFileThread(void *param)
{
	std::unique_ptr<OFDTHREAD> ofd((OFDTHREAD *)param); // the destructor releases the event lock

	DB::EventInfo dbei(ofd->hDbEvent);
	if (!dbei || mir_strcmp(dbei.szModule, m_szModuleName) || dbei.eventType != EVENTTYPE_FILE || !(dbei.flags & DBEF_JSON))
		return;

	DB::FILE_BLOB blob(dbei);
	CMStringA szUrl(blob.getUrl());
	if (szUrl.IsEmpty())
		return;
	if (strncmp(szUrl, "https://", 8))
		szUrl = directPath2url(szUrl);

	// "copy link": the file on the server is encrypted, but the link is all there is
	if (ofd->bCopy) {
		ofd->wszPath = Utf2T(szUrl).get();
		ofd->pCallback->Invoke(*ofd);
		return;
	}

	auto &root = dbei.getJson();
	MBinBuffer key(DecodeBase64(root["mk"].as_string())), encSha(DecodeBase64(root["fh"].as_string()));
	CMStringA szKeyType(root["mt"].as_mstring());
	if (key.length() != 32 || szKeyType.IsEmpty()) {
		debugLogW(L"No media key for %s, cannot download it", blob.getName());
		return;
	}

	MFilePath wszTmp(ofd->wszPath);
	wszTmp.Append(L".part");

	MHttpRequest req(REQUEST_GET);
	req.flags = NLHRF_HTTP11 | NLHRF_SSL | NLHRF_NODUMP;
	req.m_szUrl = szUrl;
	req.AddHeader("Origin", "https://web.whatsapp.com");

	DownloadProgress progress = { ofd->hDbEvent, blob.getSize() };
	debugLogW(L"Downloading %s", blob.getName());
	NLHR_PTR reply(Netlib_DownloadFile(m_hNetlibUser, &req, wszTmp, OnDownloadProgress, &progress));
	if (!reply || reply->resultCode != 200) {
		debugLogA("Media download failed with code %d", reply ? reply->resultCode : -1);
		DeleteFileW(wszTmp);
		ResetProgress(ofd->hDbEvent);
		return;
	}

	WAMediaKeys keys(key.data(), key.length(), szKeyType);
	int64_t iSize = DecryptMediaFile(wszTmp, ofd->wszPath, keys, encSha);
	DeleteFileW(wszTmp);
	if (iSize < 0) {
		// wrong key, damaged or manipulated file: nothing is kept
		debugLogW(L"Media file %s failed the integrity check, deleted", blob.getName());
		DeleteFileW(ofd->wszPath);
		ResetProgress(ofd->hDbEvent);
		return;
	}

	DBVARIANT dbv = { DBVT_DWORD };
	dbv.dVal = (uint32_t)iSize;
	db_event_setJson(ofd->hDbEvent, "fs", &dbv);
	db_event_setJson(ofd->hDbEvent, "ft", &dbv);

	ofd->Finish();
}

INT_PTR WhatsAppProto::SvcOfflineFile(WPARAM wParam, LPARAM)
{
	ForkThread(&WhatsAppProto::OfflineFileThread, (void *)wParam);
	return 0;
}
