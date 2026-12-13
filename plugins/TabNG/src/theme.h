/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - colour scheme (light/dark, inspired by modern messengers)
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#pragma once

struct Theme
{
	bool     bDark;

	uint32_t sidebarBg, sidebarHover, sidebarSelected, divider;
	uint32_t headerBg, searchBg;
	uint32_t chatBg, chatPattern;
	uint32_t bubbleIn, bubbleOut, bubbleSystem;
	uint32_t text, textSecondary, textOnAccent;
	uint32_t accent, badge, tickRead, link, error;
	uint32_t composerBg, inputBg;
	uint32_t scrollThumb, shadow;
};

const Theme& CurTheme();
void Theme_Reload();                       // after option changes / WM_SETTINGCHANGE
void Theme_ApplyToWindow(HWND hwndTop);    // dark title bar (Windows 10 20H1+ / 11)
