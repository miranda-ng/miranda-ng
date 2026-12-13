/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - security checks for received and sent files (see filesec.h)
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

#pragma comment(lib, "shlwapi.lib")

// identifies TabNG towards the Windows attachment services (remembers user decisions)
// {A8772F38-F204-4F02-81E3-348642D2229F}
static const GUID TABNG_CLIENT_GUID = { 0xa8772f38, 0xf204, 0x4f02, { 0x81, 0xe3, 0x34, 0x86, 0x42, 0xd2, 0x22, 0x9f } };

// zone source for incoming files: "about:internet" maps to the Internet zone and does
// not write any contact or server data into the Zone.Identifier stream
static const wchar_t ZONE_SOURCE[] = L"about:internet";

/////////////////////////////////////////////////////////////////////////////////////////
// extension tables (lower case, without dot)

static const wchar_t *g_dangerousExt[] = {
	// programs and installers
	L"exe", L"com", L"scr", L"pif", L"cpl", L"msi", L"msp", L"mst", L"msu", L"appx", L"appxbundle", L"msix",
	L"msixbundle", L"appinstaller", L"application", L"xbap", L"gadget", L"dll", L"ocx", L"sys", L"drv",
	// scripts
	L"bat", L"cmd", L"btm", L"ps1", L"ps1xml", L"ps2", L"ps2xml", L"psc1", L"psc2", L"psm1", L"psd1", L"vb",
	L"vbe", L"vbs", L"js", L"jse", L"wsf", L"wsh", L"ws", L"wsc", L"hta", L"sct", L"py", L"pyw", L"pyc", L"pl",
	L"rb", L"sh", L"jar", L"jnlp", L"reg", L"inf", L"ins", L"isp", L"mof", L"msc", L"msh", L"msh1", L"msh2",
	L"mshxml", L"msh1xml", L"msh2xml",
	// shortcuts and shell files
	L"lnk", L"url", L"scf", L"website", L"settingcontent-ms", L"library-ms", L"search-ms", L"searchconnector-ms",
	L"diagcab", L"theme", L"themepack", L"desktopthemepackfile", L"chm", L"hlp",
	// containers that bypass the Mark of the Web when mounted
	L"iso", L"img", L"vhd", L"vhdx",
	// Office files with macros / add-ins
	L"docm", L"dotm", L"xlsm", L"xltm", L"xlam", L"xll", L"pptm", L"potm", L"ppam", L"ppsm", L"sldm", L"iqy",
	L"slk", L"one", L"onepkg", L"wbk",
};

static const wchar_t *g_cautionExt[] = {
	L"pdf", L"doc", L"docx", L"dot", L"dotx", L"xls", L"xlsx", L"xlt", L"xltx", L"csv", L"ppt", L"pptx", L"pps",
	L"ppsx", L"rtf", L"odt", L"ods", L"odp", L"zip", L"rar", L"7z", L"tar", L"gz", L"tgz", L"bz2", L"xz", L"cab",
	L"htm", L"html", L"xhtml", L"mht", L"mhtml", L"svg", L"xml", L"eml", L"msg", L"ics", L"vcf", L"apk",
	L"mp4", L"m4v", L"mov", L"avi", L"mkv", L"webm", L"wmv", L"heic", L"heif", L"tif", L"tiff", L"aac", L"amr",
};

static const wchar_t *g_lowExt[] = { L"txt", L"log" };

struct ExtFormat { const wchar_t *ext; FileKind kind; FileFormat fmt; };
static const ExtFormat g_mediaExt[] = {
	{ L"png", FileKind::Image, FileFormat::Png },
	{ L"jpg", FileKind::Image, FileFormat::Jpeg }, { L"jpeg", FileKind::Image, FileFormat::Jpeg },
	{ L"jpe", FileKind::Image, FileFormat::Jpeg }, { L"jfif", FileKind::Image, FileFormat::Jpeg },
	{ L"gif", FileKind::Image, FileFormat::Gif },
	{ L"bmp", FileKind::Image, FileFormat::Bmp }, { L"dib", FileKind::Image, FileFormat::Bmp },
	{ L"webp", FileKind::Image, FileFormat::Webp },
	{ L"mp3", FileKind::Audio, FileFormat::Mp3 },
	{ L"ogg", FileKind::Audio, FileFormat::Ogg }, { L"oga", FileKind::Audio, FileFormat::Ogg },
	{ L"opus", FileKind::Audio, FileFormat::Ogg },
	{ L"m4a", FileKind::Audio, FileFormat::M4a },
	{ L"wav", FileKind::Audio, FileFormat::Wav },
	{ L"flac", FileKind::Audio, FileFormat::Flac },
};

