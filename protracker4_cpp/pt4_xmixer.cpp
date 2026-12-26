#include "pt4_xmixer.h"
#include "pt4.h"

namespace pt4x {
namespace {
struct PluginHostStub {
    static PluginHostStub& instance() { static PluginHostStub s; return s; }
    void realize(const Song&) {}
    void note(int, int, bool, float) {}
    void applyRow(const Song&, int, int) {}
    void setOffset(int) {}
    void process(const Song*, float**, float**, int, int, int, int) {}
};
struct SfLayer {
    const int16_t* pcm = nullptr;
    int count = 0, start = 0, end = 0, loopA = 0, loopB = 0;
    bool loop = false;
    float gain = 1.f;
    int sampleRate = 44100, root = 60, coarse = 0, cents = 0, pan = 32;
};
static inline int sf2Layers(const std::string&, int, int, int, SfLayer*, int) { return 0; }
} // namespace
} // namespace pt4x
#define PluginHost PluginHostStub


#include <algorithm>
#include <cmath>
#include <cstring>

namespace pt4x {
namespace {

const int kSine[32] = {0,   24,  49,  74,  97,  120, 141, 161, 180, 197, 212, 224, 235, 244, 250, 253,
                       255, 253, 250, 244, 235, 224, 212, 197, 180, 161, 141, 120, 97,  74,  49,  24};

int waveAt(int pos, int wave) {
    const int p = pos & 63;
    switch (wave & 3) {
    case 1: return (32 - p) * 8;
    case 2: return (p & 32) ? -255 : 255;
    default: {
        int s = kSine[p & 31];
        if (p & 32) s = -s;
        return s;
    }
    }
}

void retrigVolume(int& vol, int cmd) {
    switch (cmd & 15) {
    case 1: vol -= 1; break;
    case 2: vol -= 2; break;
    case 3: vol -= 4; break;
    case 4: vol -= 8; break;
    case 5: vol -= 16; break;
    case 6: vol = vol * 2 / 3; break;
    case 7: vol /= 2; break;
    case 9: vol += 1; break;
    case 10: vol += 2; break;
    case 11: vol += 4; break;
    case 12: vol += 8; break;
    case 13: vol += 16; break;
    case 14: vol = vol * 3 / 2; break;
    case 15: vol *= 2; break;
    default: break;
    }
    vol = std::clamp(vol, 0, 64);
}

int nib(int v) { return v & 0x0F; }
int hin(int v) { return (v >> 4) & 0x0F; }

} // namespace

Mixer::~Mixer() {
    closePt4();
}

void Mixer::closePt4() {
    if (pt4Song_) {
        pt4_close(pt4Song_);
        pt4Song_ = nullptr;
    }
    usePt4_ = false;
}

void Mixer::openPt4(bool patternMode, int pattern, int order, int row) {
    closePt4();
    if (!song_ || song_->format != "MOD" || song_->modRaw.empty()) return;
    int err = PT4_OK;
    pt4_song* s = pt4_open(song_->modRaw.data(), song_->modRaw.size(), nullptr, &err);
    if (!s) return;
    if (patternMode) {
        const int numSamples = pt4_num_samples(s);
        const size_t lenOff = (numSamples == 15) ? 470 : 950;
        const size_t ordOff = (numSamples == 15) ? 472 : 952;
        pt4_close(s);
        s = nullptr;
        std::vector<uint8_t> raw = song_->modRaw;
        if (raw.size() > ordOff) {
            raw[lenOff] = 1;
            raw[lenOff + 1] = 0;
            raw[ordOff] = uint8_t(std::clamp(pattern, 0, std::max(0, int(song_->patterns.size()) - 1)));
            s = pt4_open(raw.data(), raw.size(), nullptr, &err);
        }
        if (!s) return;
    }
    pt4_set_loop(s, (patternMode || songLoop_) ? 1 : 0);
    pt4_set_option(s, PT4_OPT_MASTER_VOL, 64);
    pt4_set_option(s, PT4_OPT_START_ROW0, 1);
    pt4_set_tap_mask(s, 0xFFFFFFFFu);
    pt4_set_rate(s, static_cast<unsigned>(std::max(8000, rate_)));
    const int targetOrd = patternMode ? 0 : std::clamp(order, 0, std::max(0, song_->length - 1));
    pt4_jump(s, targetOrd, std::clamp(row, 0, 63), speed_, bpm_);
    pt4Song_ = s;
    usePt4_ = true;
}

void Mixer::setSong(std::shared_ptr<Song> song) {
    std::lock_guard<std::mutex> lock(mu_);
    closePt4();
    song_ = std::move(song);
    playing_ = false;
    songEnded_ = false;
    tailFrames_ = 0;
    live_.clear();
    std::fill(std::begin(vu_), std::end(vu_), 0.0f);
    seconds_ = 0;
    if (song_) {
        speed_ = std::max(1, song_->speed);
        bpm_ = std::max(32, song_->bpm);
        global_ = song_->globalVolume;
        song_->ensureMixer();
        PluginHost::instance().realize(*song_);
        openPt4(false, 0, 0);
    }
    resetVoices();
}

void Mixer::resetVoices() {
    int chans = song_ ? std::min(64, song_->channels) : 0;
    for (int i = 0; i < 64; ++i) {
        if (voice_[i].active) pluginOff(voice_[i]);
        voice_[i] = Voice{};
        if (song_ && i < chans && song_->panKnown[i]) voice_[i].pan = song_->defaultPan[i];
        else voice_[i].pan = (i & 1) ? 48 : 16;
    }
}

void Mixer::start(bool patternMode, int pattern, int order, int row) {
    patternMode_ = patternMode;
    pattern_ = std::max(0, pattern);
    order_ = std::max(0, order);
    row_ = std::max(0, row);
    tick_ = 0;
    carry_ = 0;
    seconds_ = 0;
    patDelay_ = 0;
    gvolSlide_ = 0;
    loopSticky_ = 0;
    pendingBreak_ = -1;
    pendingJump_ = -1;
    songEnded_ = false;
    visitedOrders_.assign(song_ ? std::max(0, song_->length) : 0, 0);
    if (song_) {
        speed_ = std::max(1, song_->speed);
        bpm_ = std::max(32, song_->bpm);
        global_ = song_->globalVolume;
        if (!patternMode_ && order_ >= song_->length) order_ = 0;
        // start / seek: orders up to the start order count as played, so a backward Bxx at the
        // song end still ends the song after the user skipped forward (playlist / radio mode)
        if (!patternMode_)
            for (int o = 0; o <= order_ && o < int(visitedOrders_.size()); ++o) visitedOrders_[o] = 1;
        const Pattern* p = currentPattern();
        const int rows = p ? std::max(1, p->rows) : 64;
        row_ = std::clamp(row_, 0, rows - 1);
        if (song_->format == "MOD" && !song_->modRaw.empty()) {
            openPt4(patternMode_, pattern_, order_, row_);
        }
    }
    resetVoices();
    playing_ = song_ != nullptr;
}

void Mixer::playSong(int order, int row) {
    std::lock_guard<std::mutex> lock(mu_);
    start(false, 0, order, row);
}

void Mixer::playPattern(int pattern, int row) {
    std::lock_guard<std::mutex> lock(mu_);
    start(true, pattern, 0, row);
}

void Mixer::stop() {
    std::lock_guard<std::mutex> lock(mu_);
    playing_ = false;
    for (auto& v : voice_) {
        if (v.active) releaseLive(v);
    }
    tailFrames_ = std::max(tailFrames_, rate_ * 2);
}

bool Mixer::playing() const {
    std::lock_guard<std::mutex> lock(mu_);
    return playing_;
}
void Mixer::setSongLoop(bool loop) {
    std::lock_guard<std::mutex> lock(mu_);
    songLoop_ = loop;
    if (pt4Song_) pt4_set_loop(pt4Song_, (patternMode_ || songLoop_) ? 1 : 0);
}
bool Mixer::songEnded() const {
    std::lock_guard<std::mutex> lock(mu_);
    return songEnded_;
}
int Mixer::row() const {
    std::lock_guard<std::mutex> lock(mu_);
    return row_;
}
int Mixer::orderIndex() const {
    std::lock_guard<std::mutex> lock(mu_);
    return order_;
}
int Mixer::patternIndex() const {
    std::lock_guard<std::mutex> lock(mu_);
    if (!song_) return 0;
    if (patternMode_) return pattern_;
    if (order_ >= 0 && order_ < song_->length) return song_->order[order_];
    return 0;
}
int Mixer::bpm() const {
    std::lock_guard<std::mutex> lock(mu_);
    return bpm_;
}
int Mixer::speed() const {
    std::lock_guard<std::mutex> lock(mu_);
    return speed_;
}
double Mixer::seconds() const {
    std::lock_guard<std::mutex> lock(mu_);
    return seconds_;
}
void Mixer::setBpm(int bpm) {
    std::lock_guard<std::mutex> lock(mu_);
    bpm_ = std::clamp(bpm, 32, 255);
}
void Mixer::setSpeed(int speed) {
    std::lock_guard<std::mutex> lock(mu_);
    speed_ = std::clamp(speed, 1, 31);
}
void Mixer::setMasterBus(const MasterBus& bus) {
    std::lock_guard<std::mutex> lock(mu_);
    masterBus_ = bus;
}

Mixer::MasterBus Mixer::masterBus() const {
    std::lock_guard<std::mutex> lock(mu_);
    return masterBus_;
}

void Mixer::setMasterSlots(const std::array<PlugSlot, 4>& slots) {
    std::lock_guard<std::mutex> lock(mu_);
    for (int s = 0; s < 4; ++s) {
        int t = 0;
        if (slots[s].on() && slots[s].path.rfind("builtin:", 0) == 0)
            t = std::clamp(std::atoi(slots[s].path.c_str() + 8), 0, 13);
        if (mastSlotType_[s] != t) {
            mastSlotType_[s] = t;
            mastSlotL_[s] = {};
            mastSlotR_[s] = {};
        }
        mastSlotL_[s].type = t;
        mastSlotR_[s].type = t;
        mastSlotL_[s].a = slots[s].params.size() > 0 ? int(std::clamp(slots[s].params[0], 0.0f, 100.0f)) : 55;
        mastSlotL_[s].b = slots[s].params.size() > 1 ? int(std::clamp(slots[s].params[1], 0.0f, 100.0f)) : 30;
        mastSlotL_[s].c = slots[s].params.size() > 2 ? int(std::clamp(slots[s].params[2], 0.0f, 100.0f)) : 50;
        mastSlotL_[s].d = slots[s].params.size() > 3 ? int(std::clamp(slots[s].params[3], 0.0f, 100.0f)) : 50;
        mastSlotL_[s].e = slots[s].params.size() > 4 ? int(std::clamp(slots[s].params[4], 0.0f, 100.0f)) : 80;
        mastSlotR_[s].a = mastSlotL_[s].a;
        mastSlotR_[s].b = mastSlotL_[s].b;
        mastSlotR_[s].c = mastSlotL_[s].c;
        mastSlotR_[s].d = mastSlotL_[s].d;
        mastSlotR_[s].e = mastSlotL_[s].e;
    }
}

void Mixer::setSoloChannel(int channel) {
    std::lock_guard<std::mutex> lock(mu_);
    soloCh_ = channel;
}

int Mixer::soloChannel() const {
    std::lock_guard<std::mutex> lock(mu_);
    return soloCh_;
}

void Mixer::toggleMuteChannel(int channel) {
    if (channel < 0 || channel >= 64) return;
    std::lock_guard<std::mutex> lock(mu_);
    chMute_[channel] = !chMute_[channel];
}

bool Mixer::isChannelMuted(int channel) const {
    if (channel < 0 || channel >= 64) return false;
    std::lock_guard<std::mutex> lock(mu_);
    return chMute_[channel];
}

void Mixer::setMaster(float gain) {
    std::lock_guard<std::mutex> lock(mu_);
    master_ = std::clamp(gain, 0.0f, 1.0f);
}
float Mixer::master() const {
    std::lock_guard<std::mutex> lock(mu_);
    return master_;
}
void Mixer::pushScope(float left, float right, const float* tracks) {
    if (scopeL_.empty()) {
        scopeL_.assign(512, 0.0f);
        scopeR_.assign(512, 0.0f);
        for (auto& t : scopeC_) t.assign(512, 0.0f);
    }
    scopeL_[static_cast<size_t>(scopeAt_)] = left;
    scopeR_[static_cast<size_t>(scopeAt_)] = right;
    for (int i = 0; i < 32; ++i)
        scopeC_[i][static_cast<size_t>(scopeAt_)] = tracks ? tracks[i] : 0.0f;
    scopeAt_ = (scopeAt_ + 1) % int(scopeL_.size());
}

void Mixer::pushSpec(float mono) {
    if (spec_.size() != 512) spec_.assign(512, 0.0f);
    spec_[static_cast<size_t>(specAt_)] = mono;
    specAt_ = (specAt_ + 1) & 511;
}

int Mixer::activeVoices() const {
    std::lock_guard<std::mutex> lock(mu_);
    int n = 0;
    for (const auto& v : voice_)
        if (v.active) ++n;
    return n;
}

Mixer::ScopeSet Mixer::scopes() const {
    std::lock_guard<std::mutex> lock(mu_);
    ScopeSet out;
    auto unwind = [&](const std::vector<float>& ring) {
        std::vector<float> s;
        s.reserve(ring.size());
        for (size_t i = 0; i < ring.size(); ++i)
            s.push_back(ring[(static_cast<size_t>(scopeAt_) + i) % ring.size()]);
        return s;
    };
    if (!scopeL_.empty()) {
        out.left = unwind(scopeL_);
        out.right = unwind(scopeR_);
        for (int i = 0; i < 32; ++i) out.track[i] = unwind(scopeC_[i]);
    }
    return out;
}

std::vector<float> Mixer::masterWindow() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<float> s(512, 0.0f);
    if (spec_.size() != 512) return s;
    for (int i = 0; i < 512; ++i) s[static_cast<size_t>(i)] = spec_[(static_cast<size_t>(specAt_) + i) & 511];
    return s;
}

