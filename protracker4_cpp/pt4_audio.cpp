#include "pt4_audio.h"
#include "pt4_vst.h"
#include "pt4_xmixer.h"
#include <dsound.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <future>

static const double PI = 3.14159265358979323846;

// Minimal Steinberg ASIO COM interface (no external SDK required)
namespace {
    typedef long ASIOBool;
    typedef long ASIOError;
    enum { ASE_OK = 0, ASE_SUCCESS = 0x3f4847a0 };
    enum {
        kAsioInt16LSB = 16,
        kAsioInt24LSB = 17,
        kAsioInt32LSB = 18,
        kAsioFloat32LSB = 19,
        kAsioFloat64LSB = 20
    };
    struct PT4AsioBufferInfo {
        ASIOBool isInput;
        long channelNum;
        void* buffers[2];
    };
    struct PT4AsioChannelInfo {
        long channel;
        ASIOBool isInput;
        ASIOBool isActive;
        long channelGroup;
        long type;
        char name[32];
    };
    struct PT4AsioCallbacks {
        void (*bufferSwitch)(long doubleBufferIndex, ASIOBool directProcess);
        void (*sampleRateDidChange)(double sRate);
        long (*asioMessage)(long selector, long value, void* message, double* opt);
        void* (*bufferSwitchTimeInfo)(void* params, long doubleBufferIndex, ASIOBool directProcess);
    };
    struct IASIO : public IUnknown {
        virtual ASIOBool init(void* sysHandle) = 0;
        virtual void getDriverName(char* name) = 0;
        virtual long getDriverVersion() = 0;
        virtual void getErrorMessage(char* string) = 0;
        virtual ASIOError start() = 0;
        virtual ASIOError stop() = 0;
        virtual ASIOError getChannels(long* numInputChannels, long* numOutputChannels) = 0;
        virtual ASIOError getLatencies(long* inputLatency, long* outputLatency) = 0;
        virtual ASIOError getBufferSize(long* minSize, long* maxSize, long* preferredSize, long* granularity) = 0;
        virtual ASIOError canSampleRate(double sampleRate) = 0;
        virtual ASIOError getSampleRate(double* sampleRate) = 0;
        virtual ASIOError setSampleRate(double sampleRate) = 0;
        virtual ASIOError getClockSources(void* clocks, long* numSources) = 0;
        virtual ASIOError setClockSource(long reference) = 0;
        virtual ASIOError getSamplePosition(void* sPos, void* tStamp) = 0;
        virtual ASIOError getChannelInfo(PT4AsioChannelInfo* info) = 0;
        virtual ASIOError createBuffers(PT4AsioBufferInfo* bufferInfos, long numChannels, long bufferSize, PT4AsioCallbacks* callbacks) = 0;
        virtual ASIOError disposeBuffers() = 0;
        virtual ASIOError controlPanel() = 0;
        virtual ASIOError future(long selector, void* opt) = 0;
        virtual ASIOError outputReady() = 0;
    };

    struct AsioContext {
        IASIO* driver = nullptr;
        PT4AsioBufferInfo bufInfos[2] = {};
        long bufSize = 512;
        long sampleTypes[2] = { kAsioInt32LSB, kAsioInt32LSB };
        bool buffersCreated = false;
        bool started = false;
        std::vector<int16_t> tmpStereo;
        PT4AsioCallbacks callbacks = {};
    };

    static PT4Audio* g_asioOwner = nullptr;

    static void asioWriteChannel(void* dst, long type, const int16_t* stereo, size_t frames, int chOffset) {
        if (!dst) return;
        if (type == kAsioInt32LSB) {
            int32_t* p = (int32_t*)dst;
            for (size_t i = 0; i < frames; ++i) p[i] = ((int32_t)stereo[i * 2 + chOffset]) << 16;
        } else if (type == kAsioFloat32LSB) {
            float* p = (float*)dst;
            for (size_t i = 0; i < frames; ++i) p[i] = (float)stereo[i * 2 + chOffset] / 32768.0f;
        } else if (type == kAsioInt16LSB) {
            int16_t* p = (int16_t*)dst;
            for (size_t i = 0; i < frames; ++i) p[i] = stereo[i * 2 + chOffset];
        } else if (type == kAsioInt24LSB) {
            uint8_t* p = (uint8_t*)dst;
            for (size_t i = 0; i < frames; ++i) {
                int32_t v = ((int32_t)stereo[i * 2 + chOffset]) << 8;
                p[i * 3 + 0] = (uint8_t)(v & 0xff);
                p[i * 3 + 1] = (uint8_t)((v >> 8) & 0xff);
                p[i * 3 + 2] = (uint8_t)((v >> 16) & 0xff);
            }
        } else if (type == kAsioFloat64LSB) {
            double* p = (double*)dst;
            for (size_t i = 0; i < frames; ++i) p[i] = (double)stereo[i * 2 + chOffset] / 32768.0;
        }
    }

    static void asioSampleRateDidChange(double /*sRate*/) {}
    static long asioMessageCb(long selector, long value, void* /*message*/, double* /*opt*/) {
        // kAsioSelectorSupported = 1, kAsioEngineVersion = 2, kAsioSupportsTimeInfo = 7
        if (selector == 1) return (value == 2 || value == 7) ? 1 : 0;
        if (selector == 2) return 2;
        return 0;
    }
}

PT4Audio::PT4Audio()
    : m_hWaveOut(NULL)
    , m_song(nullptr)
    , m_playing(false)
    , m_shuttingDown(false)
    , m_curOrder(0)
    , m_curRow(0)
    , m_elapsedSeconds(0)
    , m_samplesPlayed(0)
    , m_masterVolume(64)
    , m_scopeWritePos(0)
    , m_previewLength(0)
    , m_previewLoopStart(0)
    , m_previewLoopLength(0)
    , m_previewFracPos(0.0f)
    , m_previewStep(1.0f)
    , m_previewVolume(64)
    , m_previewActive(false)
{
    for (int i = 0; i < PT4_AUDIO_NUM_BUFFERS; ++i) {
        m_buffers[i] = nullptr;
        std::memset(&m_headers[i], 0, sizeof(WAVEHDR));
    }
    for (int c = 0; c < PT4_MAX_CHANNELS; ++c) {
        m_muted[c] = false;
        m_vuPeaks[c] = 0.0f;
        m_chanLevels[c] = 0.0f;
        std::memset(m_scopeBuffers[c], 0, sizeof(m_scopeBuffers[c]));
    }
    std::memset(m_stereoScopeL, 0, sizeof(m_stereoScopeL));
    std::memset(m_stereoScopeR, 0, sizeof(m_stereoScopeR));
    for (int b = 0; b < PT4_SPECTRUM_BANDS; ++b) {
        m_spectrumBands[b] = 0.0f;
        m_spectrumPeaks[b] = 0.0f;
        m_spectrumHold[b] = 0;
    }
    m_specAgc = 0.18f;
}

PT4Audio::~PT4Audio() {
    shutdown();
}

bool PT4Audio::init() {
    m_shuttingDown.store(false);
    m_threadStop.store(false);
    m_lastError.clear();
    switch (m_backend) {
        case PT4AudioBackend::DirectSound: return initDirectSound();
        case PT4AudioBackend::Wasapi:      return initWasapi();
        case PT4AudioBackend::Asio:        return initAsio();
        case PT4AudioBackend::WaveOut:
        default:                           return initWaveOut();
    }
}

