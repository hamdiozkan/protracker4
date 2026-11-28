// "Rebirth style" subtractive synth with 200+ presets (shared by Windows and Android)
#include "pt4_dsp.h"
#include "pt4_dsp_int.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

const double kPi = 3.14159265358979323846;
enum { NP = 20, NV = 8 };
const char* kPN[NP] = { "WAVE 1", "WAVE 2", "OSC2 SEMI", "OSC2 FINE", "OSC2 MIX", "SUB OSC", "NOISE", "CUTOFF", "RESONANCE", "FILTER TYPE",
                        "FILTER ENV", "FILTER DECAY", "ATTACK", "DECAY", "SUSTAIN", "RELEASE", "LFO RATE", "LFO DEPTH", "PITCH ENV", "DRIVE" };
enum { W1, W2, SEMI2, FINE2, MIX2, SUB, NOISE, CUT, RES, FTYPE, FENV, FDEC, ATK, DEC, SUS, REL, LFOR, LFOD, PENV, DRIVE };

struct Preset { const char* name; const char* cat; float p[NP]; };
std::vector<Preset> g_presets;

// ---- deterministic variation ----
struct Rnd {
    uint32_t s;
    explicit Rnd(uint32_t seed) : s(seed * 2654435761u + 12345u) {}
    float next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return (float)(s & 0xFFFFFF) / 16777215.f; }
};

struct CatDef {
    const char* cat;
    float base[NP];
    float spread[NP];
};

// WAVE: saw .08, square .25, pulse .42, tri .58, sine .75, noise .92 (quantised afterwards)
const CatDef kCats[] = {
    { "BASS",   { .08f,.25f,.50f,.55f,.45f,.55f,.00f,.30f,.35f,.00f,.75f,.35f,.01f,.45f,.65f,.25f,.35f,.04f,.50f,.20f },
                { .45f,.30f,.04f,.12f,.30f,.30f,.00f,.20f,.25f,.00f,.15f,.20f,.02f,.20f,.25f,.10f,.30f,.05f,.04f,.20f } },
    { "LEAD",   { .08f,.25f,.52f,.58f,.55f,.10f,.00f,.62f,.30f,.00f,.58f,.45f,.03f,.50f,.75f,.32f,.50f,.15f,.50f,.15f },
                { .30f,.30f,.05f,.15f,.25f,.15f,.00f,.20f,.25f,.00f,.12f,.25f,.04f,.20f,.15f,.12f,.25f,.12f,.03f,.15f } },
    { "PAD",    { .08f,.50f,.50f,.58f,.60f,.10f,.02f,.42f,.15f,.00f,.55f,.60f,.55f,.60f,.80f,.65f,.30f,.20f,.50f,.00f },
                { .30f,.30f,.04f,.12f,.25f,.15f,.02f,.22f,.12f,.00f,.12f,.25f,.25f,.25f,.12f,.20f,.25f,.15f,.00f,.05f } },
    { "STRINGS",{ .08f,.08f,.50f,.58f,.70f,.00f,.02f,.55f,.10f,.00f,.52f,.50f,.45f,.55f,.85f,.50f,.45f,.12f,.50f,.00f },
                { .02f,.02f,.03f,.08f,.15f,.00f,.02f,.15f,.08f,.00f,.06f,.20f,.15f,.15f,.08f,.15f,.15f,.08f,.00f,.02f } },
    { "BRASS",  { .08f,.08f,.50f,.54f,.65f,.15f,.00f,.38f,.15f,.00f,.72f,.40f,.12f,.45f,.78f,.25f,.40f,.05f,.50f,.10f },
                { .02f,.30f,.04f,.06f,.20f,.15f,.00f,.12f,.08f,.00f,.10f,.15f,.08f,.15f,.12f,.10f,.20f,.05f,.00f,.10f } },
    { "KEYS",   { .58f,.25f,.50f,.52f,.45f,.15f,.00f,.55f,.18f,.00f,.58f,.45f,.02f,.55f,.50f,.35f,.45f,.06f,.50f,.08f },
                { .30f,.30f,.30f,.06f,.25f,.15f,.00f,.18f,.12f,.00f,.12f,.20f,.02f,.20f,.25f,.15f,.25f,.06f,.00f,.10f } },
    { "PLUCK",  { .08f,.25f,.52f,.55f,.45f,.10f,.00f,.40f,.25f,.00f,.78f,.28f,.00f,.30f,.05f,.20f,.35f,.02f,.50f,.10f },
                { .30f,.30f,.05f,.10f,.25f,.15f,.00f,.18f,.20f,.00f,.12f,.12f,.00f,.12f,.10f,.10f,.20f,.02f,.00f,.10f } },
    { "BELL",   { .75f,.75f,.60f,.55f,.50f,.00f,.00f,.65f,.10f,.00f,.55f,.50f,.00f,.70f,.10f,.65f,.30f,.02f,.50f,.00f },
                { .02f,.02f,.35f,.30f,.30f,.00f,.00f,.15f,.10f,.00f,.10f,.20f,.00f,.15f,.08f,.15f,.20f,.02f,.00f,.00f } },
    { "VOX",    { .08f,.25f,.50f,.54f,.55f,.00f,.06f,.40f,.55f,.50f,.50f,.55f,.35f,.55f,.80f,.45f,.40f,.12f,.50f,.00f },
                { .02f,.30f,.03f,.06f,.20f,.00f,.04f,.12f,.20f,.15f,.08f,.20f,.15f,.15f,.08f,.15f,.20f,.08f,.00f,.00f } },
    { "FX",     { .85f,.40f,.50f,.50f,.50f,.10f,.40f,.50f,.40f,.30f,.55f,.70f,.30f,.80f,.50f,.70f,.50f,.50f,.50f,.30f },
                { .15f,.55f,.45f,.40f,.40f,.30f,.40f,.40f,.40f,.40f,.40f,.30f,.30f,.20f,.45f,.25f,.45f,.45f,.40f,.30f } },
};
const int kCatCount = (int)(sizeof(kCats) / sizeof(kCats[0]));

