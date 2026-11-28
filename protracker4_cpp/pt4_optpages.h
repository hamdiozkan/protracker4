#ifndef PT4_OPTPAGES_H
#define PT4_OPTPAGES_H

// Option pages 1..8 of the middle panel (EDIT OPTIONS, SAMPLE EDITOR, CHORD EDITOR, FILTER EDITOR,
// COMMENT / SONG OPTIONS, MOD2SAMPLE, PATTERN EDITOR, comment editor). Button geometry comes
// from pt4_opttables.h (generated from the original button tables dat_143C..dat_1443).
// Platform neutral: shared by the Windows and the Android port.

#include "pt4_graphics.h"
#include "pt4_tracker.h"
#include "pt4_sampleops.h"
#include <functional>
#include <string>
#include <vector>

struct PT4OptHost {
    std::function<void(const std::string&)> status;
    std::function<void(const std::string&, std::function<void(bool)>)> confirm; // yes / no requester
    std::function<void(int)> sampleChanged;            // sample data / slots were modified
    std::function<bool(uint32_t&, uint32_t&)> samplerSel; // sampler range in bytes, false = none
    std::function<void()> stopAudio;
    std::function<bool()> timingVBL;
    std::function<void(int)> vst;
    std::function<std::string(int)> vstName;
    std::function<bool()> pianoOpen;
    std::function<void()> togglePiano;
};

class PT4OptPages {
public:
    PT4OptPages(PT4Graphics& gfx, PT4Tracker& tracker, PT4OptHost host);

    int page() const { return m_page; }
    void setPage(int p) { m_page = p; cancelEdit(); }

    // draws the dynamic values / labels of the current page on top of the page bitmap
    void render();

    // mouse (panel coordinates 0..639 / 0..137)
    bool mouseDown(int x, int y, bool right);
    void mouseMove(int x, int y);
    void mouseUp();
    void tick();                 // call once per frame (auto repeat)

    // keyboard / text entry
    bool editing() const { return m_edit.active; }
    bool onChar(char ch);        // printable characters
    bool onKey(int vk);          // Enter, Esc, Backspace, Up, Down ... true if consumed
    void onNoteKey(int note);    // piano key while a chord note slot is armed (0 = C-1)
    bool wantsNoteKeys() const { return m_page == 3 && m_chordArmed >= 0; }

    // ---- state used by the rest of the program ----
    bool recHold = false;
    bool sampleMulti = false;     // page 1 SAMPLE: Single/Multi
    bool recordSong = false;      // RECORD: Pattern/Song
    bool playNoteMulti = false;   // PLAYNOTE: Single/Multi
    bool splitMode = false;       // SPLIT / NOSPLIT
    int multi[4] = { 1, 2, 3, 4 };

    // song information (page 5) sidecar, <module>.pt4info
    static bool saveInfo(const PT4SongInfo& info, const std::string& modulePath);
    static bool loadInfo(PT4SongInfo& info, const std::string& modulePath);

private:
    struct Edit {
        bool active = false;
        int page = 0, id = 0;
        std::string text;
        size_t maxLen = 0;
        bool numeric = false;
        int x = 0, y = 0;
    };

    PT4Graphics& m_gfx;
    PT4Tracker& m_tr;
    PT4OptHost m_host;
    int m_page = 1;
    Edit m_edit;

    // press / repeat
    int m_heldId = 0, m_heldPage = 0, m_heldTicks = 0;
    bool m_heldRight = false, m_heldRep = false;
    bool m_dragCurve = false;
    int m_repCount = 0;

    // page 2
    int m_from = 1, m_to = 2, m_pos = 0, m_mod = 0, m_volPct = 100, m_scope = 2; // scope: 0 track 1 pattern 2 sample
    bool m_clip = true;
    // page 3
    int m_chFrom = 1, m_chTo = 2, m_chCount = 4;
    int m_chNotes[7] = { 13, 17, 20, 25, 0, 0, 0 };
    bool m_chAdjust = true;
    int m_chordArmed = -1;
    // page 4
    PT4Ops::FilterParams m_fp;
    bool m_tryActive = false;
    int m_tryIdx = 0;
    PT4Ops::Pcm m_tryBackup;
    PT4Sample m_trySample;
    // page 5
    std::string m_version = "4.1";
    // page 6
    int m_m2Note = 25, m_m2Pattern = 0, m_m2Start = 0, m_m2End = 63, m_m2Sample = 1, m_m2Tempo = 125;
    // page 7
    int m_p7Scope = 0;
    // page 8 (comment editor)
    int m_cmtLine = 0;

    const struct PT4OptBtn* table(int page, int& n) const;
    int hit(int page, int x, int y, bool& rep) const;
    bool dispatch(int page, int id, bool right, int px, int py); // returns true = auto repeat
    bool page1(int id, bool right, int px);
    bool page2(int id, bool right);
    bool page3(int id, bool right);
    bool page4(int id, bool right, int px, int py);
    bool page5(int id, bool right);
    bool page6(int id, bool right);
    bool page7(int id, bool right);
    bool page8(int id, bool right, int py);

    void startEdit(int id, int x, int y, size_t maxLen, bool numeric, const std::string& init);
    void cancelEdit() { m_edit.active = false; }
    void finishEdit(bool commit);
    void applyEdit(int page, int id, const std::string& text);

    void renderPage1(); void renderPage2(); void renderPage3(); void renderPage4();
    void renderPage5(); void renderPage6(); void renderPage7(); void renderPage8();
    void txt(int x, int y, const std::string& s);
    void num(int x, int y, int v, int digits);
    void editBox(int id, int x, int y, size_t chars);

    void curSampleRange(PT4Sample& s, PT4Ops::Ctx& c);
    void commit(int idx);
    void applyPage2Op(int id, bool right);
    void doMakeChord();
    void doFilter(bool tryIt);
    void doMixIt();
    void clampFromTo();
    static int stepFor(int base, int count);
    void setStatus(const std::string& s) { if (m_host.status) m_host.status(s); }
};

#endif