bool PT4Audio::initWaveOut() {
    WAVEFORMATEX wfx;
    std::memset(&wfx, 0, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 2; // Stereo
    wfx.nSamplesPerSec = PT4_AUDIO_SAMPLE_RATE;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = (wfx.nChannels * wfx.wBitsPerSample) / 8;
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;

    MMRESULT res = waveOutOpen(
        &m_hWaveOut,
        WAVE_MAPPER,
        &wfx,
        (DWORD_PTR)waveOutProc,
        (DWORD_PTR)this,
        CALLBACK_FUNCTION
    );

    if (res != MMSYSERR_NOERROR) {
        m_lastError = "WAVEOUT OPEN FAILED";
        return false;
    }

    size_t bufferBytes = PT4_AUDIO_BUFFER_FRAMES * wfx.nBlockAlign;
    for (int i = 0; i < PT4_AUDIO_NUM_BUFFERS; ++i) {
        m_buffers[i] = new int16_t[PT4_AUDIO_BUFFER_FRAMES * 2];
        std::memset(m_buffers[i], 0, bufferBytes);

        m_headers[i].lpData = (LPSTR)m_buffers[i];
        m_headers[i].dwBufferLength = (DWORD)bufferBytes;
        m_headers[i].dwFlags = 0;
        waveOutPrepareHeader(m_hWaveOut, &m_headers[i], sizeof(WAVEHDR));
    }

    for (int i = 0; i < PT4_AUDIO_NUM_BUFFERS; ++i) {
        waveOutWrite(m_hWaveOut, &m_headers[i], sizeof(WAVEHDR));
    }

    return true;
}

void PT4Audio::shutdownWaveOut() {
    if (m_hWaveOut) {
        HWAVEOUT hwo = m_hWaveOut;
        m_hWaveOut = NULL;
        waveOutReset(hwo);
        for (int i = 0; i < PT4_AUDIO_NUM_BUFFERS; ++i) {
            if (m_buffers[i]) {
                waveOutUnprepareHeader(hwo, &m_headers[i], sizeof(WAVEHDR));
                delete[] m_buffers[i];
                m_buffers[i] = nullptr;
            }
        }
        waveOutClose(hwo);
    }
}

bool PT4Audio::initDirectSound() {
    std::promise<bool> ready;
    std::future<bool> fut = ready.get_future();
    m_audioThread = std::thread([this, &ready]() {
        typedef HRESULT(WINAPI* FnDirectSoundCreate8)(LPCGUID, LPDIRECTSOUND8*, LPUNKNOWN);
        HMODULE hDs = LoadLibraryA("dsound.dll");
        FnDirectSoundCreate8 pCreate8 = hDs ? (FnDirectSoundCreate8)GetProcAddress(hDs, "DirectSoundCreate8") : nullptr;
        if (!pCreate8) {
            m_lastError = "DSOUND.DLL NOT FOUND";
            if (hDs) FreeLibrary(hDs);
            ready.set_value(false);
            return;
        }
        IDirectSound8* ds = nullptr;
        if (FAILED(pCreate8(nullptr, &ds, nullptr)) || !ds) {
            m_lastError = "DIRECTSOUND CREATE FAILED";
            FreeLibrary(hDs);
            ready.set_value(false);
            return;
        }
        HWND hwnd = GetActiveWindow();
        if (!hwnd) hwnd = GetDesktopWindow();
        if (FAILED(ds->SetCooperativeLevel(hwnd, DSSCL_PRIORITY))) {
            ds->Release();
            FreeLibrary(hDs);
            m_lastError = "DIRECTSOUND COOP FAILED";
            ready.set_value(false);
            return;
        }

        WAVEFORMATEX wfx = {};
        wfx.wFormatTag = WAVE_FORMAT_PCM;
        wfx.nChannels = 2;
        wfx.nSamplesPerSec = PT4_AUDIO_SAMPLE_RATE;
        wfx.wBitsPerSample = 16;
        wfx.nBlockAlign = 4;
        wfx.nAvgBytesPerSec = PT4_AUDIO_SAMPLE_RATE * 4;

        const DWORD bufFrames = 4096;
        const DWORD bufBytes = bufFrames * 4;
        const DWORD chunkFrames = 512;
        const DWORD chunkBytes = chunkFrames * 4;

        DSBUFFERDESC dsbd = {};
        dsbd.dwSize = sizeof(DSBUFFERDESC);
        dsbd.dwFlags = DSBCAPS_GLOBALFOCUS | DSBCAPS_GETCURRENTPOSITION2;
        dsbd.dwBufferBytes = bufBytes;
        dsbd.lpwfxFormat = &wfx;

        IDirectSoundBuffer* buf = nullptr;
        if (FAILED(ds->CreateSoundBuffer(&dsbd, &buf, nullptr)) || !buf) {
            ds->Release();
            FreeLibrary(hDs);
            m_lastError = "DIRECTSOUND BUFFER FAILED";
            ready.set_value(false);
            return;
        }

        void* p1 = nullptr; DWORD s1 = 0; void* p2 = nullptr; DWORD s2 = 0;
        if (SUCCEEDED(buf->Lock(0, bufBytes, &p1, &s1, &p2, &s2, 0))) {
            if (p1) std::memset(p1, 0, s1);
            if (p2) std::memset(p2, 0, s2);
            buf->Unlock(p1, s1, p2, s2);
        }
        buf->Play(0, 0, DSBPLAY_LOOPING);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        ready.set_value(true);

        DWORD writeCursor = 0;
        std::vector<int16_t> tmp(chunkFrames * 2);
        while (!m_threadStop.load()) {
            DWORD playPos = 0, safeWrite = 0;
            if (SUCCEEDED(buf->GetCurrentPosition(&playPos, &safeWrite))) {
                DWORD avail = (playPos >= writeCursor) ? (playPos - writeCursor) : (bufBytes - writeCursor + playPos);
                while (avail >= chunkBytes && !m_threadStop.load()) {
                    renderAudioFrames(tmp.data(), chunkFrames);
                    if (SUCCEEDED(buf->Lock(writeCursor, chunkBytes, &p1, &s1, &p2, &s2, 0))) {
                        if (p1 && s1 > 0) std::memcpy(p1, tmp.data(), s1);
                        if (p2 && s2 > 0) std::memcpy(p2, (const uint8_t*)tmp.data() + s1, s2);
                        buf->Unlock(p1, s1, p2, s2);
                    }
                    writeCursor = (writeCursor + chunkBytes) % bufBytes;
                    avail -= chunkBytes;
                }
            }
            Sleep(4);
        }

        buf->Stop();
        buf->Release();
        ds->Release();
        FreeLibrary(hDs);
    });
    if (!fut.get()) {
        if (m_audioThread.joinable()) m_audioThread.join();
        return false;
    }
    return true;
}

bool PT4Audio::initWasapi() {
    std::promise<bool> ready;
    std::future<bool> fut = ready.get_future();
    m_audioThread = std::thread([this, &ready]() {
        HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IMMDeviceEnumerator* enumerator = nullptr;
        IMMDevice* device = nullptr;
        IAudioClient* client = nullptr;
        IAudioRenderClient* render = nullptr;
        HANDLE hEvt = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        auto fail = [&](const char* msg) {
            m_lastError = msg;
            if (render) render->Release();
            if (client) client->Release();
            if (device) device->Release();
            if (enumerator) enumerator->Release();
            if (hEvt) CloseHandle(hEvt);
            if (SUCCEEDED(hrCom)) CoUninitialize();
            ready.set_value(false);
        };

        if (!hEvt || FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&enumerator))) {
            fail("WASAPI ENUMERATOR FAILED"); return;
        }
        if (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device))) {
            fail("WASAPI NO OUTPUT DEVICE"); return;
        }
        if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&client))) {
            fail("WASAPI ACTIVATE FAILED"); return;
        }

        WAVEFORMATEX wfx = {};
        wfx.wFormatTag = WAVE_FORMAT_PCM;
        wfx.nChannels = 2;
        wfx.nSamplesPerSec = PT4_AUDIO_SAMPLE_RATE;
        wfx.wBitsPerSample = 16;
        wfx.nBlockAlign = 4;
        wfx.nAvgBytesPerSec = PT4_AUDIO_SAMPLE_RATE * 4;

        const REFERENCE_TIME hnsBuf = 200000; // 20 ms
        DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, hnsBuf, 0, &wfx, nullptr))) {
            if (FAILED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, hnsBuf, 0, &wfx, nullptr))) {
                fail("WASAPI INIT FAILED"); return;
            }
        }
        if (FAILED(client->SetEventHandle(hEvt))) { fail("WASAPI EVENT FAILED"); return; }
        UINT32 bufFrames = 0;
        if (FAILED(client->GetBufferSize(&bufFrames)) || bufFrames == 0) { fail("WASAPI BUFSIZE FAILED"); return; }
        if (FAILED(client->GetService(__uuidof(IAudioRenderClient), (void**)&render))) { fail("WASAPI SERVICE FAILED"); return; }

        BYTE* pData = nullptr;
        if (SUCCEEDED(render->GetBuffer(bufFrames, &pData))) {
            std::memset(pData, 0, bufFrames * 4);
            render->ReleaseBuffer(bufFrames, 0);
        }
        if (FAILED(client->Start())) { fail("WASAPI START FAILED"); return; }

        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        ready.set_value(true);

        while (!m_threadStop.load()) {
            WaitForSingleObject(hEvt, 50);
            if (m_threadStop.load()) break;
            UINT32 pad = 0;
            if (SUCCEEDED(client->GetCurrentPadding(&pad)) && bufFrames > pad) {
                UINT32 toWrite = bufFrames - pad;
                if (SUCCEEDED(render->GetBuffer(toWrite, &pData)) && pData) {
                    renderAudioFrames((int16_t*)pData, toWrite);
                    render->ReleaseBuffer(toWrite, 0);
                }
            }
        }

        client->Stop();
        render->Release();
        client->Release();
        device->Release();
        enumerator->Release();
        CloseHandle(hEvt);
        if (SUCCEEDED(hrCom)) CoUninitialize();
    });
    if (!fut.get()) {
        if (m_audioThread.joinable()) m_audioThread.join();
        return false;
    }
    return true;
}

