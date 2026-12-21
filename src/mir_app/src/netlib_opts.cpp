/*

Miranda NG: the free IM client for Microsoft* Windows*

Copyright (C) 2012-26 Miranda NG team (https://miranda-ng.org),
Copyright (c) 2000-12 Miranda IM project,
all portions of this codebase are copyrighted to the people
listed in contributors.txt.

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
*/

#include "stdafx.h"
#include "netlib.h"

struct NetlibTempSettings
{
	uint32_t flags;
	char *szSettingsModule;
	NETLIBUSERSETTINGS settings;
};

static LIST <NetlibTempSettings> tempSettings(5);

static const UINT outgoingConnectionsControls[] =
{
	IDC_STATIC12,
	IDC_USEPROXY,
	IDC_STATIC21, IDC_PROXYTYPE,
	IDC_STATIC22, IDC_PROXYHOST, IDC_STATIC23, IDC_PROXYPORT, IDC_STOFTENPORT,
	IDC_PROXYAUTH,
	IDC_STATIC31, IDC_PROXYUSER, IDC_STATIC32, IDC_PROXYPASS,
	IDC_PROXYDNS,
	IDC_SPECIFYPORTSO,
	IDC_PORTSRANGEO,
	IDC_STATIC54,
	IDC_VALIDATESSL};
static const UINT useProxyControls[] = {
	IDC_STATIC21, IDC_PROXYTYPE,
	IDC_STATIC22, IDC_PROXYHOST, IDC_STATIC23, IDC_PROXYPORT, IDC_STOFTENPORT,
	IDC_PROXYAUTH,
	IDC_STATIC31, IDC_PROXYUSER, IDC_STATIC32, IDC_PROXYPASS,
	IDC_PROXYDNS};
static const UINT specifyOPortsControls[] = {
	IDC_PORTSRANGEO,
	IDC_STATIC54
};
static const UINT incomingConnectionsControls[] = {
	IDC_STATIC43,
	IDC_SPECIFYPORTS,
	IDC_PORTSRANGE,
	IDC_STATIC52,
	IDC_ENABLEUPNP};
static const UINT specifyPortsControls[] = {
	IDC_PORTSRANGE,
	IDC_STATIC52};

static const wchar_t* szProxyTypes[] = {LPGENW("<mixed>"), L"SOCKS4", L"SOCKS5", L"HTTP", L"HTTPS", LPGENW("System settings")};
static const uint16_t oftenProxyPorts[] = {1080, 1080, 1080, 8080, 8080, 8080};

static void ShowMultipleControls(HWND hwndDlg, const UINT *controls, int cControls, int state)
{
	for (int i = 0; i < cControls; i++)
		ShowWindow(GetDlgItem(hwndDlg, controls[i]), state);
}

static void EnableMultipleControls(HWND hwndDlg, const UINT *controls, int cControls, int state)
{
	for (int i = 0; i < cControls; i++)
		EnableWindow(GetDlgItem(hwndDlg, controls[i]), state);
}

static void AddProxyTypeItem(HWND hwndDlg, int type, int selectType)
{
	int i = SendDlgItemMessage(hwndDlg, IDC_PROXYTYPE, CB_ADDSTRING, 0, (LPARAM)TranslateW(szProxyTypes[type]));
	SendDlgItemMessage(hwndDlg, IDC_PROXYTYPE, CB_SETITEMDATA, i, type);
	if (type == selectType)
		SendDlgItemMessage(hwndDlg, IDC_PROXYTYPE, CB_SETCURSEL, i, 0);
}

static void CopySettingsStruct(NETLIBUSERSETTINGS *dest, const NETLIBUSERSETTINGS *source)
{
	*dest = *source;
	if (dest->szIncomingPorts) dest->szIncomingPorts = mir_strdup(dest->szIncomingPorts);
	if (dest->szOutgoingPorts) dest->szOutgoingPorts = mir_strdup(dest->szOutgoingPorts);
	if (dest->szProxyAuthPassword) dest->szProxyAuthPassword = mir_strdup(dest->szProxyAuthPassword);
	if (dest->szProxyAuthUser) dest->szProxyAuthUser = mir_strdup(dest->szProxyAuthUser);
	if (dest->szProxyServer) dest->szProxyServer = mir_strdup(dest->szProxyServer);
}

