#ifndef PT4_TRACKER_H
#define PT4_TRACKER_H

#include "pt4_types.h"
#include "libpt4/include/pt4.h"
#include <string>
#include <vector>
#include <algorithm>
#include <functional>
#include <memory>

namespace pt4x { struct Song; class Mixer; }

enum PT4PlayState {
    PT4_STATE_STOPPED,
    PT4_STATE_PLAY_SONG,
    PT4_STATE_PLAY_PATTERN
};

// Scope of the pattern editor option page (page 7): what CUT / COPY / PASTE / CLEAR ... act on
enum PT4EditScope {
    PT4_SCOPE_TRACK = 0,
    PT4_SCOPE_PATTERN = 1,
    PT4_SCOPE_COMMANDS = 2,
    PT4_SCOPE_BLOCK = 3
};

// Which parts of a cell an edit touches
enum {
    PT4_MASK_NOTE = 1,   // note + sample number
    PT4_MASK_FX = 2,     // effect command + parameter
    PT4_MASK_ALL = 3
};

// A rectangle of cells inside one pattern
struct PT4Rect {
    int pat = 0;
    int row0 = 0, row1 = PT4_PATTERN_ROWS - 1; // inclusive
    int ch0 = 0, ch1 = 0;                       // inclusive
    int mask = PT4_MASK_ALL;
};

// Clipboard for pattern data
struct PT4Clip {
    int rows = 0;
    int chans = 0;
    int mask = PT4_MASK_ALL;
    std::vector<PT4Cell> cells; // rows * chans
    bool valid() const { return rows > 0 && chans > 0; }
    void reset() { rows = 0; chans = 0; cells.clear(); }
};

// Song information (page 5 "COMMENT / SONG OPTIONS" and the INFO screen)
struct PT4SongInfo {
    std::string author;     // up to 26 chars
    std::string created;    // "27-NOV-26 12:30"
    std::string comment[9]; // 9 lines of 40 chars (comment editor, option page 8)
    bool hasData() const {
        if (!author.empty() || !created.empty()) return true;
        for (const auto& l : comment) if (!l.empty()) return true;
        return false;
    }
};

class PT4Tracker {
public:
    PT4Tracker();
    ~PT4Tracker();

    void newSong(int channels = 4);
    bool loadModule(const std::string& filepath);
    bool loadModuleFromMemory(const void* data, size_t size);
    bool saveModule(const std::string& filepath);

    // Serialises the song as a standard ProTracker module (M.K., nCHN, nnCH ...).
    // patternOnly: a one pattern song (order 0 = pattern), used for "play pattern".
    // playback: adds the metronome hits (never used for saving).
    // playback: metronome hits are baked in; allowExt: notes outside C-1..B-3 stay (extended note module for the
    // replayer only). Without allowExt (file saving) such notes are folded by octaves; foldedNotes gets their count.
    void serializeModule(std::vector<uint8_t>& out, bool patternOnly = false, int onlyPattern = 0, bool playback = false, bool allowExt = false, int* foldedNotes = nullptr) const;
    int lastSaveFolded() const { return m_lastFolded; }   // notes folded by the last saveModule()

    // Metronome (option page 1): every "interval" rows the track "channel" plays "sample" at C-3.
    // interval 0 = off. Same behaviour as pt_RpMetronome in the original replayer.
    void setMetronome(int interval, int channel, int sample) {
        m_metroInterval = std::max(0, std::min(64, interval));
        m_metroChannel = std::max(0, channel);
        m_metroSample = std::max(1, std::min(31, sample));
    }
    int metroInterval() const { return m_metroInterval; }
    int metroChannel() const { return m_metroChannel; }
    int metroSample() const { return m_metroSample; }
    // pattern-only copy of the song: first cell of the order list used by MOD2SAMPLE etc.
    void setRestartPos(int p) { m_restartPos = p; }

    // Playback control
    void playSong();
    void playPattern();
    void stop();
    PT4PlayState getPlayState() const { return m_playState; }

