/////////////////////////////////////////////////////////////////////////////////////////
// TabNG - background inspection of files, image previews and audio playback
//
// Notes for maintainers:
//  * The worker thread keeps a reference to TabNG.dll (FreeLibraryAndExitThread), so a
//    slow virus scan during shutdown can never run code of an unloaded DLL.
//  * The worker creates its own WIC factory: interfaces created in Miranda's STA main
//    thread must not be used directly from another apartment.
//  * Images are decoded from an in-memory copy of the file that was checked before,
//    only by decoders whose vendor is Microsoft, with file size and pixel limits.
//  * Media Foundation may load third-party codecs for audio; audio files are therefore
//    only probed/played after the virus scan and only for whitelisted, sniffed formats.
//    A sandboxed helper process would be the next hardening step (see README).
//
// AI NOTICE: this file was created with AI assistance (Claude, Anthropic) - review before use.
/////////////////////////////////////////////////////////////////////////////////////////

#include "stdafx.h"

#include <deque>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#undef GetCurrentTime    // winbase.h macro clashes with IMFMediaEngine::GetCurrentTime
#include <mfmediaengine.h>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "oleaut32.lib")

/////////////////////////////////////////////////////////////////////////////////////////
// worker state

static mir_cs g_csQueue;
static std::deque<MediaRequest *> g_queue;
static HANDLE g_hWake = nullptr, g_hThread = nullptr;
static volatile LONG g_bStop = 0;

struct ScanCacheEntry { bool bOk; CMStringW wszError; };
static std::map<CMStringW, ScanCacheEntry> g_scanCache;   // worker thread only

static com_ptr<IWICImagingFactory> g_workerWic;          // worker thread only
static bool g_bWorkerMF = false;                          // worker thread only

/////////////////////////////////////////////////////////////////////////////////////////
// file helpers