static void CombineSettingsStrings(char **dest, char **source)
{
	if (*dest != nullptr && (*source == nullptr || mir_strcmpi(*dest, *source))) { mir_free(*dest); *dest = nullptr; }
}

static void CombineSettingsStructs(NETLIBUSERSETTINGS *dest, uint32_t *destFlags, NETLIBUSERSETTINGS *source, uint32_t sourceFlags)
{
	if (sourceFlags & NUF_OUTGOING) {
		if (*destFlags & NUF_OUTGOING) {
			if (dest->validateSSL != source->validateSSL) dest->validateSSL = 2;
			if (dest->useProxy != source->useProxy) dest->useProxy = 2;
			if (dest->proxyType != source->proxyType) dest->proxyType = 0;
			CombineSettingsStrings(&dest->szProxyServer, &source->szProxyServer);
			if (dest->wProxyPort != source->wProxyPort) dest->wProxyPort = 0;
			if (dest->useProxyAuth != source->useProxyAuth) dest->useProxyAuth = 2;
			CombineSettingsStrings(&dest->szProxyAuthUser, &source->szProxyAuthUser);
			CombineSettingsStrings(&dest->szProxyAuthPassword, &source->szProxyAuthPassword);
			if (dest->dnsThroughProxy != source->dnsThroughProxy) dest->dnsThroughProxy = 2;
			if (dest->specifyOutgoingPorts != source->specifyOutgoingPorts) dest->specifyOutgoingPorts = 2;
			CombineSettingsStrings(&dest->szOutgoingPorts, &source->szOutgoingPorts);
		}
		else {
			dest->validateSSL = source->validateSSL;
			dest->useProxy = source->useProxy;
			dest->proxyType = source->proxyType;
			dest->szProxyServer = source->szProxyServer;
			if (dest->szProxyServer) dest->szProxyServer = mir_strdup(dest->szProxyServer);
			dest->wProxyPort = source->wProxyPort;
			dest->useProxyAuth = source->useProxyAuth;
			dest->szProxyAuthUser = source->szProxyAuthUser;
			if (dest->szProxyAuthUser) dest->szProxyAuthUser = mir_strdup(dest->szProxyAuthUser);
			dest->szProxyAuthPassword = source->szProxyAuthPassword;
			if (dest->szProxyAuthPassword) dest->szProxyAuthPassword = mir_strdup(dest->szProxyAuthPassword);
			dest->dnsThroughProxy = source->dnsThroughProxy;
			dest->specifyOutgoingPorts = source->specifyOutgoingPorts;
			dest->szOutgoingPorts = source->szOutgoingPorts;
			if (dest->szOutgoingPorts) dest->szOutgoingPorts = mir_strdup(dest->szOutgoingPorts);
		}
	}
	if (sourceFlags & NUF_INCOMING) {
		if (*destFlags & NUF_INCOMING) {
			if (dest->enableUPnP != source->enableUPnP) dest->enableUPnP = 2;
			if (dest->specifyIncomingPorts != source->specifyIncomingPorts) dest->specifyIncomingPorts = 2;
			CombineSettingsStrings(&dest->szIncomingPorts, &source->szIncomingPorts);
		}
		else {
			dest->enableUPnP = source->enableUPnP;
			dest->specifyIncomingPorts = source->specifyIncomingPorts;
			dest->szIncomingPorts = source->szIncomingPorts;
			if (dest->szIncomingPorts) dest->szIncomingPorts = mir_strdup(dest->szIncomingPorts);
		}
	}
	if ((*destFlags & NUF_NOHTTPSOPTION) != (sourceFlags & NUF_NOHTTPSOPTION))
		*destFlags = (*destFlags | sourceFlags) & ~NUF_NOHTTPSOPTION;
	else *destFlags |= sourceFlags;
}