const Pattern* Mixer::currentPattern() const {
    if (!song_ || song_->patterns.empty()) return nullptr;
    if (patternMode_) {
        if (pattern_ < 0 || pattern_ >= int(song_->patterns.size())) return nullptr;
        return &song_->patterns[static_cast<size_t>(pattern_)];
    }
    return song_->patternByOrder(order_);
}

double Mixer::periodOf(const Voice& v, int note) const {
    int n = note - 1 + v.rel;
    n = std::clamp(n, 0, 119);
    if (song_ && song_->linear) return 7680.0 - n * 64.0 - v.fine / 2.0;
    static const int base[12] = {1712, 1616, 1525, 1440, 1357, 1281, 1209, 1141, 1077, 1017, 961, 907};
    double p = (base[n % 12] * 16.0) / double(1 << (n / 12));
    if (v.fine) p *= std::pow(2.0, -v.fine / 1536.0);
    return p;
}

double Mixer::freqOf(const Voice& v, double period) const {
    if (period < 1) period = 1;
    if (song_ && song_->linear) return v.c4 * std::pow(2.0, (4608.0 - period) / 768.0);
    return v.c4 * 1712.0 / period;
}

void Mixer::updateStep(Voice& v) {
    double period = v.period;
    if (v.arp) {
        int semi = 0;
        int stage = tick_ % 3;
        if (stage == 1) semi = hin(v.arp);
        else if (stage == 2) semi = nib(v.arp);
        if (semi && v.arpNote > 0) period = periodOf(v, v.arpNote + semi);
    }
    if (v.vibOn && v.vibDepth) period += waveAt(v.vibPos, v.vibWave) * v.vibDepth / 32.0;
    if (v.tremOn && v.tremDepth) v.tremolo = waveAt(v.tremPos, v.tremWave) * v.tremDepth / 64;
    period += v.autoVib;
    double freq = freqOf(v, period);
    v.step = std::clamp(freq / double(std::max(1, rate_)), 0.0, 8.0);
}

bool Mixer::pluginOff(Voice& v) {
    if (!song_ || v.instrument < 1 || v.instrument > int(song_->instruments.size())) return false;
    const Instrument& in = song_->instruments[static_cast<size_t>(v.instrument - 1)];
    if (!in.plugin.on() || v.note <= 0) return false;
    PluginHost::instance().note(v.instrument - 1, std::clamp(v.note + 11, 0, 127), false, 0.f);
    return true;
}

void Mixer::trigger(Voice& v, int note, int instrument, bool porta) {
    if (!song_) return;
    if (note == 255) {
        pluginOff(v);
        v.active = false;
        v.volume = 0;
        return;
    }
    if (note == 254) {
        if (pluginOff(v)) v.active = false;
        v.keyOff = true;
        if (v.sfPcm && v.release <= 0) v.release = 2048;
        return;
    }
    if (v.active) pluginOff(v);
    int ins = instrument ? instrument : v.instrument;
    if (ins < 1 || ins > int(song_->instruments.size())) {
        if (!porta && note > 0 && note < 254) {
            v.note = note;
            v.period = periodOf(v, note);
            v.portaTarget = v.period;
            v.arpNote = note;
            v.pos = 0;
            updateStep(v);
        }
        return;
    }
    const Instrument& in = song_->instruments[static_cast<size_t>(ins - 1)];
    int idx = std::clamp(note - 1, 0, 119);
    int mapped = in.noteMap[idx];
    int play = mapped >= 0 ? mapped + 1 : note;
    v.sfPcm = nullptr;
    v.sfPcm2 = nullptr;
    if (in.plugin.on()) {
        v.instrument = ins;
        v.note = play;
        v.sample = -1;
        v.active = true;
        v.keyOff = false;
        v.volume = 64;
        const float vel = std::clamp(v.volume / 64.f, 0.05f, 1.f);
        PluginHost::instance().note(ins - 1, std::clamp(play + 11, 0, 127), true, vel);
        return;
    }
    if (in.font.on()) {
        SfLayer layers[2];
        const int midi = std::clamp(play + 11, 0, 127);
        const int n = sf2Layers(in.font.path, in.font.preset, midi, 100, layers, 2);
        if (n <= 0) return;
        const SfLayer& a = layers[0];
        v.instrument = ins;
        v.note = play;
        v.arpNote = play;
        v.sample = -1;
        v.keyOff = false;
        v.envFrame = 0;
        v.envVol = 64;
        v.fade = 65536;
        v.release = 0;
        v.sfPcm = a.pcm;
        v.sfCount = a.count;
        v.sfStart = a.start;
        v.sfEnd = a.end;
        v.sfLoopA = a.loopA;
        v.sfLoopB = a.loopB;
        v.sfLoop = a.loop;
        v.sfGain = a.gain;
        v.pos = a.start;
        v.dir = 1;
        v.c4 = a.sampleRate * std::pow(2.0, (60 - a.root) / 12.0);
        v.rel = a.coarse;
        v.fine = std::clamp(a.cents * 128 / 100, -128, 127);
        v.pan = a.pan;
        v.volume = 64;
        const double per = periodOf(v, play);
        v.period = per;
        v.portaTarget = per;
        if (n > 1 && layers[1].pcm) {
            const SfLayer& b = layers[1];
            v.sfPcm2 = b.pcm;
            v.sfCount2 = b.count;
            v.sfStart2 = b.start;
            v.sfEnd2 = b.end;
            v.sfA2 = b.loopA;
            v.sfB2 = b.loopB;
            v.sfLoop2 = b.loop;
            v.sfGain2 = b.gain;
            v.pos2 = b.start;
            const double semi = (a.root - b.root) + (a.cents - b.cents) / 100.0 + (a.coarse - b.coarse);
            v.step2Scale = (b.sampleRate / double(std::max(1, a.sampleRate))) * std::pow(2.0, semi / 12.0);
        }
        v.active = true;
        updateStep(v);
        return;
    }
    int si = in.sampleForNote[idx];
    if (si < 0 || si >= int(song_->samples.size())) return;
    const Sample& sm = song_->samples[static_cast<size_t>(si)];
    v.instrument = ins;
    v.sample = si;
    v.c4 = sm.c4freq;
    v.rel = sm.relNote;
    v.fine = sm.finetune;
    v.note = play;
    v.arpNote = play;
    v.keyOff = false;
    v.envFrame = 0;
    v.envVol = 64;
    v.envPan = v.pan;
    v.panFromEnv = false;
    v.fade = 65536;
    v.autoVib = 0;
    v.autoVibPos = 0;
    v.autoSweep = 0;
    double per = periodOf(v, play);
    if (porta && v.active) v.portaTarget = per;
    else {
        v.period = per;
        v.portaTarget = per;
        v.pos = 0;
        v.dir = 1;
        if ((v.vibWave & 4) == 0) v.vibPos = 0;
        if ((v.tremWave & 4) == 0) v.tremPos = 0;
        v.active = !sm.data.empty();
        if (!instrument) v.volume = sm.volume;
    }
    if (instrument) v.volume = sm.volume;
    updateStep(v);
}

