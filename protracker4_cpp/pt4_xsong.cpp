#include "pt4_xsong.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace pt4x {
namespace {

struct Fail : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct R {
    const uint8_t* b;
    const uint8_t* p;
    const uint8_t* e;
    explicit R(const std::vector<uint8_t>& d) : b(d.data()), p(d.data()), e(d.data() + d.size()) {}
    size_t left() const { return static_cast<size_t>(e - p); }
    size_t at() const { return static_cast<size_t>(p - b); }
    void need(size_t n) const {
        if (p + n > e) throw Fail("truncated module");
    }
    void skip(size_t n) { need(n); p += n; }
    bool trySeek(size_t off) {
        if (off > static_cast<size_t>(e - b)) return false;
        p = b + off;
        return true;
    }
    void seek(size_t off) {
        if (!trySeek(off)) throw Fail("bad offset");
    }
    const uint8_t* ptr(size_t off, size_t n) const {
        if (off + n > static_cast<size_t>(e - b)) throw Fail("bad offset");
        return b + off;
    }
    uint8_t u8() { need(1); return *p++; }
    uint16_t u16() { need(2); uint16_t v = uint16_t(p[0] | (p[1] << 8)); p += 2; return v; }
    uint32_t u32() {
        need(4);
        uint32_t v = uint32_t(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24));
        p += 4;
        return v;
    }
    uint16_t be16() { need(2); uint16_t v = uint16_t((p[0] << 8) | p[1]); p += 2; return v; }
    std::string str(size_t n) {
        need(n);
        size_t len = 0;
        while (len < n && p[len] && p[len] != ' ') ++len;
        // keep internal spaces; trim only the tail
        len = n;
        while (len > 0 && (p[len - 1] == 0 || p[len - 1] == ' ')) --len;
        std::string s(reinterpret_cast<const char*>(p), len);
        p += n;
        return s;
    }
};

std::vector<uint8_t> readFile(const std::string& path) {
#if defined(_WIN32)
    int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (n <= 0) throw Fail("bad path");
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, w.data(), n);
    FILE* f = _wfopen(w.c_str(), L"rb");
#else
    FILE* f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) throw Fail("could not open file");
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    if (sz < 64 || sz > 64 * 1024 * 1024) {
        std::fclose(f);
        throw Fail("file is empty or too large");
    }
    std::fseek(f, 0, SEEK_SET);
    std::vector<uint8_t> d(static_cast<size_t>(sz));
    if (std::fread(d.data(), 1, d.size(), f) != d.size()) {
        std::fclose(f);
        throw Fail("read failed");
    }
    std::fclose(f);
    return d;
}

int bcdRow(uint8_t p) {
    int r = (p >> 4) * 10 + (p & 0x0F);
    return std::clamp(r, 0, 255);
}

void markFx(Cell& c, uint8_t show, uint8_t showParam, uint8_t fx, uint8_t param) {
    c.hasFx = 1;
    c.show = show;
    c.showParam = showParam;
    c.fx = fx;
    c.param = param;
}

void mapVolSlide(Cell& c, uint8_t show, uint8_t param) {
    int x = param >> 4, y = param & 0x0F;
    if (x == 0xF && y) markFx(c, show, param, FX_FINE_VOL_UP, uint8_t(y));
    else if (y == 0xF && x) markFx(c, show, param, FX_FINE_VOL_DN, uint8_t(x));
    else markFx(c, show, param, FX_VOLSLIDE, param);
}

void mapExtraE(Cell& c, uint8_t param) {
    int x = param >> 4, y = param & 0x0F;
    uint8_t fx = FX_NONE, np = uint8_t(y);
    switch (x) {
    case 0x1: fx = FX_FINE_UP; break;
    case 0x2: fx = FX_FINE_DN; break;
    case 0x4: fx = FX_VIB_WAVE; break;
    case 0x6: fx = FX_LOOP; break;
    case 0x7: fx = FX_TREM_WAVE; break;
    case 0x8: fx = FX_PAN; np = uint8_t(std::min(64, y * 4)); break;
    case 0x9: fx = FX_RETRIG; break;
    case 0xA: fx = FX_FINE_VOL_UP; break;
    case 0xB: fx = FX_FINE_VOL_DN; break;
    case 0xC: fx = FX_NOTE_CUT; break;
    case 0xD: fx = FX_NOTE_DELAY; break;
    case 0xE: fx = FX_PAT_DELAY; break;
    default: break;
    }
    markFx(c, 0x0E, param, fx, np);
}

void mapXmFx(Cell& c, uint8_t cmd, uint8_t param) {
    if (cmd == 0 && param == 0) return;
    switch (cmd) {
    case 0x00: markFx(c, cmd, param, FX_ARP, param); break;
    case 0x01: markFx(c, cmd, param, FX_PORTA_UP, param); break;
    case 0x02: markFx(c, cmd, param, FX_PORTA_DN, param); break;
    case 0x03: markFx(c, cmd, param, FX_TONE, param); break;
    case 0x04: markFx(c, cmd, param, FX_VIB, param); break;
    case 0x05: markFx(c, cmd, param, FX_TONE_VOL, param); break;
    case 0x06: markFx(c, cmd, param, FX_VIB_VOL, param); break;
    case 0x07: markFx(c, cmd, param, FX_TREMOLO, param); break;
    case 0x08: markFx(c, cmd, param, FX_PAN, uint8_t(std::min(64, int(param) * 64 / 255))); break;
    case 0x09: markFx(c, cmd, param, FX_OFFSET, param); break;
    case 0x0A: mapVolSlide(c, cmd, param); break;
    case 0x0B: markFx(c, cmd, param, FX_JUMP, param); break;
    case 0x0C: markFx(c, cmd, param, FX_VOL, param > 64 ? 64 : param); break;
    case 0x0D: markFx(c, cmd, param, FX_BREAK, uint8_t(bcdRow(param))); break;
    case 0x0E: mapExtraE(c, param); break;
    case 0x0F:
        markFx(c, cmd, param, param < 0x20 ? FX_SPEED : FX_TEMPO, param);
        break;
    case 0x10: markFx(c, cmd, param, FX_GLOBAL_VOL, param > 64 ? 64 : param); break;
    case 0x11: markFx(c, cmd, param, FX_GVOL_SLIDE, param); break;
    case 0x14: markFx(c, cmd, param, FX_KEYOFF, param); break;
    case 0x1B: markFx(c, cmd, param, FX_RETRIG, param); break;
    case 0x1D: markFx(c, cmd, param, FX_TREMOR, param); break;
    case 0x21: {
        int x = param >> 4, y = param & 0x0F;
        if (x == 1) markFx(c, cmd, param, FX_XFINE_UP, uint8_t(y));
        else if (x == 2) markFx(c, cmd, param, FX_XFINE_DN, uint8_t(y));
        else markFx(c, cmd, param, FX_NONE, 0);
        break;
    }
    default: markFx(c, cmd, param, FX_NONE, 0); break;
    }
}

void mapXmVol(Cell& c, uint8_t v) {
    if (v < 0x10) return;
    if (v <= 0x50) {
        c.volume = uint8_t(v - 0x10);
        return;
    }
    int n = v & 0x0F;
    switch (v >> 4) {
    case 0x6: c.vfx = FX_VOLSLIDE; c.vparam = uint8_t(n); break;
    case 0x7: c.vfx = FX_VOLSLIDE; c.vparam = uint8_t(n << 4); break;
    case 0x8: c.vfx = FX_FINE_VOL_DN; c.vparam = uint8_t(n); break;
    case 0x9: c.vfx = FX_FINE_VOL_UP; c.vparam = uint8_t(n); break;
    case 0xC: c.vfx = FX_PAN; c.vparam = uint8_t(std::min(64, n * 4)); break;
    case 0xF: c.vfx = FX_TONE; c.vparam = uint8_t(n); break;
    default: break;
    }
}

void mapSt3Porta(Cell& c, uint8_t show, uint8_t param, bool up) {
    int x = param >> 4, y = param & 0x0F;
    if (x == 0xF) markFx(c, show, param, up ? FX_FINE_UP : FX_FINE_DN, uint8_t(y));
    else if (x == 0xE) markFx(c, show, param, up ? FX_XFINE_UP : FX_XFINE_DN, uint8_t(y));
    else markFx(c, show, param, up ? FX_PORTA_UP : FX_PORTA_DN, param);
}

void mapSt3Extra(Cell& c, uint8_t show, uint8_t param) {
    int x = param >> 4, y = param & 0x0F;
    uint8_t fx = FX_NONE, np = uint8_t(y);
    switch (x) {
    case 0x3: fx = FX_VIB_WAVE; break;
    case 0x4: fx = FX_TREM_WAVE; break;
    case 0x6: fx = FX_FINE_DELAY; break;
    case 0x8: fx = FX_PAN; np = uint8_t(std::min(64, y * 4)); break;
    case 0xB: fx = FX_LOOP; break;
    case 0xC: fx = FX_NOTE_CUT; break;
    case 0xD: fx = FX_NOTE_DELAY; break;
    case 0xE: fx = FX_PAT_DELAY; break;
    default: break;
    }
    markFx(c, show, param, fx, np);
}

// S3M and IT share command numbers: 1 = A, 2 = B, ...
void mapSt3Fx(Cell& c, uint8_t cmd, uint8_t param, bool itHexBreak = false) {
    if (cmd == 0) return;
    uint8_t show = uint8_t(cmd + 9); // 1 -> 'A'
    switch (cmd) {
    case 1: markFx(c, show, param, FX_SPEED, param); break;
    case 2: markFx(c, show, param, FX_JUMP, param); break;
    // S3M Cxx is decimal (C10 = row 10), Impulse Tracker Cxx is hex (C10 = row 16)
    case 3: markFx(c, show, param, FX_BREAK, itHexBreak ? param : uint8_t(bcdRow(param))); break;
    case 4: mapVolSlide(c, show, param); break;
    case 5: mapSt3Porta(c, show, param, false); break;
    case 6: mapSt3Porta(c, show, param, true); break;
    case 7: markFx(c, show, param, FX_TONE, param); break;
    case 8: markFx(c, show, param, FX_VIB, param); break;
    case 9: markFx(c, show, param, FX_TREMOR, param); break;
    case 10: markFx(c, show, param, FX_ARP, param); break;
    case 11: markFx(c, show, param, FX_VIB_VOL, param); break;
    case 12: markFx(c, show, param, FX_TONE_VOL, param); break;
    case 13: markFx(c, show, param, FX_VOL, param > 64 ? 64 : param); break;
    case 14: mapVolSlide(c, show, param); break;
    case 15: markFx(c, show, param, FX_OFFSET, param); break;
    case 17: markFx(c, show, param, FX_RETRIG, param); break;
    case 18: markFx(c, show, param, FX_TREMOLO, param); break;
    case 19: mapSt3Extra(c, show, param); break;
    // Txx: 20..FF = BPM; Impulse Tracker also has T0x / T1x tempo slides (Scream Tracker 3 ignores them)
    case 20: markFx(c, show, param, (param >= 0x20 || itHexBreak) ? FX_TEMPO : FX_NONE, param); break;
    case 21: markFx(c, show, param, FX_VIB, param); break;
    case 22: markFx(c, show, param, FX_GLOBAL_VOL, param > 64 ? 64 : param); break;
    case 23: markFx(c, show, param, FX_GVOL_SLIDE, param); break;
    case 24: markFx(c, show, param, FX_PAN, uint8_t(std::min(64, param * 64 / 255))); break;
    default: markFx(c, show, param, FX_NONE, 0); break;
    }
}

