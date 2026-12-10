// Scream Tracker 3 (.s3m) and Impulse Tracker (.it) import and export.
//
// The cell note scale of ProTracker 4.1 is the IT / MIDI one (note = IT note + 1, 61 = C-2 = sample native rate),
// so an IT note i becomes the cell note i + 1 and an S3M note v (octave * 12 + semitone) becomes v + 13, each
// shifted by the whole semitones that the sample's C5Speed needs. The remaining fraction goes into the finetune.
#include "pt4_formats.h"
#include "pt4_xsong.h"
#include "pt4_vst.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <vector>

namespace {

inline uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
inline uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
inline void put16(std::vector<uint8_t>& b, uint32_t v) { b.push_back((uint8_t)(v & 0xFF)); b.push_back((uint8_t)((v >> 8) & 0xFF)); }
inline void put32(std::vector<uint8_t>& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back((uint8_t)((v >> (8 * i)) & 0xFF)); }
inline void putName(std::vector<uint8_t>& b, const char* s, size_t n) {
    size_t i = 0;
    for (; i < n && s[i]; ++i) b.push_back((uint8_t)s[i]);
    for (; i < n; ++i) b.push_back(0);
}

bool readFile(const std::string& path, std::vector<uint8_t>& out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    if (n <= 0) { fclose(f); return false; }
    fseek(f, 0, SEEK_SET);
    out.resize((size_t)n);
    bool ok = fread(out.data(), 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    return ok;
}

bool writeFile(const std::string& path, const std::vector<uint8_t>& data) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = data.empty() || fwrite(data.data(), 1, data.size(), f) == data.size();
    fclose(f);
    return ok;
}

const double kAmigaC2Hz = 3546894.6 / 428.0;   // 8287.14 Hz: the rate of cell note 61 (period 428)
const size_t kMaxPcm = 131070;

// ---- one imported sample ----
struct RawSample {
    std::vector<int8_t> pcm;
    uint32_t loopStart = 0, loopLen = 0;   // loopLen 0 = no loop
    bool pingPong = false;
    int vol = 64;
    double c2spd = 8363.0;
    char name[27] = {};
    int pan = -1;                          // 0..255, -1 = none
};

// loop sanity + ping-pong unrolling into a forward loop
void finishSample(RawSample& rs) {
    if (rs.loopLen < 2 || rs.loopStart >= rs.pcm.size()) { rs.loopStart = 0; rs.loopLen = 0; rs.pingPong = false; return; }
    if (rs.loopStart + rs.loopLen > rs.pcm.size()) rs.loopLen = (uint32_t)rs.pcm.size() - rs.loopStart;
    if (rs.pingPong && rs.loopLen >= 2) {
        uint32_t lEnd = rs.loopStart + rs.loopLen;
        std::vector<int8_t> un;
        un.reserve(lEnd + rs.loopLen);
        un.insert(un.end(), rs.pcm.begin(), rs.pcm.begin() + lEnd);
        for (uint32_t i = 0; i < rs.loopLen; ++i) un.push_back(rs.pcm[lEnd - 1 - i]);
        rs.pcm = std::move(un);
        rs.loopLen *= 2;
        rs.pingPong = false;
    }
}

// ratio > 1: down-sample (area average); ratio < 1: up-sample (cubic)
std::vector<int8_t> resamplePcm(const std::vector<int8_t>& src, double ratio, uint32_t& lStart, uint32_t& lLen) {
    if (src.empty() || std::fabs(ratio - 1.0) < 1e-4) return src;
    size_t newLen = std::max<size_t>(2, (size_t)std::llround((double)src.size() / ratio));
    if (newLen > kMaxPcm) newLen = kMaxPcm;
    newLen &= ~size_t(1);
    std::vector<int8_t> dst(newLen);
    const long n = (long)src.size();
    auto at = [&](long i) -> double { return (double)src[(size_t)std::clamp<long>(i, 0, n - 1)]; };
    for (size_t i = 0; i < newLen; ++i) {
        double v;
        if (ratio > 1.0) {
            double a = (double)i * ratio, b = a + ratio;
            long ka = (long)std::floor(a), kb = std::min<long>(n - 1, (long)std::ceil(b) - 1);
            double sum = 0.0, wsum = 0.0;
            for (long k = ka; k <= kb; ++k) {
                double w = std::min(b, (double)k + 1.0) - std::max(a, (double)k);
                if (w <= 0.0) continue;
                sum += at(k) * w; wsum += w;
            }
            v = wsum > 0.0 ? sum / wsum : at(ka);
        } else {
            double sp = (double)i * ratio;
            long i1 = (long)std::floor(sp);
            double t = sp - (double)i1;
            double p0 = at(i1 - 1), p1 = at(i1), p2 = at(i1 + 1), p3 = at(i1 + 2);
            v = p1 + 0.5 * t * (p2 - p0 + t * (2.0 * p0 - 5.0 * p1 + 4.0 * p2 - p3 + t * (3.0 * (p1 - p2) + p3 - p0)));
        }
        dst[i] = (int8_t)std::clamp((int)std::lround(v), -128, 127);
    }
    if (lLen >= 2) {
        lStart = (uint32_t)std::llround((double)lStart / ratio) & ~1u;
        lLen   = std::max<uint32_t>(2, (uint32_t)std::llround((double)lLen / ratio) & ~1u);
        if (lStart >= newLen) { lStart = 0; lLen = 0; }
        else if (lStart + lLen > newLen) lLen = ((uint32_t)newLen - lStart) & ~1u;
    }
    return dst;
}

// Fits a sample into a tracker slot. Returns the note shift (whole semitones) to add to the cell notes.
int fitSample(const RawSample& rs, PT4Sample& dst, double gain) {
    std::vector<int8_t> pcm = rs.pcm;
    uint32_t lStart = rs.loopStart, lLen = rs.loopLen;
    double c2 = rs.c2spd > 100.0 ? rs.c2spd : 8363.0;
    double semis = 12.0 * std::log2(c2 / kAmigaC2Hz);
    if (pcm.size() > kMaxPcm) {   // longer than a sample can be: shrink and compensate the pitch
        double lenRatio = (double)pcm.size() / (double)kMaxPcm;
        pcm = resamplePcm(pcm, lenRatio, lStart, lLen);
        semis -= 12.0 * std::log2(lenRatio);
    }
    if (pcm.size() & 1) pcm.push_back(0);
    if (pcm.size() > kMaxPcm) pcm.resize(kMaxPcm);
    int shift = (int)std::lround(semis);
    int ft = std::clamp((int)std::lround((semis - shift) * 8.0), -8, 7);

    std::memset(dst.name, 0, sizeof(dst.name));
    std::strncpy(dst.name, rs.name, 22);
    dst.volume     = (uint8_t)std::clamp((int)std::lround(rs.vol * gain), 0, 64);
    dst.finetune   = (int8_t)ft;
    dst.pcmData    = std::move(pcm);
    dst.length     = (uint32_t)dst.pcmData.size();
    dst.loopStart  = (lLen >= 2) ? (lStart & ~1u) : 0;
    dst.loopLength = (lLen >= 2) ? std::max<uint32_t>(2, lLen & ~1u) : 2;
    if (dst.loopStart + dst.loopLength > dst.length) {
        if (dst.length >= 2 && dst.loopStart < dst.length) dst.loopLength = std::max<uint32_t>(2, (dst.length - dst.loopStart) & ~1u);
        else { dst.loopStart = 0; dst.loopLength = 2; }
    }
    return shift;
}

// ---- sample slot assignment: (instrument, sample) pairs -> slots 1..63 ----
using PairKey = std::pair<int, int>;
void assignSlots(const std::map<PairKey, int>& usage, const std::vector<PairKey>& extra, std::map<PairKey, int>& slotOf) {
    bool simple = true;
    std::map<int, int> perInst;
    for (const auto& kv : usage) { if (++perInst[kv.first.first] > 1 || kv.first.first < 1 || kv.first.first >= PT4_MAX_SAMPLES) simple = false; }
    slotOf.clear();
    if (simple) {
        for (const auto& kv : usage) slotOf[kv.first] = kv.first.first;
        for (const auto& e : extra)
            if (e.first >= 1 && e.first < PT4_MAX_SAMPLES && !perInst.count(e.first)) { slotOf[e] = e.first; perInst[e.first] = 1; }
        return;
    }
    std::vector<std::pair<PairKey, int>> all(usage.begin(), usage.end());
    std::stable_sort(all.begin(), all.end(), [](const std::pair<PairKey, int>& a, const std::pair<PairKey, int>& b) { return a.second > b.second; });
    if ((int)all.size() > PT4_MAX_SAMPLES - 1) all.resize(PT4_MAX_SAMPLES - 1);
    std::vector<PairKey> keys;
    for (auto& a : all) keys.push_back(a.first);
    std::sort(keys.begin(), keys.end());
    for (size_t i = 0; i < keys.size(); ++i) slotOf[keys[i]] = (int)i + 1;
}

// ---- cell data of an imported pattern ----
struct SrcCell { int note = -1; int inst = 0; int vol = -1; int cmd = 0; int prm = 0; };   // note: -1 none, 254 cut, 255 off, else raw
struct SrcPat { int rows = 64; std::vector<SrcCell> cells; };   // rows * channels

struct ChState {
    int lastInst = 0, lastNote = -1;
    uint8_t mVol = 0, mPorta = 0, mTone = 0, mVib = 0, mArp = 0, mOff = 0, mRetrig = 0, mTrem = 0, mTremor = 0, mGslide = 0;
    bool panSent = false;
    int pan = 128;
};

struct Fx { uint8_t cmd = 0, prm = 0; bool set = false; };

// Volume slide of S3M/IT D (and K / L when plain): returns MOD effect A / EAx / EBx.
// When both nibbles are set, Scream Tracker slides up (high nibble) and Impulse Tracker slides down (low nibble).
Fx volSlide(int p, ChState& m, bool allowFine, bool itBothDown) {
    Fx f;
    if (p == 0) p = m.mVol; else m.mVol = (uint8_t)p;
    int hi = p >> 4, lo = p & 15;
    if (p == 0) return f;
    if (lo == 0)                 { f.cmd = 0x0A; f.prm = (uint8_t)(hi << 4); }
    else if (hi == 0)            { f.cmd = 0x0A; f.prm = (uint8_t)lo; }
    else if (hi == 15 && allowFine) { f.cmd = 0x0E; f.prm = (uint8_t)(0xB0 | lo); }
    else if (lo == 15 && allowFine) { f.cmd = 0x0E; f.prm = (uint8_t)(0xA0 | hi); }
    else if (hi == 15)           { f.cmd = 0x0A; f.prm = (uint8_t)lo; }
    else if (lo == 15)           { f.cmd = 0x0A; f.prm = (uint8_t)(hi << 4); }
    else if (itBothDown)        { f.cmd = 0x0A; f.prm = (uint8_t)lo; }
    else                         { f.cmd = 0x0A; f.prm = (uint8_t)(hi << 4); }
    f.set = true;
    return f;
}

// Effect letter (A = 1 .. Z = 26) of S3M / IT -> MOD effect. gvol: global volume 0..64 (updated by V).
Fx mapEffect(bool it, int letter, int p, ChState& m, int& gvol, const std::vector<int>& orderMap) {
    Fx f;
    switch (letter) {
    case 1: if (p >= 1 && p <= 31) { f.cmd = 0x0F; f.prm = (uint8_t)p; f.set = true; } break;   // A speed
    case 2: { int t = (p < (int)orderMap.size()) ? orderMap[(size_t)p] : p; f.cmd = 0x0B; f.prm = (uint8_t)std::clamp(t, 0, 127); f.set = true; break; }   // B jump
    case 3: {   // C pattern break: BCD in S3M, hex in IT; the MOD effect D is BCD
        int row = it ? p : ((p >> 4) * 10 + (p & 15));
        row = std::clamp(row, 0, 63);
        f.cmd = 0x0D; f.prm = (uint8_t)(((row / 10) << 4) | (row % 10)); f.set = true; break;
    }
    case 4: f = volSlide(p, m, true, it); break;   // D
    case 5: case 6: {   // E porta down / F porta up (E and F share the memory)
        if (p == 0) p = m.mPorta; else m.mPorta = (uint8_t)p;
        if (p == 0) break;
        uint8_t base = (letter == 5) ? 0x02 : 0x01;
        if (p >= 0xF0) { f.cmd = 0x0E; f.prm = (uint8_t)(((letter == 5) ? 0x20 : 0x10) | (p & 15)); }
        else if (p >= 0xE0) { int v = std::max(1, ((p & 15) + 2) / 4); f.cmd = 0x0E; f.prm = (uint8_t)(((letter == 5) ? 0x20 : 0x10) | std::min(v, 15)); }
        else { f.cmd = base; f.prm = (uint8_t)p; }
        f.set = true; break;
    }
    case 7: if (p) m.mTone = (uint8_t)p; f.cmd = 0x03; f.prm = m.mTone; f.set = true; break;   // G tone porta
    case 8: case 21: {   // H vibrato / U fine vibrato
        int x = p >> 4, y = p & 15;
        if (letter == 21) y = std::max(y ? 1 : 0, (y + 2) / 4);
        if (x == 0) x = m.mVib >> 4;
        if (y == 0 && (p & 15) == 0) y = m.mVib & 15;
        m.mVib = (uint8_t)((x << 4) | y);
        f.cmd = 0x04; f.prm = m.mVib; f.set = true; break;
    }
    case 9: break;   // I tremor is played by the modern engine, not as tremolo
    case 10: if (p) m.mArp = (uint8_t)p; f.cmd = 0x00; f.prm = m.mArp; f.set = (m.mArp != 0); break;   // J arpeggio
    case 11: { Fx v = volSlide(p, m, false, it); f.cmd = 0x06; f.prm = (v.cmd == 0x0A) ? v.prm : 0; f.set = true; break; }   // K vibrato + vol slide
    case 12: { Fx v = volSlide(p, m, false, it); f.cmd = 0x05; f.prm = (v.cmd == 0x0A) ? v.prm : 0; f.set = true; break; }   // L tone porta + vol slide
    case 15: if (p) m.mOff = (uint8_t)p; f.cmd = 0x09; f.prm = m.mOff; f.set = true; break;   // O sample offset
    case 17: {   // Q retrig (+ volume change)
        if (p == 0) p = m.mRetrig; else m.mRetrig = (uint8_t)p;
        int y = p & 15;
        if (y) { f.cmd = 0x0E; f.prm = (uint8_t)(0x90 | y); f.set = true; }
        break;
    }
    case 18: if (p) m.mTrem = (uint8_t)p; f.cmd = 0x07; f.prm = m.mTrem; f.set = true; break;   // R tremolo
    case 19: {   // S special
        int sub = p >> 4, v = p & 15;
        switch (sub) {
        case 0x0: f.cmd = 0x0E; f.prm = (uint8_t)(0x00 | v); f.set = true; break;
        case 0x1: f.cmd = 0x0E; f.prm = (uint8_t)(0x30 | v); f.set = true; break;
        case 0x3: f.cmd = 0x0E; f.prm = (uint8_t)(0x40 | (v & 3)); f.set = true; break;
        case 0x4: f.cmd = 0x0E; f.prm = (uint8_t)(0x70 | (v & 3)); f.set = true; break;
        case 0x8: f.cmd = 0x08; f.prm = (uint8_t)(v * 17); m.pan = f.prm; m.panSent = true; f.set = true; break;
        case 0xB: f.cmd = 0x0E; f.prm = (uint8_t)(0x60 | v); f.set = true; break;
        case 0xC: f.cmd = 0x0E; f.prm = (uint8_t)(0xC0 | v); f.set = true; break;
        case 0xD: f.cmd = 0x0E; f.prm = (uint8_t)(0xD0 | v); f.set = true; break;
        case 0xE: f.cmd = 0x0E; f.prm = (uint8_t)(0xE0 | v); f.set = true; break;
        case 0xF: f.cmd = 0x0E; f.prm = (uint8_t)(0xF0 | v); f.set = true; break;
        default: break;
        }
        break;
    }
    case 20: if (p >= 0x20) { f.cmd = 0x0F; f.prm = (uint8_t)std::min(p, 255); f.set = true; } break;   // T tempo
    case 22: (void)gvol; break;   // V global volume is played by the modern engine
    case 24: f.cmd = 0x08; f.prm = (uint8_t)std::min(p, 255); m.pan = f.prm; m.panSent = true; f.set = true; break;   // X pan
    default: break;
    }
    return f;
}

// Shared pattern conversion: source patterns -> tracker patterns.
struct ImportCtx {
    int numCh = 4;
    bool it = false;
    int initSpeed = 6, initTempo = 125;
    int gvol = 64;
    std::vector<int> chPan;                       // default pan per source channel (0..255) or -1
    std::vector<int> chMapSrcToDst;               // source channel -> tracker channel (or -1)
    std::vector<SrcPat> pats;                     // source patterns
    std::vector<int> orders;                      // source order list (pattern numbers, markers removed by the caller)
    int numSrcCh = 32;
    // returns slot (0 = none) and the shift of the sample for (instrument, note)
    std::function<bool(int ins, int note, int& slot, int& note2)> resolve;
    std::vector<int> slotShift;                   // per slot
    std::vector<int> slotPan;                     // per slot (0..255 or -1)
};

} // namespace