static void WriteSettingsStructToDb(const char *szSettingsModule, NETLIBUSERSETTINGS *settings, uint32_t flags)
{
	if (flags & NUF_OUTGOING) {
		db_set_b(0, szSettingsModule, "NLValidateSSL", (uint8_t)settings->validateSSL);
		db_set_b(0, szSettingsModule, "NLUseProxy", (uint8_t)settings->useProxy);
		db_set_b(0, szSettingsModule, "NLProxyType", (uint8_t)settings->proxyType);
		db_set_s(0, szSettingsModule, "NLProxyServer", settings->szProxyServer ? settings->szProxyServer : "");
		db_set_w(0, szSettingsModule, "NLProxyPort", (uint16_t)settings->wProxyPort);
		db_set_b(0, szSettingsModule, "NLUseProxyAuth", (uint8_t)settings->useProxyAuth);
		db_set_s(0, szSettingsModule, "NLProxyAuthUser", settings->szProxyAuthUser ? settings->szProxyAuthUser : "");
		db_set_s(0, szSettingsModule, "NLProxyAuthPassword", settings->szProxyAuthPassword ? settings->szProxyAuthPassword : "");
		db_set_b(0, szSettingsModule, "NLDnsThroughProxy", (uint8_t)settings->dnsThroughProxy);
		db_set_b(0, szSettingsModule, "NLSpecifyOutgoingPorts", (uint8_t)settings->specifyOutgoingPorts);
		db_set_s(0, szSettingsModule, "NLOutgoingPorts", settings->szOutgoingPorts ? settings->szOutgoingPorts : "");
	}
	if (flags & NUF_INCOMING) {
		db_set_b(0, szSettingsModule, "NLEnableUPnP", (uint8_t)settings->enableUPnP);
		db_set_b(0, szSettingsModule, "NLSpecifyIncomingPorts", (uint8_t)settings->specifyIncomingPorts);
		db_set_s(0, szSettingsModule, "NLIncomingPorts", settings->szIncomingPorts ? settings->szIncomingPorts : "");
	}
}

void NetlibSaveUserSettingsStruct(const char *szSettingsModule, const NETLIBUSERSETTINGS *settings)
{
	mir_cslock lck(csNetlibUser);

	NetlibUser tUser;
	tUser.user.szSettingsModule = (char*)szSettingsModule;
	NetlibUser *thisUser = netlibUser.find(&tUser);
	if (thisUser == nullptr)
		return;

	NetlibFreeUserSettingsStruct(&thisUser->settings);
	CopySettingsStruct(&thisUser->settings, settings);
	WriteSettingsStructToDb(thisUser->user.szSettingsModule, &thisUser->settings, thisUser->user.flags);

	NETLIBUSERSETTINGS combinedSettings = {};

	uint32_t flags = 0;
	for (auto &p : netlibUser) {
		if (p->user.flags & NUF_NOOPTIONS)
			continue;
		CombineSettingsStructs(&combinedSettings, &flags, &p->settings, p->user.flags);
	}
	if (combinedSettings.validateSSL == 2) combinedSettings.validateSSL = 0;
	if (combinedSettings.useProxy == 2) combinedSettings.useProxy = 0;
	if (combinedSettings.proxyType == 0) combinedSettings.proxyType = PROXYTYPE_SOCKS5;
	if (combinedSettings.useProxyAuth == 2) combinedSettings.useProxyAuth = 0;
	if (combinedSettings.dnsThroughProxy == 2) combinedSettings.dnsThroughProxy = 1;
	if (combinedSettings.enableUPnP == 2) combinedSettings.enableUPnP = 1;
	if (combinedSettings.specifyIncomingPorts == 2) combinedSettings.specifyIncomingPorts = 0;
	WriteSettingsStructToDb("Netlib", &combinedSettings, flags);
	NetlibFreeUserSettingsStruct(&combinedSettings);
}

/////////////////////////////////////////////////////////////////////////////////////////

class CNetlibOptsDlg : public CDlgBase
{
	CCtrlEdit edtProxyHost, edtProxyPort, edtProxyUser, edtProxyPass, edtPortIn, edtPortOut;
	CCtrlCheck chkUseProxy, chkProxyAuth, chkProxyDns, chkSpecifyPorts, chkSpecifyPortsO, chkEnableUPnP, chkValidateSSL;
	CCtrlCombo cmbNetlibUsers, cmbProxyType;
	CCtrlButton btnLog;