const char* const kNames[][40] = {
    { "Sub Bass", "Acid 303", "Reese", "Fat Saw Bass", "Moog Bass", "Rubber Bass", "Wobble Bass", "Deep Sub", "Growl Bass", "Pluck Bass",
      "Square Bass", "Electro Bass", "Dirty Bass", "Round Bass", "Hoover Bass", "Punch Bass", "Slap Synth", "Dub Bass", "Techno Bass", "Squelch",
      "Resonant Bass", "Soft Bass", "Analog Bass", "Mono Bass", "Detuned Bass", "Rave Bass", nullptr },
    { "Classic Saw Lead", "Square Lead", "Sync Lead", "Trance Lead", "Fat Lead", "Mono Lead", "Soft Lead", "Screamer", "Pulse Lead", "Glide Lead",
      "Rebirth Lead", "Hard Lead", "Sine Lead", "Bright Lead", "Brass Lead", "Whistle", "Vintage Lead", "Space Lead", "Hyper Lead", "Dist Lead",
      "Cry Lead", "Poly Lead", "Octave Lead", "Resonant Lead", "Dream Lead", "Laser Lead", "Chip Lead", "Wide Lead", nullptr },
    { "Warm Pad", "Soft Pad", "String Pad", "Glass Pad", "Dark Pad", "Evolving Pad", "Airy Pad", "Sweep Pad", "Slow Pad", "Wide Pad",
      "Analog Pad", "Choir Pad", "Ice Pad", "Dream Pad", "Ambient Pad", "Space Pad", "Juno Pad", "Pulse Pad", "Morph Pad", "Dusty Pad",
      "Cinema Pad", "Light Pad", "Bright Pad", "Deep Pad", "Sad Pad", "Hope Pad", "Night Pad", "Cloud Pad", nullptr },
    { "Synth Strings", "String Ensemble", "Slow Strings", "Staccato Strings", "Warm Strings", "Bright Strings", "Orchestra Hit", "Cello Synth",
      "Violin Synth", "Solina", "Soft Ensemble", "Big Ensemble", "Tremolo Strings", "Fast Strings", nullptr },
    { "Synth Brass", "Brass Stab", "Soft Brass", "Fat Brass", "Jump Brass", "Analog Brass", "Trumpet Synth", "Horn Section", "Brass Pad",
      "Power Brass", "Bright Brass", "Mellow Horn", nullptr },
    { "E-Piano", "Clav", "Organ 1", "Organ 2", "Church Organ", "Rock Organ", "Soft Keys", "Bell Keys", "Wurly", "Harpsichord", "Digital Piano",
      "Pipe Organ", "Mellow Keys", "Hard Keys", "Funk Clav", "Jazz Organ", "Retro Keys", "Glass Keys", "Toy Piano", "Accordion", "Harmonium",
      "Electric Organ", nullptr },
    { "Pluck", "Soft Pluck", "Hard Pluck", "Arp Pluck", "Harp", "Guitar Synth", "Kalimba", "Marimba Synth", "Pizzicato", "Staccato",
      "Techno Stab", "Chord Stab", "House Stab", "Rave Stab", "Short Saw", "Short Square", "Click Pluck", "Bounce", "Blip", "Bleep", "Pling",
      "Ping", "Zap Arp", "Sequence Bass", nullptr },
    { "Bell", "Tubular Bell", "Glass Bell", "Chime", "Xylophone", "Vibraphone", "Celesta", "Music Box", "Gong", "Crystal", "Steel Drum",
      "Glockenspiel", "Marimba", "FM Bell", "Dark Bell", "Ice Bell", nullptr },
    { "Choir Aah", "Choir Ooh", "Vox Pad", "Vocal Lead", "Male Choir", "Female Choir", "Breath Vox", "Whisper", "Formant 1", "Formant 2", nullptr },
    { "Riser", "Faller", "Noise Sweep", "Wind", "Ocean", "Laser", "Siren", "UFO", "Alarm", "Explosion", "Thunder", "Robot", "Sci-Fi Drone",
      "Drone Low", "Drone High", "Bubble", "Zap", "Sweep Up", "Sweep Down", "Static", "Engine", "Wobble FX", nullptr },
};