static size_t ReadFileHead(const wchar_t *pwszPath, uint8_t *pBuf, size_t cbBuf)
{
	HANDLE hFile = CreateFileW(pwszPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (hFile == INVALID_HANDLE_VALUE)
		return 0;

	DWORD cbRead = 0;
	if (!ReadFile(hFile, pBuf, (DWORD)cbBuf, &cbRead, nullptr))
		cbRead = 0;
	CloseHandle(hFile);
	return cbRead;
}

static bool ReadWholeFile(const wchar_t *pwszPath, size_t cbMax, std::vector<uint8_t> &data)
{
	HANDLE hFile = CreateFileW(pwszPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
	if (hFile == INVALID_HANDLE_VALUE)
		return false;

	bool bOk = false;
	LARGE_INTEGER li;
	if (GetFileSizeEx(hFile, &li) && li.QuadPart > 0 && (uint64_t)li.QuadPart <= cbMax) {
		data.resize((size_t)li.QuadPart);
		size_t done = 0;
		while (done < data.size()) {
			DWORD cbRead = 0, cbWant = (DWORD)std::min<size_t>(data.size() - done, 1 << 20);
			if (!ReadFile(hFile, data.data() + done, cbWant, &cbRead, nullptr) || cbRead == 0)
				break;
			done += cbRead;
		}
		bOk = (done == data.size());
	}
	CloseHandle(hFile);
	return bOk;
}

static CMStringW ScanCacheKey(const wchar_t *pwszPath)
{
	WIN32_FILE_ATTRIBUTE_DATA fad = {};
	GetFileAttributesExW(pwszPath, GetFileExInfoStandard, &fad);
	return CMStringW(FORMAT, L"%s|%u|%u|%u|%u", pwszPath, fad.nFileSizeHigh, fad.nFileSizeLow,
		fad.ftLastWriteTime.dwHighDateTime, fad.ftLastWriteTime.dwLowDateTime);
}

/////////////////////////////////////////////////////////////////////////////////////////
// image decoding

static const GUID* ContainerOf(FileFormat fmt)
{
	switch (fmt) {
	case FileFormat::Png:  return &GUID_ContainerFormatPng;
	case FileFormat::Jpeg: return &GUID_ContainerFormatJpeg;
	case FileFormat::Gif:  return &GUID_ContainerFormatGif;
	case FileFormat::Bmp:  return &GUID_ContainerFormatBmp;
	case FileFormat::Webp: return &GUID_ContainerFormatWebp;
	default:               return nullptr;
	}
}

static WICBitmapTransformOptions ReadOrientation(IWICBitmapFrameDecode *pFrame)
{
	int opt = WICBitmapTransformRotate0;

	com_ptr<IWICMetadataQueryReader> qr;
	if (FAILED(pFrame->GetMetadataQueryReader(qr.put())))
		return WICBitmapTransformRotate0;

	PROPVARIANT pv;
	PropVariantInit(&pv);
	if (SUCCEEDED(qr->GetMetadataByName(L"/app1/ifd/{ushort=274}", &pv)) && pv.vt == VT_UI2) {
		switch (pv.uiVal) {
		case 2: opt = WICBitmapTransformFlipHorizontal; break;
		case 3: opt = WICBitmapTransformRotate180; break;
		case 4: opt = WICBitmapTransformFlipVertical; break;
		case 5: opt = WICBitmapTransformRotate90 | WICBitmapTransformFlipHorizontal; break;
		case 6: opt = WICBitmapTransformRotate90; break;
		case 7: opt = WICBitmapTransformRotate270 | WICBitmapTransformFlipHorizontal; break;
		case 8: opt = WICBitmapTransformRotate270; break;
		}
	}
	PropVariantClear(&pv);
	return (WICBitmapTransformOptions)opt;
}

static bool DecodeImage(const std::vector<uint8_t> &data, FileFormat fmt, UINT maxSide, MediaResult &res, CMStringW &wszError)
{
	if (!g_workerWic && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(g_workerWic.put())))) {
		wszError = TranslateT("The Windows imaging component is not available.");
		return false;
	}

	auto *wic = g_workerWic.get();
	com_ptr<IWICStream> stream;
	if (FAILED(wic->CreateStream(stream.put())) || FAILED(stream->InitializeFromMemory((BYTE *)data.data(), (DWORD)data.size()))) {
		wszError = TranslateT("The image could not be read.");
		return false;
	}

	com_ptr<IWICBitmapDecoder> dec;
	if (FAILED(wic->CreateDecoderFromStream(stream.get(), &GUID_VendorMicrosoftBuiltIn, WICDecodeMetadataCacheOnDemand, dec.put()))) {
		wszError = TranslateT("The image format is not supported.");
		return false;
	}

	// only decoders shipped by Microsoft, and only the format we sniffed
	com_ptr<IWICBitmapDecoderInfo> info;
	GUID vendor = {}, container = {};
	if (FAILED(dec->GetDecoderInfo(info.put())) || FAILED(info->GetVendorGUID(&vendor))
		|| (vendor != GUID_VendorMicrosoft && vendor != GUID_VendorMicrosoftBuiltIn)) {
		wszError = TranslateT("The image would have to be decoded by a third-party codec, which TabNG does not use.");
		return false;
	}
	const GUID *pExpected = ContainerOf(fmt);
	if (FAILED(dec->GetContainerFormat(&container)) || pExpected == nullptr || container != *pExpected) {
		wszError = TranslateT("The content of the file does not match its file type.");
		return false;
	}

	com_ptr<IWICBitmapFrameDecode> frame;
	UINT w = 0, h = 0;
	if (FAILED(dec->GetFrame(0, frame.put())) || FAILED(frame->GetSize(&w, &h)) || w == 0 || h == 0) {
		wszError = TranslateT("The image could not be read.");
		return false;
	}
	if (w > MAX_IMAGE_SIDE || h > MAX_IMAGE_SIDE || (uint64_t)w * h > MAX_IMAGE_PIXELS) {
		wszError = TranslateT("The image is too large for a preview.");
		return false;
	}

	com_ptr<IWICBitmapSource> src;
	frame.as(src);

	// scale down first (cheaper), then rotate according to EXIF
	double scale = std::min(1.0, (double)maxSide / std::max(w, h));
	if (scale < 1.0) {
		UINT tw = std::max(1u, (UINT)(w * scale + 0.5)), th = std::max(1u, (UINT)(h * scale + 0.5));
		com_ptr<IWICBitmapScaler> scaler;
		if (FAILED(wic->CreateBitmapScaler(scaler.put())) || FAILED(scaler->Initialize(src.get(), tw, th, WICBitmapInterpolationModeFant))) {
			wszError = TranslateT("The image could not be scaled.");
			return false;
		}
		scaler.as(src);
	}

	if (fmt == FileFormat::Jpeg) {
		WICBitmapTransformOptions opt = ReadOrientation(frame.get());
		if (opt != WICBitmapTransformRotate0) {
			com_ptr<IWICBitmapFlipRotator> rot;
			if (SUCCEEDED(wic->CreateBitmapFlipRotator(rot.put())) && SUCCEEDED(rot->Initialize(src.get(), opt)))
				rot.as(src);
		}
	}

	com_ptr<IWICFormatConverter> conv;
	if (FAILED(wic->CreateFormatConverter(conv.put()))
		|| FAILED(conv->Initialize(src.get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) {
		wszError = TranslateT("The image could not be converted.");
		return false;
	}

	UINT ow = 0, oh = 0;
	conv->GetSize(&ow, &oh);
	if (ow == 0 || oh == 0 || ow > 8192 || oh > 8192) {
		wszError = TranslateT("The image could not be converted.");
		return false;
	}

	res.pixels.resize((size_t)ow * oh * 4);
	if (FAILED(conv->CopyPixels(nullptr, ow * 4, (UINT)res.pixels.size(), res.pixels.data()))) {
		res.pixels.clear();
		wszError = TranslateT("The image could not be decoded.");
		return false;
	}
	res.width = ow;
	res.height = oh;
	return true;
}

/////////////////////////////////////////////////////////////////////////////////////////
// audio probing

static bool ProbeAudio(const wchar_t *pwszPath, MediaResult &res, CMStringW &wszError)
{
	if (!g_bWorkerMF) {
		wszError = TranslateT("Audio playback is not available on this system (Media Foundation is missing).");
		return false;
	}

	com_ptr<IMFSourceReader> reader;
	if (FAILED(MFCreateSourceReaderFromURL(pwszPath, nullptr, reader.put()))) {
		wszError = TranslateT("The audio file could not be read.");
		return false;
	}

	com_ptr<IMFMediaType> type;
	if (FAILED(reader->GetNativeMediaType((DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, type.put()))) {
		wszError = TranslateT("The file does not contain audio.");
		return false;
	}

	PROPVARIANT var;
	PropVariantInit(&var);
	if (SUCCEEDED(reader->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &var)) && var.vt == VT_UI8)
		res.duration = var.uhVal.QuadPart / 10000000.0;
	PropVariantClear(&var);
	return true;
}

/////////////////////////////////////////////////////////////////////////////////////////
// one request

static void ProcessRequest(const MediaRequest &req, MediaResult &res)
{
	res.hContact = req.hContact;
	res.hEvent = req.hEvent;
	res.bFull = req.bFull;
	res.wszPath = req.wszPath;

	int64_t iSize = 0;
	if (!IsLocalFile(req.wszPath, &iSize)) {
		res.check = CheckFileName(req.wszName);
		res.check.kind = FileKind::Generic;
		res.check.Raise(FileRisk::Caution, TranslateT("The file does not exist (any more)."));
		return;
	}

	uint8_t head[4096];
	size_t cbHead = ReadFileHead(req.wszPath, head, sizeof(head));
	res.check = CheckFileContent(req.wszName, head, cbHead, iSize);

	// every incoming file goes through the virus scanner, dangerous ones included
	if (req.bIncoming) {
		CMStringW wszKey = ScanCacheKey(req.wszPath);
		auto it = g_scanCache.find(wszKey);
		if (it == g_scanCache.end()) {
			ScanCacheEntry e;
			e.bOk = ScanAndMarkFile(req.wszPath, e.wszError);
			it = g_scanCache.emplace(wszKey, e).first;
			if (!e.bOk)
				g_plugin.debugLogW(L"file blocked by the scanner: %s", e.wszError.c_str());
		}

		if (!it->second.bOk) {
			res.check.kind = FileKind::Generic;
			res.check.risk = FileRisk::Blocked;
			res.check.wszReason = it->second.wszError;
			return;
		}
		if (!it->second.wszError.IsEmpty())   // could not be scanned: no preview
			res.check.Raise(FileRisk::Caution, it->second.wszError);
	}

	if (!res.check.CanPreview())
		return;

	CMStringW wszError;
	if (res.check.kind == FileKind::Image) {
		std::vector<uint8_t> data;
		bool bOk = ReadWholeFile(req.wszPath, MAX_IMAGE_FILE_SIZE, data);
		if (bOk) {
			// check the bytes that are actually decoded (the file may have changed)
			res.check = CheckFileContent(req.wszName, data.data(), data.size(), (int64_t)data.size());
			bOk = res.check.CanPreview() && DecodeImage(data, res.check.format, req.maxSide, res, wszError);
		}
		else wszError = TranslateT("The image could not be read.");

		if (!bOk) {
			res.check.kind = FileKind::Generic;
			res.check.Raise(FileRisk::Caution, wszError.IsEmpty() ? nullptr : wszError.c_str());
		}
	}
	else if (res.check.kind == FileKind::Audio) {
		if (!ProbeAudio(req.wszPath, res, wszError)) {
			res.check.kind = FileKind::Generic;
			res.check.Raise(FileRisk::Caution, wszError);
		}
	}
}

/////////////////////////////////////////////////////////////////////////////////////////
// worker thread

struct GuardedJob
{
	MediaRequest *req;
	MediaResult  *res;
};

static LRESULT RunJob(void *ctx, HWND, UINT, WPARAM, LPARAM)
{
	auto *job = (GuardedJob *)ctx;
	ProcessRequest(*job->req, *job->res);
	return 0;
}

static void WorkerLoop()
{
	while (!g_bStop) {
		MediaRequest *req = nullptr;
		{
			mir_cslock lck(g_csQueue);
			if (!g_queue.empty()) {
				req = g_queue.front();
				g_queue.pop_front();
			}
		}

		if (req == nullptr) {
			if (WaitForSingleObject(g_hWake, INFINITE) != WAIT_OBJECT_0)
				break;
			continue;
		}

		auto *res = new MediaResult();
		GuardedJob job = { req, res };
		LRESULT dummy;
		if (!GuardedCall("MediaWorker", RunJob, &job, nullptr, 0, 0, 0, dummy)) {
			// the fault was reported; never preview a file whose inspection crashed
			res->pixels.clear();
			res->check.kind = FileKind::Generic;
			res->check.Raise(FileRisk::Caution, TranslateT("The file could not be checked because of an internal error."));
		}
		delete req;

		if (g_bStop || !g_hwndDispatcher || !PostMessage(g_hwndDispatcher, WM_NG_MEDIA, 0, (LPARAM)res))
			delete res;
	}
}

static DWORD WINAPI WorkerThread(void *param)
{
	HMODULE hSelf = (HMODULE)param;

	HRESULT hrCom = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	HRESULT hrMf = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
	g_bWorkerMF = SUCCEEDED(hrMf);

	WorkerLoop();

	g_workerWic.reset();
	g_scanCache.clear();
	if (g_bWorkerMF)
		MFShutdown();
	if (SUCCEEDED(hrCom))
		CoUninitialize();

	FreeLibraryAndExitThread(hSelf, 0);
}

static void StartWorker()
{
	if (g_hThread)
		return;

	HMODULE hSelf = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)&StartWorker, &hSelf)) {
		ReportError(TranslateT("TabNG: the file check could not be started (error %u)."), GetLastError());
		return;
	}

	g_hThread = CreateThread(nullptr, 0, WorkerThread, hSelf, 0, nullptr);
	if (g_hThread == nullptr) {
		FreeLibrary(hSelf);
		ReportError(TranslateT("TabNG: the file check could not be started (error %u)."), GetLastError());
	}
}

