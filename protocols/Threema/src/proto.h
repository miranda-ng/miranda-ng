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
*/

#pragma once

// Database keys
#define DB_KEY_ID          "Id"               // Threema ID (account and contacts)
#define DB_KEY_PROFILE     "PasswordProfile"  // prefix "password" -> Miranda encrypts the value
#define DB_KEY_PUBKEY      "PublicKey"
#define DB_KEY_FIRSTNAME   "FirstName"
#define DB_KEY_LASTNAME    "LastName"
#define DB_KEY_NICK        "Nick"
#define DB_KEY_DIRECT      "Direct"
#define DB_KEY_SANDBOX     "UseSandbox"
#define DB_KEY_LOGFILE     "BridgeLogFile"    // hidden setting: path of the libthreema log

class CThreemaProto;
typedef CProtoDlgBase<CThreemaProto> CThreemaDlgBase;

/////////////////////////////////////////////////////////////////////////////////////////
// Linking dialog with QR code

class CLinkDlg : public CThreemaDlgBase
{
	CCtrlBase m_status;
	bool m_bSucceeded = false;

	// Confirmation emoji (shown after the QR code has been scanned)
	CMStringW m_wszEmoji[3], m_wszEmojiName[3];
	bool m_bShowEmoji = false;

	void DrawEmoji(const DRAWITEMSTRUCT *dis);

public:
	CLinkDlg(CThreemaProto *ppro);

	bool OnInitDialog() override;
	void OnDestroy() override;
	INT_PTR DlgProc(UINT msg, WPARAM wParam, LPARAM lParam) override;

	void SetQrCode(const char *pszUri);
	void SetEmoji(const JSONNode &emoji);
	void SetStatusText(const wchar_t *pwszText);
	void SetSucceeded() { m_bSucceeded = true; }
};

/////////////////////////////////////////////////////////////////////////////////////////
// Own message that has not been acknowledged yet

struct TOwnMessage
{
	TOwnMessage(uint64_t _id, MCONTACT _hContact, int _seq) :
		id(_id), hContact(_hContact), seq(_seq)
	{}

	uint64_t id;
	MCONTACT hContact;
	int seq;
};

/////////////////////////////////////////////////////////////////////////////////////////
// Outgoing file transfer (one or more files, each sent as its own message)

struct TFileTransfer
{
	TFileTransfer(MCONTACT _hContact) :
		hContact(_hContact)
	{}

	MCONTACT hContact;
	std::vector<uint64_t> ids;   // message IDs of the files
	CMStringA szFirstId;          // server message ID of the database event
	CMStringW wszError;
	int nPending = 0;
	bool bFailed = false;
};

/////////////////////////////////////////////////////////////////////////////////////////
// Protocol instance

class CThreemaProto : public PROTO<CThreemaProto>
{
	friend class CLinkDlg;
	friend class CThreemaAccountDlg;

	// Handles of the Rust bridge - only modify in the main thread
	TbHandle *m_hSession = nullptr;
	TbHandle *m_hLink = nullptr;
	int m_iSessionGen = 0;     // discards late events of a stopped session
	int m_iLinkGen = 0;

	CLinkDlg *m_pLinkDlg = nullptr;

	OBJLIST<TOwnMessage> m_arOwnMsg;
	int m_iMsgSeq = 0;

	OBJLIST<TFileTransfer> m_arTransfers;

	// Events from the bridge thread -> main thread
	struct BridgeEvent
	{
		CThreemaProto *ppro;
		int gen;
		bool bLink;
		CMStringA json;
	};
	static void __cdecl SessionCallback(void *ctx, const char *json);
	static void __cdecl LinkCallback(void *ctx, const char *json);
	static void MIR_SYSCALL DispatchEvent(void *param);

	void OnSessionEvent(const JSONNode &root);
	void OnLinkEvent(const JSONNode &root);

	// Contacts
	MCONTACT FindContact(const char *pszIdentity);
	MCONTACT GetContact(const char *pszIdentity, bool bCreateTemporary);
	void     StoreContact(const JSONNode &contact);
	CMStringA BuildSessionInit();

	// Messages
	void AddIncomingMessage(const JSONNode &root, bool bSent);
	void ProcessReceipt(const char *pszMsgId, bool bRead);
	TOwnMessage* FindOwnMessage(uint64_t id);

	// Files
	CMStringW GetDownloadFolder();
	void AddFileEvent(const JSONNode &root);
	void OnFileSent(const JSONNode &root, bool bSuccess);
	TFileTransfer* FindTransfer(uint64_t id);
	TFileTransfer* FindTransfer(void *hTransfer);
	INT_PTR __cdecl SvcOfflineFile(WPARAM, LPARAM);

	void SearchThread(void *param);

public:
	CMOption<wchar_t *> m_wszGroup;
	CMOption<wchar_t *> m_wszDeviceLabel;

	CThreemaProto(const char *szModuleName, const wchar_t *wszUserName);
	~CThreemaProto();

	// PROTO_INTERFACE
	MCONTACT AddToList(int flags, PROTOSEARCHRESULT *psr) override;
	INT_PTR  GetCaps(int type, MCONTACT hContact = 0) override;
	HANDLE   SearchBasic(const wchar_t *pwszId) override;
	int      SendMsg(MCONTACT hContact, MEVENT hReplyEvent, const char *pszMessage) override;
	HANDLE   SendFile(MCONTACT hContact, const wchar_t *pwszDescription, wchar_t **ppszFiles) override;
	int      FileCancel(MCONTACT hContact, HANDLE hTransfer) override;

	void     OnSendOfflineFile(DB::EventInfo &dbei, DB::FILE_BLOB &blob, void *hTransfer) override;
	int      SetStatus(int iNewStatus) override;

	MWindow  OnCreateAccMgrUI(MWindow hwndParent) override;
	void     OnModulesLoaded() override;
	void     OnShutdown() override;

	int __cdecl OnOptionsInit(WPARAM, LPARAM);

	// Bridge
	bool IsLinked();
	void StartLink();
	void StopLink();
	void Unlink();
	void StartSession();
	void StopSession();
};