namespace {

bool convertPatterns(PT4Tracker& tr, ImportCtx& cx, const std::vector<int>& srcOrders /* raw list incl. markers */, std::string& err) {
    // split patterns longer than 64 rows
    struct Slice { int pat, start, rows; };
    std::vector<Slice> slices;
    std::vector<int> firstPt(cx.pats.size(), 0), chunks(cx.pats.size(), 1);
    for (size_t p = 0; p < cx.pats.size(); ++p) {
        firstPt[p] = (int)slices.size();
        int rows = cx.pats[p].rows;
        int ch = std::max(1, (rows + PT4_PATTERN_ROWS - 1) / PT4_PATTERN_ROWS);
        chunks[p] = ch;
        for (int k = 0; k < ch && (int)slices.size() < PT4_MAX_PATTERNS; ++k)
            slices.push_back({ (int)p, k * PT4_PATTERN_ROWS, std::min(PT4_PATTERN_ROWS, rows - k * PT4_PATTERN_ROWS) });
    }
    if (slices.empty()) { err = "NO PATTERNS"; return false; }

    // order list: markers 254 (skip) / 255 (end) are removed; orderMap = old index -> new index
    std::vector<uint8_t> newOrders;
    std::vector<int> orderMap(srcOrders.size() + 1, 0);
    for (size_t i = 0; i < srcOrders.size(); ++i) {
        orderMap[i] = (int)newOrders.size();
        int o = srcOrders[i];
        if (o == 255) { for (size_t k = i + 1; k < orderMap.size(); ++k) orderMap[k] = (int)newOrders.size(); break; }
        if (o == 254 || o >= (int)cx.pats.size()) continue;
        for (int k = 0; k < chunks[(size_t)o] && newOrders.size() < 128; ++k) newOrders.push_back((uint8_t)std::min(firstPt[(size_t)o] + k, (int)slices.size() - 1));
    }
    if (newOrders.empty()) newOrders.push_back(0);
    tr.setSongLength((int)newOrders.size());
    for (size_t i = 0; i < newOrders.size(); ++i) { tr.ensurePattern(newOrders[i]); tr.setOrderPattern((int)i, newOrders[i]); }

    std::vector<ChState> st((size_t)cx.numSrcCh);
    for (size_t pi = 0; pi < slices.size(); ++pi) {
        const Slice& sl = slices[pi];
        const SrcPat& sp = cx.pats[(size_t)sl.pat];
        tr.ensurePattern((int)pi);
        for (int lr = 0; lr < sl.rows; ++lr) {
            int r = sl.start + lr;
            for (int sc = 0; sc < cx.numSrcCh; ++sc) {
                int dc = (sc < (int)cx.chMapSrcToDst.size()) ? cx.chMapSrcToDst[(size_t)sc] : -1;
                const SrcCell& c = sp.cells[(size_t)r * cx.numSrcCh + sc];
                ChState& m = st[(size_t)sc];
                // keep the per-channel state running even for unmapped channels (cheap)
                if (dc < 0) continue;
                PT4Cell& dst = tr.getCell((int)pi, lr, dc);

                if (c.inst > 0) m.lastInst = c.inst;
                bool noteOn = (c.note >= 0 && c.note < 254);
                int slot = 0, note2 = c.note;
                int refNote = noteOn ? c.note : (m.lastNote >= 0 ? m.lastNote : (cx.it ? 60 : 48));
                bool haveSlot = m.lastInst > 0 && cx.resolve(m.lastInst, refNote, slot, note2);
                if (noteOn) m.lastNote = c.note;
                if (haveSlot && slot > 0 && (c.inst > 0 || noteOn)) dst.sample = (uint8_t)slot;

                if (noteOn && haveSlot && slot > 0) {
                    int n = cx.it ? (note2 + 1) : (note2 + 13);
                    n += cx.slotShift[(size_t)slot];
                    while (n < 1) n += 12;
                    while (n > PT4_NOTE_MAX) n -= 12;
                    dst.note = (uint8_t)n;
                } else if (noteOn) {
                    dst.sample = 0;   // no sample behind this note: silent
                }

                // tremor, global volume and global volume slide stay as themselves
                if (c.cmd == 9) {
                    if (c.prm) m.mTremor = (uint8_t)c.prm;
                    dst.mcmd = 1; dst.mprm = c.prm ? (uint8_t)c.prm : m.mTremor;
                } else if (c.cmd == 22) {
                    int mx = cx.it ? 128 : 64;
                    dst.mcmd = 2; dst.mprm = (uint8_t)std::clamp(c.prm, 0, mx);
                } else if (cx.it && c.cmd == 23) {
                    if (c.prm) m.mGslide = (uint8_t)c.prm;
                    dst.mcmd = 3; dst.mprm = c.prm ? (uint8_t)c.prm : m.mGslide;
                }
                // main effect
                Fx fx;
                if (cx.it && c.cmd == 13) {
                    fx.set = true; fx.cmd = 0x0C; fx.prm = (uint8_t)std::min(64, c.prm);
                } else if (c.cmd > 0 && dst.mcmd == 0) fx = mapEffect(cx.it, c.cmd, c.prm, m, cx.gvol, orderMap);
                bool fxEmpty = !fx.set;
                uint8_t outFx = fx.cmd, outPrm = fx.prm;

                // volume column
                int v = c.vol;
                if (v >= 0) {
                    if (!cx.it || v <= 64) {
                        dst.vol = (uint8_t)std::clamp(v, 0, 64);
                    } else if (v >= 65 && v <= 74) { if (fxEmpty) { outFx = 0x0E; outPrm = (uint8_t)(0xA0 | std::min(15, v - 65)); fxEmpty = false; } }
                    else if (v >= 75 && v <= 84) { if (fxEmpty) { outFx = 0x0E; outPrm = (uint8_t)(0xB0 | std::min(15, v - 75)); fxEmpty = false; } }
                    else if (v >= 85 && v <= 94) { if (fxEmpty) { outFx = 0x0A; outPrm = (uint8_t)((v - 85) << 4); fxEmpty = false; } }
                    else if (v >= 95 && v <= 104) { if (fxEmpty) { outFx = 0x0A; outPrm = (uint8_t)(v - 95); fxEmpty = false; } }
                    else if (v >= 105 && v <= 114) { if (fxEmpty) { outFx = 0x02; outPrm = (uint8_t)((v - 105) * 4); fxEmpty = false; } }
                    else if (v >= 115 && v <= 124) { if (fxEmpty) { outFx = 0x01; outPrm = (uint8_t)((v - 115) * 4); fxEmpty = false; } }
                    else if (v >= 128 && v <= 192) {
                        m.pan = std::min(255, (v - 128) * 4); m.panSent = true;
                        if (fxEmpty) { outFx = 0x08; outPrm = (uint8_t)m.pan; fxEmpty = false; }
                    } else if (v >= 193 && v <= 202) {
                        static const uint8_t tp[10] = { 0, 1, 4, 8, 16, 32, 64, 96, 128, 255 };
                        if (tp[v - 193]) m.mTone = tp[v - 193];
                        if (fxEmpty) { outFx = 0x03; outPrm = m.mTone; fxEmpty = false; }
                    } else if (v >= 203 && v <= 212) {
                        m.mVib = (uint8_t)((m.mVib & 0xF0) | (v - 203));
                        if (fxEmpty) { outFx = 0x04; outPrm = m.mVib; fxEmpty = false; }
                    }
                }
                // IT note off releases the envelope. A cut, and an S3M key-off, still silence the channel.
                if (cx.it && c.note == 255 && dst.mcmd == 0) dst.mcmd = 4;
                else if ((c.note == 254 || c.note == 255) && fxEmpty) { outFx = 0x0C; outPrm = 0; fxEmpty = false; }

                // default panning of the channel / sample on its first note
                if (fxEmpty && noteOn && !m.panSent && cx.numCh > 4) {
                    int pan = (haveSlot && slot > 0 && cx.slotPan[(size_t)slot] >= 0) ? cx.slotPan[(size_t)slot] : (sc < (int)cx.chPan.size() ? cx.chPan[(size_t)sc] : -1);
                    if (pan >= 0 && pan != 128) { outFx = 0x08; outPrm = (uint8_t)pan; m.pan = pan; m.panSent = true; fxEmpty = false; }
                }
                dst.effect = outFx; dst.param = outPrm;
            }
        }
        // a pattern shorter than 64 rows ends with D00 on its last row
        if (sl.rows < PT4_PATTERN_ROWS) {
            int lastR = sl.rows - 1;
            bool hasBreak = false;
            for (int c = 0; c < cx.numCh; ++c) { uint8_t f = tr.getCell((int)pi, lastR, c).effect; if (f == 0x0D || f == 0x0B) { hasBreak = true; break; } }
            if (!hasBreak)
                for (int c = cx.numCh - 1; c >= 0; --c) {
                    PT4Cell& cell = tr.getCell((int)pi, lastR, c);
                    if (cell.effect == 0 && cell.param == 0) { cell.effect = 0x0D; cell.param = 0; break; }
                }
        }
    }

    // initial speed / tempo on the first row
    int firstPat = newOrders[0];
    bool hasSpd = false, hasBpm = false;
    for (int c = 0; c < cx.numCh; ++c) {
        const PT4Cell& cell = tr.getCell(firstPat, 0, c);
        if (cell.effect == 0x0F) { if (cell.param >= 1 && cell.param <= 31) hasSpd = true; else if (cell.param >= 32) hasBpm = true; }
    }
    auto inject = [&](uint8_t fx, uint8_t prm) {
        for (int c = cx.numCh - 1; c >= 0; --c) {
            PT4Cell& cell = tr.getCell(firstPat, 0, c);
            if (cell.effect == 0 && cell.param == 0) { cell.effect = fx; cell.param = prm; return; }
        }
    };
    if (cx.initSpeed != 6 && !hasSpd) inject(0x0F, (uint8_t)std::clamp(cx.initSpeed, 1, 31));
    if (cx.initTempo != 125 && !hasBpm) inject(0x0F, (uint8_t)std::clamp(cx.initTempo, 32, 255));
    return true;
}

} // namespace