	void ChangeSettingIntByCheckbox(CCtrlCheck *pCheck, int memberOffset)
	{
		int iUser = cmbNetlibUsers.GetCurData();

		int newValue = !pCheck->IsChecked();
		CheckDlgButton(m_hwnd, pCheck->GetCtrlId(), newValue ? BST_CHECKED : BST_UNCHECKED);
		if (iUser == -1) {
			for (auto &p : tempSettings)
				if (!(p->flags & NUF_NOOPTIONS))
					*(int *)(((uint8_t *)&p->settings) + memberOffset) = newValue;
		}
		else *(int *)(((uint8_t *)&tempSettings[iUser]->settings) + memberOffset) = newValue;
		RefreshEnabling();
	}

	void ChangeSettingStringByEdit(CCtrlEdit *pEdit, int memberOffset)
	{
		int iUser = cmbNetlibUsers.GetCurData();

		int newValueLen = GetWindowTextLengthW(pEdit->GetHwnd());
		char *szNewValue = (char *)mir_alloc(newValueLen + 1);
		pEdit->GetTextA(szNewValue, newValueLen + 1);
		if (iUser == -1) {
			for (auto &p : tempSettings) {
				if (!(p->flags & NUF_NOOPTIONS)) {
					char **ppszNew = (char **)(((uint8_t *)&p->settings) + memberOffset);
					mir_free(*ppszNew);
					*ppszNew = mir_strdup(szNewValue);
				}
			}
			mir_free(szNewValue);
		}
		else {
			char **ppszNew = (char **)(((uint8_t *)&tempSettings[iUser]->settings) + memberOffset);
			mir_free(*ppszNew);
			*ppszNew = szNewValue;
		}
	}

public:
	CNetlibOptsDlg() :
		CDlgBase(g_plugin, IDD_OPT_NETLIB),
		btnLog(this, IDC_LOGOPTIONS),
		edtPortIn(this, IDC_PORTSRANGE),
		edtPortOut(this, IDC_PORTSRANGEO),
		edtProxyHost(this, IDC_PROXYHOST),
		edtProxyPort(this, IDC_PROXYPORT),
		edtProxyUser(this, IDC_PROXYUSER),
		edtProxyPass(this, IDC_PROXYPASS),
		chkProxyDns(this, IDC_PROXYDNS),
		chkUseProxy(this, IDC_USEPROXY),
		chkProxyAuth(this, IDC_PROXYAUTH),
		chkEnableUPnP(this, IDC_ENABLEUPNP),
		chkValidateSSL(this, IDC_VALIDATESSL),
		chkSpecifyPorts(this, IDC_SPECIFYPORTS),
		chkSpecifyPortsO(this, IDC_SPECIFYPORTSO),
		cmbProxyType(this, IDC_PROXYTYPE),
		cmbNetlibUsers(this, IDC_NETLIBUSERS)
	{
		btnLog.OnClick = Callback(this, &CNetlibOptsDlg::onClick_Log);

		edtPortIn.OnChange = Callback(this, &CNetlibOptsDlg::onChanged_PortsIn);
		edtPortOut.OnChange = Callback(this, &CNetlibOptsDlg::onChanged_PortsOut);
		edtProxyHost.OnChange = Callback(this, &CNetlibOptsDlg::onChanged_ProxyHost);
		edtProxyPort.OnChange = Callback(this, &CNetlibOptsDlg::onChanged_ProxyPort);
		edtProxyUser.OnChange = Callback(this, &CNetlibOptsDlg::onChanged_ProxyUser);
		edtProxyPass.OnChange = Callback(this, &CNetlibOptsDlg::onChanged_ProxyPass);

		chkProxyDns.OnChange = Callback(this, &CNetlibOptsDlg::onChanged_ProxyDns);
		chkUseProxy.OnChange = Callback(this, &CNetlibOptsDlg::onChanged_UseProxy);
		chkProxyAuth.OnChange = Callback(this, &CNetlibOptsDlg::onChanged_ProxyAuth);
		chkEnableUPnP.OnChange = Callback(this, &CNetlibOptsDlg::onChanged_EnabledUPNP);
		chkValidateSSL.OnChange = Callback(this, &CNetlibOptsDlg::onChanged_ValidateSsl);
		chkSpecifyPorts.OnChange = Callback(this, &CNetlibOptsDlg::onChanged_SpecifyPorts);
		chkSpecifyPortsO.OnChange = Callback(this, &CNetlibOptsDlg::onChanged_SpecifyPortsO);

		cmbProxyType.OnSelChanged = Callback(this, &CNetlibOptsDlg::onSelChanged_Proxy);
		cmbNetlibUsers.OnSelChanged = Callback(this, &CNetlibOptsDlg::onSelChanged_Users);
	}

