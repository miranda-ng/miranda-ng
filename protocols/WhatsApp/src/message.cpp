/*

WhatsApp plugin for Miranda NG
Copyright © 2019-26 George Hazan

*/

#include "stdafx.h"

void WhatsAppProto::OnReceiveMessage(const WANode &node)
{
	auto *msgId = node.getAttr("id");
	auto *msgType = node.getAttr("type");
	auto *msgFrom = node.getAttr("from");
	auto *category = node.getAttr("category");
	auto *recipient = node.getAttr("recipient");
	auto *participant = node.getAttr("participant");

	if (msgType == nullptr || msgFrom == nullptr || msgId == nullptr) {
		debugLogA("bad message received: <%s> <%s> <%s>", msgType, msgFrom, msgId);
		SendAck(node);
		return;
	}

	MEVENT hEvent = db_event_getById(m_szModuleName, msgId);
	if (hEvent) {
		debugLogA("this message is already processed: %s", msgId);
		SendAck(node);
		return;
	}

	WAMSG type;
	WAJid jid(msgFrom);
	CMStringA szAuthor, szChatId;
	bool bLidSender = isLidUser(msgFrom) || isHostedLiUser(msgFrom);
	// Linked devices may use a device-qualified phone JID or the account's LID.
	auto isOwnJid = [this](const char *address) {
		if (!address || !*address)
			return false;

		WAJid candidate(address), own(m_szJid);
		if (candidate.user.IsEmpty())
			return false;
		if (candidate.isUser())
			return candidate.user == own.user && own.isUser();
		if (candidate.server == "lid" || candidate.server == "hosted.lid")
			return !m_szOwnLid.IsEmpty() && candidate.user == m_szOwnLid;
		return false;
	};
	bool bFromMe = isOwnJid(msgFrom) || isOwnJid(node.getAttr("sender_pn"));
	if (participant)
		bFromMe = bFromMe || isOwnJid(participant) || isOwnJid(node.getAttr("participant_pn"));

	if (node.getAttr("offline"))
		type.bOffline = true;

	// message from one user to another
	if (jid.isUser() || bLidSender) {
		if (recipient) {
			if (!bFromMe) {
				debugLogA("strange message: with recipient, but not from me");
				SendAck(node);
				return;
			}
			szChatId = recipient;
		}
		else if (bLidSender) {
			if (auto *senderPn = node.getAttr("sender_pn")) {
				szChatId = senderPn;
				SetLid(AddUser(senderPn, false), WAJid(msgFrom).user);
			}
			else szChatId = msgFrom;
		}
		else szChatId = msgFrom;

		type.bPrivateChat = true;
		szAuthor = msgFrom;
	}
	else if (jid.isGroup()) {
		if (!participant) {
			debugLogA("strange message: from group, but without participant");
			SendAck(node);
			return;
		}

		type.bGroupChat = true;
		szAuthor = participant;
		szChatId = msgFrom;
	}
	else if (jid.isBroadcast()) {
		if (!participant) {
			debugLogA("strange message: from group, but without participant");
			SendAck(node);
			return;
		}

		if (jid.isStatusBroadcast()) {
			if (bFromMe)
				type.bDirectStatus = true;
			else
				type.bOtherStatus = true;
		}
		else {
			if (bFromMe)
				type.bPeerBroadcast = true;
			else
				type.bOtherBroadcast = true;
		}
		szChatId = msgFrom;
		szAuthor = participant;
	}
	else {
		debugLogA("invalid message type");
		SendAck(node);
		return;
	}

	// send ack
	Wa__MessageKey key;
	key.remotejid = szChatId.GetBuffer();
	key.id = (char*)msgId;
	key.fromme = bFromMe; key.has_fromme = true;
	key.participant = (char*)participant;

	Wa__WebMessageInfo msg;
	msg.key = &key;
	msg.messagetimestamp = _atoi64(node.getAttr("t")); msg.has_messagetimestamp = true;
	msg.pushname = (char*)node.getAttr("notify");
	if (bFromMe)
		msg.status = WA__WEB_MESSAGE_INFO__STATUS__SERVER_ACK, msg.has_status = true;

	// calculate alternative sender & recipient, if present
	CMStringA szAddressMode, szSenderAlt, szRecipientAlt;

	if (auto *addressingMode = node.getAttr("addressing_mode"))
		szAddressMode = addressingMode;
	else {
		WAJid jid2(participant ? participant : msgFrom);
		szAddressMode = (jid2.server == "lid") ? "lid" : "pn";
	}

	if (szAddressMode == "lid") {
		auto *alt = node.getAttr("participant_pn");
		if (!alt)
			alt = node.getAttr("sender_pn");
		if (!alt)
			alt = node.getAttr("peer_recipient_pn");
		szSenderAlt = alt;
		szRecipientAlt = node.getAttr("recipient_pn");
	}
	else {
		auto *alt = node.getAttr("participant_lid");
		if (!alt)
			alt = node.getAttr("sender_lid");
		if (!alt)
			alt = node.getAttr("peer_recipient_lid");
		szSenderAlt = alt;
		szRecipientAlt = node.getAttr("recipient_lid");
	}

	int iDecryptable = 0;
	CMStringA szSender = (type.bPrivateChat) ? szAuthor : szChatId;
	WAJid jidSender(szSender);

	for (auto &it : node.getChildren()) {
		auto tag = it->title;
		if ((tag != "enc" && tag != "plaintext") || it->content.length() == 0)
			continue;

		MBinBuffer msgBody;
		auto *pszType = (tag == "plaintext") ? "plaintext" : it->getAttr("type");

		CMStringA szDecryptionJid = szSender;
		if (tag != "plaintext")
			if (!szSenderAlt.IsEmpty() && isLidUser(szSenderAlt) && isPnUser(szSender))
				SaveLid(jidSender, WAJid(szSenderAlt));

		if (!isLidUser(szSender) && !isHostedLiUser(szSender))
			if (auto pUser = FindUserByLid(jidSender.user))
				szDecryptionJid.Format("%lld%s", pUser->lid, S_WHATSAPP_NET);

		iDecryptable++;

		try {
			if (!mir_strcmp(pszType, "pkmsg") || !mir_strcmp(pszType, "msg"))
				msgBody = m_signalStore->decryptSignalProto(szDecryptionJid, pszType, it->content);
			else if (!mir_strcmp(pszType, "skmsg"))
				msgBody = m_signalStore->decryptGroupSignalProto(szSender, szAuthor, it->content);
			else
				throw "Invalid e2e type";

			if (msgBody.isEmpty())
				throw "Invalid e2e message";

			proto::Message encMsg(unpadBuffer16(msgBody));
			if (!encMsg)
				throw "Invalid decoded message";

			CMStringA szMessageChatId;
			key.remotejid = szChatId.GetBuffer();
			if (encMsg->devicesentmessage) {
				auto *sent = encMsg->devicesentmessage;
				if (!sent->message)
					throw "Device-sent message has no content";
				msg.message = sent->message;
				// Without a stanza recipient, the wrapper identifies the destination chat.
				if (type.bPrivateChat && bFromMe && !recipient) {
					if (!sent->destinationjid || !*sent->destinationjid)
						throw "Device-sent message has no destination";
					szMessageChatId = sent->destinationjid;
					key.remotejid = szMessageChatId.GetBuffer();
				}
			}
			else msg.message = encMsg;

			if (encMsg->senderkeydistributionmessage)
				m_signalStore->processSenderKeyMessage(szAuthor, encMsg->senderkeydistributionmessage);

			bool bHasSync = ProcessMessage(type, msg);

			// send receipt
			const char *pszReceiptType = nullptr, *pszReceiptTo = participant;
			if (!mir_strcmp(category, "peer"))
				pszReceiptType = "peer_msg";
			else if (bFromMe) {
				// message was sent by me from a different device
				pszReceiptType = "sender";
				if (type.bPrivateChat)
					pszReceiptTo = szAuthor;
			}
			else if (!m_ws)
				pszReceiptType = "inactive";

			SendReceipt(key.remotejid, pszReceiptTo, msgId, pszReceiptType);
			if (bHasSync)
				SendReceipt(key.remotejid, pszReceiptTo, msgId, "hist_sync");
		}
		catch (const char *pszError) {
			debugLogA("Message decryption failed with error: %s", pszError);
		}

	}

	if (!iDecryptable) {
		debugLogA("Nothing to decrypt");
		SendAck(node);
	}
}

