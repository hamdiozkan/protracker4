p = r'C:\Users\Hamdi\Desktop\Protracker 4.1\protracker4_cpp\pt4_formats.cpp'
s = open(p, encoding='utf-8', newline='').read()
crlf = '\r\n' in s
if crlf: s = s.replace('\r\n', '\n')
def rep(old, new, cnt=1):
    global s
    if old not in s: raise SystemExit('NOT FOUND: ' + old[:70])
    s = s.replace(old, new, cnt)

# ---- MIDI ----
rep('''// Clamp/fold MIDI note (0..127) into ProTracker 1..36 (C-1 = MIDI 48 .. B-3 = MIDI 83)
int midiToPt4Note(int midiNote) {
    int n = midiNote - 47; // MIDI 48 -> 1 (C-1)
    while (n < 1) n += 12;
    while (n > 36) n -= 12;
    return std::clamp(n, 1, 36);
}''', '''// MIDI note (0..127) -> cell note: the cell scale is MIDI + 1 (C-1 = MIDI 48 = note 49), no folding
int midiToPt4Note(int midiNote) {
    return std::clamp(midiNote + 1, 1, PT4_NOTE_MAX);
}''')
rep('''if (cell.note > 0 && cell.note <= 36) {
                    hasNotes = true;''', '''if (cell.note > 0 && cell.note <= PT4_NOTE_MAX) {
                    hasNotes = true;''')
rep('int note = std::clamp(47 + cell.note, 0, 127);', 'int note = std::clamp(cell.note - 1, 0, 127);')
rep('for (int s = 1; s <= 31; ++s) {\n        std::string spec = v.instrument(s);', 'for (int s = 1; s < PT4_MAX_SAMPLES; ++s) {\n        std::string spec = v.instrument(s);')

# ---- XM import steps 3 & 4 ----
i = s.index('    // ---- 3. Analyze (xmInst')
j = s.index('    // ---- 5. Expand patterns')
new34 = r'''    // ---- 3. Which (xmInst, sub-sample) pairs are played (via keymap[96]) ----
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
    }

'''
s = s[:i] + new34 + s[j:]

# ---- step 6 ----
rep('''                // A glide whose target lies outside the 3-octave window of the playing sample cannot be
                // expressed (a cell only holds C-1..B-3): play the target note from its own pitch band
                // instead (re-trigger, exact pitch) and drop the slide.
                bool portaDropped = false;
                if (noteOn && isPorta && m.lastSlot > 0 && effIns > 0) {
                    int n0 = (int)xc.note + slotNoteShift[m.lastSlot];
                    if (n0 < 1 || n0 > 36) {
                        int ns = resolveSlot(effIns, xc.note);
                        if (ns > 0 && ns != m.lastSlot) portaDropped = true;
                    }
                }
                if (portaDropped) ++droppedPortas;
                bool portaNow = isPorta && !portaDropped;
''', '''                // glides keep working over the whole 120 note range (no pitch bands any more)
                const bool portaDropped = false;
                bool portaNow = isPorta;
''')
rep('// Sample slot = XM instrument + keymap + pitch band of THIS note', '// Sample slot = XM instrument + keymap of THIS note')
rep('''// Note with relNote / pitch-band shift (octave folding only as a last resort)''', '''// Note with the sample's shift (octave folding only if relNote throws it out of C-0..B-9)''')
rep('''                    int shift = (activeSlot >= 1 && activeSlot <= 31) ? slotNoteShift[activeSlot] : -36;
                    int n = (int)xc.note + shift;
                    if (n < 1 || n > 36) { ++foldedNotes; if (isPorta) ++foldedPorta; }
                    while (n < 1)  n += 12;
                    while (n > 36) n -= 12;''', '''                    int shift = (activeSlot >= 1 && activeSlot < PT4_MAX_SAMPLES) ? slotNoteShift[activeSlot] : 0;
                    int n = (int)xc.note + 12 + shift;
                    if (n < 1 || n > PT4_NOTE_MAX) { ++foldedNotes; if (isPorta) ++foldedPorta; }
                    while (n < 1)  n += 12;
                    while (n > PT4_NOTE_MAX) n -= 12;''')
