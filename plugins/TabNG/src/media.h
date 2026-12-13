/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - background inspection of files, image previews and audio playback
//
// All work on untrusted file content (sniffing, virus scan, image decoding, audio
// probing) happens on one worker thread with its own COM apartment, guarded against
// faults. Results are posted to the dispatcher window (WM_NG_MEDIA).
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#pragma once

struct MediaRequest
{
	MCONTACT  hContact = 0;
	MEVENT    hEvent = 0;
	CMStringW wszPath;          // local file
	CMStringW wszName;          // name as sent by the other side
	bool      bIncoming = true; // incoming files are scanned and marked
	bool      bFull = false;    // request for the image viewer (large decode)
	UINT      maxSide = 512;    // longest side of the decoded image in pixels
};

struct MediaResult
{
	MCONTACT  hContact = 0;
	MEVENT    hEvent = 0;
	bool      bFull = false;
	FileCheck check;
	CMStringW wszPath;

	// image (32bpp premultiplied BGRA, stride = width * 4)
	std::vector<uint8_t> pixels;
	UINT      width = 0, height = 0;

	// audio
	double    duration = 0;
};

void Media_Init();
void Media_Uninit();                          // stops the worker thread
void Media_Request(MediaRequest *pRequest);  // takes ownership

/////////////////////////////////////////////////////////////////////////////////////////
// audio playback (UI thread)

class AudioPlayer
{
	struct Impl;
	Impl *m_impl = nullptr;

public:
	static AudioPlayer& Get();

	bool   Toggle(MEVENT hEvent, const wchar_t *pwszPath);  // play / pause
	void   Stop();
	void   Seek(double fraction);
	void   Shutdown();

	MEVENT Current() const;      // event currently loaded (playing or paused), 0 = none
	bool   IsPlaying() const;
	double Position() const;     // seconds
	double Duration() const;     // seconds, 0 if unknown

	void   OnEngineEvent(DWORD dwEvent, LPARAM lParam);  // posted by the engine (WM_NG_AUDIO)
};