void Mixer::apply(Voice& v, uint8_t fx, uint8_t param, bool first, bool hasNote, bool hasIns) {
    auto slideVol = [&](int mem) {
        int x = hin(mem), y = nib(mem);
        if (!first) {
            if (x) v.volume = std::min(64, v.volume + x);
            else v.volume = std::max(0, v.volume - y);
        }
    };
    switch (fx) {
    case FX_ARP:
        if (param) v.arp = param;
        break;
    case FX_PORTA_UP:
        if (param) v.portaUp = param;
        if (!first) v.period = std::max(1.0, v.period - v.portaUp * 4.0);
        break;
    case FX_PORTA_DN:
        if (param) v.portaDn = param;
        if (!first) v.period += v.portaDn * 4.0;
        break;
    case FX_TONE:
        if (param) v.toneSpeed = param;
        if (!first && v.toneSpeed) {
            if (v.period < v.portaTarget) v.period = std::min(v.portaTarget, v.period + v.toneSpeed * 4.0);
            else if (v.period > v.portaTarget) v.period = std::max(v.portaTarget, v.period - v.toneSpeed * 4.0);
        }
        break;
    case FX_VIB:
        if (hin(param)) v.vibSpeed = hin(param);
        if (nib(param)) v.vibDepth = nib(param);
        v.vibOn = true;
        v.vibPos = (v.vibPos + v.vibSpeed) & 63;
        break;
    case FX_TREMOLO:
        if (hin(param)) v.tremSpeed = hin(param);
        if (nib(param)) v.tremDepth = nib(param);
        v.tremOn = true;
        v.tremPos = (v.tremPos + v.tremSpeed) & 63;
        break;
    case FX_TONE_VOL:
        apply(v, FX_TONE, 0, first);
        slideVol(param ? param : v.volSlide);
        if (param) v.volSlide = param;
        break;
    case FX_VIB_VOL:
        apply(v, FX_VIB, 0, first);
        slideVol(param ? param : v.volSlide);
        if (param) v.volSlide = param;
        break;
    case FX_PAN: v.pan = std::clamp(int(param), 0, 64); break;
    case FX_OFFSET:
        if (hasIns && hasNote) {
            if (param) v.offset = param;
            if (first) v.pos = double(v.offset) * 256.0;
        }
        break;
    case FX_VOLSLIDE:
        if (param) v.volSlide = param;
        slideVol(v.volSlide);
        break;
    case FX_JUMP:
        if (first) pendingJump_ = param;
        break;
    case FX_VOL:
        v.volume = std::clamp(int(param), 0, 64);
        break;
    case FX_BREAK:
        if (first) pendingBreak_ = param;
        break;
    case FX_SPEED:
        if (param) speed_ = param;
        break;
    case FX_TEMPO:
        if (param >= 0x20) {
            if (first) bpm_ = param;
        } else {   // IT T0x slide down / T1x slide up by x on every tick but the first, T00 = last slide
            if (param) v.tempoSlide = param;
            if (!first && v.tempoSlide) {
                const int d = v.tempoSlide & 0x0F;
                bpm_ = std::clamp(bpm_ + ((v.tempoSlide & 0xF0) ? d : -d), 32, 255);
            }
        }
        break;
    case FX_FINE_UP:
        if (first) v.period = std::max(1.0, v.period - param * 4.0);
        break;
    case FX_FINE_DN:
        if (first) v.period += param * 4.0;
        break;
    case FX_XFINE_UP:
        if (first) v.period = std::max(1.0, v.period - param);
        break;
    case FX_XFINE_DN:
        if (first) v.period += param;
        break;
    case FX_FINE_VOL_UP:
        if (first) v.volume = std::min(64, v.volume + param);
        break;
    case FX_FINE_VOL_DN:
        if (first) v.volume = std::max(0, v.volume - param);
        break;
    case FX_NOTE_CUT:
        if (tick_ == param) v.volume = 0;
        break;
    case FX_NOTE_DELAY:
        break;
    case FX_PAT_DELAY:
        if (first) patDelay_ = int(param) * std::max(1, speed_);
        break;
    case FX_FINE_DELAY:
        if (first) patDelay_ += param;
        break;
    case FX_RETRIG:
        if (nib(param)) v.retrig = nib(param);
        if (hin(param)) v.retrigVol = hin(param);
        else if (!song_ || song_->format != "XM") v.retrigVol = 0;
        if (!first && v.retrig && tick_ % v.retrig == 0) {
            v.pos = 0;
            retrigVolume(v.volume, v.retrigVol);
        }
        break;
    case FX_GLOBAL_VOL:
        global_ = std::clamp(int(param), 0, 64);
        break;
    case FX_GVOL_SLIDE:
        if (param) gvolSlide_ = param;
        if (!first) {
            int x = hin(gvolSlide_), y = nib(gvolSlide_);
            if (x) global_ = std::min(64, global_ + x);
            else global_ = std::max(0, global_ - y);
        }
        break;
    case FX_KEYOFF:
        if (tick_ == param) v.keyOff = true;
        break;
    case FX_TREMOR: {
        if (param) v.tremorParam = param;
        const int on = hin(v.tremorParam) + 1;
        const int off = nib(v.tremorParam) + 1;
        const int cycle = std::max(1, on + off);
        v.tremorMute = !first && (v.tremorPos % cycle) >= on;
        if (!first) v.tremorPos++;
        break;
    }
    case FX_VIB_WAVE:
        if (first) v.vibWave = param & 7;
        break;
    case FX_TREM_WAVE:
        if (first) v.tremWave = param & 7;
        break;
    case FX_LOOP:
        if (!first) break;
        if (param == 0) {
            v.loopRow = row_;
            if (song_ && (song_->format == "XM" || song_->format == "MOD")) loopSticky_ = row_;
        } else {
            if (v.loopCount == 0) v.loopCount = param;
            else --v.loopCount;
            if (v.loopCount > 0) {
                pendingBreak_ = v.loopRow;
                pendingJump_ = -2;
            }
        }
        break;
    default: break;
    }
    updateStep(v);
}

void Mixer::tick() {
    if (song_) {
        for (auto& v : voice_)
            if (v.active) stepEnvelope(v);
        for (auto& L : live_)
            if (L.v.active) stepEnvelope(L.v);
    }
    pullFx();
    const Pattern* pat = currentPattern();
    bool first = tick_ == 0;
    int chans = song_ ? std::min(64, song_->channels) : 0;
    if (pat) {
        for (int ch = 0; ch < chans; ++ch) {
            Voice& v = voice_[ch];
            v.arp = 0;
            v.vibOn = false;
            v.tremOn = false;
            v.tremolo = 0;
            v.tremorMute = false;
            if (row_ < 0 || row_ >= pat->rows) continue;
            const Cell& c = pat->at(row_, ch, song_->channels);
            if (!first && v.noteDelay == tick_) {
                const Cell& d = v.delayed;
                const bool porta = d.fx == FX_TONE || d.fx == FX_TONE_VOL;
                if (d.note) trigger(v, d.note, d.instrument, porta && d.note < 254);
                if (d.volume <= 64) v.volume = d.volume;
                if (d.fx && d.fx != FX_NOTE_DELAY) apply(v, d.fx, d.param, true, d.note != 0, d.instrument != 0);
                v.noteDelay = -1;
            }
            if (first) {
                if (c.fx == FX_NOTE_DELAY && c.param > 0) {
                    v.noteDelay = c.param;
                    v.delayed = c;
                    continue;
                }
                const bool porta = c.fx == FX_TONE || c.fx == FX_TONE_VOL || c.vfx == FX_TONE;
                if (c.note) trigger(v, c.note, c.instrument, porta && c.note < 254);
                else if (c.instrument >= 1 && c.instrument <= int(song_->instruments.size())) {
                    const Instrument& in = song_->instruments[static_cast<size_t>(c.instrument - 1)];
                    const int idx = std::clamp((v.note ? v.note : 49) - 1, 0, 119);
                    const int si = in.sampleForNote[idx];
                    if (si >= 0 && si < int(song_->samples.size())) v.volume = song_->samples[static_cast<size_t>(si)].volume;
                    v.instrument = c.instrument;
                }
                if (c.volume <= 64) v.volume = c.volume;
            }
            const bool noted = c.note != 0;
            const bool inst = c.instrument != 0;
            if (c.vfx) apply(v, c.vfx, c.vparam, first, noted, inst);
            if (c.fx && !(first && c.fx == FX_NOTE_DELAY)) apply(v, c.fx, c.param, first, noted, inst);
            else updateStep(v);
        }
    }
    if (++tick_ >= std::max(1, speed_) + std::max(0, patDelay_)) {
        tick_ = 0;
        patDelay_ = 0;
        advanceRow();
    }
}

