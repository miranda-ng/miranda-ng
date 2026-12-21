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

Integration of the Rust bridge: start/stop the session and process events.

Threading: The bridge invokes the callbacks from its own thread. There the JSON text is only
copied and handed over to the main thread via CallFunctionAsync. The callback therefore never
blocks, and tb_stop() (main thread, waits for the bridge thread) cannot deadlock.
*/

#include "stdafx.h"

/////////////////////////////////////////////////////////////////////////////////////////
// Event forwarding

void __cdecl CThreemaProto::SessionCallback(void *ctx, const char *json)
{
	auto *ppro = (CThreemaProto *)ctx;
	CallFunctionAsync(&CThreemaProto::DispatchEvent, new BridgeEvent{ ppro, ppro->m_iSessionGen, false, json });
}

void __cdecl CThreemaProto::LinkCallback(void *ctx, const char *json)
{
	auto *ppro = (CThreemaProto *)ctx;
	CallFunctionAsync(&CThreemaProto::DispatchEvent, new BridgeEvent{ ppro, ppro->m_iLinkGen, true, json });
}

void MIR_SYSCALL CThreemaProto::DispatchEvent(void *param)
{
	std::unique_ptr<BridgeEvent> ev((BridgeEvent *)param);
	auto *ppro = ev->ppro;

	// Discard events of an already stopped session/linking process
	if (ev->gen != (ev->bLink ? ppro->m_iLinkGen : ppro->m_iSessionGen))
		return;

	JSONNode root = JSONNode::parse(ev->json);
	if (!root) {
		ppro->debugLogA("Invalid event from the bridge");
		return;
	}

	if (ev->bLink)
		ppro->OnLinkEvent(root);
	else
		ppro->OnSessionEvent(root);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Session

bool CThreemaProto::IsLinked()
{
	return !getMStringA(DB_KEY_PROFILE).IsEmpty();
}

CMStringA CThreemaProto::BuildSessionInit()
{
	JSONNode contacts(JSON_ARRAY); contacts.set_name("contacts");
	JSONNode blocked(JSON_ARRAY); blocked.set_name("blocked");

	int nTotal = 0, nUsable = 0;
	for (auto &hContact : AccContacts()) {
		nTotal++;
		CMStringA szId(getMStringA(hContact, DB_KEY_ID)), szKey(getMStringA(hContact, DB_KEY_PUBKEY));
		if (szId.IsEmpty() || szKey.IsEmpty())
			continue;
		nUsable++;

		JSONNode contact;
		contact << CHAR_PARAM("identity", szId) << CHAR_PARAM("public_key", szKey)
			<< CHAR_PARAM("first_name", getMStringU(hContact, DB_KEY_FIRSTNAME))
			<< CHAR_PARAM("last_name", getMStringU(hContact, DB_KEY_LASTNAME))
			<< CHAR_PARAM("nickname", getMStringU(hContact, DB_KEY_NICK))
			<< BOOL_PARAM("direct", getBool(hContact, DB_KEY_DIRECT, true));
		contacts << contact;

		if (Ignore_IsIgnored(hContact, IGNOREEVENT_MESSAGE))
			blocked << CHAR_PARAM("", szId);
	}

	// The profile is embedded as a JSON object (the value is already JSON).
	JSONNode profile = JSONNode::parse(getMStringA(DB_KEY_PROFILE));
	profile.set_name("profile");

	JSONNode root;
	root << profile << contacts << blocked << WCHAR_PARAM("device_label", m_wszDeviceLabel)
		<< WCHAR_PARAM("download_dir", GetDownloadFolder());
	debugLogA("Session start: %d contacts in database, %d with public key passed to the bridge", nTotal, nUsable);
	return CMStringA(root.write().c_str());
}

void CThreemaProto::StartSession()
{
	if (m_hSession != nullptr)
		return;

	m_iSessionGen++;
	m_hSession = tb_session_start(BuildSessionInit(), &CThreemaProto::SessionCallback, this);
	if (m_hSession == nullptr) {
		debugLogA("tb_session_start failed");
		int iOldStatus = m_iStatus;
		m_iStatus = m_iDesiredStatus = ID_STATUS_OFFLINE;
		ProtoBroadcastAck(0, ACKTYPE_STATUS, ACKRESULT_SUCCESS, (HANDLE)iOldStatus, m_iStatus);
	}
}

void CThreemaProto::StopSession()
{
	if (m_hSession == nullptr)
		return;

	TbHandle *h = m_hSession;
	m_hSession = nullptr;
	m_iSessionGen++;
	tb_stop(h);

	// Report pending sends as failed
	for (auto &it : m_arOwnMsg)
		ProtoBroadcastAck(it->hContact, ACKTYPE_MESSAGE, ACKRESULT_FAILED, (HANDLE)it->seq, (LPARAM)TranslateT("Disconnected"));
	m_arOwnMsg.destroy();
}

/////////////////////////////////////////////////////////////////////////////////////////
// Contacts

MCONTACT CThreemaProto::FindContact(const char *pszIdentity)
{
	for (auto &hContact : AccContacts())
		if (getMStringA(hContact, DB_KEY_ID) == pszIdentity)
			return hContact;
	return 0;
}

MCONTACT CThreemaProto::GetContact(const char *pszIdentity, bool bCreateTemporary)
{
	if (MCONTACT hContact = FindContact(pszIdentity))
		return hContact;

	MCONTACT hContact = db_add_contact(m_szModuleName, bCreateTemporary ? PALF_TEMPORARY : 0);
	setString(hContact, DB_KEY_ID, pszIdentity);
	setUString(hContact, DB_KEY_NICK, pszIdentity);
	Clist_SetGroup(hContact, m_wszGroup);
	if (bCreateTemporary)
		Contact::RemoveFromList(hContact);
	if (m_iStatus == ID_STATUS_ONLINE)
		setWord(hContact, "Status", ID_STATUS_ONLINE);
	return hContact;
}

void CThreemaProto::StoreContact(const JSONNode &contact)
{
	CMStringA szId(contact["identity"].as_string().c_str());
	if (szId.GetLength() != 8)
		return;

	bool bDirect = contact["direct"].as_bool();
	MCONTACT hContact = FindContact(szId);
	debugLogA("Storing contact %s (direct=%d, existing=%d)", szId.c_str(), bDirect, hContact != 0);
	if (hContact == 0)
		hContact = GetContact(szId, !bDirect);

	setString(hContact, DB_KEY_PUBKEY, contact["public_key"].as_string().c_str());
	setByte(hContact, DB_KEY_DIRECT, bDirect);

	CMStringW wszFirst(contact["first_name"].as_mstring()), wszLast(contact["last_name"].as_mstring()),
		wszNick(contact["nickname"].as_mstring());
	setWString(hContact, DB_KEY_FIRSTNAME, wszFirst);
	setWString(hContact, DB_KEY_LASTNAME, wszLast);

	CMStringW wszDisplay = (wszFirst + L" " + wszLast).Trim();
	if (wszDisplay.IsEmpty())
		wszDisplay = wszNick.IsEmpty() ? CMStringW(Utf2T(szId).get()) : wszNick;
	setWString(hContact, DB_KEY_NICK, wszDisplay);

	if (bDirect) {
		Contact::PutOnList(hContact);
		Contact::Hide(hContact, false);
	}
	if (m_iStatus == ID_STATUS_ONLINE)
		setWord(hContact, "Status", ID_STATUS_ONLINE);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Messages

void CThreemaProto::AddIncomingMessage(const JSONNode &root, bool bSent)
{
	CMStringA szPeer(root[bSent ? "to" : "from"].as_string().c_str());
	CMStringA szMsgId(root["id"].as_string().c_str());
	std::string szText(root["text"].as_string());

	MCONTACT hContact = GetContact(szPeer, true);
	if (db_event_getById(m_szModuleName, szMsgId))
		return; // already present

	DB::EventInfo dbei;
	dbei.szModule = m_szModuleName;
	dbei.eventType = EVENTTYPE_MESSAGE;
	dbei.iTimestamp = (uint32_t)(root["created_at"].as_float() / 1000.0);
	if (dbei.iTimestamp == 0)
		dbei.iTimestamp = (uint32_t)time(0);
	dbei.cbBlob = (int)szText.size();
	dbei.pBlob = (char *)szText.c_str();
	dbei.szId = szMsgId;
	dbei.bUtf = true;
	if (bSent) {
		dbei.flags |= DBEF_SENT;
		dbei.bRead = true;
		db_event_add(hContact, &dbei);
	}
	else ProtoChainRecvMsg(hContact, dbei);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Delivery receipts (main thread)
//
// AI NOTICE: receipt handling was created with AI assistance (Claude, Anthropic) - review before use.
//
// Reported the usual Miranda way so message windows can show them:
//   "received" -> db_event_delivered()                 (two grey ticks)
//   "read"     -> contact setting RemoteRead = hEvent  (two blue ticks)
// The bridge also forwards receipts that another device of ours has sent for incoming
// messages (reflected): those mark the incoming message as read here as well.

void CThreemaProto::ProcessReceipt(const char *pszMsgId, bool bRead)
{
	MEVENT hEvent = db_event_getById(m_szModuleName, pszMsgId);
	if (hEvent == 0)
		return;

	DB::EventInfo dbei(hEvent, false);
	if (!dbei)
		return;

	MCONTACT hContact = db_event_getContact(hEvent);

	if (!dbei.bSent) {
		if (bRead && !dbei.bRead)
			db_event_markRead(hContact, hEvent, true);
		return;
	}

	db_event_delivered(hContact, hEvent); // a read message has been delivered as well

	if (bRead) {
		// RemoteRead only moves forward, receipts may arrive out of order
		MEVENT hOld = getDword(hContact, "RemoteRead");
		if (hOld != hEvent) {
			DB::EventInfo old(hOld, false);
			if (!old || old.getUnixtime() <= dbei.getUnixtime())
				setDword(hContact, "RemoteRead", hEvent);
		}
	}
}

/////////////////////////////////////////////////////////////////////////////////////////
// Session events (main thread)

void CThreemaProto::OnSessionEvent(const JSONNode &root)
{
	CMStringA szType(root["type"].as_string().c_str());

	if (szType == "log") {
		debugLogA("[bridge/%s] %s", root["level"].as_string().c_str(), root["message"].as_string().c_str());
	}
	else if (szType == "state") {
		CMStringA szState(root["state"].as_string().c_str());
		debugLogA("State: %s %s", szState.c_str(), root["reason"].as_string().c_str());

		int iOldStatus = m_iStatus;
		if (szState == "connected") {
			m_iStatus = ID_STATUS_ONLINE;
			setAllContactStatuses(ID_STATUS_ONLINE);
		}
		else if (szState == "connecting" || szState == "disconnected") {
			// The bridge reconnects on its own as long as the session is running.
			m_iStatus = (m_hSession != nullptr) ? ID_STATUS_CONNECTING : ID_STATUS_OFFLINE;
			setAllContactStatuses(ID_STATUS_OFFLINE);
		}
		if (iOldStatus != m_iStatus)
			ProtoBroadcastAck(0, ACKTYPE_STATUS, ACKRESULT_SUCCESS, (HANDLE)iOldStatus, m_iStatus);
	}
	else if (szType == "contact") {
		StoreContact(root["contact"]);
	}
	else if (szType == "message") {
		AddIncomingMessage(root, false);
	}
	else if (szType == "message_out") {
		AddIncomingMessage(root, true);
	}
	else if (szType == "message_sent" || szType == "message_failed") {
		uint64_t id = _strtoui64(root["id"].as_string().c_str(), nullptr, 10);
		if (auto *pMsg = FindOwnMessage(id)) {
			if (szType == "message_sent") {
				CMStringA szId(root["id"].as_string().c_str());
				ProtoBroadcastAck(pMsg->hContact, ACKTYPE_MESSAGE, ACKRESULT_SUCCESS, (HANDLE)pMsg->seq, (LPARAM)szId.c_str());
			}
			else {
				CMStringW wszError(root["error"].as_mstring());
				ProtoBroadcastAck(pMsg->hContact, ACKTYPE_MESSAGE, ACKRESULT_FAILED, (HANDLE)pMsg->seq, (LPARAM)wszError.c_str());
			}
			m_arOwnMsg.remove(pMsg);
		}
	}
	else if (szType == "file") {
		AddFileEvent(root);
	}
	else if (szType == "file_sent" || szType == "file_failed") {
		OnFileSent(root, szType == "file_sent");
	}
	else if (szType == "typing") {
		if (MCONTACT hContact = FindContact(root["from"].as_string().c_str()))
			CallService(MS_PROTO_CONTACTISTYPING, hContact,
				root["typing"].as_bool() ? 15 : PROTOTYPE_CONTACTTYPING_OFF);
	}
	else if (szType == "receipt") {
		CMStringA szStatus(root["status"].as_string().c_str());
		debugLogA("Delivery receipt (%s) from %s", szStatus.c_str(), root["from"].as_string().c_str());

		bool bRead = (szStatus == "read");
		for (auto &it : root["ids"])
			ProcessReceipt(it.as_string().c_str(), bRead);
	}
	else if (szType == "unsupported") {
		JSONNode msg;
		CMStringA szText(FORMAT, Translate("[Unsupported Threema message type 0x%02X]"), root["message_type"].as_int());
		msg << CHAR_PARAM("from", root["from"].as_string().c_str()) << CHAR_PARAM("id", root["id"].as_string().c_str())
			<< INT64_PARAM("created_at", (int64_t)root["created_at"].as_float()) << CHAR_PARAM("text", szText);
		AddIncomingMessage(msg, false);
	}
	else if (szType == "profile_update") {
		setString(DB_KEY_PROFILE, root["profile"].write().c_str());
	}
	else if (szType == "error") {
		debugLogA("Bridge error: %s", root["message"].as_string().c_str());
	}
}