void Media_Init()
{
	g_bStop = 0;
	g_hWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

void Media_Uninit()
{
	InterlockedExchange(&g_bStop, 1);
	if (g_hWake)
		SetEvent(g_hWake);

	bool bExited = true;
	if (g_hThread) {
		bExited = WaitForSingleObject(g_hThread, 5000) == WAIT_OBJECT_0;
		if (!bExited)
			g_plugin.debugLogA("media worker still busy at shutdown");
		CloseHandle(g_hThread);
		g_hThread = nullptr;
	}

	{
		mir_cslock lck(g_csQueue);
		for (auto *p : g_queue)
			delete p;
		g_queue.clear();
	}

	// a busy worker still needs the event; it keeps the DLL loaded until it finishes
	if (bExited && g_hWake) {
		CloseHandle(g_hWake);
		g_hWake = nullptr;
	}
}

void Media_Request(MediaRequest *pRequest)
{
	if (g_bStop || g_hWake == nullptr) {
		delete pRequest;
		return;
	}

	{
		mir_cslock lck(g_csQueue);
		g_queue.push_back(pRequest);
	}
	StartWorker();
	SetEvent(g_hWake);
}

/////////////////////////////////////////////////////////////////////////////////////////
// audio playback with the Media Foundation media engine (audio only, no window)

class EngineNotify : public IMFMediaEngineNotify
{
	LONG m_ref = 1;

public:
	virtual ~EngineNotify() = default;

	STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
	{
		if (ppv == nullptr)
			return E_POINTER;
		if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFMediaEngineNotify)) {
			*ppv = static_cast<IMFMediaEngineNotify *>(this);
			AddRef();
			return S_OK;
		}
		*ppv = nullptr;
		return E_NOINTERFACE;
	}

	STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_ref); }

	STDMETHODIMP_(ULONG) Release() override
	{
		ULONG ref = InterlockedDecrement(&m_ref);
		if (ref == 0)
			delete this;
		return ref;
	}

	// called on a Media Foundation thread
	STDMETHODIMP EventNotify(DWORD dwEvent, DWORD_PTR param1, DWORD param2) override
	{
		if (dwEvent == MF_MEDIA_ENGINE_EVENT_NOTIFYSTABLESTATE) {
			SetEvent((HANDLE)param1);
			return S_OK;
		}

		if (g_hwndDispatcher)
			PostMessage(g_hwndDispatcher, WM_NG_AUDIO, dwEvent, (dwEvent == MF_MEDIA_ENGINE_EVENT_ERROR) ? (LPARAM)param2 : 0);
		return S_OK;
	}
};

