#include "pt4_tracker.h"
#include "pt4_xsong.h"
#include "pt4_xmixer.h"
#include <fstream>
#include <iostream>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdio>

// ---------------------------------------------------------------------------------------------
// Model hash: used to find out if the song was edited (UI code hands out references to cells and
// samples, so edits cannot be tracked at the mutator level).
// ---------------------------------------------------------------------------------------------
static inline void hmix(uint64_t& h, uint64_t v) {
    h ^= v;
    h *= 0x100000001b3ULL;
    h ^= h >> 29;
}

static void hbytes(uint64_t& h, const void* p, size_t n) {
    const uint8_t* b = (const uint8_t*)p;
    while (n >= 8) {
        uint64_t v;
        std::memcpy(&v, b, 8);
        hmix(h, v);
        b += 8;
        n -= 8;
    }
    uint64_t v = 0;
    if (n) std::memcpy(&v, b, n);
    hmix(h, v ^ ((uint64_t)n << 56));
}

PT4Tracker::PT4Tracker()
    : m_numChannels(4)
    , m_songLength(1)
    , m_restartPos(0)
    , m_curOrder(0)
    , m_curRow(0)
    , m_curChannel(0)
    , m_curDigit(0)
    , m_selectedSample(1)
    , m_octave(1)
    , m_tempo(125)
    , m_speed(6)
    , m_editMode(false)
    , m_editDir(0)
    , m_insertMode(false)
    , m_quantizeStep(0)
    , m_playState(PT4_STATE_STOPPED)
    , m_blockStart(0)
    , m_blockEnd(0)
    , m_libpt4Song(nullptr)
    , m_builtHash(0)
    , m_savedHash(0)
    , m_lastHash(0)
    , m_modified(false)
    , m_songPatternOnly(false)
{
    newSong(4);
}

PT4Tracker::~PT4Tracker() {
    if (m_libpt4Song) {
        pt4_close(m_libpt4Song);
        m_libpt4Song = nullptr;
    }
}

uint64_t PT4Tracker::computeHash() const {
    uint64_t h = 0xcbf29ce484222325ULL;
    hmix(h, (uint64_t)m_numChannels);
    hmix(h, (uint64_t)m_songLength);
    hmix(h, ((uint64_t)m_metroInterval << 16) | ((uint64_t)m_metroChannel << 8) | (uint64_t)m_metroSample);
    hbytes(h, m_orders, sizeof(m_orders));
    hbytes(h, m_songName.data(), m_songName.size());
    hmix(h, (uint64_t)m_patterns.size());
    for (const auto& p : m_patterns) {
        hbytes(h, p.cells, sizeof(p.cells));
    }
    for (int i = 1; i < PT4_MAX_SAMPLES; ++i) {
        const PT4Sample& s = m_samples[i];
        hbytes(h, s.name, sizeof(s.name));
        hmix(h, ((uint64_t)s.length << 32) | (uint64_t)(uint32_t)(s.finetune & 0xff) << 8 | s.volume);
        hmix(h, ((uint64_t)s.loopStart << 32) | s.loopLength);
        hmix(h, s.pcmData.size());
        if (!s.pcmData.empty()) hbytes(h, s.pcmData.data(), s.pcmData.size());
    }
    return h;
}

bool PT4Tracker::checkModified() {
    m_lastHash = computeHash();
    m_modified = (m_lastHash != m_builtHash);
    return m_modified;
}

void PT4Tracker::newSong(int channels) {
    clearExtSong();
    if (m_libpt4Song) {
        if (m_onDetach) m_onDetach();
        pt4_close(m_libpt4Song);
        m_libpt4Song = nullptr;
    }

    m_songName = "UNTITLED SONG";
    m_info = PT4SongInfo();
    m_numChannels = std::max(1, std::min(PT4_MAX_CHANNELS, channels));
    m_songLength = 1;
    m_restartPos = 0;
    std::memset(m_orders, 0, sizeof(m_orders));
    m_formatTag = (m_numChannels == 4) ? "M.K." : (m_numChannels == 8 ? "8CHN" : "4CHN");

    m_patterns.clear();
    m_patterns.push_back(PT4Pattern(m_numChannels));
    clearModern();

    for (int i = 0; i < PT4_MAX_SAMPLES; ++i) {
        m_samples[i] = PT4Sample();
    }

    m_curOrder = 0;
    m_curRow = 0;
    m_curChannel = 0;
    m_curDigit = 0;
    m_selectedSample = 1;
    m_octave = 1;
    m_tempo = 125;
    m_speed = 6;
    m_editMode = false;
    m_playState = PT4_STATE_STOPPED;
    m_rawBytes.clear();
    m_blockStart = m_blockEnd = 0;
    m_songPatternOnly = false;
    m_builtHash = 0;      // there is no libpt4 song: the first rebuild is needed
    m_modified = true;
    m_lastHash = computeHash();
    m_savedHash = m_lastHash;
}

bool PT4Tracker::loadModule(const std::string& filepath) {
    std::ifstream file(filepath, std::ios::binary | std::ios::ate);
    if (!file.is_open()) return false;

    std::streamsize size = file.tellg();
    file.seekg(0, std::ios::beg);

    std::vector<uint8_t> buffer((size_t)size);
    if (!file.read((char*)buffer.data(), size)) {
        return false;
    }

    return loadModuleFromMemory(buffer.data(), buffer.size());
}