    // Navigation
    void setOrder(int order);
    void setRow(int row);
    void setChannel(int chan);
    void setDigit(int digit);
    void prevOrder();
    void nextOrder();
    void prevPattern();
    void nextPattern();

    // Editor actions
    void toggleEditMode();
    bool isEditMode() const { return m_editMode; }
    void setEditMode(bool edit) { m_editMode = edit; }

    void inputNoteKey(int noteOffset); // 0 = C, 1 = C#, 2 = D, etc.
    void inputHexDigit(uint8_t val);
    void deleteCurrent();
    void insertRow();
    void deleteRow();

    // ---- CLEAR requester: TRACK / PATTERN / SONG / INSTRUMENTS / ALL ----
    void clearTrack();          // current track of the current pattern
    void clearPattern();        // current pattern
    void clearSong();           // all patterns + order list (samples stay)
    void clearInstruments();    // all samples (song stays)
    void clearAll();            // everything, a new empty song

    // ---- Pattern editor option page (page 7) ----
    PT4Rect scopeRect(PT4EditScope scope) const;
    void scopeCopy(PT4EditScope scope);
    void scopeCut(PT4EditScope scope);
    void scopePaste(PT4EditScope scope);
    void scopeClear(PT4EditScope scope);
    void scopeInsert(PT4EditScope scope);   // insert an empty row at the cursor row
    void scopeDelete(PT4EditScope scope);   // delete the row at the cursor row
    void scopeFlip(PT4EditScope scope);
    void scopeScroll(PT4EditScope scope, bool up, bool rotate);
    // semitones +/-; onlySample = 0: all notes, else only cells using that sample
    void scopeTranspose(PT4EditScope scope, int semitones, int onlySample);
    bool hasClip() const { return m_clip.valid(); }
    const PT4Clip& clip() const { return m_clip; }
    // block marks (Ctrl+B / page 7 scope BLOCK)
    void markBlockStart() { m_blockStart = m_curRow; if (m_blockEnd < m_blockStart) m_blockEnd = m_blockStart; }
    void markBlockEnd() { m_blockEnd = m_curRow; if (m_blockStart > m_blockEnd) m_blockStart = m_blockEnd; }
    int getBlockStart() const { return m_blockStart; }
    int getBlockEnd() const { return m_blockEnd; }

    // ---- Sample editor option page (page 2) ----
    // Replace use of sample "from" by "to" (copy=true) or swap them (copy=false) inside the rect
    void sampleUseReplace(const PT4Rect& r, int from, int to, bool swap);
    void sampleUseDelete(const PT4Rect& r, int sample);
    // whole song versions
    void sampleUseReplaceSong(int from, int to, bool swap);
    void sampleUseDeleteSong(int sample);
    void sampleSwapSlots(int a, int b);
    void sampleCopySlot(int from, int to);
    void sampleClear(int idx);
    int  firstFreeSample() const;
    int  highestUsedPattern() const;

    // Sample selection
    void selectSample(int smp);
    int getSelectedSampleIndex() const { return m_selectedSample; }
    PT4Sample& getSelectedSample() { return m_samples[m_selectedSample]; }
    const PT4Sample& getSelectedSample() const { return m_samples[m_selectedSample]; }
    PT4Sample& sampleAt(int idx) { return m_samples[(idx >= 0 && idx < PT4_MAX_SAMPLES) ? idx : 0]; }
    const PT4Sample& getSample(int idx) const {
        if (idx >= 0 && idx < PT4_MAX_SAMPLES) return m_samples[idx];
        return m_samples[0];
    }

    void insertOrder() {
        if (m_songLength < PT4_MAX_ORDERS) {
            for (int i = m_songLength; i > m_curOrder; --i) {
                m_orders[i] = m_orders[i - 1];
            }
            m_songLength++;
        }
    }
    void deleteOrder() {
        if (m_songLength > 1) {
            for (int i = m_curOrder; i < m_songLength - 1; ++i) {
                m_orders[i] = m_orders[i + 1];
            }
            m_songLength--;
            if (m_curOrder >= m_songLength) m_curOrder = m_songLength - 1;
        }
    }

