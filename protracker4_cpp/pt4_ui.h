#ifndef PT4_UI_H
#define PT4_UI_H

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "pt4_graphics.h"
#include "pt4_tracker.h"
#include "pt4_audio.h"
#include "pt4_assets_data.h"
#include "pt4_optpages.h"
#include "pt4_setup.h"
#include "pt4_dsp.h"
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <mutex>
#include <atomic>
#include <deque>


enum PT4ScreenMode {
    SCREEN_TRACKER,
    SCREEN_HELP,
    SCREEN_ABOUT,
    SCREEN_SAMPLER,
    SCREEN_DISKOP,
    SCREEN_SETUP,
    SCREEN_PLST,
    SCREEN_INFO,
    SCREEN_PLAYLIST
};

enum PT4VisualizerMode {
    VIS_ANALYZER,
    VIS_8CH_SCOPES,
    VIS_8CH_BARS_LINES,
    VIS_LINE_SPECTRUM,
    VIS_STEREO_LINE
};

class PT4UI {
public:
    PT4UI(PT4Graphics& gfx, PT4Tracker& tracker, PT4Audio& audio);
    ~PT4UI();
    void setMiniPlayerState(bool mini, bool eqOpen, bool plOpen) {
        m_miniPlayerMode = mini;
        m_miniEqOpen = eqOpen;
        m_miniPlOpen = plOpen;
    }

    void update();
    void render();

    // Mouse input
    void onMouseDown(int x, int y, bool rightButton = false);
    void onMouseUp(int x, int y, bool rightButton = false);
    void onMouseMove(int x, int y);
    void onMouseWheel(int delta, int x = -1, int y = -1);

    // Keyboard input
    void onKeyDown(int vkCode, bool shift, bool ctrl, bool alt);
    void shiftKeyboardOctave(int delta);
    void changeTiming(int dSpeed, int dTempo);   // speed/tempo gadgets: display + the playing song
    void onKeyUp(int vkCode, int scanCode = 0);
    // physical key info of the next onKeyDown (Windows scan code, auto-repeat flag)
    void setKeyInfo(int scanCode, bool repeat) { m_keyScan = scanCode; m_keyRepeat = repeat; }
    void releaseAllNotes();                 // e.g. when the window loses focus
    bool isPianoOpen() const { return m_pianoOpen; }
    // direct multi-touch on the on-screen piano (touch screens): normalized finger coordinates 0..1.
    // return true when the finger belongs to the piano (play / slide = scroll / two fingers = pinch zoom)
    bool pianoTouchDown(int64_t fid, float nx, float ny);
    bool pianoTouchMove(int64_t fid, float nx, float ny);
    bool pianoTouchUp(int64_t fid);
    void onTextInput(char ch);

    // Screen mode
    void setScreenMode(PT4ScreenMode mode) { m_screenMode = mode; }
    PT4ScreenMode getScreenMode() const { return m_screenMode; }

    // Status message line
    void setStatusMessage(const std::string& msg);
    // call after a module was loaded (restores the .pt4info sidecar, remembers the path)
    void onModuleLoaded(const std::string& path);

    // Open module / sample file dialogs
    void openFileDialog(HWND hwnd);
    void loadSampleFileDialog();
    bool loadSampleFromFile(const std::string& filepath);
    bool shouldQuit() const { return m_quitRequested; }
    bool isInPatternArea(int x, int y) const {
        return m_screenMode != SCREEN_SAMPLER && !m_modal.type && !m_pathsDialogActive && !m_quitConfirmActive && !m_vstScanModal
            && !m_infoModal && !m_panel.active && x >= 0 && x < PT4_SCREEN_WIDTH - 16 && y >= 150 && y < 150 + patHeight();
    }

private:
    void renderTopPanel();
    void renderPatternEditor();
    void renderStatusLine();

    void renderHelpScreen();
    void renderAboutScreen();
    void renderSamplerScreen();
    void renderDiskOpScreen();
    void renderSetupScreen();
    void renderPlstScreen();
    void renderInfoScreen();
    void renderPosEditBox();
    void renderQuitConfirmDialog();
    void renderPathsDialog();
    // VST scan window (FT3 style): runs on its own thread, progress bar + file being tried + log
    void startVstScan();
    void renderVstScanModal();
    bool vstScanMouse(int x, int y);
    bool vstScanKey(int vkCode);

