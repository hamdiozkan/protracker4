// SoundFont 2 player + spec dispatcher (shared by Windows and Android)
#include "pt4_dsp.h"
#include "pt4_dsp_int.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>

namespace {

const double kPi = 3.14159265358979323846;

struct Sf2Hdr { char name[21]; int preset, bank, bag; };
struct Sf2Bag { int gen, mod; };
struct Sf2Gen { int oper; int amount; };      // amount: signed 16 bit, ranges: lo | hi << 8
struct Sf2Inst { char name[21]; int bag; };
struct Sf2Smp { char name[21]; uint32_t start, end, sLoop, eLoop, rate; int pitch, corr, type; };

struct Region {
    int smp = 0;
    int keyLo = 0, keyHi = 127, velLo = 0, velHi = 127;
    int start = 0, end = 0, loopS = 0, loopE = 0;
    int root = 60; float tune = 0.f; float scale = 100.f;
    float pan = 0.f, attnCB = 0.f;
    float delay = -12000, att = -12000, hold = -12000, dec = -12000, susCB = 0, rel = -12000;
    float fc = 13500, qCB = 0;
    int mode = 0, excl = 0;
    uint32_t rate = 44100;
};

struct Sf2Data {
    std::string path;
    std::vector<Sf2Hdr> ph;  std::vector<Sf2Bag> pb; std::vector<Sf2Gen> pg;
    std::vector<Sf2Inst> in; std::vector<Sf2Bag> ib; std::vector<Sf2Gen> ig;
    std::vector<Sf2Smp> sh;
    long smplOff = 0; long smplBytes = 0;
    std::vector<int16_t> smp;   // loaded on demand
    bool smpLoaded = false;
    std::mutex mx;
};

uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
int rd16(const uint8_t* p) { return p[0] | (p[1] << 8); }

bool readAll(FILE* f, long off, long n, std::vector<uint8_t>& out) {
    out.resize((size_t)n);
    if (n == 0) return true;
    if (fseek(f, off, SEEK_SET) != 0) return false;
    return fread(out.data(), 1, (size_t)n, f) == (size_t)n;
}

std::shared_ptr<Sf2Data> loadHeaders(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return nullptr;
    auto d = std::make_shared<Sf2Data>();
    d->path = path;
    uint8_t h[12];
    if (fread(h, 1, 12, f) != 12 || std::memcmp(h, "RIFF", 4) || std::memcmp(h + 8, "sfbk", 4)) { fclose(f); return nullptr; }
    fseek(f, 0, SEEK_END); long total = ftell(f);
    long pos = 12;
    bool gotP = false;
    while (pos + 8 <= total) {
        uint8_t ch[12];
        fseek(f, pos, SEEK_SET);
        if (fread(ch, 1, 8, f) != 8) break;
        uint32_t sz = rd32(ch + 4);
        if (!std::memcmp(ch, "LIST", 4)) {
            if (fread(ch + 8, 1, 4, f) != 4) break;
            long sub = pos + 12, end = pos + 8 + (long)sz;
            bool isS = !std::memcmp(ch + 8, "sdta", 4), isP = !std::memcmp(ch + 8, "pdta", 4);
            while ((isS || isP) && sub + 8 <= end && sub + 8 <= total) {
                uint8_t sh[8];
                fseek(f, sub, SEEK_SET);
                if (fread(sh, 1, 8, f) != 8) break;
                uint32_t ssz = rd32(sh + 4);
                std::vector<uint8_t> b;
                if (isS && !std::memcmp(sh, "smpl", 4)) { d->smplOff = sub + 8; d->smplBytes = (long)ssz; }
                if (isP) {
                    if (ssz > 64u * 1024 * 1024) break;
                    readAll(f, sub + 8, (long)ssz, b);
                    const uint8_t* p = b.data();
                    if (!std::memcmp(sh, "phdr", 4)) {
                        for (size_t i = 0; i + 38 <= b.size(); i += 38) { Sf2Hdr x; std::memcpy(x.name, p + i, 20); x.name[20] = 0; x.preset = rd16(p + i + 20); x.bank = rd16(p + i + 22); x.bag = rd16(p + i + 24); d->ph.push_back(x); }
                    } else if (!std::memcmp(sh, "pbag", 4)) {
                        for (size_t i = 0; i + 4 <= b.size(); i += 4) d->pb.push_back({ rd16(p + i), rd16(p + i + 2) });
                    } else if (!std::memcmp(sh, "pgen", 4)) {
                        for (size_t i = 0; i + 4 <= b.size(); i += 4) d->pg.push_back({ rd16(p + i), (int)(int16_t)rd16(p + i + 2) });
                    } else if (!std::memcmp(sh, "inst", 4)) {
                        for (size_t i = 0; i + 22 <= b.size(); i += 22) { Sf2Inst x; std::memcpy(x.name, p + i, 20); x.name[20] = 0; x.bag = rd16(p + i + 20); d->in.push_back(x); }
                    } else if (!std::memcmp(sh, "ibag", 4)) {
                        for (size_t i = 0; i + 4 <= b.size(); i += 4) d->ib.push_back({ rd16(p + i), rd16(p + i + 2) });
                    } else if (!std::memcmp(sh, "igen", 4)) {
                        for (size_t i = 0; i + 4 <= b.size(); i += 4) d->ig.push_back({ rd16(p + i), (int)(int16_t)rd16(p + i + 2) });
                    } else if (!std::memcmp(sh, "shdr", 4)) {
                        for (size_t i = 0; i + 46 <= b.size(); i += 46) {
                            Sf2Smp x; std::memcpy(x.name, p + i, 20); x.name[20] = 0;
                            x.start = rd32(p + i + 20); x.end = rd32(p + i + 24); x.sLoop = rd32(p + i + 28); x.eLoop = rd32(p + i + 32);
                            x.rate = rd32(p + i + 36); x.pitch = p[i + 40]; x.corr = (int8_t)p[i + 41]; x.type = rd16(p + i + 44);
                            d->sh.push_back(x);
                        }
                        gotP = true;
                    }
                }
                sub += 8 + (long)ssz + (long)(ssz & 1);
            }
        }
        pos += 8 + (long)sz + (long)(sz & 1);
    }
    fclose(f);
    if (!gotP || d->ph.size() < 2 || d->smplBytes <= 0) return nullptr;
    return d;
}

std::map<std::string, std::shared_ptr<Sf2Data>> g_cache;
std::mutex g_cacheMx;

std::shared_ptr<Sf2Data> getSf2(const std::string& path, bool needSamples) {
    std::shared_ptr<Sf2Data> d;
    {
        std::lock_guard<std::mutex> lk(g_cacheMx);
        auto it = g_cache.find(path);
        if (it != g_cache.end()) d = it->second;
        else { d = loadHeaders(path); if (!d) return nullptr; g_cache[path] = d; }
    }
    if (needSamples) {
        std::lock_guard<std::mutex> lk(d->mx);
        if (!d->smpLoaded) {
            FILE* f = fopen(path.c_str(), "rb");
            if (!f) return nullptr;
            d->smp.resize((size_t)d->smplBytes / 2);
            bool ok = fseek(f, d->smplOff, SEEK_SET) == 0 && fread(d->smp.data(), 2, d->smp.size(), f) == d->smp.size();
            fclose(f);
            if (!ok) { d->smp.clear(); return nullptr; }
            d->smpLoaded = true;   // samples are little endian (all supported targets are)
        }
    }
    return d;
}

// ---- generator handling ----
struct GenSet {
    int16_t v[64]; bool has[64];
    int keyLo = 0, keyHi = 127, velLo = 0, velHi = 127;
    GenSet() { std::memset(v, 0, sizeof(v)); std::memset(has, 0, sizeof(has)); }
    void apply(const Sf2Gen& g) {
        if (g.oper == 43) { keyLo = g.amount & 0xFF; keyHi = (g.amount >> 8) & 0xFF; }
        else if (g.oper == 44) { velLo = g.amount & 0xFF; velHi = (g.amount >> 8) & 0xFF; }
        else if (g.oper >= 0 && g.oper < 64) { v[g.oper] = (int16_t)g.amount; has[g.oper] = true; }
    }
};

std::vector<Region> buildRegions(const Sf2Data& d, int presetIdx) {
    std::vector<Region> out;
    if (presetIdx < 0 || presetIdx + 1 >= (int)d.ph.size()) return out;
    int pb0 = d.ph[(size_t)presetIdx].bag, pb1 = d.ph[(size_t)presetIdx + 1].bag;
    GenSet pglobal; bool havePG = false;
    for (int z = pb0; z < pb1 && z + 1 < (int)d.pb.size(); ++z) {
        GenSet pz;
        bool hasInst = false; int instIdx = -1;
        for (int g = d.pb[(size_t)z].gen; g < d.pb[(size_t)z + 1].gen && g < (int)d.pg.size(); ++g) {
            const Sf2Gen& gg = d.pg[(size_t)g];
            if (gg.oper == 41) { hasInst = true; instIdx = gg.amount; break; }
            pz.apply(gg);
        }
        if (!hasInst) { if (z == pb0) { pglobal = pz; havePG = true; } continue; }
        if (instIdx < 0 || instIdx + 1 >= (int)d.in.size()) continue;
        int ib0 = d.in[(size_t)instIdx].bag, ib1 = d.in[(size_t)instIdx + 1].bag;
        GenSet iglobal; bool haveIG = false;
        for (int iz = ib0; iz < ib1 && iz + 1 < (int)d.ib.size(); ++iz) {
            GenSet zz = (iz > ib0 && haveIG) ? iglobal : GenSet();
            bool hasSmp = false; int smpIdx = -1;
            GenSet cur = zz;
            for (int g = d.ib[(size_t)iz].gen; g < d.ib[(size_t)iz + 1].gen && g < (int)d.ig.size(); ++g) {
                const Sf2Gen& gg = d.ig[(size_t)g];
                if (gg.oper == 53) { hasSmp = true; smpIdx = gg.amount; break; }
                cur.apply(gg);
            }
            if (!hasSmp) { if (iz == ib0) { iglobal = cur; haveIG = true; } continue; }
            if (smpIdx < 0 || smpIdx >= (int)d.sh.size()) continue;
            const Sf2Smp& s = d.sh[(size_t)smpIdx];
            if (s.type & 0x8000) continue; // ROM
            Region r;
            r.smp = smpIdx;
            // preset level generators (global then zone)
            GenSet pp = havePG ? pglobal : GenSet();
            for (int k = 0; k < 64; ++k) if (pz.has[k]) { pp.v[k] = pz.v[k]; pp.has[k] = true; }
            auto G = [&](int op, float def) { return cur.has[op] ? (float)cur.v[op] : def; };
            auto P = [&](int op) { return pp.has[op] ? (float)pp.v[op] : 0.f; };
            r.keyLo = std::max(cur.keyLo, pp.keyLo); r.keyHi = std::min(cur.keyHi, pp.keyHi);
            r.velLo = std::max(cur.velLo, pp.velLo); r.velHi = std::min(cur.velHi, pp.velHi);
            if (r.keyLo > r.keyHi || r.velLo > r.velHi) continue;
            r.start = (int)s.start + (int)G(0, 0) + 32768 * (int)G(4, 0);
            r.end = (int)s.end + (int)G(1, 0) + 32768 * (int)G(12, 0);
            r.loopS = (int)s.sLoop + (int)G(2, 0) + 32768 * (int)G(45, 0);
            r.loopE = (int)s.eLoop + (int)G(3, 0) + 32768 * (int)G(50, 0);
            r.root = cur.has[58] ? cur.v[58] : s.pitch; if (r.root < 0 || r.root > 127) r.root = s.pitch;
            r.tune = G(51, 0) * 100.f + G(52, 0) + (float)s.corr + P(51) * 100.f + P(52);
            r.scale = G(56, 100.f);
            r.pan = std::max(-0.5f, std::min(0.5f, (G(17, 0) + P(17)) / 1000.f));
            r.attnCB = std::max(0.f, G(48, 0) + P(48));
            r.delay = G(33, -12000) + P(33); r.att = G(34, -12000) + P(34); r.hold = G(35, -12000) + P(35);
            r.dec = G(36, -12000) + P(36); r.susCB = std::max(0.f, std::min(1000.f, G(37, 0) + P(37))); r.rel = G(38, -12000) + P(38);
            r.fc = G(8, 13500) + P(8); r.qCB = std::max(0.f, G(9, 0) + P(9));
            r.mode = cur.has[54] ? (cur.v[54] & 3) : 0;
            r.excl = cur.has[57] ? cur.v[57] : 0;
            r.rate = s.rate ? s.rate : 44100;
            out.push_back(r);
        }
    }
    return out;
}

double tcSec(float tc) { return std::pow(2.0, tc / 1200.0); }

struct SVoice {
    const Region* r = nullptr;
    bool on = false, gate = false;
    int note = 0; float vel = 0;
    double pos = 0, step = 0;
    int stage = 0; float env = 0; double timer = 0;
    float gainL = 0, gainR = 0;
    float z1 = 0, z2 = 0; float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; bool filt = false;
    float rate_ = 0;
    uint32_t age = 0;
    // stage times
    double tDelay = 0, tAtt = 0, tHold = 0; float dCoef = 0, rCoef = 0, sus = 1;
    float aInc = 0;
};

class PT4Sf2 : public PT4Proc {
public:
    PT4Sf2(std::shared_ptr<Sf2Data> d, int presetIdx, double rate) : d_(d) {
        synth = true; sr = rate;
        regions_ = buildRegions(*d_, presetIdx);
    }
    int paramCount() const override { return 1; }
    const char* paramName(int) const override { return "GAIN"; }
    float getParam(int) const override { return gain_; }
    void setParam(int, float v) override { gain_ = std::max(0.f, std::min(1.f, v)); }
    void midi(uint8_t st, uint8_t d1, uint8_t d2) override;
    void process(const float*, const float*, float* outL, float* outR, int n) override;
    bool ok() const { return !regions_.empty(); }
private:
    std::shared_ptr<Sf2Data> d_;
    std::vector<Region> regions_;
    SVoice v_[48];
    float gain_ = 0.7f, vol_ = 1.f, bend_ = 0.f;
    uint32_t age_ = 0;
};

void PT4Sf2::midi(uint8_t st, uint8_t d1, uint8_t d2) {
    uint8_t cmd = st & 0xF0;
    if (cmd == 0x90 && d2 > 0) {
        int note = d1, vel = d2;
        for (const Region& r : regions_) {
            if (note < r.keyLo || note > r.keyHi || vel < r.velLo || vel > r.velHi) continue;
            if (r.excl) for (SVoice& o : v_) if (o.on && o.r && o.r->excl == r.excl) o.on = false;
            int idx = -1; uint32_t oldest = 0xFFFFFFFFu;
            for (int i = 0; i < 48; ++i) if (!v_[i].on) { idx = i; break; }
            if (idx < 0) for (int i = 0; i < 48; ++i) if (v_[i].age < oldest) { oldest = v_[i].age; idx = i; }
            SVoice& v = v_[idx];
            v = SVoice();
            v.r = &r; v.on = true; v.gate = true; v.note = note; v.vel = vel / 127.f; v.age = ++age_;
            v.pos = r.start;
            v.rate_ = (float)(r.rate / sr);
            v.step = std::pow(2.0, ((note - r.root) * (r.scale / 100.0)) / 12.0 + r.tune / 1200.0) * (r.rate / sr);
            float att = std::pow(10.f, -r.attnCB / 200.f) * v.vel * v.vel * 0.6f;
            float pn = r.pan + 0.5f;
            v.gainL = att * std::cos(pn * (float)kPi / 2.f); v.gainR = att * std::sin(pn * (float)kPi / 2.f);
            v.tDelay = tcSec(r.delay) * sr; v.tAtt = tcSec(r.att) * sr; v.tHold = tcSec(r.hold) * sr;
            if (r.delay <= -11999) v.tDelay = 0;
            double dsec = std::max(0.001, tcSec(r.dec)), rsec = std::max(0.002, tcSec(r.rel));
            v.dCoef = (float)(1.0 - std::exp(-4.6 / (dsec * sr)));
            v.rCoef = (float)(1.0 - std::exp(-4.6 / (rsec * sr)));
            v.sus = std::pow(10.f, -r.susCB / 200.f);
            v.aInc = (float)(1.0 / std::max(1.0, v.tAtt));
            v.stage = (v.tDelay > 0) ? 0 : 1; v.env = 0.f; v.timer = 0;
            // low pass
            float fc = 8.176f * std::pow(2.f, r.fc / 1200.f);
            if (fc < 18000.f) {
                float q = std::pow(10.f, r.qCB / 200.f); if (q < 0.7071f) q = 0.7071f;
                double w = 2 * kPi * std::min(fc, 0.45f * (float)sr) / sr, c = std::cos(w), a = std::sin(w) / (2 * q), n0 = 1 + a;
                v.b0 = (float)((1 - c) / 2 / n0); v.b1 = (float)((1 - c) / n0); v.b2 = v.b0; v.a1 = (float)(-2 * c / n0); v.a2 = (float)((1 - a) / n0);
                v.filt = true;
            }
        }
    } else if (cmd == 0x80 || cmd == 0x90) {
        for (SVoice& v : v_) if (v.on && v.gate && v.note == d1) { v.gate = false; v.stage = 5; }
    } else if (cmd == 0xB0) {
        if (d1 == 7) vol_ = d2 / 127.f;
        else if (d1 == 123 || d1 == 120) for (SVoice& v : v_) if (v.on) { v.gate = false; v.stage = 5; if (d1 == 120) v.on = false; }
    } else if (cmd == 0xE0) {
        float nb = (((int)d2 << 7 | d1) - 8192) / 8192.f * 2.f;
        float ratio = std::pow(2.f, (nb - bend_) / 12.f);
        for (SVoice& v : v_) if (v.on) v.step *= ratio;
        bend_ = nb;
    }
}

void PT4Sf2::process(const float*, const float*, float* outL, float* outR, int n) {
    for (int i = 0; i < n; ++i) { outL[i] = 0; outR[i] = 0; }
    const int16_t* smp = d_->smp.data();
    const int total = (int)d_->smp.size();
    const float g = gain_ * 1.4f * vol_;
    for (SVoice& v : v_) {
        if (!v.on) continue;
        const Region& r = *v.r;
        const bool loops = (r.mode == 1 || r.mode == 3) && r.loopE > r.loopS + 1;
        for (int i = 0; i < n; ++i) {
            // envelope
            switch (v.stage) {
                case 0: v.timer += 1; if (v.timer >= v.tDelay) { v.stage = 1; v.timer = 0; } break;
                case 1: v.env += v.aInc; if (v.env >= 1.f) { v.env = 1.f; v.stage = 2; v.timer = 0; } break;
                case 2: v.timer += 1; if (v.timer >= v.tHold) v.stage = 3; break;
                case 3: v.env += (v.sus - v.env) * v.dCoef; break;
                default: v.env -= v.env * v.rCoef; if (v.env < 0.0004f) { v.on = false; } break;
            }
            if (!v.on) break;
            if (v.stage == 0) continue;
            // sample
            double p = v.pos;
            int i0 = (int)p;
            if (loops && v.stage != 5 + 100) {
                if (i0 >= r.loopE) { p -= (double)(r.loopE - r.loopS); v.pos = p; i0 = (int)p; }
            }
            if (i0 < 0 || i0 + 1 >= total || i0 >= r.end) { v.on = false; break; }
            int i1 = i0 + 1;
            if (loops && i1 >= r.loopE) i1 = r.loopS;
            float f = (float)(p - i0);
            float s = ((float)smp[i0] * (1.f - f) + (float)smp[i1] * f) * (1.f / 32768.f);
            if (v.filt) {
                float y = v.b0 * s + v.z1;
                v.z1 = v.b1 * s - v.a1 * y + v.z2;
                v.z2 = v.b2 * s - v.a2 * y;
                s = y;
            }
            s *= v.env * g;
            outL[i] += s * v.gainL; outR[i] += s * v.gainR;
            v.pos += v.step;
            if (!loops && v.pos >= r.end) { v.on = false; break; }
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------------------------
bool pt4_sf2_list(const std::string& path, std::vector<PT4Sf2Preset>& out) {
    out.clear();
    auto d = getSf2(path, false);
    if (!d) return false;
    for (size_t i = 0; i + 1 < d->ph.size(); ++i) {
        PT4Sf2Preset p; p.bank = d->ph[i].bank; p.preset = d->ph[i].preset; p.name = d->ph[i].name;
        while (!p.name.empty() && p.name.back() == ' ') p.name.pop_back();
        out.push_back(p);
    }
    std::sort(out.begin(), out.end(), [](const PT4Sf2Preset& a, const PT4Sf2Preset& b) { return a.bank != b.bank ? a.bank < b.bank : a.preset < b.preset; });
    return !out.empty();
}

std::string pt4_sf2_preset_name(const std::string& path, int bank, int preset) {
    auto d = getSf2(path, false);
    if (!d) return "SF2";
    for (size_t i = 0; i + 1 < d->ph.size(); ++i)
        if (d->ph[i].bank == bank && d->ph[i].preset == preset) { std::string n = d->ph[i].name; while (!n.empty() && n.back() == ' ') n.pop_back(); return n; }
    return "SF2";
}

PT4Proc* pt4_sf2_create(const std::string& path, int bank, int preset, double sr) {
    auto d = getSf2(path, true);
    if (!d) return nullptr;
    int idx = -1;
    for (size_t i = 0; i + 1 < d->ph.size(); ++i) if (d->ph[i].bank == bank && d->ph[i].preset == preset) { idx = (int)i; break; }
    if (idx < 0) return nullptr;
    PT4Sf2* p = new PT4Sf2(d, idx, sr);
    if (!p->ok()) { delete p; return nullptr; }
    return p;
}

// ---- spec dispatcher ----
bool pt4_is_internal(const std::string& s) {
    return s.compare(0, 3, "fx:") == 0 || s.compare(0, 6, "synth:") == 0 || s.compare(0, 4, "sf2:") == 0;
}

static bool splitSf2(const std::string& spec, std::string& path, int& bank, int& prog) {
    if (spec.compare(0, 4, "sf2:") != 0) return false;
    size_t b = spec.rfind('#');
    if (b == std::string::npos || b < 5) return false;
    size_t a = spec.rfind('#', b - 1);
    if (a == std::string::npos || a < 4) return false;
    path = spec.substr(4, a - 4);
    bank = atoi(spec.substr(a + 1, b - a - 1).c_str());
    prog = atoi(spec.substr(b + 1).c_str());
    return true;
}

PT4Proc* pt4_proc_create(const std::string& spec, double sr) {
    if (spec.compare(0, 3, "fx:") == 0) return pt4_fx_create(atoi(spec.c_str() + 3), sr);
    if (spec.compare(0, 6, "synth:") == 0) return pt4_synth_create(atoi(spec.c_str() + 6), sr);
    std::string path; int bank, prog;
    if (splitSf2(spec, path, bank, prog)) return pt4_sf2_create(path, bank, prog, sr);
    return nullptr;
}

std::string pt4_proc_name(const std::string& spec) {
    if (spec.compare(0, 3, "fx:") == 0) return pt4_fx_name(atoi(spec.c_str() + 3));
    if (spec.compare(0, 6, "synth:") == 0) return pt4_synth_name(atoi(spec.c_str() + 6));
    std::string path; int bank, prog;
    if (splitSf2(spec, path, bank, prog)) return pt4_sf2_preset_name(path, bank, prog);
    return "";
}
