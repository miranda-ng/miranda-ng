/*
Copyright © 2026 Miranda NG team

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.

AI-assisted (Claude, Anthropic).

File and photo messages.

Receiving: the bridge downloads and decrypts the file into the download folder and reports it
with a "file" event. It is stored as an already downloaded cloud file (FILE_BLOB with URL marker,
local name and size), so the message window shows it directly.

Sending: every file of a transfer is queued with tb_session_send_file. The bridge encrypts and
uploads it and reports file_sent / file_failed; once all files are done the transfer is
acknowledged (ACKTYPE_FILE).
*/

#include "stdafx.h"

/////////////////////////////////////////////////////////////////////////////////////////
// Download folder for received files

CMStringW CThreemaProto::GetDownloadFolder()
{
	return CMStringW(FORMAT, L"%s\\%S\\Files", VARSW(L"%miranda_userdata%").get(), m_szModuleName);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Received file (incoming, or sent by another own device)

void CThreemaProto::AddFileEvent(const JSONNode &root)
{
	bool bSent = root["direction"].as_string() == "out";
	CMStringA szPeer(root["peer"].as_string().c_str());
	CMStringA szMsgId(root["id"].as_string().c_str());

	MCONTACT hContact = GetContact(szPeer, true);
	if (hContact == 0 || db_event_getById(m_szModuleName, szMsgId))
		return;

	std::string szFileName(root["file_name"].as_string()), szCaption(root["caption"].as_string());
	CMStringW wszPath(root["path"].as_mstring());
	if (wszPath.IsEmpty()) {
		// Download failed: store a notice instead of the file
		CMStringA szText(FORMAT, Translate("[File %s could not be received: %s]"),
			szFileName.c_str(), root["error"].as_string().c_str());
		if (!szCaption.empty())
			szText.AppendFormat("\r\n%s", szCaption.c_str());

		JSONNode msg;
		msg << CHAR_PARAM(bSent ? "to" : "from", szPeer) << CHAR_PARAM("id", szMsgId)
			<< INT64_PARAM("created_at", (int64_t)root["created_at"].as_float()) << CHAR_PARAM("text", szText);
		AddIncomingMessage(msg, bSent);
		return;
	}

	struct _stat64 st;
	int64_t iSize = (_wstat64(wszPath, &st) == 0) ? st.st_size : (int64_t)root["size"].as_float();

	DB::EventInfo dbei;
	dbei.iTimestamp = (uint32_t)(root["created_at"].as_float() / 1000.0);
	if (dbei.iTimestamp == 0)
		dbei.iTimestamp = (uint32_t)time(0);
	dbei.szId = szMsgId;
	// bTemporary = no receive dialog, the file is already there (reset by the core)
	dbei.bTemporary = true;
	if (bSent) {
		dbei.flags |= DBEF_SENT;
		dbei.bRead = true;
	}

	DB::FILE_BLOB blob(nullptr, szFileName.c_str(), szCaption.empty() ? nullptr : szCaption.c_str());
	CMStringA szUrl(FORMAT, "threema:%s", szMsgId.c_str());
	blob.setUrl(szUrl);
	blob.setLocalName(wszPath);
	blob.complete(iSize);
	ProtoChainRecvFile(hContact, blob, dbei);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Cloud file service: only called if the local file has disappeared. The blob has usually been
// deleted from the server by then, so the file cannot be fetched again.

INT_PTR CThreemaProto::SvcOfflineFile(WPARAM wParam, LPARAM)
{
	auto *ofd = (OFDTHREAD *)wParam;

	DB::EventInfo dbei(ofd->hDbEvent);
	if (dbei && !mir_strcmp(dbei.szModule, m_szModuleName)) {
		DB::FILE_BLOB blob(dbei);
		if (ofd->bCopy) {
			ofd->wszPath.Empty();
			ofd->wszPath.Append(_A2T(blob.getUrl()));
			ofd->pCallback->Invoke(*ofd);
		}
		else if (mir_wstrlen(blob.getLocalName()) && mir_wstrcmpi(blob.getLocalName(), ofd->wszPath)
			&& CopyFileW(blob.getLocalName(), ofd->wszPath, FALSE)) {
			ofd->Finish();
		}
		else debugLogW(L"File %s is no longer available", blob.getName());
	}

	delete ofd;
	return 0;
}

/////////////////////////////////////////////////////////////////////////////////////////
// Sending files

TFileTransfer* CThreemaProto::FindTransfer(uint64_t id)
{
	for (auto &it : m_arTransfers)
		for (auto &partId : it->ids)
			if (partId == id)
				return it;
	return nullptr;
}

TFileTransfer* CThreemaProto::FindTransfer(void *hTransfer)
{
	for (auto &it : m_arTransfers)
		if (it == hTransfer)
			return it;
	return nullptr;
}

HANDLE CThreemaProto::SendFile(MCONTACT hContact, const wchar_t *pwszDescription, wchar_t **ppszFiles)
{
	CMStringA szId(getMStringA(hContact, DB_KEY_ID));
	if (szId.IsEmpty() || m_hSession == nullptr || ppszFiles == nullptr || ppszFiles[0] == nullptr)
		return nullptr;

	auto *ft = new TFileTransfer(hContact);
	m_arTransfers.insert(ft);

	// The caption is attached to the first file only
	T2Utf szCaption(pwszDescription ? pwszDescription : L"");
	for (int i = 0; ppszFiles[i] != nullptr; i++) {
		DWORD dwAttr = GetFileAttributesW(ppszFiles[i]);
		if (dwAttr == INVALID_FILE_ATTRIBUTES || (dwAttr & FILE_ATTRIBUTE_DIRECTORY)) {
			debugLogW(L"Not a file, skipped: %s", ppszFiles[i]);
			ft->bFailed = true;
			continue;
		}

		uint64_t msgId = 0;
		if (tb_session_send_file(m_hSession, szId, T2Utf(ppszFiles[i]), ft->ids.empty() ? szCaption.get() : nullptr, &msgId) != 0) {
			ft->bFailed = true;
			continue;
		}
		ft->ids.push_back(msgId);
		if (ft->szFirstId.IsEmpty())
			ft->szFirstId.Format("%llu", msgId);
	}

	if (ft->ids.empty()) {
		m_arTransfers.remove(ft);
		return nullptr;
	}

	ft->nPending = (int)ft->ids.size();
	ProtoBroadcastAsync(hContact, ACKTYPE_FILE, ACKRESULT_INITIALISING, ft);
	return ft;
}

void CThreemaProto::OnFileSent(const JSONNode &root, bool bSuccess)
{
	uint64_t id = _strtoui64(root["id"].as_string().c_str(), nullptr, 10);
	auto *ft = FindTransfer(id);
	if (ft == nullptr)
		return;

	if (!bSuccess) {
		ft->bFailed = true;
		ft->wszError = root["error"].as_mstring();
		debugLogW(L"File could not be sent: %s", ft->wszError.c_str());
	}
	if (--ft->nPending > 0)
		return;

	// All files of the transfer are done. OnSendOfflineFile() is called from within this ack
	// (if the transfer dialog is open), so the transfer must stay alive until afterwards.
	ProtoBroadcastAck(ft->hContact, ACKTYPE_FILE, ft->bFailed ? ACKRESULT_FAILED : ACKRESULT_SUCCESS, ft);
	m_arTransfers.remove(ft);
}

void CThreemaProto::OnSendOfflineFile(DB::EventInfo &dbei, DB::FILE_BLOB &blob, void *hTransfer)
{
	// Only compare the pointer: the transfer may already have been released
	auto *ft = FindTransfer(hTransfer);
	if (ft == nullptr)
		return;

	dbei.szId = ft->szFirstId;

	// A single file (the name is its full path): show it directly in the message window
	struct _stat64 st;
	if (ft->ids.size() == 1 && mir_wstrlen(blob.getName()) && _wstat64(blob.getName(), &st) == 0) {
		CMStringA szUrl(FORMAT, "threema:%s", ft->szFirstId.c_str());
		blob.setUrl(szUrl);
		blob.setLocalName(blob.getName());
		blob.complete(st.st_size);
	}
}

int CThreemaProto::FileCancel(MCONTACT, HANDLE hTransfer)
{
	// Uploads cannot be aborted; just forget the transfer so that no acks follow.
	if (auto *ft = FindTransfer((void *)hTransfer))
		m_arTransfers.remove(ft);
	return 0;
}