// S3M/IT order lists are compacted on load (254 "+++" skipped, everything after the
// first 255 "---" dropped). Bxx still holds the ORIGINAL order index, so it has to be
// translated, otherwise position jumps land on the wrong order (or loop forever).
// map[i] = compact index for file order i; >= song length means "end of song".
void remapOrderJumps(Song& s, const std::vector<int>& map) {
    for (auto& pat : s.patterns) {
        for (auto& c : pat.cells) {
            if (c.fx != FX_JUMP) continue;
            int target = (c.param < map.size()) ? map[c.param] : 255;
            target = std::clamp(target, 0, 255);
            c.param = uint8_t(target);
            c.showParam = uint8_t(target);
        }
    }
}

std::vector<int> buildOrderMap(const std::vector<uint8_t>& raw) {
    const int n = int(raw.size());
    int firstEnd = n;
    for (int i = 0; i < n; ++i) if (raw[i] == 255) { firstEnd = i; break; }
    std::vector<int> compactAt(n, -1);
    for (int i = 0, len = 0; i < firstEnd; ++i)
        if (raw[i] < 254) compactAt[i] = len++;
    std::vector<int> map(n, 255);          // 255 = past the end -> song ends
    int next = 255;
    for (int i = firstEnd - 1; i >= 0; --i) {
        if (compactAt[i] >= 0) next = compactAt[i];
        map[i] = next;                     // "+++" jumps to the next real order
    }
    return map;
}

void mapItVol(Cell& c, uint8_t v) {
    if (v <= 64) {
        c.volume = v;
        return;
    }
    if (v <= 74) { c.vfx = FX_FINE_VOL_UP; c.vparam = uint8_t(v - 65); return; }
    if (v <= 84) { c.vfx = FX_FINE_VOL_DN; c.vparam = uint8_t(v - 75); return; }
    if (v <= 94) { c.vfx = FX_VOLSLIDE; c.vparam = uint8_t((v - 85) << 4); return; }
    if (v <= 104) { c.vfx = FX_VOLSLIDE; c.vparam = uint8_t(v - 95); return; }
    if (v <= 114) { c.vfx = FX_PORTA_DN; c.vparam = uint8_t((v - 105) * 4); return; }
    if (v <= 124) { c.vfx = FX_PORTA_UP; c.vparam = uint8_t((v - 115) * 4); return; }
    if (v >= 128 && v <= 192) { c.vfx = FX_PAN; c.vparam = uint8_t(v - 128); return; }
    if (v >= 193 && v <= 202) { c.vfx = FX_TONE; c.vparam = uint8_t((v - 193) * 8); }
}

void pcm8(Sample& s, const uint8_t* p, int n, bool sign) {
    s.data.resize(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        int v = sign ? int(int8_t(p[i])) : int(p[i]) - 128;
        s.data[static_cast<size_t>(i)] = v / 128.0f;
    }
}

void pcm16(Sample& s, const uint8_t* p, int n) {
    s.data.resize(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        int16_t v = int16_t(p[0] | (p[1] << 8));
        p += 2;
        s.data[static_cast<size_t>(i)] = v / 32768.0f;
    }
}

int channelsFromMagic(const char m[4]) {
    if (!std::memcmp(m, "M.K.", 4) || !std::memcmp(m, "M!K!", 4) || !std::memcmp(m, "FLT4", 4) ||
        !std::memcmp(m, "4CHN", 4))
        return 4;
    if (!std::memcmp(m, "6CHN", 4)) return 6;
    if (!std::memcmp(m, "FLT8", 4) || !std::memcmp(m, "8CHN", 4) || !std::memcmp(m, "OCTA", 4) ||
        !std::memcmp(m, "CD81", 4) || !std::memcmp(m, "OKTA", 4))
        return 8;
    if (m[2] == 'C' && m[3] == 'H' && m[0] >= '0' && m[0] <= '9' && m[1] >= '0' && m[1] <= '9') {
        int n = (m[0] - '0') * 10 + (m[1] - '0');
        if (n >= 1 && n <= 32) return n;
    }
    return 0;
}

const int kAmiga[12] = {1712, 1616, 1525, 1440, 1357, 1281, 1209, 1141, 1077, 1017, 961, 907};

int noteFromPtPeriod(int period) {
    if (period <= 0) return 0;
    int best = 49, bestDiff = 1 << 30;
    for (int n = 0; n < 96; ++n) {
        int oct = n / 12, semi = n % 12;
        int p = (kAmiga[semi] << 2) >> oct;
        int d = std::abs(p - period);
        if (d < bestDiff) {
            bestDiff = d;
            best = n + 1;
        }
    }
    return best;
}

void fillOneSample(Instrument& in, int sampleIndex) {
    for (int i = 0; i < 120; ++i) in.sampleForNote[i] = sampleIndex;
}

Song loadMod(const std::vector<uint8_t>& data) {
    if (data.size() < 600) throw Fail("not a MOD");
    int channels = 0;
    int instruments = 31;
    size_t patAt = 1084;
    if (data.size() >= 1084) channels = channelsFromMagic(reinterpret_cast<const char*>(data.data() + 1080));
    if (!channels) {
        instruments = 15;
        channels = 4;
        patAt = 600;
    }
    R r(data);
    Song s;
    s.format = "MOD";
    s.linear = false;
    s.channels = channels;
    s.name = r.str(20);
    s.speed = 6;
    s.bpm = 125;
    struct Ins {
        int length = 0, loopStart = 0, loopLen = 0, volume = 64, fine = 0;
        std::string name;
    };
    std::vector<Ins> info(static_cast<size_t>(instruments));
    for (int i = 0; i < instruments; ++i) {
        info[static_cast<size_t>(i)].name = r.str(22);
        int words = r.be16();
        int fine = r.u8() & 0x0F;
        if (fine >= 8) fine -= 16;
        info[static_cast<size_t>(i)].fine = fine;
        info[static_cast<size_t>(i)].volume = std::min(64, int(r.u8()));
        info[static_cast<size_t>(i)].loopStart = r.be16() * 2;
        info[static_cast<size_t>(i)].loopLen = r.be16() * 2;
        info[static_cast<size_t>(i)].length = words * 2;
    }
    s.length = std::clamp(int(r.u8()), 1, 128);
    int restart = r.u8();
    s.restart = (restart < s.length) ? restart : 0;
    for (int i = 0; i < 128; ++i) s.order[i] = r.u8();
    if (instruments == 31) r.skip(4);
    int maxPat = 0;
    for (int i = 0; i < s.length; ++i) maxPat = std::max(maxPat, int(s.order[i]));
    s.patterns.resize(static_cast<size_t>(maxPat + 1));
    r.seek(patAt);
    for (int pi = 0; pi <= maxPat; ++pi) {
        Pattern pat = Pattern::make(64, channels);
        for (int row = 0; row < 64; ++row) {
            for (int ch = 0; ch < channels; ++ch) {
                uint8_t b0 = r.u8(), b1 = r.u8(), b2 = r.u8(), b3 = r.u8();
                Cell& c = pat.at(row, ch, channels);
                int smp = (b0 & 0xF0) | (b2 >> 4);
                int period = ((b0 & 0x0F) << 8) | b1;
                c.instrument = uint8_t(std::min(smp, 255));
                if (period) c.note = uint8_t(noteFromPtPeriod(period));
                mapXmFx(c, uint8_t(b2 & 0x0F), b3);
            }
        }
        s.patterns[static_cast<size_t>(pi)] = std::move(pat);
    }
    s.instruments.resize(static_cast<size_t>(instruments));
    s.samples.resize(static_cast<size_t>(instruments));
    for (int i = 0; i < instruments; ++i) {
        const Ins& in = info[static_cast<size_t>(i)];
        s.instruments[static_cast<size_t>(i)].name = in.name;
        fillOneSample(s.instruments[static_cast<size_t>(i)], i);
        Sample& sm = s.samples[static_cast<size_t>(i)];
        sm.name = in.name;
        sm.volume = in.volume;
        sm.finetune = in.fine * 16;
        sm.c4freq = 8363.0;
        if (in.length > 2 && r.left() >= static_cast<size_t>(in.length)) {
            pcm8(sm, r.p, in.length, true);
            r.skip(static_cast<size_t>(in.length));
            if (in.loopLen > 2) {
                sm.loop = true;
                sm.loopStart = std::clamp(in.loopStart, 0, in.length);
                sm.loopEnd = std::clamp(in.loopStart + in.loopLen, sm.loopStart, in.length);
            }
        }
    }
    // ProTracker left-right-right-left, extended across the extra channels.
    for (int ch = 0; ch < channels && ch < 64; ++ch) {
        int slot = ch & 3;
        s.defaultPan[ch] = (slot == 0 || slot == 3) ? 16 : 48;
        s.panKnown[ch] = 1;
    }
    s.modRaw = data;
    return s;
}