void Mixer::advanceRow() {
    if (!song_) return;
    int br = pendingBreak_;
    int jp = pendingJump_;
    pendingBreak_ = -1;
    pendingJump_ = -1;
    if (jp >= 0 || (br >= 0 && jp != -2)) loopSticky_ = 0;
    if (jp == -2) {
        row_ = std::max(0, br);
        return;
    }
    if (jp >= 0 || br >= 0) {
        if (!patternMode_) {
            int nextOrder = (jp >= 0) ? jp : (order_ + 1);
            if (!songLoop_ && (nextOrder >= song_->length ||
                (nextOrder >= 0 && nextOrder < int(visitedOrders_.size()) && visitedOrders_[nextOrder] != 0))) {
                playing_ = false;
                songEnded_ = true;
                return;
            }
            order_ = nextOrder;
            if (order_ >= song_->length) order_ = song_->restart;
            if (order_ >= 0 && order_ < int(visitedOrders_.size())) visitedOrders_[order_] = 1;
            row_ = std::max(0, br);
        } else {
            row_ = std::max(0, br);
        }
        const Pattern* p = currentPattern();
        if (p && row_ >= p->rows) row_ = 0;
        return;
    }
    ++row_;
    const Pattern* p = currentPattern();
    int rows = p ? p->rows : 64;
    if (row_ >= rows) {
        row_ = 0;
        if (!patternMode_) {
            int nextOrder = order_ + 1;
            if (!songLoop_ && (nextOrder >= song_->length ||
                (nextOrder >= 0 && nextOrder < int(visitedOrders_.size()) && visitedOrders_[nextOrder] != 0))) {
                playing_ = false;
                songEnded_ = true;
                return;
            }
            order_ = nextOrder;
            if (order_ >= song_->length) order_ = song_->restart;
            if (order_ >= 0 && order_ < int(visitedOrders_.size())) visitedOrders_[order_] = 1;
            if (loopSticky_ > 0) {
                const Pattern* next = currentPattern();
                const int nr = next ? next->rows : 64;
                row_ = std::min(loopSticky_, std::max(0, nr - 1));
                loopSticky_ = 0;
            }
        }
    }
}

float Mixer::voiceSample(Voice& v) {
    if (!v.active) return 0;
    if (v.sfPcm) {
        auto pull = [](const int16_t* pcm, int count, double& pos, int end, int a, int b, bool loop, float gain, double step) {
            if (!pcm || count < 2 || end <= 1) return 0.0f;
            if (pos < 0) pos = 0;
            if (loop && b > a + 1 && pos >= b) {
                const double span = double(b - a);
                pos = a + std::fmod(pos - a, span);
            }
            if (!loop && pos >= end - 1) return 0.0f;
            const int i0 = std::clamp(int(pos), 0, count - 1);
            int i1 = i0 + 1;
            if (i1 >= count) i1 = loop ? std::clamp(a, 0, count - 1) : i0;
            const float frac = float(pos - std::floor(pos));
            const float s = (pcm[i0] * (1.0f - frac) + pcm[i1] * frac) / 32768.0f;
            pos += step;
            return s * gain;
        };
        const float s0 = pull(v.sfPcm, v.sfCount, v.pos, v.sfEnd, v.sfLoopA, v.sfLoopB, v.sfLoop, v.sfGain, v.dir * v.step);
        float s1 = 0;
        if (v.sfPcm2)
            s1 = pull(v.sfPcm2, v.sfCount2, v.pos2, v.sfEnd2, v.sfA2, v.sfB2, v.sfLoop2, v.sfGain2, v.dir * v.step * v.step2Scale);
        const bool done0 = !v.sfLoop && v.pos >= v.sfEnd - 1;
        const bool done1 = !v.sfPcm2 || (!v.sfLoop2 && v.pos2 >= v.sfEnd2 - 1);
        if (done0 && done1) v.active = false;
        if (v.tremorMute) return 0;
        const int vol = std::clamp(v.volume + v.tremolo, 0, 64);
        const float mix = v.sfPcm2 ? (s0 + s1) * 0.5f : s0;
        return mix * (vol / 64.0f) * (global_ / 64.0f) * (v.envVol / 64.0f) * (v.fade / 65536.0f);
    }
    if (!song_ || v.sample < 0 || v.sample >= int(song_->samples.size())) return 0;
    const Sample& sm = song_->samples[static_cast<size_t>(v.sample)];
    const int n = int(sm.data.size());
    if (n <= 1) {
        v.active = false;
        return 0;
    }
    if (v.pos < 0) v.pos = 0;
    int i0 = int(v.pos);
    if (!sm.loop && i0 >= n - 1) {
        v.active = false;
        return 0;
    }
    if (sm.loop) {
        int a = std::clamp(sm.loopStart, 0, n - 1);
        int b = std::clamp(sm.loopEnd, a + 1, n);
        if (sm.pingpong) {
            if (v.dir > 0 && v.pos >= b) {
                v.pos = b - (v.pos - b);
                v.dir = -1;
            } else if (v.dir < 0 && v.pos <= a) {
                v.pos = a + (a - v.pos);
                v.dir = 1;
            }
        } else if (v.pos >= b) {
            double span = double(b - a);
            if (span < 1) span = 1;
            v.pos = a + std::fmod(v.pos - a, span);
        }
        i0 = std::clamp(int(v.pos), 0, n - 1);
    }
    int i1 = i0 + 1;
    if (i1 >= n) i1 = sm.loop ? std::max(0, sm.loopStart) : i0;
    float frac = float(v.pos - std::floor(v.pos));
    float s = sm.data[static_cast<size_t>(i0)] * (1.0f - frac) + sm.data[static_cast<size_t>(i1)] * frac;
    v.pos += v.dir * v.step;
    if (v.tremorMute) return 0;
    const int vol = std::clamp(v.volume + v.tremolo, 0, 64);
    const float env = v.envVol / 64.0f;
    const float rel = v.fade / 65536.0f;
    return s * (vol / 64.0f) * (global_ / 64.0f) * env * rel;
}

namespace {
int envAt(const Envelope& e, int frame) {
    if (e.pts.empty()) return 64;
    if (frame <= e.pts.front().frame) return std::clamp(e.pts.front().value, 0, 64);
    for (size_t i = 1; i < e.pts.size(); ++i) {
        const EnvPoint& a = e.pts[i - 1];
        const EnvPoint& b = e.pts[i];
        if (frame <= b.frame) {
            if (b.frame == a.frame) return std::clamp(b.value, 0, 64);
            return std::clamp(a.value + (b.value - a.value) * (frame - a.frame) / (b.frame - a.frame), 0, 64);
        }
    }
    return std::clamp(e.pts.back().value, 0, 64);
}
} // namespace

void Mixer::stepEnvelope(Voice& v) {
    if (!song_ || v.instrument < 1 || v.instrument > int(song_->instruments.size())) {
        v.envVol = 64;
        v.panFromEnv = false;
        return;
    }
    const Instrument& in = song_->instruments[static_cast<size_t>(v.instrument - 1)];
    auto advance = [](const Envelope& e, int& frame, bool keyOff) {
        if (e.pts.empty()) return;
        const int n = int(e.pts.size());
        const int sus = std::clamp(e.sustainPoint, 0, n - 1);
        if (e.sustain && !keyOff && frame >= e.pts[static_cast<size_t>(sus)].frame) {
            frame = e.pts[static_cast<size_t>(sus)].frame;
            return;
        }
        ++frame;
        if (e.loop && n > 1) {
            const int ls = std::clamp(e.loopStart, 0, n - 1);
            const int le = std::clamp(e.loopEnd, 0, n - 1);
            if (le > ls && frame >= e.pts[static_cast<size_t>(le)].frame) frame = e.pts[static_cast<size_t>(ls)].frame;
        }
    };
    const int frame = v.envFrame;
    if (in.vol.on && !in.vol.pts.empty()) v.envVol = envAt(in.vol, frame);
    else v.envVol = 64;
    if (in.pan.on && !in.pan.pts.empty()) {
        v.panFromEnv = true;
        v.envPan = envAt(in.pan, frame);
    } else {
        v.panFromEnv = false;
    }
    if (in.vol.on && !in.vol.pts.empty()) advance(in.vol, v.envFrame, v.keyOff);
    else if (in.pan.on && !in.pan.pts.empty()) advance(in.pan, v.envFrame, v.keyOff);
    if (v.keyOff) {
        const int drop = std::max(0, in.fadeOut) + std::max(0, v.release);
        if (drop > 0) {
            v.fade -= drop;
            if (v.fade <= 0) {
                v.fade = 0;
                v.active = false;
            }
        }
    }
    if (in.vibDepth > 0 && v.vibDepth == 0) {
        if (v.autoSweep < in.vibDepth) v.autoSweep += std::max(1, in.vibSweep);
        const int depth = std::min(in.vibDepth, std::max(1, v.autoSweep));
        v.autoVibPos = (v.autoVibPos + std::max(0, in.vibRate)) & 63;
        int s = kSine[v.autoVibPos & 31];
        if (v.autoVibPos & 32) s = -s;
        v.autoVib = s * depth / 64;
    } else {
        v.autoVib = 0;
    }
}