/////////////////////////////////////////////////////////////////////////////////////////

bool WhatsAppProto::Lid2jid(CMStringA &lid)
{
	if (auto *pUser = FindUserByLid(lid)) {
		lid = WAJid(pUser->szId).user;
		return true;
	}
	return false;
}

void WhatsAppProto::SaveLid(const WAJid &jid, const WAJid &lid)
{
	if (auto *pUser = FindUser(jid.toString()))
		SetLid(pUser, lid.user);
}

void WhatsAppProto::SetLid(WAUser *pUser, const char *lid)
{
	__int64 value = _atoi64(lid);
	if (pUser->lid != value) {
		mir_cslock lck(m_csUsers);
		if (pUser->lid)
			m_arLids.remove(pUser);
		pUser->lid = value;
		m_arLids.insert(pUser);
		setString(pUser->hContact, DBKEY_LID, lid);
	}
}

/////////////////////////////////////////////////////////////////////////////////////////

static const Wa__Message* getBody(const Wa__Message *message)
{
	if (message->ephemeralmessage) {
		auto *pMsg = message->ephemeralmessage->message;
		return (pMsg->viewoncemessage) ? pMsg->viewoncemessage->message : pMsg;
	}

	if (message->viewoncemessage)
		return message->viewoncemessage->message;

	return message;
}