// =============================================================================================
// S3M import
// =============================================================================================
bool pt4_load_s3m(const std::string& path, PT4Tracker& tr, std::string& err) {
    auto extSong = std::make_shared<pt4x::Song>();
    if (!pt4x::loadModule(path, *extSong, err)) return false;
    tr.setExtSong(std::move(extSong));
    return true;
    std::vector<uint8_t> d;
    if (!readFile(path, d) || d.size() < 96) { err = "CANNOT READ S3M FILE"; return false; }
    if (std::memcmp(d.data() + 44, "SCRM", 4) != 0) { err = "NOT AN S3M FILE"; return false; }
    char nameBuf[29] = {};
    std::memcpy(nameBuf, d.data(), 28);
    int ordNum = le16(d.data() + 32), insNum = le16(d.data() + 34), patNum = le16(d.data() + 36);
    int ffi = le16(d.data() + 42);
    int gv = d[48], speed = d[49], tempo = d[50], mv = d[51], dp = d[53];
    if (ordNum < 1 || ordNum > 256 || insNum > 255 || patNum > 255) { err = "INVALID S3M HEADER"; return false; }
    size_t pos = 96;
    if (pos + (size_t)ordNum + (size_t)insNum * 2 + (size_t)patNum * 2 > d.size()) { err = "TRUNCATED S3M FILE"; return false; }
    std::vector<int> orders(ordNum);
    for (int i = 0; i < ordNum; ++i) orders[(size_t)i] = d[pos + (size_t)i];
    pos += (size_t)ordNum;
    std::vector<uint32_t> insPtr(insNum), patPtr(patNum);
    for (int i = 0; i < insNum; ++i) insPtr[(size_t)i] = (uint32_t)le16(d.data() + pos + (size_t)i * 2) * 16;
    pos += (size_t)insNum * 2;
    for (int i = 0; i < patNum; ++i) patPtr[(size_t)i] = (uint32_t)le16(d.data() + pos + (size_t)i * 2) * 16;
    pos += (size_t)patNum * 2;
    uint8_t chPanTab[32] = {};
    if (dp == 252 && pos + 32 <= d.size()) std::memcpy(chPanTab, d.data() + pos, 32);

    ImportCtx cx;
    cx.it = false; cx.numSrcCh = 32;
    cx.initSpeed = std::clamp(speed ? speed : 6, 1, 31); cx.initTempo = std::clamp(tempo >= 32 ? tempo : 125, 32, 255);
    cx.gvol = std::clamp(gv ? gv : 64, 0, 64);

    // channel setup
    std::vector<int> chPan(32, -1);
    bool pcmCh[32] = {};
    for (int c = 0; c < 32; ++c) {
        int s = d[64 + c];
        if (s < 16) {
            pcmCh[c] = true;
            if (mv & 0x80) chPan[(size_t)c] = (s < 8) ? 0x33 : 0xCC;
            if ((mv & 0x80) && (chPanTab[c] & 0x20)) chPan[(size_t)c] = (chPanTab[c] & 15) * 17;
        }
    }
    cx.chPan = chPan;

    // patterns
    cx.pats.resize((size_t)std::max(1, patNum));
    for (int p = 0; p < patNum; ++p) {
        SrcPat& sp = cx.pats[(size_t)p];
        sp.rows = 64; sp.cells.assign((size_t)64 * 32, SrcCell());
        size_t off = patPtr[(size_t)p];
        if (off == 0 || off + 2 > d.size()) continue;
        size_t len = le16(d.data() + off);
        size_t q = off + 2, end = std::min(d.size(), off + len);
        int row = 0;
        while (q < end && row < 64) {
            uint8_t b = d[q++];
            if (b == 0) { ++row; continue; }
            int ch = b & 31;
            SrcCell cell;
            if (b & 0x20) { if (q + 2 > end) break; int nb = d[q++]; cell.inst = d[q++]; cell.note = (nb == 255) ? -1 : (nb == 254 ? 254 : (nb >> 4) * 12 + (nb & 15)); }
            if (b & 0x40) { if (q >= end) break; int v = d[q++]; cell.vol = (v == 255) ? -1 : v; }
            if (b & 0x80) { if (q + 2 > end) break; cell.cmd = d[q++]; cell.prm = d[q++]; }
            SrcCell& dst = sp.cells[(size_t)row * 32 + (size_t)ch];
            dst = cell;
        }
    }

    // used channels and instruments
    bool chUsed[32] = {};
    std::map<PairKey, int> usage;
    for (auto& sp : cx.pats) {
        int last[32] = {};
        for (int r = 0; r < sp.rows; ++r)
            for (int c = 0; c < 32; ++c) {
                const SrcCell& cell = sp.cells[(size_t)r * 32 + (size_t)c];
                if (cell.note != -1 || cell.inst || cell.vol >= 0 || cell.cmd) { if (pcmCh[c]) chUsed[c] = true; }
                if (cell.inst) last[c] = cell.inst;
                if (cell.note >= 0 && cell.note < 254 && last[c] > 0) usage[{ last[c], 1 }]++;
            }
    }
    cx.chMapSrcToDst.assign(32, -1);
    int nCh = 0;
    for (int c = 0; c < 32; ++c) if (chUsed[c]) cx.chMapSrcToDst[(size_t)c] = nCh++;
    cx.numCh = std::clamp(std::max(nCh, 4), 1, 32);

    // samples
    std::vector<RawSample> smps((size_t)insNum + 1);
    std::vector<PairKey> extra;
    for (int i = 1; i <= insNum; ++i) {
        uint32_t off = insPtr[(size_t)i - 1];
        if (off == 0 || off + 80 > d.size()) continue;
        const uint8_t* h = d.data() + off;
        RawSample& rs = smps[(size_t)i];
        std::memcpy(rs.name, h + 48, 26);
        if (h[0] != 1) continue;   // empty / adlib
        uint32_t memseg = ((uint32_t)h[13] << 16) | le16(h + 14);
        uint32_t len = le32(h + 16), ls = le32(h + 20), le = le32(h + 24);
        rs.vol = std::min<int>(64, h[28]);
        int flags = h[31];
        rs.c2spd = (double)le32(h + 32);
        bool is16 = (flags & 4) != 0, stereo = (flags & 2) != 0;
        size_t dataPos = (size_t)memseg * 16;
        size_t bytes = (size_t)len * (is16 ? 2 : 1) * (stereo ? 2 : 1);
        if (len == 0 || dataPos >= d.size()) continue;
        if (dataPos + bytes > d.size()) { len = (uint32_t)((d.size() - dataPos) / ((is16 ? 2 : 1) * (stereo ? 2 : 1))); }
        len = std::min<uint32_t>(len, 8u * 1024 * 1024);
        rs.pcm.resize(len);
        for (uint32_t k = 0; k < len; ++k) {
            int v;
            if (is16) { int s = (int)le16(d.data() + dataPos + (size_t)k * 2); if (ffi != 1) s -= 32768; else if (s >= 32768) s -= 65536; v = s >> 8; }
            else { v = d[dataPos + k]; if (ffi != 1) v -= 128; else v = (int8_t)v; }
            rs.pcm[k] = (int8_t)std::clamp(v, -128, 127);
        }
        if ((flags & 1) && le > ls + 1) { rs.loopStart = ls; rs.loopLen = std::min<uint32_t>(le, len) - std::min(ls, len); }
        finishSample(rs);
        extra.push_back({ i, 1 });
    }
    // only instruments with data count
    for (auto it = usage.begin(); it != usage.end();) {
        if (it->first.first > insNum || smps[(size_t)it->first.first].pcm.empty()) it = usage.erase(it); else ++it;
    }
    std::map<PairKey, int> slotOf;
    assignSlots(usage, extra, slotOf);

    tr.newSong(cx.numCh);
    tr.beginModern((uint8_t)cx.gvol, 0, 0);
    tr.setSongName(nameBuf);
    tr.setSpeed(cx.initSpeed);
    tr.setTempo(cx.initTempo);
    PT4Vst::get().clearAll();
    cx.slotShift.assign(PT4_MAX_SAMPLES, 0);
    cx.slotPan.assign(PT4_MAX_SAMPLES, -1);
    for (const auto& kv : slotOf) {
        int slot = kv.second, ins = kv.first.first;
        if (slot < 1 || slot >= PT4_MAX_SAMPLES || ins > insNum) continue;
        cx.slotShift[(size_t)slot] = fitSample(smps[(size_t)ins], tr.sampleAt(slot), 1.0);
    }
    cx.resolve = [&](int ins, int note, int& slot, int& note2) -> bool {
        auto it = slotOf.find({ ins, 1 });
        if (it == slotOf.end()) return false;
        slot = it->second; note2 = note;
        return true;
    };

    std::vector<int> rawOrders(orders.begin(), orders.end());
    if (!convertPatterns(tr, cx, rawOrders, err)) return false;
    tr.rebuildLibpt4Song(false);
    return true;
}

