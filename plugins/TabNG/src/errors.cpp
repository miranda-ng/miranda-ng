/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - error reporting and crash protection
//
// Notes for maintainers:
//  * The guards use structured exception handling (__try/__except). Functions that
//    contain __try must not own C++ objects with destructors, therefore every guard
//    only calls through a function pointer and does the reporting afterwards.
//  * The project is built without C++ exception handling (/EH off, see common.props),
//    so destructors of the interrupted frames are NOT run after a caught fault. A caught
//    fault may therefore leak resources; the user is asked to restart Miranda.
//  * Stack overflows, breakpoints and single steps are not caught, so the debugger and
//    the operating system keep handling them.
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#include <m_popup_int.h>

#define MAX_MESSAGE_BOXES 5

static std::vector<CMStringW> g_arShown;          // texts already shown (UI thread only)
static int  g_iMessageBoxes = 0;
static bool g_bInMessageBox = false;

static mir_cs g_csHResult;
static std::vector<const char *> g_arHResultReported;

/////////////////////////////////////////////////////////////////////////////////////////
// reporting

static void QueueError(const wchar_t *pwszText, bool bSync, bool bNoticeOnly)
{
	g_plugin.debugLogW(L"%s", pwszText);
	OutputDebugStringW(L"TabNG: ");
	OutputDebugStringW(pwszText);
	OutputDebugStringW(L"\n");

	if (bSync || g_hwndDispatcher == nullptr) {
		if (!bNoticeOnly)
			MessageBoxW((HWND)nullptr, pwszText, TranslateT("TabNG error"), MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
		return;
	}

	PostMessage(g_hwndDispatcher, WM_NG_ERROR, bNoticeOnly, (LPARAM)mir_wstrdup(pwszText));
}

void ReportError(const wchar_t *pwszFormat, ...)
{
	wchar_t buf[2048];
	va_list args;
	va_start(args, pwszFormat);
	mir_vsnwprintf(buf, _countof(buf), pwszFormat, args);
	va_end(args);
	QueueError(buf, false, false);
}

void ReportErrorSync(const wchar_t *pwszFormat, ...)
{
	wchar_t buf[2048];
	va_list args;
	va_start(args, pwszFormat);
	mir_vsnwprintf(buf, _countof(buf), pwszFormat, args);
	va_end(args);
	QueueError(buf, true, false);
}

void ReportNotice(const wchar_t *pwszFormat, ...)
{
	wchar_t buf[2048];
	va_list args;
	va_start(args, pwszFormat);
	mir_vsnwprintf(buf, _countof(buf), pwszFormat, args);
	va_end(args);
	QueueError(buf, false, true);
}

void ReportHResult(const char *pszWhere, HRESULT hr)
{
	{
		mir_cslock lck(g_csHResult);
		if (std::find(g_arHResultReported.begin(), g_arHResultReported.end(), pszWhere) != g_arHResultReported.end())
			return;
		g_arHResultReported.push_back(pszWhere);
	}

	ReportError(TranslateT("TabNG: %S failed (HRESULT 0x%08X). Some parts of the window may not be displayed."), pszWhere, (unsigned)hr);
}

void ShowQueuedError(wchar_t *pwszText, bool bNoticeOnly)
{
	ptrW wszText(pwszText);
	if (wszText == nullptr)
		return;

	// every distinct message only once per session
	for (auto &it : g_arShown)
		if (it == wszText.get())
			return;
	g_arShown.push_back(wszText.get());

	// prefer a non-modal popup if a popup plugin is installed
	if (ServiceExists(MS_POPUP_SHOWMESSAGEW)) {
		PUShowMessageW(wszText, bNoticeOnly ? SM_WARNING : SM_ERROR);
		return;
	}

	if (bNoticeOnly || g_bInMessageBox || g_iMessageBoxes >= MAX_MESSAGE_BOXES)
		return; // already written to the log

	g_iMessageBoxes++;
	g_bInMessageBox = true;
	MessageBoxW((HWND)nullptr, wszText, TranslateT("TabNG error"), MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
	g_bInMessageBox = false;
}

/////////////////////////////////////////////////////////////////////////////////////////
// exception reporting

static void ReportException(const char *pszWhere, UINT msg, DWORD dwCode, void *pAddr)
{
	wchar_t wszModule[MAX_PATH] = L"?";
	HMODULE hMod = nullptr;
	if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)pAddr, &hMod) && hMod) {
		wchar_t wszPath[MAX_PATH];
		if (GetModuleFileNameW(hMod, wszPath, _countof(wszPath))) {
			const wchar_t *p = wcsrchr(wszPath, '\\');
			wcsncpy_s(wszModule, p ? p + 1 : wszPath, _TRUNCATE);
		}
	}
	size_t offset = (size_t)((uint8_t *)pAddr - (uint8_t *)hMod);

	ReportError(TranslateT("TabNG: an internal error occurred in %S (window message 0x%04X, exception 0x%08X at %s+0x%Ix).\r\n\r\nThe affected part was disabled so that Miranda keeps running. Please save your work, restart Miranda and report this message."),
		pszWhere, msg, (unsigned)dwCode, wszModule, offset);
}