bool WhatsAppProto::ProcessMessage(WAMSG type, const Wa__WebMessageInfo &msg)
{
	auto *key = msg.key;
	auto *body = getBody(msg.message);

	debugLogA("Got a message: %s", protobuf_c_text_to_string(&msg).c_str());

	uint32_t timestamp = msg.messagetimestamp;
	char *participant = key->participant, *chatId;
	auto *msgId = key->id;

	if (type.bPrivateChat || type.bGroupChat)
		chatId = key->remotejid;
	else
		chatId = (participant) ? participant : key->remotejid;

	WAJid jidFrom(chatId); jidFrom.device = 0;
	WAUser *pUser = AddUser(jidFrom.toString(), false);

	if (!key->fromme && msg.pushname && pUser && !pUser->bIsGroupChat)
		setUString(pUser->hContact, "Nick", msg.pushname);

	// store missing lids
	/*
	auto *alt = node.getAttr("participantAlt");
	if (!alt)
		alt = node.getAttr("remoteJidAlt");
	if (alt) {
		WAJid lid(alt);
		WAJid jid((participant) ? participant : node.getAttr("remoteJid"));
		if (lid.server == "lid")
			SaveLid(jid, lid);
		else
			SaveLid(lid, jid);
	}
	*/

	// photos, videos, voice messages, documents and stickers become file events
	bool bMedia = false;
	if (pUser && (type.bPrivateChat || type.bGroupChat)) {
		DB::EventInfo dbei;
		dbei.iTimestamp = timestamp;
		dbei.szId = msgId;
		if (type.bOffline)
			dbei.flags |= DBEF_READ;
		if (key->fromme)
			dbei.flags |= DBEF_SENT;
		if (pUser->bIsGroupChat)
			dbei.szUserId = participant;
		bMedia = AddMediaEvent(pUser->hContact, body, dbei);
	}

	// try to extract some text
	if (pUser && !bMedia) {
		CMStringA szReplyId;
		CMStringA szMessageText(GetMessageText(body, &szReplyId));
		if (!szMessageText.IsEmpty()) {
			// for chats & group chats store message in profile
			if (type.bPrivateChat || type.bGroupChat) {
				DB::EventInfo dbei;
				dbei.iTimestamp = timestamp;
				dbei.pBlob = szMessageText.GetBuffer();
				dbei.szId = msgId;
				if (!szReplyId.IsEmpty())
					dbei.szReplyId = szReplyId;
				if (type.bOffline)
					dbei.flags |= DBEF_READ;
				if (key->fromme)
					dbei.flags |= DBEF_SENT;
				if (pUser->bIsGroupChat)
					dbei.szUserId = participant;
				ProtoChainRecvMsg(pUser->hContact, dbei);
			}
			// translate statuses into status messages
			else if (type.bOtherStatus || type.bDirectStatus || type.bPeerBroadcast || type.bOtherBroadcast) {
				setUString(pUser->hContact, "StatusMsg", szMessageText);
			}
		}
	}

	if (body->protocolmessage) {
		auto *protoMsg = body->protocolmessage;
		switch (protoMsg->type) {
		case WA__MESSAGE__PROTOCOL_MESSAGE__TYPE__APP_STATE_SYNC_KEY_SHARE:
			for (int i = 0; i < protoMsg->appstatesynckeyshare->n_keys; i++) {
				auto *it = protoMsg->appstatesynckeyshare->keys[i];
				auto &keyid = it->keyid->keyid;
				auto &keydata = it->keydata->keydata;

				CMStringA szSetting(FORMAT, "AppSyncKey%d", decodeBigEndian(keyid));
				db_set_blob(0, m_szModuleName, szSetting, keydata.data, (unsigned)keydata.len);
			}
			break;

		case WA__MESSAGE__PROTOCOL_MESSAGE__TYPE__APP_STATE_FATAL_EXCEPTION_NOTIFICATION:
			break;

		case WA__MESSAGE__PROTOCOL_MESSAGE__TYPE__INITIAL_SECURITY_NOTIFICATION_SETTING_SYNC:
			return true;

		case WA__MESSAGE__PROTOCOL_MESSAGE__TYPE__HISTORY_SYNC_NOTIFICATION:
			debugLogA("History sync notification");
			if (auto *pHist = protoMsg->historysyncnotification) {
				MBinBuffer buf(DownloadEncryptedFile(directPath2url(pHist->directpath), pHist->mediakey, "History"));
				if (!buf.isEmpty()) {
					MBinBuffer inflate(Utils_Unzip(unpadBuffer16(buf)));

					proto::HistorySync sync(inflate);
					if (sync) {
						ProcessHistorySync(sync);
						return true;
					}
				}
			}
			break;

		case WA__MESSAGE__PROTOCOL_MESSAGE__TYPE__REVOKE:
			break;

		case WA__MESSAGE__PROTOCOL_MESSAGE__TYPE__EPHEMERAL_SETTING:
			if (pUser) {
				setDword(pUser->hContact, DBKEY_EPHEMERAL_TS, timestamp);
				setDword(pUser->hContact, DBKEY_EPHEMERAL_EXPIRE, protoMsg->ephemeralexpiration);
			}
			break;
		}
	}
	else if (body->reactionmessage) {
		debugLogA("Got a reaction to a message");
	}
	else if (msg.has_messagestubtype) {
		switch (msg.messagestubtype) {
		case WA__WEB_MESSAGE_INFO__STUB_TYPE__GROUP_PARTICIPANT_LEAVE:
		case WA__WEB_MESSAGE_INFO__STUB_TYPE__GROUP_PARTICIPANT_REMOVE:
			debugLogA("Participant %s removed from chat", participant);
			break;

		case WA__WEB_MESSAGE_INFO__STUB_TYPE__GROUP_PARTICIPANT_ADD:
		case WA__WEB_MESSAGE_INFO__STUB_TYPE__GROUP_PARTICIPANT_INVITE:
		case WA__WEB_MESSAGE_INFO__STUB_TYPE__GROUP_PARTICIPANT_ADD_REQUEST_JOIN:
			debugLogA("Participant %s added to chat", participant);
			break;

		case WA__WEB_MESSAGE_INFO__STUB_TYPE__GROUP_PARTICIPANT_DEMOTE:
			debugLogA("Participant %s demoted", participant);
			break;

		case WA__WEB_MESSAGE_INFO__STUB_TYPE__GROUP_PARTICIPANT_PROMOTE:
			debugLogA("Participant %s promoted", participant);
			break;

		case WA__WEB_MESSAGE_INFO__STUB_TYPE__GROUP_CHANGE_ANNOUNCE:
			debugLogA("Groupchat announce");
			break;

		case WA__WEB_MESSAGE_INFO__STUB_TYPE__GROUP_CHANGE_RESTRICT:
			debugLogA("Groupchat restriction");
			break;

		case WA__WEB_MESSAGE_INFO__STUB_TYPE__GROUP_CHANGE_SUBJECT:
			debugLogA("Groupchat subject was changed");
			break;
		}
	}
	return false;
}