std::vector<std::string> PT4Audio::listAsioDrivers() {
    std::vector<std::string> out;
    HKEY hAsio = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\ASIO", 0, KEY_READ, &hAsio) != ERROR_SUCCESS)
        return out;
    char name[256];
    for (DWORD i = 0;; ++i) {
        DWORD len = sizeof(name);
        if (RegEnumKeyExA(hAsio, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        out.emplace_back(name);
    }
    RegCloseKey(hAsio);
    std::sort(out.begin(), out.end());
    return out;
}

static void pt4AsioBufferSwitchImpl(long index, PT4Audio* audio, AsioContext* ctx) {
    if (!audio || !ctx || ctx->bufSize <= 0) return;
    size_t frames = (size_t)ctx->bufSize;
    if (ctx->tmpStereo.size() < frames * 2) ctx->tmpStereo.resize(frames * 2);
    audio->renderAudioFrames(ctx->tmpStereo.data(), frames);
    asioWriteChannel(ctx->bufInfos[0].buffers[index], ctx->sampleTypes[0], ctx->tmpStereo.data(), frames, 0);
    asioWriteChannel(ctx->bufInfos[1].buffers[index], ctx->sampleTypes[1], ctx->tmpStereo.data(), frames, 1);
    if (ctx->driver) ctx->driver->outputReady();
}

bool PT4Audio::initAsio() {
    if (m_asioDriverName.empty()) {
        auto drivers = listAsioDrivers();
        if (drivers.empty()) { m_lastError = "NO ASIO DRIVERS FOUND"; return false; }
        m_asioDriverName = drivers[0];
    }

    std::string subKey = "SOFTWARE\\ASIO\\" + m_asioDriverName;
    HKEY hDrv = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, subKey.c_str(), 0, KEY_READ, &hDrv) != ERROR_SUCCESS) {
        m_lastError = "ASIO REGISTRY KEY NOT FOUND";
        return false;
    }
    char clsidStr[128] = {};
    DWORD clsidLen = sizeof(clsidStr);
    LONG rq = RegQueryValueExA(hDrv, "CLSID", nullptr, nullptr, (LPBYTE)clsidStr, &clsidLen);
    RegCloseKey(hDrv);
    if (rq != ERROR_SUCCESS) { m_lastError = "ASIO CLSID MISSING"; return false; }

    wchar_t wClsid[128] = {};
    MultiByteToWideChar(CP_ACP, 0, clsidStr, -1, wClsid, 128);
    CLSID clsid = {};
    if (FAILED(CLSIDFromString(wClsid, &clsid))) { m_lastError = "ASIO INVALID CLSID"; return false; }

    AsioContext* ctx = new AsioContext();
    IASIO* drv = nullptr;
    if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, clsid, (void**)&drv)) || !drv) {
        delete ctx;
        m_lastError = "ASIO DRIVER LOAD FAILED (64-BIT?)";
        return false;
    }
    ctx->driver = drv;

    HWND hwnd = GetActiveWindow();
    if (!hwnd) hwnd = GetDesktopWindow();
    if (!drv->init((void*)hwnd)) {
        char errBuf[256] = {};
        drv->getErrorMessage(errBuf);
        drv->Release();
        delete ctx;
        m_lastError = errBuf[0] ? std::string("ASIO: ") + errBuf : "ASIO INIT FAILED";
        return false;
    }

    long inCh = 0, outCh = 0;
    drv->getChannels(&inCh, &outCh);
    if (outCh < 2) {
        drv->Release();
        delete ctx;
        m_lastError = "ASIO NEEDS >= 2 OUTPUT CHANNELS";
        return false;
    }

    if (drv->canSampleRate(48000.0) == ASE_OK) drv->setSampleRate(48000.0);

    long minSz = 0, maxSz = 0, prefSz = 512, gran = 0;
    drv->getBufferSize(&minSz, &maxSz, &prefSz, &gran);
    if (prefSz <= 0) prefSz = 512;
    if (minSz > 0 && prefSz < minSz) prefSz = minSz;
    if (maxSz > 0 && prefSz > maxSz) prefSz = maxSz;
    ctx->bufSize = prefSz;
    ctx->tmpStereo.resize((size_t)prefSz * 2);

    for (int ch = 0; ch < 2; ++ch) {
        PT4AsioChannelInfo ci = {};
        ci.channel = ch;
        ci.isInput = 0;
        if (drv->getChannelInfo(&ci) == ASE_OK) ctx->sampleTypes[ch] = ci.type;
        ctx->bufInfos[ch].isInput = 0;
        ctx->bufInfos[ch].channelNum = ch;
    }

    g_asioOwner = this;
    m_asioCtx = ctx;
    ctx->callbacks.bufferSwitch = [](long index, ASIOBool /*direct*/) {
        if (g_asioOwner && g_asioOwner->m_asioCtx && !g_asioOwner->m_shuttingDown.load()) {
            pt4AsioBufferSwitchImpl(index, g_asioOwner, (AsioContext*)g_asioOwner->m_asioCtx);
        }
    };
    ctx->callbacks.sampleRateDidChange = asioSampleRateDidChange;
    ctx->callbacks.asioMessage = asioMessageCb;
    ctx->callbacks.bufferSwitchTimeInfo = [](void* /*p*/, long index, ASIOBool /*d*/) -> void* {
        if (g_asioOwner && g_asioOwner->m_asioCtx && !g_asioOwner->m_shuttingDown.load()) {
            pt4AsioBufferSwitchImpl(index, g_asioOwner, (AsioContext*)g_asioOwner->m_asioCtx);
        }
        return nullptr;
    };

    if (drv->createBuffers(ctx->bufInfos, 2, prefSz, &ctx->callbacks) != ASE_OK) {
        m_asioCtx = nullptr;
        g_asioOwner = nullptr;
        drv->Release();
        delete ctx;
        m_lastError = "ASIO CREATE BUFFERS FAILED";
        return false;
    }
    ctx->buffersCreated = true;

    if (drv->start() != ASE_OK) {
        shutdownAsio();
        m_lastError = "ASIO START FAILED";
        return false;
    }
    ctx->started = true;
    return true;
}