    // Octave
    void setOctave(int oct);
    int getOctave() const { return m_octave; }

    // Edit step options
    int getEditDir() const { return m_editDir; }
    void setEditDir(int dir) { m_editDir = dir; }
    bool getInsertMode() const { return m_insertMode; }
    void setInsertMode(bool ins) { m_insertMode = ins; }
    int getMultiStep() const { return m_multiStep; }
    void setMultiStep(int m) { m_multiStep = m < 0 ? 0 : (m > 32 ? 32 : m); }
    int getQuantizeStep() const { return m_quantizeStep; }
    void setQuantizeStep(int q) { m_quantizeStep = q; }

    // Song properties
    const std::string& getSongName() const { return m_songName; }
    void setSongName(const std::string& name);
    PT4SongInfo& songInfo() { return m_info; }
    const PT4SongInfo& songInfo() const { return m_info; }

    int getSongLength() const { return m_songLength; }
    void setSongLength(int len);

    int getNumChannels() const { return m_numChannels; }
    void setNumChannels(int channels);
    void cycleNumChannels();
    int getNumOrders() const { return m_songLength; }
    int getNumPatterns() const { return (int)m_patterns.size(); }

    int getCurrentOrder() const { return m_curOrder; }
    int getCurrentPattern() const;
    int getCurrentRow() const { return m_curRow; }
    int getCurrentChannel() const { return m_curChannel; }
    int getCurrentDigit() const { return m_curDigit; }

    uint8_t getOrder(int idx) const { return (idx >= 0 && idx < PT4_MAX_ORDERS) ? m_orders[idx] : 0; }
    void setOrderPattern(int idx, uint8_t pat) { if (idx >= 0 && idx < PT4_MAX_ORDERS) m_orders[idx] = pat; }
    // make sure pattern "pat" exists (appends empty ones)
    void ensurePattern(int pat);
    const std::string& getFormatTag() const { return m_formatTag; }

    int getTempo() const { return m_tempo; }
    void setTempo(int tempo);

    int getSpeed() const { return m_speed; }
    void setSpeed(int speed);

    // XM / S3M / IT playback that ProTracker has no effect for: envelopes, tremor, global volume.
    // tremorStyle 0 = on x+1 / off y+1 (XM, S3M). 1 = on x / off y (IT).
    // slideStyle 0 = FT2 global slide (high nibble wins). 1 = IT (low nibble wins, range 0..128).
    void beginModern(uint8_t gvol, uint8_t tremorStyle, uint8_t slideStyle);
    void addEnvelope(const PT4Env& env);
    void clearModern();

    // Cell accessor
    PT4Cell& getCell(int pattern, int row, int chan);
    const PT4Cell& getCell(int pattern, int row, int chan) const;

    // ---- libpt4 song used by the audio engine ----
    // The model (patterns, samples, orders) is the master; the libpt4 song is rebuilt from it.
    pt4_song* getLibpt4Song() const { return m_libpt4Song; }
    // Detects edits made through the references handed out above (hash of the model).
    // Returns true if the model changed since the libpt4 song was built.
    bool checkModified();
    bool isModified() const { return m_modified; }
    // Serialises the model and opens a new libpt4 song. The old one is closed: detach it from
    // the audio engine first! Returns false if libpt4 refused the module.
    bool rebuildLibpt4Song(bool patternOnly = false);
    bool isSongPatternOnly() const { return m_songPatternOnly; }
    // called right before a libpt4 song is closed (the audio engine must let go of it)
    void setDetachCallback(std::function<void()> fn) { m_onDetach = fn; }
    // keyboard split: maps a typed note (1..36) to (sample, note); returns false = unchanged
    void setNoteMapper(std::function<bool(int, int&, int&)> fn) { m_noteMapper = fn; }
    // true if the song differs from the last load / save (call checkModified() first)
    bool isSongChanged() const { return m_lastHash != m_savedHash; }
    void clearSongChanged() { m_savedHash = m_lastHash; }

