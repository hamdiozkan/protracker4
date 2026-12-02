#ifndef PT4_TYPES_H
#define PT4_TYPES_H

#include <stdint.h>
#include <string>
#include <vector>
#include <memory>
#include <cstring>

// Maximum limits according to ProTracker 4.1 specifications
#define PT4_MAX_CHANNELS  32
#define PT4_MAX_PATTERNS  100
#define PT4_PATTERN_ROWS  64
#define PT4_MAX_SAMPLES   64  // 1..63 (0 is empty)
#define PT4_MAX_ORDERS    128

// Note numbers of a pattern cell: 0 = none, 1..120. The scale is the IT / MIDI one (note = MIDI note + 1):
//   49 = C-1 (Amiga period 856) ... 84 = B-3 (period 113): the three classic ProTracker octaves,
//   61 = C-2 (period 428): the sample plays at its native rate (XM C-4, IT C-5, S3M C-4),
//   1 = four octaves below C-1, 120 = B-6. 12 notes = 1 octave.
#define PT4_NOTE_MAX  120
#define PT4_NOTE_C1   49
#define PT4_NOTE_C2   61
#define PT4_NOTE_B3   84
#define PT4_NOTE_OCT_MIN (-3)   // lowest octave number (Amiga numbering: C-1 = octave 1)
#define PT4_NOTE_OCT_MAX 6

// One cell in a pattern (4 bytes in MOD format)
struct PT4Cell {
    uint8_t note;    // 0 = none, 1..120 (see PT4_NOTE_*; 49..84 = C-1..B-3 of a classic module)
    uint8_t sample;  // 0..63
    uint8_t effect;  // 0x00..0x0F
    uint8_t param;   // 0x00..0xFF
    uint8_t vol;     // 0xFF = no volume column; 0..64 = set volume on this row (XM / S3M / IT)
    uint8_t mcmd;    // 0 none, 1 tremor, 2 set global volume, 3 global volume slide, 4 key-off
    uint8_t mprm;    // parameter of mcmd (tremor xy, global volume, slide xy)

    PT4Cell() : note(0), sample(0), effect(0), param(0), vol(0xFF), mcmd(0), mprm(0) {}
    PT4Cell(uint8_t n, uint8_t s, uint8_t e, uint8_t p)
        : note(n), sample(s), effect(e), param(p), vol(0xFF), mcmd(0), mprm(0) {}

    bool isEmpty() const {
        return note == 0 && sample == 0 && effect == 0 && param == 0 && vol == 0xFF && mcmd == 0;
    }

    void clear() {
        note = 0;
        sample = 0;
        effect = 0;
        param = 0;
        vol = 0xFF;
        mcmd = 0;
        mprm = 0;
    }
};

// Volume envelope of one XM / IT instrument, attached to a sample slot.
// flags: 1 = on, 2 = sustain, 4 = loop, 8 = carry, 16 = IT fade (1024) instead of FT2 fade (65536).
struct PT4Env {
    uint8_t slot = 0;
    uint8_t flags = 0;
    uint8_t npts = 0, sus = 0, lpb = 0, lpe = 0, sle = 0;
    uint16_t fade = 0;
    uint16_t tick[25] = {};
    uint8_t value[25] = {};
};

// One pattern: 64 rows x N channels
struct PT4Pattern {
    int numChannels;
    PT4Cell cells[PT4_PATTERN_ROWS][PT4_MAX_CHANNELS];

    PT4Pattern(int channels = 4) : numChannels(channels) {
        clear();
    }

    void clear() {
        for (int r = 0; r < PT4_PATTERN_ROWS; ++r) {
            for (int c = 0; c < PT4_MAX_CHANNELS; ++c) {
                cells[r][c].clear();
            }
        }
    }
};

// Sample definition
struct PT4Sample {
    char name[23];
    uint32_t length;      // in bytes (always even)
    int8_t finetune;      // -8..+7
    uint8_t volume;       // 0..64
    uint32_t loopStart;   // in bytes
    uint32_t loopLength;  // in bytes (<= 2 means no loop)
    bool hasDyn;          // has DYN envelope (PT 4.1 extension)
    std::vector<int8_t> pcmData; // 8-bit signed PCM

    PT4Sample() {
        std::memset(name, 0, sizeof(name));
        length = 0;
        finetune = 0;
        volume = 64;
        loopStart = 0;
        loopLength = 2;
        hasDyn = false;
    }

    bool hasLoop() const {
        return loopLength > 2;
    }
};

// Period table for 3 octaves (C-1 to B-3) with 16 finetunes (-8 to +7)
// Matches Amiga PAL ProTracker standard tuning
extern const uint16_t pt4_period_table[16][36];

// Note names of the notes 1..120: "C-1", "C#1", ... "B-3" for the classic octaves, "C-0" below, "C-4" ... "B-6"
// above, and lower case ("c-1", "c#2", ...) for the octaves -1, -2 and -3 under C-0.
// Entries 1..120 switch between sharp / flat names (setup ACCIDENTAL, see pt4_build_note_names).
extern const char* pt4_note_names[PT4_NOTE_MAX + 1];
void pt4_build_note_names(bool flats);
// Octave number (Amiga numbering, C-1 = octave 1, may be negative) and semitone (0 = C) of a note 1..120
inline int pt4_note_octave(int note) { return (note - 1) / 12 - 3; }
inline int pt4_note_semi(int note) { return (note - 1) % 12; }
inline bool pt4_note_is_amiga(int note) { return note >= PT4_NOTE_C1 && note <= PT4_NOTE_B3; }
// Moves a note by whole octaves into the classic range 49..84 (0 stays 0)
int pt4_note_fold(int note);

// Converts a raw Amiga period value (e.g. 856, 428, 214) to the nearest classic note (49..84)
int pt4_period_to_note(uint16_t period, int finetune = 0);
// Any period (also the NOTES EXT range 57..1712 and the XM octaves) to the nearest note 1..120
int pt4_period_to_note_ext(int period);
// Converts a note (49..84 only, else 0) and finetune to a period value
uint16_t pt4_note_to_period(int note, int finetune = 0);

#endif // PT4_TYPES_H