void Mixer::armLive(Voice& v, int note, int instrument, int sample) {
    if (v.active) pluginOff(v);
    v = Voice{};
    v.pan = 32;
    if (sample >= 0 && sample < int(song_->samples.size())) {
        const Sample& sm = song_->samples[static_cast<size_t>(sample)];
        v.pan = std::clamp(sm.pan, 0, 64);
        v.sample = sample;
        v.c4 = sm.c4freq > 0 ? sm.c4freq : 8363;
        v.volume = sm.volume > 0 ? sm.volume : 64;
        v.note = note;
        v.period = periodOf(v, note);
        v.pos = 0;
        v.dir = 1;
        v.active = !sm.data.empty();
        v.instrument = instrument;
        v.envFrame = 0;
        v.envVol = 64;
        v.fade = 65536;
        v.release = 0;
        v.keyOff = false;
        v.autoVib = 0;
        v.autoSweep = 0;
        updateStep(v);
        return;
    }
    trigger(v, note, instrument, false);
    if (v.active && v.volume <= 0) v.volume = 64;
}

void Mixer::releaseLive(Voice& v) {
    if (!v.active) return;
    if (pluginOff(v)) {
        v.active = false;
        v.keyOff = true;
        return;
    }
    int fadeOut = 0;
    if (song_ && v.instrument >= 1 && v.instrument <= int(song_->instruments.size()))
        fadeOut = song_->instruments[static_cast<size_t>(v.instrument - 1)].fadeOut;
    v.keyOff = true;
    if (fadeOut <= 0) v.release = 2048;
}

bool Mixer::anyLive() const {
    for (const auto& L : live_)
        if (L.v.active) return true;
    return false;
}

bool Mixer::anyVoice() const {
    for (const auto& v : voice_)
        if (v.active) return true;
    return false;
}

void Mixer::noteOn(int id, int note, int instrument, int sample) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!song_ || note <= 0 || note >= 254) return;
    for (auto& L : live_) {
        if (L.id != id) continue;
        armLive(L.v, note, instrument, sample);
        return;
    }
    if (live_.size() >= 16) live_.erase(live_.begin());
    Live L;
    L.id = id;
    armLive(L.v, note, instrument, sample);
    live_.push_back(std::move(L));
}

void Mixer::noteOff(int id) {
    std::lock_guard<std::mutex> lock(mu_);
    for (auto& L : live_)
        if (L.id == id) releaseLive(L.v);
}

void Mixer::setMeterChannel(int channel) {
    std::lock_guard<std::mutex> lock(mu_);
    meterCh_ = std::clamp(channel, 0, 63);
}

void Mixer::meters(float* out, int n) {
    std::lock_guard<std::mutex> lock(mu_);
    if (n > 64) n = 64;
    for (int i = 0; i < n; ++i) {
        out[i] = std::min(1.0f, vu_[i] * 1.75f);
        vu_[i] *= 0.86f;
        vuL_[i] *= 0.86f;
        vuR_[i] *= 0.86f;
    }
}

void Mixer::metersStereo(float* left, float* right, int n) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (n > 64) n = 64;
    for (int i = 0; i < n; ++i) {
        if (left) left[i] = std::min(1.0f, vuL_[i] * 1.75f);
        if (right) right[i] = std::min(1.0f, vuR_[i] * 1.75f);
    }
}

int Mixer::sampleFrame(int sample) const {
    std::lock_guard<std::mutex> lock(mu_);
    for (const auto& L : live_)
        if (L.v.active && L.v.sample == sample) return int(std::max(0.0, L.v.pos));
    for (const auto& v : voice_)
        if (v.active && v.sample == sample) return int(std::max(0.0, v.pos));
    return -1;
}

std::vector<int> Mixer::heldNotes(int instrFilter) const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<int> notes;
    for (const auto& v : voice_)
        if (v.active && v.note > 0 && v.note < 254 && !v.keyOff && (instrFilter <= 0 || v.instrument == instrFilter))
            notes.push_back(v.note);
    for (const auto& L : live_)
        if (L.v.active && L.v.note > 0 && L.v.note < 254 && !L.v.keyOff && (instrFilter <= 0 || L.v.instrument == instrFilter))
            notes.push_back(L.v.note);
    return notes;
}

void Mixer::render(int16_t* out, int frames, int rate) {
    std::lock_guard<std::mutex> lock(mu_);
    rate_ = std::max(8000, rate);
    const bool songOn = playing_ && song_;
    const bool voicesOn = anyVoice() || anyLive();
    if (songOn || voicesOn) tailFrames_ = std::max(tailFrames_, rate_ / 2);
    if (!songOn && !voicesOn && tailFrames_ <= 0) {
        std::memset(out, 0, static_cast<size_t>(frames) * 2 * sizeof(int16_t));
        for (int i = 0; i < frames; ++i) pushSpec(0);
        for (int i = 0; i < frames; i += 4) pushScope(0, 0, nullptr);
        return;
    }
    int chans = song_ ? std::min(64, song_->channels) : 0;
    if (int(busL_[0].size()) < frames) {
        for (int ch = 0; ch < 32; ++ch) {
            busL_[ch].assign(static_cast<size_t>(std::max(frames, 1)), 0.0f);
            busR_[ch].assign(static_cast<size_t>(std::max(frames, 1)), 0.0f);
        }
    }
    for (int ch = 0; ch < 32; ++ch) {
        std::fill_n(busL_[ch].begin(), frames, 0.0f);
        std::fill_n(busR_[ch].begin(), frames, 0.0f);
    }
    std::vector<float> extraL(static_cast<size_t>(frames), 0.0f), extraR(static_cast<size_t>(frames), 0.0f);
    if (songOn && usePt4_ && pt4Song_) {
        const int voices = std::min(32, pt4_voice_count(pt4Song_));
        chans = std::max(chans, voices);
        int done = 0;
        std::vector<int32_t> lr;
        std::vector<int32_t> tapBuf[32];
        while (done < frames) {
            const int chunk = std::min(frames - done, 4096);
            lr.assign(static_cast<size_t>(chunk) * 2, 0);
            int32_t* taps[32] = {};
            for (int v = 0; v < voices; ++v) {
                tapBuf[v].assign(static_cast<size_t>(chunk), 0);
                taps[v] = tapBuf[v].data();
            }
            const size_t got = pt4_render_tap(pt4Song_, lr.data(), taps, static_cast<size_t>(chunk), static_cast<unsigned>(rate_));
            const int nch = song_ ? song_->channels : 4;
            const float k = (nch >= 5 && nch <= 8) ? (1.0f / 16384.0f) : (1.0f / 8192.0f);
            for (int v = 0; v < voices; ++v) {
                float gl = 1.0f, gr = 1.0f;
                pt4_tap_gains(pt4Song_, v, &gl, &gr);
                for (int i = 0; i < static_cast<int>(got); ++i) {
                    const float s = static_cast<float>(tapBuf[v][static_cast<size_t>(i)]) * k;
                    busL_[v][static_cast<size_t>(done + i)] += s * gl;
                    busR_[v][static_cast<size_t>(done + i)] += s * gr;
                }
            }
            seconds_ += double(got) / double(rate_);
            done += chunk;
            if (got < static_cast<size_t>(chunk)) {
                if (!songLoop_ && !patternMode_) {
                    playing_ = false;
                    songEnded_ = true;
                }
                break;
            }
        }
        int ord = 0, r = 0;
        pt4_position(pt4Song_, &ord, &r);
        order_ = ord;
        row_ = r;
        if (!patternMode_ && song_ && ord >= 0 && ord < song_->length) pattern_ = song_->order[ord];
        pt4_get_timing(pt4Song_, &speed_, &bpm_);
        for (auto& L : live_) {
            if (!L.v.active) continue;
            for (int i = 0; i < frames; ++i) {
                float mono = voiceSample(L.v);
                float pan = std::clamp(L.v.panFromEnv ? L.v.envPan : L.v.pan, 0, 64) / 64.0f;
                const float l = mono * (1.0f - pan);
                const float rgt = mono * pan;
                const int dest = std::clamp(meterCh_, 0, 31);
                busL_[dest][static_cast<size_t>(i)] += l;
                busR_[dest][static_cast<size_t>(i)] += rgt;
            }
        }
    } else {
        if (song_) PluginHost::instance().applyRow(*song_, pattern_, row_);
        for (int i = 0; i < frames; ++i) {
            PluginHost::instance().setOffset(i);
            if (songOn) {
                if (carry_ <= 0) {
                    tick();
                    carry_ += double(rate_) * 2.5 / std::max(32, bpm_);   // the tempo of this tick (Fxx/Txx of the row count at once)
                }
                carry_ -= 1.0;
            }
            for (int ch = 0; ch < chans; ++ch) {
                Voice& v = voice_[ch];
                float mono = voiceSample(v);
                if (mono == 0.0f && !v.active) continue;
                float pan = std::clamp(v.panFromEnv ? v.envPan : v.pan, 0, 64) / 64.0f;
                const float l = mono * (1.0f - pan);
                const float r = mono * pan;
                if (ch < 32) {
                    busL_[ch][static_cast<size_t>(i)] += l;
                    busR_[ch][static_cast<size_t>(i)] += r;
                } else {
                    extraL[static_cast<size_t>(i)] += l;
                    extraR[static_cast<size_t>(i)] += r;
                }
            }
            if (!songOn && voicesOn) {
                const double liveTick = double(rate_) * 2.5 / std::max(32, bpm_);
                audCarry_ += 1.0;
                if (audCarry_ >= liveTick) {
                    audCarry_ -= liveTick;
                    for (int ch = 0; ch < chans; ++ch)
                        if (voice_[ch].active) stepEnvelope(voice_[ch]);
                    for (auto& L : live_)
                        if (L.v.active) stepEnvelope(L.v);
                }
            }
            for (auto& L : live_) {
                if (!L.v.active) continue;
                float mono = voiceSample(L.v);
                float pan = std::clamp(L.v.panFromEnv ? L.v.envPan : L.v.pan, 0, 64) / 64.0f;
                const float l = mono * (1.0f - pan);
                const float rgt = mono * pan;
                const int dest = std::clamp(meterCh_, 0, 31);
                busL_[dest][static_cast<size_t>(i)] += l;
                busR_[dest][static_cast<size_t>(i)] += rgt;
            }
            if (songOn) seconds_ += 1.0 / rate_;
        }
    }
    float* lp[32];
    float* rp[32];
    for (int ch = 0; ch < 32; ++ch) {
        lp[ch] = busL_[ch].data();
        rp[ch] = busR_[ch].data();
    }
    const int mixN = std::max(std::min(chans, 32), std::min(31, meterCh_) + 1);
    if (song_) PluginHost::instance().process(song_.get(), lp, rp, mixN, frames, pattern_, rate_);
    if (!songOn) pullFx();
    for (int ch = 0; ch < mixN && ch < 32; ++ch) {
        if (ins_[ch].type == 0) continue;
        for (int i = 0; i < frames; ++i) {
            float l = processInsert(ins_[ch], busL_[ch][static_cast<size_t>(i)]);
            float r = processInsert(insR_[ch], busR_[ch][static_cast<size_t>(i)]);
            if (ins_[ch].type == 8 && ins_[ch].outPan >= 0.0f) {
                const float m = 0.5f * (l + r);
                l = m * (1.0f - ins_[ch].outPan);
                r = m * ins_[ch].outPan;
            }
            busL_[ch][static_cast<size_t>(i)] = l;
            busR_[ch][static_cast<size_t>(i)] = r;
        }
    }
    if (song_) song_->ensureMixer();
    for (int i = 0; i < frames; ++i) {
        float left = extraL[static_cast<size_t>(i)];
        float right = extraR[static_cast<size_t>(i)];
        float tracks[32] = {};
        for (int ch = 0; ch < mixN; ++ch) {
            float vol = 1.0f, pan = 0.5f;
            if (song_ && ch < int(song_->strips.size())) {
                vol = std::clamp(song_->strips[static_cast<size_t>(ch)].volume, 0.0f, 1.0f);
                pan = std::clamp(song_->strips[static_cast<size_t>(ch)].pan, 0.0f, 1.0f);
            }
            const float lg = vol * std::min(1.0f, (1.0f - pan) * 2.0f);
            const float rg = vol * std::min(1.0f, pan * 2.0f);
            const bool muted = (ch >= 0 && ch < 64 && chMute_[ch]) || (soloCh_ >= 0 && ch != soloCh_);
            const float muteGain = muted ? 0.0f : 1.0f;
            const float l = busL_[ch][static_cast<size_t>(i)] * lg * muteGain;
            const float r = busR_[ch][static_cast<size_t>(i)] * rg * muteGain;
            tracks[ch] = 0.5f * (l + r);
            vu_[ch] = std::max(vu_[ch], std::fabs(tracks[ch]));
            vuL_[ch] = std::max(vuL_[ch], std::fabs(l));
            vuR_[ch] = std::max(vuR_[ch], std::fabs(r));
            left += l;
            right += r;
        }
        applyMaster(left, right);
        if (!songOn && !voicesOn) {
            if (std::fabs(left) > 1e-5f || std::fabs(right) > 1e-5f) tailFrames_ = std::max(tailFrames_, rate_ / 2);
            else if (tailFrames_ > 0) --tailFrames_;
        }
        left = std::clamp(left * master_, -1.0f, 1.0f);
        right = std::clamp(right * master_, -1.0f, 1.0f);
        out[i * 2] = int16_t(left * 32767.0f);
        out[i * 2 + 1] = int16_t(right * 32767.0f);
        pushSpec(0.5f * (left + right));
        if ((scopeDec_++ & 3) == 0) pushScope(left, right, tracks);
    }
}