const char* const kDrumNames[] = { "Kick 1", "Kick 2", "Kick Deep", "Kick Punch", "Snare 1", "Snare 2", "Snare Fat", "Clap", "Rimshot",
                                   "Closed Hat", "Open Hat", "Pedal Hat", "Tom Low", "Tom Mid", "Tom High", "Cowbell", "Conga", "Shaker",
                                   "Crash", "Perc Blip", nullptr };

float quantWave(float v) { int i = (int)(v * 6.f); if (i < 0) i = 0; if (i > 5) i = 5; return (i + 0.5f) / 6.f; }
float c01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

void addDrum(int i, const char* name) {
    Preset pr; pr.name = name; pr.cat = "DRUMS";
    Rnd r(9000 + (uint32_t)i);
    float* p = pr.p;
    for (int k = 0; k < NP; ++k) p[k] = 0.5f;
    p[W1] = quantWave(0.75f); p[W2] = quantWave(0.92f); p[SEMI2] = 0.5f; p[FINE2] = 0.5f; p[MIX2] = 0.f; p[SUB] = 0.f; p[NOISE] = 0.f;
    p[CUT] = 0.85f; p[RES] = 0.1f; p[FTYPE] = 0.f; p[FENV] = 0.5f; p[FDEC] = 0.3f; p[ATK] = 0.f; p[DEC] = 0.3f; p[SUS] = 0.f; p[REL] = 0.2f;
    p[LFOR] = 0.5f; p[LFOD] = 0.f; p[PENV] = 0.5f; p[DRIVE] = 0.1f;
    std::string n = name;
    if (n.rfind("Kick", 0) == 0) {
        p[PENV] = 0.85f + r.next() * 0.1f; p[FDEC] = 0.22f + r.next() * 0.1f; p[DEC] = 0.32f + r.next() * 0.2f; p[CUT] = 0.55f + r.next() * 0.2f;
        p[DRIVE] = 0.2f + r.next() * 0.3f; p[NOISE] = 0.02f;
        if (n == "Kick Deep") { p[DEC] = 0.55f; p[PENV] = 0.75f; p[CUT] = 0.4f; }
        if (n == "Kick Punch") { p[NOISE] = 0.12f; p[DEC] = 0.28f; p[DRIVE] = 0.5f; }
    } else if (n.rfind("Snare", 0) == 0 || n == "Rimshot" || n == "Clap") {
        p[W1] = quantWave(0.75f); p[PENV] = 0.7f; p[NOISE] = 0.8f; p[FTYPE] = 0.5f; p[CUT] = 0.62f + r.next() * 0.1f; p[RES] = 0.2f;
        p[DEC] = 0.22f + r.next() * 0.1f; p[FDEC] = 0.2f; p[MIX2] = 0.f; p[DRIVE] = 0.3f;
        if (n == "Snare Fat") { p[DEC] = 0.4f; p[CUT] = 0.55f; p[NOISE] = 0.7f; }
        if (n == "Clap") { p[W1] = quantWave(0.92f); p[PENV] = 0.5f; p[NOISE] = 1.f; p[FTYPE] = 0.5f; p[CUT] = 0.7f; p[ATK] = 0.02f; p[DEC] = 0.25f; }
        if (n == "Rimshot") { p[W1] = quantWave(0.25f); p[PENV] = 0.6f; p[NOISE] = 0.3f; p[DEC] = 0.12f; p[FTYPE] = 0.5f; p[CUT] = 0.75f; }
    } else if (n.find("Hat") != std::string::npos || n == "Crash" || n == "Shaker") {
        p[W1] = quantWave(0.92f); p[NOISE] = 1.f; p[FTYPE] = 1.f; p[CUT] = 0.78f + r.next() * 0.1f; p[RES] = 0.15f; p[PENV] = 0.5f;
        p[DEC] = (n == "Open Hat") ? 0.5f : (n == "Crash" ? 0.75f : (n == "Shaker" ? 0.3f : 0.12f)); p[REL] = p[DEC] * 0.6f; p[MIX2] = 0.f;
        if (n == "Shaker") { p[ATK] = 0.15f; p[CUT] = 0.7f; p[FTYPE] = 0.5f; }
    } else if (n.rfind("Tom", 0) == 0 || n == "Conga") {
        p[W1] = quantWave(0.75f); p[PENV] = 0.7f; p[DEC] = 0.4f; p[FDEC] = 0.3f; p[CUT] = 0.55f; p[NOISE] = 0.04f;
        p[SEMI2] = 0.5f;
        p[W2] = quantWave(0.58f); p[MIX2] = 0.2f;
        if (n == "Tom Low") p[SEMI2] = 0.35f;
        if (n == "Tom High") p[SEMI2] = 0.65f;
        p[SUB] = (n == "Tom Low") ? 0.3f : 0.f;
    } else if (n == "Cowbell") {
        p[W1] = quantWave(0.25f); p[W2] = quantWave(0.25f); p[SEMI2] = 0.5f + 7.f / 24.f; p[MIX2] = 0.9f; p[FTYPE] = 0.5f; p[CUT] = 0.62f; p[RES] = 0.4f;
        p[PENV] = 0.5f; p[DEC] = 0.3f; p[NOISE] = 0.f;
    } else { // Perc Blip
        p[W1] = quantWave(0.25f); p[PENV] = 0.75f; p[DEC] = 0.2f; p[CUT] = 0.7f; p[RES] = 0.4f;
    }
    for (int k = 0; k < NP; ++k) p[k] = c01(p[k]);
    g_presets.push_back(pr);
}

