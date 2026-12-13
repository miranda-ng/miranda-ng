/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - security checks for received and sent files
//
// Defence in depth, nothing is trusted that comes from the other side:
//  1. File name:   hidden direction characters (RTLO), double extensions, control
//                  characters, trailing dots/spaces, dangerous extensions (own list
//                  plus Windows' AssocIsDangerous()).
//  2. Content:     the first bytes are sniffed; a Windows program, shortcut or script is
//                  dangerous whatever its extension says; previews are only created
//                  when the content really is a supported image/audio format AND
//                  matches the extension.
//  3. Antivirus:   every incoming file is handed to IAttachmentExecute::Save(), which
//                  runs the registered virus scanner (e.g. Microsoft Defender) and
//                  writes the Mark of the Web (Zone.Identifier, Internet zone), so that
//                  SmartScreen and Office Protected View apply later as well.
//  4. Opening:     dangerous files are never opened from TabNG; other files go through
//                  IAttachmentExecute::CheckPolicy/Prompt/Execute (Windows warning).
//  5. Previews:    decoded on a worker thread with size and dimension limits, only by
//                  codecs from Microsoft, from a memory copy of the file (no re-read).
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#pragma once

enum class FileKind { Generic, Image, Audio };

enum class FileRisk
{
	Unknown,     // not inspected yet
	Low,         // known harmless format (image, audio, plain text ...)
	Caution,     // documents, archives, unknown formats: open only after a Windows prompt
	Dangerous,   // programs, scripts, disguised names: never opened by TabNG
	Blocked      // removed or blocked by the virus scanner / policy
};

enum class FileFormat
{
	None,
	Png, Jpeg, Gif, Bmp, Webp,       // images
	Mp3, Ogg, M4a, Wav, Flac,        // audio
	Executable, Shortcut, Script,    // sniffed dangerous content
	Zip, Ole, Pdf
};

// limits for previews and playback
#define MAX_IMAGE_FILE_SIZE   (30 * 1024 * 1024)
#define MAX_IMAGE_PIXELS      (50u * 1000u * 1000u)
#define MAX_IMAGE_SIDE        20000u
#define MAX_AUDIO_FILE_SIZE   (100 * 1024 * 1024)

struct FileCheck
{
	FileKind   kind = FileKind::Generic;
	FileRisk   risk = FileRisk::Unknown;
	FileFormat format = FileFormat::None;
	CMStringW  wszDisplayName;   // sanitised name for display
	CMStringW  wszExt;           // lower case, without dot
	CMStringW  wszReason;        // translated explanation (empty if nothing to say)

	bool CanPreview() const { return kind != FileKind::Generic && risk == FileRisk::Low; }
	void Raise(FileRisk r, const wchar_t *pwszReason);
};

// checks the name only (before a file is downloaded)
FileCheck   CheckFileName(const wchar_t *pwszName);

// sniffs the first bytes of a buffer and combines the result with a name check
FileCheck   CheckFileContent(const wchar_t *pwszName, const uint8_t *pData, size_t cbData, int64_t iFileSize);

// runs the virus scanner and writes the Mark of the Web (blocking, call it on a
// worker thread with COM initialised as STA). Returns false if the file was blocked.
bool        ScanAndMarkFile(const wchar_t *pwszPath, CMStringW &wszError);

// opens a file with the associated program after all checks (UI thread)
void        SafeOpenFile(HWND hwndOwner, const wchar_t *pwszPath, const FileCheck &chk, bool bOutgoing);

// opens Explorer and selects the file
void        ShowFileInFolder(const wchar_t *pwszPath);

// helpers
CMStringW   SanitizeFileName(const wchar_t *pwszName);
CMStringW   FormatFileSize(int64_t iSize);
bool        IsLocalFile(const wchar_t *pwszPath, int64_t *piSize = nullptr);