// =============================================================================================
// IT import
// =============================================================================================
namespace {

struct BitReader {
    const uint8_t* d; size_t size, pos = 0; uint32_t buf = 0; int bits = 0;
    BitReader(const uint8_t* p, size_t n) : d(p), size(n) {}
    uint32_t read(int n) {
        while (bits < n) { buf |= (uint32_t)(pos < size ? d[pos] : 0) << bits; ++pos; bits += 8; }
        uint32_t v = buf & ((n >= 32) ? 0xFFFFFFFFu : ((1u << n) - 1));
        buf >>= n; bits -= n;
        return v;
    }
};

// IT214 / IT215 sample decompression (8 or 16 bit); returns compressed bytes consumed
size_t itDecompress(const uint8_t* src, size_t srcLen, uint32_t len, bool is16, bool it215, std::vector<int16_t>& out) {
    out.assign(len, 0);
    size_t sp = 0; uint32_t done = 0;
    const uint32_t blockMax = is16 ? 0x4000 : 0x8000;
    while (done < len && sp + 2 <= srcLen) {
        size_t clen = le16(src + sp); sp += 2;
        if (sp + clen > srcLen) clen = srcLen - sp;
        BitReader br(src + sp, clen);
        sp += clen;
        uint32_t blk = std::min<uint32_t>(blockMax, len - done), n = 0;
        int width = is16 ? 17 : 9;
        int32_t d1 = 0, d2 = 0;
        while (n < blk) {
            if (br.pos > br.size + 4) break;
            if (width < 1 || width > (is16 ? 17 : 9)) break;
            uint32_t value = br.read(width);
            if (!is16) {
                if (width < 7) {
                    if (value == (1u << (width - 1))) { value = br.read(3) + 1; width = (value < (uint32_t)width) ? (int)value : (int)value + 1; continue; }
                } else if (width < 9) {
                    uint32_t border = (0xFFu >> (9 - width)) - 4;
                    if (value > border && value <= border + 8) { value -= border; width = (value < (uint32_t)width) ? (int)value : (int)value + 1; continue; }
                } else if (width == 9) {
                    if (value & 0x100) { width = (int)(value & 0xFF) + 1; continue; }
                } else break;
                int32_t v;
                if (width < 8) { int shift = 8 - width; v = (int8_t)(value << shift); v >>= shift; }
                else v = (int8_t)value;
                d1 += v; d2 += d1;
                out[done + n] = (int16_t)((int8_t)(it215 ? d2 : d1) * 256);
            } else {
                if (width < 7) {
                    if (value == (1u << (width - 1))) { value = br.read(4) + 1; width = (value < (uint32_t)width) ? (int)value : (int)value + 1; continue; }
                } else if (width < 17) {
                    uint32_t border = (0xFFFFu >> (17 - width)) - 8;
                    if (value > border && value <= border + 16) { value -= border; width = (value < (uint32_t)width) ? (int)value : (int)value + 1; continue; }
                } else if (width == 17) {
                    if (value & 0x10000) { width = (int)(value & 0xFF) + 1; continue; }
                } else break;
                int32_t v;
                if (width < 16) { int shift = 16 - width; v = (int16_t)(value << shift); v >>= shift; }
                else v = (int16_t)value;
                d1 += v; d2 += d1;
                out[done + n] = (int16_t)(it215 ? d2 : d1);
            }
            ++n;
        }
        done += blk;
    }
    return sp;
}

} // namespace

