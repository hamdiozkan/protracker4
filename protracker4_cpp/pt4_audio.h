#ifndef PT4_AUDIO_H
#define PT4_AUDIO_H

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "pt4_types.h"
#include <stdint.h>
#include <windows.h>
#include <mmsystem.h>
#include <vector>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <cstring>
#include <thread>
#include "libpt4/include/pt4.h"

namespace pt4x { class Mixer; }

#define PT4_AUDIO_SAMPLE_RATE 48000
#define PT4_AUDIO_BUFFER_FRAMES 1024
#define PT4_AUDIO_NUM_BUFFERS 4
#define PT4_SCOPE_BUFFER_SIZE 512
#define PT4_SPECTRUM_BANDS 32

enum class PT4AudioBackend {
    WaveOut = 0,
    DirectSound = 1,
    Wasapi = 2,
    Asio = 3
};

class PT4Audio {
public:
    PT4Audio();
    ~PT4Audio();

    bool init();
    void shutdown();
    bool switchBackend(PT4AudioBackend backend, const std::string& asioDriver = "");
    PT4AudioBackend getBackend() const { return m_backend; }
    std::string getAsioDriverName() const { return m_asioDriverName; }
    std::string getBackendDisplayName() const;
    std::string getBackendShortName() const;
    std::string getLastError() const { return m_lastError; }
    static std::vector<std::string> listAsioDrivers();

    void setSong(pt4_song* song);
    // keepOrderHistory: live-edit rebuilds pass true so the "already played orders" table
    // survives the rebuild (otherwise a backward Bxx at the end of the song is not seen as
    // the song end and playlist / radio mode replays the song from that order)
    void setSongAt(pt4_song* song, int order, int row, int speed, int tempo, bool keepOrderHistory = false);
    void setExtMixer(std::shared_ptr<pt4x::Mixer> mixer);
    std::shared_ptr<pt4x::Mixer> getExtMixer() const { return m_extMixer; }
    void setStereoQuarters(int q); // PT4_OPT_STEREO: 0 = 100 % .. 4 = mono
    pt4_song* getSong() const { return m_song; }

    void play();
    void pause();
    void stop();
    void softStop();
    void jumpTo(int order, int row, int speed, int tempo);
    // speed / tempo gadgets while playing (0 = keep), and the values the replayer uses now
    void setLiveTiming(int speed, int tempo);
    int getLiveSpeed() const { return m_curSpeed.load(); }
    int getLiveTempo() const { return m_curTempo.load(); }
    // setup TIMING: false = CIA (Fxx 20..FF = BPM), true = VBL (every Fxx is the speed, 50 ticks/s)
    void setVblTiming(bool vbl);
    bool isPlaying() const { return m_playing.load(); }
    void setSongLoop(bool loop);
    bool getSongLoop() const { return m_songLoop.load(); }
    bool consumeSongFinished() { return m_songFinished.exchange(false); }
    void stepOffline(int numBuffers = 1);
    void renderAudioFrames(int16_t* out, size_t frames);

    void setMasterVolume(int volume); // 0..64
    int getMasterVolume() const { return m_masterVolume; }

    // 10-Band Stereo Equalizer
    static const int EQ_BANDS = 10;
    void setEqEnabled(bool en);
    bool isEqEnabled() const { return m_eqEnabled; }
    void setEqBand(int band, float db); // band 0..9, db -12..+12
    float getEqBand(int band) const { return (band >= 0 && band < EQ_BANDS) ? m_eqDb[band] : 0.0f; }
    void setEqPreamp(float db);
    float getEqPreamp() const { return m_eqPreampDb; }
    void resetEq();
    void setLiveChannel(int ch) { m_liveChannel.store(ch); } // channel that shows live (piano) notes
    std::atomic<int> m_liveChannel{0};

    void muteChannel(int chan, bool mute);
    bool isChannelMuted(int chan) const;

    // Visualizer data
    void getScopeData(int chan, int16_t* dest, int count);
    void getStereoScopeData(int16_t* left, int16_t* right, int count);
    float getVUPeak(int chan);
    float getChannelLevel(int chan) const;

    // 32-Band Real-time Spectrum Analyzer
    void getSpectrumData(float* bands, float* peaks, int count);

    // Playback state
    int getCurrentOrder() const { return m_curOrder.load(); }
    int getCurrentRow() const { return m_curRow.load(); }
    uint32_t getElapsedSeconds() const { return m_elapsedSeconds.load(); }