	bool OnInitDialog() override
	{
		cmbNetlibUsers.AddString(TranslateT("<All connections>"), -1);
		cmbNetlibUsers.SetCurSel(0);

		mir_cslock lck(csNetlibUser);
		for (auto &it : netlibUser) {
			NetlibTempSettings *thisSettings = (NetlibTempSettings*)mir_calloc(sizeof(NetlibTempSettings));
			thisSettings->flags = it->user.flags;
			thisSettings->szSettingsModule = mir_strdup(it->user.szSettingsModule);
			CopySettingsStruct(&thisSettings->settings, &it->settings);
			tempSettings.insert(thisSettings);

			if (it->user.flags & NUF_NOOPTIONS)
				continue;

			cmbNetlibUsers.AddString(it->user.szDescriptiveName.w, netlibUser.indexOf(&it));
		}

		RefreshAll();
		return true;
	}

	void RefreshAll()
	{
		NETLIBUSERSETTINGS settings = {};
		uint32_t flags = 0;

		int iUser = cmbNetlibUsers.GetCurData();
		if (iUser == -1) {
			for (auto &p : tempSettings)
				if (!(p->flags & NUF_NOOPTIONS))
					CombineSettingsStructs(&settings, &flags, &p->settings, p->flags);
		}
		else {
			NetlibFreeUserSettingsStruct(&settings);
			CopySettingsStruct(&settings, &tempSettings[iUser]->settings);
			flags = tempSettings[iUser]->flags;
		}
		ShowMultipleControls(m_hwnd, outgoingConnectionsControls, _countof(outgoingConnectionsControls), flags & NUF_OUTGOING ? SW_SHOW : SW_HIDE);
		CheckDlgButton(m_hwnd, IDC_USEPROXY, settings.useProxy);
		SendDlgItemMessage(m_hwnd, IDC_PROXYTYPE, CB_RESETCONTENT, 0, 0);
		if (settings.proxyType == 0) AddProxyTypeItem(m_hwnd, 0, settings.proxyType);
		AddProxyTypeItem(m_hwnd, PROXYTYPE_SOCKS4, settings.proxyType);
		AddProxyTypeItem(m_hwnd, PROXYTYPE_SOCKS5, settings.proxyType);
		if (flags & NUF_HTTPCONNS) AddProxyTypeItem(m_hwnd, PROXYTYPE_HTTP, settings.proxyType);
		if (!(flags & NUF_NOHTTPSOPTION)) AddProxyTypeItem(m_hwnd, PROXYTYPE_HTTPS, settings.proxyType);
		if ((flags & NUF_HTTPCONNS) || !(flags & NUF_NOHTTPSOPTION))
			AddProxyTypeItem(m_hwnd, PROXYTYPE_IE, settings.proxyType);
		edtProxyHost.SetTextA(settings.szProxyServer ? settings.szProxyServer : "");
		if (settings.wProxyPort)
			edtProxyPort.SetInt(settings.wProxyPort);
		else
			edtProxyPort.SetTextA("");
		chkProxyAuth.SetState(settings.useProxyAuth);
		edtProxyUser.SetTextA(settings.szProxyAuthUser ? settings.szProxyAuthUser : "");
		edtProxyPass.SetTextA(settings.szProxyAuthPassword ? settings.szProxyAuthPassword : "");
		chkProxyDns.SetState(settings.dnsThroughProxy);
		chkValidateSSL.SetState(settings.validateSSL);

		ShowMultipleControls(m_hwnd, incomingConnectionsControls, _countof(incomingConnectionsControls), flags & NUF_INCOMING ? SW_SHOW : SW_HIDE);
		chkSpecifyPorts.SetState(settings.specifyIncomingPorts);
		edtPortIn.SetTextA(settings.szIncomingPorts ? settings.szIncomingPorts : "");

		chkSpecifyPortsO.SetState(settings.specifyOutgoingPorts);
		edtPortOut.SetTextA(settings.szOutgoingPorts ? settings.szOutgoingPorts : "");

		chkEnableUPnP.SetState(settings.enableUPnP);

		NetlibFreeUserSettingsStruct(&settings);
		RefreshEnabling();
	}