    // Sync with audio engine playback position
    void syncPosition(int order, int row);
    // XM/IT patterns can be longer than 64 rows: the display pattern shows one 64-row page of it.
    // extRowBase() is the first real row of the page shown for this pattern (0, 64, 128 ..),
    // extPatternRows() the real length of the pattern (64 for MOD/S3M).
    int extRowBase(int pattern) const { return (m_extSong && pattern == m_extPagePat) ? m_extPage * PT4_PATTERN_ROWS : 0; }
    int extPatternRows(int pattern) const;

    // Raw memory buffer of current loaded file (for re-opening or inspecting)
    const std::vector<uint8_t>& getLoadedBytes() const { return m_rawBytes; }

    // Extended module engine integration (used for XM, S3M, IT; MOD keeps libpt4)
    void setExtSong(std::shared_ptr<pt4x::Song> song);
    void clearExtSong();
    bool hasExtSong() const { return m_extSong != nullptr && m_extMixer != nullptr; }
    std::shared_ptr<pt4x::Song> getExtSong() const { return m_extSong; }
    std::shared_ptr<pt4x::Mixer> getExtMixer() const { return m_extMixer; }

private:
    uint64_t computeHash() const;
    void copyRect(const PT4Rect& r, PT4Clip& clip) const;
    void clearRectCells(const PT4Rect& r);
    void pasteClip(const PT4Clip& clip, int pat, int row, int ch, int maskOverride = -1);

    std::string m_songName;
    PT4SongInfo m_info;
    int m_numChannels;
    int m_songLength;
    int m_restartPos;
    uint8_t m_orders[PT4_MAX_ORDERS];
    std::string m_formatTag;

    std::vector<PT4Pattern> m_patterns;
    PT4Sample m_samples[PT4_MAX_SAMPLES];
    bool m_modern = false;
    uint8_t m_gvol = 64, m_tremorStyle = 0, m_slideStyle = 0;
    std::vector<PT4Env> m_envs;

    int m_curOrder;
    int m_curRow;
    int m_curChannel;
    int m_curDigit; // 0 note, 1-2 sample, 3-4 volume, 5 effect, 6-7 param.

    int m_selectedSample; // 1..63
    int m_octave;         // -3..6 (1 = C-1 row of the classic octaves)
    int m_lastFolded = 0;
    int m_tempo;          // 32..255
    int m_speed;          // 1..32

    bool m_editMode;
    int m_editDir;
    bool m_insertMode;
    int m_quantizeStep;
    int m_extPagePat = -1;   // display pattern that shows a page other than the first
    int m_extPage = 0;
    void fillExtPage(int pattern, int page);   // copy 64 rows of the XM/IT pattern into the display pattern
    void showExtPage(int pattern, int page);   // the same, keeping the modified / built state
    int m_multiStep = 0;   // MULTI: 0 = default step, 1..32 = steps (rows for DOWN/UP, tracks for RIGHT) after a note entry
    PT4PlayState m_playState;

    PT4Clip m_clip;
    int m_blockStart;
    int m_blockEnd;

    std::vector<uint8_t> m_rawBytes;
    pt4_song* m_libpt4Song;
    std::shared_ptr<pt4x::Song> m_extSong;
    std::shared_ptr<pt4x::Mixer> m_extMixer;
    uint64_t m_builtHash;
    uint64_t m_savedHash;
    uint64_t m_lastHash;
    bool m_modified;
    bool m_songPatternOnly;
    std::function<void()> m_onDetach;
    std::function<bool(int, int&, int&)> m_noteMapper;
    int m_metroInterval = 0;
    int m_metroChannel = 0;
    int m_metroSample = 31;
};

#endif // PT4_TRACKER_H
