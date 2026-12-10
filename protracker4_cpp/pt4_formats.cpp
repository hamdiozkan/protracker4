// Multi-format support: MIDI (.mid), XM (.xm), ProTracker Extended (.xmod),
// and auto-baking of SF2 / Synth / VSTi instruments into 8-bit PCM for classic .mod / .xm export.
#include "pt4_formats.h"
#include "pt4_xsong.h"
#include "pt4_vst.h"
#include "pt4_dsp.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <vector>

namespace fs = std::filesystem;

namespace {

inline uint16_t rdLE16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
inline uint32_t rdLE32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
inline uint16_t rdBE16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
inline uint32_t rdBE32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

inline void wrLE16(std::vector<uint8_t>& b, uint16_t v) { b.push_back((uint8_t)(v & 0xFF)); b.push_back((uint8_t)(v >> 8)); }
inline void wrLE32(std::vector<uint8_t>& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back((uint8_t)((v >> (8 * i)) & 0xFF)); }
inline void wrBE16(std::vector<uint8_t>& b, uint16_t v) { b.push_back((uint8_t)(v >> 8)); b.push_back((uint8_t)(v & 0xFF)); }
inline void wrBE32(std::vector<uint8_t>& b, uint32_t v) { for (int i = 3; i >= 0; --i) b.push_back((uint8_t)((v >> (8 * i)) & 0xFF)); }
inline void wrStr(std::vector<uint8_t>& b, const std::string& s) {
    wrLE32(b, (uint32_t)s.size());
    b.insert(b.end(), s.begin(), s.end());
}
inline bool rdStr(const uint8_t* d, size_t sz, size_t& pos, std::string& out) {
    if (pos + 4 > sz) return false;
    uint32_t n = rdLE32(d + pos); pos += 4;
    if (pos + n > sz) return false;
    out.assign((const char*)(d + pos), n); pos += n;
    return true;
}

bool readFileBytes(const std::string& path, std::vector<uint8_t>& out) {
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

bool writeFileBytes(const std::string& path, const std::vector<uint8_t>& data) {
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = data.empty() || fwrite(data.data(), 1, data.size(), f) == data.size();
    fclose(f);
    return ok;
}

// Map a GM program (0..127) or drum flag to a built-in synth preset index as fallback when no General SF2 is set.
int gmToSynthPreset(int prog, bool drum) {
    int total = pt4_synth_count();
    if (total <= 0) return 0;
    const char* targetCat = "KEYS";
    if (drum) targetCat = "DRUMS";
    else if (prog <= 7) targetCat = "KEYS";
    else if (prog <= 15) targetCat = "BELL";
    else if (prog <= 23) targetCat = "KEYS";
    else if (prog <= 31) targetCat = "PLUCK";
    else if (prog <= 39) targetCat = "BASS";
    else if (prog <= 51) targetCat = "STRINGS";
    else if (prog <= 55) targetCat = "VOX";
    else if (prog <= 63) targetCat = "BRASS";
    else if (prog <= 79) targetCat = "LEAD";
    else if (prog <= 87) targetCat = "LEAD";
    else if (prog <= 95) targetCat = "PAD";
    else if (prog <= 103) targetCat = "FX";
    else if (prog <= 111) targetCat = "PLUCK";
    else targetCat = "DRUMS";
    std::vector<int> matches;
    for (int i = 0; i < total; ++i) if (std::strcmp(pt4_synth_category(i), targetCat) == 0) matches.push_back(i);
    if (matches.empty()) return prog % total;
    return matches[(size_t)(prog % (int)matches.size())];
}

// MIDI note (0..127) -> cell note: the cell scale is MIDI + 1 (C-1 = MIDI 48 = note 49), no folding
int midiToPt4Note(int midiNote) {
    return std::clamp(midiNote + 1, 1, PT4_NOTE_MAX);
}

// Extract bank & program from an sf2: spec if present
bool parseSf2Spec(const std::string& spec, std::string& file, int& bank, int& prog) {
    if (spec.compare(0, 4, "sf2:") != 0) return false;
    size_t b = spec.rfind('#');
    if (b == std::string::npos || b < 5) return false;
    size_t a = spec.rfind('#', b - 1);
    if (a == std::string::npos || a < 4) return false;
    file = spec.substr(4, a - 4);
    bank = std::atoi(spec.substr(a + 1, b - a - 1).c_str());
    prog = std::atoi(spec.substr(b + 1).c_str());
    return true;
}

void writeVLQ(std::vector<uint8_t>& out, uint32_t v) {
    uint8_t buf[5]; int n = 0;
    buf[n++] = (uint8_t)(v & 0x7F);
    while ((v >>= 7) != 0) buf[n++] = (uint8_t)((v & 0x7F) | 0x80);
    for (int i = n - 1; i >= 0; --i) out.push_back(buf[i]);
}

bool readVLQ(const uint8_t* d, size_t end, size_t& pos, uint32_t& val) {
    val = 0;
    for (int i = 0; i < 4 && pos < end; ++i) {
        uint8_t c = d[pos++];
        val = (val << 7) | (c & 0x7F);
        if (!(c & 0x80)) return true;
    }
    return false;
}

} // namespace

// =============================================================================================
// 1. Auto-bake SF2 / Synth / VSTi slots to 8-bit PCM for classic .MOD / .XM
// =============================================================================================
int pt4_bake_instruments_for_mod(PT4Tracker& tr, bool forceAll) {
    PT4Vst& v = PT4Vst::get();
    v.refreshAllStates();
    int baked = 0;
    // ProTracker C-2 (period 428) plays at 3546894.6 / 428 = 8287.14 Hz.
    // MIDI note 60 corresponds to C-2 (47 + 13 = 60). Rendering at 48 kHz and downsampling to 8287.14 Hz
    // ensures exact pitch on classic ProTracker / MOD players!
    const double srcRate = 48000.0;
    const double dstRate = 3546894.6 / 428.0; // 8287.1369 Hz
    const double step = srcRate / dstRate;

    for (int s = 1; s < PT4_MAX_SAMPLES; ++s) {
        std::string spec = v.instrument(s);
        if (spec.empty()) continue;
        PT4Sample& smp = tr.sampleAt(s);
        if (!forceAll && !smp.pcmData.empty() && smp.length > 2) continue;

        std::vector<float> mono;
        if (!v.renderSampleSlot(s, 60, 1.35f, mono, (unsigned)srcRate) || mono.empty()) continue;

        // Trim trailing silence
        size_t endSrc = mono.size();
        while (endSrc > 2400 && std::fabs(mono[endSrc - 1]) < 0.002f) --endSrc;
        size_t dstLen = (size_t)((double)endSrc / step);
        if (dstLen < 64) dstLen = std::min<size_t>(64, mono.size());
        if (dstLen > 65534) dstLen = 65534;
        dstLen &= ~1u; // even byte count for MOD 16-bit word length

        std::vector<float> resamp(dstLen, 0.f);
        float peak = 0.0001f;
        for (size_t i = 0; i < dstLen; ++i) {
            double sp = i * step;
            size_t i0 = (size_t)sp;
            if (i0 + 1 >= mono.size()) { resamp[i] = mono.back(); }
            else {
                float frac = (float)(sp - i0);
                // Simple 3-tap box average anti-aliasing around sp
                float s0 = mono[i0], s1 = mono[i0 + 1];
                float val = s0 + (s1 - s0) * frac;
                if (i0 > 0 && i0 + 2 < mono.size()) val = 0.25f * mono[i0 - 1] + 0.5f * val + 0.25f * mono[i0 + 2];
                resamp[i] = val;
            }
            peak = std::max(peak, std::fabs(resamp[i]));
        }
        float norm = (peak > 0.01f) ? (120.0f / peak) : 1.0f;
        smp.pcmData.resize(dstLen);
        for (size_t i = 0; i < dstLen; ++i) {
            int iv = (int)std::lrintf(resamp[i] * norm);
            smp.pcmData[i] = (int8_t)std::clamp(iv, -127, 127);
        }
        smp.length = (uint32_t)dstLen;
        smp.loopStart = 0;
        smp.loopLength = 2;
        smp.volume = 64;
        smp.finetune = 0;
        if (smp.name[0] == 0) {
            std::string nm = pt4_is_internal(spec) ? pt4_proc_name(spec) : fs::path(spec).stem().string();
            std::strncpy(smp.name, nm.substr(0, 22).c_str(), 22);
        }
        ++baked;
    }
    return baked;
}

// =============================================================================================
// 2. MIDI (.mid) Import & Export
// =============================================================================================
bool pt4_load_midi(const std::string& path, PT4Tracker& tr, const std::string& generalSf2, std::string& err) {
    std::vector<uint8_t> d;
    if (!readFileBytes(path, d) || d.size() < 14) { err = "CANNOT READ MIDI FILE"; return false; }
    if (std::memcmp(d.data(), "MThd", 4) != 0) { err = "NOT A MIDI FILE"; return false; }
    uint32_t hdrLen = rdBE32(d.data() + 4);
    if (hdrLen < 6 || 8 + hdrLen > d.size()) { err = "INVALID MIDI HEADER"; return false; }
    uint16_t nTracks = rdBE16(d.data() + 10);
    uint16_t division = rdBE16(d.data() + 12);
    if (division & 0x8000) division = 480; // SMPTE fallback
    if (division == 0) division = 480;

    struct MidiNoteEv {
        uint64_t tick;
        int midiCh;
        int note;
        int vel;
        int prog;
        bool drum;
    };
    std::vector<MidiNoteEv> events;
    int bpm = 125;
    bool gotTempo = false;
    std::string title = fs::path(path).stem().string();

    size_t pos = 8 + hdrLen;
    for (int t = 0; t < nTracks && pos + 8 <= d.size(); ++t) {
        if (std::memcmp(d.data() + pos, "MTrk", 4) != 0) {
            uint32_t skip = rdBE32(d.data() + pos + 4);
            pos += 8 + skip;
            continue;
        }
        uint32_t trkLen = rdBE32(d.data() + pos + 4);
        pos += 8;
        size_t end = std::min(d.size(), pos + trkLen);
        uint64_t curTick = 0;
        uint8_t running = 0;
        int chProg[16] = {};
        int chVol[16]; for (int i = 0; i < 16; ++i) chVol[i] = 127;

        while (pos < end) {
            uint32_t delta = 0;
            if (!readVLQ(d.data(), end, pos, delta)) break;
            curTick += delta;
            if (pos >= end) break;
            uint8_t st = d[pos];
            if (st & 0x80) { ++pos; if (st < 0xF0) running = st; }
            else { st = running; }

            if (st == 0xFF) { // Meta event
                if (pos >= end) break;
                uint8_t mtype = d[pos++];
                uint32_t mlen = 0;
                if (!readVLQ(d.data(), end, pos, mlen)) break;
                if (pos + mlen > end) break;
                if (mtype == 0x51 && mlen == 3 && !gotTempo) {
                    uint32_t usec = ((uint32_t)d[pos] << 16) | ((uint32_t)d[pos + 1] << 8) | d[pos + 2];
                    if (usec > 0) bpm = std::clamp((int)std::lround(60000000.0 / usec), 32, 255);
                    gotTempo = true;
                } else if (mtype == 0x03 && mlen > 0 && title == fs::path(path).stem().string()) {
                    title.assign((const char*)(d.data() + pos), std::min<size_t>(mlen, 20));
                }
                pos += mlen;
            } else if (st == 0xF0 || st == 0xF7) { // SysEx
                uint32_t slen = 0;
                if (!readVLQ(d.data(), end, pos, slen)) break;
                pos = std::min(end, pos + slen);
            } else {
                uint8_t cmd = st & 0xF0, ch = st & 0x0F;
                if (cmd == 0xC0 || cmd == 0xD0) {
                    if (pos >= end) break;
                    uint8_t d1 = d[pos++];
                    if (cmd == 0xC0) chProg[ch] = d1;
                } else {
                    if (pos + 2 > end) break;
                    uint8_t d1 = d[pos++], d2 = d[pos++];
                    if (cmd == 0x90 && d2 > 0) {
                        int effVel = std::max(1, (d2 * chVol[ch]) / 127);
                        events.push_back({ curTick, (int)ch, (int)d1, effVel, chProg[ch], ch == 9 });
                    } else if (cmd == 0xB0 && d1 == 7) {
                        chVol[ch] = d2;
                    }
                }
            }
        }
        pos = end;
    }

    if (events.empty()) { err = "MIDI HAS NO NOTES"; return false; }
    std::stable_sort(events.begin(), events.end(), [](const MidiNoteEv& a, const MidiNoteEv& b) { return a.tick < b.tick; });

    // 4 tracker rows per quarter note
    double ticksPerRow = (double)division / 4.0;
    if (ticksPerRow < 1.0) ticksPerRow = 1.0;

    // Assign sample slots (1..63) to each unique (bank, prog)
    std::map<std::pair<int, int>, int> instSlot;
    std::vector<std::pair<int, int>> slotList;
    for (const auto& e : events) {
        std::pair<int, int> key = { e.drum ? 128 : 0, e.prog };
        if (!instSlot.count(key) && (int)slotList.size() < 63) {
            int slot = (int)slotList.size() + 1;
            instSlot[key] = slot;
            slotList.push_back(key);
        }
    }

    // Group events by row to determine needed channel count (up to 32)
    struct RowNote { int row, note, slot, vel, midiCh; };
    std::vector<RowNote> rnotes;
    int maxRow = 0;
    std::map<int, int> rowCount;
    for (const auto& e : events) {
        int r = (int)std::llround((double)e.tick / ticksPerRow);
        if (r >= 64 * 128) continue; // cap 128 patterns
        maxRow = std::max(maxRow, r);
        std::pair<int, int> key = { e.drum ? 128 : 0, e.prog };
        int slot = instSlot.count(key) ? instSlot[key] : 1;
        rnotes.push_back({ r, midiToPt4Note(e.note), slot, e.vel, e.midiCh });
        rowCount[r]++;
    }
    int maxPoly = 4;
    for (const auto& kv : rowCount) maxPoly = std::max(maxPoly, kv.second);
    int numCh = std::clamp(maxPoly, 4, 32);
    // Round up to clean tracker channel counts (4, 8, 12, 16, 24, 32)
    if (numCh <= 4) numCh = 4;
    else if (numCh <= 8) numCh = 8;
    else if (numCh <= 12) numCh = 12;
    else if (numCh <= 16) numCh = 16;
    else if (numCh <= 24) numCh = 24;
    else numCh = 32;

    int numPats = std::clamp(maxRow / 64 + 1, 1, 128);
    tr.newSong(numCh);
    tr.setSongName(title.substr(0, 20));
    tr.setTempo(bpm);
    tr.setSpeed(6);
    tr.setSongLength(numPats);
    for (int p = 0; p < numPats; ++p) {
        tr.ensurePattern(p);
        tr.setOrderPattern(p, (uint8_t)p);
    }

    // Place notes into channels (prefer keeping same MIDI channel on same tracker channel when free)
    std::vector<int> chLastRow(numCh, -1);
    std::vector<int> chPrefMidi(numCh, -1);
    for (const auto& rn : rnotes) {
        int pat = rn.row / 64, row = rn.row % 64;
        int chosen = -1;
        for (int c = 0; c < numCh; ++c) {
            if (chPrefMidi[c] == rn.midiCh && chLastRow[c] != rn.row) { chosen = c; break; }
        }
        if (chosen < 0) {
            for (int c = 0; c < numCh; ++c) {
                if (chPrefMidi[c] < 0 && chLastRow[c] != rn.row) { chosen = c; chPrefMidi[c] = rn.midiCh; break; }
            }
        }
        if (chosen < 0) {
            for (int c = 0; c < numCh; ++c) {
                if (chLastRow[c] != rn.row) { chosen = c; break; }
            }
        }
        if (chosen < 0) continue;
        chLastRow[chosen] = rn.row;
        PT4Cell& cell = tr.getCell(pat, row, chosen);
        cell.note = (uint8_t)rn.note;
        cell.sample = (uint8_t)rn.slot;
        int vol64 = std::clamp((rn.vel * 64 + 63) / 127, 1, 64);
        if (vol64 < 64) { cell.effect = 0x0C; cell.param = (uint8_t)vol64; }
    }

    // Assign SF2 presets (from General SF2 if configured) or built-in synth presets
    PT4Vst& v = PT4Vst::get();
    v.clearAll();
    std::vector<PT4Sf2Preset> sf2List;
    bool useSf2 = !generalSf2.empty() && pt4_sf2_list(generalSf2, sf2List) && !sf2List.empty();

    for (size_t i = 0; i < slotList.size(); ++i) {
        int slot = (int)i + 1;
        int bank = slotList[i].first, prog = slotList[i].second;
        PT4Sample& smp = tr.sampleAt(slot);
        smp.volume = 64;
        if (useSf2) {
            // Find matching bank/prog, or same prog in bank 0, or first preset
            int useBank = sf2List[0].bank, useProg = sf2List[0].preset;
            std::string pname = sf2List[0].name;
            bool exact = false, sameP = false;
            for (const auto& pr : sf2List) {
                if (pr.bank == bank && pr.preset == prog) { useBank = pr.bank; useProg = pr.preset; pname = pr.name; exact = true; break; }
                if (!sameP && pr.preset == prog) { useBank = pr.bank; useProg = pr.preset; pname = pr.name; sameP = true; }
            }
            (void)exact;
            std::string spec = "sf2:" + generalSf2 + "#" + std::to_string(useBank) + "#" + std::to_string(useProg);
            v.setInstrument(slot, spec);
            std::memset(smp.name, 0, sizeof(smp.name));
            std::strncpy(smp.name, ("SF2:" + pname).substr(0, 22).c_str(), 22);
        } else {
            int pid = gmToSynthPreset(prog, bank == 128);
            std::string spec = "synth:" + std::to_string(pid);
            v.setInstrument(slot, spec);
            std::memset(smp.name, 0, sizeof(smp.name));
            std::strncpy(smp.name, ("SYN:" + std::string(pt4_synth_name(pid))).substr(0, 22).c_str(), 22);
        }
    }

    tr.rebuildLibpt4Song(false);
    v.prepare(tr);
    return true;
}

bool pt4_save_midi(const std::string& path, const PT4Tracker& tr, std::string& err) {
    const int numCh = std::clamp(tr.getNumChannels(), 1, 32);
    const int songLen = std::max(1, tr.getSongLength());
    const uint16_t ppq = 480;
    const uint32_t ticksPerRow = ppq / 4; // 120 ticks per row
    const PT4Vst& v = PT4Vst::get();

    std::vector<std::vector<uint8_t>> tracks;
    // Track 0: tempo & song title
    {
        std::vector<uint8_t> t;
        std::string nm = tr.getSongName().empty() ? "ProTracker Song" : tr.getSongName();
        writeVLQ(t, 0); t.push_back(0xFF); t.push_back(0x03); writeVLQ(t, (uint32_t)nm.size());
        t.insert(t.end(), nm.begin(), nm.end());
        uint32_t usec = (uint32_t)std::lround(60000000.0 / std::max(32, tr.getTempo()));
        writeVLQ(t, 0); t.push_back(0xFF); t.push_back(0x51); t.push_back(3);
        t.push_back((uint8_t)((usec >> 16) & 0xFF)); t.push_back((uint8_t)((usec >> 8) & 0xFF)); t.push_back((uint8_t)(usec & 0xFF));
        writeVLQ(t, 0); t.push_back(0xFF); t.push_back(0x2F); t.push_back(0);
        tracks.push_back(std::move(t));
    }

    for (int ch = 0; ch < numCh; ++ch) {
        std::vector<uint8_t> t;
        int mch = (ch < 9) ? ch : ((ch + 1) % 16); // avoid channel 9 unless drum
        uint32_t lastTick = 0;
        int activeNote = -1;
        int lastProg = -1;
        bool hasNotes = false;

        for (int ord = 0; ord < songLen; ++ord) {
            int pat = tr.getOrder(ord);
            for (int r = 0; r < PT4_PATTERN_ROWS; ++r) {
                uint32_t curTick = (uint32_t)((ord * PT4_PATTERN_ROWS + r) * ticksPerRow);
                const PT4Cell& cell = tr.getCell(pat, r, ch);
                if (cell.note > 0 && cell.note <= PT4_NOTE_MAX) {
                    hasNotes = true;
                    // Program change if SF2 assigned
                    int useCh = mch;
                    if (cell.sample > 0) {
                        std::string f; int bk = 0, pr = 0;
                        if (parseSf2Spec(v.instrument(cell.sample), f, bk, pr)) {
                            if (bk == 128) useCh = 9;
                            if (pr != lastProg) {
                                writeVLQ(t, curTick - lastTick); lastTick = curTick;
                                t.push_back((uint8_t)(0xC0 | useCh)); t.push_back((uint8_t)(pr & 0x7F));
                                lastProg = pr;
                            }
                        }
                    }
                    if (activeNote >= 0) {
                        writeVLQ(t, curTick - lastTick); lastTick = curTick;
                        t.push_back((uint8_t)(0x80 | useCh)); t.push_back((uint8_t)activeNote); t.push_back(0);
                    }
                    int note = std::clamp(cell.note - 1, 0, 127);
                    int vel = 100;
                    if (cell.effect == 0x0C) vel = std::clamp(cell.param * 127 / 64, 1, 127);
                    else if (cell.sample > 0) vel = std::clamp((int)tr.getSample(cell.sample).volume * 127 / 64, 1, 127);
                    writeVLQ(t, curTick - lastTick); lastTick = curTick;
                    t.push_back((uint8_t)(0x90 | useCh)); t.push_back((uint8_t)note); t.push_back((uint8_t)vel);
                    activeNote = note;
                } else if (cell.effect == 0x0C && cell.param == 0 && activeNote >= 0) {
                    writeVLQ(t, curTick - lastTick); lastTick = curTick;
                    t.push_back((uint8_t)(0x80 | mch)); t.push_back((uint8_t)activeNote); t.push_back(0);
                    activeNote = -1;
                }
            }
        }
        if (activeNote >= 0) {
            uint32_t endTick = (uint32_t)(songLen * PT4_PATTERN_ROWS * ticksPerRow);
            writeVLQ(t, endTick > lastTick ? endTick - lastTick : 0);
            t.push_back((uint8_t)(0x80 | mch)); t.push_back((uint8_t)activeNote); t.push_back(0);
        }
        writeVLQ(t, 0); t.push_back(0xFF); t.push_back(0x2F); t.push_back(0);
        if (hasNotes) tracks.push_back(std::move(t));
    }

    std::vector<uint8_t> out;
    out.insert(out.end(), "MThd", "MThd" + 4);
    wrBE32(out, 6);
    wrBE16(out, 1); // Type 1
    wrBE16(out, (uint16_t)tracks.size());
    wrBE16(out, ppq);
    for (const auto& t : tracks) {
        out.insert(out.end(), "MTrk", "MTrk" + 4);
        wrBE32(out, (uint32_t)t.size());
        out.insert(out.end(), t.begin(), t.end());
    }
    if (!writeFileBytes(path, out)) { err = "CANNOT WRITE MIDI FILE"; return false; }
    return true;
}

// =============================================================================================
// 3. XM (.xm) Import & Export
// =============================================================================================
bool pt4_load_xm(const std::string& path, PT4Tracker& tr, std::string& err) {
    auto extSong = std::make_shared<pt4x::Song>();
    if (!pt4x::loadModule(path, *extSong, err)) return false;
    tr.setExtSong(std::move(extSong));
    return true;
    std::vector<uint8_t> d;
    if (!readFileBytes(path, d) || d.size() < 80) { err = "CANNOT READ XM FILE"; return false; }
    if (std::memcmp(d.data(), "Extended Module: ", 17) != 0) { err = "NOT AN XM FILE"; return false; }

    char nameBuf[21] = {};
    std::memcpy(nameBuf, d.data() + 17, 20);
    uint32_t hdrSize = rdLE32(d.data() + 60);
    if (hdrSize < 20 || (size_t)60 + hdrSize > d.size()) { err = "INVALID XM HEADER"; return false; }

    int songLen  = std::clamp((int)rdLE16(d.data() + 64), 1, 256);
    int restart  = (int)rdLE16(d.data() + 66);
    int numCh    = std::clamp((int)rdLE16(d.data() + 68), 1, 32);
    int numPats  = std::clamp((int)rdLE16(d.data() + 70), 0, 256);
    int numInsts = std::clamp((int)rdLE16(d.data() + 72), 0, 128);
    int defSpeed = std::clamp((int)rdLE16(d.data() + 76), 1, 31);
    int defTempo = std::clamp((int)rdLE16(d.data() + 78), 32, 255);

    std::vector<uint8_t> rawOrders(songLen, 0);
    for (int i = 0; i < songLen && 80 + i < (int)d.size(); ++i) rawOrders[i] = d[80 + i];

    // ---- 1. Parse all raw XM patterns (variable rows 1..256) ----
    struct XmCell { uint8_t note = 0, inst = 0, vol = 0, fx = 0, prm = 0; };
    struct XmPat { int rows = 64; std::vector<XmCell> cells; };
    std::vector<XmPat> rawPats(std::max(1, numPats));

    size_t pos = (size_t)60 + hdrSize;
    for (int p = 0; p < numPats && pos + 9 <= d.size(); ++p) {
        uint32_t phLen    = rdLE32(d.data() + pos);
        uint16_t rows     = rdLE16(d.data() + pos + 5);
        uint16_t packedSz = rdLE16(d.data() + pos + 7);
        if (phLen < 9) phLen = 9;
        pos = std::min(d.size(), pos + phLen);
        size_t end = std::min(d.size(), pos + packedSz);
        int rCount = std::clamp((int)rows, 1, 256);
        rawPats[p].rows = rCount;
        rawPats[p].cells.assign((size_t)rCount * numCh, XmCell{});
        if (packedSz > 0) {
            for (int r = 0; r < rCount && pos < end; ++r) {
                for (int c = 0; c < numCh && pos < end; ++c) {
                    XmCell cell;
                    uint8_t b = d[pos++];
                    if (b & 0x80) {
                        if ((b & 1)  && pos < end) cell.note = d[pos++];
                        if ((b & 2)  && pos < end) cell.inst = d[pos++];
                        if ((b & 4)  && pos < end) cell.vol  = d[pos++];
                        if ((b & 8)  && pos < end) cell.fx   = d[pos++];
                        if ((b & 16) && pos < end) cell.prm  = d[pos++];
                    } else {
                        cell.note = b;
                        if (pos < end) cell.inst = d[pos++];
                        if (pos < end) cell.vol  = d[pos++];
                        if (pos < end) cell.fx   = d[pos++];
                        if (pos < end) cell.prm  = d[pos++];
                    }
                    rawPats[p].cells[(size_t)r * numCh + c] = cell;
                }
            }
        }
        pos = end;
    }

    // ---- 2. Parse all raw XM instruments & samples (8-bit, 16-bit, ADPCM4, ping-pong, keymap) ----
    struct XmSmp {
        std::vector<int8_t> pcm;
        uint32_t loopStart = 0, loopLen = 0;
        uint8_t vol = 64, pan = 128, loopType = 0;
        int8_t fine = 0, relNote = 0;
        char name[23] = {};
    };
    struct XmInst {
        char name[23] = {};
        uint8_t keymap[96] = {};
        std::vector<XmSmp> smps;
        PT4Env env;
        bool hasEnv = false;
    };
    std::vector<XmInst> rawInsts(numInsts + 1);

    for (int ins = 1; ins <= numInsts && pos + 4 <= d.size(); ++ins) {
        uint32_t ihSize = rdLE32(d.data() + pos);
        if (ihSize < 4 || pos + ihSize > d.size()) break;
        XmInst& xi = rawInsts[ins];
        if (ihSize >= 26) std::memcpy(xi.name, d.data() + pos + 4, 22);
        uint16_t nSmps = (ihSize >= 29) ? rdLE16(d.data() + pos + 27) : 0;
        uint32_t shSize = (nSmps > 0 && ihSize >= 33) ? rdLE32(d.data() + pos + 29) : 40;
        if (shSize < 40) shSize = 40;
        if (nSmps > 0 && ihSize >= 33 + 96) {
            std::memcpy(xi.keymap, d.data() + pos + 33, 96);
        }
        if (nSmps > 0 && ihSize >= 241) {
            const uint8_t* b = d.data() + pos;
            int nvol = b[225];
            uint8_t vtype = b[233];
            if (nvol > 12) nvol = 12;
            if ((vtype & 1) && nvol >= 1) {
                xi.hasEnv = true;
                xi.env.flags = (uint8_t)(1 | ((vtype & 2) ? 2 : 0) | ((vtype & 4) ? 4 : 0));
                xi.env.npts = (uint8_t)nvol;
                xi.env.sus = b[227];
                xi.env.lpb = b[228];
                xi.env.lpe = b[229];
                xi.env.fade = rdLE16(b + 239);
                for (int k = 0; k < nvol; ++k) {
                    xi.env.tick[k] = rdLE16(b + 129 + k * 4);
                    xi.env.value[k] = (uint8_t)std::min(64, (int)rdLE16(b + 131 + k * 4));
                }
            }
        }
        pos += ihSize;
        if (nSmps == 0) continue;

        struct RawSmpHdr {
            uint32_t len, lStart, lLen;
            uint8_t vol, type, pan, reserved;
            int8_t fine, relNote;
            char name[23];
        };
        std::vector<RawSmpHdr> hdrs;
        hdrs.reserve(nSmps);
        for (int s = 0; s < nSmps && pos + shSize <= d.size(); ++s) {
            RawSmpHdr h = {};
            h.len      = rdLE32(d.data() + pos + 0);
            h.lStart   = rdLE32(d.data() + pos + 4);
            h.lLen     = rdLE32(d.data() + pos + 8);
            h.vol      = std::min<uint8_t>(64, d[pos + 12]);
            h.fine     = (int8_t)d[pos + 13];
            h.type     = d[pos + 14];
            h.pan      = d[pos + 15];
            h.relNote  = (int8_t)d[pos + 16];
            h.reserved = d[pos + 17];
            std::memcpy(h.name, d.data() + pos + 18, 22);
            hdrs.push_back(h);
            pos += shSize;
        }

        xi.smps.resize(hdrs.size());
        for (size_t s = 0; s < hdrs.size() && pos <= d.size(); ++s) {
            const RawSmpHdr& h = hdrs[s];
            XmSmp& xs = xi.smps[s];
            xs.vol      = h.vol;
            xs.pan      = h.pan;
            xs.fine     = h.fine;
            xs.relNote  = h.relNote;
            xs.loopType = h.type & 3;
            std::memcpy(xs.name, h.name, 22);

            bool isAdpcm = (h.reserved == 0xAD);
            bool is16    = ((h.type & 0x10) != 0) && !isAdpcm;

            if (isAdpcm) {
                // ModPlug/OpenMPT ADPCM4: 16-byte signed delta table + (len+1)/2 nibble bytes
                size_t dataBytes = 16 + ((size_t)h.len + 1) / 2;
                size_t avail = std::min(dataBytes, d.size() - pos);
                if (avail >= 16 && h.len > 0) {
                    const int8_t* tbl = reinterpret_cast<const int8_t*>(d.data() + pos);
                    xs.pcm.resize(h.len);
                    int8_t acc = 0;
                    size_t nibBytes = avail - 16;
                    for (uint32_t i = 0; i < h.len; ++i) {
                        size_t bi = i >> 1;
                        uint8_t nib = (bi < nibBytes) ? ((i & 1) ? (d[pos + 16 + bi] >> 4) : (d[pos + 16 + bi] & 0x0F)) : 0;
                        acc = (int8_t)(acc + tbl[nib & 15]);
                        xs.pcm[i] = acc;
                    }
                    xs.loopStart = h.lStart;
                    xs.loopLen   = h.lLen;
                }
                pos += avail;
            } else if (is16) {
                size_t avail = std::min<size_t>(h.len, d.size() - pos);
                size_t n16 = avail / 2;
                xs.pcm.resize(n16);
                int16_t acc = 0;
                for (size_t i = 0; i < n16; ++i) {
                    acc = (int16_t)(acc + (int16_t)rdLE16(d.data() + pos + i * 2));
                    int v8 = ((int)acc + 128) >> 8;
                    xs.pcm[i] = (int8_t)std::clamp(v8, -128, 127);
                }
                xs.loopStart = h.lStart / 2;
                xs.loopLen   = h.lLen / 2;
                pos += avail;
            } else {
                size_t avail = std::min<size_t>(h.len, d.size() - pos);
                xs.pcm.resize(avail);
                int8_t acc = 0;
                for (size_t i = 0; i < avail; ++i) {
                    acc = (int8_t)(acc + (int8_t)d[pos + i]);
                    xs.pcm[i] = acc;
                }
                xs.loopStart = h.lStart;
                xs.loopLen   = h.lLen;
                pos += avail;
            }

            // Validate loop bounds & unroll ping-pong loops into forward loops
            if (xs.loopType == 0 || xs.loopLen < 2 || xs.loopStart >= xs.pcm.size()) {
                xs.loopType = 0;
                xs.loopStart = 0;
                xs.loopLen = 0;
            } else {
                if (xs.loopStart + xs.loopLen > xs.pcm.size())
                    xs.loopLen = (uint32_t)xs.pcm.size() - xs.loopStart;
                if (xs.loopType == 2 && xs.loopLen >= 2) {
                    // Ping-pong: append reversed loop body right after loopEnd
                    uint32_t lEnd = xs.loopStart + xs.loopLen;
                    std::vector<int8_t> unrolled;
                    unrolled.reserve(lEnd + xs.loopLen);
                    unrolled.insert(unrolled.end(), xs.pcm.begin(), xs.pcm.begin() + lEnd);
                    for (uint32_t i = 0; i < xs.loopLen; ++i)
                        unrolled.push_back(xs.pcm[lEnd - 1 - i]);
                    xs.pcm = std::move(unrolled);
                    xs.loopLen *= 2;
                    xs.loopType = 1;
                }
            }
        }
    }

    // ---- 3. Which (xmInst, sub-sample) pairs are played (via keymap[96]) ----
    // The cell note scale has 120 notes: XM note k becomes the cell note k + 12 (+ the sample's own shift),
    // so the 8 XM octaves keep their exact pitch and every sample needs only ONE slot.
    using PairKey = std::pair<int, int>;
    std::map<PairKey, int> usageMap;   // (ins,sub) -> count
    auto subFor = [&](int ins, int note) -> int {  // keymap with fallback to first non-empty sub-sample
        const XmInst& xi = rawInsts[ins];
        int sub = (note >= 1 && note <= 96) ? xi.keymap[note - 1] : xi.keymap[48];
        if (sub >= (int)xi.smps.size() || xi.smps[sub].pcm.empty()) {
            sub = -1;
            for (size_t s = 0; s < xi.smps.size(); ++s)
                if (!xi.smps[s].pcm.empty()) { sub = (int)s; break; }
        }
        return sub;
    };

    for (const auto& pat : rawPats) {
        std::vector<int> chInst(numCh, 0);
        for (int r = 0; r < pat.rows; ++r) {
            for (int c = 0; c < numCh; ++c) {
                const XmCell& cell = pat.cells[(size_t)r * numCh + c];
                if (cell.inst >= 1 && cell.inst <= numInsts) chInst[c] = cell.inst;
                if (cell.note >= 1 && cell.note <= 96 && chInst[c] >= 1) {
                    int ins = chInst[c];
                    if (rawInsts[ins].smps.empty()) continue;
                    int sub = subFor(ins, cell.note);
                    if (sub < 0) continue;
                    usageMap[{ins, sub}]++;
                }
            }
        }
    }

    const size_t kMaxPcm = 131070;
    struct Voice { int ins = 0, sub = 0, usage = 0, slot = 0; };
    std::vector<Voice> chosen;
    {
        // Keep the simple "XM instrument n = sample slot n" numbering when possible
        bool simple = true;
        std::vector<int> subsPerInst(numInsts + 1, 0);
        for (const auto& kv : usageMap) {
            subsPerInst[kv.first.first]++;
            if (kv.first.first >= PT4_MAX_SAMPLES || subsPerInst[kv.first.first] > 1) simple = false;
        }
        if (simple) {
            std::vector<bool> has(numInsts + 1, false);
            for (const auto& kv : usageMap) {
                Voice v; v.ins = kv.first.first; v.sub = kv.first.second; v.usage = kv.second; v.slot = v.ins;
                chosen.push_back(v); has[v.ins] = true;
            }
            for (int ins = 1; ins <= std::min(PT4_MAX_SAMPLES - 1, numInsts); ++ins) {   // unused instruments are still imported
                if (has[ins] || rawInsts[ins].smps.empty()) continue;
                int sub = subFor(ins, 49);
                if (sub < 0) continue;
                Voice v; v.ins = ins; v.sub = sub; v.slot = ins;
                chosen.push_back(v);
            }
        } else {
            std::vector<Voice> all;
            for (const auto& kv : usageMap) { Voice v; v.ins = kv.first.first; v.sub = kv.first.second; v.usage = kv.second; all.push_back(v); }
            std::stable_sort(all.begin(), all.end(), [](const Voice& a, const Voice& b) { return a.usage > b.usage; });
            if ((int)all.size() > PT4_MAX_SAMPLES - 1) all.resize(PT4_MAX_SAMPLES - 1);
            std::sort(all.begin(), all.end(), [](const Voice& a, const Voice& b) {
                if (a.ins != b.ins) return a.ins < b.ins;
                return a.sub < b.sub;
            });
            chosen = all;
            for (size_t k = 0; k < chosen.size(); ++k) chosen[k].slot = (int)k + 1;
        }
    }

    // Helper: resolve (xmInst, xmNote) -> sample slot 1..63
    auto resolveSlot = [&](int ins, int xmNote) -> int {
        if (ins < 1 || ins > numInsts) return 0;
        const XmInst& xi = rawInsts[ins];
        if (xi.smps.empty()) return 0;
        int sub = subFor(ins, xmNote);
        if (sub < 0) return 0;
        int anySlot = 0;
        for (const Voice& b : chosen) {
            if (b.ins != ins) continue;
            if (!anySlot) anySlot = b.slot;
            if (b.sub == sub) return b.slot;
        }
        return anySlot;
    };

    // ---- 4. Build the song & fit the samples ----
    tr.newSong(numCh);
    tr.beginModern(64, 0, 0);
    tr.setSongName(nameBuf);
    tr.setSpeed(defSpeed);
    tr.setTempo(defTempo);
    PT4Vst::get().clearAll();

    int slotNoteShift[PT4_MAX_SAMPLES] = {};
    uint8_t slotPan[PT4_MAX_SAMPLES];
    std::fill(std::begin(slotPan), std::end(slotPan), (uint8_t)128);

    // ratio > 1: down-sample (area average, no aliasing); ratio < 1: up-sample (cubic interpolation)
    auto resamplePcm = [&](const std::vector<int8_t>& src, double ratio, uint32_t& lStart, uint32_t& lLen) -> std::vector<int8_t> {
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
    };

    for (const Voice& b : chosen) {
        int slot = b.slot;
        if (slot < 1 || slot >= PT4_MAX_SAMPLES) continue;
        const XmInst& xi = rawInsts[b.ins];
        if (b.sub < 0 || b.sub >= (int)xi.smps.size()) continue;
        const XmSmp& xs = xi.smps[(size_t)b.sub];
        if (xs.pcm.empty()) continue;

        std::vector<int8_t> pcm = xs.pcm;
        uint32_t lStart = xs.loopStart;
        uint32_t lLen   = (xs.loopType != 0 && xs.loopLen >= 2) ? xs.loopLen : 0;

        // Pitch of the sample in semitones against the cell note k + 12: relative note, XM finetune
        // (1/128 semitone) and XM C-4 = 8363 Hz against the Amiga C-2 = 8287 Hz (+0.158 semitone).
        double semis = (double)xs.relNote + (double)xs.fine / 128.0 + 0.158;
        if (pcm.size() > kMaxPcm) {   // longer than a sample can be: shrink and compensate the pitch
            double lenRatio = (double)pcm.size() / (double)kMaxPcm;
            pcm = resamplePcm(pcm, lenRatio, lStart, lLen);
            semis -= 12.0 * std::log2(lenRatio);
        }
        if (pcm.size() & 1) pcm.push_back(0);
        if (pcm.size() > kMaxPcm) pcm.resize(kMaxPcm);

        int shift = (int)std::lround(semis);                                  // whole semitones: note shift
        int ft = std::clamp((int)std::lround((semis - shift) * 8.0), -8, 7);   // rest: finetune (1/8 semitone)

        PT4Sample& dst = tr.sampleAt(slot);
        std::memset(dst.name, 0, sizeof(dst.name));
        std::strncpy(dst.name, xs.name[0] ? xs.name : xi.name, 22);
        dst.volume     = std::min<uint8_t>(64, xs.vol);
        dst.finetune   = (int8_t)ft;
        dst.pcmData    = std::move(pcm);
        dst.length     = (uint32_t)dst.pcmData.size();
        dst.loopStart  = (lLen >= 2) ? (lStart & ~1u) : 0;
        dst.loopLength = (lLen >= 2) ? std::max<uint32_t>(2, lLen & ~1u) : 2;
        if (dst.loopStart + dst.loopLength > dst.length) {
            if (dst.length >= 2 && dst.loopStart < dst.length)
                dst.loopLength = std::max<uint32_t>(2, (dst.length - dst.loopStart) & ~1u);
            else { dst.loopStart = 0; dst.loopLength = 2; }
        }
        slotNoteShift[slot] = shift;
        slotPan[slot]       = xs.pan;
        if (xi.hasEnv) {
            PT4Env ev = xi.env;
            ev.slot = (uint8_t)slot;
            tr.addEnvelope(ev);
        }
    }

    // ---- 5. Expand patterns (>64 rows split into chunks) & build order map ----
    struct PatSlice { int xmPat, startRow, rowCount; };
    std::vector<PatSlice> slices;
    std::vector<int> xmPatFirstPt(rawPats.size(), 0);
    std::vector<int> xmPatChunkCount(rawPats.size(), 1);
    for (size_t p = 0; p < rawPats.size(); ++p) {
        xmPatFirstPt[p] = (int)slices.size();
        int rows = rawPats[p].rows;
        int chunks = std::max(1, (rows + PT4_PATTERN_ROWS - 1) / PT4_PATTERN_ROWS);
        xmPatChunkCount[p] = chunks;
        for (int k = 0; k < chunks && (int)slices.size() < PT4_MAX_PATTERNS; ++k) {
            int st = k * PT4_PATTERN_ROWS;
            int cnt = std::min(PT4_PATTERN_ROWS, rows - st);
            slices.push_back({(int)p, st, cnt});
        }
    }

    std::vector<uint8_t> newOrders;
    std::vector<int> xmOrderToNew(songLen, 0);
    for (int i = 0; i < songLen && (int)newOrders.size() < 128; ++i) {
        xmOrderToNew[i] = (int)newOrders.size();
        int xp = (rawOrders[i] < rawPats.size()) ? (int)rawOrders[i] : 0;
        int basePt = xmPatFirstPt[xp];
        int chunks = xmPatChunkCount[xp];
        for (int k = 0; k < chunks && (int)newOrders.size() < 128; ++k)
            newOrders.push_back((uint8_t)std::min(basePt + k, (int)slices.size() - 1));
    }
    if (newOrders.empty()) newOrders.push_back(0);

    tr.setSongLength((int)newOrders.size());
    tr.setRestartPos((restart < songLen) ? xmOrderToNew[restart] : 0);
    for (size_t i = 0; i < newOrders.size(); ++i) {
        tr.ensurePattern(newOrders[i]);
        tr.setOrderPattern((int)i, newOrders[i]);
    }

    // ---- 6. Convert patterns with full XM Effect Memory, Volume Column & Extended FX ----
    struct ChMem {
        int lastXmInst = 0;
        int lastSlot = 0;
        uint8_t portaUp = 0, portaDn = 0, tonePorta = 0, vib = 0;
        uint8_t volSlide = 0, finePortaUp = 0, finePortaDn = 0;
        uint8_t fineVolUp = 0, fineVolDn = 0, retrig = 0, offset = 0;
        uint8_t pan = 128;
        bool panSent = false;
        uint8_t tremor = 0, gslide = 0;
    };
    std::vector<ChMem> chMem(numCh);
    int foldedNotes = 0, totalNotes = 0, foldedPorta = 0, droppedPortas = 0;

    for (size_t ptIdx = 0; ptIdx < slices.size(); ++ptIdx) {
        const PatSlice& sl = slices[ptIdx];
        const XmPat& xp = rawPats[(size_t)sl.xmPat];
        tr.ensurePattern((int)ptIdx);

        for (int lr = 0; lr < sl.rowCount; ++lr) {
            int r = sl.startRow + lr;
            for (int c = 0; c < numCh; ++c) {
                const XmCell& xc = xp.cells[(size_t)r * numCh + c];
                PT4Cell& dst = tr.getCell((int)ptIdx, lr, c);
                ChMem& m = chMem[c];

                // Instrument & multi-sample keymap resolution
                if (xc.inst >= 1 && xc.inst <= numInsts) m.lastXmInst = xc.inst;
                int effIns = (xc.inst >= 1 && xc.inst <= numInsts) ? xc.inst : m.lastXmInst;
                bool noteOn  = (xc.note >= 1 && xc.note <= 96);
                bool isPorta = (xc.fx == 0x03 || xc.fx == 0x05 || xc.vol >= 0xF0);

                // glides keep working over the whole 120 note range (no pitch bands any more)
                const bool portaDropped = false;
                bool portaNow = isPorta;

                // Sample slot = XM instrument + keymap of THIS note
                int slot = 0;
                if (effIns > 0) {
                    if (noteOn && !(portaNow && m.lastSlot > 0)) slot = resolveSlot(effIns, xc.note);
                    else if (xc.inst > 0)                        slot = (portaNow && m.lastSlot > 0) ? m.lastSlot : resolveSlot(effIns, 0);
                }
                if (slot > 0) {
                    // XM keeps volume when only the note changes; only write a sample number when needed
                    if (xc.inst > 0 || slot != m.lastSlot) dst.sample = (uint8_t)slot;
                    m.lastSlot = slot;
                }
                int activeSlot = m.lastSlot;

                // Note with the sample's shift (octave folding only if relNote throws it out of C-0..B-9)
                bool keyOff = false;
                if (noteOn) {
                    ++totalNotes;
                    int shift = (activeSlot >= 1 && activeSlot < PT4_MAX_SAMPLES) ? slotNoteShift[activeSlot] : 0;
                    int n = (int)xc.note + 12 + shift;
                    if (n < 1 || n > PT4_NOTE_MAX) { ++foldedNotes; if (isPorta) ++foldedPorta; }
                    while (n < 1)  n += 12;
                    while (n > PT4_NOTE_MAX) n -= 12;
                    dst.note = (uint8_t)n;
                } else if (xc.note == 97) {
                    keyOff = true;
                }

                // Resolve XM main effect (with per-channel XM effect memory!)
                uint8_t outFx = 0, outPrm = 0;
                bool hasFx = (xc.fx != 0 || xc.prm != 0);

                if (hasFx) {
                    uint8_t fx = xc.fx, prm = xc.prm;
                    switch (fx) {
                    case 0x00: outFx = 0x00; outPrm = prm; break;
                    case 0x01: if (prm) m.portaUp = prm; outFx = 0x01; outPrm = m.portaUp; break;
                    case 0x02: if (prm) m.portaDn = prm; outFx = 0x02; outPrm = m.portaDn; break;
                    case 0x03: if (prm) m.tonePorta = prm; if (!portaDropped) { outFx = 0x03; outPrm = prm; } break;
                    case 0x04: if (prm) m.vib = prm; outFx = 0x04; outPrm = prm; break;
                    case 0x05: if (prm) m.volSlide = prm; outFx = portaDropped ? 0x0A : 0x05; outPrm = m.volSlide; break;
                    case 0x06: if (prm) m.volSlide = prm; outFx = 0x06; outPrm = m.volSlide; break;
                    case 0x07: outFx = 0x07; outPrm = prm; break;
                    case 0x08: m.pan = prm; m.panSent = true; outFx = 0x08; outPrm = prm; break;
                    case 0x09: if (prm) m.offset = prm; outFx = 0x09; outPrm = m.offset; break;
                    case 0x0A: if (prm) m.volSlide = prm; outFx = 0x0A; outPrm = m.volSlide; break;
                    case 0x0B: {
                        int tgt = (prm < songLen) ? xmOrderToNew[prm] : (int)prm;
                        outFx = 0x0B; outPrm = (uint8_t)std::clamp(tgt, 0, 127);
                        break;
                    }
                    case 0x0C: {
                        outFx = 0x0C; outPrm = (uint8_t)std::clamp((int)prm, 0, 64);
                        break;
                    }
                    case 0x0D: outFx = 0x0D; outPrm = prm; break;
                    case 0x0E: {
                        uint8_t sub = prm >> 4, val = prm & 0x0F;
                        if      (sub == 0x1) { if (val) m.finePortaUp = val; val = m.finePortaUp; }
                        else if (sub == 0x2) { if (val) m.finePortaDn = val; val = m.finePortaDn; }
                        else if (sub == 0xA) { if (val) m.fineVolUp   = val; val = m.fineVolUp; }
                        else if (sub == 0xB) { if (val) m.fineVolDn   = val; val = m.fineVolDn; }
                        else if (sub == 0x8) { m.pan = (uint8_t)(val * 17); m.panSent = true; }
                        outFx = 0x0E; outPrm = (uint8_t)((sub << 4) | val);
                        break;
                    }
                    case 0x0F: outFx = 0x0F; outPrm = prm; break;
                    // ---- XM Extended Effects (G..Z, fx >= 16) ----
                    case 16: // Gxx: set global volume. Played by the modern engine, not baked into the cells.
                        dst.mcmd = 2; dst.mprm = (uint8_t)std::clamp((int)prm, 0, 64);
                        break;
                    case 17: // Hxy: global volume slide, every tick
                        if (prm) m.gslide = prm;
                        dst.mcmd = 3; dst.mprm = prm ? prm : m.gslide;
                        break;
                    case 20: // Kxx: Key-Off at tick xx -> ECx (Note Cut)
                        outFx = 0x0E; outPrm = (uint8_t)(0xC0 | std::min<uint8_t>(15, prm));
                        break;
                    case 25: { // Pxy: Panning Slide
                        int rt = prm >> 4, lt = prm & 0x0F;
                        int np = std::clamp((int)m.pan + (rt ? rt * 8 : -lt * 8), 0, 255);
                        m.pan = (uint8_t)np; m.panSent = true;
                        outFx = 0x08; outPrm = m.pan;
                        break;
                    }
                    case 27: { // Rxy: Multi-Retrig Note -> E9y
                        if (prm) m.retrig = prm;
                        uint8_t ticks = m.retrig & 0x0F;
                        if (ticks > 0) { outFx = 0x0E; outPrm = (uint8_t)(0x90 | ticks); }
                        break;
                    }
                    case 29: // Txy: tremor. On for x+1 ticks, off for y+1. Not tremolo.
                        if (prm) m.tremor = prm;
                        dst.mcmd = 1; dst.mprm = prm ? prm : m.tremor;
                        break;
                    case 33: { // X1x / X2x: Extra Fine Porta Up / Down -> E1x / E2x
                        uint8_t sub = prm >> 4, val = prm & 0x0F;
                        uint8_t v = std::max<uint8_t>(1, (uint8_t)((val + 2) / 4));
                        if (sub == 1) { outFx = 0x0E; outPrm = (uint8_t)(0x10 | v); }
                        else if (sub == 2) { outFx = 0x0E; outPrm = (uint8_t)(0x20 | v); }
                        break;
                    }
                    default: break;
                    }
                }

                // Resolve XM Volume Column (0x10..0xFF)
                bool fxEmpty = (outFx == 0 && outPrm == 0);
                if (xc.vol >= 0x10 && xc.vol <= 0x50) {
                    dst.vol = (uint8_t)(xc.vol - 0x10);
                } else if (xc.vol >= 0x60 && xc.vol <= 0x6F) { // Vol slide down
                    uint8_t v = xc.vol & 0x0F;
                    if (outFx == 0x03)      { outFx = 0x05; outPrm = v; }
                    else if (outFx == 0x04) { outFx = 0x06; outPrm = v; }
                    else if (fxEmpty)       { outFx = 0x0A; outPrm = v; fxEmpty = false; }
                } else if (xc.vol >= 0x70 && xc.vol <= 0x7F) { // Vol slide up
                    uint8_t v = (uint8_t)((xc.vol & 0x0F) << 4);
                    if (outFx == 0x03)      { outFx = 0x05; outPrm = v; }
                    else if (outFx == 0x04) { outFx = 0x06; outPrm = v; }
                    else if (fxEmpty)       { outFx = 0x0A; outPrm = v; fxEmpty = false; }
                } else if (xc.vol >= 0x80 && xc.vol <= 0x8F) { // Fine vol down
                    if (fxEmpty) { outFx = 0x0E; outPrm = (uint8_t)(0xB0 | (xc.vol & 0x0F)); fxEmpty = false; }
                } else if (xc.vol >= 0x90 && xc.vol <= 0x9F) { // Fine vol up
                    if (fxEmpty) { outFx = 0x0E; outPrm = (uint8_t)(0xA0 | (xc.vol & 0x0F)); fxEmpty = false; }
                } else if (xc.vol >= 0xA0 && xc.vol <= 0xAF) { // Set vibrato speed
                    uint8_t spd = (uint8_t)((xc.vol & 0x0F) << 4);
                    m.vib = (uint8_t)(spd | (m.vib & 0x0F));
                    if (fxEmpty) { outFx = 0x04; outPrm = spd; fxEmpty = false; }
                } else if (xc.vol >= 0xB0 && xc.vol <= 0xBF) { // Vibrato depth
                    uint8_t dep = xc.vol & 0x0F;
                    m.vib = (uint8_t)((m.vib & 0xF0) | dep);
                    if (fxEmpty) { outFx = 0x04; outPrm = m.vib; fxEmpty = false; }
                } else if (xc.vol >= 0xC0 && xc.vol <= 0xCF) { // Set panning
                    m.pan = (uint8_t)((xc.vol & 0x0F) * 17); m.panSent = true;
                    if (fxEmpty) { outFx = 0x08; outPrm = m.pan; fxEmpty = false; }
                } else if (xc.vol >= 0xF0 && xc.vol <= 0xFF) { // Tone portamento
                    uint8_t tp = (uint8_t)((xc.vol & 0x0F) << 4);
                    if (tp) m.tonePorta = tp;
                    if (fxEmpty && !portaDropped) { outFx = 0x03; outPrm = tp; fxEmpty = false; }
                }

                // Key-off releases the envelope. A note without an envelope is silenced by the player.
                if (keyOff && dst.mcmd == 0) dst.mcmd = 4;

                // Apply instrument default panning on first note if effect slot is free
                if (fxEmpty && dst.note > 0 && activeSlot >= 1 && activeSlot < PT4_MAX_SAMPLES && !m.panSent && numCh > 4) {
                    if (slotPan[activeSlot] != 128) {
                        outFx = 0x08; outPrm = slotPan[activeSlot]; m.pan = outPrm; m.panSent = true; fxEmpty = false;
                    }
                }

                dst.effect = outFx;
                dst.param  = outPrm;
            }
        }

        // If this pattern slice has fewer than 64 rows, insert D00 on its last row
        if (sl.rowCount < PT4_PATTERN_ROWS) {
            int lastR = sl.rowCount - 1;
            bool hasBreak = false;
            for (int c = 0; c < numCh; ++c) {
                uint8_t fx = tr.getCell((int)ptIdx, lastR, c).effect;
                if (fx == 0x0D || fx == 0x0B) { hasBreak = true; break; }
            }
            if (!hasBreak) {
                for (int c = numCh - 1; c >= 0; --c) {
                    PT4Cell& cell = tr.getCell((int)ptIdx, lastR, c);
                    if (cell.effect == 0 && cell.param == 0) {
                        cell.effect = 0x0D; cell.param = 0x00; break;
                    }
                }
            }
        }
    }

    // ---- 7. Inject XM header default Speed / Tempo on order 0 row 0 if non-default ----
    int firstPat = newOrders[0];
    bool hasInitSpd = false, hasInitBpm = false;
    for (int c = 0; c < numCh; ++c) {
        const PT4Cell& cell = tr.getCell(firstPat, 0, c);
        if (cell.effect == 0x0F) {
            if (cell.param >= 1 && cell.param <= 31) hasInitSpd = true;
            else if (cell.param >= 32) hasInitBpm = true;
        }
    }
    auto injectRow0Fx = [&](uint8_t fx, uint8_t prm) {
        for (int c = numCh - 1; c >= 0; --c) {
            PT4Cell& cell = tr.getCell(firstPat, 0, c);
            if (cell.effect == 0 && cell.param == 0) {
                cell.effect = fx; cell.param = prm; return;
            }
        }
    };
    if (defSpeed != 6 && !hasInitSpd)   injectRow0Fx(0x0F, (uint8_t)defSpeed);
    if (defTempo != 125 && !hasInitBpm) injectRow0Fx(0x0F, (uint8_t)defTempo);

    if (std::getenv("PT4_XM_DEBUG"))
        std::fprintf(stderr, "[XM] %zu slots, notes folded (pitch error): %d / %d (portamento targets: %d), dropped glides: %d\n", chosen.size(), foldedNotes, totalNotes, foldedPorta, droppedPortas);
    tr.rebuildLibpt4Song(false);
    return true;
}

bool pt4_save_xm(const std::string& path, PT4Tracker& tr, std::string& err) {
    // Ensure any SF2/Synth/VSTi slots with empty PCM are baked so the exported XM plays standalone
    pt4_bake_instruments_for_mod(tr, false);

    int numCh = std::clamp(tr.getNumChannels(), 1, 32);
    int songLen = std::clamp(tr.getSongLength(), 1, 128);
    int numPats = std::clamp(tr.getNumPatterns(), 1, 128);
    int numInst = 31;
    for (int s = PT4_MAX_SAMPLES - 1; s > 31; --s)
        if (!tr.getSample(s).pcmData.empty()) { numInst = s; break; }

    std::vector<uint8_t> out;
    out.insert(out.end(), "Extended Module: ", "Extended Module: " + 17);
    std::string title = tr.getSongName();
    for (int i = 0; i < 20; ++i) out.push_back(i < (int)title.size() ? (uint8_t)title[i] : ' ');
    out.push_back(0x1A);
#ifdef PT4_ANDROID
    const char* trkName = "ProTracker 4.1 Nat  ";
#else
    const char* trkName = "PT 4.1 Windows Ed.  ";
#endif
    out.insert(out.end(), trkName, trkName + 20);
    wrLE16(out, 0x0104); // version 1.04
    wrLE32(out, 276);    // header size
    wrLE16(out, (uint16_t)songLen);
    wrLE16(out, 0);      // restart
    wrLE16(out, (uint16_t)numCh);
    wrLE16(out, (uint16_t)numPats);
    wrLE16(out, (uint16_t)numInst);
    wrLE16(out, 1);      // linear frequency table
    wrLE16(out, (uint16_t)std::clamp(tr.getSpeed(), 1, 31));
    wrLE16(out, (uint16_t)std::clamp(tr.getTempo(), 32, 255));
    for (int i = 0; i < 256; ++i) out.push_back(i < songLen ? tr.getOrder(i) : 0);

    // Patterns
    for (int p = 0; p < numPats; ++p) {
        std::vector<uint8_t> pd;
        for (int r = 0; r < PT4_PATTERN_ROWS; ++r) {
            for (int c = 0; c < numCh; ++c) {
                const PT4Cell& cell = tr.getCell(p, r, c);
                uint8_t note = 0;   // XM note k = cell note - 12 (C-4 = 49 = cell note 61); octaves are folded into 1..96
                if (cell.note >= 1) {
                    int k = (int)cell.note - 12;
                    while (k < 1) k += 12;
                    while (k > 96) k -= 12;
                    note = (uint8_t)k;
                }
                uint8_t inst = cell.sample;
                uint8_t fx = cell.effect, prm = cell.param;
                if (note == 0 && inst == 0 && fx == 0 && prm == 0) {
                    pd.push_back(0x80);
                } else {
                    uint8_t fl = 0x80;
                    if (note) fl |= 1;
                    if (inst) fl |= 2;
                    if (fx) fl |= 8;
                    if (prm) fl |= 16;
                    pd.push_back(fl);
                    if (note) pd.push_back(note);
                    if (inst) pd.push_back(inst);
                    if (fx) pd.push_back(fx);
                    if (prm) pd.push_back(prm);
                }
            }
        }
        wrLE32(out, 9);
        out.push_back(0);
        wrLE16(out, PT4_PATTERN_ROWS);
        wrLE16(out, (uint16_t)pd.size());
        out.insert(out.end(), pd.begin(), pd.end());
    }

    // Instruments (1..31)
    for (int s = 1; s <= numInst; ++s) {
        const PT4Sample& smp = tr.getSample(s);
        bool hasPcm = !smp.pcmData.empty();
        uint32_t ihSize = hasPcm ? 263 : 29;
        wrLE32(out, ihSize);
        for (int i = 0; i < 22; ++i) out.push_back(smp.name[i] ? (uint8_t)smp.name[i] : 0);
        out.push_back(0); // type
        wrLE16(out, hasPcm ? 1 : 0);
        if (!hasPcm) continue;

        wrLE32(out, 40); // sample header size
        for (int i = 0; i < 96; ++i) out.push_back(0); // sample map
        for (int i = 0; i < 134; ++i) out.push_back(0); // envelopes / vibrato / reserved (29 + 4 + 96 + 134 = 263)
        // Wait: 29 + 4 + 96 + 134 = 263. Exact!

        // Sample header (40 bytes)
        uint32_t len = (uint32_t)smp.pcmData.size();
        bool loops = smp.loopLength > 2 && smp.loopStart + smp.loopLength <= len;
        wrLE32(out, len);
        wrLE32(out, loops ? smp.loopStart : 0);
        wrLE32(out, loops ? smp.loopLength : 0);
        out.push_back(std::min<uint8_t>(64, smp.volume));
        {   // XM C-4 = 8363 Hz, Amiga C-2 = 8287 Hz: -0.156 semitone of finetune (1/128 semitone units)
            int tot = (int)smp.finetune * 16 - 20, rel = 0;
            while (tot < -128) { tot += 128; --rel; }
            out.push_back((uint8_t)(int8_t)tot);
            out.push_back(loops ? 1 : 0); // 8-bit forward loop
            out.push_back(128);           // center pan
            out.push_back((uint8_t)(int8_t)rel);   // relative note
        }
        out.push_back(0);             // reserved
        for (int i = 0; i < 22; ++i) out.push_back(smp.name[i] ? (uint8_t)smp.name[i] : 0);

        // Delta-encoded 8-bit PCM
        int8_t prev = 0;
        for (size_t i = 0; i < smp.pcmData.size(); ++i) {
            int8_t cur = smp.pcmData[i];
            out.push_back((uint8_t)(int8_t)(cur - prev));
            prev = cur;
        }
    }

    if (!writeFileBytes(path, out)) { err = "CANNOT WRITE XM FILE"; return false; }
    return true;
}

// =============================================================================================
// 4. Custom ProTracker 4.1 Extended Module (.xmod)
// =============================================================================================
static const char kXmodMagic[8] = { 'P', 'T', '4', 'X', 'M', 'O', 'D', '\0' };

bool pt4_save_xmod(const std::string& path, const PT4Tracker& tr, std::string& err) {
    PT4Vst& v = PT4Vst::get();
    v.refreshAllStates();

    std::vector<uint8_t> out;
    out.insert(out.end(), kXmodMagic, kXmodMagic + 8);
    wrLE32(out, 2); // version 2: notes in the 1..120 scale (version 1 = old 1..36)
    int numCh = std::clamp(tr.getNumChannels(), 1, 32);
    int numPats = std::clamp(tr.getNumPatterns(), 1, 128);
    int songLen = std::clamp(tr.getSongLength(), 1, 128);
    wrLE16(out, (uint16_t)numCh);
    wrLE16(out, (uint16_t)numPats);
    wrLE16(out, (uint16_t)songLen);
    wrLE16(out, (uint16_t)tr.getTempo());
    wrLE16(out, (uint16_t)tr.getSpeed());
    wrStr(out, tr.getSongName());
    for (int i = 0; i < 128; ++i) out.push_back(tr.getOrder(i));

    // Song info
    const PT4SongInfo& info = tr.songInfo();
    wrStr(out, info.author);
    wrStr(out, info.created);
    for (int i = 0; i < 9; ++i) wrStr(out, info.comment[i]);

    // Patterns
    for (int p = 0; p < numPats; ++p) {
        for (int r = 0; r < PT4_PATTERN_ROWS; ++r) {
            for (int c = 0; c < numCh; ++c) {
                const PT4Cell& cell = tr.getCell(p, r, c);
                out.push_back(cell.note);
                out.push_back(cell.sample);
                out.push_back(cell.effect);
                out.push_back(cell.param);
            }
        }
    }

    // 64 Extended Instruments (PCM + Synth/SF2/VSTi spec + binary state blob)
    wrLE16(out, 64);
    for (int s = 0; s < 64; ++s) {
        const PT4Sample& smp = tr.getSample(s);
        wrStr(out, std::string(smp.name));
        out.push_back(smp.volume);
        out.push_back((uint8_t)smp.finetune);
        wrLE32(out, smp.loopStart);
        wrLE32(out, smp.loopLength);
        wrLE32(out, (uint32_t)smp.pcmData.size());
        for (int8_t b : smp.pcmData) out.push_back((uint8_t)b);

        std::string spec = v.instrument(s);
        wrStr(out, spec);
        const auto& st = v.instrumentState(s);
        wrLE32(out, (uint32_t)st.size());
        out.insert(out.end(), st.begin(), st.end());
    }

    // 32 Track FX (Built-in FX or VST FX + binary state blob)
    wrLE16(out, 32);
    for (int t = 0; t < 32; ++t) {
        std::string fxSpec = v.trackFx(t);
        wrStr(out, fxSpec);
        const auto& st = v.trackFxState(t);
        wrLE32(out, (uint32_t)st.size());
        out.insert(out.end(), st.begin(), st.end());
    }

    if (!writeFileBytes(path, out)) { err = "CANNOT WRITE XMOD FILE"; return false; }
    return true;
}

bool pt4_load_xmod(const std::string& path, PT4Tracker& tr, std::string& err) {
    std::vector<uint8_t> d;
    if (!readFileBytes(path, d) || d.size() < 24) { err = "CANNOT READ XMOD FILE"; return false; }
    if (std::memcmp(d.data(), kXmodMagic, 8) != 0) { err = "NOT AN XMOD FILE"; return false; }
    size_t pos = 8;
    uint32_t ver = rdLE32(d.data() + pos); pos += 4;
    if (ver != 1 && ver != 2) { err = "UNSUPPORTED XMOD VERSION"; return false; }
    int numCh = std::clamp((int)rdLE16(d.data() + pos), 1, 32); pos += 2;
    int numPats = std::clamp((int)rdLE16(d.data() + pos), 1, 128); pos += 2;
    int songLen = std::clamp((int)rdLE16(d.data() + pos), 1, 128); pos += 2;
    int tempo = std::clamp((int)rdLE16(d.data() + pos), 32, 255); pos += 2;
    int speed = std::clamp((int)rdLE16(d.data() + pos), 1, 31); pos += 2;
    std::string name;
    if (!rdStr(d.data(), d.size(), pos, name) || pos + 128 > d.size()) { err = "CORRUPT XMOD"; return false; }

    tr.newSong(numCh);
    tr.setSongName(name);
    tr.setSongLength(songLen);
    tr.setTempo(tempo);
    tr.setSpeed(speed);
    for (int i = 0; i < 128; ++i) tr.setOrderPattern(i, d[pos + i]);
    pos += 128;

    // Song info
    PT4SongInfo& info = tr.songInfo();
    if (!rdStr(d.data(), d.size(), pos, info.author)) { err = "CORRUPT XMOD"; return false; }
    if (!rdStr(d.data(), d.size(), pos, info.created)) { err = "CORRUPT XMOD"; return false; }
    for (int i = 0; i < 9; ++i) if (!rdStr(d.data(), d.size(), pos, info.comment[i])) { err = "CORRUPT XMOD"; return false; }

    // Patterns
    size_t patBytes = (size_t)numPats * PT4_PATTERN_ROWS * numCh * 4;
    if (pos + patBytes > d.size()) { err = "CORRUPT XMOD PATTERNS"; return false; }
    for (int p = 0; p < numPats; ++p) {
        tr.ensurePattern(p);
        for (int r = 0; r < PT4_PATTERN_ROWS; ++r) {
            for (int c = 0; c < numCh; ++c) {
                PT4Cell& cell = tr.getCell(p, r, c);
                cell.note = d[pos++];
                if (ver == 1 && cell.note > 0) cell.note = (uint8_t)std::min(PT4_NOTE_MAX, (int)cell.note + 48);   // old 1..36 scale
                cell.sample = d[pos++];
                cell.effect = d[pos++];
                cell.param = d[pos++];
            }
        }
    }

    PT4Vst& v = PT4Vst::get();
    v.clearAll();

    // Instruments
    if (pos + 2 > d.size()) { err = "CORRUPT XMOD INSTS"; return false; }
    int nInst = rdLE16(d.data() + pos); pos += 2;
    for (int s = 0; s < nInst; ++s) {
        std::string sname, spec;
        if (!rdStr(d.data(), d.size(), pos, sname) || pos + 14 > d.size()) { err = "CORRUPT XMOD INST"; return false; }
        uint8_t vol = d[pos++];
        int8_t fine = (int8_t)d[pos++];
        uint32_t lStart = rdLE32(d.data() + pos); pos += 4;
        uint32_t lLen = rdLE32(d.data() + pos); pos += 4;
        uint32_t pcmLen = rdLE32(d.data() + pos); pos += 4;
        if (pos + pcmLen > d.size()) { err = "CORRUPT XMOD PCM"; return false; }
        if (s < 64) {
            PT4Sample& smp = tr.sampleAt(s);
            std::memset(smp.name, 0, sizeof(smp.name));
            std::strncpy(smp.name, sname.c_str(), 22);
            smp.volume = vol;
            smp.finetune = fine;
            smp.loopStart = lStart;
            smp.loopLength = lLen;
            smp.length = pcmLen;
            smp.pcmData.resize(pcmLen);
            for (uint32_t i = 0; i < pcmLen; ++i) smp.pcmData[i] = (int8_t)d[pos + i];
        }
        pos += pcmLen;
        if (!rdStr(d.data(), d.size(), pos, spec) || pos + 4 > d.size()) { err = "CORRUPT XMOD SPEC"; return false; }
        uint32_t stLen = rdLE32(d.data() + pos); pos += 4;
        if (pos + stLen > d.size()) { err = "CORRUPT XMOD STATE"; return false; }
        if (s < 64 && !spec.empty()) {
            std::vector<uint8_t> st(d.data() + pos, d.data() + pos + stLen);
            v.setInstrumentWithState(s, spec, st);
        }
        pos += stLen;
    }

    // Track FX
    if (pos + 2 <= d.size()) {
        int nFx = rdLE16(d.data() + pos); pos += 2;
        for (int t = 0; t < nFx; ++t) {
            std::string fxSpec;
            if (!rdStr(d.data(), d.size(), pos, fxSpec) || pos + 4 > d.size()) break;
            uint32_t stLen = rdLE32(d.data() + pos); pos += 4;
            if (pos + stLen > d.size()) break;
            if (t < 32 && !fxSpec.empty()) {
                std::vector<uint8_t> st(d.data() + pos, d.data() + pos + stLen);
                v.setTrackFxWithState(t, fxSpec, st);
            }
            pos += stLen;
        }
    }

    tr.rebuildLibpt4Song(false);
    v.prepare(tr);
    return true;
}