namespace {

struct FxInit {
    int a, b, c;
};
const FxInit kFxInit[14] = {
    {64, 30, 100}, {55, 20, 100}, {40, 18, 100}, {50, 45, 100}, {40, 60, 85}, {45, 40, 35}, {25, 55, 40},
    {35, 65, 100}, {28, 80, 50},  {22, 75, 45},  {18, 65, 55},  {30, 80, 70},  {60, 35, 28},  {50, 45, 40},
};

} // namespace

void Mixer::assignInsert(int channel, int type, int a, int b, int c, int d, int e) {
    if (channel < 0 || channel >= 32) return;
    const int next = std::clamp(type, 0, 13);
    auto applyTo = [&](InsertState& s) {
        if (next != s.type) {
            s.z1 = s.z2 = s.z3 = s.z4 = s.ph = 0;
            s.lfo = 0;
            s.built = -1;
            s.echo.clear();
            s.echoPos = 0;
            for (int i = 0; i < 4; ++i) {
                s.combLp[i] = 0;
                s.combPos[i] = 0;
            }
        }
        s.type = next;
        s.a = std::clamp(a, 0, 100);
        s.b = std::clamp(b, 0, 100);
        s.c = std::clamp(c, 0, 100);
        s.d = std::clamp(d, 0, 100);
        s.e = std::clamp(e, 0, 100);
    };
    applyTo(ins_[channel]);
    applyTo(insR_[channel]);
}

void Mixer::setInsert(int channel, int type, int a, int b, int c) {
    std::lock_guard<std::mutex> lock(mu_);
    assignInsert(channel, type, a, b, c);
}

int builtinTypeOf(const std::string& path) {
    if (path.rfind("builtin:", 0) != 0) return 0;
    int v = 0;
    for (size_t i = 8; i < path.size(); ++i) {
        const char c = path[i];
        if (c < '0' || c > '9') break;
        v = v * 10 + (c - '0');
    }
    return std::clamp(v, 0, 13);
}

void Mixer::pullFx() {
    if (!song_) return;
    const Pattern* p = currentPattern();
    const int chans = std::min(32, song_->channels);
    for (int ch = 0; ch < chans; ++ch) {
        const bool laneOn = p && ch < int(p->fx.size()) && !p->fx[static_cast<size_t>(ch)].a.empty() &&
                            p->fx[static_cast<size_t>(ch)].type != 0;
        if (laneOn) {
            const FxLane& lane = p->fx[static_cast<size_t>(ch)];
            const int r = std::clamp(row_, 0, int(lane.a.size()) - 1);
            const int b = r < int(lane.b.size()) ? lane.b[static_cast<size_t>(r)] : 30;
            const int c = r < int(lane.c.size()) ? lane.c[static_cast<size_t>(r)] : 100;
            assignInsert(ch, lane.type, lane.a[static_cast<size_t>(r)], b, c);
            continue;
        }
        int type = 0, a = 64, b = 30, c = 50, d = 50, e = 80;
        if (ch < int(song_->strips.size())) {
            for (const PlugSlot& slot : song_->strips[static_cast<size_t>(ch)].fx) {
                const int kind = builtinTypeOf(slot.path);
                if (!kind) continue;
                type = kind;
                if (slot.params.size() >= 1) a = std::clamp(int(slot.params[0]), 0, 100);
                if (slot.params.size() >= 2) b = std::clamp(int(slot.params[1]), 0, 100);
                if (slot.params.size() >= 3) c = std::clamp(int(slot.params[2]), 0, 100);
                if (slot.params.size() >= 4) d = std::clamp(int(slot.params[3]), 0, 100);
                if (slot.params.size() >= 5) e = std::clamp(int(slot.params[4]), 0, 100);
                break;
            }
        }
        assignInsert(ch, type, a, b, c, d, e);
    }
}