Song loadXm(const std::vector<uint8_t>& data) {
    if (data.size() < 336 || std::memcmp(data.data(), "Extended Module: ", 17) != 0) throw Fail("not an XM");
    R r(data);
    r.skip(17);
    Song s;
    s.format = "XM";
    s.name = r.str(20);
    r.u8(); // 0x1a
    r.skip(20);
    r.u16(); // version
    uint32_t headerSize = r.u32();
    if (headerSize < 20) throw Fail("bad XM header");
    size_t headerAt = r.at() - 4;
    s.length = std::clamp(int(r.u16()), 1, 256);
    s.restart = r.u16();
    s.channels = std::clamp(int(r.u16()), 1, 32);
    int numPat = r.u16();
    int numIns = r.u16();
    uint16_t flags = r.u16();
    s.linear = (flags & 1) != 0;
    s.speed = std::max(1, int(r.u16()));
    s.bpm = std::max(32, int(r.u16()));
    for (int i = 0; i < 256; ++i) s.order[i] = (r.left() ? r.u8() : 0);
    if (s.restart >= s.length) s.restart = 0;
    r.seek(headerAt + headerSize);
    if (numPat < 0 || numPat > 256 || numIns < 0 || numIns > 255) throw Fail("bad XM counts");
    s.patterns.resize(static_cast<size_t>(numPat));
    for (int pi = 0; pi < numPat; ++pi) {
        size_t start = r.at();
        uint32_t h = r.u32();
        if (h < 9) throw Fail("bad pattern header");
        r.u8();
        int rows = std::clamp(int(r.u16()), 1, 256);
        int packed = r.u16();
        r.seek(start + h);
        Pattern pat = Pattern::make(rows, s.channels);
        const uint8_t* end = r.p + packed;
        if (end > r.e) throw Fail("truncated pattern");
        R pr(data);
        pr.p = r.p;
        pr.e = end;
        for (int row = 0; row < rows; ++row) {
            for (int ch = 0; ch < s.channels; ++ch) {
                if (pr.p >= pr.e) break;
                Cell& c = pat.at(row, ch, s.channels);
                uint8_t b = pr.u8();
                uint8_t note = 0, ins = 0, vol = 0, fx = 0, param = 0;
                if (b & 0x80) {
                    if (b & 1) note = pr.u8();
                    if (b & 2) ins = pr.u8();
                    if (b & 4) vol = pr.u8();
                    if (b & 8) fx = pr.u8();
                    if (b & 16) param = pr.u8();
                } else {
                    note = b;
                    ins = pr.u8();
                    vol = pr.u8();
                    fx = pr.u8();
                    param = pr.u8();
                }
                if (note == 97) c.note = 254;
                else if (note > 0 && note < 97) c.note = note;
                c.instrument = ins;
                mapXmVol(c, vol);
                mapXmFx(c, fx, param);
            }
        }
        r.p = end;
        s.patterns[static_cast<size_t>(pi)] = std::move(pat);
    }
    s.instruments.resize(static_cast<size_t>(std::max(numIns, 0)));
    for (int ii = 0; ii < numIns; ++ii) {
        size_t start = r.at();
        uint32_t h = r.u32();
        if (h < 4) throw Fail("bad instrument");
        Instrument& in = s.instruments[static_cast<size_t>(ii)];
        if (h >= 29 && r.left() >= 25) {
            in.name = r.str(22);
            r.u8();
            int ns = r.u16();
            // XM keeps at most 16 samples on an instrument. ModPlug and a few
            // other writers go higher; a count past this is a desynced header, not a song.
            if (ns > 128) throw Fail("bad sample count");
            if (ns == 0) {
                r.seek(start + h);
                continue;
            }
            uint32_t sh = r.left() >= 4 ? r.u32() : 40;
            uint8_t map[96];
            std::memset(map, 0, sizeof map);
            if (r.left() >= 96) {
                for (int k = 0; k < 96; ++k) map[k] = r.u8();
            }
            if (r.at() + 112 <= start + h) {
                auto readPts = [&](Envelope& e) {
                    e.pts.resize(12);
                    for (int i = 0; i < 12; ++i) {
                        e.pts[static_cast<size_t>(i)].frame = r.u16();
                        e.pts[static_cast<size_t>(i)].value = r.u16();
                    }
                };
                readPts(in.vol);
                readPts(in.pan);
                int nv = std::clamp(int(r.u8()), 0, 12);
                int np = std::clamp(int(r.u8()), 0, 12);
                in.vol.pts.resize(static_cast<size_t>(nv));
                in.pan.pts.resize(static_cast<size_t>(np));
                in.vol.sustainPoint = r.u8();
                in.vol.loopStart = r.u8();
                in.vol.loopEnd = r.u8();
                in.pan.sustainPoint = r.u8();
                in.pan.loopStart = r.u8();
                in.pan.loopEnd = r.u8();
                const uint8_t vt = r.u8();
                const uint8_t pt = r.u8();
                in.vol.on = (vt & 1) != 0;
                in.vol.sustain = (vt & 2) != 0;
                in.vol.loop = (vt & 4) != 0;
                in.pan.on = (pt & 1) != 0;
                in.pan.sustain = (pt & 2) != 0;
                in.pan.loop = (pt & 4) != 0;
                r.u8();
                in.vibSweep = r.u8();
                in.vibDepth = r.u8();
                in.vibRate = r.u8();
                in.fadeOut = r.u16();
            }
            r.seek(start + h);
            struct SH {
                uint32_t len, loopStart, loopLen;
                uint8_t volume, type, pan, reserved;
                int8_t fine, rel;
                std::string name;
            };
            std::vector<SH> heads(static_cast<size_t>(ns));
            int base = int(s.samples.size());
            for (int si = 0; si < ns; ++si) {
                size_t hs = r.at();
                SH& hd = heads[static_cast<size_t>(si)];
                hd.len = r.u32();
                hd.loopStart = r.u32();
                hd.loopLen = r.u32();
                hd.volume = r.u8();
                hd.fine = int8_t(r.u8());
                hd.type = r.u8();
                hd.pan = r.u8();
                hd.rel = int8_t(r.u8());
                hd.reserved = r.u8();
                hd.name = r.str(22);
                if (sh < 40) sh = 40;
                if (sh > 40 && !r.trySeek(hs + sh)) break;
            }
            for (int n = 0; n < 96; ++n) {
                if (map[n] < ns) in.sampleForNote[n] = base + map[n];
            }
            for (int n = 96; n < 120; ++n) in.sampleForNote[n] = in.sampleForNote[95];
            for (int si = 0; si < ns; ++si) {
                const SH& hd = heads[static_cast<size_t>(si)];
                Sample sm;
                sm.name = hd.name.empty() ? in.name : hd.name;
                sm.volume = std::min(64, int(hd.volume));
                sm.finetune = hd.fine;
                sm.relNote = hd.rel;
                sm.pan = std::clamp(int(hd.pan) * 64 / 255, 0, 64);
                sm.c4freq = 8363.0;
                // ModPlug / OpenMPT pack the sample as 4-bit ADPCM and mark the
                // reserved byte with 0xAD. `len` is the unpacked frame count;
                // the file holds a 16-byte delta table plus one nibble per frame.
                const bool adpcm = hd.reserved == 0xAD && (hd.type & 0x10) == 0 && hd.len > 0 && hd.len < 8 * 1024 * 1024;
                if (adpcm) {
                    const size_t stored = 16 + (size_t(hd.len) + 1) / 2;
                    const size_t take = std::min(stored, r.left());
                    if (take >= 16) {
                        const uint8_t* src = r.p;
                        int8_t table[16];
                        for (int t = 0; t < 16; ++t) table[t] = int8_t(src[t]);
                        const size_t nibBytes = take - 16;
                        sm.data.resize(hd.len);
                        int acc = 0;
                        for (uint32_t i = 0; i < hd.len; ++i) {
                            const size_t bi = i >> 1;
                            uint8_t nib = 0;
                            if (bi < nibBytes) {
                                const uint8_t by = src[16 + bi];
                                nib = (i & 1) ? uint8_t(by >> 4) : uint8_t(by & 0x0F);
                            }
                            acc = int8_t(acc + table[nib & 15]);
                            sm.data[i] = acc / 128.0f;
                        }
                        if ((hd.type & 3) && hd.loopLen > 0) {
                            sm.loop = true;
                            sm.pingpong = (hd.type & 2) != 0;
                            const int frames = int(hd.len);
                            sm.loopStart = std::clamp(int(hd.loopStart), 0, frames);
                            sm.loopEnd = std::clamp(int(hd.loopStart + hd.loopLen), sm.loopStart, frames);
                        }
                    }
                    r.skip(take);
                } else {
                bool bits16 = (hd.type & 0x10) != 0;
                int frames = bits16 ? int(hd.len / 2) : int(hd.len);
                if (frames > 0 && r.left() >= hd.len) {
                    if (!bits16) {
                        std::vector<uint8_t> raw(hd.len);
                        int acc = 0;
                        for (uint32_t i = 0; i < hd.len; ++i) {
                            acc = int8_t(acc + int8_t(r.u8()));
                            raw[i] = uint8_t(acc);
                        }
                        pcm8(sm, raw.data(), frames, true);
                    } else {
                        std::vector<uint8_t> raw(hd.len);
                        int acc = 0;
                        for (int i = 0; i < frames; ++i) {
                            int16_t d = int16_t(r.u16());
                            acc = int16_t(acc + d);
                            raw[static_cast<size_t>(i * 2)] = uint8_t(acc & 0xFF);
                            raw[static_cast<size_t>(i * 2 + 1)] = uint8_t((acc >> 8) & 0xFF);
                        }
                        pcm16(sm, raw.data(), frames);
                    }
                    if (hd.type & 3) {
                        int ls = bits16 ? int(hd.loopStart / 2) : int(hd.loopStart);
                        int ll = bits16 ? int(hd.loopLen / 2) : int(hd.loopLen);
                        if (ll > 0) {
                            sm.loop = true;
                            sm.pingpong = (hd.type & 2) != 0;
                            sm.loopStart = std::clamp(ls, 0, frames);
                            sm.loopEnd = std::clamp(ls + ll, sm.loopStart, frames);
                        }
                    }
                } else if (hd.len) {
                    r.skip(std::min<size_t>(hd.len, r.left()));
                }
                }
                s.samples.push_back(std::move(sm));
            }
        } else {
            r.seek(start + h);
        }
    }
    return s;
}

// IT 2.14 / 2.15 sample decompression. Algorithm by Olivier Lapicque (public domain).
struct Bits {
    const uint8_t* pos = nullptr;
    size_t left = 0;
    uint32_t bits = 0;
    int num = 0;
    uint32_t read(int n) {
        if (n <= 0 || n >= 32) throw Fail("bad bit width");
        uint32_t maskN = (n == 32) ? 0xFFFFFFFFu : ((1u << n) - 1u);
        uint32_t retval = bits & maskN;
        if (num < n) {
            uint32_t offset = uint32_t(num);
            if (left == 0) throw Fail("compressed sample ended early");
            uint32_t b0 = pos[0];
            uint32_t b1 = left > 1 ? pos[1] : 0;
            uint32_t b2 = left > 2 ? pos[2] : 0;
            uint32_t b3 = left > 3 ? pos[3] : 0;
            bits = b0 | (b1 << 8) | (b2 << 16) | (b3 << 24);
            size_t used = std::min(left, size_t(4));
            num = int(used * 8);
            pos += 4;
            left -= used;
            n -= int(offset);
            uint32_t m = (1u << n) - 1u;
            retval |= (bits & m) << offset;
        }
        bits >>= n;
        num -= n;
        return retval;
    }
};

int32_t signExtend(uint32_t v, int width) {
    if (width <= 0 || width >= 31) return int32_t(v);
    uint32_t m = 1u << (width - 1);
    v &= (m << 1) - 1u;
    if (v & m) v |= ~((m << 1) - 1u);
    return int32_t(v);
}

Bits openBlock(R& r) {
    uint16_t sz = r.u16();
    r.need(sz);
    static thread_local std::vector<uint8_t> buf;
    buf.assign(static_cast<size_t>(sz) + 8, 0);
    std::memcpy(buf.data(), r.p, sz);
    r.skip(sz);
    Bits b;
    b.pos = buf.data();
    b.left = sz;
    return b;
}