void PT4Audio::shutdownAsio() {
    AsioContext* ctx = (AsioContext*)m_asioCtx;
    m_asioCtx = nullptr;
    if (g_asioOwner == this) g_asioOwner = nullptr;
    if (!ctx) return;
    if (ctx->driver) {
        if (ctx->started) ctx->driver->stop();
        if (ctx->buffersCreated) ctx->driver->disposeBuffers();
        ctx->driver->Release();
    }
    delete ctx;
}

void PT4Audio::shutdown() {
    m_shuttingDown.store(true);
    m_playing.store(false);
    m_threadStop.store(true);

    if (m_audioThread.joinable()) {
        m_audioThread.join();
    }
    shutdownWaveOut();
    shutdownAsio();
}

bool PT4Audio::switchBackend(PT4AudioBackend backend, const std::string& asioDriver) {
    bool wasPlaying = m_playing.load();
    PT4AudioBackend prevBackend = m_backend;
    std::string prevAsio = m_asioDriverName;

    shutdown();
    m_backend = backend;
    m_asioDriverName = asioDriver;

    if (!init()) {
        std::string err = m_lastError;
        shutdown();
        m_backend = prevBackend;
        m_asioDriverName = prevAsio;
        if (!init()) {
            m_backend = PT4AudioBackend::WaveOut;
            m_asioDriverName.clear();
            init();
        }
        m_lastError = err;
        m_playing.store(wasPlaying);
        return false;
    }
    m_playing.store(wasPlaying);
    return true;
}

std::string PT4Audio::getBackendDisplayName() const {
    switch (m_backend) {
        case PT4AudioBackend::DirectSound: return "DIRECTSOUND DX";
        case PT4AudioBackend::Wasapi:      return "WASAPI AUDIO";
        case PT4AudioBackend::Asio:        return m_asioDriverName.empty() ? "ASIO AUDIO" : ("ASIO: " + m_asioDriverName);
        case PT4AudioBackend::WaveOut:
        default:                           return "WIN32 WAVEOUT";
    }
}

std::string PT4Audio::getBackendShortName() const {
    switch (m_backend) {
        case PT4AudioBackend::DirectSound: return "DIRECTX";
        case PT4AudioBackend::Wasapi:      return "WASAPI";
        case PT4AudioBackend::Asio:        return "ASIO";
        case PT4AudioBackend::WaveOut:
        default:                           return "WAVEOUT";
    }
}

void PT4Audio::setSong(pt4_song* song) { setSongAt(song, -1, 0, 6, 125); }

// order < 0: restart at the beginning (bit exact seek), else jump to order/row (live edit rebuilds)
void PT4Audio::setSongAt(pt4_song* song, int order, int row, int speed, int tempo, bool keepOrderHistory) {
    m_softStopping.store(false);
    m_softStopGain = 1.0f;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_song = song;
    m_extMixer.reset();
    m_samplesPlayed = 0;
    m_elapsedSeconds.store(0);
    m_songFinished.store(false);
    if (m_song) {
        pt4_set_freeze_seq(m_song, 0);
        pt4_set_rate(m_song, PT4_AUDIO_SAMPLE_RATE);
        pt4_set_option(m_song, PT4_OPT_MASTER_VOL, 64); // master volume is applied to the final mix (fillBuffer)
        for (int c = 0; c < PT4_MAX_CHANNELS; ++c) if (m_muted[c]) pt4_mute(m_song, c, 1);
        pt4_set_option(m_song, PT4_OPT_STEREO, m_stereoQuarters);
        pt4_set_loop(m_song, m_songLoop.load() ? 1 : 0);
        pt4_set_option(m_song, PT4_OPT_VBL, m_vblTiming.load() ? 1 : 0);
        if (tempo >= 32 && tempo <= 255) pt4_set_option(m_song, PT4_OPT_TEMPO, tempo); // start tempo of a restart
        if (order < 0) pt4_seek_ms(m_song, 0);
        else pt4_jump(m_song, order, row, speed, tempo);
        int ord = 0, row = 0;
        pt4_position(m_song, &ord, &row);
        m_curOrder.store(ord);
        m_curRow.store(row);
        int sp = 6, tp = 125;
        pt4_get_timing(m_song, &sp, &tp);
        m_curSpeed.store(sp);
        m_curTempo.store(tp);
        if (keepOrderHistory) { m_orderSeen[ord & 255] = 1; m_lastOrder = ord; }
        else resetOrderHistory(ord);
    } else if (!keepOrderHistory) {
        resetOrderHistory(-1);
    }
}

void PT4Audio::setExtMixer(std::shared_ptr<pt4x::Mixer> mixer) {
    m_softStopping.store(false);
    m_softStopGain = 1.0f;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_extMixer = std::move(mixer);
    if (m_extMixer) {
        m_song = nullptr;
        for (int c = 0; c < PT4_MAX_CHANNELS; ++c) {
            if (m_extMixer->isChannelMuted(c) != m_muted[c]) m_extMixer->toggleMuteChannel(c);
        }
        m_extMixer->setSongLoop(m_songLoop.load());
        m_curOrder.store(m_extMixer->orderIndex());
        m_curRow.store(m_extMixer->row());
        m_curSpeed.store(m_extMixer->speed());
        m_curTempo.store(m_extMixer->bpm());
    }
    m_samplesPlayed = 0;
    m_elapsedSeconds.store(0);
    m_songFinished.store(false);
}

void PT4Audio::setSongLoop(bool loop) {
    m_songLoop.store(loop);
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_song) pt4_set_loop(m_song, loop ? 1 : 0);
    if (m_extMixer) m_extMixer->setSongLoop(loop);
}