void Mixer::applyMaster(float& left, float& right) {
    const MasterBus& m = masterBus_;
    const int cap = std::max(256, rate_ / 2);
    if (int(mastDelayL_.size()) != cap) {
        mastDelayL_.assign(static_cast<size_t>(cap), 0.0f);
        mastDelayR_.assign(static_cast<size_t>(cap), 0.0f);
        mastRevL_.assign(static_cast<size_t>(cap), 0.0f);
        mastRevR_.assign(static_cast<size_t>(cap), 0.0f);
        mastPos_ = 0;
    }
    if (m.eqOn) {
        static constexpr float kFreqs[10] = {31.0f, 62.0f, 125.0f, 250.0f, 500.0f, 1000.0f, 2000.0f, 4000.0f, 8000.0f, 16000.0f};
        const float sr = float(std::max(8000, rate_));
        for (int b = 0; b < 10; ++b) {
            const float db = (std::clamp(m.eq10[b], 0.0f, 1.0f) - 0.5f) * 24.0f;
            if (std::fabs(db) < 0.05f) continue;
            const float A = std::pow(10.0f, db / 40.0f);
            const float w0 = 6.2831853f * std::min(kFreqs[b], sr * 0.45f) / sr;
            const float alpha = std::sin(w0) / (2.0f * 1.4f);
            const float c = std::cos(w0);
            const float a0 = 1.0f + alpha / A;
            const float b0 = (1.0f + alpha * A) / a0;
            const float b1 = (-2.0f * c) / a0;
            const float b2 = (1.0f - alpha * A) / a0;
            const float a1 = (-2.0f * c) / a0;
            const float a2 = (1.0f - alpha / A) / a0;
            const float yL = b0 * left + mastEqZ1L_[b];
            mastEqZ1L_[b] = b1 * left - a1 * yL + mastEqZ2L_[b];
            mastEqZ2L_[b] = b2 * left - a2 * yL;
            left = std::isfinite(yL) ? yL : (mastEqZ1L_[b] = mastEqZ2L_[b] = 0.0f);
            const float yR = b0 * right + mastEqZ1R_[b];
            mastEqZ1R_[b] = b1 * right - a1 * yR + mastEqZ2R_[b];
            mastEqZ2R_[b] = b2 * right - a2 * yR;
            right = std::isfinite(yR) ? yR : (mastEqZ1R_[b] = mastEqZ2R_[b] = 0.0f);
        }
    }
    const float hp = std::clamp(m.hpf, 0.0f, 1.0f);
    mastHpL_ += (left - mastHpL_) * (0.004f + hp * 0.08f);
    mastHpR_ += (right - mastHpR_) * (0.004f + hp * 0.08f);
    if (m.filterOn) {
        left = left * (1.0f - hp) + (left - mastHpL_) * hp;
        right = right * (1.0f - hp) + (right - mastHpR_) * hp;
    }

    const int dly = std::clamp(int(cap * (0.08f + m.delay * 0.85f)), 1, cap - 1);
    const int rev = std::clamp(int(cap * (0.2f + m.room * 0.75f)), 1, cap - 1);
    int dRead = mastPos_ - dly;
    int rRead = mastPos_ - rev;
    if (dRead < 0) dRead += cap;
    if (rRead < 0) rRead += cap;
    const float dL = mastDelayL_[static_cast<size_t>(dRead)];
    const float dR = mastDelayR_[static_cast<size_t>(dRead)];
    const float rL = mastRevL_[static_cast<size_t>(rRead)];
    const float rR = mastRevR_[static_cast<size_t>(rRead)];
    const size_t at = static_cast<size_t>(mastPos_);
    mastDelayL_[at] = std::clamp(left + dL * m.delayFb * 0.65f, -2.0f, 2.0f);
    mastDelayR_[at] = std::clamp(right + dR * m.delayFb * 0.65f, -2.0f, 2.0f);
    mastRevL_[at] = std::clamp(left * 0.4f + rR * (0.25f + m.room * 0.45f), -2.0f, 2.0f);
    mastRevR_[at] = std::clamp(right * 0.4f + rL * (0.25f + m.room * 0.45f), -2.0f, 2.0f);
    if (++mastPos_ >= cap) mastPos_ = 0;
    if (m.delayOn) {
        left = left * (1.0f - m.delayWet) + dL * m.delayWet;
        right = right * (1.0f - m.delayWet) + dR * m.delayWet;
    }
    if (m.revOn) {
        left += rL * m.revWet;
        right += rR * m.revWet;
    }

    const float peak = std::max(std::fabs(left), std::fabs(right));
    mastEnv_ += (peak - mastEnv_) * (peak > mastEnv_ ? 0.25f : 0.003f);
    const float thresh = 0.08f + m.thresh * 0.9f;
    if (m.compOn && mastEnv_ > thresh && m.ratio > 0.001f) {
        const float over = mastEnv_ / thresh;
        const float comp = 1.0f / (1.0f + (over - 1.0f) * m.ratio * 4.0f);
        left *= comp;
        right *= comp;
    }
    if (m.widthOn) {
        const float mid = 0.5f * (left + right);
        const float side = 0.5f * (left - right) * (std::clamp(m.width, 0.0f, 1.0f) * 2.0f);
        left = mid + side;
        right = mid - side;
    }
    if (m.warmOn && m.warm > 0.001f) {
        const float drive = 1.0f + std::clamp(m.warm, 0.0f, 1.0f) * 2.5f;
        const float mixW = std::clamp(m.warm, 0.0f, 1.0f) * 0.65f;
        left = left * (1.0f - mixW) + std::tanh(left * drive) / std::tanh(drive) * mixW;
        right = right * (1.0f - mixW) + std::tanh(right * drive) / std::tanh(drive) * mixW;
    }
    for (int s = 0; s < 4; ++s) {
        if (mastSlotL_[s].type > 0) {
            std::swap(ins_[31], mastSlotL_[s]);
            left = applyInsert(31, left);
            std::swap(ins_[31], mastSlotL_[s]);
            std::swap(ins_[30], mastSlotR_[s]);
            right = applyInsert(30, right);
            std::swap(ins_[30], mastSlotR_[s]);
        }
    }
    if (m.limitOn) {
        const float ceil = 0.25f + m.limit * 0.75f;
        left = std::tanh(left / ceil) * ceil;
        right = std::tanh(right / ceil) * ceil;
    }
    left *= m.volume;
    right *= m.volume;
}

void Mixer::pushLive(int pattern, int channel) {
    if (!song_ || channel < 0 || channel >= 32) return;
    if (pattern < 0 || pattern >= int(song_->patterns.size())) return;
    int live = pattern_;
    if (!patternMode_) {
        live = (order_ >= 0 && order_ < song_->length) ? song_->order[order_] : -1;
    }
    if (playing_ && live != pattern) return;
    const Pattern& p = song_->patterns[static_cast<size_t>(pattern)];
    if (channel >= int(p.fx.size())) return;
    const FxLane& lane = p.fx[static_cast<size_t>(channel)];
    if (lane.a.empty()) return;
    const int r = std::clamp(playing_ ? row_ : 0, 0, int(lane.a.size()) - 1);
    const int b = r < int(lane.b.size()) ? lane.b[static_cast<size_t>(r)] : 30;
    const int c = r < int(lane.c.size()) ? lane.c[static_cast<size_t>(r)] : 100;
    assignInsert(channel, lane.type, lane.a[static_cast<size_t>(r)], b, c);
}

Mixer::FxCurve Mixer::fxCurve(int pattern, int channel) const {
    std::lock_guard<std::mutex> lock(mu_);
    FxCurve out;
    if (!song_ || pattern < 0 || pattern >= int(song_->patterns.size())) return out;
    const Pattern& p = song_->patterns[static_cast<size_t>(pattern)];
    if (channel < 0 || channel >= int(p.fx.size())) return out;
    const FxLane& lane = p.fx[static_cast<size_t>(channel)];
    out.type = lane.type;
    out.a = lane.a;
    out.b = lane.b;
    out.c = lane.c;
    return out;
}

void Mixer::fxTypes(int pattern, int count, int* types) const {
    std::lock_guard<std::mutex> lock(mu_);
    for (int i = 0; i < count; ++i) types[i] = 0;
    if (!song_ || !types || pattern < 0 || pattern >= int(song_->patterns.size())) return;
    const Pattern& p = song_->patterns[static_cast<size_t>(pattern)];
    const int n = std::min(count, int(p.fx.size()));
    for (int i = 0; i < n; ++i) types[i] = p.fx[static_cast<size_t>(i)].type;
}

void Mixer::setFxType(int pattern, int channel, int type) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!song_ || pattern < 0 || pattern >= int(song_->patterns.size())) return;
    if (channel < 0 || channel >= song_->channels) return;
    type = std::clamp(type, 0, 13);
    Pattern& p = song_->patterns[static_cast<size_t>(pattern)];
    FxLane& lane = p.lane(channel);
    if (lane.type == type && !lane.a.empty()) return;
    lane.type = uint8_t(type);
    const FxInit def = kFxInit[type];
    lane.a.assign(static_cast<size_t>(p.rows), uint8_t(def.a));
    lane.b.assign(static_cast<size_t>(p.rows), uint8_t(def.b));
    lane.c.assign(static_cast<size_t>(p.rows), uint8_t(def.c));
    pushLive(pattern, channel);
}

void Mixer::shiftFx(int pattern, int channel, int knob, int row, int value) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!song_ || pattern < 0 || pattern >= int(song_->patterns.size())) return;
    if (channel < 0 || channel >= song_->channels || knob < 0 || knob > 2) return;
    Pattern& p = song_->patterns[static_cast<size_t>(pattern)];
    FxLane& lane = p.lane(channel);
    std::vector<uint8_t>& v = knob == 0 ? lane.a : (knob == 1 ? lane.b : lane.c);
    if (v.empty()) return;
    row = std::clamp(row, 0, int(v.size()) - 1);
    value = std::clamp(value, 0, 100);
    const int delta = value - int(v[static_cast<size_t>(row)]);
    if (delta != 0) {
        for (uint8_t& s : v) s = uint8_t(std::clamp(int(s) + delta, 0, 100));
    }
    pushLive(pattern, channel);
}

void Mixer::paintFx(int pattern, int channel, int knob, int row0, int row1, int v0, int v1) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!song_ || pattern < 0 || pattern >= int(song_->patterns.size())) return;
    if (channel < 0 || channel >= song_->channels || knob < 0 || knob > 2) return;
    Pattern& p = song_->patterns[static_cast<size_t>(pattern)];
    FxLane& lane = p.lane(channel);
    std::vector<uint8_t>& v = knob == 0 ? lane.a : (knob == 1 ? lane.b : lane.c);
    if (v.empty()) return;
    row0 = std::clamp(row0, 0, int(v.size()) - 1);
    row1 = std::clamp(row1, 0, int(v.size()) - 1);
    v0 = std::clamp(v0, 0, 100);
    v1 = std::clamp(v1, 0, 100);
    const int span = std::abs(row1 - row0);
    const int step = row1 >= row0 ? 1 : -1;
    for (int i = 0; i <= span; ++i) {
        const int row = row0 + step * i;
        const int val = span == 0 ? v1 : v0 + (v1 - v0) * i / span;
        v[static_cast<size_t>(row)] = uint8_t(std::clamp(val, 0, 100));
    }
    pushLive(pattern, channel);
}

Mixer::Insert Mixer::insert(int channel) const {
    std::lock_guard<std::mutex> lock(mu_);
    Insert out;
    if (channel < 0 || channel >= 32) return out;
    out.type = ins_[channel].type;
    out.a = ins_[channel].a;
    out.b = ins_[channel].b;
    out.c = ins_[channel].c;
    return out;
}