// storage for generated names (const char* must stay valid)
std::vector<std::string> g_nameStore;

void buildPresets() {
    if (!g_presets.empty()) return;
    g_nameStore.reserve(400);
    for (int c = 0; c < kCatCount; ++c) {
        const CatDef& cd = kCats[c];
        for (int i = 0; kNames[c][i]; ++i) {
            Preset pr; pr.cat = cd.cat;
            g_nameStore.push_back(kNames[c][i]);
            pr.name = g_nameStore.back().c_str();
            Rnd r((uint32_t)(c * 977 + i * 31 + 7));
            for (int k = 0; k < NP; ++k) {
                float v = cd.base[k] + (r.next() * 2.f - 1.f) * cd.spread[k];
                pr.p[k] = c01(v);
            }
            pr.p[W1] = quantWave(pr.p[W1]); pr.p[W2] = quantWave(pr.p[W2]);
            // the first preset of every category is the "typical" one
            if (i == 0) for (int k = 0; k < NP; ++k) pr.p[k] = c01(cd.base[k]);
            // name based character
            std::string nm = kNames[c][i];
            auto has = [&](const char* s) { return nm.find(s) != std::string::npos; };
            if (has("Sub") || has("Deep") || has("Sine")) { pr.p[W1] = quantWave(0.75f); pr.p[CUT] = std::min(pr.p[CUT], 0.5f); }
            if (has("Soft") || has("Mellow") || has("Warm")) { pr.p[CUT] = std::min(pr.p[CUT], 0.45f); pr.p[RES] = std::min(pr.p[RES], 0.2f); }
            if (has("Bright") || has("Hard") || has("Screamer")) { pr.p[CUT] = std::max(pr.p[CUT], 0.7f); }
            if (has("Slow") || has("Evolving") || has("Sweep")) { pr.p[ATK] = std::max(pr.p[ATK], 0.55f); pr.p[LFOD] = std::max(pr.p[LFOD], 0.3f); }
            if (has("Staccato") || has("Short") || has("Stab")) { pr.p[SUS] = 0.f; pr.p[DEC] = std::min(pr.p[DEC], 0.35f); pr.p[REL] = std::min(pr.p[REL], 0.2f); }
            if (has("Square")) pr.p[W1] = quantWave(0.25f);
            if (has("Acid") || has("303") || has("Squelch")) { pr.p[RES] = std::max(pr.p[RES], 0.7f); pr.p[FTYPE] = 0.f; pr.p[SUS] = 0.5f; pr.p[FENV] = 0.9f; }
            if (has("Wobble")) { pr.p[LFOD] = 0.8f; pr.p[LFOR] = 0.45f; }
            if (has("Organ") || has("Harmonium") || has("Accordion")) { pr.p[ATK] = 0.01f; pr.p[SUS] = 1.f; pr.p[DEC] = 0.5f; pr.p[FENV] = 0.5f; pr.p[W2] = quantWave(0.58f); pr.p[SEMI2] = 0.75f; }
            if (has("Noise") || has("Wind") || has("Ocean") || has("Static") || has("Riser") || has("Whisper") || has("Breath")) { pr.p[NOISE] = 0.8f; pr.p[W1] = quantWave(0.92f); pr.p[MIX2] = 0.f; pr.p[SUB] = 0.f; }
            if (has("Riser") || has("Sweep Up") || has("Faller") || has("Sweep Down")) { pr.p[ATK] = 0.9f; pr.p[FENV] = has("Faller") || has("Down") ? 0.1f : 0.95f; pr.p[PENV] = has("Faller") || has("Down") ? 0.2f : 0.8f; }
            for (int k = 0; k < NP; ++k) pr.p[k] = c01(pr.p[k]);
            g_presets.push_back(pr);
        }
    }
    for (int i = 0; kDrumNames[i]; ++i) addDrum(i, kDrumNames[i]);
}