static bool InList(const wchar_t *pwszExt, const wchar_t **list, size_t count)
{
	for (size_t i = 0; i < count; i++)
		if (!wcscmp(pwszExt, list[i]))
			return true;
	return false;
}

static bool IsBidiOrInvisible(wchar_t c)
{
	return (c >= 0x202A && c <= 0x202E)   // LRE, RLE, PDF, LRO, RLO
		|| (c >= 0x2066 && c <= 0x2069)    // LRI, RLI, FSI, PDI
		|| c == 0x200E || c == 0x200F || c == 0x061C  // LRM, RLM, ALM
		|| (c >= 0x200B && c <= 0x200D) || c == 0xFEFF; // zero-width characters
}

/////////////////////////////////////////////////////////////////////////////////////////

void FileCheck::Raise(FileRisk r, const wchar_t *pwszReason)
{
	if ((int)r > (int)risk) {
		risk = r;
		if (pwszReason)
			wszReason = pwszReason;
	}
	else if (pwszReason && wszReason.IsEmpty())
		wszReason = pwszReason;
}

CMStringW SanitizeFileName(const wchar_t *pwszName)
{
	CMStringW ret;
	if (pwszName == nullptr)
		return ret;

	// only the last path component, the sender has no say about folders
	const wchar_t *p = pwszName;
	for (const wchar_t *s = pwszName; *s; s++)
		if (*s == '\\' || *s == '/')
			p = s + 1;

	int iSpaces = 0;
	for (; *p; p++) {
		wchar_t c = *p;
		if (c < 0x20 || c == 0x7F || IsBidiOrInvisible(c))
			continue;
		if (c == ' ') {
			if (++iSpaces > 2)
				continue;   // long runs of spaces are used to push the real extension out of sight
		}
		else iSpaces = 0;
		ret.AppendChar(c);
	}
	ret.Trim();

	// keep the extension visible for long names
	if (ret.GetLength() > 120)
		ret = ret.Left(100) + L"\x2026" + ret.Right(15);
	if (ret.IsEmpty())
		ret = L"?";
	return ret;
}

CMStringW FormatFileSize(int64_t iSize)
{
	if (iSize < 0)
		return CMStringW();

	wchar_t buf[64];
	StrFormatByteSizeW(iSize, buf, _countof(buf));
	return buf;
}

bool IsLocalFile(const wchar_t *pwszPath, int64_t *piSize)
{
	if (pwszPath == nullptr || *pwszPath == 0)
		return false;

	// absolute local paths only; network shares are never touched automatically
	if (PathIsRelativeW(pwszPath) || (pwszPath[0] == '\\' && pwszPath[1] == '\\' && pwszPath[2] != '?'))
		return false;

	WIN32_FILE_ATTRIBUTE_DATA fad;
	if (!GetFileAttributesExW(pwszPath, GetFileExInfoStandard, &fad))
		return false;
	if (fad.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_REPARSE_POINT))
		return false;

	if (piSize)
		*piSize = ((int64_t)fad.nFileSizeHigh << 32) | fad.nFileSizeLow;
	return true;
}

/////////////////////////////////////////////////////////////////////////////////////////
// name check