void Mixer::designInsert(InsertState& s, float knob, float qKnob, int kind) {
    const float sr = float(std::max(8000, rate_));
    float cutoff = 70.0f * std::pow(90.0f, std::clamp(knob, 0.0f, 1.0f));
    cutoff = std::clamp(cutoff, 40.0f, sr * 0.45f);
    const float q = std::clamp(qKnob, 0.4f, 12.0f);
    const float w = 6.2831853f * cutoff / sr;
    const float cw = std::cos(w);
    const float sw = std::sin(w);
    const float alpha = sw / (2.0f * q);
    const float a0 = 1.0f + alpha;
    if (kind == 2) {
        s.b0 = ((1.0f + cw) * 0.5f) / a0;
        s.b1 = -(1.0f + cw) / a0;
        s.b2 = s.b0;
    } else if (kind == 3) {
        s.b0 = alpha / a0;
        s.b1 = 0;
        s.b2 = -s.b0;
    } else {
        s.b0 = ((1.0f - cw) * 0.5f) / a0;
        s.b1 = (1.0f - cw) / a0;
        s.b2 = s.b0;
    }
    s.a1 = (-2.0f * cw) / a0;
    s.a2 = (1.0f - alpha) / a0;
    s.built = s.type * 100000 + kind * 10000 + int(knob * 100.0f) * 100 + int(qKnob * 10.0f);
}

float Mixer::applyInsert(int channel, float x) {
    if (channel < 0 || channel >= 32) return x;
    return processInsert(ins_[channel], x);
}

float Mixer::processInsert(InsertState& s, float x) {
    s.outPan = -1.0f;
    if (s.type == 0) return x;
    const float sr = float(std::max(8000, rate_));
    auto lfo = [&](float hz) {
        s.lfo += hz / sr;
        if (s.lfo >= 1.0f) s.lfo -= 1.0f;
        return std::sin(s.lfo * 6.2831853f);
    };
    auto biq = [&](float in, float knob, float q, int kind) {
        const int key = s.type * 100000 + kind * 10000 + int(knob * 100.0f) * 100 + int(q * 10.0f);
        if (s.built != key) designInsert(s, knob, q, kind);
        const float y = s.b0 * in + s.z1;
        s.z1 = s.b1 * in - s.a1 * y + s.z2;
        s.z2 = s.b2 * in - s.a2 * y;
        if (!std::isfinite(y)) {
            s.z1 = s.z2 = 0;
            return 0.0f;
        }
        return std::clamp(y, -2.0f, 2.0f);
    };
    auto mix = [&](float dry, float wet, int mp) {
        const float m = std::clamp(mp, 0, 100) / 100.0f;
        return dry * (1.0f - m) + wet * m;
    };
    if (s.type >= 1 && s.type <= 3) {
        const float q = 0.6f + (s.b / 100.0f) * 6.0f;
        const float drv = 1.0f + (s.c / 100.0f) * 2.5f;
        const float f = biq(std::tanh(x * drv) / std::tanh(drv), s.a / 100.0f, q, s.type);
        return mix(x, f, s.d);
    }
    if (s.type == 4) {
        const float gain = 1.0f + (s.a / 100.0f) * 14.0f;
        const float asym = (s.c - 50) / 100.0f * 0.4f;
        const float lvl = 0.4f + (s.d / 100.0f) * 1.0f;
        const float sat = std::tanh((x + asym) * gain) - std::tanh(asym * gain);
        return mix(x, biq(sat * lvl, s.b / 100.0f, 0.7f, 1), s.e);
    }
    if (s.type == 7) {
        const float raw = lfo(0.15f + (s.a / 100.0f) * 10.0f);
        const float shape = (s.c >= 50) ? (raw >= 0.0f ? 1.0f : -1.0f) : raw;
        const float mod = 1.0f - (s.b / 100.0f) * (0.5f + 0.5f * shape);
        return mix(x, x * mod, s.d);
    }
    if (s.type == 8) {
        const float raw = lfo(0.05f + (s.a / 100.0f) * 6.0f);
        const float swing = (s.d >= 50) ? (2.0f / 3.14159f) * std::asin(raw) : raw;
        s.outPan = std::clamp(s.c / 100.0f + swing * (s.b / 100.0f) * 0.5f, 0.0f, 1.0f);
        return x;
    }
    if (s.type == 9) {
        const float sweep = 0.5f + 0.5f * lfo(0.05f + (s.a / 100.0f) * 5.0f);
        const float center = 0.12f + (s.d / 100.0f) * 0.35f;
        const float g = center + sweep * (0.12f + (s.b / 100.0f) * 0.52f);
        const float fb = (s.c / 100.0f) * 0.72f;
        auto ap = [](float in, float& z, float coeff) {
            const float y = -coeff * in + z;
            z = in + coeff * y;
            return y;
        };
        float y = std::tanh(x + s.ph * fb);
        y = ap(y, s.z1, g);
        y = ap(y, s.z2, g);
        y = ap(y, s.z3, g);
        y = ap(y, s.z4, g);
        s.ph = std::clamp(y, -2.0f, 2.0f);
        return mix(x, 0.5f * (x + s.ph), s.e);
    }
    if (s.type == 11) {
        const float sweep = 0.5f + 0.5f * lfo(0.08f + (s.a / 100.0f) * 7.0f);
        const float depth = s.b / 100.0f;
        const float base = 0.10f + (s.d / 100.0f) * 0.65f;
        const float knob = std::clamp(base + depth * (sweep - 0.5f) * 0.85f, 0.05f, 0.95f);
        const float q = 0.8f + (s.c / 100.0f) * 8.0f;
        return mix(x, biq(x, knob, q, 3), s.e);
    }
    if (s.type == 12) {
        if (s.echo.size() != 8000) s.echo.assign(8000, 0.0f);
        const float damp = (s.b / 100.0f) * 0.75f;
        const float fb = 0.35f + (s.d / 100.0f) * 0.45f;
        const int pre = int((s.c / 100.0f) * 180.0f);
        float wet = 0;
        for (int i = 0; i < 4; ++i) {
            const int len = std::clamp(480 + s.a * 14 - i * (23 + pre / 8), 200, 1990);
            int& pos = s.combPos[i];
            if (pos >= len) pos = 0;
            const int at = i * 2000 + pos;
            const float delayed = s.echo[static_cast<size_t>(at)];
            s.combLp[i] = delayed * (1.0f - damp) + s.combLp[i] * damp;
            s.echo[static_cast<size_t>(at)] = std::clamp(x + s.combLp[i] * fb, -1.4f, 1.4f);
            wet += delayed;
            pos = (pos + 1) % len;
        }
        return mix(x, wet * 0.25f, s.e);
    }
    const int n = 24000;
    if (int(s.echo.size()) != n) {
        s.echo.assign(static_cast<size_t>(n), 0.0f);
        s.echoPos = 0;
    }
    auto tap = [&](float delay) {
        delay = std::clamp(delay, 1.0f, float(n - 2));
        float at = float(s.echoPos) - delay;
        while (at < 0.0f) at += float(n);
        const int i0 = int(at) % n;
        const int i1 = (i0 + 1) % n;
        const float f = at - std::floor(at);
        return s.echo[static_cast<size_t>(i0)] * (1.0f - f) + s.echo[static_cast<size_t>(i1)] * f;
    };
    auto write = [&](float v) {
        s.echo[static_cast<size_t>(s.echoPos)] = std::clamp(v, -1.5f, 1.5f);
        s.echoPos = (s.echoPos + 1) % n;
    };
    if (s.type == 13) {
        const float ms = 30.0f + (s.a / 100.0f) * 380.0f;
        const int taps = 2 + int((s.b / 100.0f) * 4.0f);
        const float decay = 0.35f + (s.c / 100.0f) * 0.50f;
        float wet = 0.0f;
        for (int i = 1; i <= taps; ++i)
            wet += tap(ms * 0.001f * sr * float(i)) * std::pow(decay, float(i - 1));
        wet = biq(wet / float(taps), 1.0f - (s.d / 100.0f) * 0.65f, 0.7f, 1);
        write(x);
        return mix(x, wet, s.e);
    }
    if (s.type == 6) {
        const float wob = lfo(0.05f + (s.a / 100.0f) * 3.5f);
        const float depth = 40.0f + (s.b / 100.0f) * (sr * 0.012f);
        const float base = sr * (0.004f + (s.c / 100.0f) * 0.020f);
        const float spread = 1.2f + (s.d / 100.0f) * 0.8f;
        const float wet = 0.5f * (tap(base + depth * (0.5f + 0.5f * wob)) + tap(base * spread + depth * (0.5f - 0.5f * wob)));
        write(x);
        return mix(x, wet, s.e);
    }
    if (s.type == 10) {
        const float wob = lfo(0.04f + (s.a / 100.0f) * 4.0f);
        const float baseDly = 10.0f + (s.d / 100.0f) * 80.0f;
        const float delay = baseDly + (s.b / 100.0f) * (sr * 0.006f) * (0.5f + 0.5f * wob);
        const float delayed = tap(delay);
        const float fb = (s.c / 100.0f) * 0.78f;
        write(std::tanh(x + delayed * fb));
        return mix(x, delayed, s.e);
    }
    const float ms = 8.0f + (s.a / 100.0f) * 480.0f;
    const float delayed = tap(ms * 0.001f * sr);
    const float fb = (s.b / 100.0f) * 0.82f;
    const float damped = biq(delayed, 1.0f - (s.c / 100.0f) * 0.7f, 0.7f, 1);
    write(std::tanh(x + damped * fb));
    return mix(x, damped, s.e);
}

} // namespace pt4x