void PT4Audio::play() {
    m_softStopping.store(false);
    m_softStopGain = 1.0f;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_song) pt4_set_freeze_seq(m_song, 0);
        if (m_extMixer && !m_extMixer->playing()) {
            m_extMixer->playSong(m_curOrder.load(), m_curRow.load());
        }
    }
    m_songFinished.store(false);
    m_playing.store(true);
}

void PT4Audio::pause() {
    m_playing.store(false);
}

void PT4Audio::softStop() {
    if (!m_playing.load()) {
        stop();
        return;
    }
    m_playing.store(false);
    stopPreview();
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_song) pt4_set_freeze_seq(m_song, 1);
    }
    m_softStopGain = 1.0f;
    m_softStopping.store(true);
}

void PT4Audio::setLiveTiming(int speed, int tempo) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_extMixer) {
        if (speed > 0) m_extMixer->setSpeed(speed);
        if (tempo > 0) m_extMixer->setBpm(tempo);
        m_curSpeed.store(m_extMixer->speed());
        m_curTempo.store(m_extMixer->bpm());
    } else if (m_song) {
        pt4_set_timing(m_song, speed, tempo);
        int sp = 6, tp = 125;
        pt4_get_timing(m_song, &sp, &tp);
        m_curSpeed.store(sp);
        m_curTempo.store(tp);
    }
}

void PT4Audio::setVblTiming(bool vbl) {
    m_vblTiming.store(vbl);
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_song) {
        pt4_set_option(m_song, PT4_OPT_VBL, vbl ? 1 : 0);
        int sp = 6, tp = 125;
        pt4_get_timing(m_song, &sp, &tp);
        m_curSpeed.store(sp);
        m_curTempo.store(tp);
    }
}

void PT4Audio::jumpTo(int order, int row, int speed, int tempo) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_extMixer) {
        m_extMixer->playSong(order, row);
        m_curOrder.store(order);
        m_curRow.store(row);
    } else if (m_song) {
        pt4_jump(m_song, order, row, speed, tempo);
        int ord = 0, r = 0;
        pt4_position(m_song, &ord, &r);
        m_curOrder.store(ord);
        m_curRow.store(r);
        resetOrderHistory(ord);
    }
}

void PT4Audio::stop() {
    m_softStopping.store(false);
    m_softStopGain = 1.0f;
    m_playing.store(false);
    stopPreview();
    m_samplesPlayed = 0;
    m_elapsedSeconds.store(0);
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_extMixer) {
        m_extMixer->stop();
        m_curOrder.store(0);
        m_curRow.store(0);
    } else if (m_song) {
        pt4_set_freeze_seq(m_song, 0);
        pt4_seek_ms(m_song, 0);
        int ord = 0, row = 0;
        pt4_position(m_song, &ord, &row);
        m_curOrder.store(ord);
        m_curRow.store(row);
        resetOrderHistory(ord);
    }
    for (int b = 0; b < PT4_SPECTRUM_BANDS; ++b) {
        m_spectrumBands[b] = 0.0f;
        m_spectrumPeaks[b] = 0.0f;
    }
    for (int c = 0; c < PT4_MAX_CHANNELS; ++c) {
        m_vuPeaks[c] = 0.0f;
        m_chanLevels[c] = 0.0f;
    }
}

void PT4Audio::stepOffline(int numBuffers) {
    int16_t tmpBuf[PT4_AUDIO_BUFFER_FRAMES * 2];
    WAVEHDR dummyHdr;
    std::memset(&dummyHdr, 0, sizeof(dummyHdr));
    dummyHdr.lpData = (LPSTR)tmpBuf;
    dummyHdr.dwBufferLength = sizeof(tmpBuf);
    for (int i = 0; i < numBuffers; ++i) {
        fillBuffer(&dummyHdr);
    }
}

void PT4Audio::previewSample(const int8_t* pcm, size_t length, int loopStart, int loopLength, float freq, int volume) {
    if (!pcm || length == 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_previewPcm.assign(pcm, pcm + length);
    m_previewLength = length;
    m_previewLoopStart = loopStart;
    m_previewLoopLength = loopLength;
    m_previewFracPos = 0.0f;
    m_previewStep = freq / (float)PT4_AUDIO_SAMPLE_RATE;
    m_previewVolume = std::max(0, std::min(64, volume));
    m_previewActive.store(true);
}

void PT4Audio::stopPreview() {
    m_previewActive.store(false);
}

void PT4Audio::setMasterVolume(int volume) {
    m_masterVolume = std::max(0, std::min(64, volume)); // applied to the final mix (song + SF2/synth/VSTi + preview)
}

void PT4Audio::setStereoQuarters(int q) {
    m_stereoQuarters = std::max(0, std::min(4, q));
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_song) pt4_set_option(m_song, PT4_OPT_STEREO, m_stereoQuarters);
}

void PT4Audio::updateEqCoeffs(int band) {
    static const float freqs[10] = { 60.0f, 170.0f, 310.0f, 600.0f, 1000.0f, 3000.0f, 6000.0f, 12000.0f, 14000.0f, 16000.0f };
    if (band < 0 || band >= EQ_BANDS) return;
    float A = std::pow(10.0f, m_eqDb[band] / 40.0f);
    float w0 = 2.0f * 3.14159265f * freqs[band] / (float)PT4_AUDIO_SAMPLE_RATE;
    float sn = std::sin(w0), cs = std::cos(w0);
    float alpha = sn / (2.0f * 1.4f);
    float b0 = 1.0f + alpha * A;
    float b1 = -2.0f * cs;
    float b2 = 1.0f - alpha * A;
    float a0 = 1.0f + alpha / A;
    float a1 = -2.0f * cs;
    float a2 = 1.0f - alpha / A;
    m_eq[band].b0 = b0 / a0;
    m_eq[band].b1 = b1 / a0;
    m_eq[band].b2 = b2 / a0;
    m_eq[band].a1 = a1 / a0;
    m_eq[band].a2 = a2 / a0;
}

void PT4Audio::setEqEnabled(bool en) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_eqEnabled = en;
    for (int b = 0; b < EQ_BANDS; ++b) updateEqCoeffs(b);
}

void PT4Audio::setEqBand(int band, float db) {
    if (band < 0 || band >= EQ_BANDS) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    m_eqDb[band] = std::clamp(db, -12.0f, 12.0f);
    updateEqCoeffs(band);
}

void PT4Audio::setEqPreamp(float db) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_eqPreampDb = std::clamp(db, -12.0f, 12.0f);
}

void PT4Audio::resetEq() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_eqPreampDb = 0.0f;
    for (int b = 0; b < EQ_BANDS; ++b) {
        m_eqDb[b] = 0.0f;
        m_eq[b] = EqBiquad();
        updateEqCoeffs(b);
    }
}

void PT4Audio::muteChannel(int chan, bool mute) {
    if (chan >= 0 && chan < PT4_MAX_CHANNELS) {
        m_muted[chan] = mute;
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_song) {
            pt4_mute(m_song, chan, mute ? 1 : 0);
        }
        if (m_extMixer && m_extMixer->isChannelMuted(chan) != mute) {
            m_extMixer->toggleMuteChannel(chan);
        }
    }
}

bool PT4Audio::isChannelMuted(int chan) const {
    if (chan >= 0 && chan < PT4_MAX_CHANNELS) {
        return m_muted[chan];
    }
    return false;
}

