p = r'C:\Users\Hamdi\Desktop\Protracker 4.1\protracker4_cpp\pt4_modformats.cpp'
s = open(p, encoding='utf-8', newline='').read()
def rep(old, new):
    global s
    if old not in s: raise SystemExit('NOT FOUND: ' + old[:70])
    s = s.replace(old, new, 1)

rep('#include <cstring>\n#include <map>\n#include <vector>\n', '#include <cstring>\n#include <functional>\n#include <map>\n#include <vector>\n')
rep('} // namespace\n\n#include <functional>\n\nnamespace {\n', '} // namespace\n\nnamespace {\n')
rep('''                out[done + n] = (int16_t)(((it215 ? d2 : d1) & 0xFF) << 8 ^ 0) ;
                out[done + n] = (int16_t)((int8_t)(it215 ? d2 : d1)) * 256;''', '''                out[done + n] = (int16_t)((int8_t)(it215 ? d2 : d1) * 256);''')
rep('fx = mapEffect(cx.it, c.cmd, c.prm, m, cx.gvol, tr.getSongLength() > 0 ? orderMap : orderMap);', 'fx = mapEffect(cx.it, c.cmd, c.prm, m, cx.gvol, orderMap);')
rep('''    for (int c = 0; c < 64; ++c) { int p = d[128 - 64 + c]; if (p <= 64) cx.chPan[(size_t)c] = std::min(255, p * 4); else if (p == 100) cx.chPan[(size_t)c] = 128; }
    // chnpan table is at offset 0x40 (64): fix the index above
''', '''    // channel pan table at offset 0x40: 0..64 (32 = center), 100 = surround, +128 = channel disabled
''')
rep('''            int32_t acc = 0;
            for (uint32_t k = 0; k < len; ++k) {
                if (k >= avail) { s16[k] = 0; continue; }
                int v;
                if (is16) { v = (int16_t)le16(d.data() + ptr + (size_t)k * 2); if (!(cvt & 1)) v = (int)le16(d.data() + ptr + (size_t)k * 2) - 32768; }
                else { v = (int8_t)d[ptr + k]; if (!(cvt & 1)) v = (int)d[ptr + k] - 128; v *= 256; }
                if (cvt & 4) { acc += v; v = acc; if (v > 32767) v = 32767; if (v < -32768) v = -32768; }
                s16[k] = (int16_t)v;
            }''', '''            int32_t acc = 0;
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
            }''')
# IT export: always explicit mask byte
i = s.index('        uint8_t lastMask[64] = {}; int lastNote[64] = {}, lastInst[64] = {}, lastVol[64] = {}, lastCmd[64] = {}, lastPrm[64] = {};\n        for (int i = 0; i < 64; ++i) lastVol[i] = -1;\n        for (int r = 0; r < PT4_PATTERN_ROWS; ++r) {\n            for (int c = 0; c < numCh; ++c) {\n                const PT4Cell& cell = tr.getCell(p, r, c);\n                int letter, prm, vol;\n                exportEffect(true')
j = s.index('            body.push_back(0);\n        }\n        put16(pd, (uint32_t)body.size())')
new = '''        for (int r = 0; r < PT4_PATTERN_ROWS; ++r) {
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
'''
s = s[:i] + new + s[j:]
open(p, 'w', encoding='utf-8', newline='').write(s)
print('ok')
