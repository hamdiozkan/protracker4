import re
p = r'C:\Users\Hamdi\Desktop\Protracker 4.1\protracker4_cpp\pt4_tracker.cpp'
s = open(p, encoding='utf-8', newline='').read()

def rep(old, new, count=1):
    global s
    if old not in s:
        raise SystemExit('NOT FOUND: ' + old[:80])
    s = s.replace(old, new, count)

# ---- load: notes from periods, PT4X samples ----
rep('''                int note = 0, sample = 0, effect = 0, param = 0;
                pt4_pattern_cell(m_libpt4Song, p, r, c, &note, &sample, &effect, &param);
                m_patterns[p].cells[r][c] = PT4Cell(
                    (uint8_t)note,''', '''                int note = 0, sample = 0, effect = 0, param = 0;
                pt4_pattern_cell(m_libpt4Song, p, r, c, &note, &sample, &effect, &param);
                // classic cell: nearest table note (49..84). Wide modules (9..32 channels) use the NOTES EXT
                // periods of the replayer, so their notes keep the real pitch outside the table.
                int per = pt4_pattern_period(m_libpt4Song, p, r, c);
                if (per > 0) note = wideModule ? pt4_period_to_note_ext(per) : PT4_NOTE_C1 + (note - 1);
                m_patterns[p].cells[r][c] = PT4Cell(
                    (uint8_t)note,''')
rep('''    // Read patterns from libpt4
    int numPats = pt4_num_patterns(m_libpt4Song);''', '''    // Read patterns from libpt4
    const bool wideModule = (pt4_extensions(m_libpt4Song) & PT4_X_WIDE) != 0;
    int numPats = pt4_num_patterns(m_libpt4Song);''')
rep('''            m_samples[i].pcmData.clear();
        }
    }

    m_curOrder = 0;''', '''            m_samples[i].pcmData.clear();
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

    m_curOrder = 0;''')

# ---- serializeModule ----
i = s.index('void PT4Tracker::serializeModule(')
j = s.index('bool PT4Tracker::saveModule(')
new_ser = r'''void PT4Tracker::serializeModule(std::vector<uint8_t>& out, bool patternOnly, int onlyPattern, bool playback, bool allowExt, int* foldedNotes) const {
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

    // 9. Extended note footer (host extension of libpt4)
    if (xnote) {
        out.push_back('P'); out.push_back('T'); out.push_back('X'); out.push_back('N');
        put8(0); put8(0); put8(0); put8(1);
    }
}

'''
s = s[:i] + new_ser + s[j:]

# ---- saveModule: report folded notes ----
rep('''bool PT4Tracker::saveModule(const std::string& filepath) {
    std::vector<uint8_t> bytes;
    serializeModule(bytes, false, 0);''', '''bool PT4Tracker::saveModule(const std::string& filepath) {
    std::vector<uint8_t> bytes;
    serializeModule(bytes, false, 0, false, false, &m_lastFolded);''')
rep('''    serializeModule(bytes, patternOnly, getCurrentPattern(), true);''', '''    serializeModule(bytes, patternOnly, getCurrentPattern(), true, true);''')

# ---- editing ----
rep('''    int noteVal = (m_octave - 1) * 12 + noteOffset + 1;
    if (noteVal >= 1 && noteVal <= 36) {''', '''    int noteVal = PT4_NOTE_C1 + (m_octave - 1) * 12 + noteOffset;
    if (noteVal >= 1 && noteVal <= PT4_NOTE_MAX) {''')
rep('''            int n = (int)c.note + semitones;
            if (n < 1 || n > 36) continue;''', '''            int n = (int)c.note + semitones;
            if (n < 1 || n > PT4_NOTE_MAX) continue;''')
rep('''    m_octave = std::max(1, std::min(7, oct));''', '''    m_octave = std::max(PT4_NOTE_OCT_MIN, std::min(PT4_NOTE_OCT_MAX, oct));''')
open(p, 'w', encoding='utf-8', newline='').write(s)
print('patched')
