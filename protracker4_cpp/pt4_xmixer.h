#pragma once
// Tick-based mixer for the songs loaded by loadModule.
// render() is what the audio callback calls; the UI calls the other methods
// from the main thread. One mutex covers both.

#include "pt4_xsong.h"

#include <array>
#include <cstdint>
#include <mutex>
#include <vector>

struct pt4_song;

namespace pt4x {

class Mixer {
public:
    ~Mixer();
    void setSong(std::shared_ptr<Song> song);
    // UI edits of the song while the callback may be reading it.
    template <class Fn>
    void editSong(Fn&& fn) {
        std::lock_guard<std::mutex> lock(mu_);
        fn();
    }
    void playSong(int order = 0, int row = 0);
    void playPattern(int pattern, int row = 0);
    void stop();
    bool playing() const;
    void setSongLoop(bool loop);
    bool songEnded() const;
    int row() const;
    int orderIndex() const;
    int patternIndex() const;
    int bpm() const;
    int speed() const;
    double seconds() const;
    void setBpm(int bpm);
    void setSpeed(int speed);
    void setMaster(float gain);
    float master() const;
    // Song-wide stereo bus. Knobs are 0..1. Defaults leave the mix close to dry.
    struct MasterBus {
        float delay = 0.28f, delayFb = 0.35f, delayWet = 0.0f;
        float room = 0.35f, revWet = 0.0f;
        float thresh = 1.0f, ratio = 0.0f;
        float hpf = 0.0f;
        float low = 0.5f, mid = 0.5f, high = 0.5f;
        float eq10[10] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
        float width = 0.5f, warm = 0.0f;
        float limit = 1.0f, volume = 1.0f;
        bool delayOn = false, revOn = false, compOn = false, filterOn = false, eqOn = false, limitOn = false;
        bool widthOn = false, warmOn = false;
    };
    void setMasterBus(const MasterBus& bus);
    MasterBus masterBus() const;
    void setMasterSlots(const std::array<PlugSlot, 4>& slots);
    void setSoloChannel(int channel);
    int soloChannel() const;
    void toggleMuteChannel(int channel);
    bool isChannelMuted(int channel) const;
    int activeVoices() const;
    // Play one note from the keyboard or the on-screen piano without starting the song.
    // `id` keeps each held key (or the mouse) on its own voice. sample < 0 uses the instrument map.
    void noteOn(int id, int note, int instrument, int sample);
    void noteOff(int id);
    std::vector<int> heldNotes(int instrFilter = -1) const;
    // Peak level of each channel, 0..1, then a short decay. Keyboard notes light meterChannel.
    void meters(float* out, int n);
    // Post-pan peaks, 0..1. Read only; meters() is what decays them.
    void metersStereo(float* left, float* right, int n) const;
    void setMeterChannel(int channel);
    // Frame inside the sample that is sounding now, or -1. Keyboard notes win over the song.
    int sampleFrame(int sample) const;
    // Chronological waveforms. left/right are the master, track[] is one scope per channel.
    struct ScopeSet {
        std::vector<float> left;
        std::vector<float> right;
        std::vector<float> track[32];
    };
    ScopeSet scopes() const;
    // Newest master samples, oldest first. Used by the scrolling spectrum.
    std::vector<float> masterWindow() const;

    // Insert rack. type 0 is off, 1..13 are the classic effects (13 is echo). a, b and c are 0..100.
    // The curves live on the pattern, one lane per track, one value per row.
    struct Insert {
        int type = 0;
        int a = 64;
        int b = 20;
        int c = 40;
    };
    struct FxCurve {
        int type = 0;
        std::vector<uint8_t> a, b, c;
    };
    void setInsert(int channel, int type, int a, int b, int c);
    Insert insert(int channel) const;
    FxCurve fxCurve(int pattern, int channel) const;
    void fxTypes(int pattern, int count, int* types) const;
    void setFxType(int pattern, int channel, int type);
    void shiftFx(int pattern, int channel, int knob, int row, int value);
    void paintFx(int pattern, int channel, int knob, int row0, int row1, int v0, int v1);

