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

/////////////////////////////////////////////////////////////////////////////////////////
// dark mode dialog

class CDarkModeOptsDlg : public CDlgBase
{
	CCtrlCheck btnEnabled, btnDisabled, btnNative;

public:
	CDarkModeOptsDlg() :
		CDlgBase(g_plugin, IDD_OPT_DARKMODE),
		btnNative(this, IDC_DARK_NATIVE),
		btnEnabled(this, IDC_DARK_ENABLED),
		btnDisabled(this, IDC_DARK_DISABLED)
	{
	}

	bool OnInitDialog() override
	{
		switch (Skin::iDarkMode) {
		case 0:
			btnDisabled.SetState(1);
			break;
		case 1:
			btnEnabled.SetState(1);
			break;
		default:
			btnNative.SetState(1);
			break;
		}
		return true;
	}

	bool OnApply() override
	{
		uint8_t oldValue = Skin::iDarkMode;

		if (btnNative.IsChecked())
			Skin::iDarkMode = 3;
		else if (btnEnabled.IsChecked())
			Skin::iDarkMode = 1;
		else if (btnDisabled.IsChecked())
			Skin::iDarkMode = 0;

		if (oldValue != Skin::iDarkMode)
			ShowWindow(GetDlgItem(m_hwnd, IDC_RESTART), SW_SHOW);
		return true;
	}
};

/////////////////////////////////////////////////////////////////////////////////////////
// module initialization

int DarkModeOptionsInit(WPARAM wParam, LPARAM)
{
	OPTIONSDIALOGPAGE odp = {};
	odp.flags = ODPF_BOLDGROUPS;
	odp.position = -180000000;
	odp.szGroup.a = LPGEN("Skins");
	odp.szTitle.a = LPGEN("Dark theme");
	odp.pDialog = new CDarkModeOptsDlg();
	return g_plugin.addOptions(wParam, &odp);
}