bool PT4Tracker::loadModuleFromMemory(const void* data, size_t size) {
    if (!data || size < 1084) return false;

    int err = 0;
    pt4_song* song = pt4_open(data, size, nullptr, &err);
    if (!song) return false;

    // PLAYLIST FIX: a previous XM/S3M/IT song lives in m_extSong/m_extMixer. If it is not
    // dropped here, hasExtSong() stays true and the UI keeps feeding the OLD mixer to the
    // audio engine: the new MOD's patterns are shown but the previous song keeps playing.
    clearExtSong();
    if (m_libpt4Song) {
        if (m_onDetach) m_onDetach();
        pt4_close(m_libpt4Song);
    }
    m_libpt4Song = song;
    m_songPatternOnly = false;

    const uint8_t* raw = (const uint8_t*)data;
    m_rawBytes.assign(raw, raw + size);

    m_songName = pt4_title(m_libpt4Song);
    m_info = PT4SongInfo();
    m_numChannels = pt4_channels(m_libpt4Song);
    m_formatTag = pt4_format_id(m_libpt4Song);
    m_songLength = pt4_num_orders(m_libpt4Song);

    // Read orders from raw header
    for (int i = 0; i < PT4_MAX_ORDERS; ++i) {
        m_orders[i] = raw[952 + i];
    }

    clearModern();
    for (int i = 0; i < PT4_MAX_SAMPLES; ++i) m_samples[i] = PT4Sample();

    // Read sample headers (up to 31)
    for (int i = 1; i <= 31; ++i) {
        const uint8_t* smpHdr = raw + 20 + (i - 1) * 30;
        char nameBuf[23];
        std::memcpy(nameBuf, smpHdr, 22);
        nameBuf[22] = '\0';
        std::memcpy(m_samples[i].name, nameBuf, 23);

        uint16_t lenWords = (smpHdr[22] << 8) | smpHdr[23];
        m_samples[i].length = lenWords * 2;

        uint8_t ftByte = smpHdr[24];
        m_samples[i].finetune = (int8_t)(ftByte & 0x0F);
        if (m_samples[i].finetune > 7) m_samples[i].finetune -= 16;
        m_samples[i].hasDyn = (ftByte & 0x80) != 0;

        m_samples[i].volume = std::min((uint8_t)64, smpHdr[25]);

        uint16_t repStartWords = (smpHdr[26] << 8) | smpHdr[27];
        uint16_t repLenWords = (smpHdr[28] << 8) | smpHdr[29];
        m_samples[i].loopStart = repStartWords * 2;
        m_samples[i].loopLength = repLenWords * 2;
    }

    // Read patterns from libpt4
    const bool wideModule = (pt4_extensions(m_libpt4Song) & PT4_X_WIDE) != 0;
    int numPats = pt4_num_patterns(m_libpt4Song);
    m_patterns.clear();
    m_patterns.resize(numPats, PT4Pattern(m_numChannels));

    for (int p = 0; p < numPats; ++p) {
        for (int r = 0; r < PT4_PATTERN_ROWS; ++r) {
            for (int c = 0; c < m_numChannels; ++c) {
                int note = 0, sample = 0, effect = 0, param = 0;
                pt4_pattern_cell(m_libpt4Song, p, r, c, &note, &sample, &effect, &param);
                // classic cell: nearest table note (49..84). Wide modules (9..32 channels) use the NOTES EXT
                // periods of the replayer, so their notes keep the real pitch outside the table.
                int per = pt4_pattern_period(m_libpt4Song, p, r, c);
                if (per > 0) note = wideModule ? pt4_period_to_note_ext(per) : PT4_NOTE_C1 + (note - 1);
                m_patterns[p].cells[r][c] = PT4Cell(
                    (uint8_t)note,
                    (uint8_t)sample,
                    (uint8_t)effect,
                    (uint8_t)param
                );
            }
        }
    }

    // Extract sample PCM data
    size_t sampleOffset = 1084 + (size_t)numPats * 64 * m_numChannels * 4;
    for (int i = 1; i <= 31; ++i) {
        if (m_samples[i].length > 0 && sampleOffset + m_samples[i].length <= size) {
            m_samples[i].pcmData.resize(m_samples[i].length);
            std::memcpy(m_samples[i].pcmData.data(), raw + sampleOffset, m_samples[i].length);
            sampleOffset += m_samples[i].length;
        } else {
            m_samples[i].pcmData.clear();
        }
    }

    // PT4X block: samples 32..63 (tag + count, 30 byte headers, then the sample data)
    if (sampleOffset + 8 <= size && std::memcmp(raw + sampleOffset, "PT4X", 4) == 0) {
        uint32_t cnt = ((uint32_t)raw[sampleOffset + 4] << 24) | ((uint32_t)raw[sampleOffset + 5] << 16) |
                       ((uint32_t)raw[sampleOffset + 6] << 8) | raw[sampleOffset + 7];
        if (cnt >= 1 && cnt <= 32 && sampleOffset + 8 + (size_t)cnt * 30 <= size) {
            const uint8_t* hd = raw + sampleOffset + 8;
            size_t dataPos = sampleOffset + 8 + (size_t)cnt * 30;
            for (uint32_t k = 0; k < cnt; ++k) {
                PT4Sample& sm = m_samples[32 + k];
                const uint8_t* h = hd + k * 30;
                std::memcpy(sm.name, h, 22); sm.name[22] = 0;
                sm.length = (uint32_t)((h[22] << 8) | h[23]) * 2;
                sm.finetune = (int8_t)(h[24] & 0x0F);
                if (sm.finetune > 7) sm.finetune -= 16;
                sm.volume = std::min((uint8_t)64, h[25]);
                sm.loopStart = (uint32_t)((h[26] << 8) | h[27]) * 2;
                sm.loopLength = (uint32_t)((h[28] << 8) | h[29]) * 2;
                if (sm.length > 0 && dataPos + sm.length <= size) {
                    sm.pcmData.resize(sm.length);
                    std::memcpy(sm.pcmData.data(), raw + dataPos, sm.length);
                    dataPos += sm.length;
                }
            }
        }
    }

    m_curOrder = 0;
    m_curRow = 0;
    m_curChannel = 0;
    m_curDigit = 0;
    m_selectedSample = 1;
    m_playState = PT4_STATE_STOPPED;
    m_blockStart = m_blockEnd = 0;

    // The libpt4 song was opened from the original file: it matches the model exactly.
    m_builtHash = computeHash();
    m_lastHash = m_builtHash;
    m_savedHash = m_builtHash;
    m_modified = false;

    return true;
}