bool pt4_load_it(const std::string& path, PT4Tracker& tr, std::string& err) {
    auto extSong = std::make_shared<pt4x::Song>();
    if (!pt4x::loadModule(path, *extSong, err)) return false;
    tr.setExtSong(std::move(extSong));
    return true;
    std::vector<uint8_t> d;
    if (!readFile(path, d) || d.size() < 192) { err = "CANNOT READ IT FILE"; return false; }
    if (std::memcmp(d.data(), "IMPM", 4) != 0) { err = "NOT AN IT FILE (COMPRESSED / MODPLUG IT?)"; return false; }
    char nameBuf[27] = {};
    std::memcpy(nameBuf, d.data() + 4, 26);
    int ordNum = le16(d.data() + 32), insNum = le16(d.data() + 34), smpNum = le16(d.data() + 36), patNum = le16(d.data() + 38);
    int cmwt = le16(d.data() + 42), flags = le16(d.data() + 44);
    int gv = d[48], speed = d[50], tempo = d[51];
    bool useInst = (flags & 4) != 0;
    if (ordNum > 256 || insNum > 255 || smpNum > 255 || patNum > 255) { err = "INVALID IT HEADER"; return false; }
    size_t pos = 192;
    size_t need = pos + (size_t)ordNum + ((size_t)insNum + smpNum + patNum) * 4;
    if (need > d.size()) { err = "TRUNCATED IT FILE"; return false; }
    std::vector<int> orders(ordNum);
    for (int i = 0; i < ordNum; ++i) orders[(size_t)i] = d[pos + (size_t)i];
    pos += (size_t)ordNum;
    std::vector<uint32_t> insPtr(insNum), smpPtr(smpNum), patPtr(patNum);
    for (int i = 0; i < insNum; ++i) insPtr[(size_t)i] = le32(d.data() + pos + (size_t)i * 4);
    pos += (size_t)insNum * 4;
    for (int i = 0; i < smpNum; ++i) smpPtr[(size_t)i] = le32(d.data() + pos + (size_t)i * 4);
    pos += (size_t)smpNum * 4;
    for (int i = 0; i < patNum; ++i) patPtr[(size_t)i] = le32(d.data() + pos + (size_t)i * 4);

    ImportCtx cx;
    cx.it = true; cx.numSrcCh = 64;
    cx.initSpeed = std::clamp(speed ? speed : 6, 1, 31); cx.initTempo = std::clamp(tempo >= 32 ? tempo : 125, 32, 255);
    cx.gvol = std::clamp(gv ? gv : 128, 0, 128);
    cx.chPan.assign(64, -1);
    // channel pan table at offset 0x40: 0..64 (32 = center), 100 = surround, +128 = channel disabled
    for (int c = 0; c < 64; ++c) { int p = d[64 + c]; cx.chPan[(size_t)c] = (p <= 64) ? std::min(255, p * 4) : -1; }

    // patterns
    cx.pats.resize((size_t)std::max(1, patNum));
    for (int p = 0; p < patNum; ++p) {
        SrcPat& sp = cx.pats[(size_t)p];
        sp.rows = 64;
        size_t off = patPtr[(size_t)p];
        if (off == 0 || off + 8 > d.size()) { sp.cells.assign((size_t)64 * 64, SrcCell()); continue; }
        size_t len = le16(d.data() + off);
        int rows = std::clamp((int)le16(d.data() + off + 2), 1, 200);
        sp.rows = rows;
        sp.cells.assign((size_t)rows * 64, SrcCell());
        size_t q = off + 8, end = std::min(d.size(), q + len);
        uint8_t lastMask[64] = {}; int lastNote[64] = {}, lastInst[64] = {}, lastVol[64]; int lastCmd[64] = {}, lastPrm[64] = {};
        for (int i = 0; i < 64; ++i) lastVol[i] = -1;
        int row = 0;
        while (q < end && row < rows) {
            uint8_t cv = d[q++];
            if (cv == 0) { ++row; continue; }
            int ch = (cv - 1) & 63;
            if (cv & 0x80) { if (q >= end) break; lastMask[ch] = d[q++]; }
            uint8_t mask = lastMask[ch];
            SrcCell cell;
            if (mask & 1) { if (q >= end) break; lastNote[ch] = d[q++]; }
            if (mask & 2) { if (q >= end) break; lastInst[ch] = d[q++]; }
            if (mask & 4) { if (q >= end) break; lastVol[ch] = d[q++]; }
            if (mask & 8) { if (q + 2 > end) break; lastCmd[ch] = d[q++]; lastPrm[ch] = d[q++]; }
            if (mask & 0x11) cell.note = (lastNote[ch] == 253) ? 255 : lastNote[ch];
            if (mask & 0x22) cell.inst = lastInst[ch];
            if (mask & 0x44) cell.vol = lastVol[ch];
            if (mask & 0x88) { cell.cmd = lastCmd[ch]; cell.prm = lastPrm[ch]; }
            sp.cells[(size_t)row * 64 + (size_t)ch] = cell;
        }
    }

    // samples
    std::vector<RawSample> smps((size_t)smpNum + 1);
    std::vector<bool> smpOk((size_t)smpNum + 1, false);
    for (int i = 1; i <= smpNum; ++i) {
        uint32_t off = smpPtr[(size_t)i - 1];
        if (off == 0 || off + 80 > d.size() || std::memcmp(d.data() + off, "IMPS", 4) != 0) continue;
        const uint8_t* h = d.data() + off;
        RawSample& rs = smps[(size_t)i];
        std::memcpy(rs.name, h + 0x14, 26);
        int sflags = h[0x12], cvt = h[0x2E], dfp = h[0x2F];
        int gvl = h[0x11];
        rs.vol = std::min<int>(64, h[0x13]) * std::min(64, gvl) / 64;
        uint32_t len = le32(h + 0x30), ls = le32(h + 0x34), le = le32(h + 0x38);
        rs.c2spd = (double)le32(h + 0x3C);
        uint32_t sls = le32(h + 0x40), sle = le32(h + 0x44), ptr = le32(h + 0x48);
        if (dfp & 0x80) rs.pan = std::min(255, (dfp & 0x7F) * 4);
        if (!(sflags & 1) || len == 0 || ptr >= d.size()) continue;
        bool is16 = (sflags & 2) != 0, stereo = (sflags & 4) != 0, comp = (sflags & 8) != 0;
        len = std::min<uint32_t>(len, 16u * 1024 * 1024);
        std::vector<int16_t> s16;
        if (comp) {
            bool it215 = (cvt & 4) != 0;
            size_t used = itDecompress(d.data() + ptr, d.size() - ptr, len, is16, it215, s16);
            if (stereo && ptr + used < d.size()) {
                std::vector<int16_t> s16R;
                itDecompress(d.data() + ptr + used, d.size() - (ptr + used), len, is16, it215, s16R);
                for (uint32_t k = 0; k < len; ++k) s16[k] = (int16_t)(((int32_t)s16[k] + (int32_t)s16R[k]) / 2);
            }
        } else {
            s16.resize(len);
            size_t bps = is16 ? 2 : 1;
            size_t avail = (d.size() - ptr) / bps;
            int32_t acc = 0;
            for (uint32_t k = 0; k < len; ++k) {
                if (k >= avail) { s16[k] = 0; continue; }
                int v;
                if (is16) {
                    v = (int16_t)le16(d.data() + ptr + (size_t)k * 2);
                    if (cvt & 4) { acc = (int16_t)(acc + v); v = acc; }
                    if (!(cvt & 1)) v = (int)(uint16_t)(v) - 32768;
                } else {
                    v = (int8_t)d[ptr + k];
                    if (cvt & 4) { acc = (int8_t)(acc + v); v = acc; }
                    if (!(cvt & 1)) v = (int)(uint8_t)(v) - 128;
                    v *= 256;
                }
                s16[k] = (int16_t)v;
            }
            if (stereo && avail > len) {
                size_t rBase = ptr + (size_t)len * bps;
                size_t rAvail = (d.size() - rBase) / bps;
                int32_t accR = 0;
                for (uint32_t k = 0; k < len && k < rAvail; ++k) {
                    int v;
                    if (is16) {
                        v = (int16_t)le16(d.data() + rBase + (size_t)k * 2);
                        if (cvt & 4) { accR = (int16_t)(accR + v); v = accR; }
                        if (!(cvt & 1)) v = (int)(uint16_t)(v) - 32768;
                    } else {
                        v = (int8_t)d[rBase + k];
                        if (cvt & 4) { accR = (int8_t)(accR + v); v = accR; }
                        if (!(cvt & 1)) v = (int)(uint8_t)(v) - 128;
                        v *= 256;
                    }
                    s16[k] = (int16_t)(((int32_t)s16[k] + (int32_t)v) / 2);
                }
            }
        }
        rs.pcm.resize(len);
        for (uint32_t k = 0; k < len; ++k) rs.pcm[k] = (int8_t)std::clamp(((int)s16[k] + 128) >> 8, -128, 127);
        if (sflags & 16) { if (le > ls + 1) { rs.loopStart = ls; rs.loopLen = std::min(le, len) - std::min(ls, len); } rs.pingPong = (sflags & 64) != 0; }
        else if (sflags & 32) { if (sle > sls + 1) { rs.loopStart = sls; rs.loopLen = std::min(sle, len) - std::min(sls, len); } rs.pingPong = (sflags & 128) != 0; }
        finishSample(rs);
        smpOk[(size_t)i] = !rs.pcm.empty();
    }

    // instruments: keyboard tables note -> (note, sample)
    struct ItInst { bool ok = false; bool hasEnv = false; int gbv = 128; int pan = -1; uint8_t kb[240] = {}; PT4Env env; };
    std::vector<ItInst> insts((size_t)insNum + 1);
    if (useInst) {
        for (int i = 1; i <= insNum; ++i) {
            uint32_t off = insPtr[(size_t)i - 1];
            if (off == 0 || off + 0x40 + 240 > d.size() || std::memcmp(d.data() + off, "IMPI", 4) != 0) continue;
            ItInst& ii = insts[(size_t)i];
            std::memcpy(ii.kb, d.data() + off + 0x40, 240);
            ii.ok = true;
            if (cmwt >= 0x200) {
                ii.gbv = std::clamp((int)d[off + 0x18], 0, 128);
                int idfp = d[off + 0x19];
                if (!(idfp & 0x80)) ii.pan = std::min(255, (idfp & 0x7F) * 4);
                if (off + 0x130 + 81 <= d.size()) {
                    const uint8_t* b = d.data() + off + 0x130;
                    int np = b[1];
                    if (np > 25) np = 25;
                    if ((b[0] & 1) && np >= 1) {
                        ii.hasEnv = true;
                        ii.env.flags = (uint8_t)(1 | ((b[0] & 4) ? 2 : 0) | ((b[0] & 2) ? 4 : 0) | ((b[0] & 8) ? 8 : 0) | 16);
                        ii.env.npts = (uint8_t)np;
                        ii.env.lpb = b[2]; ii.env.lpe = b[3]; ii.env.sus = b[4]; ii.env.sle = b[5];
                        ii.env.fade = (uint16_t)le16(d.data() + off + 0x14);
                        for (int k = 0; k < np; ++k) {
                            ii.env.value[k] = std::min<uint8_t>(64, b[6 + k * 3]);
                            ii.env.tick[k] = (uint16_t)(b[7 + k * 3] | (b[8 + k * 3] << 8));
                        }
                    }
                }
            } else if (off + 0x1F8 + 50 <= d.size()) {
                // Old IT 1.xx IMPI format
                uint8_t flg = d[off + 0x11];
                const uint8_t* nodes = d.data() + off + 0x1F8;
                int np = 0;
                while (np < 25 && nodes[np * 2] != 0xFF) ++np;
                if ((flg & 1) && np >= 1) {
                    ii.hasEnv = true;
                    ii.env.flags = (uint8_t)(1 | ((flg & 4) ? 2 : 0) | ((flg & 2) ? 4 : 0) | ((flg & 8) ? 8 : 0) | 16);
                    ii.env.npts = (uint8_t)np;
                    ii.env.lpb = d[off + 0x12]; ii.env.lpe = d[off + 0x13];
                    ii.env.sus = d[off + 0x14]; ii.env.sle = d[off + 0x15];
                    ii.env.fade = (uint16_t)le16(d.data() + off + 0x18);
                    for (int k = 0; k < np; ++k) {
                        ii.env.tick[k] = nodes[k * 2];
                        ii.env.value[k] = std::min<uint8_t>(64, nodes[k * 2 + 1]);
                    }
                }
            }
        }
    }
    auto itResolve = [&](int ins, int note, int& smp, int& note2) -> bool {
        if (useInst) {
            if (ins < 1 || ins > insNum || !insts[(size_t)ins].ok) return false;
            int nt = std::clamp(note, 0, 119);
            note2 = insts[(size_t)ins].kb[nt * 2];
            smp = insts[(size_t)ins].kb[nt * 2 + 1];
        } else { smp = ins; note2 = note; }
        return smp >= 1 && smp <= smpNum && smpOk[(size_t)smp];
    };

    // used channels / (instrument, sample) pairs
    bool chUsed[64] = {};
    std::map<PairKey, int> usage;
    for (auto& sp : cx.pats) {
        int lastIns[64] = {}, lastNote[64]; for (int i = 0; i < 64; ++i) lastNote[i] = -1;
        for (int r = 0; r < sp.rows; ++r)
            for (int c = 0; c < 64; ++c) {
                const SrcCell& cell = sp.cells[(size_t)r * 64 + (size_t)c];
                if (cell.note != -1 || cell.inst || cell.vol >= 0 || cell.cmd) chUsed[c] = true;
                if (cell.inst) lastIns[c] = cell.inst;
                if (cell.note >= 0 && cell.note < 120 && lastIns[c] > 0) {
                    int smp = 0, n2 = 0;
                    if (itResolve(lastIns[c], cell.note, smp, n2)) usage[{ useInst ? lastIns[c] : 0, smp }]++;
                }
            }
    }
    cx.chMapSrcToDst.assign(64, -1);
    int nCh = 0;
    for (int c = 0; c < 64 && nCh < 32; ++c) if (chUsed[c]) cx.chMapSrcToDst[(size_t)c] = nCh++;
    cx.numCh = std::clamp(std::max(nCh, 4), 1, 32);

    // slots: in sample mode the key is (0, sample) -> slot numbering by sample; in instrument mode (instrument, sample)
    std::map<PairKey, int> usage2;
    std::vector<PairKey> extra;
    if (useInst) { usage2 = usage; }
    else { for (auto& kv : usage) usage2[{ kv.first.second, 1 }] = kv.second; }
    for (int i = 1; i <= smpNum; ++i) if (smpOk[(size_t)i] && !useInst) extra.push_back({ i, 1 });
    std::map<PairKey, int> slotOf;
    assignSlots(usage2, extra, slotOf);

    tr.newSong(cx.numCh);
    tr.beginModern((uint8_t)cx.gvol, (uint8_t)(cmwt >= 0x200 ? 1 : 0), 1);
    tr.setSongName(nameBuf);
    tr.setSpeed(cx.initSpeed);
    tr.setTempo(cx.initTempo);
    PT4Vst::get().clearAll();
    cx.slotShift.assign(PT4_MAX_SAMPLES, 0);
    cx.slotPan.assign(PT4_MAX_SAMPLES, -1);
    for (const auto& kv : slotOf) {
        int slot = kv.second;
        int smp = useInst ? kv.first.second : kv.first.first;
        if (slot < 1 || slot >= PT4_MAX_SAMPLES || smp < 1 || smp > smpNum) continue;
        double gain = 1.0;
        int pan = smps[(size_t)smp].pan;
        if (useInst) {
            int ins = kv.first.first;
            if (ins >= 1 && ins <= insNum) {
                gain = (double)insts[(size_t)ins].gbv / 128.0;
                if (pan < 0 && insts[(size_t)ins].pan >= 0) pan = insts[(size_t)ins].pan;
                if (insts[(size_t)ins].hasEnv) {
                    PT4Env ev = insts[(size_t)ins].env;
                    ev.slot = (uint8_t)slot;
                    tr.addEnvelope(ev);
                }
            }
        }
        cx.slotShift[(size_t)slot] = fitSample(smps[(size_t)smp], tr.sampleAt(slot), gain);
        cx.slotPan[(size_t)slot] = pan;
    }
    cx.resolve = [&](int ins, int note, int& slot, int& note2) -> bool {
        int smp = 0;
        if (!itResolve(ins, note, smp, note2)) return false;
        auto it = slotOf.find(useInst ? PairKey{ ins, smp } : PairKey{ smp, 1 });
        if (it == slotOf.end()) return false;
        slot = it->second;
        return true;
    };

    std::vector<int> rawOrders;
    for (int o : orders) {
        if (o == 255) break;
        if (o == 254) continue;
        rawOrders.push_back(o);
    }
    if (rawOrders.empty()) rawOrders.push_back(0);
    if (!convertPatterns(tr, cx, rawOrders, err)) return false;
    tr.rebuildLibpt4Song(false);
    return true;
}