rep('dst.note > 0 && activeSlot >= 1 && activeSlot <= 31 && !m.panSent', 'dst.note > 0 && activeSlot >= 1 && activeSlot < PT4_MAX_SAMPLES && !m.panSent')
rep('''std::fprintf(stderr, "[XM] %zu pitch bands -> %zu slots, notes folded (pitch error): %d / %d (portamento targets: %d), glides re-triggered in own band: %d\\n", bands.size(), chosen.size(), foldedNotes, totalNotes, foldedPorta, droppedPortas);''',
    '''std::fprintf(stderr, "[XM] %zu slots, notes folded (pitch error): %d / %d (portamento targets: %d), dropped glides: %d\\n", chosen.size(), foldedNotes, totalNotes, foldedPorta, droppedPortas);''')

# ---- XM export ----
rep('''    int numInst = 31;

    std::vector<uint8_t> out;
    out.insert(out.end(), "Extended Module: "''', '''    int numInst = 31;
    for (int s = PT4_MAX_SAMPLES - 1; s > 31; --s)
        if (!tr.getSample(s).pcmData.empty()) { numInst = s; break; }

    std::vector<uint8_t> out;
    out.insert(out.end(), "Extended Module: "''')
rep('''uint8_t note = (cell.note >= 1 && cell.note <= 36) ? (uint8_t)(cell.note + 36) : 0;''', '''uint8_t note = 0;   // XM note k = cell note - 12 (C-4 = 49 = cell note 61); octaves are folded into 1..96
                if (cell.note >= 1) {
                    int k = (int)cell.note - 12;
                    while (k < 1) k += 12;
                    while (k > 96) k -= 12;
                    note = (uint8_t)k;
                }''')
rep('''        out.push_back((uint8_t)(int8_t)(smp.finetune * 16));
        out.push_back(loops ? 1 : 0); // 8-bit forward loop
        out.push_back(128);           // center pan
        out.push_back(0);             // relative note 0''', '''        {   // XM C-4 = 8363 Hz, Amiga C-2 = 8287 Hz: -0.156 semitone of finetune (1/128 semitone units)
            int tot = (int)smp.finetune * 16 - 20, rel = 0;
            while (tot < -128) { tot += 128; --rel; }
            out.push_back((uint8_t)(int8_t)tot);
            out.push_back(loops ? 1 : 0); // 8-bit forward loop
            out.push_back(128);           // center pan
            out.push_back((uint8_t)(int8_t)rel);   // relative note
        }''')

# ---- xmod ----
rep('wrLE32(out, 1); // version 1', 'wrLE32(out, 2); // version 2: notes in the 1..120 scale (version 1 = old 1..36)')
rep('''    // Optional trailer (older readers stop before it): per-instrument true-pitch offsets for the piano view
    out.push_back('N'); out.push_back('O'); out.push_back('F'); out.push_back('S');
    for (int s = 0; s < 64; ++s) out.push_back((uint8_t)(int8_t)std::clamp(tr.getSample(s).noteOffset, -127, 127));

''', '')
rep('if (ver != 1) { err = "UNSUPPORTED XMOD VERSION"; return false; }', 'if (ver != 1 && ver != 2) { err = "UNSUPPORTED XMOD VERSION"; return false; }')
rep('''                cell.note = d[pos++];
                cell.sample = d[pos++];''', '''                cell.note = d[pos++];
                if (ver == 1 && cell.note > 0) cell.note = (uint8_t)std::min(PT4_NOTE_MAX, (int)cell.note + 48);   // old 1..36 scale
                cell.sample = d[pos++];''')
rep('''    // Optional "NOFS" trailer: per-instrument true-pitch offsets
    if (pos + 4 + 64 <= d.size() && std::memcmp(d.data() + pos, "NOFS", 4) == 0) {
        pos += 4;
        for (int s = 0; s < 64; ++s) tr.sampleAt(s).noteOffset = (int)(int8_t)d[pos + (size_t)s];
    }

''', '')
if crlf: s = s.replace('\n', '\r\n')
open(p, 'w', encoding='utf-8', newline='').write(s)
print('ok')
