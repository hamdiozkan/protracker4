#include "pt4_types.h"
#include <cmath>
#include <cstdlib>
#include <cstdio>

// ProTracker PAL period table for 3 octaves x 16 finetunes
// Finetune 0: 0, Finetune 1..7: 1..7, Finetune -8..-1: 8..15
const uint16_t pt4_period_table[16][36] = {
    // Finetune 0
    { 856,808,762,720,678,640,604,570,538,508,480,453,
      428,404,381,360,339,320,302,285,269,254,240,226,
      214,202,190,180,170,160,151,143,135,127,120,113 },
    // Finetune 1
    { 850,802,757,715,674,637,601,567,535,505,477,450,
      425,401,379,357,337,318,300,284,268,253,239,225,
      213,201,189,179,169,159,150,142,134,126,119,113 },
    // Finetune 2
    { 844,796,752,709,669,632,597,563,532,502,474,447,
      422,398,376,355,335,316,298,282,266,251,237,224,
      211,199,188,177,167,158,149,141,133,125,118,112 },
    // Finetune 3
    { 838,791,746,704,665,628,592,559,528,498,470,444,
      419,395,373,352,332,314,296,280,264,249,235,222,
      209,198,187,176,166,157,148,140,132,125,118,111 },
    // Finetune 4
    { 832,785,741,699,660,623,588,555,524,495,467,441,
      416,392,370,350,330,312,294,278,262,247,233,220,
      208,196,185,175,165,156,147,139,131,124,117,110 },
    // Finetune 5
    { 826,779,736,694,655,619,584,551,520,491,463,437,
      413,390,368,347,328,309,292,276,260,245,232,219,
      206,195,184,174,164,155,146,138,130,123,116,109 },
    // Finetune 6
    { 820,774,730,689,651,614,580,547,516,487,460,434,
      410,387,365,345,325,307,290,274,258,244,230,217,
      205,193,183,172,163,154,145,137,129,122,115,109 },
    // Finetune 7
    { 814,768,725,684,646,610,575,543,513,484,456,431,
      407,384,363,342,323,305,288,272,256,242,228,215,
      204,192,181,171,161,152,144,136,128,121,114,108 },
    // Finetune -8
    { 907,856,808,762,720,678,640,604,570,538,508,480,
      453,428,404,381,360,339,320,302,285,269,254,240,
      226,214,202,190,180,170,160,151,143,135,127,120 },
    // Finetune -7
    { 900,850,802,757,715,675,636,601,567,535,505,477,
      450,425,401,379,357,337,318,300,284,268,253,238,
      225,212,200,189,179,169,159,150,142,134,126,119 },
    // Finetune -6
    { 894,844,796,752,709,669,631,596,563,531,501,473,
      447,422,398,376,355,335,316,298,282,266,251,237,
      223,211,199,188,177,167,158,149,141,133,125,118 },
    // Finetune -5
    { 887,838,790,746,704,665,628,592,559,527,498,469,
      444,419,395,373,352,332,314,296,280,264,249,235,
      222,209,198,187,176,166,157,148,140,132,125,118 },
    // Finetune -4
    { 881,832,785,741,699,660,623,588,554,523,494,466,
      441,416,392,370,350,330,312,294,278,262,247,233,
      220,208,196,185,175,165,156,147,139,131,123,117 },
    // Finetune -3
    { 875,826,779,736,694,655,619,584,551,520,490,463,
      437,413,390,368,347,328,309,292,276,260,245,231,
      219,206,195,184,174,164,155,146,138,130,123,116 },
    // Finetune -2
    { 868,820,774,730,689,651,614,580,547,516,487,459,
      434,410,387,365,345,325,307,290,274,258,244,230,
      217,205,193,183,172,163,154,145,137,129,122,115 },
    // Finetune -1
    { 862,814,768,725,684,646,610,575,543,512,483,456,
      431,407,384,363,342,323,305,288,272,256,242,228,
      216,203,192,181,171,161,152,144,136,128,121,114 }
};

// ---- note names (1..120) ----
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