/////////////////////////////////////////////////////////////////////////////////////////

void WhatsAppProto::OnReceiveAck(const WANode &node)
{
	auto *pUser = FindUser(node.getAttr("from"));
	if (pUser == nullptr)
		return;

	if (!mir_strcmp(node.getAttr("class"), "message")) {
		WAOwnMessage tmp(0, 0, node.getAttr("id"));
		{
			mir_cslock lck(m_csOwnMessages);
			if (auto *pOwn = m_arOwnMsgs.find(&tmp)) {
				tmp.pktId = pOwn->pktId;
				m_arOwnMsgs.remove(pOwn);
			}
			else return;
		}
		ProtoBroadcastAck(pUser->hContact, ACKTYPE_MESSAGE, ACKRESULT_SUCCESS, (HANDLE)tmp.pktId, (LPARAM)tmp.szMessageId.c_str());
	}
}

/////////////////////////////////////////////////////////////////////////////////////////

static bool AddUniqueJid(OBJLIST<WAJid> &target, const WAJid &jid)
{
	for (auto &it : target) {
		if (it->device == jid.device && it->agent == jid.agent && it->user == jid.user && it->server == jid.server)
			return false;
	}

	target.insert(new WAJid(jid));
	return true;
}

static void AddUniqueJid(LIST<char> &target, const char *jid)
{
	for (auto &it : target)
		if (!mir_strcmp(it, jid))
			return;

	target.insert(mir_strdup(jid));
}

