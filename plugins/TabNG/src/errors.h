/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - error reporting and crash protection
//
// Every entry point of TabNG (window procedures, hooks, services) runs through a
// structured exception guard. Instead of taking Miranda down, an access violation or
// similar fault is turned into an error message, written to the log, and the affected
// view is switched into a "failed" state that can be retried by the user.
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#pragma once

// shows an error message asynchronously (popup if available, otherwise a message box)
// and writes it to the TabNG log; identical messages are shown only once per session
void ReportError(const wchar_t *pwszFormat, ...);

// same, but synchronous (for use while the plugin is loading)
void ReportErrorSync(const wchar_t *pwszFormat, ...);

// non-critical notice (only shown as popup, never as message box)
void ReportNotice(const wchar_t *pwszFormat, ...);

// reports a failed COM/Direct2D call once per location
void ReportHResult(const char *pszWhere, HRESULT hr);

// called by the dispatcher window in the UI thread, takes ownership of the string
void ShowQueuedError(wchar_t *pwszText, bool bNoticeOnly);

/////////////////////////////////////////////////////////////////////////////////////////
// guarded calls

typedef LRESULT (*pfnGuardedProc)(void *ctx, HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

// returns false if an exception was caught (and reported); result is undefined then
bool GuardedCall(const char *pszWhere, pfnGuardedProc fn, void *ctx, HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, LRESULT &result);

int     GuardedHook(const char *pszWhere, MIRANDAHOOK fn, WPARAM wParam, LPARAM lParam);
INT_PTR GuardedService(const char *pszWhere, MIRANDASERVICE fn, WPARAM wParam, LPARAM lParam);

#define SAFE_HOOK(fn)    [](WPARAM w, LPARAM l) -> int { return GuardedHook(#fn, fn, w, l); }
#define SAFE_SERVICE(fn) [](WPARAM w, LPARAM l) -> INT_PTR { return GuardedService(#fn, fn, w, l); }