inline float polyblep(double t, double dt) {
    if (t < dt) { t /= dt; return (float)(t + t - t * t - 1.0); }
    if (t > 1.0 - dt) { t = (t - 1.0) / dt; return (float)(t * t + t + t + 1.0); }
    return 0.f;
}

struct Voice {
    bool on = false, gate = false;
    int note = 0; float vel = 0;
    double ph1 = 0, ph2 = 0, phs = 0;
    int stage = 0; float env = 0, fenv = 0, penv = 0;
    float ic1 = 0, ic2 = 0;
    uint32_t age = 0;
};

class PT4Synth : public PT4Proc {
public:
    PT4Synth(int preset, double rate) {
        synth = true; sr = rate;
        buildPresets();
        if (preset < 0 || preset >= (int)g_presets.size()) preset = 0;
        for (int i = 0; i < NP; ++i) p_[i] = g_presets[(size_t)preset].p[i];
    }
    int paramCount() const override { return NP; }
    const char* paramName(int i) const override { return (i >= 0 && i < NP) ? kPN[i] : ""; }
    float getParam(int i) const override { return (i >= 0 && i < NP) ? p_[i] : 0.f; }
    void setParam(int i, float v) override { if (i >= 0 && i < NP) p_[i] = c01(v); }
    std::string paramText(int i) const override {
        char b[24];
        if (i == W1 || i == W2) {
            static const char* wn[6] = { "SAW", "SQUARE", "PULSE", "TRIANGLE", "SINE", "NOISE" };
            int k = (int)(p_[i] * 6.f); if (k > 5) k = 5; return wn[k];
        }
        if (i == FTYPE) return p_[i] < 0.33f ? "LOWPASS" : (p_[i] < 0.66f ? "BANDPASS" : "HIGHPASS");
        if (i == SEMI2) { std::snprintf(b, sizeof(b), "%+d", (int)std::lround((p_[i] - 0.5f) * 48.f)); return b; }
        return PT4Proc::paramText(i);
    }
    void midi(uint8_t st, uint8_t d1, uint8_t d2) override;
    void process(const float* inL, const float* inR, float* outL, float* outR, int n) override;
private:
    int waveIdx(float v) const { int k = (int)(v * 6.f); return k > 5 ? 5 : k; }
    float osc(int w, double& ph, double dt);
    void noteOn(int note, int vel);
    float p_[NP];
    Voice v_[NV];
    uint32_t age_ = 0, rng_ = 22222;
    float bend_ = 0, vol_ = 1.f, lfo_ = 0;
};