void PT4Tracker::serializeModule(std::vector<uint8_t>& out, bool patternOnly, int onlyPattern, bool playback, bool allowExt, int* foldedNotes) const {
    out.clear();
    auto put8 = [&](uint8_t v) { out.push_back(v); };
    auto putStr = [&](const char* s, size_t n) {
        size_t i = 0;
        for (; i < n && s[i]; ++i) out.push_back((uint8_t)s[i]);
        for (; i < n; ++i) out.push_back(0);
    };
    auto smpLen = [&](const PT4Sample& s) -> uint32_t {
        uint32_t len = (uint32_t)std::min<size_t>(s.length, 131070);
        if (s.pcmData.size() < len) len = (uint32_t)(s.pcmData.size() & ~1u);
        return len;
    };
    auto putHeader = [&](const PT4Sample& s) {
        putStr(s.name, 22);
        uint16_t lenWords = (uint16_t)(smpLen(s) / 2);
        put8((uint8_t)(lenWords >> 8)); put8((uint8_t)(lenWords & 0xFF));
        put8((uint8_t)(s.finetune & 0x0F));
        put8(std::min<uint8_t>(64, s.volume));
        uint16_t rs = (uint16_t)(s.loopStart / 2);
        uint16_t rl = (uint16_t)(s.loopLength / 2);
        if (rl < 1) rl = 1;
        if (rl <= 1) rs = 0;
        put8((uint8_t)(rs >> 8)); put8((uint8_t)(rs & 0xFF));
        put8((uint8_t)(rl >> 8)); put8((uint8_t)(rl & 0xFF));
    };

    // samples 32..63 travel in the PT4X block of ProTracker 4.1 (the highest used slot decides the count)
    int nsmx = 0;
    for (int i = 32; i < PT4_MAX_SAMPLES; ++i)
        if (smpLen(m_samples[i]) > 0 || m_samples[i].name[0]) nsmx = i - 31;
    nsmx = std::min(nsmx, 32);

    // 1. Song Title (20 bytes)
    putStr(m_songName.c_str(), 20);

    // 2. 31 Sample Headers (30 bytes each)
    for (int i = 1; i <= 31; ++i) putHeader(m_samples[i]);

    // 3. Song length & restart byte
    int songLen = patternOnly ? 1 : std::max(1, std::min(128, m_songLength));
    put8((uint8_t)songLen);
    put8(0x7F);

    // 4. Order table (128 bytes)
    uint8_t orders[128];
    std::memset(orders, 0, sizeof(orders));
    if (patternOnly) {
        orders[0] = (uint8_t)onlyPattern;
    } else {
        std::memcpy(orders, m_orders, 128);
    }
    for (int i = 0; i < 128; ++i) put8(orders[i]);

    // 5. Format tag
    char tag[5] = { 'M', '.', 'K', '.', 0 };
    int n = m_numChannels;
    if (n == 4) {
    } else if (n < 10) {
        std::snprintf(tag, sizeof(tag), "%dCHN", n);
    } else {
        std::snprintf(tag, sizeof(tag), "%02dCH", n);
    }
    for (int i = 0; i < 4; ++i) put8((uint8_t)tag[i]);

    // 6. Patterns (PT writes up to the highest pattern used by any order)
    int numPats = std::max(1, (int)m_patterns.size());
    for (int i = 0; i < 128; ++i) numPats = std::max(numPats, (int)orders[i] + 1);
    numPats = std::min(numPats, PT4_MAX_PATTERNS);
    static const PT4Cell emptyCell;

    // Notes outside the three classic octaves (49..84) need the extended note format of the replayer
    // (playback only); a plain .mod folds them by octaves into the classic range.
    bool xnote = false;
    int folded = 0;
    if (allowExt) {
        for (int p = 0; p < numPats && !xnote; ++p) {
            if (patternOnly && p != onlyPattern) continue;
            if (p >= (int)m_patterns.size()) break;
            for (int r = 0; r < PT4_PATTERN_ROWS && !xnote; ++r)
                for (int c = 0; c < n; ++c) {
                    int nt = m_patterns[p].cells[r][c].note;
                    if (nt > 0 && !pt4_note_is_amiga(nt)) { xnote = true; break; }
                }
        }
    }
    for (int p = 0; p < numPats; ++p) {
        for (int r = 0; r < PT4_PATTERN_ROWS; ++r) {
            for (int c = 0; c < n; ++c) {
                const PT4Cell& cell = (p < (int)m_patterns.size()) ? m_patterns[p].cells[r][c] : emptyCell;
                uint16_t period = 0;
                int nt = cell.note;
                if (nt > PT4_NOTE_MAX) nt = pt4_note_fold(nt);
                if (nt > 0) {
                    if (xnote) {
                        period = (uint16_t)nt;                       // note number 1..120 (PTXN footer)
                    } else {
                        if (!pt4_note_is_amiga(nt)) { nt = pt4_note_fold(nt); ++folded; }
                        period = pt4_note_to_period(nt, 0);
                    }
                }
                uint8_t smp = cell.sample;
                if (playback && m_metroInterval > 0 && c == m_metroChannel && (r % m_metroInterval) == 0) {
                    period = xnote ? (uint16_t)(PT4_NOTE_C1 + 24) : 214; smp = (uint8_t)m_metroSample; // C-3, like the original ($10d6 / $f000)
                }
                put8((uint8_t)((smp & 0xF0) | ((period >> 8) & 0x0F)));
                put8((uint8_t)(period & 0xFF));
                put8((uint8_t)(((smp & 0x0F) << 4) | (cell.effect & 0x0F)));
                put8(cell.param);
            }
        }
    }
    if (foldedNotes) *foldedNotes = folded;

    // 7. Sample data
    for (int i = 1; i <= 31; ++i) {
        const PT4Sample& s = m_samples[i];
        uint32_t len = smpLen(s);
        if (len > 0) out.insert(out.end(), (const uint8_t*)s.pcmData.data(), (const uint8_t*)s.pcmData.data() + len);
    }

    // 8. PT4X block: samples 32..63 (tag, count, headers, data)
    if (nsmx > 0) {
        out.push_back('P'); out.push_back('T'); out.push_back('4'); out.push_back('X');
        put8(0); put8(0); put8(0); put8((uint8_t)nsmx);
        for (int k = 0; k < nsmx; ++k) putHeader(m_samples[32 + k]);
        for (int k = 0; k < nsmx; ++k) {
            const PT4Sample& s = m_samples[32 + k];
            uint32_t len = smpLen(s);
            if (len > 0) out.insert(out.end(), (const uint8_t*)s.pcmData.data(), (const uint8_t*)s.pcmData.data() + len);
        }
    }

    // 9. Extended note footer (host extension of libpt4). PT4V, if any, is written after it
    // so the loader can peel PT4V off the end and still see PTXN.
    if (xnote) {
        out.push_back('P'); out.push_back('T'); out.push_back('X'); out.push_back('N');
        put8(0); put8(0); put8(0); put8(1);
    }

    if (playback) {
        bool anyVol = false;
        for (int p = 0; p < numPats && !anyVol; ++p) {
            if (p >= (int)m_patterns.size()) break;
            for (int r = 0; r < PT4_PATTERN_ROWS && !anyVol; ++r)
                for (int c = 0; c < n; ++c)
                    if (m_patterns[p].cells[r][c].vol <= 64) anyVol = true;
        }
        if (anyVol) {
            auto put32 = [&](uint32_t v) {
                put8((uint8_t)(v >> 24)); put8((uint8_t)(v >> 16));
                put8((uint8_t)(v >> 8)); put8((uint8_t)v);
            };
            for (int p = 0; p < numPats; ++p)
                for (int r = 0; r < PT4_PATTERN_ROWS; ++r)
                    for (int c = 0; c < n; ++c) {
                        uint8_t v = 0xFF;
                        if (p < (int)m_patterns.size()) v = m_patterns[p].cells[r][c].vol;
                        put8(v <= 64 ? v : 0xFF);
                    }
            put32((uint32_t)numPats * 64u * (uint32_t)n);
            put32((uint32_t)n);
            put32((uint32_t)numPats);
            out.push_back('P'); out.push_back('T'); out.push_back('4'); out.push_back('V');
        }

        // PT4E sits past PT4V. Envelopes, tremor, global volume. MOD songs leave m_modern off.
        bool anyCmd = false;
        for (int p = 0; p < numPats && !anyCmd; ++p) {
            if (p >= (int)m_patterns.size()) break;
            for (int r = 0; r < PT4_PATTERN_ROWS && !anyCmd; ++r)
                for (int c = 0; c < n; ++c)
                    if (m_patterns[p].cells[r][c].mcmd) anyCmd = true;
        }
        if (m_modern || anyCmd || !m_envs.empty()) {
            auto put16 = [&](uint16_t v) { put8((uint8_t)v); put8((uint8_t)(v >> 8)); };
            auto put32 = [&](uint32_t v) {
                put8((uint8_t)(v >> 24)); put8((uint8_t)(v >> 16));
                put8((uint8_t)(v >> 8)); put8((uint8_t)v);
            };
            size_t mark = out.size();
            put8(m_gvol);
            put8(m_tremorStyle);
            put8(m_slideStyle);
            uint8_t nenv = (uint8_t)std::min<size_t>(m_envs.size(), 63);
            put8(nenv);
            for (uint8_t i = 0; i < nenv; ++i) {
                const PT4Env& e = m_envs[i];
                uint8_t np = std::min<uint8_t>(e.npts, 25);
                put8(e.slot); put8(e.flags); put8(np); put8(e.sus); put8(e.sle); put8(e.lpb); put8(e.lpe);
                put16(e.fade);
                for (uint8_t k = 0; k < np; ++k) { put16(e.tick[k]); put8(e.value[k]); }
            }
            put8(1);
            put16((uint16_t)numPats);
            put8((uint8_t)n);
            for (int p = 0; p < numPats; ++p)
                for (int r = 0; r < PT4_PATTERN_ROWS; ++r)
                    for (int c = 0; c < n; ++c)
                        put8(p < (int)m_patterns.size() ? m_patterns[p].cells[r][c].mcmd : 0);
            for (int p = 0; p < numPats; ++p)
                for (int r = 0; r < PT4_PATTERN_ROWS; ++r)
                    for (int c = 0; c < n; ++c)
                        put8(p < (int)m_patterns.size() ? m_patterns[p].cells[r][c].mprm : 0);
            put32((uint32_t)(out.size() - mark));
            put32(1);
            out.push_back('P'); out.push_back('T'); out.push_back('4'); out.push_back('E');
        }
    }
}

