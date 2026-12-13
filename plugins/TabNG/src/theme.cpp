/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - colour scheme
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

static const Theme themeLight =
{
	false,
	0xFFFFFF, 0xF5F6F6, 0xF0F2F5, 0xE9EDEF,      // sidebar, hover, selected, divider
	0xF0F2F5, 0xF0F2F5,                          // header, search
	0xEFEAE2, 0xE6DED3,                          // chat background, pattern
	0xFFFFFF, 0xD9FDD3, 0xFFFFFF,                // bubbles in/out/system
	0x111B21, 0x667781, 0xFFFFFF,                // text
	0x00A884, 0x25D366, 0x53BDEB, 0x027EB5, 0xEA0038, // accent, badge, tick, link, error
	0xF0F2F5, 0xFFFFFF,                          // composer, input
	0x8696A0, 0x0B141A                           // scroll thumb, shadow
};

static const Theme themeDark =
{
	true,
	0x111B21, 0x202C33, 0x2A3942, 0x222D34,
	0x202C33, 0x202C33,
	0x0B141A, 0x111B21,
	0x202C33, 0x005C4B, 0x182229,
	0xE9EDEF, 0x8696A0, 0x111B21,
	0x00A884, 0x00A884, 0x53BDEB, 0x53BDEB, 0xF15C6D,
	0x202C33, 0x2A3942,
	0x374248, 0x000000
};

static const Theme *g_pTheme = &themeLight;

static bool SystemUsesDarkMode()
{
	DWORD dwValue = 1, cbData = sizeof(dwValue);
	if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
		L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &dwValue, &cbData) != ERROR_SUCCESS)
		return false;
	return dwValue == 0;
}

const Theme& CurTheme()
{
	return *g_pTheme;
}

void Theme_Reload()
{
	switch (g_plugin.iTheme) {
	case 1:  g_pTheme = &themeLight; break;
	case 2:  g_pTheme = &themeDark; break;
	default: g_pTheme = SystemUsesDarkMode() ? &themeDark : &themeLight; break;
	}
}

void Theme_ApplyToWindow(HWND hwndTop)
{
	typedef HRESULT(WINAPI *pfnDwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
	static HMODULE hDwm = LoadLibraryW(L"dwmapi.dll");
	static auto fn = hDwm ? (pfnDwmSetWindowAttribute)GetProcAddress(hDwm, "DwmSetWindowAttribute") : nullptr;
	if (!fn)
		return;

	BOOL bDark = CurTheme().bDark;
	fn(hwndTop, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &bDark, sizeof(bDark));

	// Windows 11: rounded window corners
	int corner = 2 /*DWMWCP_ROUND*/;
	fn(hwndTop, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
}