void decompress8(R& r, uint8_t* dst, int len, bool it215) {
    std::memset(dst, 0, static_cast<size_t>(len));
    int left = len;
    uint8_t* out = dst;
    uint32_t block = 0;
    uint8_t width = 9, temp = 0, temp2 = 0;
    Bits bits;
    while (left > 0) {
        if (!block) {
            block = 0x8000;
            width = 9;
            temp = temp2 = 0;
            bits = openBlock(r);
        }
        uint32_t d = std::min<uint32_t>(block, uint32_t(left));
        uint32_t pos = 0;
        while (pos < d) {
            uint32_t v = bits.read(width);
            if (width < 7) {
                uint32_t i = 1u << (width - 1);
                if (i == (v & 0xFFFF)) {
                    v = (bits.read(3) + 1) & 0xFF;
                    width = uint8_t(v) < width ? uint8_t(v) : uint8_t((v + 1) & 0xFF);
                    continue;
                }
            } else if (width < 9) {
                uint16_t i = uint16_t((0xFF >> (9 - width)) + 4);
                uint16_t j = uint16_t(i - 8);
                if (v > j && v <= i) {
                    v -= j;
                    width = uint8_t(v) < width ? uint8_t(v) : uint8_t((v + 1) & 0xFF);
                    continue;
                }
            } else if (width >= 10) {
                ++pos;
                continue;
            } else if (v >= 256) {
                width = uint8_t((v + 1) & 0xFF);
                continue;
            }
            int delta = (width < 8) ? signExtend(v, width) : int(v);
            temp = uint8_t(temp + delta);
            temp2 = uint8_t(temp2 + temp);
            out[pos++] = it215 ? temp2 : temp;
        }
        block -= d;
        left -= int(d);
        out += d;
    }
}

void decompress16(R& r, int16_t* dst, int len, bool it215) {
    std::memset(dst, 0, static_cast<size_t>(len) * 2);
    int left = len;
    int16_t* out = dst;
    uint32_t block = 0;
    uint8_t width = 17;
    int16_t temp = 0, temp2 = 0;
    Bits bits;
    while (left > 0) {
        if (!block) {
            block = 0x4000;
            width = 17;
            temp = temp2 = 0;
            bits = openBlock(r);
        }
        uint32_t d = std::min<uint32_t>(block, uint32_t(left));
        uint32_t pos = 0;
        while (pos < d) {
            uint32_t v = bits.read(width);
            if (width < 7) {
                uint32_t i = 1u << (width - 1);
                if (i == v) {
                    v = bits.read(4) + 1;
                    width = uint8_t(v) < width ? uint8_t(v) : uint8_t((v + 1) & 0xFF);
                    continue;
                }
            } else if (width < 17) {
                uint32_t i = (0xFFFFu >> (17 - width)) + 8;
                uint32_t j = (i - 16) & 0xFFFF;
                if (v > j && v <= (i & 0xFFFF)) {
                    v -= j;
                    width = uint8_t(v) < width ? uint8_t(v) : uint8_t((v + 1) & 0xFF);
                    continue;
                }
            } else if (width >= 18) {
                ++pos;
                continue;
            } else if (v >= 0x10000) {
                width = uint8_t((v + 1) & 0xFF);
                continue;
            }
            int delta = (width < 16) ? signExtend(v, width) : int(v);
            temp = int16_t(temp + delta);
            temp2 = int16_t(temp2 + temp);
            out[pos++] = it215 ? temp2 : temp;
        }
        block -= d;
        left -= int(d);
        out += d;
    }
}

Song loadS3m(const std::vector<uint8_t>& data) {
    if (data.size() < 96 || std::memcmp(data.data() + 44, "SCRM", 4) != 0) throw Fail("not an S3M");
    R r(data);
    Song s;
    s.format = "S3M";
    s.linear = false;
    s.name = r.str(28);
    r.skip(4); // 0x1a, type, reserved
    int ordNum = r.u16();
    int insNum = r.u16();
    int patNum = r.u16();
    r.u16(); // flags
    r.u16(); // tracker version
    uint16_t sampleFormat = r.u16(); // 1 = signed, 2 = unsigned
    r.skip(4);
    s.globalVolume = std::clamp(int(r.u8()), 0, 64);
    s.speed = std::max(1, int(r.u8()));
    s.bpm = std::max(32, int(r.u8()));
    r.u8(); // master volume
    r.skip(12);
    uint8_t settings[32];
    for (int i = 0; i < 32; ++i) settings[i] = r.u8();
    if (ordNum < 1 || ordNum > 256 || insNum < 0 || insNum > 255 || patNum < 0 || patNum > 256)
        throw Fail("bad S3M counts");
    // 255 marks the end of the played order and 254 is a skip, but the file
    // still stores all ordNum bytes. Stopping at the first 255 shifts every
    // parapointer and the next seek reports "bad offset".
    int len = 0;
    bool ended = false;
    std::vector<uint8_t> rawOrders;
    for (int i = 0; i < ordNum; ++i) {
        uint8_t o = r.u8();
        rawOrders.push_back(o);
        if (o == 255) ended = true;
        if (ended || o >= 254) continue;
        if (len < 256) s.order[len++] = o;
    }
    s.length = std::max(1, len);
    const std::vector<int> orderMap = buildOrderMap(rawOrders);
    std::vector<uint16_t> insPtr(static_cast<size_t>(insNum)), patPtr(static_cast<size_t>(patNum));
    for (int i = 0; i < insNum; ++i) insPtr[static_cast<size_t>(i)] = r.u16();
    for (int i = 0; i < patNum; ++i) patPtr[static_cast<size_t>(i)] = r.u16();
    int chans = 0;
    for (int i = 0; i < 32; ++i) {
        if (settings[i] < 16) chans = i + 1;
    }
    s.patterns.resize(static_cast<size_t>(patNum));
    int used = 0;
    for (int pi = 0; pi < patNum; ++pi) {
        Pattern pat = Pattern::make(64, 32);
        const size_t base = size_t(patPtr[static_cast<size_t>(pi)]) * 16;
        if (patPtr[static_cast<size_t>(pi)] && r.trySeek(base) && r.left() >= 2) {
            const uint16_t packed = r.u16();
            const size_t endAt = std::min(data.size(), r.at() + size_t(packed));
            auto pull = [&](uint8_t& o) -> bool {
                if (r.at() >= endAt || r.p >= r.e) return false;
                o = *r.p++;
                return true;
            };
            for (int row = 0; row < 64;) {
                uint8_t what = 0;
                if (!pull(what)) break;
                if (what == 0) {
                    ++row;
                    continue;
                }
                int ch = what & 31;
                uint8_t note = 255, ins = 0, vol = 255, fx = 0, param = 0;
                bool ok = true;
                if (what & 32) ok = pull(note) && pull(ins);
                if (ok && (what & 64)) ok = pull(vol);
                if (ok && (what & 128)) ok = pull(fx) && pull(param);
                if (!ok) break;
                Cell& c = pat.at(row, ch, 32);
                if (note == 254) c.note = 254;
                else if (note < 254) {
                    int semi = (note >> 4) * 12 + (note & 0x0F);
                    if ((note & 0x0F) < 12 && semi < 120) c.note = uint8_t(semi + 1);
                }
                c.instrument = ins;
                if (vol <= 64) c.volume = vol;
                mapSt3Fx(c, fx, param);
                used = std::max(used, ch + 1);
            }
        }
        // Keep 32 columns internally so channel indexes stay put, then shrink.
        s.patterns[static_cast<size_t>(pi)] = std::move(pat);
    }
    remapOrderJumps(s, orderMap);
    s.channels = std::clamp(std::max(chans, used), 1, 32);
    for (auto& pat : s.patterns) {
        if (s.channels == 32) break;
        Pattern shrunk = Pattern::make(pat.rows, s.channels);
        for (int row = 0; row < pat.rows; ++row)
            for (int ch = 0; ch < s.channels; ++ch) shrunk.at(row, ch, s.channels) = pat.at(row, ch, 32);
        pat = std::move(shrunk);
    }
    s.instruments.resize(static_cast<size_t>(insNum));
    s.samples.resize(static_cast<size_t>(insNum));
    bool signedSamples = sampleFormat == 1;
    for (int i = 0; i < insNum; ++i) {
        const size_t base = size_t(insPtr[static_cast<size_t>(i)]) * 16;
        if (!insPtr[static_cast<size_t>(i)] || !r.trySeek(base) || r.left() < 80) continue;
        uint8_t type = r.u8();
        r.skip(12);
        // S3M parapointer is stored high, low, mid. Offset is that 24-bit value times 16.
        uint8_t memHi = r.u8(), memLo = r.u8(), memMid = r.u8();
        uint32_t length = r.u32();
        uint32_t loopStart = r.u32();
        uint32_t loopEnd = r.u32();
        uint8_t volume = r.u8();
        r.u8();
        r.u8(); // pack
        uint8_t flags = r.u8();
        uint32_t c2 = r.u32();
        r.skip(12);
        std::string name = r.str(28);
        r.skip(4); // SCRS
        s.instruments[static_cast<size_t>(i)].name = name;
        fillOneSample(s.instruments[static_cast<size_t>(i)], i);
        Sample& sm = s.samples[static_cast<size_t>(i)];
        sm.name = name;
        sm.volume = std::min(64, int(volume));
        sm.c4freq = c2 ? double(c2) : 8363.0;
        if (type != 1 || length == 0 || length > 8 * 1024 * 1024) continue;
        bool bits16 = (flags & 4) != 0;
        size_t off = ((size_t(memHi) << 16) | (size_t(memMid) << 8) | size_t(memLo)) * 16;
        size_t leOff = (size_t(memHi) | (size_t(memLo) << 8) | (size_t(memMid) << 16)) * 16;
        size_t bytes = bits16 ? size_t(length) * 2 : size_t(length);
        if (off + bytes > data.size() && leOff + bytes <= data.size()) off = leOff;
        if (off + bytes > data.size()) continue;
        const uint8_t* raw = data.data() + off;
        if (bits16) pcm16(sm, raw, int(length));
        else pcm8(sm, raw, int(length), signedSamples);
        if (flags & 1) {
            sm.loop = true;
            sm.loopStart = int(std::min(loopStart, length));
            sm.loopEnd = int(std::min(loopEnd, length));
            if (sm.loopEnd <= sm.loopStart) sm.loop = false;
        }
    }
    return s;
}