bool PT4Tracker::saveModule(const std::string& filepath) {
    std::vector<uint8_t> bytes;
    serializeModule(bytes, false, 0, false, false, &m_lastFolded);
    std::ofstream out(filepath, std::ios::binary);
    if (!out.is_open()) return false;
    out.write((const char*)bytes.data(), (std::streamsize)bytes.size());
    if (!out.good()) return false;
    out.close();
    m_lastHash = computeHash();
    m_savedHash = m_lastHash;
    return true;
}

bool PT4Tracker::rebuildLibpt4Song(bool patternOnly) {
    if (hasExtSong()) return true;
    std::vector<uint8_t> bytes;
    serializeModule(bytes, patternOnly, getCurrentPattern(), true, true);
    int err = 0;
    pt4_song* song = pt4_open(bytes.data(), bytes.size(), nullptr, &err);
    if (!song) return false;
    if (m_libpt4Song) { if (m_onDetach) m_onDetach(); pt4_close(m_libpt4Song); }
    m_libpt4Song = song;
    m_songPatternOnly = patternOnly;
    if (patternOnly) pt4_set_loop(song, 1);
    m_builtHash = computeHash();
    m_lastHash = m_builtHash;
    m_modified = false;
    return true;
}

void PT4Tracker::setNumChannels(int channels) {
    m_numChannels = std::max(1, std::min(PT4_MAX_CHANNELS, channels));
    for (auto& pat : m_patterns) {
        pat.numChannels = m_numChannels;
    }
    if (m_numChannels == 4) m_formatTag = "M.K.";
    else if (m_numChannels == 8) m_formatTag = "8CHN";
    else if (m_numChannels < 10) m_formatTag = std::to_string(m_numChannels) + "CHN";
    else m_formatTag = std::to_string(m_numChannels) + "CH";

    if (m_curChannel >= m_numChannels) {
        m_curChannel = m_numChannels - 1;
    }
    setDigit(m_curDigit);
}

void PT4Tracker::clearExtSong() {
    m_extPagePat = -1;
    m_extPage = 0;
    if (m_extMixer) m_extMixer->stop();
    m_extMixer.reset();
    m_extSong.reset();
}

