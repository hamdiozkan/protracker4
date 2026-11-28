#include "pt4_sampleops.h"
#include "pt4_types.h"
#include "libpt4/include/pt4.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace PT4Ops {

static inline int8_t sat(int v) { return (int8_t)(v > 127 ? 127 : (v < -128 ? -128 : v)); }
static inline int8_t comb(int a, int b, bool clip) { return clip ? sat(a + b) : (int8_t)((a + b) >> 1); }

void Ctx::range(size_t& a, size_t& b) const {
    size_t n = pcm ? pcm->size() : 0;
    a = 0; b = n;
    if (hasSel && selB > selA) { a = std::min<size_t>(selA, n); b = std::min<size_t>(selB, n); }
}

// read pointer step per output sample (MOD modulates the speed of the delayed copy)
static inline double stepFor(const Ctx& c) { return 1.0 + (double)c.mod / 100.0; }

void mix(Ctx& c) {
    if (!c.pcm || c.pcm->empty()) return;
    Pcm src = *c.pcm; // MIX reads from a copy
    size_t n = src.size(), a, b; c.range(a, b);
    size_t pos = (size_t)std::max(0, c.pos);
    double rp = 0, st = stepFor(c);
    for (size_t i = 0; pos + i < n; ++i, rp += st) {
        size_t d = pos + i;
        long si = (long)rp; if (si < 0) si = 0; if ((size_t)si >= n) { continue; }
        if (c.hasSel && (d < a || d >= b)) continue;
        (*c.pcm)[d] = comb((*c.pcm)[d], src[(size_t)si], c.clip);
    }
}

void echo(Ctx& c) {
    if (!c.pcm || c.pcm->empty()) return;
    Pcm& p = *c.pcm; size_t n = p.size();
    size_t pos = (size_t)std::max(0, c.pos);
    double rp = 0, st = stepFor(c);
    for (size_t i = 0; pos + i < n; ++i, rp += st) {
        long si = (long)rp; if (si < 0) si = 0; if ((size_t)si >= n) continue;
        p[pos + i] = (int8_t)((p[pos + i] + p[(size_t)si]) >> 1); // in place: feedback echo
    }
    if (c.clip) volume(c, 200); // original: CLIP mode compensates with 200%
}

void boost(Ctx& c) {
    if (!c.pcm || c.pcm->empty()) return;
    size_t a, b; c.range(a, b);
    int prev = 0;
    for (size_t i = a; i < b; ++i) {
        int x = (*c.pcm)[i];
        int d = x - prev; prev = x;
        int r = d >= 0 ? x + (d >> 2) : x - ((-d) >> 2);
        (*c.pcm)[i] = sat(r);
    }
}

void filter(Ctx& c) {
    if (!c.pcm || c.pcm->size() < 2) return;
    Pcm src = *c.pcm;
    size_t a, b; c.range(a, b);
    for (size_t d = std::max<size_t>(a, 1); d < b; ++d)
        (*c.pcm)[d] = (int8_t)((src[d] + src[d - 1]) >> 1);
}

void xfade(Ctx& c) {
    if (!c.pcm || c.pcm->size() < 2) return;
    Pcm& p = *c.pcm; size_t n = p.size();
    for (size_t i = 0; i < n / 2; ++i) {
        int8_t v = comb(p[i], p[n - 1 - i], c.clip);
        p[i] = v; p[n - 1 - i] = v;
    }
}

void backwards(Ctx& c) {
    if (!c.pcm || c.pcm->empty()) return;
    size_t a, b; c.range(a, b);
    std::reverse(c.pcm->begin() + a, c.pcm->begin() + b);
}

void volume(Ctx& c, int percent) {
    if (!c.pcm || c.pcm->empty()) return;
    size_t a, b; c.range(a, b);
    for (size_t i = a; i < b; ++i) (*c.pcm)[i] = sat(((*c.pcm)[i] * percent) / 100);
}

void cutBegin(Pcm& pcm, int bytes) {
    if (bytes <= 0) return;
    if ((size_t)bytes >= pcm.size()) { pcm.clear(); return; }
    pcm.erase(pcm.begin(), pcm.begin() + bytes);
}