void PT4Audio::getScopeData(int chan, int16_t* dest, int count) {
    if (chan < 0 || chan >= PT4_MAX_CHANNELS || !dest || count <= 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    int n = std::min(count, PT4_SCOPE_BUFFER_SIZE);
    int start = PT4_SCOPE_BUFFER_SIZE - n;
    for (int i = 0; i < n; ++i) {
        dest[i] = m_scopeBuffers[chan][start + i];
    }
}

void PT4Audio::getStereoScopeData(int16_t* left, int16_t* right, int count) {
    if (!left || !right || count <= 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    int readPos = (m_scopeWritePos - count + PT4_SCOPE_BUFFER_SIZE) % PT4_SCOPE_BUFFER_SIZE;
    for (int i = 0; i < count; ++i) {
        int idx = (readPos + i) % PT4_SCOPE_BUFFER_SIZE;
        left[i] = m_stereoScopeL[idx];
        right[i] = m_stereoScopeR[idx];
    }
}

float PT4Audio::getVUPeak(int chan) {
    if (chan < 0 || chan >= PT4_MAX_CHANNELS) return 0.0f;
    std::lock_guard<std::mutex> lock(m_mutex);
    float val = m_vuPeaks[chan];
    m_vuPeaks[chan] *= 0.88f; // Decay over time
    return val;
}

float PT4Audio::getChannelLevel(int chan) const {
    if (chan < 0 || chan >= PT4_MAX_CHANNELS) return 0.0f;
    return m_chanLevels[chan];
}

void PT4Audio::getSpectrumData(float* bands, float* peaks, int count) {
    if (!bands || !peaks || count <= 0) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    int n = std::min(count, PT4_SPECTRUM_BANDS);
    for (int i = 0; i < n; ++i) {
        bands[i] = m_spectrumBands[i];
        peaks[i] = m_spectrumPeaks[i];

        // Smooth decay for visualizer frames
        m_spectrumBands[i] *= 0.86f;
        if (m_spectrumHold[i] > 0) {
            m_spectrumHold[i]--;
        } else {
            m_spectrumPeaks[i] = std::max(0.0f, m_spectrumPeaks[i] - 0.035f);
        }
    }
}

void CALLBACK PT4Audio::waveOutProc(HWAVEOUT hwo, UINT uMsg, DWORD_PTR dwInstance, DWORD_PTR dwParam1, DWORD_PTR dwParam2) {
    (void)dwParam2;
    if (uMsg == WOM_DONE) {
        PT4Audio* audio = (PT4Audio*)dwInstance;
        if (!audio || audio->m_shuttingDown.load()) return;
        WAVEHDR* hdr = (WAVEHDR*)dwParam1;
        audio->fillBuffer(hdr);
        if (!audio->m_shuttingDown.load()) {
            waveOutWrite(hwo, hdr, sizeof(WAVEHDR));
        }
    }
}

void PT4Audio::fillBuffer(WAVEHDR* hdr) {
    renderAudioFrames((int16_t*)hdr->lpData, PT4_AUDIO_BUFFER_FRAMES);
}

void PT4Audio::renderAudioFrames(int16_t* out, size_t frames) {
    if (!out || frames == 0) return;

    bool softStopping = m_softStopping.load();
    bool softStopJustEnded = false;
    bool songActive = (m_playing.load() || softStopping) && (m_song != nullptr || m_extMixer != nullptr);

    if (songActive) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_extMixer) {
            m_extMixer->render(out, (int)frames, PT4_AUDIO_SAMPLE_RATE);
            if (softStopping) {
                const float decay = 0.999945f;
                for (size_t f = 0; f < frames; ++f) {
                    out[f * 2] = (int16_t)std::lrintf((float)out[f * 2] * m_softStopGain);
                    out[f * 2 + 1] = (int16_t)std::lrintf((float)out[f * 2 + 1] * m_softStopGain);
                    m_softStopGain *= decay;
                }
                if (m_softStopGain < 0.002f) {
                    softStopJustEnded = true;
                    m_softStopping.store(false);
                    m_softStopGain = 1.0f;
                    m_extMixer->stop();
                    std::memset(out, 0, frames * 2 * sizeof(int16_t));
                    std::memset(m_scopeBuffers, 0, sizeof(m_scopeBuffers));
                    std::memset(m_stereoScopeL, 0, sizeof(m_stereoScopeL));
                    std::memset(m_stereoScopeR, 0, sizeof(m_stereoScopeR));
                    for (int c = 0; c < PT4_MAX_CHANNELS; ++c) { m_chanLevels[c] = 0.0f; m_vuPeaks[c] = 0.0f; }
                    for (int b = 0; b < PT4_SPECTRUM_BANDS; ++b) { m_spectrumBands[b] = 0.0f; m_spectrumPeaks[b] = 0.0f; }
                }
            } else {
                m_samplesPlayed += frames;
                m_elapsedSeconds.store((uint32_t)(m_samplesPlayed / PT4_AUDIO_SAMPLE_RATE));
                m_curOrder.store(m_extMixer->orderIndex());
                m_curRow.store(m_extMixer->row());
                m_curSpeed.store(m_extMixer->speed());
                m_curTempo.store(m_extMixer->bpm());
                if (!m_extMixer->playing() && m_extMixer->songEnded()) {
                    m_playing.store(false);
                    m_songFinished.store(true);
                }
            }
            if (!softStopJustEnded) {
                float lvls[PT4_MAX_CHANNELS] = {};
                m_extMixer->meters(lvls, PT4_MAX_CHANNELS);
                for (int c = 0; c < PT4_MAX_CHANNELS; ++c) {
                    float target = m_muted[c] ? 0.0f : std::min(1.0f, std::pow(std::max(0.0f, lvls[c]), 0.60f) * 1.15f);
                    if (softStopping) target *= m_softStopGain;
                    if (target >= m_chanLevels[c]) m_chanLevels[c] = target;
                    else { m_chanLevels[c] *= 0.91f; if (m_chanLevels[c] < 0.01f) m_chanLevels[c] = 0.0f; }
                }
                auto sc = m_extMixer->scopes();
                for (int c = 0; c < PT4_MAX_CHANNELS; ++c) {
                    const auto& tr = sc.track[c];
                    int n = (int)tr.size();
                    int off = std::max(0, n - PT4_SCOPE_BUFFER_SIZE);
                    int cnt = std::min(PT4_SCOPE_BUFFER_SIZE, n - off);
                    for (int i = 0; i < PT4_SCOPE_BUFFER_SIZE - cnt; ++i) m_scopeBuffers[c][i] = 0;
                    for (int i = 0; i < cnt; ++i) {
                        float v = tr[off + i] * 32767.0f * 1.65f * (softStopping ? m_softStopGain : 1.0f);
                        m_scopeBuffers[c][PT4_SCOPE_BUFFER_SIZE - cnt + i] = (int16_t)std::clamp((int)std::lrintf(v), -32768, 32767);
                    }
                }
            }
        } else {
        size_t rendered = PT4Vst::get().active() ? PT4Vst::get().render(m_song, out, frames, PT4_AUDIO_SAMPLE_RATE)
                                                    : pt4_render_s16(m_song, out, frames, PT4_AUDIO_SAMPLE_RATE);
        if (softStopping) {
            const float decay = 0.999945f; // smooth ~1.8s natural tail decay
            for (size_t f = 0; f < rendered; ++f) {
                out[f * 2] = (int16_t)std::lrintf((float)out[f * 2] * m_softStopGain);
                out[f * 2 + 1] = (int16_t)std::lrintf((float)out[f * 2 + 1] * m_softStopGain);
                m_softStopGain *= decay;
            }
            if (rendered < frames) {
                std::memset(out + rendered * 2, 0, (frames - rendered) * 2 * sizeof(int16_t));
            }
            if (m_softStopGain < 0.002f || rendered == 0) {
                softStopJustEnded = true;
                m_softStopping.store(false);
                m_softStopGain = 1.0f;
                pt4_set_freeze_seq(m_song, 0);
                std::memset(out, 0, frames * 2 * sizeof(int16_t));
                std::memset(m_scopeBuffers, 0, sizeof(m_scopeBuffers));
                std::memset(m_stereoScopeL, 0, sizeof(m_stereoScopeL));
                std::memset(m_stereoScopeR, 0, sizeof(m_stereoScopeR));
                for (int c = 0; c < PT4_MAX_CHANNELS; ++c) { m_chanLevels[c] = 0.0f; m_vuPeaks[c] = 0.0f; }
                for (int b = 0; b < PT4_SPECTRUM_BANDS; ++b) { m_spectrumBands[b] = 0.0f; m_spectrumPeaks[b] = 0.0f; }
            }
        } else {
            if (rendered < frames) {
                std::memset(out + rendered * 2, 0, (frames - rendered) * 2 * sizeof(int16_t));
                if (!m_songLoop.load() || rendered == 0) {
                    m_playing.store(false);
                    m_songFinished.store(true);
                }
            }

            m_samplesPlayed += rendered;
            m_elapsedSeconds.store((uint32_t)(m_samplesPlayed / PT4_AUDIO_SAMPLE_RATE));

            int ord = 0, row = 0;
            pt4_position(m_song, &ord, &row);
            m_curOrder.store(ord);
            m_curRow.store(row);
            {
                int sp = 6, tp = 125;
                pt4_get_timing(m_song, &sp, &tp);
                m_curSpeed.store(sp);
                m_curTempo.store(tp);
            }
            // song end by order history: an order that was already played comes again
            // (backward Bxx / restart). libpt4 has its own table, but a live rebuild resets
            // that one; this one survives it.
            if (ord != m_lastOrder) {
                if (!m_songLoop.load() && m_lastOrder >= 0 && m_orderSeen[ord & 255]) {
                    m_playing.store(false);
                    m_songFinished.store(true);
                }
                m_orderSeen[ord & 255] = 1;
                m_lastOrder = ord;
            }
        }

        int numChans = pt4_channels(m_song);

        if (!softStopJustEnded) {
        // Calibrated per-channel VU meters with sample-accurate trigger + peak tracking
        for (int c = 0; c < numChans && c < PT4_MAX_CHANNELS; ++c) {
            if (m_muted[c]) {
                m_chanLevels[c] = 0.0f;
                continue;
            }
            int trigVol = 0, peakVol = 0;
            int holdVol = pt4_channel_vu(m_song, c, &trigVol, &peakVol);
            float target = 0.0f;
            if (trigVol > 0) {
                target = std::min(1.0f, std::pow((float)trigVol / 64.0f, 0.65f) * 1.08f);
            }
            if (peakVol > 0) {
                float pk = std::min(1.0f, std::pow((float)peakVol / 64.0f, 0.55f) * 1.15f);
                if (pk > target) target = pk;
            }
            if (holdVol > 0) {
                float hv = std::min(1.0f, ((float)holdVol / 64.0f) * 0.65f);
                if (hv > target) target = hv;
            }
            if (softStopping) target *= m_softStopGain;

            if (target >= m_chanLevels[c]) {
                m_chanLevels[c] = target;
            } else {
                m_chanLevels[c] = m_chanLevels[c] * 0.91f;
                if (m_chanLevels[c] < 0.01f) m_chanLevels[c] = 0.0f;
            }
        }

        // Fill sample-accurate per-channel oscilloscope buffers (up to 32 channels)
        for (int c = 0; c < PT4_MAX_CHANNELS && c < numChans; ++c) {
            pt4_channel_scope(m_song, c, m_scopeBuffers[c], PT4_SCOPE_BUFFER_SIZE);
            if (softStopping) {
                for (int i = 0; i < PT4_SCOPE_BUFFER_SIZE; ++i) {
                    m_scopeBuffers[c][i] = (int16_t)std::lrintf((float)m_scopeBuffers[c][i] * m_softStopGain);
                }
            }
        }
        // channels driven by SF2 / Synth / VSTi (e.g. imported MIDI): libpt4's own voices are silent,
        // so add the plugin output of that channel to its scope and level meter
        if (PT4Vst::get().active()) {
            int16_t vs[512];
            for (int c = 0; c < PT4_MAX_CHANNELS && c < numChans; ++c) {
                float lvl = 0.0f;
                if (m_muted[c] || !PT4Vst::get().trackScope(c, vs, &lvl)) continue;
                int n = std::min(PT4_SCOPE_BUFFER_SIZE, 512);
                for (int i = 0; i < n; ++i) {
                    int v = (int)m_scopeBuffers[c][PT4_SCOPE_BUFFER_SIZE - n + i] + vs[512 - n + i];
                    m_scopeBuffers[c][PT4_SCOPE_BUFFER_SIZE - n + i] = (int16_t)std::clamp(v, -32768, 32767);
                }
                float t = std::min(1.0f, std::pow(lvl, 0.6f) * 1.25f);
                if (softStopping) t *= m_softStopGain;
                if (t > m_chanLevels[c]) m_chanLevels[c] = t;
            }
        }
        } // !softStopJustEnded
        } // !m_extMixer
    } else {
        std::memset(out, 0, frames * 2 * sizeof(int16_t));
    }

    // live VSTi notes played from the keyboard / piano (also while the song is stopped)
    PT4Vst::get().renderLive(out, frames, PT4_AUDIO_SAMPLE_RATE);

    // Sample Audition / Preview playback
    if (m_previewActive.load()) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_previewPcm.empty() && m_previewLength > 0) {
            float volScale = (float)m_previewVolume / 64.0f;
            for (size_t f = 0; f < frames; ++f) {
                size_t idx = (size_t)m_previewFracPos;
                if (idx >= m_previewLength) {
                    if (m_previewLoopLength > 2 && m_previewLoopStart + m_previewLoopLength <= (int)m_previewLength) {
                        float loopOffset = m_previewFracPos - (float)m_previewLoopStart;
                        float loopLen = (float)m_previewLoopLength;
                        m_previewFracPos = (float)m_previewLoopStart + std::fmod(loopOffset, loopLen);
                        idx = (size_t)m_previewFracPos;
                    } else {
                        m_previewActive.store(false);
                        break;
                    }
                }
                int8_t s8 = m_previewPcm[idx];
                int16_t s16 = (int16_t)(s8 * 256 * volScale);

                int mixedL = out[f * 2] + s16;
                int mixedR = out[f * 2 + 1] + s16;
                out[f * 2] = (int16_t)std::clamp(mixedL, -32768, 32767);
                out[f * 2 + 1] = (int16_t)std::clamp(mixedR, -32768, 32767);

                m_previewFracPos += m_previewStep;
            }
        }
    }

    // 10-Band Peaking Equalizer (Winamp-style classic frequencies)
    if (m_eqEnabled) {
        std::lock_guard<std::mutex> lock(m_mutex);
        float preamp = std::pow(10.0f, m_eqPreampDb / 20.0f);
        for (size_t f = 0; f < frames; ++f) {
            float L = (float)out[f * 2] * preamp;
            float R = (float)out[f * 2 + 1] * preamp;
            for (int b = 0; b < EQ_BANDS; ++b) {
                EqBiquad& q = m_eq[b];
                if (std::fabs(m_eqDb[b]) < 0.05f) continue;
                float yL = q.b0 * L + q.z1L;
                q.z1L = q.b1 * L - q.a1 * yL + q.z2L;
                q.z2L = q.b2 * L - q.a2 * yL;
                L = yL;
                float yR = q.b0 * R + q.z1R;
                q.z1R = q.b1 * R - q.a1 * yR + q.z2R;
                q.z2R = q.b2 * R - q.a2 * yR;
                R = yR;
            }
            out[f * 2] = (int16_t)std::clamp((int)std::lrintf(L), -32768, 32767);
            out[f * 2 + 1] = (int16_t)std::clamp((int)std::lrintf(R), -32768, 32767);
        }
    }

    // master volume (slider / VOL buttons): one smoothed gain over everything that is audible
    {
        float target = (float)m_masterVolume / 64.0f;
        if (target < 0.999f || m_gainCur < 0.999f) {
            float g = m_gainCur, step = (target - g) / (float)std::max<size_t>(1, frames);
            for (size_t f = 0; f < frames; ++f) {
                g += step;
                out[f * 2] = (int16_t)std::lrintf(out[f * 2] * g);
                out[f * 2 + 1] = (int16_t)std::lrintf(out[f * 2 + 1] * g);
            }
            m_gainCur = target;
        }
    }

    // Update stereo scope (always from final mix: song + live VSTi/Synth/SF2 + sample preview)
    // and per-channel scopes / levels while playing live with the song stopped
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (size_t f = 0; f < frames; f += 2) {
            m_stereoScopeL[m_scopeWritePos] = out[f * 2];
            m_stereoScopeR[m_scopeWritePos] = out[f * 2 + 1];
            m_scopeWritePos = (m_scopeWritePos + 1) % PT4_SCOPE_BUFFER_SIZE;
        }
        if (!songActive) {
            // live notes (piano / keyboard): scope + level only on the channel of the cursor, the others fall silent
            int lc = std::clamp(m_liveChannel.load(), 0, PT4_MAX_CHANNELS - 1);
            size_t take = std::min(frames / 2, (size_t)PT4_SCOPE_BUFFER_SIZE);
            int peakAbs = 0;
            if (take > 0) {
                for (int c = 0; c < PT4_MAX_CHANNELS; ++c) {
                    if (c == lc) continue;
                    if (take < PT4_SCOPE_BUFFER_SIZE) {
                        std::memmove(m_scopeBuffers[c], m_scopeBuffers[c] + take, (PT4_SCOPE_BUFFER_SIZE - take) * sizeof(int16_t));
                        std::memset(m_scopeBuffers[c] + (PT4_SCOPE_BUFFER_SIZE - take), 0, take * sizeof(int16_t));
                    } else std::memset(m_scopeBuffers[c], 0, sizeof(m_scopeBuffers[c]));
                }
                if (take < PT4_SCOPE_BUFFER_SIZE) {
                    std::memmove(m_scopeBuffers[lc], m_scopeBuffers[lc] + take, (PT4_SCOPE_BUFFER_SIZE - take) * sizeof(int16_t));
                }
                size_t dst = PT4_SCOPE_BUFFER_SIZE - take;
                for (size_t i = 0; i < take; ++i) {
                    int m = ((int)out[i * 4] + (int)out[i * 4 + 1]) / 2;
                    m_scopeBuffers[lc][dst + i] = (int16_t)m;
                    peakAbs = std::max(peakAbs, std::abs(m));
                }
                float lvl = std::min(1.0f, (float)peakAbs / 24576.0f);
                for (int c = 0; c < PT4_MAX_CHANNELS; ++c) {
                    float tgt = (c == lc) ? lvl : 0.0f;
                    if (tgt >= m_chanLevels[c]) m_chanLevels[c] = tgt;
                    else { m_chanLevels[c] *= 0.88f; if (m_chanLevels[c] < 0.01f) m_chanLevels[c] = 0.0f; }
                }
            }
        }
    }

    // Compute 32-Band Spectrum Analyzer
    updateSpectrum(out, frames);
}