Song loadIt(const std::vector<uint8_t>& data) {
    if (data.size() < 192 || std::memcmp(data.data(), "IMPM", 4) != 0) throw Fail("not an IT");
    R r(data);
    r.skip(4);
    Song s;
    s.format = "IT";
    s.name = r.str(26);
    r.skip(2);
    int ordNum = r.u16();
    int insNum = r.u16();
    int smpNum = r.u16();
    int patNum = r.u16();
    r.u16(); // created with
    uint16_t cmwt = r.u16();
    uint16_t flags = r.u16();
    r.u16();
    s.globalVolume = std::clamp(int(r.u8()), 0, 128);
    if (s.globalVolume > 64) s.globalVolume = 64;
    r.u8();
    s.speed = std::max(1, int(r.u8()));
    s.bpm = std::max(32, int(r.u8()));
    r.skip(2);
    r.u16();
    r.u32();
    r.skip(4);
    uint8_t pans[64], vols[64];
    for (int i = 0; i < 64; ++i) pans[i] = r.u8();
    for (int i = 0; i < 64; ++i) vols[i] = r.u8();
    (void)vols;
    s.linear = (flags & 8) != 0;
    bool useIns = (flags & 4) != 0;
    if (ordNum < 1 || ordNum > 256 || insNum < 0 || insNum > 255 || smpNum < 0 || smpNum > 255 || patNum < 0 ||
        patNum > 256)
        throw Fail("bad IT counts");
    int len = 0;
    bool ended = false;
    std::vector<uint8_t> rawOrders;
    for (int i = 0; i < ordNum; ++i) {
        uint8_t o = r.u8();
        rawOrders.push_back(o);
        if (o == 255) ended = true;
        if (ended || o >= 254) continue;
        if (len < 256) s.order[len++] = o;
    }
    s.length = std::max(1, len);
    const std::vector<int> orderMap = buildOrderMap(rawOrders);
    std::vector<uint32_t> insOff(static_cast<size_t>(insNum)), smpOff(static_cast<size_t>(smpNum)),
        patOff(static_cast<size_t>(patNum));
    for (int i = 0; i < insNum; ++i) insOff[static_cast<size_t>(i)] = r.u32();
    for (int i = 0; i < smpNum; ++i) smpOff[static_cast<size_t>(i)] = r.u32();
    for (int i = 0; i < patNum; ++i) patOff[static_cast<size_t>(i)] = r.u32();

    s.samples.resize(static_cast<size_t>(smpNum));
    for (int i = 0; i < smpNum; ++i) {
        if (!smpOff[static_cast<size_t>(i)]) continue;
        r.seek(smpOff[static_cast<size_t>(i)]);
        if (r.left() < 4 || std::memcmp(r.p, "IMPS", 4) != 0) continue;
        r.skip(4);
        r.skip(12);
        r.u8();
        uint8_t gvl = r.u8();
        uint8_t flg = r.u8();
        uint8_t volume = r.u8();
        std::string name = r.str(26);
        uint8_t cvt = r.u8();
        r.u8();
        uint32_t length = r.u32();
        uint32_t loopBeg = r.u32();
        uint32_t loopEnd = r.u32();
        uint32_t c5 = r.u32();
        r.u32();
        r.u32();
        uint32_t pointer = r.u32();
        Sample& sm = s.samples[static_cast<size_t>(i)];
        sm.name = name;
        sm.volume = std::min(64, volume * std::max(1, int(gvl)) / 64);
        sm.c4freq = c5 ? double(c5) / 2.0 : 8363.0;
        if (!(flg & 1) || length == 0 || length > 8 * 1024 * 1024) continue;
        bool bits16 = (flg & 2) != 0;
        bool stereo = (flg & 4) != 0;
        bool compressed = (flg & 8) != 0;
        bool it215 = compressed && (cvt & 4);
        int frames = int(length);
        r.seek(pointer);
        std::vector<float> mono;
        if (compressed) {
            if (bits16) {
                std::vector<int16_t> tmp(static_cast<size_t>(frames) * (stereo ? 2 : 1));
                decompress16(r, tmp.data(), int(tmp.size()), it215);
                mono.resize(static_cast<size_t>(frames));
                for (int k = 0; k < frames; ++k)
                    mono[static_cast<size_t>(k)] = tmp[static_cast<size_t>(stereo ? k * 2 : k)] / 32768.0f;
            } else {
                std::vector<uint8_t> tmp(static_cast<size_t>(frames) * (stereo ? 2 : 1));
                decompress8(r, tmp.data(), int(tmp.size()), it215);
                pcm8(sm, tmp.data(), frames, true);
                if (stereo) {
                    for (int k = 0; k < frames; ++k) sm.data[static_cast<size_t>(k)] = tmp[static_cast<size_t>(k * 2)] / 128.0f;
                }
                mono.clear();
            }
        } else {
            bool sign = (cvt & 1) != 0;
            bool delta = (cvt & 4) != 0;
            size_t count = size_t(frames) * (stereo ? 2 : 1);
            if (bits16) {
                r.need(count * 2);
                std::vector<int16_t> tmp(count);
                int accL = 0, accR = 0;
                for (size_t k = 0; k < count; ++k) {
                    int v = int16_t(r.u16());
                    if (!sign) v = int16_t(uint16_t(v) ^ 0x8000);
                    if (delta) {
                        if (!stereo || (k % 2) == 0) {
                            accL = int16_t(accL + v);
                            v = accL;
                        } else {
                            accR = int16_t(accR + v);
                            v = accR;
                        }
                    }
                    tmp[k] = int16_t(v);
                }
                mono.resize(static_cast<size_t>(frames));
                for (int k = 0; k < frames; ++k)
                    mono[static_cast<size_t>(k)] = tmp[static_cast<size_t>(stereo ? k * 2 : k)] / 32768.0f;
            } else {
                r.need(count);
                std::vector<uint8_t> tmp(count);
                int accL = 0, accR = 0;
                for (size_t k = 0; k < count; ++k) {
                    int v = r.u8();
                    if (delta) {
                        if (!stereo || (k % 2) == 0) {
                            accL = (accL + v) & 0xFF;
                            v = accL;
                        } else {
                            accR = (accR + v) & 0xFF;
                            v = accR;
                        }
                    }
                    tmp[k] = uint8_t(v);
                }
                pcm8(sm, tmp.data(), frames, sign);
                if (stereo) {
                    Sample left;
                    std::vector<uint8_t> l(static_cast<size_t>(frames));
                    for (int k = 0; k < frames; ++k) l[static_cast<size_t>(k)] = tmp[static_cast<size_t>(k * 2)];
                    pcm8(sm, l.data(), frames, sign);
                }
                mono.clear();
            }
        }
        if (!mono.empty()) sm.data = std::move(mono);
        if ((flg & 0x10) && loopEnd > loopBeg) {
            sm.loop = true;
            sm.pingpong = (flg & 0x40) != 0;
            sm.loopStart = int(std::min<uint32_t>(loopBeg, uint32_t(sm.data.size())));
            sm.loopEnd = int(std::min<uint32_t>(loopEnd, uint32_t(sm.data.size())));
        }
        (void)cmwt;
    }

    if (useIns) {
        s.instruments.resize(static_cast<size_t>(insNum));
        for (int i = 0; i < insNum; ++i) {
            if (!insOff[static_cast<size_t>(i)]) continue;
            r.seek(insOff[static_cast<size_t>(i)]);
            if (r.left() < 64 || std::memcmp(r.p, "IMPI", 4) != 0) continue;
            Instrument& in = s.instruments[static_cast<size_t>(i)];
            if (r.left() >= 58) {
                const char* nm = reinterpret_cast<const char*>(r.p + 32);
                size_t nlen = 0;
                while (nlen < 26 && nm[nlen]) ++nlen;
                in.name.assign(nm, nlen);
            }
            if (r.left() < 64 + 240) continue;
            const uint8_t* map = r.p + 64;
            for (int n = 0; n < 120; ++n) {
                int note = map[n * 2];
                int smp = map[n * 2 + 1];
                if (note < 120) in.noteMap[n] = note;
                if (smp >= 1 && smp <= smpNum) in.sampleForNote[n] = smp - 1;
            }
        }
    } else {
        s.instruments.resize(static_cast<size_t>(smpNum));
        for (int i = 0; i < smpNum; ++i) {
            s.instruments[static_cast<size_t>(i)].name = s.samples[static_cast<size_t>(i)].name;
            fillOneSample(s.instruments[static_cast<size_t>(i)], i);
        }
    }

    s.patterns.resize(static_cast<size_t>(std::max(patNum, 1)));
    int used = 1;
    for (int pi = 0; pi < patNum; ++pi) {
        if (!patOff[static_cast<size_t>(pi)]) {
            s.patterns[static_cast<size_t>(pi)] = Pattern::make(64, 64);
            continue;
        }
        r.seek(patOff[static_cast<size_t>(pi)]);
        uint16_t length = r.u16();
        int rows = std::clamp(int(r.u16()), 1, 256);
        r.u32();
        if (length < 8) throw Fail("bad IT pattern");
        size_t dataBytes = length - 8;
        r.need(dataBytes);
        const uint8_t* end = r.p + dataBytes;
        Pattern wide = Pattern::make(rows, 64);
        uint8_t mask[64]{}, lastN[64], lastI[64], lastV[64], lastF[64], lastP[64];
        std::memset(lastN, 0, sizeof lastN);
        std::memset(lastI, 0, sizeof lastI);
        std::memset(lastV, 255, sizeof lastV);
        std::memset(lastF, 0, sizeof lastF);
        std::memset(lastP, 0, sizeof lastP);
        int row = 0;
        while (r.p < end && row < rows) {
            uint8_t b = r.u8();
            if (b == 0) {
                ++row;
                continue;
            }
            int ch = (b - 1) & 63;
            if (b & 0x80) mask[ch] = r.u8();
            uint8_t m = mask[ch];
            Cell& c = wide.at(row, ch, 64);
            uint8_t note = 255, ins = 0, vol = 255, fx = 0, param = 0;
            bool gotN = false, gotI = false, gotV = false, gotF = false;
            if (m & 1) { note = r.u8(); lastN[ch] = note; gotN = true; }
            else if (m & 16) { note = lastN[ch]; gotN = true; }
            if (m & 2) { ins = r.u8(); lastI[ch] = ins; gotI = true; }
            else if (m & 32) { ins = lastI[ch]; gotI = true; }
            if (m & 4) { vol = r.u8(); lastV[ch] = vol; gotV = true; }
            else if (m & 64) { vol = lastV[ch]; gotV = true; }
            if (m & 8) { fx = r.u8(); param = r.u8(); lastF[ch] = fx; lastP[ch] = param; gotF = true; }
            else if (m & 128) { fx = lastF[ch]; param = lastP[ch]; gotF = true; }
            if (gotN) {
                if (note == 254) c.note = 254;
                else if (note == 253) c.note = 255;
                else if (note < 120) c.note = uint8_t(note + 1);
            }
            if (gotI) c.instrument = ins;
            if (gotV) mapItVol(c, vol);
            if (gotF) mapSt3Fx(c, fx, param, true);
            if (gotN || gotI) used = std::max(used, ch + 1);
        }
        s.patterns[static_cast<size_t>(pi)] = std::move(wide);
    }
    remapOrderJumps(s, orderMap);
    int unmuted = 1;
    for (int i = 0; i < 64; ++i) {
        if ((pans[i] & 0x80) == 0) unmuted = i + 1;
        if (pans[i] <= 64) {
            s.defaultPan[i] = pans[i];
            s.panKnown[i] = 1;
        }
    }
    s.channels = std::clamp(std::max(used, std::min(unmuted, used + 4)), 1, 64);
    if (s.channels < 64) {
        for (auto& pat : s.patterns) {
            Pattern shrunk = Pattern::make(pat.rows, s.channels);
            for (int row = 0; row < pat.rows; ++row)
                for (int ch = 0; ch < s.channels; ++ch) shrunk.at(row, ch, s.channels) = pat.at(row, ch, 64);
            pat = std::move(shrunk);
        }
    }
    return s;
}

} // namespace