struct AudioPlayer::Impl
{
	bool bMFStarted = false;
	bool bUnavailable = false;
	com_ptr<IMFMediaEngine> engine;
	EngineNotify *notify = nullptr;
	MEVENT hEvent = 0;

	bool EnsureEngine()
	{
		if (engine)
			return true;

		if (bUnavailable) {
			ReportError(TranslateT("Audio playback is not available on this system (Media Foundation is missing)."));
			return false;
		}

		HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
		if (FAILED(hr)) {
			bUnavailable = true;
			ReportError(TranslateT("Audio playback is not available on this system (Media Foundation is missing)."));
			return false;
		}
		bMFStarted = true;

		com_ptr<IMFMediaEngineClassFactory> factory;
		hr = CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.put()));
		if (FAILED(hr)) {
			ReportError(TranslateT("The audio player could not be created (HRESULT 0x%08X)."), (unsigned)hr);
			return false;
		}

		com_ptr<IMFAttributes> attr;
		if (FAILED(MFCreateAttributes(attr.put(), 1)))
			return false;

		if (notify == nullptr)
			notify = new EngineNotify();
		attr->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, notify);

		hr = factory->CreateInstance(MF_MEDIA_ENGINE_AUDIOONLY, attr.get(), engine.put());
		if (FAILED(hr)) {
			ReportError(TranslateT("The audio player could not be created (HRESULT 0x%08X)."), (unsigned)hr);
			return false;
		}
		return true;
	}
};