void fade(Ctx& c, bool up) {
    if (!c.pcm || c.pcm->empty()) return;
    size_t a, b; c.range(a, b);
    if (!c.hasSel) a = std::min<size_t>((size_t)std::max(0, c.pos), b);
    size_t len = b - a; if (len < 2) return;
    for (size_t i = 0; i < len; ++i) {
        double t = (double)i / (double)(len - 1);
        double g = up ? t : 1.0 - t;
        (*c.pcm)[a + i] = sat((int)std::lround((*c.pcm)[a + i] * g));
    }
}

bool upsample(Pcm& pcm) {
    if (pcm.size() < 4) return false;
    size_t n = pcm.size() / 2; Pcm o(n);
    for (size_t i = 0; i < n; ++i) o[i] = (int8_t)((pcm[2 * i] + pcm[2 * i + 1]) >> 1);
    pcm.swap(o); return true;
}

bool downsample(Pcm& pcm) {
    if (pcm.size() < 2 || pcm.size() > 65535) return false;
    size_t n = pcm.size(); Pcm o(n * 2);
    for (size_t i = 0; i < n; ++i) {
        int a = pcm[i], b = (i + 1 < n) ? pcm[i + 1] : pcm[i];
        o[2 * i] = (int8_t)a; o[2 * i + 1] = (int8_t)((a + b) >> 1);
    }
    pcm.swap(o); return true;
}

int notePeriod(int note) {
    if (note < 1) note = 1; if (note > 36) note = 36;
    return pt4_period_table[0][note - 1];
}

// ------------------------------------------------------------------ chord
bool makeChord(const Pcm& src, uint32_t loopStart, uint32_t loopLen, const int* notes, int count,
               bool adjust, Pcm& out) {
    if (src.empty() || count < 1) return false;
    int nt[16]; count = std::min(count, 16);
    for (int i = 0; i < count; ++i) nt[i] = notes[i];
    std::sort(nt, nt + count);
    int p0 = notePeriod(nt[0]);
    size_t n = src.size();
    bool loop = loopLen > 2;
    std::vector<int> acc(n, 0);
    for (int k = 0; k < count; ++k) {
        uint64_t ratio = ((uint64_t)p0 << 16) / (uint64_t)notePeriod(nt[k]); // 16.16
        uint64_t pos = 0;
        for (size_t i = 0; i < n; ++i, pos += ratio) {
            size_t ip = (size_t)(pos >> 16);
            if (ip >= n) {
                if (!loop) break;
                size_t ls = std::min<size_t>(loopStart, n - 1);
                size_t ll = std::min<size_t>(loopLen, n - ls);
                if (ll < 2) break;
                ip = ls + (ip - ls) % ll;
            }
            acc[i] += src[ip];
        }
    }
    out.assign(n, 0);
    int peak = 1;
    for (size_t i = 0; i < n; ++i) { acc[i] /= count; peak = std::max(peak, std::abs(acc[i])); }
    for (size_t i = 0; i < n; ++i) {
        int v = adjust ? (int)std::lround((double)acc[i] * 127.0 / peak) : acc[i];
        out[i] = sat(v);
    }
    return true;
}

// ------------------------------------------------------------------ filter editor
const FilterDef filterDefs[PT4_FLT_TYPES] = {
    { "Lowpass 1 pole",   { "Freqcy.", nullptr, nullptr }, { 110, 0, 0 }, { 880, 0, 0 }, true },
    { "Highpass 1 pole",  { "Freqcy.", nullptr, nullptr }, { 110, 0, 0 }, { 880, 0, 0 }, true },
    { "Bandpass 2 poles", { "Freqcy.", "Quality", nullptr }, { 110, 1, 0 }, { 880, 20, 0 }, false },
    { "Shelving low",     { "Freqcy.", "Gain", nullptr }, { 110, -100, 0 }, { 880, 100, 0 }, true },
    { "Shelving high",    { "Freqcy.", "Gain", nullptr }, { 110, -100, 0 }, { 880, 100, 0 }, true },
    { "Loop Comb",        { "Looptime", "Feedback", nullptr }, { 0, 0, 0 }, { 100, 4096, 0 }, true },
    { "Loop Allpass",     { "Looptime", "Feedback", nullptr }, { 0, 0, 0 }, { 100, 4096, 0 }, true },
    { "Delay Feedback",   { "Delay", "Feedback", "Output" }, { 0, 0, 0 }, { 4096, 4096, 4096 }, false },
    { "MultiTapDelay",    { "Output", nullptr, nullptr }, { 0, 0, 0 }, { 4096, 0, 0 }, true },
    { "Waveshaping",      { nullptr, nullptr, nullptr }, { 0, 0, 0 }, { 0, 0, 0 }, false },
};
const char* const curveNames[5] = { "None", "Freehand", "Sinus", "Max->Min", "Min->Max" };

