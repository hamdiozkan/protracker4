#pragma once
// One song model for ProTracker MOD, XM XM, Scream Tracker 3 S3M
// and Impulse Tracker IT. Notes are 1-based from C-0 (49 = C-4). 0 is empty,
// 254 is note-off, 255 is note-cut.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace pt4x {

enum Fx : uint8_t {
    FX_NONE = 0,
    FX_ARP,
    FX_PORTA_UP,
    FX_PORTA_DN,
    FX_TONE,
    FX_VIB,
    FX_TONE_VOL,
    FX_VIB_VOL,
    FX_TREMOLO,
    FX_PAN,
    FX_OFFSET,
    FX_VOLSLIDE,
    FX_JUMP,
    FX_VOL,
    FX_BREAK,
    FX_SPEED,
    FX_TEMPO,
    FX_FINE_UP,
    FX_FINE_DN,
    FX_XFINE_UP,
    FX_XFINE_DN,
    FX_FINE_VOL_UP,
    FX_FINE_VOL_DN,
    FX_NOTE_CUT,
    FX_NOTE_DELAY,
    FX_PAT_DELAY,
    FX_RETRIG,
    FX_LOOP,
    FX_GLOBAL_VOL,
    FX_GVOL_SLIDE,
    FX_KEYOFF,
    FX_TREMOR,
    FX_VIB_WAVE,
    FX_TREM_WAVE,
    FX_FINE_DELAY,
};

struct Cell {
    uint8_t note = 0;
    uint8_t instrument = 0;
    uint8_t volume = 255; // 255 = no volume column, else 0..64
    uint8_t fx = FX_NONE;
    uint8_t param = 0;
    uint8_t vfx = FX_NONE; // volume-column command
    uint8_t vparam = 0;
    uint8_t show = 0; // effect letter 0..35 for the pattern display
    uint8_t showParam = 0;
    uint8_t hasFx = 0;
};

struct Sample {
    std::string name;
    std::vector<float> data; // mono, roughly -1..1
    int loopStart = 0;
    int loopEnd = 0;
    bool loop = false;
    bool pingpong = false;
    int relNote = 0;
    int finetune = 0; // -128..127, one semitone = 128
    int volume = 64;
    int pan = 32; // 0 left, 32 center, 64 right
    double c4freq = 8363.0; // playback rate of C-4
};

struct EnvPoint {
    int frame = 0;
    int value = 0; // 0..64
};

struct Envelope {
    bool on = false;
    bool sustain = false;
    bool loop = false;
    int sustainPoint = 0;
    int loopStart = 0;
    int loopEnd = 0;
    std::vector<EnvPoint> pts;
};

struct Instrument {
    std::string name;
    int sampleForNote[120];
    int noteMap[120]; // 0-based semitone to play, or -1 to keep the written note
    Envelope vol;
    Envelope pan;
    int fadeOut = 0; // 0..4095, subtracted from 65536 each tick after key off
    int vibSweep = 0;
    int vibDepth = 0;
    int vibRate = 0;
    // Set when this instrument is a VSTi. Empty path means a sample instrument.
    struct Plugin {
        std::string path;
        std::string name;
        uint8_t kind = 0; // 1 = VST2, 2 = VST3
        uint8_t cid[16]{};
        int outTrack = 0;
        std::vector<float> params;
        std::vector<uint8_t> chunk;
        bool on() const { return kind != 0 && !path.empty(); }
    } plugin;
    // SoundFont preset played by the sampler. The file stays on disk.
    struct Font {
        std::string path;
        std::string name;
        int preset = 0;
        int bank = 0;
        int program = 0;
        bool on() const { return !path.empty(); }
    } font;
    Instrument() {
        for (int i = 0; i < 120; ++i) {
            sampleForNote[i] = -1;
            noteMap[i] = -1;
        }
    }
};

// Insert effect for one track of one pattern. a/b/c are 0..100, one value per row.
struct FxLane {
    uint8_t type = 0;
    std::vector<uint8_t> a, b, c;
};

// One automated plugin parameter. 255 in the curve means "hold the saved value".
struct PlugAuto {
    uint8_t slot = 0;
    uint16_t param = 0;
    std::vector<uint8_t> curve;
};

// One mixer insert. patternOnly: the slot sounds only on patterns whose mask bit is set.
struct PlugSlot {
    std::string path;
    std::string name;
    uint8_t kind = 0;
    uint8_t patternOnly = 0;
    uint8_t cid[16]{};
    std::vector<float> params;
    std::vector<uint8_t> chunk;
    bool on() const { return kind != 0 && !path.empty(); }
};

struct MixStrip {
    float volume = 1;
    float pan = 0.5f;
    PlugSlot fx[4];
};

struct Pattern {
    int rows = 64;
    std::vector<Cell> cells;
    std::vector<FxLane> fx;
    std::vector<uint8_t> plugMask;
    std::vector<std::vector<PlugAuto>> plugAuto;
    static Pattern make(int rows, int channels);
    Cell& at(int row, int ch, int channels) { return cells[static_cast<size_t>(row * channels + ch)]; }
    const Cell& at(int row, int ch, int channels) const {
        return cells[static_cast<size_t>(row * channels + ch)];
    }
    FxLane& lane(int channel);
};

struct Song {
    std::string name;
    std::string format; // "MOD", "XM", "S3M", "IT" or "PT4X" for the empty song
    int channels = 10;
    int speed = 6;
    int bpm = 125;
    int length = 1;
    int restart = 0;
    int globalVolume = 64;
    bool linear = true;
    uint8_t order[256]{};
    uint8_t defaultPan[64]{};
    uint8_t panKnown[64]{};
    std::vector<Pattern> patterns;
    std::vector<Instrument> instruments;
    std::vector<Sample> samples;
    std::vector<MixStrip> strips;
    std::vector<PlugSlot> fxRack;
    std::vector<uint8_t> modRaw;

    static Song blank();
    void setChannels(int n);
    void ensureMixer();
    void setPatternRows(int pattern, int rows);
    void ensurePattern(int index);
    const Pattern* patternByOrder(int orderIndex) const;
};

// Reads the file and fills `out`. On failure `out` is left untouched and `error` explains why.
bool loadModule(const std::string& path, Song& out, std::string& error);

// Writes the song as a XM XM file.
bool saveModule(const std::string& path, const Song& song, std::string& error);

// True when the song carries plugins or mixer state that XM cannot store.
bool songWantsExt(const Song& song);

// XM when the song is plain, PT4X container otherwise.
bool saveProject(const std::string& path, const Song& song, std::string& error);

void noteText(int note, char out[4]);

// Writes the pattern effect column. show is 0..9 then A..Z, param is the two hex digits.
// st3 selects the S3M/IT command map; otherwise the XM/MOD map is used.
void writeCellEffect(Cell& cell, uint8_t show, uint8_t param, bool st3);

} // namespace pt4x