    // Visualizers in top panel
    void renderTopVisualizer();
    void renderClockAndSysInfo();
    void renderEditOptionsBox();
    void drawCycleRow(int x, int y, int w, int h, const char* label, const char* value, bool active = false);

    // Button dispatcher
    void handleButtonClick(int buttonId);
    void handleSamplerButtonClick(int buttonId);

    // Sample Editor Operations
    void samplerMaximize();
    void samplerNormalize();
    void samplerBoost();
    void samplerInvert();
    void samplerBackwards();
    void samplerCut();
    void samplerCopy();
    void samplerPaste();
    void samplerToggleLoop();
    void samplerSetLoopStart();
    void samplerSetLoopEnd();
    void samplerShowRange();
    void samplerZoomOut();
    void samplerShowAll();
    void samplerRangeAll();
    void samplerSeekZero();
    void samplerInterpolate();
    void samplerNormalDC();
    void samplerSwapBuf();
    void samplerNextSample();
    void samplerPlayRange();
    void samplerPlayFull();
    void samplerPlayDisplay();
    void samplerAuditionNote(int dir = 0);
    void samplerUpsample();
    void samplerDownsample();
    void samplerChangeVolume();
    void samplerTuneTone();

    PT4Graphics& m_gfx;
    PT4Tracker& m_tracker;
    PT4Audio& m_audio;

    PT4ScreenMode m_screenMode;
    PT4VisualizerMode m_visMode;
    int m_activeButtonId;
    int m_hoverButtonId;

    std::string m_statusMessage;
    int m_statusTimer;

    // Edit Options State
    int m_setupPage;
    int m_helpPage;
    bool m_posEditActive;
    bool m_quitConfirmActive;
    int m_setupSelectedColor;
    int m_setupThemePreset;
    int m_setupDraggingSlider;
    bool m_setupFilter;
    bool m_setupTimingVBL;
    int m_setupStereo;
    int m_infoScrollOffset;
    uint32_t m_themeUndo[4];
    uint32_t m_themeSlots[6][5]; // 6 customizable DEF1..DEF6 theme slots (4 UI colors + patternBg)
    void saveConfig();
    void loadConfig();
    // Option pages 1..8 (shared module)
    std::unique_ptr<PT4OptPages> m_opt;
    // SETUP / SYSTEM screens (shared module)
    std::unique_ptr<PT4Setup> m_setup;
    int m_palOp = 0;                       // armed palette operation: 1 copy, 2 swap, 3 spread
    int m_setupHeld = 0, m_setupHeldTicks = 0, m_setupHeldX = 0, m_setupHeldY = 0;
    bool m_setupHeldRight = false;
    void handleSetupGadget(int id, int x, int y, bool right);
    void setupPaletteAt(int id, int x, int y);
    void leaveSetup();
    std::string sysInfoText(int k);

    // ---- modal requesters: YES/NO, text / number prompt, menu (CLEAR) ----
    struct Modal {
        int type = 0; // 0 none, 1 confirm, 2 prompt, 3 menu
        std::string title;
        std::vector<std::string> items;
        std::string text;
        size_t maxLen = 0;
        bool numeric = false;
        bool fresh = false; // first typed character replaces the initial text
        std::function<void(int, const std::string&)> cb; // confirm: 1/0; prompt: 1 = OK; menu: item index or -1
    } m_modal;
    void openConfirm(const std::string& title, std::function<void(bool)> cb);
    void openPrompt(const std::string& title, const std::string& init, size_t maxLen, bool numeric,
                    std::function<void(const std::string&)> cb);
    void openMenu(const std::string& title, const std::vector<std::string>& items, std::function<void(int)> cb);
    void renderModal();
    bool modalMouse(int x, int y);
    bool modalKey(int vk);
    bool modalChar(char ch);
    void closeModal(int result);

