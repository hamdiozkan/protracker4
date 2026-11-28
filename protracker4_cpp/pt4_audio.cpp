#include "pt4_audio.h"
#include "pt4_vst.h"
#include <algorithm>
#include <cmath>
#include <cstring>

static const double PI = 3.14159265358979323846;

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

void PT4Audio::shutdown() {
    m_shuttingDown.store(true);
    m_playing.store(false);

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

void PT4Audio::setSong(pt4_song* song) { setSongAt(song, -1, 0, 6, 125); }

// order < 0: restart at the beginning (bit exact seek), else jump to order/row (live edit rebuilds)
void PT4Audio::setSongAt(pt4_song* song, int order, int row, int speed, int tempo) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_song = song;
    m_samplesPlayed = 0;
    m_elapsedSeconds.store(0);
    if (m_song) {
        pt4_set_rate(m_song, PT4_AUDIO_SAMPLE_RATE);
        pt4_set_option(m_song, PT4_OPT_MASTER_VOL, 64); // master volume is applied to the final mix (fillBuffer)
        for (int c = 0; c < PT4_MAX_CHANNELS; ++c) if (m_muted[c]) pt4_mute(m_song, c, 1);
        pt4_set_option(m_song, PT4_OPT_STEREO, m_stereoQuarters);
        if (order < 0) pt4_seek_ms(m_song, 0);
        else pt4_jump(m_song, order, row, speed, tempo);
        int ord = 0, row = 0;
        pt4_position(m_song, &ord, &row);
        m_curOrder.store(ord);
        m_curRow.store(row);
    }
}

void PT4Audio::play() {
    m_playing.store(true);
}

void PT4Audio::pause() {
    m_playing.store(false);
}

void PT4Audio::stop() {
    m_playing.store(false);
    stopPreview();
    m_samplesPlayed = 0;
    m_elapsedSeconds.store(0);
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_song) {
        pt4_seek_ms(m_song, 0);
        int ord = 0, row = 0;
        pt4_position(m_song, &ord, &row);
        m_curOrder.store(ord);
        m_curRow.store(row);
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

void PT4Audio::muteChannel(int chan, bool mute) {
    if (chan >= 0 && chan < PT4_MAX_CHANNELS) {
        m_muted[chan] = mute;
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_song) {
            pt4_mute(m_song, chan, mute ? 1 : 0);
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
    int16_t* out = (int16_t*)hdr->lpData;
    size_t frames = PT4_AUDIO_BUFFER_FRAMES;

    bool songActive = m_playing.load() && (m_song != nullptr);

    if (songActive) {
        std::lock_guard<std::mutex> lock(m_mutex);
        size_t rendered = PT4Vst::get().active() ? PT4Vst::get().render(m_song, out, frames, PT4_AUDIO_SAMPLE_RATE)
                                                    : pt4_render_s16(m_song, out, frames, PT4_AUDIO_SAMPLE_RATE);
        if (rendered < frames) {
            std::memset(out + rendered * 2, 0, (frames - rendered) * 2 * sizeof(int16_t));
        }

        m_samplesPlayed += rendered;
        m_elapsedSeconds.store((uint32_t)(m_samplesPlayed / PT4_AUDIO_SAMPLE_RATE));

        int ord = 0, row = 0;
        pt4_position(m_song, &ord, &row);
        m_curOrder.store(ord);
        m_curRow.store(row);

        int numChans = pt4_channels(m_song);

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
                if (t > m_chanLevels[c]) m_chanLevels[c] = t;
            }
        }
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