void PT4Tracker::setExtSong(std::shared_ptr<pt4x::Song> song) {
    if (m_onDetach) m_onDetach();
    if (m_libpt4Song) {
        pt4_close(m_libpt4Song);
        m_libpt4Song = nullptr;
    }
    clearExtSong();
    if (!song) return;

    m_extSong = std::move(song);
    m_extMixer = std::make_shared<pt4x::Mixer>();
    m_extMixer->setSong(m_extSong);

    m_songName = m_extSong->name;
    m_info = PT4SongInfo();
    m_numChannels = std::clamp(m_extSong->channels, 1, PT4_MAX_CHANNELS);
    m_songLength = std::clamp(m_extSong->length, 1, PT4_MAX_ORDERS);
    m_restartPos = std::clamp(m_extSong->restart, 0, std::max(0, m_songLength - 1));
    std::memset(m_orders, 0, sizeof(m_orders));
    for (int i = 0; i < m_songLength && i < PT4_MAX_ORDERS; ++i) {
        m_orders[i] = m_extSong->order[i];
    }
    m_formatTag = m_extSong->format;
    m_speed = std::clamp(m_extSong->speed, 1, 32);
    m_tempo = std::clamp(m_extSong->bpm, 32, 255);

    clearModern();
    m_modern = true;
    m_gvol = (uint8_t)std::clamp(m_extSong->globalVolume, 0, 64);

    int np = std::clamp((int)m_extSong->patterns.size(), 1, PT4_MAX_PATTERNS);
    m_patterns.assign(np, PT4Pattern(m_numChannels));
    m_extPagePat = -1;
    m_extPage = 0;
    for (int p = 0; p < np && p < (int)m_extSong->patterns.size(); ++p) fillExtPage(p, 0);

    for (int i = 0; i < PT4_MAX_SAMPLES; ++i) m_samples[i] = PT4Sample();
    for (int i = 0; i < (int)m_extSong->samples.size() && i + 1 < PT4_MAX_SAMPLES; ++i) {
        const pt4x::Sample& fs = m_extSong->samples[(size_t)i];
        PT4Sample& ds = m_samples[i + 1];
        std::memset(ds.name, 0, sizeof(ds.name));
        std::strncpy(ds.name, fs.name.c_str(), 22);
        ds.volume = (uint8_t)std::clamp(fs.volume, 0, 64);
        ds.finetune = (int8_t)std::clamp(fs.finetune / 16, -8, 7);
        size_t len = std::min<size_t>(fs.data.size(), 131070);
        ds.pcmData.resize(len);
        for (size_t k = 0; k < len; ++k) {
            ds.pcmData[k] = (int8_t)std::clamp((int)std::lround(fs.data[k] * 127.0f), -128, 127);
        }
        ds.length = (uint32_t)len;
        if (fs.loop && fs.loopEnd > fs.loopStart && len > 0) {
            uint32_t ls = (uint32_t)std::min<size_t>(std::max(0, fs.loopStart), len - 1);
            uint32_t le = (uint32_t)std::min<size_t>(std::max(0, fs.loopEnd), len);
            ds.loopStart = ls & ~1u;
            ds.loopLength = std::max<uint32_t>(2, (le - ds.loopStart) & ~1u);
        } else {
            ds.loopStart = 0;
            ds.loopLength = 2;
        }
    }

    m_curOrder = 0;
    m_curRow = 0;
    m_curChannel = 0;
    m_curDigit = 0;
    m_selectedSample = 1;
    m_playState = PT4_STATE_STOPPED;
    m_rawBytes.clear();
    m_blockStart = m_blockEnd = 0;
    m_songPatternOnly = false;
    m_builtHash = computeHash();
    m_lastHash = m_builtHash;
    m_savedHash = m_lastHash;
    m_modified = false;
}

void PT4Tracker::cycleNumChannels() {
    int nextChans = 4;
    if (m_numChannels == 4) nextChans = 8;
    else if (m_numChannels == 8) nextChans = 16;
    else if (m_numChannels == 16) nextChans = 25;
    else if (m_numChannels == 25) nextChans = 32;
    else if (m_numChannels == 32) nextChans = 4;
    else nextChans = 4;

    setNumChannels(nextChans);
}

void PT4Tracker::playSong() {
    m_playState = PT4_STATE_PLAY_SONG;
}

void PT4Tracker::playPattern() {
    m_playState = PT4_STATE_PLAY_PATTERN;
}

void PT4Tracker::stop() {
    m_playState = PT4_STATE_STOPPED;
}

void PT4Tracker::setOrder(int order) {
    if (order >= 0 && order < m_songLength) {
        m_curOrder = order;
        m_curRow = 0;
    }
}

void PT4Tracker::setRow(int row) {
    if (row >= 0 && row < PT4_PATTERN_ROWS) {
        m_curRow = row;
    }
}

void PT4Tracker::setChannel(int chan) {
    if (chan >= 0 && chan < m_numChannels) {
        m_curChannel = chan;
    }
}

void PT4Tracker::setDigit(int digit) {
    m_curDigit = std::max(0, std::min(7, digit));
}

void PT4Tracker::prevOrder() {
    if (m_curOrder > 0) {
        --m_curOrder;
        m_curRow = 0;
    }
}

void PT4Tracker::nextOrder() {
    if (m_curOrder < m_songLength - 1) {
        ++m_curOrder;
        m_curRow = 0;
    }
}

void PT4Tracker::ensurePattern(int pat) {
    pat = std::max(0, std::min(PT4_MAX_PATTERNS - 1, pat));
    while ((int)m_patterns.size() <= pat) m_patterns.push_back(PT4Pattern(m_numChannels));
}

void PT4Tracker::prevPattern() {
    int curPat = getCurrentPattern();
    if (curPat > 0) {
        m_orders[m_curOrder] = (uint8_t)(curPat - 1);
    }
}

void PT4Tracker::nextPattern() {
    int curPat = getCurrentPattern();
    if (curPat < (int)m_patterns.size() - 1) {
        m_orders[m_curOrder] = (uint8_t)(curPat + 1);
    } else if (m_patterns.size() < PT4_MAX_PATTERNS) {
        m_patterns.push_back(PT4Pattern(m_numChannels));
        m_orders[m_curOrder] = (uint8_t)(curPat + 1);
    }
}

void PT4Tracker::toggleEditMode() {
    m_editMode = !m_editMode;
}

void PT4Tracker::inputNoteKey(int noteOffset) {
    if (!m_editMode) return;
    int noteVal = PT4_NOTE_C1 + (m_octave - 1) * 12 + noteOffset;
    if (noteVal >= 1 && noteVal <= PT4_NOTE_MAX) {
        if (m_insertMode) {
            insertRow();
        }
        int pat = getCurrentPattern();
        PT4Cell& cell = getCell(pat, m_curRow, m_curChannel);
        int smpVal = m_selectedSample;
        if (m_noteMapper) m_noteMapper(noteVal, smpVal, noteVal);
        cell.note = (uint8_t)noteVal;
        cell.sample = (uint8_t)smpVal;

        // Advance according to editDir. MULTI (0..32) is always the number of ROWS to go down after a note:
        //   DOWN  = stay on the same track, MULTI rows down
        //   RIGHT = move to the next track AND MULTI rows down
        // Past the last row / last track: continue in the next pattern of the song (once), at the end of the
        // song wrap to the top / first track of the same pattern.
        int rowStep = (m_multiStep > 0) ? m_multiStep : ((m_quantizeStep > 0) ? m_quantizeStep : 1);
        bool nextPat = false;
        if (m_editDir == 0 || m_editDir == 1) {
            int nr = m_curRow + ((m_editDir == 0) ? rowStep : m_multiStep);
            if (nr >= PT4_PATTERN_ROWS) { nextPat = true; nr %= PT4_PATTERN_ROWS; }
            m_curRow = nr;
            if (m_editDir == 1) {
                int nch = std::max(1, m_numChannels);
                int nc = m_curChannel + 1;
                if (nc >= nch) { nextPat = true; nc = 0; }
                m_curChannel = nc;
            }
            if (nextPat && m_curOrder + 1 < m_songLength) ++m_curOrder;
        } else if (m_editDir == 2) { // UP
            m_curRow = std::max(0, m_curRow - rowStep);
        } // 3 = STAY
    }
}