    // ---- tracker <-> audio sync ----
    void afterInput();                   // detects model edits, live rebuild while playing
    bool prepareSong(bool patternOnly);  // (re)builds the libpt4 song if the model changed
    void startPlayback(int mode, bool record = false); // 0 song, 1 pattern, 2 continue
    void stopPlayback();
    void repairSong();
    void printSong();
    void doClear(int what);
    void applyAudioOptions();
    int m_heldButton = 0, m_heldTicks = 0, m_syncCounter = 0;
    // VST / SF2 host
    uint64_t m_vstHash = 0;
    std::string m_vstFolder;
    std::string m_sf2Folder;
    std::string m_generalSf2;
    void openVstMenu(int kind);
    void openVstPluginMenu(int kind);                       // external VST2 DLLs (Windows)
    void openSynthMenu(int sample);                         // built-in synth presets
    void openSf2FileMenu(int sample);                       // finds .sf2 files
    void openSf2PresetMenu(const std::string& file, int sample);
    void openGeneralSf2Picker();                            // picks the General SF2 file
    void applyGeneralSf2Change(const std::string& oldSf2);  // immediately swaps active SF2 slots
    std::vector<std::string> scanSf2Files() const;
    bool loadAnySongFile(const std::string& fullPath);      // .mod / .xmod / .xm / .mid
    bool saveAnySongFile(const std::string& fullPath);      // .mod (auto-bake) / .xmod / .xm / .mid / .wav
    void openBuiltinFxMenu(int track);
    void openProcParamMenu(bool fx, int idx, int page);     // opens the slider panel of a built-in processor
    struct ProcPanel {
        bool active = false, fx = false; int idx = 0, drag = -1;
        std::string title;
        std::vector<std::string> names, texts; std::vector<float> vals;
        std::shared_ptr<PT4Proc> disp;   // only used to format the value texts
        // SF2 instrument preset combo inside the settings panel
        bool isSf2 = false;
        std::string sf2File;
        std::vector<PT4Sf2Preset> sf2Presets;
        int sf2Cur = 0;
    } m_panel;
    void selectSf2PanelPreset(int presetIdx);
    void panelGeometry(int& x, int& y, int& w, int& h, int& cols, int& rowsPer) const;
    void renderProcPanel();
    bool procPanelMouse(int x, int y);        // true: consumed
    void procPanelSet(int i, int x);
public:
    bool isLiveKey(int vk, int scan) const;    // key is a piano / octave key (used for keys typed into plugin windows)
private:
    void assignInstrument(int sample, const std::string& path, const std::string& label);
    void assignFx(int track, const std::string& path, const std::string& label);
    void openPagedMenu(const std::string& title, const std::vector<std::string>& items, std::function<void(int)> cb, int page = 0);
    std::string m_modulePath;            // last loaded / saved module (for the .pt4info sidecar)

    // Track slider
    int m_sliderPos;
    bool m_sliderDragging;

    // Sample editor state
    int m_samplerCursorPos;
    int m_samplerSelStart;
    int m_samplerSelEnd;
    int m_samplerDispOffset;
    int m_samplerDispLength;
    int m_samplerAuditionNote; // 0..35 (24 = C-3)
    bool m_samplerSelecting;
    bool m_samplerDraggingLoopStart;
    bool m_samplerDraggingLoopEnd;
    std::vector<int8_t> m_sampleClipboard;
    PT4Sample m_samplerUndoSample;
    bool m_samplerHasUndo;

