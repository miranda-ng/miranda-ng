/*
Copyright (C) 2012-26 Miranda NG team (https://miranda-ng.org)

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation version 2
of the License.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#include "stdafx.h"

// returns 0, if error or no events
uint32_t JabberGetLastContactMessageTime(MCONTACT hContact)
{
	// TODO: time cache can improve performance
	MEVENT hDbEvent = db_event_last(hContact);
	if (!hDbEvent)
		return 0;

	DB::EventInfo dbei(hDbEvent, false);
	return (dbei) ? dbei.getUnixtime() : 0;
}

/////////////////////////////////////////////////////////////////////////////////////////
// common message processing function

void CJabberProto::MessageProcess(XmppMsg &M)
{
	MessageHandleMam(M);

	if (M.from == nullptr) {
		debugLogA("no 'from' attribute, returning");
		return;
	}

	M.pFromResource = new pResourceStatus(ResourceInfoFromJID(M.from));

	// Message receipts delivery request. Reply here, before a call to HandleMessagePermanent() to make sure message receipts are handled for external plugins too.
	if (IsSendAck(HContactFromJID(M.from)) && M.bEnableDelivery && (!M.type || mir_strcmpi(M.type, "error"))) {
		bool bSendReceipt = XmlGetChildByTag(M.node, "request", "xmlns", JABBER_FEAT_MESSAGE_RECEIPTS) != 0;
		bool bSendMark = XmlGetChildByTag(M.node, "markable", "xmlns", JABBER_FEAT_CHAT_MARKERS) != 0;
		if (bSendReceipt || bSendMark) {
			XmlNode reply("message"); reply << XATTR("to", M.from) << XATTR("id", M.idStr);
			if (bSendReceipt) {
				if (*M.pFromResource)
					(*M.pFromResource)->m_jcbManualDiscoveredCaps |= JABBER_CAPS_MESSAGE_RECEIPTS;
				reply << XCHILDNS("received", JABBER_FEAT_MESSAGE_RECEIPTS) << XATTR("id", M.idStr);
			}
			if (bSendMark) {
				if (*M.pFromResource)
					(*M.pFromResource)->m_jcbManualDiscoveredCaps |= JABBER_CAPS_CHAT_MARKERS;
				reply << XCHILDNS("received", JABBER_FEAT_CHAT_MARKERS) << XATTR("id", M.idStr);
			}
			M.info->send(reply);
		}
	}

	if (m_messageManager.HandleMessagePermanent(M.node, M.info)) {
		debugLogA("permanent message handler succeeded, returning");
		return;
	}

	if (auto *retractNode = XmlGetChildByTag(M.node, "retract", "xmlns", JABBER_FEAT_RETRACT))
		if (auto *szId = XmlGetAttr(retractNode, "id")) {
			MEVENT hEvent = db_event_getById(m_szModuleName, szId);
			if (hEvent)
				db_event_delete(hEvent, CDF_FROM_SERVER);
			else if (!m_bMamRetractMissLogged) {
				// XEP-0424 lets the retracting client name the message by any id it holds, while a
				// database row carries exactly one: an event is stored under the archive id when MAM
				// supplied one and under the stanza id otherwise (MessageProcess), and matching an
				// archived copy against the live row rewrites that field to the archive id. A peer
				// retracting by its own stanza id after that match can no longer be paired with the
				// row, and the message stays on screen as a ghost. The id is the one thing a support
				// request would be missing, so it goes into the log -- once per session.
				m_bMamRetractMissLogged = true;
				debugLogA("XEP-0424: a retract named the message id '%s', which the local database doesn't hold -- the message stays where it is", szId);
			}
			return;
		}

	MessageHandleCarbon(M);

	M.hContact = HContactFromJID(M.from);
	JABBER_LIST_ITEM *chatItem = ListGetItemPtr(LIST_CHATROOM, M.from);
	if (chatItem) {
		auto *xCaptcha = XmlFirstChild(M.node, "captcha");
		if (xCaptcha)
			if (ProcessCaptcha(xCaptcha, M.node, m_ThreadInfo)) {
				debugLogA("captcha processing succeeded, returning");
				return;
			}
	}

	auto *bodyNode = XmlGetChildByTag(M.node, "body", "xml:lang", m_tszSelectedLang);
	if (bodyNode == nullptr)
		bodyNode = XmlFirstChild(M.node, "body");

	auto *subject = XmlGetChildText(M.node, "subject");
	if (subject) {
		M.szMessage.Append("Subject: ");
		M.szMessage.Append(subject);
		M.szMessage.Append("\r\n");
	}

	if (M.szMessage) if (auto *n = XmlGetChildByTag(M.node, "addresses", "xmlns", JABBER_FEAT_EXT_ADDRESSING)) {
		auto *addressNode = XmlGetChildByTag(n, "address", "type", "ofrom");
		if (addressNode) {
			const char *szJid = XmlGetAttr(addressNode, "jid");
			if (szJid) {
				M.szMessage.AppendFormat(TranslateU("Message redirected from: %s\r\n"), M.from);
				M.from = szJid;
				// rewrite hContact
				M.hContact = HContactFromJID(M.from);
			}
		}
	}

	if (bodyNode != nullptr)
		M.szMessage.Append(bodyNode->GetText());

	// If a message is M.from a stranger (not in roster), item is nullptr
	JABBER_LIST_ITEM *item = ListGetItemPtr(LIST_ROSTER, M.from);
	if (item == nullptr)
		item = ListGetItemPtr(LIST_VCARD_TEMP, M.from);

	MessageHandleChatstates(M);

	// message receipts delivery notification
	if (auto *n = XmlGetChildByTag(M.node, "received", "xmlns", JABBER_FEAT_MESSAGE_RECEIPTS)) {
		int nPacketId = JabberGetPacketID(n);
		if (nPacketId == -1)
			nPacketId = JabberGetPacketID(M.node);
		if (nPacketId != -1)
			ProtoBroadcastAck(M.hContact, ACKTYPE_MESSAGE, ACKRESULT_SUCCESS, (HANDLE)nPacketId, LPARAM(M.idStr));

		db_event_delivered(M.hContact, 0);
	}

	if (auto *n = XmlGetChildByTag(M.node, "displayed", "xmlns", JABBER_FEAT_CHAT_MARKERS))
		if (g_plugin.bMessageState)
			CallService(MS_MESSAGESTATE_UPDATE, M.hContact, MRD_TYPE_READ);

	// Timestamp
	time_t now = time(0);
	bool bOffline = false;
	if (!M.msgTime) {
		if (auto *n = JabberProcessDelay(M.node, M.msgTime)) {
			if ((m_ThreadInfo->jabberServerCaps & JABBER_CAPS_MSGOFFLINE) && !mir_strcmp(n->GetText(), "Offline Storage"))
				bOffline = true;

			if (m_bFixIncorrectTimestamps && (M.msgTime > now || (M.hContact && (M.msgTime < (time_t)JabberGetLastContactMessageTime(M.hContact)))))
				M.msgTime = now;
		}
		else M.msgTime = now;
	}

	// XEP-0224 support (Attention/Nudge)
	if (XmlGetChildByTag(M.node, "attention", "xmlns", JABBER_FEAT_ATTENTION)) {
		if (!M.hContact)
			M.hContact = CreateTemporaryContact(M.from, chatItem);
		if (M.hContact)
			NotifyEventHooks(m_hEventNudge, M.hContact, 0);
	}

	if (auto *n = XmlGetChildByTag(M.node, "confirm", "xmlns", JABBER_FEAT_HTTP_AUTH)) if (m_bAcceptHttpAuth) {
		auto *szId = XmlGetAttr(n, "id");
		auto *szMethod = XmlGetAttr(n, "method");
		auto *szUrl = XmlGetAttr(n, "url");
		if (!szId || !szMethod || !szUrl) {
			debugLogA("missing attributes in confirm, returning");
			return;
		}

		CJabberHttpAuthParams *pParams = (CJabberHttpAuthParams *)mir_calloc(sizeof(CJabberHttpAuthParams));
		memset(pParams, 0, sizeof(CJabberHttpAuthParams));
		pParams->m_nType = CJabberHttpAuthParams::MSG;
		pParams->m_szFrom = mir_strdup(M.from);
		pParams->m_szThreadId = mir_strdup(XmlGetChildText(M.node, "thread"));
		pParams->m_szId = mir_strdup(szId);
		pParams->m_szMethod = mir_strdup(szMethod);
		pParams->m_szUrl = mir_strdup(szUrl);

		AddClistHttpAuthEvent(pParams);
		debugLogA("http auth event added, returning");
		return;
	}

	MessageHandleOmemo(M);

	// parsing extensions
	for (auto *xNode : TiXmlEnum(M.node)) {
		if (0 != mir_strcmp(xNode->Name(), "x"))
			continue;

		auto *pszXmlns = XmlGetAttr(xNode, "xmlns");
		if (pszXmlns == nullptr)
			continue;

		if (!mir_strcmp(pszXmlns, "jabber:x:encrypted")) {
			auto *ptszText = xNode->GetText();
			if (ptszText == nullptr) {
				debugLogA("OMEMO: no 'encrypted' attribute, returning");
				return;
			}

			if (M.carbon && M.dbei.bSent)
				M.szMessage = TranslateU("Unable to decrypt a carbon copy of the encrypted outgoing message");
			else {
				// XEP-0027 is not strict enough, different clients have different implementations
				// additional validation is required

				CMStringA tempstring;
				if (!strstr(ptszText, PGP_PROLOG))
					tempstring.Format("%s%s%s", PGP_PROLOG, ptszText, PGP_EPILOG);
				else
					tempstring = ptszText;

				M.szMessage += tempstring;
			}
		}
		else if (!mir_strcmp(pszXmlns, JABBER_FEAT_OOB2)) {
			if (auto *url = XmlGetChildText(xNode, "url"))
				FileProcessHttpDownload(M.dbei, url, XmlGetChildText(xNode, "desc"));
			else
				debugLogA("No URL in OOB file transfer, ignoring");
		}
		else if (!mir_strcmp(pszXmlns, JABBER_FEAT_MUC_USER)) {
			auto *inviteNode = XmlFirstChild(xNode, "invite");
			if (inviteNode != nullptr) {
				auto *inviteReason = XmlGetChildText(inviteNode, "reason");
				if (inviteReason == nullptr)
					inviteReason = M.szMessage;
				if (!(m_bIgnoreMUCInvites))
					GroupchatProcessInvite(M.from, XmlGetAttr(inviteNode, "from"), inviteReason, XmlGetChildText(xNode, "password"));
				return;
			}
		}
		else if (!mir_strcmp(pszXmlns, JABBER_FEAT_ROSTER_EXCHANGE) && item != nullptr && (item->subscription == SUB_BOTH || item->subscription == SUB_TO)) {
			char chkJID[JABBER_MAX_JID_LEN] = "@";
			JabberStripJid(M.from, chkJID + 1, _countof(chkJID) - 1);
			for (auto *iNode : TiXmlFilter(xNode, "item")) {
				auto *action = XmlGetAttr(iNode, "action");
				auto *jid = XmlGetAttr(iNode, "jid");
				auto *nick = XmlGetAttr(iNode, "name");
				auto *group = XmlGetChildText(iNode, "group");
				if (action && jid && strstr(jid, chkJID)) {
					if (!mir_strcmp(action, "add")) {
						MCONTACT cc = DBCreateContact(jid, nick, false, false);
						if (group)
							db_set_utf(cc, "CList", "Group", group);
					}
					else if (!mir_strcmp(action, "delete")) {
						MCONTACT cc = HContactFromJID(jid);
						if (cc)
							db_delete_contact(cc, CDF_FROM_SERVER);
					}
				}
			}
		}
		else if (!mir_strcmp(pszXmlns, JABBER_FEAT_DIRECT_MUC_INVITE)) {
			auto *inviteReason = xNode->GetText();
			if (!inviteReason)
				inviteReason = M.szMessage;
			if (!(m_bIgnoreMUCInvites))
				GroupchatProcessInvite(XmlGetAttr(xNode, "jid"), M.from, inviteReason, nullptr);
			return;
		}
	}

	M.szMessage += ExtractImage(M.node);

	// all service info was already processed
	if (M.dbei.eventType == EVENTTYPE_MESSAGE && M.szMessage.IsEmpty()) {
		debugLogA("empty message, returning");
		return;
	}

	// An archive id is a correlation key for the archive, not an authenticity token (that is what
	// `by` is for, see MessageHandleMam()). XEP-0313 never requires a live stanza to carry one and
	// XEP-0359 is optional, so the old `return` here -- taken whenever the server happened to
	// report a non-zero archive default -- discarded every live message against a server that
	// advertises urn:xmpp:mam:2 in disco without implementing urn:xmpp:sid:0.
	if (M.szMamMsgId == nullptr) {
		M.szMamMsgId = M.idStr;
		if (M.szMamMsgId == nullptr)
			// XEP-0359 origin-id is echoed by relays that strip foreign stanza-id elements.
			if (auto *n = XmlGetChildByTag(M.node, "origin-id", "xmlns", JABBER_FEAT_SID))
				M.szMamMsgId = n->Attribute("id");

		if (M.szMamMsgId == nullptr && m_bEnableMam && !m_bMamNoIdLogged) {
			m_bMamNoIdLogged = true;
			debugLogA("MAM: a message arrived with neither an archive id nor a stanza id, "
				"it cannot be deduplicated against the archive");
		}
	}

	M.szMessage.Replace("\n", "\r\n");

	if (item != nullptr) {
		if (M.pFromResource) {
			JABBER_RESOURCE_STATUS *pLast = item->m_pLastSeenResource;
			item->m_pLastSeenResource = *M.pFromResource;
			if (item->resourceMode == RSMODE_LASTSEEN && pLast == *M.pFromResource)
				UpdateMirVer(item);
		}
	}

	// Create a temporary contact, if needed
	if (M.hContact == 0) {
		if (item)
			M.hContact = item->hContact;
		else
			M.hContact = CreateTemporaryContact(M.from, chatItem);
	}
	if (!bOffline)
		CallService(MS_PROTO_CONTACTISTYPING, M.hContact, PROTOTYPE_CONTACTTYPING_OFF);

	// Add a message to database
	M.dbei.iTimestamp = (uint32_t)M.msgTime;
	M.dbei.szId = (M.szMamMsgId) ? M.szMamMsgId : M.idStr;

	MEVENT hDbEVent = 0;
	if (M.dbei.eventType == EVENTTYPE_FILE) {
		M.dbei.flags |= DBEF_TEMPORARY;
		hDbEVent = (MEVENT)ProtoChainRecvFile(M.hContact, DB::FILE_BLOB(M.dbei), M.dbei);
	}
	else {
		if (M.dbei) {
			replaceStr(M.dbei.pBlob, M.szMessage);
			db_event_edit(M.dbei.getEvent(), &M.dbei, true);
		}
		else {
			M.dbei.pBlob = M.szMessage.GetBuffer();
			hDbEVent = (MEVENT)ProtoChainRecvMsg(M.hContact, M.dbei);
		}
	}

	if (M.idStr && hDbEVent)
		m_arChatMarks.insert(new CChatMark(hDbEVent, M.idStr, M.from));
}

/////////////////////////////////////////////////////////////////////////////////////////
// Message Archive processing

void CJabberProto::MessageHandleMam(XmppMsg &M)
{
	if (auto *mamResult = XmlGetChildByTag(M.node, "result", "xmlns", JABBER_FEAT_MAM)) {
		M.dbei.bRead = true;
		M.szMamMsgId = XmlGetAttr(mamResult, "id");

		// Cursor bookkeeping goes first: the skip probe exists to move the live cursor and
		// nothing else, and it returns below before the message is ever looked at.
		auto *queryId = XmlGetAttr(mamResult, "queryid");
		bool bHistoryQuery = queryId != nullptr && !mir_strcmp(queryId, MAM_QUERY_HIST);
		if (M.szMamMsgId != nullptr && !bHistoryQuery)
			setString("LastMamId:live", M.szMamMsgId);

		// counted per archived stanza of the catch-up, reported by OnIqMamFin once the chain ends
		if (queryId != nullptr && !mir_strcmp(queryId, MAM_QUERY_LIVE))
			m_nMamCaughtUp++;

		// in this query we need to receive message ids only
		if (queryId != nullptr && !mir_strcmp(queryId, MAM_QUERY_SKIP))
			return;

		auto *xmlForwarded = XmlGetChildByTag(mamResult, "forwarded", "xmlns", JABBER_XMLNS_FORWARD);
		if (auto *xmlMessage = XmlFirstChild(xmlForwarded, "message")) {
			M.node = xmlMessage;
			M.type = XmlGetAttr(M.node, "type");
			M.from = XmlGetAttr(M.node, "from");
			auto *to = XmlGetAttr(M.node, "to");

			M.idStr = XmlGetAttr(M.node, "id");

			// Look the message up under the key it was stored under. MessageProcess() writes the
			// archive id when there is one (M.dbei.szId = szMamMsgId ?: idStr), while the server hands
			// out archive ids itself and the id inside <forwarded> is the peer's -- two unrelated
			// strings, so searching by the latter never found the live copy already in the database
			// and every archived message was stored a second time. The stanza id stays as the
			// fallback for messages stored before an archive id was known for them.
			MEVENT hEvent = 0;
			if (M.szMamMsgId != nullptr)
				hEvent = db_event_getById(m_szModuleName, M.szMamMsgId);
			if (hEvent == 0 && M.idStr != nullptr)
				hEvent = db_event_getById(m_szModuleName, M.idStr);
			if (hEvent) {
				M.dbei = hEvent;
				M.dbei.fetch();
			}

			char szJid[JABBER_MAX_JID_LEN];
			JabberStripJid(M.from, szJid, _countof(szJid));
			if (!mir_strcmpi(szJid, m_szJabberJID)) {
				M.dbei.bSent = true;
				std::swap(M.from, to);
			}

			// A history download must not move the account's live cursor (B3): it walks one
			// contact backwards through years of traffic, and the account cursor would end up
			// pointing at the oldest stored stanza -- which the next login then takes as
			// `after=`, re-downloading or skipping real traffic. Its own progress belongs to a
			// per-contact key, named after the peer of the archived stanza (M.from, after the
			// swap above, whichever way the message went).
			if (bHistoryQuery && M.szMamMsgId != nullptr && M.from != nullptr) {
				char szPeer[JABBER_MAX_JID_LEN];
				JabberStripJid(M.from, szPeer, _countof(szPeer));
				CMStringA szCursorName;
				szCursorName.Format("LastMamId:%s", szPeer);
				setString(szCursorName, M.szMamMsgId);
			}
		}

		JabberProcessDelay(xmlForwarded, M.msgTime);

		M.bEnableDelivery = false;

		// Whether archived messages arrive read is a property of the query that asked for them, not
		// of the account: a history download the user started by hand shouldn't flash a thousand
		// unread events, a catch-up of what came in while we were offline should. It used to be a
		// member that the history menu latched to true and only the cursor probe ever cleared, so
		// one click on "Load history" silenced every later catch-up as well -- and until one of
		// those two ran, the flag was uninitialised memory (the instance is `new`'d, never zeroed),
		// which decided the read state of the first archived message of a session at random.
		M.dbei.bRead = bHistoryQuery;
	}

	// XEP-0359: an id says nothing without its issuer -- `by` names the entity that generated it,
	// and ids of different issuers live in independent spaces. Every server that lets a client
	// inject <stanza-id> strips ids issued to somebody else (Prosody mod_mam.lua strip_stanza_id,
	// Openfire removeSpoofedStanzaIDs), so an id whose `by` isn't us is either the peer's own id or
	// a spoofing attempt. Taking it for ours would hand a foreign string to the MAM cursor and to
	// the db dedup key, where our own message with a colliding id is then dropped as a duplicate.
	// A live stanza may carry one id per archiving entity, so scan the elements, don't pick one.
	for (auto *n : TiXmlFilter(M.node, "stanza-id")) {
		auto *szXmlns = XmlGetAttr(n, "xmlns");
		if (szXmlns == nullptr || mir_strcmp(szXmlns, JABBER_FEAT_SID))
			continue;

		auto *szId = n->Attribute("id");
		auto *szBy = n->Attribute("by");
		if (szId == nullptr || szBy == nullptr)
			continue;

		if (!IsMyOwnJID(szBy)) {
			// Once per session: whoever does this does it on every stanza.
			if (!m_bMamForeignSidLogged) {
				m_bMamForeignSidLogged = true;
				debugLogA("MAM: <stanza-id by='%s'> was not issued to us, ignoring its id", szBy);
			}
			continue;
		}

		M.szMamMsgId = szId;
		setString("LastMamId:live", M.szMamMsgId);
		break;
	}
}

/////////////////////////////////////////////////////////////////////////////////////////
// carbon copies processing

void CJabberProto::MessageHandleCarbon(XmppMsg &M)
{
	// Handle carbons. The message MUST be coming from our bare JID.
	if (IsMyOwnJID(M.from)) {
		M.carbon = XmlGetChildByTag(M.node, "received", "xmlns", JABBER_FEAT_CARBONS);
		if (!M.carbon) {
			if (M.carbon = XmlGetChildByTag(M.node, "sent", "xmlns", JABBER_FEAT_CARBONS))
				M.dbei.bSent = true;
		}
		if (M.carbon) {
			// If carbons are disabled in options, we should ignore occasional carbons sent to us by server
			if (!m_bEnableCarbons) {
				debugLogA("carbons aren't enabled, returning");
				return;
			}

			M.dbei.bRead = true;
			auto *xmlForwarded = XmlGetChildByTag(M.carbon, "forwarded", "xmlns", JABBER_XMLNS_FORWARD);
			auto *xmlMessage = XmlFirstChild(xmlForwarded, "message");
			// Carbons MUST have forwarded/message content
			if (xmlMessage == nullptr) {
				debugLogA("no 'forwarded' attribute in carbons, returning");
				return;
			}

			// Unwrap the carbon in any case
			M.node = xmlMessage;
			M.type = XmlGetAttr(M.node, "type");

			if (!M.dbei.bSent) {
				// Received should just be treated like incoming messages, except maybe not flash the flasher. Simply unwrap.
				M.from = XmlGetAttr(M.node, "from");
				if (M.from == nullptr) {
					debugLogA("no 'from' attribute in carbons, returning");
					return;
				}
			}
			else {
				// Sent should set SENT flag and invert from/to.
				M.from = XmlGetAttr(M.node, "to");
				if (M.from == nullptr) {
					debugLogA("no 'to' attribute in carbons, returning");
					return;
				}
			}
		}
	}
}

/////////////////////////////////////////////////////////////////////////////////////////
// OMEMO processing

bool CJabberProto::MessageHandleOmemo(XmppMsg &M)
{
	if (m_bUseOMEMO)
		if (auto *encNode = XmlGetChildByTag(M.node, "encrypted", "xmlns", JABBER_FEAT_OMEMO))
			return OmemoHandleMessage(M, encNode);

	return false;
}

/////////////////////////////////////////////////////////////////////////////////////////
// chat states' processing

void CJabberProto::MessageHandleChatstates(XmppMsg &M)
{
	// check chatstates availability
	if (*M.pFromResource && XmlGetChildByTag(M.node, "active", "xmlns", JABBER_FEAT_CHATSTATES))
		(*M.pFromResource)->m_jcbManualDiscoveredCaps |= JABBER_CAPS_CHATSTATES;

	// chatstates composing event
	if (M.hContact && XmlGetChildByTag(M.node, "composing", "xmlns", JABBER_FEAT_CHATSTATES))
		CallService(MS_PROTO_CONTACTISTYPING, M.hContact, 60);

	// chatstates paused event
	if (M.hContact && XmlGetChildByTag(M.node, "paused", "xmlns", JABBER_FEAT_CHATSTATES))
		CallService(MS_PROTO_CONTACTISTYPING, M.hContact, PROTOTYPE_CONTACTTYPING_OFF);

	// chatstates inactive event
	if (M.hContact && XmlGetChildByTag(M.node, "inactive", "xmlns", JABBER_FEAT_CHATSTATES))
		CallService(MS_PROTO_CONTACTISTYPING, M.hContact, PROTOTYPE_CONTACTTYPING_OFF);
	
	// chatstates gone event
	if (M.hContact && XmlGetChildByTag(M.node, "gone", "xmlns", JABBER_FEAT_CHATSTATES) && m_bLogChatstates) {
		char bEventType = JABBER_DB_EVENT_CHATSTATES_GONE; // gone event
		DBEVENTINFO _dbei = {};
		_dbei.pBlob = &bEventType;
		_dbei.cbBlob = 1;
		_dbei.eventType = EVENTTYPE_JABBER_CHATSTATES;
		_dbei.flags = DBEF_READ;
		_dbei.iTimestamp = time(0);
		_dbei.szModule = m_szModuleName;
		db_event_add(M.hContact, &_dbei);
	}
}