void writeCellEffect(Cell& cell, uint8_t show, uint8_t param, bool st3) {
    cell.hasFx = 0;
    cell.fx = FX_NONE;
    cell.param = 0;
    cell.show = 0;
    cell.showParam = 0;
    if (st3) {
        if (show >= 10) mapSt3Fx(cell, uint8_t(show - 9), param);
    } else {
        mapXmFx(cell, show, param);
    }
    if (!cell.hasFx && (show || param)) {
        cell.hasFx = 1;
        cell.show = show;
        cell.showParam = param;
    }
}

Pattern Pattern::make(int rows, int channels) {
    Pattern p;
    p.rows = std::max(1, rows);
    p.cells.assign(static_cast<size_t>(p.rows * std::max(1, channels)), Cell{});
    return p;
}

Song Song::blank() {
    Song s;
    s.name.clear();
    s.format = "PT4X";
    s.channels = 10;
    s.speed = 6;
    s.bpm = 125;
    s.length = 1;
    s.restart = 0;
    s.linear = true;
    s.order[0] = 0;
    s.patterns.push_back(Pattern::make(64, 10));
    s.strips.resize(10);
    return s;
}

void Song::setChannels(int n) {
    n = std::clamp(n, 1, 32);
    if (n == channels) return;
    for (auto& p : patterns) {
        std::vector<Cell> next(static_cast<size_t>(p.rows * n));
        int copy = std::min(n, channels);
        for (int row = 0; row < p.rows; ++row)
            for (int ch = 0; ch < copy; ++ch) next[static_cast<size_t>(row * n + ch)] = p.at(row, ch, channels);
        p.cells.swap(next);
        if (int(p.fx.size()) > n) p.fx.resize(static_cast<size_t>(n));
    }
    channels = n;
    if (int(strips.size()) > n) strips.resize(static_cast<size_t>(n));
    else strips.resize(static_cast<size_t>(n));
}

void Song::ensureMixer() {
    if (int(strips.size()) < channels) strips.resize(static_cast<size_t>(channels));
}

void Song::ensurePattern(int index) {
    if (index < 0 || index > 255) return;
    const int rows = patterns.empty() ? 64 : std::clamp(patterns[0].rows, 1, 256);
    while (int(patterns.size()) <= index) patterns.push_back(Pattern::make(rows, channels));
}

void Song::setPatternRows(int pattern, int rows) {
    if (pattern < 0 || pattern > 255) return;
    rows = std::clamp(rows, 1, 256);
    while (int(patterns.size()) <= pattern) patterns.push_back(Pattern::make(rows, channels));
    Pattern& p = patterns[static_cast<size_t>(pattern)];
    std::vector<Cell> next(static_cast<size_t>(rows * channels));
    int copyR = std::min(rows, p.rows);
    for (int row = 0; row < copyR; ++row)
        for (int ch = 0; ch < channels; ++ch) next[static_cast<size_t>(row * channels + ch)] = p.at(row, ch, channels);
    p.rows = rows;
    p.cells.swap(next);
    for (auto& lane : p.fx) {
        auto fit = [&](std::vector<uint8_t>& v) {
            if (v.empty()) return;
            const uint8_t fill = v.back();
            v.resize(static_cast<size_t>(rows), fill);
        };
        fit(lane.a);
        fit(lane.b);
        fit(lane.c);
    }
}

FxLane& Pattern::lane(int channel) {
    if (channel < 0) channel = 0;
    if (int(fx.size()) <= channel) fx.resize(static_cast<size_t>(channel + 1));
    FxLane& lane = fx[static_cast<size_t>(channel)];
    auto fit = [&](std::vector<uint8_t>& v, uint8_t def) {
        if (int(v.size()) == rows) return;
        const uint8_t fill = v.empty() ? def : v.back();
        v.resize(static_cast<size_t>(rows), fill);
    };
    fit(lane.a, 64);
    fit(lane.b, 30);
    fit(lane.c, 100);
    return lane;
}

const Pattern* Song::patternByOrder(int orderIndex) const {
    if (orderIndex < 0 || orderIndex >= length) return nullptr;
    int p = order[orderIndex];
    if (p < 0 || p >= int(patterns.size())) return nullptr;
    return &patterns[static_cast<size_t>(p)];
}

void noteText(int note, char out[4]) {
    if (note <= 0 || note >= 255) {
        out[0] = out[1] = out[2] = '.';
        out[3] = 0;
        return;
    }
    if (note == 254) {
        out[0] = 'O';
        out[1] = 'F';
        out[2] = 'F';
        out[3] = 0;
        return;
    }
    static const char* names[] = {"C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-"};
    int s = note - 1;
    int oct = s / 12;
    if (oct > 9) oct = 9;
    out[0] = names[s % 12][0];
    out[1] = names[s % 12][1];
    out[2] = char('0' + oct);
    out[3] = 0;
}

namespace {

struct Rd {
    const uint8_t* p;
    const uint8_t* e;
    bool ok = true;
    uint8_t u8() {
        if (p >= e) {
            ok = false;
            return 0;
        }
        return *p++;
    }
    uint16_t u16() {
        const uint16_t v = u8();
        return uint16_t(v | (uint16_t(u8()) << 8));
    }
    uint32_t u32() {
        const uint32_t v = u16();
        return v | (uint32_t(u16()) << 16);
    }
    float f32() {
        const uint32_t v = u32();
        float f = 0;
        std::memcpy(&f, &v, 4);
        return f;
    }
    std::string str() {
        const uint16_t n = u16();
        if (!ok || p + n > e) {
            ok = false;
            return {};
        }
        std::string s(reinterpret_cast<const char*>(p), reinterpret_cast<const char*>(p) + n);
        p += n;
        return s;
    }
    void take(void* d, size_t n) {
        if (!ok || p + n > e) {
            ok = false;
            return;
        }
        if (d && n) std::memcpy(d, p, n);
        p += n;
    }
};

void readPlug(Rd& r, PlugSlot& s, int* track = nullptr) {
    s.kind = r.u8();
    s.patternOnly = r.u8();
    const uint16_t tr = r.u16();
    if (track) *track = tr;
    s.path = r.str();
    s.name = r.str();
    r.take(s.cid, 16);
    const uint16_t np = r.u16();
    if (np > 4096) {
        r.ok = false;
        return;
    }
    s.params.resize(np);
    for (uint16_t i = 0; i < np; ++i) s.params[i] = r.f32();
    const uint32_t nc = r.u32();
    if (nc > 8 * 1024 * 1024) {
        r.ok = false;
        return;
    }
    s.chunk.resize(nc);
    r.take(s.chunk.empty() ? nullptr : s.chunk.data(), nc);
}

} // namespace

Song loadExtContainer(const std::vector<uint8_t>& data) {
    if (data.size() < 8 || std::memcmp(data.data(), "PT4X", 3) != 0 || data[3] < 1 || data[3] > 3)
        throw std::runtime_error("not a PT4X container");
    const int ver = data[3];
    const uint32_t xmLen = uint32_t(data[4]) | (uint32_t(data[5]) << 8) | (uint32_t(data[6]) << 16) | (uint32_t(data[7]) << 24);
    if (xmLen < 60 || 8u + xmLen > data.size()) throw std::runtime_error("truncated PT4X");
    Song song = loadXm(std::vector<uint8_t>(data.begin() + 8, data.begin() + 8 + xmLen));
    song.format = "PT4X";
    Rd r{data.data() + 8 + xmLen, data.data() + data.size(), true};
    const uint16_t nIns = r.u16();
    if (nIns > 256) return song;
    if (int(song.instruments.size()) < nIns) song.instruments.resize(nIns);
    for (uint16_t i = 0; i < nIns && r.ok; ++i) {
        Instrument::Plugin slot;
        PlugSlot tmp;
        int track = 0;
        readPlug(r, tmp, &track);
        slot.path = tmp.path;
        slot.name = tmp.name;
        slot.kind = tmp.kind;
        slot.outTrack = track;
        std::memcpy(slot.cid, tmp.cid, 16);
        slot.params = tmp.params;
        slot.chunk = tmp.chunk;
        song.instruments[i].plugin = std::move(slot);
    }
    // outTrack was stored as the spare u16 in older layout; re-read is already consumed.
    // The writer stores outTrack in that u16. Read it properly by adjusting readPlug for instruments.
    const uint16_t nCh = r.u16();
    if (nCh > 64) return song;
    song.ensureMixer();
    if (int(song.strips.size()) < nCh) song.strips.resize(nCh);
    for (uint16_t ch = 0; ch < nCh && r.ok; ++ch) {
        song.strips[ch].volume = r.f32();
        song.strips[ch].pan = r.f32();
        for (int s = 0; s < 4 && r.ok; ++s) readPlug(r, song.strips[ch].fx[s]);
    }
    const uint16_t nPat = r.u16();
    for (uint16_t p = 0; p < nPat && r.ok && p < song.patterns.size(); ++p) {
        const uint16_t chs = r.u16();
        auto& pat = song.patterns[p];
        pat.plugMask.assign(chs, 0);
        pat.plugAuto.assign(chs, {});
        for (uint16_t ch = 0; ch < chs && r.ok; ++ch) {
            pat.plugMask[ch] = r.u8();
            const uint16_t lanes = r.u16();
            if (lanes > 256) {
                r.ok = false;
                break;
            }
            pat.plugAuto[ch].resize(lanes);
            for (uint16_t L = 0; L < lanes && r.ok; ++L) {
                pat.plugAuto[ch][L].slot = r.u8();
                pat.plugAuto[ch][L].param = r.u16();
                const uint32_t n = r.u32();
                if (n > 4096) {
                    r.ok = false;
                    break;
                }
                pat.plugAuto[ch][L].curve.resize(n);
                r.take(n ? pat.plugAuto[ch][L].curve.data() : nullptr, n);
            }
        }
    }
    if (ver >= 2 && r.ok) {
        const uint16_t nFont = r.u16();
        for (uint16_t i = 0; i < nFont && r.ok; ++i) {
            const uint16_t idx = r.u16();
            Instrument::Font font;
            font.bank = r.u16();
            font.program = r.u16();
            font.preset = r.u16();
            font.path = r.str();
            font.name = r.str();
            if (idx < song.instruments.size()) song.instruments[idx].font = std::move(font);
        }
    }
    if (ver >= 3 && r.ok) {
        const uint16_t nRack = r.u16();
        for (uint16_t i = 0; i < nRack && r.ok; ++i) {
            PlugSlot slot;
            readPlug(r, slot);
            if (slot.on()) song.fxRack.push_back(std::move(slot));
        }
    }
    return song;
}