// =============================================================================================
// Export helpers
// =============================================================================================
namespace {

// MOD effect -> S3M / IT effect letter + param. Returns letter 0 if none. volOut: set-volume (-1 none).
void exportEffect(bool it, const PT4Cell& cell, int& letter, int& prm, int& volOut) {
    letter = 0; prm = 0; volOut = -1;
    int fx = cell.effect, p = cell.param;
    if (fx == 0 && p == 0) return;
    switch (fx) {
    case 0x0: letter = 10; prm = p; break;
    case 0x1: letter = 6; prm = p; break;
    case 0x2: letter = 5; prm = p; break;
    case 0x3: letter = 7; prm = p; break;
    case 0x4: letter = 8; prm = p; break;
    case 0x5: letter = 12; prm = p; break;
    case 0x6: letter = 11; prm = p; break;
    case 0x7: letter = 18; prm = p; break;
    case 0x8: letter = 24; prm = p; break;
    case 0x9: letter = 15; prm = p; break;
    case 0xA: letter = 4; prm = p; break;
    case 0xB: letter = 2; prm = p; break;
    case 0xC: volOut = std::min(64, p); break;
    case 0xD: { int row = (p >> 4) * 10 + (p & 15); letter = 3; prm = it ? row : p; break; }
    case 0xE: {
        int sub = p >> 4, v = p & 15;
        switch (sub) {
        case 0x0: letter = 19; prm = v; break;
        case 0x1: letter = 6; prm = 0xF0 | v; break;
        case 0x2: letter = 5; prm = 0xF0 | v; break;
        case 0x3: letter = 19; prm = 0x10 | v; break;
        case 0x4: letter = 19; prm = 0x30 | v; break;
        case 0x6: letter = 19; prm = 0xB0 | v; break;
        case 0x7: letter = 19; prm = 0x40 | v; break;
        case 0x8: letter = 19; prm = 0x80 | v; break;
        case 0x9: letter = 17; prm = v; break;
        case 0xA: letter = 4; prm = (v << 4) | 0x0F; break;
        case 0xB: letter = 4; prm = 0xF0 | v; break;
        case 0xC: letter = 19; prm = 0xC0 | v; break;
        case 0xD: letter = 19; prm = 0xD0 | v; break;
        case 0xE: letter = 19; prm = 0xE0 | v; break;
        case 0xF: letter = 19; prm = 0xF0 | v; break;
        default: break;
        }
        break;
    }
    case 0xF: if (p >= 1 && p <= 31) { letter = 1; prm = p; } else if (p >= 32) { letter = 20; prm = p; } break;
    default: break;
    }
}

int exportNote(int n, int lo, int hi) {   // fold a cell note into lo..hi by octaves
    while (n < lo) n += 12;
    while (n > hi) n -= 12;
    return n;
}

double sampleC2spd(int finetune) { return kAmigaC2Hz * std::pow(2.0, (double)finetune / 96.0); }

} // namespace