void PT4Tracker::inputHexDigit(uint8_t val) {
    if (!m_editMode) return;
    int pat = getCurrentPattern();
    PT4Cell& cell = getCell(pat, m_curRow, m_curChannel);
    auto volNib = [&](bool high) {
        int cur = (cell.vol == 0xFF) ? 0 : cell.vol;
        int v = high ? (((val & 0x0F) << 4) | (cur & 0x0F)) : ((cur & 0xF0) | (val & 0x0F));
        if (v > 64) v = 64;
        cell.vol = (uint8_t)v;
    };

    switch (m_curDigit) {
        case 1: cell.sample = (val << 4) | (cell.sample & 0x0F); m_curDigit = 2; break;
        case 2: cell.sample = (cell.sample & 0xF0) | (val & 0x0F); m_curDigit = 3; break;
        case 3: volNib(true); m_curDigit = 4; break;
        case 4: volNib(false); m_curDigit = 5; break;
        case 5: cell.effect = val & 0x0F; m_curDigit = 6; break;
        case 6: cell.param = (val << 4) | (cell.param & 0x0F); m_curDigit = 7; break;
        case 7:
            cell.param = (cell.param & 0xF0) | (val & 0x0F);
            if (m_curRow < PT4_PATTERN_ROWS - 1) ++m_curRow;
            m_curDigit = 0;
            break;
        default: break;
    }
}

void PT4Tracker::deleteCurrent() {
    if (!m_editMode) return;
    int pat = getCurrentPattern();
    PT4Cell& cell = getCell(pat, m_curRow, m_curChannel);
    cell.clear();
}

void PT4Tracker::insertRow() {
    if (!m_editMode) return;
    int pat = getCurrentPattern();
    for (int r = PT4_PATTERN_ROWS - 1; r > m_curRow; --r) {
        m_patterns[pat].cells[r][m_curChannel] = m_patterns[pat].cells[r - 1][m_curChannel];
    }
    m_patterns[pat].cells[m_curRow][m_curChannel].clear();
}

void PT4Tracker::deleteRow() {
    if (!m_editMode) return;
    int pat = getCurrentPattern();
    for (int r = m_curRow; r < PT4_PATTERN_ROWS - 1; ++r) {
        m_patterns[pat].cells[r][m_curChannel] = m_patterns[pat].cells[r + 1][m_curChannel];
    }
    m_patterns[pat].cells[PT4_PATTERN_ROWS - 1][m_curChannel].clear();
}

// ---------------------------------------------------------------------------------------------
// CLEAR requester
// ---------------------------------------------------------------------------------------------
void PT4Tracker::clearTrack() {
    int pat = getCurrentPattern();
    for (int r = 0; r < PT4_PATTERN_ROWS; ++r) m_patterns[pat].cells[r][m_curChannel].clear();
}

void PT4Tracker::clearPattern() {
    int pat = getCurrentPattern();
    m_patterns[pat].clear();
}

void PT4Tracker::clearSong() {
    m_patterns.clear();
    m_patterns.push_back(PT4Pattern(m_numChannels));
    std::memset(m_orders, 0, sizeof(m_orders));
    m_songLength = 1;
    m_curOrder = 0;
    m_curRow = 0;
    m_blockStart = m_blockEnd = 0;
}

void PT4Tracker::clearInstruments() {
    for (int i = 0; i < PT4_MAX_SAMPLES; ++i) m_samples[i] = PT4Sample();
    m_selectedSample = 1;
}

void PT4Tracker::clearAll() {
    int ch = m_numChannels;
    int oct = m_octave;
    bool edit = m_editMode;
    newSong(ch);
    m_octave = oct;
    m_editMode = edit;
}

// ---------------------------------------------------------------------------------------------
// Pattern editor option page (page 7)
// ---------------------------------------------------------------------------------------------
PT4Rect PT4Tracker::scopeRect(PT4EditScope scope) const {
    PT4Rect r;
    r.pat = getCurrentPattern();
    r.row0 = 0;
    r.row1 = PT4_PATTERN_ROWS - 1;
    r.ch0 = r.ch1 = m_curChannel;
    r.mask = PT4_MASK_ALL;
    switch (scope) {
        case PT4_SCOPE_TRACK: break;
        case PT4_SCOPE_PATTERN: r.ch0 = 0; r.ch1 = m_numChannels - 1; break;
        case PT4_SCOPE_COMMANDS: r.mask = PT4_MASK_FX; break;
        case PT4_SCOPE_BLOCK:
            r.row0 = std::min(m_blockStart, m_blockEnd);
            r.row1 = std::max(m_blockStart, m_blockEnd);
            break;
    }
    return r;
}

static void applyCell(PT4Cell& dst, const PT4Cell& src, int mask) {
    if (mask & PT4_MASK_NOTE) { dst.note = src.note; dst.sample = src.sample; }
    if (mask & PT4_MASK_FX) { dst.effect = src.effect; dst.param = src.param; }
}

void PT4Tracker::copyRect(const PT4Rect& r, PT4Clip& clip) const {
    clip.rows = r.row1 - r.row0 + 1;
    clip.chans = r.ch1 - r.ch0 + 1;
    clip.mask = r.mask;
    clip.cells.assign((size_t)clip.rows * clip.chans, PT4Cell());
    for (int y = 0; y < clip.rows; ++y)
        for (int x = 0; x < clip.chans; ++x)
            clip.cells[(size_t)y * clip.chans + x] = getCell(r.pat, r.row0 + y, r.ch0 + x);
}

void PT4Tracker::clearRectCells(const PT4Rect& r) {
    PT4Cell blank;
    for (int ch = r.ch0; ch <= r.ch1; ++ch)
        for (int row = r.row0; row <= r.row1; ++row)
            applyCell(getCell(r.pat, row, ch), blank, r.mask);
}

void PT4Tracker::pasteClip(const PT4Clip& clip, int pat, int row, int ch, int maskOverride) {
    if (!clip.valid()) return;
    int mask = (maskOverride >= 0) ? maskOverride : clip.mask;
    for (int y = 0; y < clip.rows; ++y) {
        if (row + y >= PT4_PATTERN_ROWS) break;
        for (int x = 0; x < clip.chans; ++x) {
            if (ch + x >= m_numChannels) break;
            applyCell(getCell(pat, row + y, ch + x), clip.cells[(size_t)y * clip.chans + x], mask);
        }
    }
}

void PT4Tracker::scopeCopy(PT4EditScope scope) {
    copyRect(scopeRect(scope), m_clip);
}

void PT4Tracker::scopeCut(PT4EditScope scope) {
    PT4Rect r = scopeRect(scope);
    copyRect(r, m_clip);
    clearRectCells(r);
}