bool loadModule(const std::string& path, Song& out, std::string& error) {
    try {
        std::vector<uint8_t> data = readFile(path);
        Song song;
        if (data.size() >= 8 && std::memcmp(data.data(), "PT4X", 3) == 0 && data[3] >= 1 && data[3] <= 3) song = loadExtContainer(data);
        else if (data.size() >= 17 && std::memcmp(data.data(), "Extended Module: ", 17) == 0) song = loadXm(data);
        else if (data.size() >= 4 && std::memcmp(data.data(), "IMPM", 4) == 0) song = loadIt(data);
        else if (data.size() >= 48 && std::memcmp(data.data() + 44, "SCRM", 4) == 0) song = loadS3m(data);
        else song = loadMod(data);
        if (song.patterns.empty()) song.patterns.push_back(Pattern::make(64, song.channels));
        if (song.restart < 0 || song.restart >= song.length) song.restart = 0;
        song.ensureMixer();
        out = std::move(song);
        return true;
    } catch (const std::exception& ex) {
        error = ex.what();
        return false;
    }
}

namespace {

struct W {
    std::vector<uint8_t>& d;
    explicit W(std::vector<uint8_t>& out) : d(out) {}
    void bytes(const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        d.insert(d.end(), b, b + n);
    }
    void u8(uint8_t v) { d.push_back(v); }
    void u16(uint16_t v) {
        d.push_back(uint8_t(v));
        d.push_back(uint8_t(v >> 8));
    }
    void u32(uint32_t v) {
        u16(uint16_t(v));
        u16(uint16_t(v >> 16));
    }
    void pad(const std::string& s, int n) {
        for (int i = 0; i < n; ++i) d.push_back(i < int(s.size()) ? uint8_t(s[static_cast<size_t>(i)]) : 0);
    }
};

void xmEffect(const Cell& c, bool xmStyle, uint8_t& cmd, uint8_t& param) {
    cmd = 0;
    param = 0;
    if (c.fx == FX_NONE && !c.hasFx) return;
    if (xmStyle && c.hasFx) {
        cmd = c.show;
        param = c.showParam;
        return;
    }
    param = c.param;
    switch (c.fx) {
    case FX_ARP: cmd = 0x00; break;
    case FX_PORTA_UP: cmd = 0x01; break;
    case FX_PORTA_DN: cmd = 0x02; break;
    case FX_TONE: cmd = 0x03; break;
    case FX_VIB: cmd = 0x04; break;
    case FX_TONE_VOL: cmd = 0x05; break;
    case FX_VIB_VOL: cmd = 0x06; break;
    case FX_TREMOLO: cmd = 0x07; break;
    case FX_PAN: cmd = 0x08; param = uint8_t(std::min(255, int(c.param) * 255 / 64)); break;
    case FX_OFFSET: cmd = 0x09; break;
    case FX_VOLSLIDE: cmd = 0x0A; break;
    case FX_JUMP: cmd = 0x0B; break;
    case FX_VOL: cmd = 0x0C; break;
    case FX_BREAK: cmd = 0x0D; break;
    case FX_SPEED: cmd = 0x0F; break;
    case FX_TEMPO: if (c.param >= 0x20) cmd = 0x0F; else param = 0; break;   // IT T0x/T1x slides have no MOD/XM form
    case FX_FINE_UP: cmd = 0x0E; param = uint8_t(0x10 | (c.param & 0x0F)); break;
    case FX_FINE_DN: cmd = 0x0E; param = uint8_t(0x20 | (c.param & 0x0F)); break;
    case FX_FINE_VOL_UP: cmd = 0x0E; param = uint8_t(0xA0 | (c.param & 0x0F)); break;
    case FX_FINE_VOL_DN: cmd = 0x0E; param = uint8_t(0xB0 | (c.param & 0x0F)); break;
    case FX_NOTE_CUT: cmd = 0x0E; param = uint8_t(0xC0 | (c.param & 0x0F)); break;
    case FX_NOTE_DELAY: cmd = 0x0E; param = uint8_t(0xD0 | (c.param & 0x0F)); break;
    case FX_PAT_DELAY: cmd = 0x0E; param = uint8_t(0xE0 | (c.param & 0x0F)); break;
    case FX_LOOP: cmd = 0x0E; param = uint8_t(0x60 | (c.param & 0x0F)); break;
    case FX_RETRIG: cmd = 0x1B; break;
    case FX_GLOBAL_VOL: cmd = 0x10; break;
    case FX_GVOL_SLIDE: cmd = 0x11; break;
    case FX_KEYOFF: cmd = 0x14; break;
    case FX_TREMOR: cmd = 0x1D; break;
    default: cmd = 0; param = 0; break;
    }
}

bool writeFile(const std::string& path, const std::vector<uint8_t>& data) {
#if defined(_WIN32)
    int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    if (n <= 0) return false;
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, w.data(), n);
    FILE* f = _wfopen(w.c_str(), L"wb");
#else
    FILE* f = std::fopen(path.c_str(), "wb");
#endif
    if (!f) return false;
    const bool ok = std::fwrite(data.data(), 1, data.size(), f) == data.size();
    std::fclose(f);
    return ok;
}

} // namespace

bool saveModule(const std::string& path, const Song& song, std::string& error) {
    const bool xmStyle = song.format == "XM" || song.format == "MOD" || song.format == "PT4X" || song.format.empty();
    const int channels = std::clamp(song.channels, 1, 32);
    int npat = std::max(1, int(song.patterns.size()));
    for (int i = 0; i < song.length && i < 256; ++i)
        if (song.order[i] < 254) npat = std::max(npat, int(song.order[i]) + 1);
    npat = std::clamp(npat, 1, 256);

    struct OutIns {
        std::string name;
        const Instrument* src = nullptr;
        std::vector<int> samples;
    };
    std::vector<OutIns> outs;
    if (song.instruments.empty()) {
        OutIns o;
        o.name = song.name;
        for (int i = 0; i < int(song.samples.size()); ++i) o.samples.push_back(i);
        outs.push_back(std::move(o));
    } else {
        for (const Instrument& in : song.instruments) {
            OutIns o;
            o.name = in.name;
            o.src = &in;
            for (int n = 0; n < 96; ++n) {
                const int si = in.sampleForNote[n];
                if (si < 0 || si >= int(song.samples.size())) continue;
                if (std::find(o.samples.begin(), o.samples.end(), si) == o.samples.end()) o.samples.push_back(si);
            }
            outs.push_back(std::move(o));
        }
        for (int si = 0; si < int(song.samples.size()); ++si) {
            bool used = false;
            for (const OutIns& o : outs)
                if (std::find(o.samples.begin(), o.samples.end(), si) != o.samples.end()) used = true;
            if (used) continue;
            OutIns o;
            o.name = song.samples[static_cast<size_t>(si)].name;
            o.samples.push_back(si);
            outs.push_back(std::move(o));
        }
    }
    if (outs.empty()) outs.push_back({});
    if (outs.size() > 128) outs.resize(128);

    std::vector<uint8_t> file;
    W w(file);
    w.bytes("Extended Module: ", 17);
    w.pad(song.name, 20);
    w.u8(0x1A);
    w.pad("ProTracker 4.1", 20);
    w.u16(0x0104);
    w.u32(276);
    w.u16(uint16_t(std::clamp(song.length, 1, 256)));
    w.u16(uint16_t(std::clamp(song.restart, 0, 255)));
    w.u16(uint16_t(channels));
    w.u16(uint16_t(npat));
    w.u16(uint16_t(outs.size()));
    w.u16(song.linear ? 1 : 0);
    w.u16(uint16_t(std::clamp(song.speed, 1, 31)));
    w.u16(uint16_t(std::clamp(song.bpm, 32, 255)));
    for (int i = 0; i < 256; ++i) w.u8(song.order[i]);

    for (int pi = 0; pi < npat; ++pi) {
        const Pattern* pat = pi < int(song.patterns.size()) ? &song.patterns[static_cast<size_t>(pi)] : nullptr;
        const int rows = std::clamp(pat ? pat->rows : 64, 1, 256);
        std::vector<uint8_t> packed;
        for (int row = 0; row < rows; ++row) {
            for (int ch = 0; ch < channels; ++ch) {
                Cell empty;
                const int stride = std::max(1, song.channels);
                const Cell& c = (pat && ch < stride) ? pat->at(row, ch, stride) : empty;
                uint8_t note = 0;
                if (c.note == 254) note = 97;
                else if (c.note >= 1 && c.note <= 96) note = c.note;
                const uint8_t ins = c.instrument;
                const uint8_t vol = c.volume <= 64 ? uint8_t(0x10 + c.volume) : 0;
                uint8_t cmd = 0, param = 0;
                xmEffect(c, xmStyle, cmd, param);
                uint8_t flags = 0x80;
                if (note) flags |= 1;
                if (ins) flags |= 2;
                if (vol) flags |= 4;
                if (cmd || param) flags |= 0x18;
                packed.push_back(flags);
                if (flags & 1) packed.push_back(note);
                if (flags & 2) packed.push_back(ins);
                if (flags & 4) packed.push_back(vol);
                if (flags & 8) packed.push_back(cmd);
                if (flags & 16) packed.push_back(param);
            }
        }
        if (packed.size() > 65535) packed.resize(65535);
        w.u32(9);
        w.u8(0);
        w.u16(uint16_t(rows));
        w.u16(uint16_t(packed.size()));
        w.bytes(packed.data(), packed.size());
    }

    for (const OutIns& o : outs) {
        if (o.samples.empty()) {
            w.u32(29);
            w.pad(o.name, 22);
            w.u8(0);
            w.u16(0);
            continue;
        }
        w.u32(263);
        w.pad(o.name, 22);
        w.u8(0);
        w.u16(uint16_t(std::min(16, int(o.samples.size()))));
        w.u32(40);
        const int ns = std::min(16, int(o.samples.size()));
        for (int n = 0; n < 96; ++n) {
            int slot = 0;
            if (o.src) {
                const int si = o.src->sampleForNote[n];
                for (int k = 0; k < ns; ++k)
                    if (o.samples[static_cast<size_t>(k)] == si) slot = k;
            }
            w.u8(uint8_t(slot));
        }
        auto writeEnv = [&](const Envelope* e) {
            for (int i = 0; i < 12; ++i) {
                const bool on = e && i < int(e->pts.size());
                w.u16(uint16_t(on ? std::clamp(e->pts[static_cast<size_t>(i)].frame, 0, 65535) : 0));
                w.u16(uint16_t(on ? std::clamp(e->pts[static_cast<size_t>(i)].value, 0, 64) : 0));
            }
        };
        writeEnv(o.src ? &o.src->vol : nullptr);
        writeEnv(o.src ? &o.src->pan : nullptr);
        const int nv = o.src ? std::clamp(int(o.src->vol.pts.size()), 0, 12) : 0;
        const int np = o.src ? std::clamp(int(o.src->pan.pts.size()), 0, 12) : 0;
        w.u8(uint8_t(nv));
        w.u8(uint8_t(np));
        auto mark = [&](const Envelope* e) {
            if (!e) {
                w.u8(0);
                w.u8(0);
                w.u8(0);
                return;
            }
            w.u8(uint8_t(std::clamp(e->sustainPoint, 0, 11)));
            w.u8(uint8_t(std::clamp(e->loopStart, 0, 11)));
            w.u8(uint8_t(std::clamp(e->loopEnd, 0, 11)));
        };
        mark(o.src ? &o.src->vol : nullptr);
        mark(o.src ? &o.src->pan : nullptr);
        auto typeByte = [](const Envelope* e) {
            if (!e) return uint8_t(0);
            return uint8_t((e->on ? 1 : 0) | (e->sustain ? 2 : 0) | (e->loop ? 4 : 0));
        };
        w.u8(typeByte(o.src ? &o.src->vol : nullptr));
        w.u8(typeByte(o.src ? &o.src->pan : nullptr));
        w.u8(0);
        w.u8(uint8_t(o.src ? std::clamp(o.src->vibSweep, 0, 255) : 0));
        w.u8(uint8_t(o.src ? std::clamp(o.src->vibDepth, 0, 255) : 0));
        w.u8(uint8_t(o.src ? std::clamp(o.src->vibRate, 0, 255) : 0));
        w.u16(uint16_t(o.src ? std::clamp(o.src->fadeOut, 0, 65535) : 0));
        for (int i = 0; i < 22; ++i) w.u8(0);

        std::vector<std::vector<uint8_t>> blobs(static_cast<size_t>(ns));
        for (int si = 0; si < ns; ++si) {
            const Sample& sm = song.samples[static_cast<size_t>(o.samples[static_cast<size_t>(si)])];
            const int frames = int(sm.data.size());
            int acc = 0;
            blobs[static_cast<size_t>(si)].resize(static_cast<size_t>(frames) * 2);
            for (int i = 0; i < frames; ++i) {
                const int v = std::clamp(int(sm.data[static_cast<size_t>(i)] * 32767.0f), -32768, 32767);
                int d = v - acc;
                if (d > 32767) d -= 65536;
                if (d < -32768) d += 65536;
                acc = v;
                blobs[static_cast<size_t>(si)][static_cast<size_t>(i * 2)] = uint8_t(d & 0xFF);
                blobs[static_cast<size_t>(si)][static_cast<size_t>(i * 2 + 1)] = uint8_t((d >> 8) & 0xFF);
            }
            const uint32_t bytes = uint32_t(frames) * 2;
            int loopStart = std::clamp(sm.loopStart, 0, frames);
            int loopEnd = std::clamp(sm.loopEnd, loopStart, frames);
            int loopLen = sm.loop ? std::max(0, loopEnd - loopStart) : 0;
            uint8_t type = 0x10;
            if (sm.loop && loopLen > 0) type |= sm.pingpong ? 0x02 : 0x01;
            w.u32(bytes);
            w.u32(uint32_t(loopStart) * 2);
            w.u32(uint32_t(loopLen) * 2);
            w.u8(uint8_t(std::clamp(sm.volume, 0, 64)));
            w.u8(uint8_t(int8_t(std::clamp(sm.finetune, -128, 127))));
            w.u8(type);
            w.u8(uint8_t(std::clamp(sm.pan * 255 / 64, 0, 255)));
            w.u8(uint8_t(int8_t(std::clamp(sm.relNote, -96, 95))));
            w.u8(0);
            w.pad(sm.name.empty() ? o.name : sm.name, 22);
        }
        for (int si = 0; si < ns; ++si) w.bytes(blobs[static_cast<size_t>(si)].data(), blobs[static_cast<size_t>(si)].size());
    }

    if (!writeFile(path, file)) {
        error = "could not save";
        return false;
    }
    return true;
}