#if defined(_MSC_VER) && !defined(__GNUC__)

static int ExceptionFilter(EXCEPTION_POINTERS *ep, DWORD *pdwCode, void **ppAddr)
{
	*pdwCode = ep->ExceptionRecord->ExceptionCode;
	*ppAddr = ep->ExceptionRecord->ExceptionAddress;

	switch (*pdwCode) {
	case EXCEPTION_STACK_OVERFLOW:   // the stack is unusable, nothing sensible can be done
	case EXCEPTION_BREAKPOINT:       // leave these to the debugger
	case EXCEPTION_SINGLE_STEP:
		return EXCEPTION_CONTINUE_SEARCH;
	}
	return EXCEPTION_EXECUTE_HANDLER;
}

bool GuardedCall(const char *pszWhere, pfnGuardedProc fn, void *ctx, HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT &result)
{
	DWORD dwCode = 0;
	void *pAddr = nullptr;
	__try {
		result = fn(ctx, hwnd, msg, wParam, lParam);
		return true;
	}
	__except (ExceptionFilter(GetExceptionInformation(), &dwCode, &pAddr)) {
	}

	ReportException(pszWhere, msg, dwCode, pAddr);
	return false;
}

int GuardedHook(const char *pszWhere, MIRANDAHOOK fn, WPARAM wParam, LPARAM lParam)
{
	DWORD dwCode = 0;
	void *pAddr = nullptr;
	__try {
		return fn(wParam, lParam);
	}
	__except (ExceptionFilter(GetExceptionInformation(), &dwCode, &pAddr)) {
	}

	ReportException(pszWhere, 0, dwCode, pAddr);
	return 0;
}

INT_PTR GuardedService(const char *pszWhere, MIRANDASERVICE fn, WPARAM wParam, LPARAM lParam)
{
	DWORD dwCode = 0;
	void *pAddr = nullptr;
	__try {
		return fn(wParam, lParam);
	}
	__except (ExceptionFilter(GetExceptionInformation(), &dwCode, &pAddr)) {
	}

	ReportException(pszWhere, 0, dwCode, pAddr);
	return 1;
}

#else // compilers without SEH (only used for syntax checks): plain calls

bool GuardedCall(const char *, pfnGuardedProc fn, void *ctx, HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT &result)
{
	result = fn(ctx, hwnd, msg, wParam, lParam);
	(void)&ReportException;
	return true;
}

int GuardedHook(const char *, MIRANDAHOOK fn, WPARAM wParam, LPARAM lParam)
{
	return fn(wParam, lParam);
}

INT_PTR GuardedService(const char *, MIRANDASERVICE fn, WPARAM wParam, LPARAM lParam)
{
	return fn(wParam, lParam);
}

#endif