FileCheck CheckFileName(const wchar_t *pwszName)
{
	FileCheck chk;
	chk.risk = FileRisk::Low;
	chk.wszDisplayName = SanitizeFileName(pwszName);

	if (pwszName == nullptr || *pwszName == 0) {
		chk.Raise(FileRisk::Caution, TranslateT("The file has no name."));
		return chk;
	}

	for (const wchar_t *p = pwszName; *p; p++)
		if (IsBidiOrInvisible(*p)) {
			chk.Raise(FileRisk::Dangerous, TranslateT("The file name contains hidden characters that can disguise the real file type."));
			break;
		}

	// Windows ignores trailing dots and spaces: "x.exe . " is an exe
	CMStringW wszName(chk.wszDisplayName);
	wszName.TrimRight(L". ");
	wszName.MakeLower();

	int iDot = wszName.ReverseFind('.');
	if (iDot <= 0 || iDot == wszName.GetLength() - 1) {
		chk.Raise(FileRisk::Caution, TranslateT("The file has no file type."));
		return chk;
	}
	chk.wszExt = wszName.Mid(iDot + 1);

	CMStringW wszStem = wszName.Left(iDot);
	wszStem.TrimRight(L". ");

	bool bDangerous = InList(chk.wszExt, g_dangerousExt, _countof(g_dangerousExt))
		|| AssocIsDangerous(CMStringW(L".") + chk.wszExt);

	if (bDangerous) {
		// "invoice.pdf.exe", "photo.jpg      .scr"
		int iDot2 = wszStem.ReverseFind('.');
		CMStringW wszInner = (iDot2 > 0) ? wszStem.Mid(iDot2 + 1) : CMStringW();
		bool bDisguised = !wszInner.IsEmpty() && (InList(wszInner, g_cautionExt, _countof(g_cautionExt))
			|| InList(wszInner, g_lowExt, _countof(g_lowExt))
			|| std::any_of(std::begin(g_mediaExt), std::end(g_mediaExt), [&](const ExtFormat &e) { return wszInner == e.ext; }));

		if (bDisguised)
			chk.Raise(FileRisk::Dangerous, TranslateT("The file is a program disguised as a document (double file extension)."));
		else
			chk.Raise(FileRisk::Dangerous, TranslateT("Files of this type can run programs on your computer."));
		return chk;
	}

	for (auto &e : g_mediaExt)
		if (chk.wszExt == e.ext) {
			chk.kind = e.kind;
			chk.format = e.fmt;
			return chk;
		}

	if (InList(chk.wszExt, g_lowExt, _countof(g_lowExt)))
		return chk;

	if (InList(chk.wszExt, g_cautionExt, _countof(g_cautionExt)))
		chk.Raise(FileRisk::Caution, TranslateT("Documents and archives can contain harmful content. Only open them if you trust the sender."));
	else
		chk.Raise(FileRisk::Caution, TranslateT("Unknown file type. Only open it if you trust the sender."));
	return chk;
}

/////////////////////////////////////////////////////////////////////////////////////////
// content sniffing

static bool StartsWith(const uint8_t *p, size_t cb, const char *sig, size_t len, size_t offset = 0)
{
	return cb >= offset + len && !memcmp(p + offset, sig, len);
}

static bool ContainsNoCase(const uint8_t *p, size_t cb, const char *needle)
{
	size_t n = strlen(needle);
	for (size_t i = 0; i + n <= cb; i++)
		if (!_strnicmp((const char *)p + i, needle, n))
			return true;
	return false;
}

static FileFormat SniffFormat(const uint8_t *p, size_t cb)
{
	if (p == nullptr || cb < 4)
		return FileFormat::None;

	if (StartsWith(p, cb, "MZ", 2))
		return FileFormat::Executable;
	if (StartsWith(p, cb, "\x4C\x00\x00\x00\x01\x14\x02\x00", 8))
		return FileFormat::Shortcut;

	if (StartsWith(p, cb, "\x89PNG\r\n\x1A\n", 8)) return FileFormat::Png;
	if (StartsWith(p, cb, "\xFF\xD8\xFF", 3))       return FileFormat::Jpeg;
	if (StartsWith(p, cb, "GIF87a", 6) || StartsWith(p, cb, "GIF89a", 6)) return FileFormat::Gif;
	if (StartsWith(p, cb, "BM", 2) && cb >= 26)     return FileFormat::Bmp;
	if (StartsWith(p, cb, "RIFF", 4) && StartsWith(p, cb, "WEBP", 4, 8)) return FileFormat::Webp;
	if (StartsWith(p, cb, "RIFF", 4) && StartsWith(p, cb, "WAVE", 4, 8)) return FileFormat::Wav;
	if (StartsWith(p, cb, "OggS", 4))  return FileFormat::Ogg;
	if (StartsWith(p, cb, "fLaC", 4))  return FileFormat::Flac;
	if (StartsWith(p, cb, "ID3", 3))   return FileFormat::Mp3;
	if (p[0] == 0xFF && (p[1] & 0xE0) == 0xE0 && (p[1] & 0x06) != 0) return FileFormat::Mp3; // MPEG audio frame sync, layer != 0
	if (StartsWith(p, cb, "ftyp", 4, 4)) {
		static const char *brands[] = { "M4A ", "M4B ", "mp42", "mp41", "isom", "iso2", "dash" };
		for (auto *b : brands)
			if (StartsWith(p, cb, b, 4, 8))
				return FileFormat::M4a;
	}

	if (StartsWith(p, cb, "PK\x03\x04", 4))  return FileFormat::Zip;
	if (StartsWith(p, cb, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8)) return FileFormat::Ole;
	if (StartsWith(p, cb, "%PDF", 4))        return FileFormat::Pdf;

	// scripts: shebang (but not "#!AMR"), or markup with active content
	if (StartsWith(p, cb, "#!", 2) && !StartsWith(p, cb, "#!AMR", 5))
		return FileFormat::Script;

	size_t probe = std::min<size_t>(cb, 4096);
	size_t i = 0;
	if (StartsWith(p, cb, "\xEF\xBB\xBF", 3))
		i = 3;
	while (i < probe && (p[i] == ' ' || p[i] == '\t' || p[i] == '\r' || p[i] == '\n'))
		i++;
	if (i < probe && p[i] == '<')
		if (ContainsNoCase(p, probe, "<script") || ContainsNoCase(p, probe, "<hta:") || ContainsNoCase(p, probe, "javascript:"))
			return FileFormat::Script;

	return FileFormat::None;
}