    // Disk Op file browsing
    std::vector<std::string> m_diskOpFiles;
    std::vector<bool> m_diskOpIsDir;
    // DISK OP catalog: VSTI/VSTFX, SF2, built-in synth and FX listed in the file list (as in FT3)
    struct DiskCatItem { std::string label, id, name; int kind = 0; }; // kind: 0 item, 1 folder, 2 back, 4 rescan, 5 none
    int m_diskCat = 0;          // 0 files, 1 VSTi, 2 VST FX, 3 SF2 files, 4 SF2 presets, 5 synth categories, 6 synth presets, 7 FX
    std::string m_diskCatArg;   // SF2 file / synth category of a sub list
    std::vector<DiskCatItem> m_diskCatItems;
    int m_diskVstTab = 1;       // last VST tab (1 VSTi, 2 VST FX)
    int m_diskVstCount[2] = { 0, 0 };
    int diskListTop() const;
    int diskVisibleRows() const;
    void diskOpenCatalog(int cat, const std::string& arg = "", bool keepPos = false);
    void diskCloseCatalog();
    void diskCatalogBack();
    void diskCatalogApply(int idx);
    void diskCatalogClick(int row, int x, bool right);
    void diskCatalogButton(int cat, bool right);
    int m_diskOpSelected;
    int m_diskOpScroll;
    std::string m_currentDir;
    std::string m_diskOpFileName;
    bool m_diskOpEditingFile;
    std::string m_defaultModPath;
    std::string m_defaultSmpPath;
    std::string m_trkPatDir;
    std::string m_radioDir;
    bool m_pathsDialogActive;
    struct VstScanUi {
        std::mutex mu;
        std::deque<std::string> lines;
        std::string current, summary;
        int added = 0, addedInst = 0, addedFx = 0, added32 = 0, addedVst3 = 0;
        std::string addedNames;
        std::atomic<int> index{0}, total{0};
        std::atomic<bool> finished{false};
    };
    std::shared_ptr<VstScanUi> m_vstScan;
    int m_presetTick = 0, m_marqueeTick = 0;
    std::string marquee(const std::string& s, int width) const;
    bool m_vstScanModal = false;
    int m_pathsEditField;
    void saveWavFile(const std::string& filepath);
    void saveDefaultPaths();
    // DISK OP (original dat_142E)
    int m_diskType = 1;                       // 0 WAV, 1 MODULE, 2 SONG, 3 TRACK, 4 SAMPLE, 5 PATTERN
    int m_diskModFormat = 0;                  // 0 ASK, 1 MOD, 2 XMOD, 3 XM, 4 S3M, 5 IT, 6 MID
    bool m_diskPacking = false, m_diskSampIff = false, m_diskModIff = false, m_diskHideInfo = false, m_diskShowAll = false;
    std::string m_diskMask[6];
    std::vector<std::pair<std::string, std::string>> m_devices; // label, path
    int m_diskHeld = 0, m_diskHeldTicks = 0;
    bool m_diskSbDrag = false;                // dragging the red list scrollbar knob
    int m_diskLastClick = -1, m_diskDblTimer = 0; // double click on ".."
    bool m_volDrag = false;                   // dragging the master volume slider
    void handleDiskGadget(int id, int x, int y, bool right);
    void diskScrollFromY(int y);
    void diskGoParent();
    void diskLoadSelected(int type);
    void diskLoadInstrument(int kind, bool remove);
    void diskDevicesMenu();
    void renderMasterSlider();
    void setMasterFromSliderY(int y);
    void diskLoadPath(const std::string& fullPath);
    void diskSave(int type);
    bool diskFilterOk(const std::string& name) const;
    void refreshDevices();
    // live play: PC keyboard (Renoise layout, physical keys) + on-screen piano
    struct LiveKey { int id; int s; int sample; bool vst; };
    std::vector<LiveKey> m_liveKeys;
    int m_keyScan = 0;
    bool m_keyRepeat = false;
    int m_mousePianoKey = -1;
    bool m_pianoOpen = false;
    float m_pianoZoom = 1.0f, m_pianoScroll = 0.0f, m_pianoVel = 0.0f; // key size factor, scroll (px), fling velocity
    struct PianoFinger { int64_t id; float x, y, startX, lastX; int key; bool pan; };
    std::vector<PianoFinger> m_pFingers;
    bool m_pPinch = false;
    float m_pDist0 = 1.0f, m_pZoom0 = 1.0f, m_pU0 = 0.0f, m_pMid0 = 0.0f; // pinch / two finger state
    void pianoClampScroll();
    void pianoBeginPinch();
    void pianoReleaseFinger(PianoFinger& f);
    int m_liveWarm = 0;
    void liveNoteOn(int id, int s);
    void liveNoteOff(int id);
    void renderPiano();
    int pianoKeyAt(int x, int y) const;       // piano key index 0..95 (36 = the pattern's C-1) or -1
    void collectPlayingKeys(bool* out, int nKeys) const;   // keys sounding now (selected sample / current track)
    static const int PT4_PIANO_GRIP = 5;  // grip band at the top of the piano: drag it to change the piano height
    int m_pianoH = 56;                // height of the piano (adjustable by dragging its grip), 44..150
    bool m_pianoHDrag = false; int m_pianoHDragOff = 0; int64_t m_pianoHDragFid = -1;
    int patHeight() const { return m_pianoOpen ? 208 - m_pianoH : 208; }
    int patRows() const { int r = patHeight() / 8; if ((r & 1) == 0) --r; return std::max(5, r); }
    bool pianoGripHit(int y) const { int top = PT4_SCREEN_HEIGHT - m_pianoH; return m_pianoOpen && y >= top - 10 && y < top + 7; }
    void pianoSetHeightFromY(int y) { m_pianoH = std::clamp(PT4_SCREEN_HEIGHT - (y - m_pianoHDragOff), 44, 150); }
    void pianoRecordNote(int s);
    // PLST = sample lister (original plst.asm, gadget table dat_143B)
    struct PlstEntry {
        std::string disk, name, path;
        uint32_t length = 0, loopStart = 0, loopLength = 2;
        int finetune = 0;
    };
    std::vector<PlstEntry> m_plst;
    int m_plstScroll = 0, m_plstSel = -1, m_plstSmpScroll = 0, m_plstHeld = 0, m_plstHeldTicks = 0;
    bool m_plstLoaded = false;
    std::string m_plstPath, m_plstDisk;
    void plstLoad();
    void plstSave();
    void plstPrint();
    void plstAddPath();
    void plstLoadEntry(int idx);
    void handlePlstGadget(int id, int x, int y, bool right);
    void renderPlstText();
    std::string m_baseDir;
    bool m_quitRequested = false;
    std::string cfgPath(const char* name) const;
    void requestQuit();
    int m_infoHeld = 0, m_infoHeldTicks = 0;
    std::string infoAuthor() const;
    bool m_infoModal = false;          // song info modal (DISK OP / SHOW INFO)
    bool m_infoSbDrag = false;
    int m_infoLastClick = -1, m_infoDblTimer = 0;
    std::string instrSlotName(int idx) const;
    void handleInfoClick(int x, int y, bool rightButton);
    void infoScrollFromY(int y);
    void infoRenameSlot(int sample);
    void renderInfoModal();
    void toggleDiskOp();
    std::string diskFreeText() const;
    void loadDefaultPaths();
    std::string browseFolderDialog(HWND owner, const char* title);
    void refreshDiskOpFiles();