bool WhatsAppProto::CreateMsgParticipant(WANode *pParticipants, const WAJid &jid, const MBinBuffer &orig, const char *pszMediaType)
{
	int type = 0;

	try {
		MBinBuffer pBuffer(m_signalStore->encryptSignalProto(jid, orig, type));

		auto *pNode = pParticipants->addChild("to");
		pNode->addAttr("jid", jid.toString());

		auto *pEnc = pNode->addChild("enc");
		*pEnc << CHAR_PARAM("v", "2") << CHAR_PARAM("type", (type == 3) ? "pkmsg" : "msg");
		if (pszMediaType && *pszMediaType)
			*pEnc << CHAR_PARAM("mediatype", pszMediaType);
		pEnc->content.assign(pBuffer.data(), pBuffer.length());
	}
	catch (const char *pszError) {
		if (pszError == nullptr)
			pszError = "unknown error";
		debugLogA("Cannot encrypt message for %s: %s", jid.toString().c_str(), pszError);
	}
	
	return type == 3;
}

int WhatsAppProto::SendTextMessage(const char *jid, const char *pszMsg)
{
	Wa__Message__ExtendedTextMessage extMessage;
	extMessage.text = (char *)pszMsg;

	Wa__Message body;
	body.extendedtextmessage = &extMessage;
	return SendMessageBody(jid, body);
}

// pszMediaType != nullptr means a media message: its id is returned via pszMsgId and no own-message ack is tracked
int WhatsAppProto::SendMessageBody(const char *jid, Wa__Message &body, const char *pszMediaType, CMStringA *pszMsgId)
{
	WAJid toJid(jid);
	auto localDeviceId = (int)getDword(DBKEY_DEVICE_ID);

	// send task creation
	auto *pTask = new WASendTask(jid, pszMediaType);
	if (pszMsgId)
		*pszMsgId = pTask->szMsgId;

	LIST<char> arCheckList(1);
	if (toJid.isGroup()) {
		MBinBuffer encodedMsg(proto::Serialize(&body));
		padBuffer16(encodedMsg);

		MBinBuffer skmsgKey;
		MBinBuffer cipherText(m_signalStore->encryptSenderKey(toJid, m_szJid, encodedMsg, skmsgKey));

		auto *pEnc = pTask->payLoad.addChild("enc");
		*pEnc << CHAR_PARAM("v", "2") << CHAR_PARAM("type", "skmsg");
		if (pszMediaType)
			*pEnc << CHAR_PARAM("mediatype", pszMediaType);
		pEnc->content.append(cipherText.data(), cipherText.length());

		Wa__Message__SenderKeyDistributionMessage sentBody;
		sentBody.axolotlsenderkeydistributionmessage.data = skmsgKey.data();
		sentBody.axolotlsenderkeydistributionmessage.len = skmsgKey.length();
		sentBody.has_axolotlsenderkeydistributionmessage = true;
		sentBody.groupid = (char*)jid;

		Wa__Message msg;
		msg.senderkeydistributionmessage = &sentBody;

		pTask->content.append(proto::Serialize(&msg));

		if (auto *pChatUser = FindUser(jid)) {
			if (pChatUser->si) {
				for (auto &it : pChatUser->si->arUsers) {
					T2Utf userJid(it->pszUID);
					auto *pUser = FindUser(userJid);
					if (pUser == nullptr)
						m_arUsers.insert(pUser = new WAUser(INVALID_CONTACT_ID, userJid, false));
					if (pUser->bDeviceInit) {
						for (auto &jt : pUser->arDevices) {
							AddUniqueJid(pTask->arDest, *jt);
							if (getBlob(MSignalSession(jt->user, jt->device).getSetting()).isEmpty())
								AddUniqueJid(arCheckList, pUser->szId);
						}
					}
					else AddUniqueJid(arCheckList, userJid);
				}
			}
		}
	}
	else {
		pTask->content.append(proto::Serialize(&body));

		Wa__Message__DeviceSentMessage sentBody;
		sentBody.message = &body;
		sentBody.destinationjid = (char*)jid;

		Wa__Message msg;
		msg.devicesentmessage = &sentBody;

		pTask->selfContent.append(proto::Serialize(&msg));

		if (auto *pUser = FindUser(jid)) {
			if (pUser->szId != m_szJid) {
				if (pUser->bDeviceInit) {
					for (auto &it : pUser->arDevices) {
						AddUniqueJid(pTask->arDest, *it);
						if (getBlob(MSignalSession(it->user, it->device).getSetting()).isEmpty())
							AddUniqueJid(arCheckList, pUser->szId);
					}
				}
				else AddUniqueJid(arCheckList, pUser->szId);

				if (pTask->arDest.getCount() == 0)
					AddUniqueJid(arCheckList, pUser->szId);
			}
		}
		else AddUniqueJid(arCheckList, jid);
	}

	padBuffer16(pTask->content);
	if (!pTask->selfContent.isEmpty())
		padBuffer16(pTask->selfContent);

	if (auto *pOwnUser = FindUser(m_szJid)) {
		if (pOwnUser->bDeviceInit) {
			for (auto &it : pOwnUser->arDevices) {
				if (it->device != localDeviceId) {
					AddUniqueJid(toJid.isGroup() ? pTask->arDest : pTask->arSelfDest, *it);
					if (getBlob(MSignalSession(it->user, it->device).getSetting()).isEmpty())
						AddUniqueJid(arCheckList, pOwnUser->szId);
				}
			}
		}
		else AddUniqueJid(arCheckList, pOwnUser->szId);
	}
	else AddUniqueJid(arCheckList, m_szJid);

	if (!toJid.isGroup() && pTask->arSelfDest.getCount() == 0)
		AddUniqueJid(arCheckList, m_szJid);

	// generate & reserve packet id
	int pktId;
	{
		mir_cslock lck(m_csOwnMessages);
		pktId = m_iPacketId++;
		if (pszMediaType == nullptr)
			m_arOwnMsgs.insert(new WAOwnMessage(pktId, jid, pTask->szMsgId));
	}

	// if some keys are missing, schedule task for execution & retrieve keys
	if (arCheckList.getCount()) {
		SendUsync(arCheckList, pTask);
		for (auto &it : arCheckList)
			mir_free(it);
	}
	else // otherwise simply execute the task
		SendTask(pTask);

	return pktId;
}

