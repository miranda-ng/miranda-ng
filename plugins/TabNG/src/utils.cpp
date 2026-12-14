/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - helper functions
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

static bool ToLocal(time_t ts, SYSTEMTIME &st)
{
	ULARGE_INTEGER uli;
	uli.QuadPart = ((uint64_t)ts + 11644473600ull) * 10000000ull;  // Unix -> FILETIME

	FILETIME ft = { uli.LowPart, uli.HighPart };
	SYSTEMTIME stUtc;
	return FileTimeToSystemTime(&ft, &stUtc) && SystemTimeToTzSpecificLocalTime(nullptr, &stUtc, &st);
}

CMStringW FormatTime(time_t ts, bool bSeconds)
{
	SYSTEMTIME st;
	if (!ToLocal(ts, st))
		return CMStringW();

	wchar_t buf[64];
	GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, bSeconds ? 0 : TIME_NOSECONDS, &st, nullptr, buf, _countof(buf));
	return buf;
}

bool IsSameDay(time_t a, time_t b)
{
	SYSTEMTIME sa, sb;
	if (!ToLocal(a, sa) || !ToLocal(b, sb))
		return false;
	return sa.wYear == sb.wYear && sa.wMonth == sb.wMonth && sa.wDay == sb.wDay;
}

CMStringW FormatDay(time_t ts)
{
	time_t now = time(0);
	if (IsSameDay(ts, now))
		return TranslateT("Today");
	if (IsSameDay(ts, now - 86400))
		return TranslateT("Yesterday");

	SYSTEMTIME st;
	if (!ToLocal(ts, st))
		return CMStringW();

	wchar_t buf[128];
	// within the last week: weekday, otherwise long date
	if (now - ts < 6 * 86400)
		GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"dddd", buf, _countof(buf), nullptr);
	else
		GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &st, nullptr, buf, _countof(buf), nullptr);
	return buf;
}

CMStringW GetInitials(const wchar_t *pwszName)
{
	CMStringW ret;
	if (pwszName == nullptr)
		return L"?";

	bool bWordStart = true;
	for (const wchar_t *p = pwszName; *p && ret.GetLength() < 2; p++) {
		if (iswspace(*p) || *p == '.' || *p == '_' || *p == '-') {
			bWordStart = true;
			continue;
		}
		if (bWordStart && iswalnum(*p))
			ret.AppendChar(towupper(*p));
		bWordStart = false;
	}
	return ret.IsEmpty() ? CMStringW(L"?") : ret;
}

COLORREF ToColorRef(uint32_t rgb)
{
	return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

// stable colour per name for avatars without a picture
uint32_t ColorFromString(const wchar_t *pwszName)
{
	static const uint32_t palette[] = {
		0x00A884, 0x027EB5, 0x7F66FF, 0xFA6533, 0xC4532D, 0x3B8E6B, 0xA62C71, 0x5E47DE, 0x0063CB, 0xB4876E
	};

	uint32_t hash = 2166136261u;
	for (const wchar_t *p = pwszName ? pwszName : L""; *p; p++)
		hash = (hash ^ *p) * 16777619u;
	return palette[hash % _countof(palette)];
}

void CopyTextToClipboard(HWND hwnd, const wchar_t *pwszText)
{
	if (pwszText == nullptr)
		return;

	if (!OpenClipboard(hwnd)) {
		ReportNotice(TranslateT("The clipboard is in use by another program."));
		return;
	}

	EmptyClipboard();
	size_t cb = (wcslen(pwszText) + 1) * sizeof(wchar_t);
	bool bOk = false;
	if (HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, cb)) {
		if (void *p = GlobalLock(hMem)) {
			memcpy(p, pwszText, cb);
			GlobalUnlock(hMem);
			bOk = SetClipboardData(CF_UNICODETEXT, hMem) != nullptr;
		}
		if (!bOk)
			GlobalFree(hMem);
	}
	CloseClipboard();

	if (!bOk)
		ReportNotice(TranslateT("The text could not be copied to the clipboard."));
}

/////////////////////////////////////////////////////////////////////////////////////////
// Delivery receipts

bool IsEventDelivered(const DB::EventInfo &dbei)
{
	if (!(dbei.flags & DBEF_JSON) || dbei.pBlob == nullptr)
		return false;

	auto &json = dbei.getJson();
	return json.find(JSON_DELIVERED) != json.end();
}

// called in the UI thread for every ME_DB_EVENT_DELIVERED, also without an open window
void StoreDelivered(MEVENT hEvent)
{
	DB::EventInfo dbei(hEvent);
	if (!dbei || !dbei.bSent || IsEventDelivered(dbei))
		return;

	// db_event_setJson(hEvent, "dlv", &dbv) only works for events that are JSON already:
	// Dbx_sqlite runs json_set() on the stored data, which fails for a plain text message
	// ("SQLITE error 1") and for encrypted data. Like the core does for reactions, write the
	// whole JSON blob instead - this converts a plain text event (body -> "b") and lets the
	// database driver encrypt it if needed.
	auto &json = dbei.setJson();
	json << INT_PARAM(JSON_DELIVERED, 1);
	dbei.flushJson();
	db_event_setJson(hEvent, (const char *)dbei.pBlob);
}