	void RefreshEnabling()
	{
		wchar_t str[80];

		int selectedProxyType = SendDlgItemMessage(m_hwnd, IDC_PROXYTYPE, CB_GETITEMDATA, SendDlgItemMessage(m_hwnd, IDC_PROXYTYPE, CB_GETCURSEL, 0, 0), 0);
		mir_snwprintf(str, TranslateT("(often %d)"), oftenProxyPorts[selectedProxyType]);
		SetDlgItemText(m_hwnd, IDC_STOFTENPORT, str);
		if (IsDlgButtonChecked(m_hwnd, IDC_USEPROXY) != BST_UNCHECKED) {
			int enableAuth = 0, enableUser = 0, enablePass = 0, enableServer = 1;
			EnableMultipleControls(m_hwnd, useProxyControls, _countof(useProxyControls), TRUE);
			if (selectedProxyType == 0) {
				for (auto &p : tempSettings) {
					if (!p->settings.useProxy || p->flags & NUF_NOOPTIONS || !(p->flags & NUF_OUTGOING))
						continue;

					if (p->settings.proxyType == PROXYTYPE_SOCKS4) enableUser = 1;
					else {
						enableAuth = 1;
						if (p->settings.useProxyAuth)
							enableUser = enablePass = 1;
					}
				}
			}
			else {
				if (selectedProxyType == PROXYTYPE_SOCKS4) enableUser = 1;
				else {
					if (selectedProxyType == PROXYTYPE_IE) enableServer = 0;
					enableAuth = 1;
					if (chkProxyAuth.IsChecked())
						enableUser = enablePass = 1;
				}
			}
			
			chkProxyAuth.Enable(enableAuth);
			EnableWindow(GetDlgItem(m_hwnd, IDC_STATIC31), enableUser);
			edtProxyUser.Enable(enableUser);
			EnableWindow(GetDlgItem(m_hwnd, IDC_STATIC32), enablePass);
			edtProxyPass.Enable(enablePass);
			edtProxyHost.Enable(enableServer);
			edtProxyPort.Enable(enableServer);
		}
		else EnableMultipleControls(m_hwnd, useProxyControls, _countof(useProxyControls), FALSE);
		EnableMultipleControls(m_hwnd, specifyPortsControls, _countof(specifyPortsControls), IsDlgButtonChecked(m_hwnd, IDC_SPECIFYPORTS) != BST_UNCHECKED);
		EnableMultipleControls(m_hwnd, specifyOPortsControls, _countof(specifyOPortsControls), IsDlgButtonChecked(m_hwnd, IDC_SPECIFYPORTSO) != BST_UNCHECKED);
	}

	void OnChange() override
	{
		ShowWindow(GetDlgItem(m_hwnd, IDC_RECONNECTREQD), SW_SHOW);
	}

	bool OnApply() override
	{
		for (auto &p : tempSettings)
			NetlibSaveUserSettingsStruct(p->szSettingsModule, &p->settings);
		return true;
	}

	void OnDestroy() override
	{
		for (auto &p : tempSettings) {
			mir_free(p->szSettingsModule);
			NetlibFreeUserSettingsStruct(&p->settings);
			mir_free(p);
		}
		tempSettings.destroy();
	}

	void onClick_Log(CCtrlButton *)
	{
		NetlibLogShowOptions(m_hwnd);
	}

	void onSelChanged_Users(CCtrlCombo *)
	{
		RefreshAll();
	}