// =============================================================================================
// S3M export
// =============================================================================================
bool pt4_save_s3m(const std::string& path, PT4Tracker& tr, std::string& err) {
    pt4_bake_instruments_for_mod(tr, false);
    int numCh = std::clamp(tr.getNumChannels(), 1, 32);
    int songLen = std::clamp(tr.getSongLength(), 1, 128);
    int numPats = std::clamp(tr.getNumPatterns(), 1, 128);
    int numIns = 31;
    for (int s = PT4_MAX_SAMPLES - 1; s > 31; --s) if (!tr.getSample(s).pcmData.empty()) { numIns = s; break; }

    // patterns first (their byte size is needed for the layout)
    std::vector<std::vector<uint8_t>> pats((size_t)numPats);
    for (int p = 0; p < numPats; ++p) {
        std::vector<uint8_t>& pd = pats[(size_t)p];
        pd.push_back(0); pd.push_back(0);   // length, patched below
        for (int r = 0; r < PT4_PATTERN_ROWS; ++r) {
            for (int c = 0; c < numCh; ++c) {
                const PT4Cell& cell = tr.getCell(p, r, c);
                int letter, prm, vol;
                exportEffect(false, cell, letter, prm, vol);
                uint8_t what = (uint8_t)c;
                int note = 255, inst = 0;
                if (cell.note > 0) { note = exportNote(cell.note, 13, 108) - 13; note = ((note / 12) << 4) | (note % 12); }
                inst = cell.sample;
                if (note != 255 || inst) what |= 0x20;
                if (vol >= 0) what |= 0x40;
                if (letter) what |= 0x80;
                if ((what & 0xE0) == 0) continue;
                pd.push_back(what);
                if (what & 0x20) { pd.push_back((uint8_t)note); pd.push_back((uint8_t)inst); }
                if (what & 0x40) pd.push_back((uint8_t)vol);
                if (what & 0x80) { pd.push_back((uint8_t)letter); pd.push_back((uint8_t)prm); }
            }
            pd.push_back(0);
        }
        uint16_t len = (uint16_t)pd.size();
        pd[0] = (uint8_t)(len & 0xFF); pd[1] = (uint8_t)(len >> 8);
        while (pd.size() % 16) pd.push_back(0);
    }

    std::vector<uint8_t> out;
    std::string title = tr.getSongName();
    putName(out, title.c_str(), 28);
    out.push_back(0x1A); out.push_back(16); put16(out, 0);
    int ordNum = songLen + (songLen & 1);   // even
    put16(out, (uint32_t)ordNum); put16(out, (uint32_t)numIns); put16(out, (uint32_t)numPats);
    put16(out, 0);                 // flags
    put16(out, 0x1320);            // tracker version
    put16(out, 2);                 // unsigned samples
    out.push_back('S'); out.push_back('C'); out.push_back('R'); out.push_back('M');
    out.push_back(64);                                       // global volume
    out.push_back((uint8_t)std::clamp(tr.getSpeed(), 1, 31));
    out.push_back((uint8_t)std::clamp(tr.getTempo(), 32, 255));
    out.push_back(0xB0);                                     // master volume, stereo
    out.push_back(0); out.push_back(252);                    // ultra click, default pan table follows
    for (int i = 0; i < 8; ++i) out.push_back(0);
    put16(out, 0);
    for (int c = 0; c < 32; ++c) out.push_back(c < numCh ? (uint8_t)(((c & 3) == 0 || (c & 3) == 3) ? 3 : 12 + 0) : 255);   // L R R L ... (0-7 left, 8-15 right)
    // order list
    for (int i = 0; i < ordNum; ++i) out.push_back(i < songLen ? tr.getOrder(i) : 255);

    size_t paraBase = out.size() + (size_t)numIns * 2 + (size_t)numPats * 2 + 32;
    // layout: [header][ins ptrs][pat ptrs][pan table] pad to 16, instruments (80 each), patterns, samples
    size_t pos = (paraBase + 15) & ~(size_t)15;
    std::vector<uint32_t> insPara((size_t)numIns), patPara((size_t)numPats), smpPara((size_t)numIns);
    size_t insStart = pos;
    pos += (size_t)numIns * 80;
    for (int p = 0; p < numPats; ++p) { patPara[(size_t)p] = (uint32_t)(pos / 16); pos += pats[(size_t)p].size(); }
    for (int i = 0; i < numIns; ++i) {
        insPara[(size_t)i] = (uint32_t)((insStart + (size_t)i * 80) / 16);
        const PT4Sample& s = tr.getSample(i + 1);
        size_t len = std::min<size_t>(s.pcmData.size(), kMaxPcm);
        smpPara[(size_t)i] = len ? (uint32_t)(pos / 16) : 0;
        pos += (len + 15) & ~(size_t)15;
    }
    for (int i = 0; i < numIns; ++i) put16(out, insPara[(size_t)i]);
    for (int p = 0; p < numPats; ++p) put16(out, patPara[(size_t)p]);
    for (int c = 0; c < 32; ++c) out.push_back(c < numCh ? (uint8_t)(0x20 | (((c & 3) == 0 || (c & 3) == 3) ? 3 : 12)) : 0);
    while (out.size() < insStart) out.push_back(0);

    for (int i = 0; i < numIns; ++i) {
        const PT4Sample& s = tr.getSample(i + 1);
        size_t len = std::min<size_t>(s.pcmData.size(), kMaxPcm);
        out.push_back(len ? 1 : 0);
        putName(out, "", 12);
        out.push_back((uint8_t)((smpPara[(size_t)i] >> 16) & 0xFF)); put16(out, smpPara[(size_t)i] & 0xFFFF);
        put32(out, (uint32_t)len);
        bool loops = s.loopLength > 2 && s.loopStart + s.loopLength <= len;
        put32(out, loops ? s.loopStart : 0);
        put32(out, loops ? s.loopStart + s.loopLength : 0);
        out.push_back(std::min<uint8_t>(64, s.volume));
        out.push_back(0); out.push_back(0);
        out.push_back(loops ? 1 : 0);
        put32(out, (uint32_t)std::lround(sampleC2spd(s.finetune)));
        for (int k = 0; k < 12; ++k) out.push_back(0);
        putName(out, s.name, 28);
        out.push_back('S'); out.push_back('C'); out.push_back('R'); out.push_back('S');
    }
    for (int p = 0; p < numPats; ++p) out.insert(out.end(), pats[(size_t)p].begin(), pats[(size_t)p].end());
    for (int i = 0; i < numIns; ++i) {
        const PT4Sample& s = tr.getSample(i + 1);
        size_t len = std::min<size_t>(s.pcmData.size(), kMaxPcm);
        for (size_t k = 0; k < len; ++k) out.push_back((uint8_t)((int)s.pcmData[k] + 128));
        size_t padded = (len + 15) & ~(size_t)15;
        for (size_t k = len; k < padded; ++k) out.push_back(128);
    }
    if (!writeFile(path, out)) { err = "CANNOT WRITE S3M FILE"; return false; }
    return true;
}