void PT4Audio::updateSpectrum(const int16_t* samples, size_t frames) {
    const size_t N = 256;
    if (frames < N) return;

    size_t startOffset = (frames - N) * 2; // Most recent 256 stereo frames

    double minF = 60.0;
    double maxF = 15000.0;
    double logStep = std::pow(maxF / minF, 1.0 / (PT4_SPECTRUM_BANDS - 1));

    double rawMags[PT4_SPECTRUM_BANDS];
    double frameMax = 0.0;

    for (int b = 0; b < PT4_SPECTRUM_BANDS; ++b) {
        double freq = minF * std::pow(logStep, b);
        double omega = (2.0 * PI * freq) / PT4_AUDIO_SAMPLE_RATE;

        double realPart = 0.0;
        double imagPart = 0.0;

        for (size_t n = 0; n < N; n += 2) {
            // Mix left and right
            double sample = (samples[startOffset + n * 2] + samples[startOffset + n * 2 + 1]) / 65536.0;
            // Hann window
            double w = 0.5 * (1.0 - std::cos((2.0 * PI * n) / (N - 1)));
            sample *= w;

            double angle = omega * n;
            realPart += sample * std::cos(angle);
            imagPart += sample * std::sin(angle);
        }

        double rawMag = std::sqrt(realPart * realPart + imagPart * imagPart) / 32.0;
        double tilt = 1.0 + (double)b * 0.028;
        rawMags[b] = rawMag * tilt;
        if (rawMags[b] > frameMax) frameMax = rawMags[b];
    }

    // Smooth Automatic Gain Control (AGC) so spectrum sits dynamically around 25%-88%
    float targetAgc = std::max(0.06f, std::min(0.85f, (float)frameMax));
    if (targetAgc > m_specAgc) {
        m_specAgc = m_specAgc * 0.70f + targetAgc * 0.30f;
    } else {
        m_specAgc = m_specAgc * 0.96f + targetAgc * 0.04f;
    }

    for (int b = 0; b < PT4_SPECTRUM_BANDS; ++b) {
        double norm = rawMags[b] / (double)(m_specAgc * 1.18f);
        float mag = (float)(std::pow(std::min(1.0, norm), 0.72) * 0.88);
        mag = std::max(0.0f, std::min(1.0f, mag));

        // Peak and decay
        if (mag > m_spectrumBands[b]) {
            m_spectrumBands[b] = mag;
        } else {
            m_spectrumBands[b] = m_spectrumBands[b] * 0.72f + mag * 0.28f;
        }

        if (m_spectrumBands[b] > m_spectrumPeaks[b]) {
            m_spectrumPeaks[b] = m_spectrumBands[b];
            m_spectrumHold[b] = 10; // Hold peak for 10 updates
        }
    }
}