    // Interleaved stereo int16. `rate` is the device sample rate.
    void render(int16_t* interleaved, int frames, int rate);

private:
    struct Voice {
        int sample = -1;
        double pos = 0;
        double step = 0;
        int dir = 1;
        int volume = 0;
        int pan = 32;
        int note = 0;
        int instrument = 0;
        double period = 0;
        double portaTarget = 0;
        double c4 = 8363;
        int rel = 0;
        int fine = 0;
        bool active = false;
        bool keyOff = false;
        int vibPos = 0;
        int vibSpeed = 0;
        int vibDepth = 0;
        int vibWave = 0;
        bool vibOn = false;
        int tremPos = 0;
        int tremSpeed = 0;
        int tremDepth = 0;
        int tremWave = 0;
        bool tremOn = false;
        int tremolo = 0;
        int tremorParam = 0;
        int tremorPos = 0;
        bool tremorMute = false;
        int arp = 0;
        int arpNote = 0;
        int volSlide = 0;
        int tempoSlide = 0;   // IT T0x / T1x memory (T00 = last one)
        int portaUp = 0;
        int portaDn = 0;
        int toneSpeed = 0;
        int retrig = 0;
        int retrigVol = 0;
        int offset = 0;
        int envFrame = 0;
        int envVol = 64;
        int envPan = 32;
        bool panFromEnv = false;
        int fade = 65536;
        int release = 0;
        int autoVib = 0;
        int autoVibPos = 0;
        int autoSweep = 0;
        int noteDelay = -1;
        Cell delayed{};
        int loopRow = 0;
        int loopCount = 0;
        const int16_t* sfPcm = nullptr;
        int sfStart = 0, sfEnd = 0, sfLoopA = 0, sfLoopB = 0, sfCount = 0;
        bool sfLoop = false;
        float sfGain = 1;
        const int16_t* sfPcm2 = nullptr;
        int sfStart2 = 0, sfEnd2 = 0, sfA2 = 0, sfB2 = 0, sfCount2 = 0;
        bool sfLoop2 = false;
        float sfGain2 = 1;
        double pos2 = 0;
        double step2Scale = 1;
    };

    void resetVoices();
    void start(bool patternMode, int pattern, int order, int row = 0);
    void tick();
    void stepEnvelope(Voice& v);
    void advanceRow();
    void trigger(Voice& v, int note, int instrument, bool porta);
    bool pluginOff(Voice& v);
    void apply(Voice& v, uint8_t fx, uint8_t param, bool firstTick, bool hasNote = false, bool hasIns = false);
    double periodOf(const Voice& v, int note) const;
    double freqOf(const Voice& v, double period) const;
    void updateStep(Voice& v);
    const Pattern* currentPattern() const;
    float voiceSample(Voice& v);
    struct InsertState {
        int type = 0;
        int a = 64;
        int b = 20;
        int c = 40;
        int d = 50;
        int e = 80;
        int built = -1;
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        float z1 = 0, z2 = 0, z3 = 0, z4 = 0, ph = 0;
        float lfo = 0;
        float outPan = -1;
        float combLp[4] = {};
        int combPos[4] = {};
        std::vector<float> echo;
        int echoPos = 0;
    };
    InsertState ins_[32];
    InsertState insR_[32];
    void assignInsert(int channel, int type, int a, int b, int c, int d = 50, int e = 80);
    void pullFx();
    void pushLive(int pattern, int channel);
    void designInsert(InsertState& s, float knob, float qKnob, int kind);
    float processInsert(InsertState& s, float x);
    float applyInsert(int channel, float x);

    mutable std::mutex mu_;
    std::shared_ptr<Song> song_;
    struct Live {
        int id = 0;
        Voice v;
    };
    void armLive(Voice& v, int note, int instrument, int sample);
    void releaseLive(Voice& v);
    bool anyLive() const;
    bool anyVoice() const;
    int tailFrames_ = 0;

    Voice voice_[64];
    std::vector<Live> live_;
    float vu_[64]{};
    float vuL_[64]{};
    float vuR_[64]{};
    MasterBus masterBus_{};
    std::vector<float> mastDelayL_, mastDelayR_, mastRevL_, mastRevR_;
    int mastPos_ = 0;
    float mastLoL_ = 0, mastLoR_ = 0, mastHiL_ = 0, mastHiR_ = 0;
    float mastHpL_ = 0, mastHpR_ = 0, mastEnv_ = 0;
    float mastEqZ1L_[10]{}, mastEqZ2L_[10]{}, mastEqZ1R_[10]{}, mastEqZ2R_[10]{};
    InsertState mastSlotL_[4]{}, mastSlotR_[4]{};
    int mastSlotType_[4]{};
    float mastSlotParam_[4][3]{};
    int soloCh_ = -1;
    bool chMute_[64] = {};
    void applyMaster(float& left, float& right);
    int meterCh_ = 0;
    bool playing_ = false;
    bool patternMode_ = false;
    bool songLoop_ = true;
    bool songEnded_ = false;
    std::vector<uint8_t> visitedOrders_;
    int pattern_ = 0;
    int order_ = 0;
    int row_ = 0;
    int tick_ = 0;
    int speed_ = 6;
    int bpm_ = 125;
    int global_ = 64;
    float master_ = 0.45f;
    int patDelay_ = 0;
    int gvolSlide_ = 0;
    int loopSticky_ = 0;
    int pendingBreak_ = -1;
    int pendingJump_ = -1;
    double carry_ = 0;
    double audCarry_ = 0;
    double seconds_ = 0;
    int rate_ = 44100;
    std::vector<float> scopeL_;
    std::vector<float> scopeR_;
    std::vector<float> scopeC_[32];
    int scopeAt_ = 0;
    int scopeDec_ = 0;
    std::vector<float> spec_;
    int specAt_ = 0;
    std::vector<float> busL_[32];
    std::vector<float> busR_[32];
    pt4_song* pt4Song_ = nullptr;
    bool usePt4_ = false;
    void openPt4(bool patternMode, int pattern, int order, int row = 0);
    void closePt4();
    void pushScope(float left, float right, const float* tracks);
    void pushSpec(float mono);
};

} // namespace pt4x