FilterParams::FilterParams() {
    std::memset(curve, 0, sizeof(curve));
    clampAll();
}
void FilterParams::clampAll() {
    if (type < 0) type = 0; if (type >= PT4_FLT_TYPES) type = PT4_FLT_TYPES - 1;
    const FilterDef& d = filterDefs[type];
    for (int i = 0; i < 3; ++i) {
        if (!d.label[i]) { value[i] = 0; continue; }
        if (value[i] < d.minv[i]) value[i] = d.minv[i];
        if (value[i] > d.maxv[i]) value[i] = d.maxv[i];
    }
    if (!d.curve) curveMode = 0;
}
void FilterParams::buildCurve(int mode) {
    curveMode = mode;
    for (int x = 0; x < PT4_FLT_CURVE_W; ++x) {
        int v = 0;
        switch (mode) {
        case 2: v = (int)std::lround(15.0 + 15.0 * std::sin(2.0 * 3.14159265358979 * x / PT4_FLT_CURVE_W)); break;
        case 3: v = x * 30 / (PT4_FLT_CURVE_W - 1); break;
        case 4: v = 30 - x * 30 / (PT4_FLT_CURVE_W - 1); break;
        default: v = curve[x]; break;
        }
        curve[x] = (uint8_t)std::max(0, std::min(30, v));
    }
}

void runFilter(Pcm& pcm, size_t a, size_t b, const FilterParams& fp0) {
    if (b > pcm.size()) b = pcm.size();
    if (a >= b) return;
    FilterParams fp = fp0; fp.clampAll();
    const FilterDef& def = filterDefs[fp.type];
    const double fs = 8287.0, PI = 3.14159265358979;
    size_t n = b - a;
    std::vector<double> x(n), y(n, 0.0);
    for (size_t i = 0; i < n; ++i) x[i] = pcm[a + i];
    bool useCurve = def.curve && fp.curveMode != 0;
    auto p1At = [&](size_t i) {
        double set = fp.value[0];
        if (!useCurve) return set;
        size_t seg = i * PT4_FLT_CURVE_W / n; if (seg >= PT4_FLT_CURVE_W) seg = PT4_FLT_CURVE_W - 1;
        double t = (30.0 - fp.curve[seg]) / 30.0;
        return def.minv[0] + (set - def.minv[0]) * t;
    };
    auto lpCoef = [&](double f) { if (f < 1) f = 1; double a1 = 1.0 - std::exp(-2.0 * PI * f / fs); return a1; };
    double lp = 0;
    switch (fp.type) {
    case 0: for (size_t i = 0; i < n; ++i) { lp += lpCoef(p1At(i)) * (x[i] - lp); y[i] = lp; } break;
    case 1: for (size_t i = 0; i < n; ++i) { lp += lpCoef(p1At(i)) * (x[i] - lp); y[i] = x[i] - lp; } break;
    case 2: {
        double f0 = std::min<double>(fp.value[0], fs * 0.45), q = std::max(1, fp.value[1]);
        double w = 2.0 * PI * f0 / fs, al = std::sin(w) / (2.0 * q), cw = std::cos(w);
        double b0 = al, b2 = -al, a0 = 1 + al, a1 = -2 * cw, a2 = 1 - al;
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (size_t i = 0; i < n; ++i) {
            double o = (b0 * x[i] + b2 * x2 - a1 * y1 - a2 * y2) / a0;
            x2 = x1; x1 = x[i]; y2 = y1; y1 = o; y[i] = o * std::min(q, 4.0);
        }
        break; }
    case 3: { double g = fp.value[1] / 100.0; for (size_t i = 0; i < n; ++i) { lp += lpCoef(p1At(i)) * (x[i] - lp); y[i] = x[i] + g * lp; } break; }
    case 4: { double g = fp.value[1] / 100.0; for (size_t i = 0; i < n; ++i) { lp += lpCoef(p1At(i)) * (x[i] - lp); y[i] = x[i] + g * (x[i] - lp); } break; }
    case 5: case 6: {
        double g = fp.value[1] / 4096.0;
        for (size_t i = 0; i < n; ++i) {
            long D = std::max(1L, (long)std::lround(p1At(i) * fs / 1000.0));
            double xd = (long)i >= D ? x[i - D] : 0.0, yd = (long)i >= D ? y[i - D] : 0.0;
            y[i] = fp.type == 5 ? x[i] + g * yd : -g * x[i] + xd + g * yd;
        }
        break; }
    case 7: {
        long D = fp.value[0]; double fb = fp.value[1] / 4096.0, out = fp.value[2] / 4096.0;
        std::vector<double> d(n, 0.0);
        for (size_t i = 0; i < n; ++i) {
            double dd = (D > 0 && (long)i >= D) ? d[i - D] : 0.0;
            d[i] = x[i] + fb * dd; y[i] = x[i] + out * dd;
        }
        break; }
    case 8: {
        static const long taps[4] = { 997, 1999, 2999, 4001 }; static const double gn[4] = { 1.0, 0.75, 0.5, 0.25 };
        for (size_t i = 0; i < n; ++i) {
            double o = p1At(i) / 4096.0, s = x[i];
            for (int t = 0; t < 4; ++t) if ((long)i >= taps[t]) s += o * gn[t] * x[i - taps[t]];
            y[i] = s;
        }
        break; }
    default:
        for (size_t i = 0; i < n; ++i) { double v = x[i] / 127.0; y[i] = 127.0 * std::tanh(1.5 * v) / std::tanh(1.5); }
        break;
    }
    for (size_t i = 0; i < n; ++i) pcm[a + i] = sat((int)std::lround(y[i]));
}