    // Sample Audition / Preview
    void previewSample(const int8_t* pcm, size_t length, int loopStart, int loopLength, float freq = 8287.0f, int volume = 64);
    void stopPreview();
    bool isPreviewActive() const { return m_previewActive.load(); }

private:
    static void CALLBACK waveOutProc(HWAVEOUT hwo, UINT uMsg, DWORD_PTR dwInstance, DWORD_PTR dwParam1, DWORD_PTR dwParam2);
    void fillBuffer(WAVEHDR* hdr);
    void updateSpectrum(const int16_t* samples, size_t count);

    bool initWaveOut();
    void shutdownWaveOut();
    bool initDirectSound();
    bool initWasapi();
    bool initAsio();
    void shutdownAsio();

    PT4AudioBackend m_backend = PT4AudioBackend::WaveOut;
    std::string m_asioDriverName;
    std::string m_lastError;
    std::thread m_audioThread;
    std::atomic<bool> m_threadStop{false};
    void* m_asioCtx = nullptr;

    HWAVEOUT m_hWaveOut;
    WAVEHDR m_headers[PT4_AUDIO_NUM_BUFFERS];
    int16_t* m_buffers[PT4_AUDIO_NUM_BUFFERS];

    pt4_song* m_song;
    std::shared_ptr<pt4x::Mixer> m_extMixer;
    mutable std::mutex m_mutex;

    std::atomic<bool> m_playing;
    std::atomic<bool> m_shuttingDown;
    std::atomic<bool> m_softStopping{false};
    float m_softStopGain = 1.0f;
    std::atomic<bool> m_songLoop{true};
    std::atomic<bool> m_songFinished{false};
    std::atomic<int> m_curOrder;
    std::atomic<int> m_curRow;
    std::atomic<int> m_curSpeed{6};
    std::atomic<int> m_curTempo{125};
    std::atomic<bool> m_vblTiming{false};
    std::atomic<uint32_t> m_elapsedSeconds;
    size_t m_samplesPlayed;
    // orders played since the last start / seek (libpt4 path). Kept across live rebuilds.
    uint8_t m_orderSeen[256] = {};
    int m_lastOrder = -1;
    // start / seek: every order up to the start order counts as played, so a backward Bxx
    // at the song end still ends the song after the user skipped forward with POS / seek
    void resetOrderHistory(int order) {
        std::memset(m_orderSeen, 0, sizeof(m_orderSeen));
        m_lastOrder = order;
        for (int o = 0; o <= order && o < 256; ++o) m_orderSeen[o] = 1;
    }

    // Preview state
    std::vector<int8_t> m_previewPcm;
    size_t m_previewLength;
    int m_previewLoopStart;
    int m_previewLoopLength;
    float m_previewFracPos;
    float m_previewStep;
    int m_previewVolume;
    std::atomic<bool> m_previewActive;

    int m_masterVolume;
    float m_gainCur = 1.0f; // smoothed master gain applied to the whole final mix
    int m_stereoQuarters = 0;
    bool m_muted[PT4_MAX_CHANNELS];

    // Visualizer ring buffers
    int16_t m_scopeBuffers[PT4_MAX_CHANNELS][PT4_SCOPE_BUFFER_SIZE];
    int16_t m_stereoScopeL[PT4_SCOPE_BUFFER_SIZE];
    int16_t m_stereoScopeR[PT4_SCOPE_BUFFER_SIZE];
    int m_scopeWritePos;
    float m_vuPeaks[PT4_MAX_CHANNELS];
    float m_chanLevels[PT4_MAX_CHANNELS];

    // 32-Band Spectrum Analyzer
    float m_spectrumBands[PT4_SPECTRUM_BANDS];
    float m_spectrumPeaks[PT4_SPECTRUM_BANDS];
    int m_spectrumHold[PT4_SPECTRUM_BANDS];
    float m_specAgc;

    // 10-Band Peaking Biquad Equalizer
    struct EqBiquad { float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1L = 0, z2L = 0, z1R = 0, z2R = 0; };
    bool m_eqEnabled = false;
    float m_eqPreampDb = 0.0f;
    float m_eqDb[10] = {};
    EqBiquad m_eq[10];
    void updateEqCoeffs(int band);
};

#endif // PT4_AUDIO_H
