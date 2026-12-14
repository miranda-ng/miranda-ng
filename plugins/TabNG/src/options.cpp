/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - options page (Options -> Message sessions -> TabNG)
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

class COptionsDlg : public CDlgBase
{
	CCtrlCombo cmbTheme;
	CCtrlCheck chkEnterSends, chkAutoPopup, chkShowSeconds, chkEmojiReplace;
	CCtrlSpin  spinHistory, spinFont;

public:
	COptionsDlg() :
		CDlgBase(g_plugin, IDD_OPTIONS),
		cmbTheme(this, IDC_THEME),
		chkEnterSends(this, IDC_ENTERSENDS),
		chkAutoPopup(this, IDC_AUTOPOPUP),
		chkShowSeconds(this, IDC_SHOWSECONDS),
		chkEmojiReplace(this, IDC_EMOJIREPLACE),
		spinHistory(this, IDC_HISTORYSPIN, 1000, 10),
		spinFont(this, IDC_FONTSPIN, 24, 8)
	{
		CreateLink(chkEnterSends, g_plugin.bEnterSends);
		CreateLink(chkAutoPopup, g_plugin.bAutoPopup);
		CreateLink(chkShowSeconds, g_plugin.bShowSeconds);
		CreateLink(chkEmojiReplace, g_plugin.bEmojiReplace);
		CreateLink(spinHistory, g_plugin.iHistoryCount);
		CreateLink(spinFont, g_plugin.iFontSize);
	}

	bool OnInitDialog() override
	{
		cmbTheme.AddString(TranslateT("Same as Windows"), 0);
		cmbTheme.AddString(TranslateT("Light"), 1);
		cmbTheme.AddString(TranslateT("Dark"), 2);
		cmbTheme.SetCurSel(g_plugin.iTheme);
		return true;
	}

	bool OnApply() override
	{
		g_plugin.iTheme = (uint8_t)cmbTheme.GetCurSel();
		PostMessage(g_hwndDispatcher, WM_NG_OPTIONS, 0, 0);
		return true;
	}
};

int OptionsInitialise(WPARAM wParam, LPARAM)
{
	OPTIONSDIALOGPAGE odp = {};
	odp.position = 910000000;
	odp.szGroup.a = LPGEN("Message sessions");
	odp.szTitle.a = LPGEN("TabNG");
	odp.flags = ODPF_BOLDGROUPS;
	odp.pDialog = new COptionsDlg();
	g_plugin.addOptions(wParam, &odp);
	return 0;
}