// ------------------------------------------------------------------ mod2sample
bool renderModule(const std::vector<uint8_t>& mod, int startRow, int endRow, int note, int tempo,
                  bool normalise, Pcm& out, int& rateOut) {
    if (mod.size() < 1084) return false;
    startRow = std::max(0, std::min(62, startRow));
    endRow = std::max(startRow, std::min(63, endRow));
    tempo = std::max(32, std::min(255, tempo));
    int err = 0;
    pt4_song* s = pt4_open(mod.data(), mod.size(), nullptr, &err);
    if (!s) return false;
    int period = notePeriod(note);
    unsigned rate = (unsigned)(3546895 / period);
    rate = std::max(8000u, std::min(192000u, rate));
    rateOut = (int)rate;
    pt4_set_loop(s, 1);
    pt4_set_rate(s, rate);
    pt4_jump(s, 0, startRow, 6, tempo);
    double rowSec = 6.0 * 2.5 / tempo;
    size_t frames = (size_t)std::ceil((endRow - startRow + 1) * rowSec * rate);
    frames = std::min<size_t>(frames, 131070);
    std::vector<int16_t> buf(frames * 2, 0);
    size_t done = 0;
    while (done < frames) {
        size_t chunk = std::min<size_t>(4096, frames - done);
        size_t got = pt4_render_s16(s, buf.data() + done * 2, chunk, rate);
        if (!got) break;
        done += got;
    }
    pt4_close(s);
    if (done < 2) return false;
    out.assign(done & ~(size_t)1, 0);
    int peak = 1;
    std::vector<int> mono(out.size());
    for (size_t i = 0; i < out.size(); ++i) { mono[i] = ((int)buf[i * 2] + buf[i * 2 + 1]) / 2; peak = std::max(peak, std::abs(mono[i])); }
    for (size_t i = 0; i < out.size(); ++i) {
        int v = normalise ? (int)std::lround((double)mono[i] * 127.0 / peak) : mono[i] >> 8;
        out[i] = sat(v);
    }
    return true;
}

} // namespace PT4Ops