float PT4Synth::osc(int w, double& ph, double dt) {
    ph += dt; if (ph >= 1.0) ph -= 1.0;
    switch (w) {
        case 0: return (float)(2.0 * ph - 1.0) - polyblep(ph, dt);
        case 1: { float v = ph < 0.5 ? 1.f : -1.f; v += polyblep(ph, dt); v -= polyblep(std::fmod(ph + 0.5, 1.0), dt); return v; }
        case 2: { float v = ph < 0.25 ? 1.f : -1.f; v += polyblep(ph, dt); v -= polyblep(std::fmod(ph + 0.75, 1.0), dt); return v; }
        case 3: return (float)(4.0 * std::fabs(ph - 0.5) - 1.0);
        case 4: return (float)std::sin(2 * kPi * ph);
        default: rng_ = rng_ * 1664525u + 1013904223u; return (float)((int32_t)rng_) / 2147483648.f;
    }
}

void PT4Synth::noteOn(int note, int vel) {
    int idx = -1; uint32_t oldest = 0xFFFFFFFFu;
    for (int i = 0; i < NV; ++i) if (!v_[i].on) { idx = i; break; }
    if (idx < 0) for (int i = 0; i < NV; ++i) if (v_[i].age < oldest) { oldest = v_[i].age; idx = i; }
    Voice& v = v_[idx];
    v = Voice();
    v.on = true; v.gate = true; v.note = note; v.vel = vel / 127.f; v.age = ++age_;
    v.fenv = 1.f; v.penv = 1.f; v.stage = 0; v.env = 0.f;
    if (p_[ATK] < 0.01f) { v.env = 1.f; v.stage = 1; }
}

void PT4Synth::midi(uint8_t st, uint8_t d1, uint8_t d2) {
    uint8_t cmd = st & 0xF0;
    if (cmd == 0x90 && d2 > 0) noteOn(d1, d2);
    else if (cmd == 0x80 || cmd == 0x90) { for (int i = 0; i < NV; ++i) if (v_[i].on && v_[i].gate && v_[i].note == d1) { v_[i].gate = false; v_[i].stage = 3; } }
    else if (cmd == 0xB0) {
        if (d1 == 7) vol_ = d2 / 127.f;
        else if (d1 == 123 || d1 == 120) for (int i = 0; i < NV; ++i) if (v_[i].on) { v_[i].gate = false; v_[i].stage = 3; if (d1 == 120) v_[i].on = false; }
    } else if (cmd == 0xE0) bend_ = (((int)d2 << 7 | d1) - 8192) / 8192.f * 2.f; // +-2 semitones
}

