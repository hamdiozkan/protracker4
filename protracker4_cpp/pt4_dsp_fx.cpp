// Built-in effects of the PT4 rack (shared by Windows and Android)
#include "pt4_dsp.h"
#include "pt4_dsp_int.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

static const double kPi = 3.14159265358979323846;

std::string PT4Proc::paramText(int i) const {
    char b[24];
    std::snprintf(b, sizeof(b), "%d%%", (int)std::lround(getParam(i) * 100.0f));
    return b;
}

namespace {

struct FxInfo { const char* name; const char* pn[4]; float def[4]; };
const FxInfo kFx[] = {
    { "DELAY",           { "TIME", "FEEDBACK", "MIX", "TONE" },        { 0.30f, 0.40f, 0.35f, 0.30f } },
    { "ECHO PING-PONG",  { "TIME", "FEEDBACK", "MIX", "CROSS" },       { 0.35f, 0.45f, 0.35f, 0.80f } },
    { "REVERB",          { "ROOM", "DAMP", "WIDTH", "MIX" },           { 0.60f, 0.45f, 1.00f, 0.30f } },
    { "CHORUS",          { "RATE", "DEPTH", "MIX", "STEREO" },         { 0.25f, 0.50f, 0.50f, 0.70f } },
    { "FLANGER",         { "RATE", "DEPTH", "FEEDBACK", "MIX" },       { 0.20f, 0.60f, 0.70f, 0.50f } },
    { "PHASER",          { "RATE", "DEPTH", "FEEDBACK", "MIX" },       { 0.25f, 0.70f, 0.50f, 0.50f } },
    { "DISTORTION",      { "DRIVE", "TONE", "LEVEL", "MIX" },          { 0.50f, 0.60f, 0.50f, 1.00f } },
    { "BITCRUSHER",      { "BITS", "RATE", "MIX", "LEVEL" },           { 0.50f, 0.40f, 1.00f, 0.80f } },
    { "LOWPASS FILTER",  { "CUTOFF", "RESONANCE", "DRIVE", "MIX" },    { 0.50f, 0.30f, 0.00f, 1.00f } },
    { "HIGHPASS FILTER", { "CUTOFF", "RESONANCE", "DRIVE", "MIX" },    { 0.30f, 0.20f, 0.00f, 1.00f } },
    { "AUTO WAH",        { "CENTER", "RESONANCE", "SPEED", "DEPTH" },  { 0.40f, 0.60f, 0.30f, 0.60f } },
    { "COMPRESSOR",      { "THRESHOLD", "RATIO", "SPEED", "MAKEUP" },  { 0.50f, 0.50f, 0.40f, 0.12f } },
    { "TREMOLO",         { "RATE", "DEPTH", "SHAPE", "STEREO" },       { 0.40f, 0.70f, 0.00f, 0.00f } },
    { "AUTO PAN",        { "RATE", "DEPTH", "SHAPE", "-" },            { 0.30f, 0.80f, 0.00f, 0.00f } },
    { "EQUALIZER",       { "LOW", "MID", "HIGH", "MID FREQ" },         { 0.50f, 0.50f, 0.50f, 0.50f } },
    { "STEREO WIDENER",  { "WIDTH", "-", "-", "-" },                   { 0.70f, 0.00f, 0.00f, 0.00f } },
    { "RING MOD",        { "FREQ", "MIX", "-", "-" },                  { 0.40f, 0.60f, 0.00f, 0.00f } },
    { "GAIN / PAN",      { "GAIN", "PAN", "-", "-" },                  { 0.50f, 0.50f, 0.00f, 0.00f } },
};
const int kFxCount = (int)(sizeof(kFx) / sizeof(kFx[0]));

struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void lowpass(double sr, double f, double q) {
        double w = 2 * kPi * f / sr, c = std::cos(w), a = std::sin(w) / (2 * q), n = 1 + a;
        b0 = (float)((1 - c) / 2 / n); b1 = (float)((1 - c) / n); b2 = b0; a1 = (float)(-2 * c / n); a2 = (float)((1 - a) / n);
    }
    void highpass(double sr, double f, double q) {
        double w = 2 * kPi * f / sr, c = std::cos(w), a = std::sin(w) / (2 * q), n = 1 + a;
        b0 = (float)((1 + c) / 2 / n); b1 = (float)(-(1 + c) / n); b2 = b0; a1 = (float)(-2 * c / n); a2 = (float)((1 - a) / n);
    }
    void bandpass(double sr, double f, double q) {
        double w = 2 * kPi * f / sr, c = std::cos(w), a = std::sin(w) / (2 * q), n = 1 + a;
        b0 = (float)(a / n); b1 = 0; b2 = (float)(-a / n); a1 = (float)(-2 * c / n); a2 = (float)((1 - a) / n);
    }
    void peaking(double sr, double f, double q, double gdb) {
        double A = std::pow(10.0, gdb / 40.0), w = 2 * kPi * f / sr, c = std::cos(w), a = std::sin(w) / (2 * q), n = 1 + a / A;
        b0 = (float)((1 + a * A) / n); b1 = (float)(-2 * c / n); b2 = (float)((1 - a * A) / n); a1 = b1; a2 = (float)((1 - a / A) / n);
    }
    void lowshelf(double sr, double f, double gdb) {
        double A = std::pow(10.0, gdb / 40.0), w = 2 * kPi * f / sr, c = std::cos(w), s = std::sin(w);
        double al = s / 2 * std::sqrt(2.0), sq = 2 * std::sqrt(A) * al;
        double n = (A + 1) + (A - 1) * c + sq;
        b0 = (float)(A * ((A + 1) - (A - 1) * c + sq) / n);
        b1 = (float)(2 * A * ((A - 1) - (A + 1) * c) / n);
        b2 = (float)(A * ((A + 1) - (A - 1) * c - sq) / n);
        a1 = (float)(-2 * ((A - 1) + (A + 1) * c) / n);
        a2 = (float)(((A + 1) + (A - 1) * c - sq) / n);
    }
    void highshelf(double sr, double f, double gdb) {
        double A = std::pow(10.0, gdb / 40.0), w = 2 * kPi * f / sr, c = std::cos(w), s = std::sin(w);
        double al = s / 2 * std::sqrt(2.0), sq = 2 * std::sqrt(A) * al;
        double n = (A + 1) - (A - 1) * c + sq;
        b0 = (float)(A * ((A + 1) + (A - 1) * c + sq) / n);
        b1 = (float)(-2 * A * ((A - 1) + (A + 1) * c) / n);
        b2 = (float)(A * ((A + 1) + (A - 1) * c - sq) / n);
        a1 = (float)(2 * ((A - 1) - (A + 1) * c) / n);
        a2 = (float)(((A + 1) - (A - 1) * c - sq) / n);
    }
    inline float run(float x) {
        float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

struct Line {
    std::vector<float> b; int w = 0;
    void init(int n) { b.assign((size_t)std::max(4, n), 0.f); w = 0; }
    inline void put(float v) { b[(size_t)w] = v; if (++w >= (int)b.size()) w = 0; }
    inline float get(float d) const { // d samples back, linear interpolation
        int n = (int)b.size();
        float pos = (float)w - d; while (pos < 0) pos += (float)n; while (pos >= n) pos -= (float)n;
        int i0 = (int)pos; int i1 = i0 + 1 >= n ? 0 : i0 + 1; float f = pos - (float)i0;
        return b[(size_t)i0] * (1 - f) + b[(size_t)i1] * f;
    }
};

struct Comb { std::vector<float> b; int i = 0; float store = 0; };
struct AllP { std::vector<float> b; int i = 0; };

class PT4Fx : public PT4Proc {
public:
    PT4Fx(int type, double rate) : type_(type) {
        sr = rate;
        for (int i = 0; i < 4; ++i) p_[i] = kFx[type].def[i];
        init();
    }
    int paramCount() const override { return 4; }
    const char* paramName(int i) const override { return (i >= 0 && i < 4) ? kFx[type_].pn[i] : ""; }
    float getParam(int i) const override { return (i >= 0 && i < 4) ? p_[i] : 0.f; }
    void setParam(int i, float v) override { if (i >= 0 && i < 4) p_[i] = std::max(0.f, std::min(1.f, v)); }
    void process(const float* inL, const float* inR, float* outL, float* outR, int n) override;
private:
    void init();
    int type_;
    float p_[4];
    // state
    Line dl_[2]; float lp_[2] = { 0, 0 };
    float lfo_ = 0, lfo2_ = 0;
    Comb comb_[2][8]; AllP ap_[2][4];
    float apz_[2][4] = {}; float phFb_[2] = { 0, 0 };
    Biquad bq_[2][3];
    float svf1_[2] = { 0, 0 }, svf2_[2] = { 0, 0 };
    float crushHold_[2] = { 0, 0 }; int crushCnt_ = 0;
    float env_ = 0, gr_ = 1;
    double ph_ = 0;
    int eqCounter_ = 0;
};

void PT4Fx::init() {
    int n = (int)(sr * 1.05);
    switch (type_) {
        case 0: case 1: dl_[0].init(n); dl_[1].init(n); break;
        case 2: {
            static const int ct[8] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 };
            static const int at[4] = { 556, 441, 341, 225 };
            double k = sr / 44100.0;
            for (int c = 0; c < 2; ++c) {
                for (int i = 0; i < 8; ++i) { comb_[c][i].b.assign((size_t)((ct[i] + c * 23) * k) + 1, 0.f); comb_[c][i].i = 0; comb_[c][i].store = 0; }
                for (int i = 0; i < 4; ++i) { ap_[c][i].b.assign((size_t)((at[i] + c * 23) * k) + 1, 0.f); ap_[c][i].i = 0; }
            }
            break; }
        case 3: case 4: dl_[0].init((int)(sr * 0.06)); dl_[1].init((int)(sr * 0.06)); break;
        default: break;
    }
}

static inline float softclip(float x) { return std::tanh(x); }

void PT4Fx::process(const float* inL, const float* inR, float* outL, float* outR, int n) {
    const float* in[2] = { inL, inR };
    float* out[2] = { outL, outR };
    const float P0 = p_[0], P1 = p_[1], P2 = p_[2], P3 = p_[3];
    switch (type_) {
    case 0: { // DELAY
        float d = (0.02f + P0 * 0.98f) * (float)sr, fb = P1 * 0.92f, mix = P2;
        float damp = 0.1f + (1.f - P3) * 0.85f;
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c) {
                float x = in[c][i], w = dl_[c].get(d);
                lp_[c] += (w - lp_[c]) * damp;
                dl_[c].put(x + lp_[c] * fb);
                out[c][i] = x + w * mix;
            }
        break; }
    case 1: { // ECHO PING-PONG
        float d = (0.05f + P0 * 0.75f) * (float)sr, fb = P1 * 0.9f, mix = P2, cross = P3;
        for (int i = 0; i < n; ++i) {
            float l = in[0][i], r = in[1][i];
            float wl = dl_[0].get(d), wr = dl_[1].get(d);
            dl_[0].put((l + r) * 0.5f + wr * fb * cross + wl * fb * (1.f - cross));
            dl_[1].put(wl * fb * cross + wr * fb * (1.f - cross));
            out[0][i] = l + wl * mix; out[1][i] = r + wr * mix;
        }
        break; }
    case 2: { // REVERB (Freeverb)
        float fb = 0.70f + P0 * 0.28f, damp = P1 * 0.8f, width = P2, mix = P3;
        float w1 = width * 0.5f + 0.5f, w2 = (1.f - width) * 0.5f;
        float dry = 1.f - mix * 0.5f, wet = mix * 3.f;
        for (int i = 0; i < n; ++i) {
            float inp = (in[0][i] + in[1][i]) * 0.015f, o[2] = { 0, 0 };
            for (int c = 0; c < 2; ++c) {
                for (int k = 0; k < 8; ++k) {
                    Comb& cb = comb_[c][k];
                    float y = cb.b[(size_t)cb.i];
                    cb.store = y * (1.f - damp) + cb.store * damp;
                    cb.b[(size_t)cb.i] = inp + cb.store * fb;
                    if (++cb.i >= (int)cb.b.size()) cb.i = 0;
                    o[c] += y;
                }
                for (int k = 0; k < 4; ++k) {
                    AllP& a = ap_[c][k];
                    float bo = a.b[(size_t)a.i];
                    float y = -o[c] + bo;
                    a.b[(size_t)a.i] = o[c] + bo * 0.5f;
                    if (++a.i >= (int)a.b.size()) a.i = 0;
                    o[c] = y;
                }
            }
            out[0][i] = in[0][i] * dry + (o[0] * w1 + o[1] * w2) * wet;
            out[1][i] = in[1][i] * dry + (o[1] * w1 + o[0] * w2) * wet;
        }
        break; }
    case 3: { // CHORUS
        float rate = 0.1f + P0 * 4.9f, depth = P1 * 0.008f * (float)sr, mix = P2, st = P3 * 0.5f;
        float base = 0.015f * (float)sr;
        double inc = rate / sr;
        for (int i = 0; i < n; ++i) {
            lfo_ += (float)inc; if (lfo_ >= 1) lfo_ -= 1;
            for (int c = 0; c < 2; ++c) {
                float ph = lfo_ + (c ? st : 0.f); if (ph >= 1) ph -= 1;
                float l = (float)std::sin(2 * kPi * ph);
                float l2 = (float)std::sin(2 * kPi * (ph + 0.33f));
                float x = in[c][i];
                dl_[c].put(x);
                float w = 0.5f * (dl_[c].get(base + depth * l) + dl_[c].get(base * 1.3f + depth * l2));
                out[c][i] = x * (1.f - mix * 0.4f) + w * mix;
            }
        }
        break; }
    case 4: { // FLANGER
        float rate = 0.05f + P0 * 3.f, depth = P1 * 0.003f * (float)sr, fb = (P2 - 0.5f) * 1.8f, mix = P3;
        float base = 0.0035f * (float)sr;
        double inc = rate / sr;
        for (int i = 0; i < n; ++i) {
            lfo_ += (float)inc; if (lfo_ >= 1) lfo_ -= 1;
            float l = 0.5f + 0.5f * (float)std::sin(2 * kPi * lfo_);
            for (int c = 0; c < 2; ++c) {
                float x = in[c][i];
                float w = dl_[c].get(1.f + base * 0.2f + (base + depth) * l);
                dl_[c].put(x + w * fb);
                out[c][i] = x * (1.f - mix * 0.3f) + w * mix;
            }
        }
        break; }
    case 5: { // PHASER
        float rate = 0.05f + P0 * 4.f, depth = P1, fb = P2 * 0.9f, mix = P3;
        double inc = rate / sr;
        for (int i = 0; i < n; ++i) {
            lfo_ += (float)inc; if (lfo_ >= 1) lfo_ -= 1;
            float l = 0.5f + 0.5f * (float)std::sin(2 * kPi * lfo_);
            float fc = 300.f * std::pow(10.f, l * depth * 1.5f); // 300 .. ~9k
            float a = (1.f - std::tan((float)kPi * fc / (float)sr)) / (1.f + std::tan((float)kPi * fc / (float)sr));
            for (int c = 0; c < 2; ++c) {
                float x = in[c][i] + phFb_[c] * fb, y = x;
                for (int k = 0; k < 4; ++k) {
                    float t = -a * y + apz_[c][k];
                    apz_[c][k] = a * t + y;
                    y = t;
                }
                phFb_[c] = y;
                out[c][i] = in[c][i] * (1.f - mix * 0.5f) + y * mix;
            }
        }
        break; }
    case 6: { // DISTORTION
        float drive = 1.f + P0 * 39.f, tone = 0.05f + P1 * 0.9f, level = P2 * 1.5f, mix = P3;
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c) {
                float x = in[c][i];
                float y = softclip(x * drive) / std::sqrt(1.f + drive * 0.05f);
                lp_[c] += (y - lp_[c]) * tone;
                out[c][i] = x * (1.f - mix) + lp_[c] * level * mix;
            }
        break; }
    case 7: { // BITCRUSHER
        int bits = 2 + (int)((1.f - P0) * 14.f + 0.5f), hold = 1 + (int)(P1 * 31.f);
        float mix = P2, lvl = P3 * 1.25f;
        float q = (float)(1 << (bits - 1));
        for (int i = 0; i < n; ++i) {
            if (crushCnt_ <= 0) { for (int c = 0; c < 2; ++c) crushHold_[c] = std::floor(in[c][i] * q + 0.5f) / q; crushCnt_ = hold; }
            --crushCnt_;
            for (int c = 0; c < 2; ++c) out[c][i] = in[c][i] * (1.f - mix) + crushHold_[c] * lvl * mix;
        }
        break; }
    case 8: case 9: case 10: { // LP / HP / AUTO WAH (TPT state variable filter)
        float cut, res, drive = 1.f, mix = 1.f, depth = 0.f;
        bool wah = (type_ == 10);
        if (wah) { cut = P0; res = P1; depth = P3; mix = 1.f; }
        else { cut = P0; res = P1; drive = 1.f + P2 * 6.f; mix = P3; }
        double inc = wah ? (0.2 + P2 * 6.0) / sr : 0.0;
        float q = 0.6f + res * 11.f, k = 1.f / q;
        for (int i = 0; i < n; ++i) {
            float c0 = cut;
            if (wah) { lfo_ += (float)inc; if (lfo_ >= 1) lfo_ -= 1; c0 = std::max(0.f, std::min(1.f, cut + depth * 0.5f * (float)std::sin(2 * kPi * lfo_))); }
            float fc = 40.f * std::pow(400.f, c0); if (fc > 0.45f * (float)sr) fc = 0.45f * (float)sr;
            float g = std::tan((float)kPi * fc / (float)sr);
            float a1 = 1.f / (1.f + g * (g + k)), a2 = g * a1, a3 = g * a2;
            for (int c = 0; c < 2; ++c) {
                float x = in[c][i], v0 = softclip(x * drive) / (drive > 1.f ? 1.f : 1.f);
                float v3 = v0 - svf2_[c];
                float v1 = a1 * svf1_[c] + a2 * v3;
                float v2 = svf2_[c] + a2 * svf1_[c] + a3 * v3;
                svf1_[c] = 2 * v1 - svf1_[c]; svf2_[c] = 2 * v2 - svf2_[c];
                float y = (type_ == 8) ? v2 : (type_ == 9 ? (v0 - k * v1 - v2) : v1 * k * 1.5f);
                out[c][i] = x * (1.f - mix) + y * mix;
            }
        }
        break; }
    case 11: { // COMPRESSOR
        float thr = std::pow(10.f, (-40.f + P0 * 40.f) / 20.f), ratio = 1.f + P1 * 19.f;
        float atk = 1.f - std::exp(-1.f / ((0.0005f + (1.f - P2) * 0.01f) * (float)sr));
        float rel = 1.f - std::exp(-1.f / ((0.03f + (1.f - P2) * 0.4f) * (float)sr));
        float mk = std::pow(10.f, (P3 * 18.f) / 20.f);
        for (int i = 0; i < n; ++i) {
            float lv = std::max(std::fabs(in[0][i]), std::fabs(in[1][i]));
            env_ += (lv - env_) * (lv > env_ ? atk : rel);
            float g = 1.f;
            if (env_ > thr) g = std::pow(env_ / thr, 1.f / ratio - 1.f);
            out[0][i] = in[0][i] * g * mk; out[1][i] = in[1][i] * g * mk;
        }
        break; }
    case 12: case 13: { // TREMOLO / AUTO PAN
        float rate = 0.2f + P0 * 14.f, depth = P1, shape = P2, st = (type_ == 12) ? P3 * 0.5f : 0.5f;
        double inc = rate / sr;
        for (int i = 0; i < n; ++i) {
            lfo_ += (float)inc; if (lfo_ >= 1) lfo_ -= 1;
            for (int c = 0; c < 2; ++c) {
                float ph = lfo_ + (c ? st : 0.f); if (ph >= 1) ph -= 1;
                float s = (float)std::sin(2 * kPi * ph);
                float sq = s >= 0 ? 1.f : -1.f;
                float l = s * (1.f - shape) + sq * shape;
                float g;
                if (type_ == 12) g = 1.f - depth * 0.5f * (1.f - l);
                else g = (c == 0 ? 1.f : 1.f) * (1.f - depth * 0.5f * (1.f + (c ? -l : l)));
                out[c][i] = in[c][i] * g;
            }
        }
        break; }
    case 14: { // EQ
        if ((eqCounter_++ & 7) == 0) {
            float lo = (P0 - 0.5f) * 30.f, mid = (P1 - 0.5f) * 30.f, hi = (P2 - 0.5f) * 30.f;
            float mf = 300.f * std::pow(10.f, P3);
            for (int c = 0; c < 2; ++c) {
                float z[3][2] = { { bq_[c][0].z1, bq_[c][0].z2 }, { bq_[c][1].z1, bq_[c][1].z2 }, { bq_[c][2].z1, bq_[c][2].z2 } };
                bq_[c][0].lowshelf(sr, 250.0, lo); bq_[c][1].peaking(sr, mf, 0.9, mid); bq_[c][2].highshelf(sr, 4000.0, hi);
                for (int k = 0; k < 3; ++k) { bq_[c][k].z1 = z[k][0]; bq_[c][k].z2 = z[k][1]; }
            }
        }
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c) out[c][i] = bq_[c][2].run(bq_[c][1].run(bq_[c][0].run(in[c][i])));
        break; }
    case 15: { // STEREO WIDENER
        float w = P0 * 2.f;
        for (int i = 0; i < n; ++i) {
            float m = (in[0][i] + in[1][i]) * 0.5f, s = (in[0][i] - in[1][i]) * 0.5f * w;
            out[0][i] = m + s; out[1][i] = m - s;
        }
        break; }
    case 16: { // RING MOD
        float f = 20.f * std::pow(100.f, P0), mix = P1;
        double inc = 2 * kPi * f / sr;
        for (int i = 0; i < n; ++i) {
            ph_ += inc; if (ph_ > 2 * kPi) ph_ -= 2 * kPi;
            float m = (float)std::sin(ph_);
            for (int c = 0; c < 2; ++c) out[c][i] = in[c][i] * (1.f - mix) + in[c][i] * m * mix;
        }
        break; }
    case 17: { // GAIN / PAN
        float g = P0 * 2.f, pan = (P1 - 0.5f) * 2.f;
        float gl = g * (pan > 0 ? 1.f - pan : 1.f), gr = g * (pan < 0 ? 1.f + pan : 1.f);
        for (int i = 0; i < n; ++i) { out[0][i] = in[0][i] * gl; out[1][i] = in[1][i] * gr; }
        break; }
    default:
        for (int i = 0; i < n; ++i) { out[0][i] = in[0][i]; out[1][i] = in[1][i]; }
        break;
    }
}

} // namespace

int pt4_fx_count() { return kFxCount; }
const char* pt4_fx_name(int i) { return (i >= 0 && i < kFxCount) ? kFx[i].name : ""; }

PT4Proc* pt4_fx_create(int type, double sr) {
    if (type < 0 || type >= kFxCount) return nullptr;
    return new PT4Fx(type, sr);
}