AudioPlayer& AudioPlayer::Get()
{
	static AudioPlayer player;
	if (player.m_impl == nullptr)
		player.m_impl = new Impl();
	return player;
}

bool AudioPlayer::Toggle(MEVENT hEvent, const wchar_t *pwszPath)
{
	if (!m_impl->EnsureEngine())
		return false;

	auto *engine = m_impl->engine.get();
	if (m_impl->hEvent == hEvent) {
		if (engine->IsPaused() || engine->IsEnded())
			engine->Play();
		else
			engine->Pause();
		return true;
	}

	if (!IsLocalFile(pwszPath)) {
		ReportError(TranslateT("The file does not exist (any more)."));
		return false;
	}

	engine->Pause();

	wchar_t wszUrl[2048];
	DWORD cchUrl = _countof(wszUrl);
	if (FAILED(UrlCreateFromPathW(pwszPath, wszUrl, &cchUrl, 0))) {
		ReportError(TranslateT("The audio file could not be played."));
		return false;
	}

	BSTR bstrUrl = SysAllocString(wszUrl);
	HRESULT hr = engine->SetSource(bstrUrl);
	SysFreeString(bstrUrl);
	if (FAILED(hr)) {
		ReportError(TranslateT("The audio file could not be played (HRESULT 0x%08X)."), (unsigned)hr);
		m_impl->hEvent = 0;
		return false;
	}

	m_impl->hEvent = hEvent;
	engine->Play();
	return true;
}

