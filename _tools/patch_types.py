p = r'C:\Users\Hamdi\Desktop\Protracker 4.1\protracker4_cpp\pt4_types.cpp'
s = open(p, encoding='utf-8', newline='').read()
i = s.index('const char* pt4_note_names[37]')
head = s[:i]
tail = r'''// ---- note names (1..120) ----
static char g_noteNameBuf[PT4_NOTE_MAX + 1][4];
const char* pt4_note_names[PT4_NOTE_MAX + 1];

void pt4_build_note_names(bool flats) {
    static const char* const sharp[12] = { "C-", "C#", "D-", "D#", "E-", "F-", "F#", "G-", "G#", "A-", "A#", "B-" };
    static const char* const flat[12]  = { "C-", "Db", "D-", "Eb", "E-", "F-", "Gb", "G-", "Ab", "A-", "Bb", "B-" };
    std::snprintf(g_noteNameBuf[0], sizeof(g_noteNameBuf[0]), "---");
    pt4_note_names[0] = g_noteNameBuf[0];
    for (int n = 1; n <= PT4_NOTE_MAX; ++n) {
        const char* base = (flats ? flat : sharp)[pt4_note_semi(n)];
        int oct = pt4_note_octave(n);
        char* b = g_noteNameBuf[n];
        b[0] = base[0]; b[1] = base[1];
        if (oct >= 0) { b[2] = (char)('0' + oct); }
        else { b[0] = (char)(b[0] - 'A' + 'a'); b[2] = (char)('0' + (-oct)); }   // octaves below C-0: lower case
        b[3] = 0;
        pt4_note_names[n] = b;
    }
}

namespace { struct NoteNameInit { NoteNameInit() { pt4_build_note_names(false); } } g_noteNameInit; }

int pt4_note_fold(int note) {
    if (note <= 0) return 0;
    while (note < PT4_NOTE_C1) note += 12;
    while (note > PT4_NOTE_B3) note -= 12;
    return note;
}

int pt4_period_to_note(uint16_t period, int finetune) {
    if (period == 0) return 0;
    int ft = finetune & 0x0F;
    int bestNote = 0;
    int bestDiff = 999999;
    for (int n = 0; n < 36; ++n) {
        int diff = std::abs((int)period - (int)pt4_period_table[ft][n]);
        if (diff < bestDiff) {
            bestDiff = diff;
            bestNote = n;
        }
    }
    return PT4_NOTE_C1 + bestNote;
}

// Nearest note of any period: one period octave = 12 notes, measured on the logarithm
int pt4_period_to_note_ext(int period) {
    if (period <= 0) return 0;
    double semis = 12.0 * std::log2(856.0 / (double)period);   // relative to C-1 (note 49)
    int n = PT4_NOTE_C1 + (int)std::lround(semis);
    if (n < 1) n = 1;
    if (n > PT4_NOTE_MAX) n = PT4_NOTE_MAX;
    return n;
}

uint16_t pt4_note_to_period(int note, int finetune) {
    if (note < PT4_NOTE_C1 || note > PT4_NOTE_B3) return 0;
    int ft = finetune & 0x0F;
    return pt4_period_table[ft][note - PT4_NOTE_C1];
}
'''
head = head.replace('#include <cstdlib>', '#include <cstdlib>\n#include <cstdio>', 1)
open(p, 'w', encoding='utf-8', newline='').write(head + tail)
print('done')