void WhatsAppProto::FinishTask(WASendTask *pTask)
{
	WAJid toJid(pTask->payLoad.getAttr("to"));
	auto localDeviceId = (int)getDword(DBKEY_DEVICE_ID);

	if (auto *pUser = FindUser(pTask->payLoad.getAttr("to"))) {
		if (pUser->bIsGroupChat) {
			for (auto &it : pUser->si->getUserList())
				if (auto *pChatUser = FindUser(T2Utf(it->pszUID)))
					for (auto &cc: pChatUser->arDevices)
						AddUniqueJid(pTask->arDest, *cc);
		}
		else for (auto &it : pUser->arDevices)
			AddUniqueJid(pTask->arDest, *it);
	}

	if (auto *pOwnUser = FindUser(m_szJid)) {
		for (auto &it : pOwnUser->arDevices) {
			if (it->device != localDeviceId)
				AddUniqueJid(toJid.isGroup() ? pTask->arDest : pTask->arSelfDest, *it);
		}
	}

	SendTask(pTask);
}

void WhatsAppProto::SendTask(WASendTask *pTask)
{
	// pack all data and send the whole payload
	bool shouldIncludeIdentity = false;
	auto *pParticipants = pTask->payLoad.addChild("participants");

	for (auto &it : pTask->arDest)
		shouldIncludeIdentity |= CreateMsgParticipant(pParticipants, *it, pTask->content, pTask->szMediaType);

	for (auto &it : pTask->arSelfDest)
		shouldIncludeIdentity |= CreateMsgParticipant(pParticipants, *it, pTask->selfContent, pTask->szMediaType);

	if (shouldIncludeIdentity) {
		MBinBuffer encIdentity(m_signalStore->encodeSignedIdentity(true));
		auto *pNode = pTask->payLoad.addChild("device-identity");
		pNode->content.assign(encIdentity.data(), encIdentity.length());
	}

	WSSendNode(pTask->payLoad);
	delete pTask;
}