    // Playlist & Radio
    struct PlaylistItem { std::string path, title; };
    std::vector<PlaylistItem> m_playlist;
    int m_playlistSel = -1;
    int m_playlistPlayingIdx = -1;
    int m_playlistScroll = 0;
    int m_playlistHeld = 0, m_playlistHeldTicks = 0;
    bool m_playlistLoaded = false;
    bool m_playlistMode = false;
    int m_playlistPlayType = 0; // 0: SEQ, 1: REPEAT, 2: RANDOM
    void playlistLoad();
    void playlistSave();
    void renderPlaylistScreen();
    void handlePlaylistClick(int x, int y, bool rightButton);
    void playlistAddFiles();
    void playlistPlayIndex(int idx);
    void playlistAdvance();
    void setPlaylistMode(bool on);
    void setRadioMode(bool on);

    bool m_radioMode = false;
    std::atomic<bool> m_radioBusy{false};
    std::mutex m_radioMutex;
    bool m_radioReady = false;
    std::vector<uint8_t> m_radioBytes;
    std::string m_radioFilename;
    std::string m_radioError;
    void radioNextTrack();
    void radioApplyReady();
    void startPlaybackInternal(int mode, bool record);
    int m_resumeOrder = 0;
    int m_resumeRow = 0;
    int m_resumeSpeed = 6, m_resumeTempo = 125;          // live timing at stop, for CONTINUE
    int m_playStartSpeed = 6, m_playStartTempo = 125;    // display values before play, shown again after stop

    bool m_miniPlayerMode = false;
    bool m_miniVolDrag = false;
    bool m_miniEqOpen = false;
    bool m_miniPlOpen = false;
    int m_miniEqPreset = 0;
    int m_miniEqDragBand = -1; // -1 none, 0 preamp, 1..10 bands
    int m_miniPlLastClick = -1;
    int m_miniPlDblTimer = 0;
    void syncMiniWindow(bool enterMini);
    void renderMiniPlayer();
    void renderMiniEqPanel(int ox);
    void renderMiniPlPanel(int ox);
    void handleMiniPlayerClick(int x, int y, bool rightButton);
    bool handleMiniEqClick(int ox, int x, int y);
    bool handleMiniPlClick(int ox, int x, int y, bool rightButton);
};


#endif // PT4_UI_H
