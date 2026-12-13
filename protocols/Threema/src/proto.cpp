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

Protocol interface to Miranda: status, sending, search/add.
*/

#include "stdafx.h"

static int compareOwnMessages(const TOwnMessage *p1, const TOwnMessage *p2)
{
	if (p1->id == p2->id)
		return 0;
	return (p1->id < p2->id) ? -1 : 1;
}

CThreemaProto::CThreemaProto(const char *szModuleName, const wchar_t *wszUserName) :
	PROTO<CThreemaProto>(szModuleName, wszUserName),
	m_arOwnMsg(10, compareOwnMessages),
	m_arTransfers(1, PtrKeySortT),
	m_wszGroup(this, "GroupName", L"Threema"),
	m_wszDeviceLabel(this, "DeviceLabel", L"Miranda NG")
{
	HookProtoEvent(ME_OPT_INITIALISE, &CThreemaProto::OnOptionsInit);

	// Received files are stored as already downloaded cloud files
	CreateProtoService(PS_OFFLINEFILE, &CThreemaProto::SvcOfflineFile);

	// Netlib user: required so that debugLogA() output appears in the Netlib log
	// (closed automatically by PROTO_INTERFACE's destructor)
	CMStringW wszDescr(FORMAT, TranslateT("%s server connection"), m_tszUserName);
	NETLIBUSER nlu = {};
	nlu.szSettingsModule = m_szModuleName;
	nlu.flags = NUF_OUTGOING | NUF_UNICODE;
	nlu.szDescriptiveName.w = wszDescr.GetBuffer();
	m_hNetlibUser = Netlib_RegisterUser(&nlu);

	// Optional libthreema diagnostic log (path as a hidden setting)
	CMStringA szLog(getMStringA(DB_KEY_LOGFILE));
	if (!szLog.IsEmpty())
		tb_init_logging(szLog, "info");

	debugLogA("%s", tb_version());
}

CThreemaProto::~CThreemaProto()
{
	StopLink();
	StopSession();
}

void CThreemaProto::OnModulesLoaded()
{
	Clist_GroupCreate(0, m_wszGroup);
}

void CThreemaProto::OnShutdown()
{
	StopLink();
	StopSession();
}

/////////////////////////////////////////////////////////////////////////////////////////

INT_PTR CThreemaProto::GetCaps(int type, MCONTACT)
{
	switch (type) {
	case PFLAGNUM_1:
		return PF1_IM | PF1_FILE | PF1_BASICSEARCH | PF1_ADDSEARCHRES | PF1_SERVERCLIST;
	case PFLAGNUM_2:
		return PF2_ONLINE;
	case PFLAGNUM_4:
		return PF4_NOCUSTOMAUTH | PF4_NOAUTHDENYREASON | PF4_SUPPORTTYPING | PF4_IMSENDOFFLINE | PF4_OFFLINEFILES | PF4_SERVERMSGID;
	case PFLAG_UNIQUEIDTEXT:
		return (INT_PTR)TranslateT("Threema ID");
	}
	return 0;
}

/////////////////////////////////////////////////////////////////////////////////////////

int CThreemaProto::SetStatus(int iNewStatus)
{
	// Threema has no presence: online/offline only
	if (iNewStatus != ID_STATUS_OFFLINE)
		iNewStatus = ID_STATUS_ONLINE;

	if (iNewStatus == m_iDesiredStatus && (m_hSession != nullptr || iNewStatus == ID_STATUS_OFFLINE))
		return 0;

	int iOldStatus = m_iStatus;
	m_iDesiredStatus = iNewStatus;

	if (iNewStatus == ID_STATUS_OFFLINE) {
		StopSession();
		m_iStatus = ID_STATUS_OFFLINE;
		setAllContactStatuses(ID_STATUS_OFFLINE);
		ProtoBroadcastAck(0, ACKTYPE_STATUS, ACKRESULT_SUCCESS, (HANDLE)iOldStatus, m_iStatus);
		return 0;
	}

	if (!IsLinked()) {
		// Link first; on success the account connects automatically.
		StartLink();
		m_iDesiredStatus = ID_STATUS_OFFLINE;
		return 0;
	}

	m_iStatus = ID_STATUS_CONNECTING;
	ProtoBroadcastAck(0, ACKTYPE_STATUS, ACKRESULT_SUCCESS, (HANDLE)iOldStatus, m_iStatus);
	StartSession();
	return 0;
}

/////////////////////////////////////////////////////////////////////////////////////////

int CThreemaProto::SendMsg(MCONTACT hContact, MEVENT, const char *pszMessage)
{
	int seq = InterlockedIncrement((LONG *)&m_iMsgSeq);

	CMStringA szId(getMStringA(hContact, DB_KEY_ID));
	if (szId.IsEmpty() || m_hSession == nullptr) {
		ProtoBroadcastAsync(hContact, ACKTYPE_MESSAGE, ACKRESULT_FAILED, (HANDLE)seq, (LPARAM)TranslateT("Not connected"));
		return seq;
	}

	uint64_t msgId = 0;
	if (tb_session_send_text(m_hSession, szId, pszMessage, &msgId) != 0) {
		ProtoBroadcastAsync(hContact, ACKTYPE_MESSAGE, ACKRESULT_FAILED, (HANDLE)seq, (LPARAM)TranslateT("Message could not be queued"));
		return seq;
	}

	m_arOwnMsg.insert(new TOwnMessage(msgId, hContact, seq));
	return seq;
}

TOwnMessage* CThreemaProto::FindOwnMessage(uint64_t id)
{
	TOwnMessage tmp(id, 0, 0);
	return m_arOwnMsg.find(&tmp);
}

/////////////////////////////////////////////////////////////////////////////////////////
// Search: exact Threema ID only (validated via the directory server when adding)

void CThreemaProto::SearchThread(void *param)
{
	ptrW wszId((wchar_t *)param);
	Sleep(100);

	PROTOSEARCHRESULT psr = {};
	psr.cbSize = sizeof(psr);
	psr.flags = PSR_UNICODE;
	psr.id.w = wszId;
	psr.nick.w = wszId;
	psr.firstName.w = L"";
	psr.lastName.w = L"";
	ProtoBroadcastAck(0, ACKTYPE_SEARCH, ACKRESULT_DATA, this, (LPARAM)&psr);
	ProtoBroadcastAck(0, ACKTYPE_SEARCH, ACKRESULT_SUCCESS, this, 0);
}

HANDLE CThreemaProto::SearchBasic(const wchar_t *pwszId)
{
	CMStringW wszId(pwszId);
	wszId.Trim();
	wszId.MakeUpper();
	if (wszId.GetLength() != 8)
		return nullptr;

	ForkThread(&CThreemaProto::SearchThread, wszId.Detach());
	return this;
}

MCONTACT CThreemaProto::AddToList(int flags, PROTOSEARCHRESULT *psr)
{
	CMStringA szId(T2Utf(psr->id.w).get());
	szId.Trim();
	szId.MakeUpper();
	if (szId.GetLength() != 8)
		return 0;

	MCONTACT hContact = GetContact(szId, (flags & PALF_TEMPORARY) != 0);
	if (hContact && !(flags & PALF_TEMPORARY)) {
		Contact::PutOnList(hContact);
		Contact::Hide(hContact, false);

		// Fetch the public key and synchronise the contact with the other devices
		if (getMStringA(hContact, DB_KEY_PUBKEY).IsEmpty() && m_hSession != nullptr)
			tb_session_add_contact(m_hSession, szId);
	}
	return hContact;
}
