#ifndef PT4_SETUP_H
#define PT4_SETUP_H

// SETUP / SYSTEM screens: the option gadgets of the original setup.asm / setup41.asm
// (gadget rectangles from setup41_layout.i, see pt4_setuptables.h). This class owns the
// settings, their texts and the click handling of all gadgets that are plain settings.
// Gadgets that need the UI (palette editor, tempo, volume, ...) stay in PT4UI.
// Setup state and audio/editor configuration.

#include "pt4_graphics.h"
#include "pt4_tracker.h"
#include "pt4_setuptables.h"
#include <functional>
#include <string>
#include <vector>
#include <utility>

struct PT4SetupHost {
    std::function<void(const std::string&)> status;
    std::function<void(const std::string&, std::function<void(bool)>)> confirm;
    std::function<void(const std::string&, const std::string&, size_t, bool, std::function<void(const std::string&)>)> prompt; // title, init, maxLen, numeric
    std::function<void()> changed;                       // a setting with a visible effect changed
    std::function<std::string(int)> sysInfo;             // hardware text, see PT4Setup::renderSystem
    std::function<void()> printSong;
    std::function<void()> selectAudioDriver;
    std::function<std::string()> audioModeName;
};

class PT4Setup {
public:
    PT4Setup(PT4Graphics& gfx, PT4Tracker& tracker, PT4SetupHost host);

    // gadget hit test: returns the gadget id or 0 (page 0 = SETUP, 1 = SYSTEM)
    int hit(int page, int x, int y, bool& rep) const;
    // handles gadgets that are plain settings; returns false if the id is not one of them
    bool click(int page, int id, bool right, int x = 0, int y = 0);
    // draws the value texts that belong to this class on top of the page bitmap
    void render(int page);

    // keyboard split table (SETUP page, right of CLEAR): maps a note to (sample, note)
    bool mapNote(int note, int& sample, int& outNote) const;

    // ---- settings ----
    int dmaWait = 0, plstSpeed = 0;          // 0..9999
    bool raster = false, lchars = false;
    bool notesExt = false, pattern100 = false;
    int keyb = 0;                             // 0 USA, 1 GER, 2 EXT
    bool flats = false;                       // ACCIDENTAL: '#' / 'b'
    bool split = false, transDel = false;
    int vuMeter = 1;                          // 0 none, 1 fake, 2 real
    bool blankZero = false, showDec = false;
    int scope = 1;                            // 0 none .. 5, see scopeName()
    bool softInt = false, loadKeep = false;
    int tuneNote = 24, tuneVol = 64;          // tune tone: note index 0..35, volume 0..64
    int xeff = 0;                             // XEFF counter 0..100
    int cfgSlot = 0;
    uint8_t tune[4][3] = {};                  // sample, key from, note from
    // SYSTEM page
    int design = 0, ntsc = 0, laced = 0, aspect = 0, fps = 0, rows = 0, rtgMode = 0;
    bool noMod = false, noDate = false, undynIff = false, undynMod = false;
    int pack = 0, xpk = 0, ppEff = 2, font = 0;
    bool override_ = false, noSamples = false, showDirs = true, loadLoop = true;
    bool autoDir = false, autoExit = false, multiCache = false, cutToBuff = true;
    std::string prtField = "SONG.TXT";

    bool save(const std::string& path) const;
    bool load(const std::string& path);
    void reset();

    static const char* scopeName(int m);
    static void applyFlatNames(bool flats);

private:
    PT4Graphics& m_gfx;
    PT4Tracker& m_tr;
    PT4SetupHost m_host;

    void txt(const PT4SetupPos& p, const std::string& s);
    void say(const std::string& s) { if (m_host.status) m_host.status(s); }
    void toggle(bool& b, const char* name);
    void cycle(int& v, int n, bool right, const char* name, const char* const* names = nullptr);
    void tuneClick(int x, int y);
    void stepNum(int& v, int delta, int maxv) { v += delta; if (v < 0) v = 0; if (v > maxv) v = maxv; }
};

#endif