void PT4Tracker::scopePaste(PT4EditScope scope) {
    if (!m_clip.valid()) return;
    PT4Rect r = scopeRect(scope);
    int row = (scope == PT4_SCOPE_BLOCK) ? m_curRow : 0;
    int ch = (scope == PT4_SCOPE_PATTERN) ? 0 : r.ch0;
    if (scope == PT4_SCOPE_COMMANDS && m_clip.mask != PT4_MASK_FX) {
        pasteClip(m_clip, r.pat, row, ch, PT4_MASK_FX);
    } else {
        pasteClip(m_clip, r.pat, row, ch, -1);
    }
}

void PT4Tracker::scopeClear(PT4EditScope scope) {
    clearRectCells(scopeRect(scope));
}

void PT4Tracker::scopeInsert(PT4EditScope scope) {
    PT4Rect r = scopeRect(scope);
    int at = (scope == PT4_SCOPE_BLOCK) ? r.row0 : m_curRow;
    int last = (scope == PT4_SCOPE_BLOCK) ? r.row1 : PT4_PATTERN_ROWS - 1;
    PT4Cell blank;
    for (int ch = r.ch0; ch <= r.ch1; ++ch) {
        for (int row = last; row > at; --row) applyCell(getCell(r.pat, row, ch), getCell(r.pat, row - 1, ch), r.mask);
        applyCell(getCell(r.pat, at, ch), blank, r.mask);
    }
}

void PT4Tracker::scopeDelete(PT4EditScope scope) {
    PT4Rect r = scopeRect(scope);
    int at = (scope == PT4_SCOPE_BLOCK) ? r.row0 : m_curRow;
    int last = (scope == PT4_SCOPE_BLOCK) ? r.row1 : PT4_PATTERN_ROWS - 1;
    PT4Cell blank;
    for (int ch = r.ch0; ch <= r.ch1; ++ch) {
        for (int row = at; row < last; ++row) applyCell(getCell(r.pat, row, ch), getCell(r.pat, row + 1, ch), r.mask);
        applyCell(getCell(r.pat, last, ch), blank, r.mask);
    }
}

void PT4Tracker::scopeFlip(PT4EditScope scope) {
    PT4Rect r = scopeRect(scope);
    for (int ch = r.ch0; ch <= r.ch1; ++ch) {
        for (int a = r.row0, b = r.row1; a < b; ++a, --b) {
            PT4Cell ca = getCell(r.pat, a, ch), cb = getCell(r.pat, b, ch);
            applyCell(getCell(r.pat, a, ch), cb, r.mask);
            applyCell(getCell(r.pat, b, ch), ca, r.mask);
        }
    }
}

void PT4Tracker::scopeScroll(PT4EditScope scope, bool up, bool rotate) {
    PT4Rect r = scopeRect(scope);
    PT4Cell blank;
    for (int ch = r.ch0; ch <= r.ch1; ++ch) {
        if (up) {
            PT4Cell first = getCell(r.pat, r.row0, ch);
            for (int row = r.row0; row < r.row1; ++row) applyCell(getCell(r.pat, row, ch), getCell(r.pat, row + 1, ch), r.mask);
            applyCell(getCell(r.pat, r.row1, ch), rotate ? first : blank, r.mask);
        } else {
            PT4Cell last = getCell(r.pat, r.row1, ch);
            for (int row = r.row1; row > r.row0; --row) applyCell(getCell(r.pat, row, ch), getCell(r.pat, row - 1, ch), r.mask);
            applyCell(getCell(r.pat, r.row0, ch), rotate ? last : blank, r.mask);
        }
    }
}