void PT4Synth::process(const float*, const float*, float* outL, float* outR, int n) {
    for (int i = 0; i < n; ++i) { outL[i] = 0; outR[i] = 0; }
    const int w1 = waveIdx(p_[W1]), w2 = waveIdx(p_[W2]);
    const float semi2 = std::round((p_[SEMI2] - 0.5f) * 48.f), fine2 = (p_[FINE2] - 0.5f) * 1.0f; // +-50 cents
    const float mix2 = p_[MIX2], sub = p_[SUB], noise = p_[NOISE];
    const float cutBase = p_[CUT], res = p_[RES];
    const int ftype = p_[FTYPE] < 0.33f ? 0 : (p_[FTYPE] < 0.66f ? 1 : 2);
    const float fenvAmt = (p_[FENV] - 0.5f) * 2.f * 6.f;               // octaves
    const float fdec = 0.02f * std::pow(300.f, p_[FDEC]);
    const float atk = 0.0008f * std::pow(2500.f, p_[ATK]);
    const float dec = 0.02f * std::pow(300.f, p_[DEC]);
    const float sus = p_[SUS];
    const float rel = 0.01f * std::pow(600.f, p_[REL]);
    const float lfoRate = 0.1f * std::pow(200.f, p_[LFOR]), lfoDepth = p_[LFOD];
    const float penvAmt = (p_[PENV] - 0.5f) * 2.f * 48.f;              // semitones
    const float drive = 1.f + p_[DRIVE] * 7.f;
    const float q = 0.6f + res * 14.f, k = 1.f / q;
    const float aAtk = 1.f / (atk * (float)sr);
    const float aDec = 1.f - std::exp(-4.6f / (dec * (float)sr));
    const float aRel = 1.f - std::exp(-4.6f / (rel * (float)sr));
    const float aF = 1.f - std::exp(-4.6f / (fdec * (float)sr));
    const float aP = 1.f - std::exp(-4.6f / (std::max(0.02f, fdec * 0.6f) * (float)sr));
    const double lfoInc = lfoRate / sr;
    const int sub16 = 16;
    for (int vi = 0; vi < NV; ++vi) {
        Voice& v = v_[vi];
        if (!v.on) continue;
        float g = 0.f, a1 = 0, a2 = 0, a3 = 0, lfoSin = 0;
        float lfoL = lfo_;
        for (int i = 0; i < n; ++i) {
            // modulation
            if ((i % sub16) == 0) {
                lfoL += (float)(lfoInc * sub16); if (lfoL >= 1.f) lfoL -= 1.f;
                lfoSin = (float)std::sin(2 * kPi * lfoL); float l = lfoSin;
                float cutOct = (cutBase - 0.5f) * 10.f + fenvAmt * v.fenv + l * lfoDepth * 3.f + (v.note - 60) * 0.02f;
                float fc = 1000.f * std::pow(2.f, cutOct);
                fc = std::max(30.f, std::min(0.45f * (float)sr, fc));
                g = std::tan((float)kPi * fc / (float)sr);
                a1 = 1.f / (1.f + g * (g + k)); a2 = g * a1; a3 = g * a2;
            }
            // pitch
            float semis = (float)(v.note - 69) + bend_ + penvAmt * v.penv + lfoSin * lfoDepth * 0.25f;
            double f0 = 440.0 * std::pow(2.0, semis / 12.0);
            double dt1 = f0 / sr, dt2 = f0 * std::pow(2.0, (semi2 + fine2) / 12.0) / sr;
            float s = osc(w1, v.ph1, dt1);
            if (mix2 > 0.001f) s += mix2 * osc(w2, v.ph2, dt2);
            if (sub > 0.001f) { v.phs += dt1 * 0.5; v.phs -= std::floor(v.phs); s += sub * (float)std::sin(2 * kPi * v.phs); }
            if (noise > 0.001f) { rng_ = rng_ * 1664525u + 1013904223u; s += noise * (float)((int32_t)rng_) / 2147483648.f; }
            s *= 0.35f;
            if (drive > 1.01f) s = std::tanh(s * drive) / std::sqrt(drive * 0.6f);
            // filter (TPT SVF)
            float v3 = s - v.ic2, v1 = a1 * v.ic1 + a2 * v3, v2 = v.ic2 + a2 * v.ic1 + a3 * v3;
            v.ic1 = 2 * v1 - v.ic1; v.ic2 = 2 * v2 - v.ic2;
            float y = ftype == 0 ? v2 : (ftype == 1 ? v1 * k * 1.4f : (s - k * v1 - v2));
            // envelopes
            switch (v.stage) {
                case 0: v.env += aAtk; if (v.env >= 1.f) { v.env = 1.f; v.stage = 1; } break;
                case 1: v.env += (sus - v.env) * aDec; break;
                default: v.env -= v.env * aRel; if (v.env < 0.0003f) { v.on = false; } break;
            }
            v.fenv -= v.fenv * aF; v.penv -= v.penv * aP;
            float o = y * v.env * (0.35f + 0.65f * v.vel) * vol_ * 1.4f;
            outL[i] += o; outR[i] += o;
            if (!v.on) break;
        }
    }
    for (int i = 0; i < n; ++i) { outL[i] = std::tanh(outL[i] * 0.42f); outR[i] = std::tanh(outR[i] * 0.42f); } // master level + soft limiter
    lfo_ += (float)(lfoInc * n); lfo_ -= std::floor(lfo_);
}

} // namespace

int pt4_synth_count() { buildPresets(); return (int)g_presets.size(); }
const char* pt4_synth_name(int i) { buildPresets(); return (i >= 0 && i < (int)g_presets.size()) ? g_presets[(size_t)i].name : ""; }
const char* pt4_synth_category(int i) { buildPresets(); return (i >= 0 && i < (int)g_presets.size()) ? g_presets[(size_t)i].cat : ""; }
PT4Proc* pt4_synth_create(int preset, double sr) { return new PT4Synth(preset, sr); }