namespace {

struct Wr {
    std::vector<uint8_t>& d;
    explicit Wr(std::vector<uint8_t>& out) : d(out) {}
    void u8(uint8_t v) { d.push_back(v); }
    void u16(uint16_t v) {
        d.push_back(uint8_t(v));
        d.push_back(uint8_t(v >> 8));
    }
    void u32(uint32_t v) {
        u16(uint16_t(v));
        u16(uint16_t(v >> 16));
    }
    void f32(float v) {
        uint32_t u = 0;
        std::memcpy(&u, &v, 4);
        u32(u);
    }
    void str(const std::string& s) {
        const uint16_t n = uint16_t(std::min<size_t>(s.size(), 65000));
        u16(n);
        d.insert(d.end(), s.begin(), s.begin() + n);
    }
    void bytes(const void* p, size_t n) {
        if (!p || !n) return;
        const auto* b = static_cast<const uint8_t*>(p);
        d.insert(d.end(), b, b + n);
    }
    void plug(const PlugSlot& s, int track) {
        u8(s.kind);
        u8(s.patternOnly);
        u16(uint16_t(std::clamp(track, 0, 65535)));
        str(s.path);
        str(s.name);
        uint8_t cid[16] = {};
        std::memcpy(cid, s.cid, 16);
        bytes(cid, 16);
        u16(uint16_t(std::min<size_t>(s.params.size(), 4096)));
        for (size_t i = 0; i < std::min<size_t>(s.params.size(), 4096); ++i) f32(s.params[i]);
        u32(uint32_t(s.chunk.size()));
        bytes(s.chunk.data(), s.chunk.size());
    }
};

} // namespace

bool songWantsExt(const Song& song) {
    for (const Instrument& in : song.instruments)
        if (in.plugin.on() || in.font.on()) return true;
    for (const MixStrip& st : song.strips) {
        if (st.volume < 0.999f || st.volume > 1.001f || st.pan < 0.49f || st.pan > 0.51f) return true;
        for (const PlugSlot& s : st.fx)
            if (s.on() || s.patternOnly) return true;
    }
    if (!song.fxRack.empty()) return true;
    for (const Pattern& p : song.patterns) {
        for (uint8_t m : p.plugMask)
            if (m) return true;
        for (const auto& lanes : p.plugAuto)
            if (!lanes.empty()) return true;
    }
    return false;
}

bool saveProject(const std::string& path, const Song& song, std::string& error) {
    if (!songWantsExt(song)) return saveModule(path, song, error);
    const std::string tmp = path + ".xmbody";
    if (!saveModule(tmp, song, error)) return false;
    std::vector<uint8_t> xm;
    try {
        xm = readFile(tmp);
    } catch (const std::exception& ex) {
        error = ex.what();
        std::remove(tmp.c_str());
        return false;
    }
    std::remove(tmp.c_str());
    std::vector<uint8_t> file;
    Wr w(file);
    bool fonts = false;
    for (const Instrument& in : song.instruments)
        if (in.font.on()) fonts = true;
    const bool rack = !song.fxRack.empty();
    w.bytes("PT4X", 3);
    w.u8(rack ? 3 : (fonts ? 2 : 1));
    w.u32(uint32_t(xm.size()));
    w.bytes(xm.data(), xm.size());
    w.u16(uint16_t(std::min<size_t>(song.instruments.size(), 256)));
    for (size_t i = 0; i < song.instruments.size() && i < 256; ++i) {
        const auto& p = song.instruments[i].plugin;
        PlugSlot slot;
        slot.path = p.path;
        slot.name = p.name;
        slot.kind = p.kind;
        std::memcpy(slot.cid, p.cid, 16);
        slot.params = p.params;
        slot.chunk = p.chunk;
        w.plug(slot, p.outTrack);
    }
    const int chans = std::min(64, std::max(int(song.strips.size()), song.channels));
    w.u16(uint16_t(chans));
    for (int ch = 0; ch < chans; ++ch) {
        const MixStrip strip = ch < int(song.strips.size()) ? song.strips[static_cast<size_t>(ch)] : MixStrip{};
        w.f32(strip.volume);
        w.f32(strip.pan);
        for (int s = 0; s < 4; ++s) w.plug(strip.fx[s], 0);
    }
    w.u16(uint16_t(std::min<size_t>(song.patterns.size(), 256)));
    for (size_t pi = 0; pi < song.patterns.size() && pi < 256; ++pi) {
        const Pattern& p = song.patterns[pi];
        const int n = std::max(song.channels, std::max(int(p.plugMask.size()), int(p.plugAuto.size())));
        w.u16(uint16_t(std::min(n, 64)));
        for (int ch = 0; ch < std::min(n, 64); ++ch) {
            w.u8(ch < int(p.plugMask.size()) ? p.plugMask[static_cast<size_t>(ch)] : 0);
            const auto& lanes = ch < int(p.plugAuto.size()) ? p.plugAuto[static_cast<size_t>(ch)] : std::vector<PlugAuto>{};
            w.u16(uint16_t(std::min<size_t>(lanes.size(), 256)));
            for (size_t L = 0; L < lanes.size() && L < 256; ++L) {
                w.u8(lanes[L].slot);
                w.u16(lanes[L].param);
                w.u32(uint32_t(lanes[L].curve.size()));
                w.bytes(lanes[L].curve.data(), lanes[L].curve.size());
            }
        }
    }
    if (fonts || rack) {
        uint16_t nFont = 0;
        for (const Instrument& in : song.instruments)
            if (in.font.on()) ++nFont;
        w.u16(nFont);
        for (size_t i = 0; i < song.instruments.size(); ++i) {
            const auto& f = song.instruments[i].font;
            if (!f.on()) continue;
            w.u16(uint16_t(i));
            w.u16(uint16_t(std::clamp(f.bank, 0, 65535)));
            w.u16(uint16_t(std::clamp(f.program, 0, 65535)));
            w.u16(uint16_t(std::clamp(f.preset, 0, 65535)));
            w.str(f.path);
            w.str(f.name);
        }
    }
    if (rack) {
        w.u16(uint16_t(std::min<size_t>(song.fxRack.size(), 256)));
        for (size_t i = 0; i < song.fxRack.size() && i < 256; ++i) w.plug(song.fxRack[i], 0);
    }
    if (!writeFile(path, file)) {
        error = "could not save";
        return false;
    }
    return true;
}

} // namespace pt4x