static FileKind KindOf(FileFormat fmt)
{
	switch (fmt) {
	case FileFormat::Png: case FileFormat::Jpeg: case FileFormat::Gif: case FileFormat::Bmp: case FileFormat::Webp:
		return FileKind::Image;
	case FileFormat::Mp3: case FileFormat::Ogg: case FileFormat::M4a: case FileFormat::Wav: case FileFormat::Flac:
		return FileKind::Audio;
	default:
		return FileKind::Generic;
	}
}

FileCheck CheckFileContent(const wchar_t *pwszName, const uint8_t *pData, size_t cbData, int64_t iFileSize)
{
	FileCheck chk = CheckFileName(pwszName);
	FileFormat sniffed = SniffFormat(pData, cbData);

	switch (sniffed) {
	case FileFormat::Executable:
		chk.kind = FileKind::Generic;
		chk.Raise(FileRisk::Dangerous, TranslateT("The file contains a Windows program, whatever its name says."));
		return chk;

	case FileFormat::Shortcut:
		chk.kind = FileKind::Generic;
		chk.Raise(FileRisk::Dangerous, TranslateT("The file is a Windows shortcut that can start programs."));
		return chk;

	case FileFormat::Script:
		chk.kind = FileKind::Generic;
		chk.Raise(FileRisk::Dangerous, TranslateT("The file contains script code."));
		return chk;

	case FileFormat::Zip:
	case FileFormat::Ole:
	case FileFormat::Pdf:
		if (chk.kind != FileKind::Generic) {
			chk.kind = FileKind::Generic;
			chk.Raise(FileRisk::Caution, TranslateT("The content of the file does not match its file type."));
		}
		else chk.Raise(FileRisk::Caution, TranslateT("Documents and archives can contain harmful content. Only open them if you trust the sender."));
		return chk;

	default:
		break;
	}

	// previews only if extension and content both say image (or both say audio)
	if (chk.kind != FileKind::Generic) {
		if (KindOf(sniffed) != chk.kind) {
			chk.kind = FileKind::Generic;
			chk.Raise(FileRisk::Caution, TranslateT("The content of the file does not match its file type."));
			return chk;
		}
		chk.format = sniffed;

		if (chk.kind == FileKind::Image && iFileSize > MAX_IMAGE_FILE_SIZE) {
			chk.kind = FileKind::Generic;
			chk.Raise(FileRisk::Caution, TranslateT("The image is too large for a preview."));
		}
		else if (chk.kind == FileKind::Audio && iFileSize > MAX_AUDIO_FILE_SIZE) {
			chk.kind = FileKind::Generic;
			chk.Raise(FileRisk::Caution, TranslateT("The audio file is too large to be played here."));
		}
	}
	else if (KindOf(sniffed) != FileKind::Generic)
		chk.Raise(FileRisk::Caution, TranslateT("The content of the file does not match its file type."));

	return chk;
}

/////////////////////////////////////////////////////////////////////////////////////////
// virus scan + Mark of the Web