void AudioPlayer::Stop()
{
	if (m_impl && m_impl->engine)
		m_impl->engine->Pause();
	if (m_impl)
		m_impl->hEvent = 0;
}

void AudioPlayer::Seek(double fraction)
{
	double d = Duration();
	if (d > 0 && m_impl->engine)
		m_impl->engine->SetCurrentTime(std::max(0.0, std::min(1.0, fraction)) * d);
}

void AudioPlayer::Shutdown()
{
	if (m_impl == nullptr)
		return;

	if (m_impl->engine) {
		m_impl->engine->Shutdown();
		m_impl->engine.reset();
	}
	if (m_impl->notify) {
		m_impl->notify->Release();
		m_impl->notify = nullptr;
	}
	if (m_impl->bMFStarted) {
		MFShutdown();
		m_impl->bMFStarted = false;
	}
	m_impl->hEvent = 0;
}

MEVENT AudioPlayer::Current() const
{
	return m_impl ? m_impl->hEvent : 0;
}

bool AudioPlayer::IsPlaying() const
{
	return m_impl && m_impl->engine && m_impl->hEvent && !m_impl->engine->IsPaused() && !m_impl->engine->IsEnded();
}

double AudioPlayer::Position() const
{
	if (!m_impl || !m_impl->engine || !m_impl->hEvent)
		return 0;
	double t = m_impl->engine->GetCurrentTime();
	return (std::isfinite(t) && t > 0) ? t : 0;
}

double AudioPlayer::Duration() const
{
	if (!m_impl || !m_impl->engine || !m_impl->hEvent)
		return 0;
	double d = m_impl->engine->GetDuration();
	return (std::isfinite(d) && d > 0) ? d : 0;
}

void AudioPlayer::OnEngineEvent(DWORD dwEvent, LPARAM lParam)
{
	if (m_impl == nullptr || !m_impl->engine)
		return;

	switch (dwEvent) {
	case MF_MEDIA_ENGINE_EVENT_ENDED:
		m_impl->engine->Pause();
		m_impl->engine->SetCurrentTime(0);
		break;

	case MF_MEDIA_ENGINE_EVENT_ERROR:
		ReportError(TranslateT("The audio file could not be played (HRESULT 0x%08X)."), (unsigned)lParam);
		Stop();
		break;
	}
}