	void onSelChanged_Proxy(CCtrlCombo *)
	{
		int newValue = cmbProxyType.GetCurData();

		int iUser = cmbNetlibUsers.GetCurData();
		if (iUser == -1) {
			if (newValue == 0)
				return;
					
			for (auto &p : tempSettings) {
				if (p->flags & NUF_NOOPTIONS)
					continue;
				if (newValue == PROXYTYPE_HTTP && !(p->flags & NUF_HTTPCONNS))
					p->settings.proxyType = PROXYTYPE_HTTPS;
				else if (newValue == PROXYTYPE_HTTPS && p->flags & NUF_NOHTTPSOPTION)
					p->settings.proxyType = PROXYTYPE_HTTP;
				else p->settings.proxyType = newValue;
			}
			RefreshAll();
		}
		else {
			tempSettings[iUser]->settings.proxyType = newValue;
			RefreshEnabling();
		}
	}

	void onChanged_UseProxy(CCtrlCheck *pCheck) {
		ChangeSettingIntByCheckbox(pCheck, offsetof(NETLIBUSERSETTINGS, useProxy));
	}

	void onChanged_ProxyAuth(CCtrlCheck *pCheck) {
		ChangeSettingIntByCheckbox(pCheck, offsetof(NETLIBUSERSETTINGS, useProxyAuth));
	}

	void onChanged_ProxyDns(CCtrlCheck *pCheck) {
		ChangeSettingIntByCheckbox(pCheck, offsetof(NETLIBUSERSETTINGS, dnsThroughProxy));
	}

	void onChanged_SpecifyPorts(CCtrlCheck *pCheck) {
		ChangeSettingIntByCheckbox(pCheck, offsetof(NETLIBUSERSETTINGS, specifyIncomingPorts));
	}
	
	void onChanged_SpecifyPortsO(CCtrlCheck *pCheck) {
		ChangeSettingIntByCheckbox(pCheck, offsetof(NETLIBUSERSETTINGS, specifyOutgoingPorts));
	}

	void onChanged_EnabledUPNP(CCtrlCheck *pCheck) {
		ChangeSettingIntByCheckbox(pCheck, offsetof(NETLIBUSERSETTINGS, enableUPnP));
	}

	void onChanged_ValidateSsl(CCtrlCheck *pCheck) {
		ChangeSettingIntByCheckbox(pCheck, offsetof(NETLIBUSERSETTINGS, validateSSL));
	}

	void onChanged_ProxyHost(CCtrlEdit *pEdit) {
		ChangeSettingStringByEdit(pEdit, offsetof(NETLIBUSERSETTINGS, szProxyServer));
	}
			
	void onChanged_ProxyPort(CCtrlEdit *pEdit)
	{
		int newValue = pEdit->GetInt();

		int iUser = cmbNetlibUsers.GetCurData();
		if (iUser == -1) {
			for (auto &p : tempSettings)
				if (!(p->flags & NUF_NOOPTIONS))
					p->settings.wProxyPort = newValue;
		}
		else tempSettings[iUser]->settings.wProxyPort = newValue;
	}

	void onChanged_ProxyUser(CCtrlEdit *pEdit) {
		ChangeSettingStringByEdit(pEdit, offsetof(NETLIBUSERSETTINGS, szProxyAuthUser));
	}

	void onChanged_ProxyPass(CCtrlEdit *pEdit) {
		ChangeSettingStringByEdit(pEdit, offsetof(NETLIBUSERSETTINGS, szProxyAuthPassword));
	}

	void onChanged_PortsIn(CCtrlEdit *pEdit) {
		ChangeSettingStringByEdit(pEdit, offsetof(NETLIBUSERSETTINGS, szIncomingPorts));
	}

	void onChanged_PortsOut(CCtrlEdit *pEdit) {
		ChangeSettingStringByEdit(pEdit, offsetof(NETLIBUSERSETTINGS, szOutgoingPorts));
	}
};

int NetlibOptInitialise(WPARAM wParam, LPARAM)
{
	int optionsCount = 0;
	{
		mir_cslock lck(csNetlibUser);
		for (auto &p : netlibUser)
			if (!(p->user.flags & NUF_NOOPTIONS))
				++optionsCount;
	}

	if (optionsCount == 0)
		return 0;

	OPTIONSDIALOGPAGE odp = {};
	odp.flags = ODPF_BOLDGROUPS;
	odp.position = 900000000;
	odp.szTitle.a = LPGEN("Network");
	odp.pDialog = new CNetlibOptsDlg();
	g_plugin.addOptions(wParam, &odp);
	return 0;
}