bool ScanAndMarkFile(const wchar_t *pwszPath, CMStringW &wszError)
{
	com_ptr<IAttachmentExecute> pae;
	HRESULT hr = CoCreateInstance(CLSID_AttachmentServices, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(pae.put()));
	if (FAILED(hr)) {
		wszError.Format(TranslateT("The file could not be checked by the virus scanner (HRESULT 0x%08X)."), (unsigned)hr);
		return true; // not blocked, but the caller must not treat the file as checked
	}

	pae->SetClientGuid(TABNG_CLIENT_GUID);
	pae->SetClientTitle(L"Miranda NG");
	pae->SetLocalPath(pwszPath);
	pae->SetSource(ZONE_SOURCE);

	hr = pae->Save();   // runs the registered virus scanner and writes Zone.Identifier
	if (FAILED(hr)) {
		wszError.Format(TranslateT("The file was blocked by the virus scanner or by a Windows policy (HRESULT 0x%08X)."), (unsigned)hr);
		return false;
	}

	if (!IsLocalFile(pwszPath)) {
		wszError = TranslateT("The file was removed by the virus scanner.");
		return false;
	}

	wszError.Empty();
	return true;
}

/////////////////////////////////////////////////////////////////////////////////////////
// opening

void SafeOpenFile(HWND hwndOwner, const wchar_t *pwszPath, const FileCheck &chk, bool bOutgoing)
{
	if (!IsLocalFile(pwszPath)) {
		ReportError(TranslateT("The file does not exist (any more)."));
		return;
	}

	if (chk.risk == FileRisk::Blocked) {
		MessageBoxW(hwndOwner, chk.wszReason, TranslateT("File blocked"), MB_OK | MB_ICONERROR);
		return;
	}

	if (chk.risk == FileRisk::Dangerous && !bOutgoing) {
		CMStringW wszMsg(FORMAT, L"%s\r\n\r\n%s\r\n\r\n%s", chk.wszDisplayName.c_str(), chk.wszReason.c_str(),
			TranslateT("TabNG does not open this file because it can harm your computer. If you are absolutely sure that the file is safe, open it from Explorer (\"Show in folder\"); Windows will warn you again."));
		MessageBoxW(hwndOwner, wszMsg, TranslateT("Potentially dangerous file"), MB_OK | MB_ICONWARNING);
		return;
	}

	com_ptr<IAttachmentExecute> pae;
	HRESULT hr = CoCreateInstance(CLSID_AttachmentServices, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(pae.put()));
	if (FAILED(hr)) {
		ReportError(TranslateT("The file cannot be opened safely because the Windows attachment services are not available (HRESULT 0x%08X)."), (unsigned)hr);
		return;
	}

	pae->SetClientGuid(TABNG_CLIENT_GUID);
	pae->SetClientTitle(L"Miranda NG");
	pae->SetLocalPath(pwszPath);
	if (!bOutgoing)
		pae->SetSource(ZONE_SOURCE);

	hr = pae->CheckPolicy();
	if (FAILED(hr)) {
		ReportError(TranslateT("Opening this file is blocked by a Windows security policy."));
		return;
	}

	// ask the user for everything that is not known to be harmless
	if (hr == S_FALSE || (!bOutgoing && chk.risk != FileRisk::Low)) {
		ATTACHMENT_ACTION action = ATTACHMENT_ACTION_CANCEL;
		hr = pae->Prompt(hwndOwner, ATTACHMENT_PROMPT_EXEC, &action);
		if (FAILED(hr) || action != ATTACHMENT_ACTION_EXEC)
			return;
	}

	hr = pae->Execute(hwndOwner, nullptr, nullptr);
	if (FAILED(hr))
		ReportError(TranslateT("The file could not be opened (HRESULT 0x%08X)."), (unsigned)hr);
}

void ShowFileInFolder(const wchar_t *pwszPath)
{
	if (!IsLocalFile(pwszPath)) {
		ReportError(TranslateT("The file does not exist (any more)."));
		return;
	}

	PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(pwszPath);
	if (pidl == nullptr) {
		ReportError(TranslateT("The folder could not be opened."));
		return;
	}

	HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
	ILFree(pidl);
	if (FAILED(hr))
		ReportError(TranslateT("The folder could not be opened (HRESULT 0x%08X)."), (unsigned)hr);
}