// =============================================================================================
// IT export (sample mode, no instruments)
// =============================================================================================
bool pt4_save_it(const std::string& path, PT4Tracker& tr, std::string& err) {
    pt4_bake_instruments_for_mod(tr, false);
    int numCh = std::clamp(tr.getNumChannels(), 1, 32);
    int songLen = std::clamp(tr.getSongLength(), 1, 128);
    int numPats = std::clamp(tr.getNumPatterns(), 1, 128);
    int numSmp = 31;
    for (int s = PT4_MAX_SAMPLES - 1; s > 31; --s) if (!tr.getSample(s).pcmData.empty()) { numSmp = s; break; }

    std::vector<std::vector<uint8_t>> pats((size_t)numPats);
    for (int p = 0; p < numPats; ++p) {
        std::vector<uint8_t>& pd = pats[(size_t)p];
        std::vector<uint8_t> body;
        for (int r = 0; r < PT4_PATTERN_ROWS; ++r) {
            for (int c = 0; c < numCh; ++c) {
                const PT4Cell& cell = tr.getCell(p, r, c);
                int letter, prm, vol;
                exportEffect(true, cell, letter, prm, vol);
                int note = -1;
                if (cell.note > 0) note = exportNote(cell.note, 1, 120) - 1;
                int inst = cell.sample;
                uint8_t mask = 0;
                if (note >= 0) mask |= 1;
                if (inst) mask |= 2;
                if (vol >= 0) mask |= 4;
                if (letter) mask |= 8;
                if (!mask) continue;
                body.push_back((uint8_t)((c + 1) | 0x80));
                body.push_back(mask);
                if (mask & 1) body.push_back((uint8_t)note);
                if (mask & 2) body.push_back((uint8_t)inst);
                if (mask & 4) body.push_back((uint8_t)vol);
                if (mask & 8) { body.push_back((uint8_t)letter); body.push_back((uint8_t)prm); }
            }
            body.push_back(0);
        }
        put16(pd, (uint32_t)body.size()); put16(pd, PT4_PATTERN_ROWS); put32(pd, 0);
        pd.insert(pd.end(), body.begin(), body.end());
    }

    std::vector<uint8_t> out;
    out.push_back('I'); out.push_back('M'); out.push_back('P'); out.push_back('M');
    std::string title = tr.getSongName();
    putName(out, title.c_str(), 26);
    put16(out, 0x1004);
    int ordNum = songLen + 1;
    put16(out, (uint32_t)ordNum); put16(out, 0); put16(out, (uint32_t)numSmp); put16(out, (uint32_t)numPats);
    put16(out, 0x0214); put16(out, 0x0214);
    put16(out, 0x0001 | 0x0008);    // stereo, linked porta memory off / old effects: "old effects" keeps MOD behaviour
    put16(out, 0);
    out.push_back(128); out.push_back(48);
    out.push_back((uint8_t)std::clamp(tr.getSpeed(), 1, 31)); out.push_back((uint8_t)std::clamp(tr.getTempo(), 32, 255));
    out.push_back(128); out.push_back(0);
    put16(out, 0); put32(out, 0); put32(out, 0);
    for (int c = 0; c < 64; ++c) out.push_back(c < numCh ? (uint8_t)((((c & 3) == 0 || (c & 3) == 3)) ? 0 : 64) : 32 + 128);   // L R R L, disabled channels muted
    for (int c = 0; c < 64; ++c) out.push_back(64);
    for (int i = 0; i < songLen; ++i) out.push_back(tr.getOrder(i));
    out.push_back(255);

    size_t tableEnd = out.size() + (size_t)numSmp * 4 + (size_t)numPats * 4;
    size_t pos = tableEnd;
    std::vector<uint32_t> smpOff((size_t)numSmp), patOff((size_t)numPats), dataOff((size_t)numSmp);
    for (int i = 0; i < numSmp; ++i) { smpOff[(size_t)i] = (uint32_t)pos; pos += 80; }
    for (int p = 0; p < numPats; ++p) { patOff[(size_t)p] = (uint32_t)pos; pos += pats[(size_t)p].size(); }
    for (int i = 0; i < numSmp; ++i) { dataOff[(size_t)i] = (uint32_t)pos; pos += std::min<size_t>(tr.getSample(i + 1).pcmData.size(), kMaxPcm); }
    for (int i = 0; i < numSmp; ++i) put32(out, smpOff[(size_t)i]);
    for (int p = 0; p < numPats; ++p) put32(out, patOff[(size_t)p]);
    for (int i = 0; i < numSmp; ++i) {
        const PT4Sample& s = tr.getSample(i + 1);
        size_t len = std::min<size_t>(s.pcmData.size(), kMaxPcm);
        bool loops = s.loopLength > 2 && s.loopStart + s.loopLength <= len;
        out.push_back('I'); out.push_back('M'); out.push_back('P'); out.push_back('S');
        putName(out, "", 12);
        out.push_back(0); out.push_back(64);
        out.push_back((uint8_t)(len ? (1 | (loops ? 16 : 0)) : 0));
        out.push_back(std::min<uint8_t>(64, s.volume));
        putName(out, s.name, 26);
        out.push_back(1); out.push_back(0);   // signed samples, no default pan
        put32(out, (uint32_t)len);
        put32(out, loops ? s.loopStart : 0);
        put32(out, loops ? s.loopStart + s.loopLength : 0);
        put32(out, (uint32_t)std::lround(sampleC2spd(s.finetune)));
        put32(out, 0); put32(out, 0);
        put32(out, len ? dataOff[(size_t)i] : 0);
        out.push_back(0); out.push_back(0); out.push_back(0); out.push_back(0);
    }
    for (int p = 0; p < numPats; ++p) out.insert(out.end(), pats[(size_t)p].begin(), pats[(size_t)p].end());
    for (int i = 0; i < numSmp; ++i) {
        const PT4Sample& s = tr.getSample(i + 1);
        size_t len = std::min<size_t>(s.pcmData.size(), kMaxPcm);
        for (size_t k = 0; k < len; ++k) out.push_back((uint8_t)s.pcmData[k]);
    }
    if (!writeFile(path, out)) { err = "CANNOT WRITE IT FILE"; return false; }
    return true;
}
