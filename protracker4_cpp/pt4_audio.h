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
#include "libpt4/include/pt4.h"

namespace pt4x { class Mixer; }

#define PT4_AUDIO_SAMPLE_RATE 48000
#define PT4_AUDIO_BUFFER_FRAMES 1024
#define PT4_AUDIO_NUM_BUFFERS 4
#define PT4_SCOPE_BUFFER_SIZE 512
#define PT4_SPECTRUM_BANDS 32

class PT4Audio {
public:
    PT4Audio();
    ~PT4Audio();

    bool init();
    void shutdown();

    void setSong(pt4_song* song);
    void setSongAt(pt4_song* song, int order, int row, int speed, int tempo);
    void setExtMixer(std::shared_ptr<pt4x::Mixer> mixer);
    std::shared_ptr<pt4x::Mixer> getExtMixer() const { return m_extMixer; }
    void setStereoQuarters(int q); // PT4_OPT_STEREO: 0 = 100 % .. 4 = mono
    pt4_song* getSong() const { return m_song; }

    void play();
    void pause();
    void stop();
    void softStop();
    void jumpTo(int order, int row, int speed, int tempo);
    bool isPlaying() const { return m_playing.load(); }
    void setSongLoop(bool loop);
    bool getSongLoop() const { return m_songLoop.load(); }
    bool consumeSongFinished() { return m_songFinished.exchange(false); }
    void stepOffline(int numBuffers = 1);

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
    std::atomic<uint32_t> m_elapsedSeconds;
    size_t m_samplesPlayed;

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