void PT4Tracker::scopeTranspose(PT4EditScope scope, int semitones, int onlySample) {
    PT4Rect r = scopeRect(scope);
    for (int ch = r.ch0; ch <= r.ch1; ++ch) {
        for (int row = r.row0; row <= r.row1; ++row) {
            PT4Cell& c = getCell(r.pat, row, ch);
            if (c.note == 0) continue;
            if (onlySample > 0 && c.sample != onlySample) continue;
            int n = (int)c.note + semitones;
            if (n < 1 || n > PT4_NOTE_MAX) continue;
            c.note = (uint8_t)n;
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Sample editor option page (page 2) helpers
// ---------------------------------------------------------------------------------------------
void PT4Tracker::sampleUseReplace(const PT4Rect& r, int from, int to, bool swap) {
    for (int ch = r.ch0; ch <= r.ch1; ++ch) {
        for (int row = r.row0; row <= r.row1; ++row) {
            PT4Cell& c = getCell(r.pat, row, ch);
            if (c.sample == from) c.sample = (uint8_t)to;
            else if (swap && c.sample == to) c.sample = (uint8_t)from;
        }
    }
}

void PT4Tracker::sampleUseDelete(const PT4Rect& r, int sample) {
    for (int ch = r.ch0; ch <= r.ch1; ++ch)
        for (int row = r.row0; row <= r.row1; ++row) {
            PT4Cell& c = getCell(r.pat, row, ch);
            if (c.sample == sample) c.clear();
        }
}

void PT4Tracker::sampleUseReplaceSong(int from, int to, bool swap) {
    for (int p = 0; p < (int)m_patterns.size(); ++p) {
        PT4Rect r; r.pat = p; r.ch0 = 0; r.ch1 = m_numChannels - 1;
        sampleUseReplace(r, from, to, swap);
    }
}

void PT4Tracker::sampleUseDeleteSong(int sample) {
    for (int p = 0; p < (int)m_patterns.size(); ++p) {
        PT4Rect r; r.pat = p; r.ch0 = 0; r.ch1 = m_numChannels - 1;
        sampleUseDelete(r, sample);
    }
}

void PT4Tracker::sampleSwapSlots(int a, int b) {
    if (a < 1 || b < 1 || a >= PT4_MAX_SAMPLES || b >= PT4_MAX_SAMPLES || a == b) return;
    std::swap(m_samples[a], m_samples[b]);
}

void PT4Tracker::sampleCopySlot(int from, int to) {
    if (from < 1 || to < 1 || from >= PT4_MAX_SAMPLES || to >= PT4_MAX_SAMPLES || from == to) return;
    m_samples[to] = m_samples[from];
}

void PT4Tracker::sampleClear(int idx) {
    if (idx < 1 || idx >= PT4_MAX_SAMPLES) return;
    m_samples[idx] = PT4Sample();
}

int PT4Tracker::firstFreeSample() const {
    for (int i = 1; i <= 31; ++i)
        if (m_samples[i].length == 0 && m_samples[i].pcmData.empty() && m_samples[i].name[0] == 0) return i;
    for (int i = 1; i <= 31; ++i)
        if (m_samples[i].length == 0 && m_samples[i].pcmData.empty()) return i;
    return 0;
}

int PT4Tracker::highestUsedPattern() const {
    int hi = 0;
    for (int i = 0; i < m_songLength; ++i) hi = std::max(hi, (int)m_orders[i]);
    return hi;
}

void PT4Tracker::selectSample(int smp) {
    if (smp >= 1 && smp < PT4_MAX_SAMPLES) {
        m_selectedSample = smp;
    }
}

void PT4Tracker::setOctave(int oct) {
    m_octave = std::max(PT4_NOTE_OCT_MIN, std::min(PT4_NOTE_OCT_MAX, oct));
}

void PT4Tracker::clearModern() {
    m_modern = false;
    m_gvol = 64;
    m_tremorStyle = 0;
    m_slideStyle = 0;
    m_envs.clear();
}

void PT4Tracker::beginModern(uint8_t gvol, uint8_t tremorStyle, uint8_t slideStyle) {
    m_modern = true;
    m_gvol = gvol;
    m_tremorStyle = tremorStyle;
    m_slideStyle = slideStyle;
    m_envs.clear();
}

void PT4Tracker::addEnvelope(const PT4Env& env) {
    if (env.slot < 1 || env.slot >= PT4_MAX_SAMPLES || env.npts < 1) return;
    for (auto& e : m_envs) if (e.slot == env.slot) { e = env; return; }
    m_envs.push_back(env);
}

void PT4Tracker::setSongName(const std::string& name) {
    m_songName = name.substr(0, 20);
}

void PT4Tracker::setSongLength(int len) {
    m_songLength = std::max(1, std::min(128, len));
}

int PT4Tracker::getCurrentPattern() const {
    if (m_curOrder >= 0 && m_curOrder < PT4_MAX_ORDERS) {
        int pat = m_orders[m_curOrder];
        if (pat >= 0 && pat < (int)m_patterns.size()) {
            return pat;
        }
    }
    return 0;
}

void PT4Tracker::setTempo(int tempo) {
    m_tempo = std::max(32, std::min(255, tempo));
}

void PT4Tracker::setSpeed(int speed) {
    m_speed = std::max(1, std::min(32, speed));
}

PT4Cell& PT4Tracker::getCell(int pattern, int row, int chan) {
    static PT4Cell dummy;
    if (pattern >= 0 && pattern < (int)m_patterns.size() &&
        row >= 0 && row < PT4_PATTERN_ROWS &&
        chan >= 0 && chan < m_numChannels) {
        return m_patterns[pattern].cells[row][chan];
    }
    dummy.clear();
    return dummy;
}

const PT4Cell& PT4Tracker::getCell(int pattern, int row, int chan) const {
    static const PT4Cell dummy;
    if (pattern >= 0 && pattern < (int)m_patterns.size() &&
        row >= 0 && row < PT4_PATTERN_ROWS &&
        chan >= 0 && chan < m_numChannels) {
        return m_patterns[pattern].cells[row][chan];
    }
    return dummy;
}

void PT4Tracker::syncPosition(int order, int row) {
    if (m_playState == PT4_STATE_STOPPED) return;
    if (m_extSong) {
        // XM/IT: rows past 63 are shown as the next 64-row page of the same pattern
        if (m_playState != PT4_STATE_PLAY_PATTERN) m_curOrder = std::clamp(order, 0, std::max(0, m_songLength - 1));
        const int pat = getCurrentPattern();
        row = std::max(0, row);
        showExtPage(pat, row / PT4_PATTERN_ROWS);
        m_curRow = row % PT4_PATTERN_ROWS;
        return;
    }
    if (!m_songPatternOnly) m_curOrder = std::min(order, std::max(0, m_songLength - 1));
    m_curRow = row;
}

int PT4Tracker::extPatternRows(int pattern) const {
    if (!m_extSong || pattern < 0 || pattern >= (int)m_extSong->patterns.size()) return PT4_PATTERN_ROWS;
    return std::max(1, m_extSong->patterns[(size_t)pattern].rows);
}

void PT4Tracker::fillExtPage(int p, int page) {
    if (!m_extSong || p < 0 || p >= (int)m_patterns.size() || p >= (int)m_extSong->patterns.size()) return;
    const pt4x::Pattern& fp = m_extSong->patterns[(size_t)p];
    const int base = page * PT4_PATTERN_ROWS;
    for (int r = 0; r < PT4_PATTERN_ROWS; ++r) {
        const int sr = base + r;
        for (int c = 0; c < PT4_MAX_CHANNELS; ++c) {
            PT4Cell& dst = m_patterns[p].cells[r][c];
            dst.clear();
            if (sr >= fp.rows || c >= m_numChannels || c >= m_extSong->channels) continue;
            const pt4x::Cell& fc = fp.at(sr, c, m_extSong->channels);
            if (fc.note >= 1 && fc.note <= 120) {
                dst.note = (uint8_t)std::clamp((int)fc.note + 36, 1, PT4_NOTE_MAX);
            }
            dst.sample = (fc.instrument <= 63) ? fc.instrument : 0;
            dst.vol = (fc.volume <= 64) ? fc.volume : 0xFF;
            if (fc.show >= 10 && fc.show <= 35) {
                dst.effect = fc.show;
                dst.param = fc.showParam;
            } else {
                dst.effect = fc.fx;
                dst.param = fc.param;
            }
        }
    }
}

void PT4Tracker::showExtPage(int pat, int page) {
    if (!m_extSong || pat < 0) return;
    const int pages = (extPatternRows(pat) + PT4_PATTERN_ROWS - 1) / PT4_PATTERN_ROWS;
    page = std::clamp(page, 0, std::max(0, pages - 1));
    const int curPage = (pat == m_extPagePat) ? m_extPage : 0;
    if (page == curPage && (m_extPagePat < 0 || m_extPagePat == pat)) return;
    // the page swap is only a view: the modified / saved state stays as it was
    const uint64_t before = computeHash();
    const bool built = (m_builtHash == before), last = (m_lastHash == before), saved = (m_savedHash == before);
    if (m_extPagePat >= 0 && m_extPagePat != pat) fillExtPage(m_extPagePat, 0);   // the other pattern back to its first page
    if (page != curPage) fillExtPage(pat, page);
    m_extPagePat = page ? pat : -1;
    m_extPage = page;
    const uint64_t after = computeHash();
    if (built) m_builtHash = after;
    if (last) m_lastHash = after;
    if (saved) m_savedHash = after;
}
