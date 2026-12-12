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

Account settings (account manager and options page).
*/

#include "stdafx.h"

class CThreemaAccountDlg : public CThreemaDlgBase
{
	CCtrlBase m_identity;
	CCtrlEdit m_edGroup, m_edDeviceLabel;
	CCtrlCheck m_chkSandbox;
	CCtrlButton m_btnLink, m_btnUnlink;

public:
	CThreemaAccountDlg(CThreemaProto *ppro, int iDlgId) :
		CThreemaDlgBase(ppro, iDlgId),
		m_identity(this, IDC_IDENTITY),
		m_edGroup(this, IDC_GROUP),
		m_edDeviceLabel(this, IDC_DEVICE_LABEL),
		m_chkSandbox(this, IDC_SANDBOX),
		m_btnLink(this, IDC_LINK),
		m_btnUnlink(this, IDC_UNLINK)
	{
		CreateLink(m_edGroup, ppro->m_wszGroup);
		CreateLink(m_edDeviceLabel, ppro->m_wszDeviceLabel);

		m_btnLink.OnClick = Callback(this, &CThreemaAccountDlg::onClick_Link);
		m_btnUnlink.OnClick = Callback(this, &CThreemaAccountDlg::onClick_Unlink);
	}

	bool OnInitDialog() override
	{
		m_chkSandbox.SetState(m_proto->getBool(DB_KEY_SANDBOX));
		Refresh();
		return true;
	}

	bool OnApply() override
	{
		m_proto->setByte(DB_KEY_SANDBOX, m_chkSandbox.GetState());
		return true;
	}

	void Refresh()
	{
		bool bLinked = m_proto->IsLinked();
		if (bLinked) {
			CMStringW wszText(FORMAT, TranslateT("Linked as %s"), m_proto->getMStringW(DB_KEY_ID).c_str());
			m_identity.SetText(wszText);
		}
		else m_identity.SetText(TranslateT("Not linked"));

		m_btnLink.Enable(!bLinked);
		m_btnUnlink.Enable(bLinked);
		m_chkSandbox.Enable(!bLinked);
	}

	void onClick_Link(CCtrlButton *)
	{
		m_proto->setByte(DB_KEY_SANDBOX, m_chkSandbox.GetState());
		m_proto->StartLink();
	}

	void onClick_Unlink(CCtrlButton *)
	{
		if (IDYES != MessageBoxW(m_hwnd,
			TranslateT("Remove the link data from this Miranda profile?\nPlease also remove this device in the Threema app."),
			m_proto->m_tszUserName, MB_YESNO | MB_ICONQUESTION))
			return;

		m_proto->Unlink();
		Refresh();
	}
};

MWindow CThreemaProto::OnCreateAccMgrUI(MWindow hwndParent)
{
	auto *pDlg = new CThreemaAccountDlg(this, IDD_ACCMGR);
	pDlg->SetParent(hwndParent);
	pDlg->Create();
	return pDlg->GetHwnd();
}

int CThreemaProto::OnOptionsInit(WPARAM wParam, LPARAM)
{
	OPTIONSDIALOGPAGE odp = {};
	odp.szTitle.w = m_tszUserName;
	odp.flags = ODPF_UNICODE;
	odp.szGroup.w = LPGENW("Network");
	odp.position = 1;
	odp.szTab.w = LPGENW("Account");
	odp.pDialog = new CThreemaAccountDlg(this, IDD_OPTIONS);
	g_plugin.addOptions(wParam, &odp);
	return 0;
}
