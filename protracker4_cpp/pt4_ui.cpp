#include "pt4_ui.h"
#include "pt4_disktable.h"
#include "pt4_vst.h"
#include "pt4_dsp.h"
#include "pt4_formats.h"
#include "pt4_xmixer.h"
#include <commdlg.h>
#include <shlobj.h>
#include <winhttp.h>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <ctime>
#include <thread>
#include <random>

namespace fs = std::filesystem;

static uint32_t pt4Ticks() {
    return (uint32_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

#define PT4_DEF_MOD_PATH "Modules"
#define PT4_DEF_SMP_PATH "Samples"

std::string PT4UI::cfgPath(const char* name) const {
    return m_baseDir.empty() ? std::string(name) : (m_baseDir + "/" + name);
}

PT4UI::PT4UI(PT4Graphics& gfx, PT4Tracker& tracker, PT4Audio& audio)
    : m_gfx(gfx)
    , m_tracker(tracker)
    , m_audio(audio)
    , m_screenMode(SCREEN_TRACKER)
    , m_visMode(VIS_ANALYZER)
    , m_activeButtonId(0)
    , m_hoverButtonId(0)
    , m_statusTimer(0)
    , m_setupPage(0)
    , m_helpPage(0)
    , m_posEditActive(false)
    , m_quitConfirmActive(false)
    , m_setupSelectedColor(2)
    , m_setupThemePreset(0)
    , m_setupDraggingSlider(-1)
    , m_setupFilter(false)
    , m_setupTimingVBL(false)
    , m_setupStereo(100)
    , m_infoScrollOffset(0)
    , m_sliderPos(0)
    , m_sliderDragging(false)
    , m_samplerCursorPos(0)
    , m_samplerSelStart(0)
    , m_samplerSelEnd(0)
    , m_samplerDispOffset(0)
    , m_samplerDispLength(0)
    , m_samplerAuditionNote(24)
    , m_samplerSelecting(false)
    , m_samplerDraggingLoopStart(false)
    , m_samplerDraggingLoopEnd(false)
    , m_samplerHasUndo(false)
    , m_diskOpSelected(0)
    , m_diskOpScroll(0)
    , m_currentDir(".")
    , m_diskOpFileName("NEW_SONG.MOD")
    , m_diskOpEditingFile(false)
    , m_defaultModPath(PT4_DEF_MOD_PATH)
    , m_defaultSmpPath(PT4_DEF_SMP_PATH)
    , m_pathsDialogActive(false)
    , m_pathsEditField(-1)
{
    m_statusMessage = "ALL RIGHT";
    {
        PT4OptHost host;
        host.status = [this](const std::string& s) { setStatusMessage(s); };
        host.confirm = [this](const std::string& t, std::function<void(bool)> cb) { openConfirm(t, cb); };
        host.sampleChanged = [this](int) { m_audio.stopPreview(); };
        host.samplerSel = [this](uint32_t& a, uint32_t& b) {
            if (m_samplerSelEnd > m_samplerSelStart) { a = (uint32_t)m_samplerSelStart; b = (uint32_t)m_samplerSelEnd; return true; }
            return false;
        };
        host.stopAudio = [this]() { m_audio.stopPreview(); };
        host.timingVBL = [this]() { return m_setupTimingVBL; };
        host.vst = [this](int k) { openVstMenu(k); };
        host.vstName = [this](int k) {
            std::string p = (k == 1) ? PT4Vst::get().instrument(m_tracker.getSelectedSampleIndex()) : PT4Vst::get().trackFx(m_tracker.getCurrentChannel());
            if (p.empty()) return p;
            if (pt4_is_internal(p)) return pt4_proc_name(p);
            return PT4Vst::get().nameOf(p);
        };
        host.pianoOpen = [this]() { return m_pianoOpen; };
        host.togglePiano = [this]() {
            if (m_pianoOpen) releaseAllNotes();
            m_pianoOpen = !m_pianoOpen;
            setStatusMessage(m_pianoOpen ? "PIANO KEYBOARD ON" : "PIANO KEYBOARD OFF");
        };
        m_opt = std::make_unique<PT4OptPages>(m_gfx, m_tracker, host);
        m_tracker.setDetachCallback([this]() { m_audio.setSong(nullptr); });
        PT4SetupHost sh;
        sh.status = [this](const std::string& s) { setStatusMessage(s); };
        sh.confirm = [this](const std::string& t, std::function<void(bool)> cb) { openConfirm(t, cb); };
        sh.prompt = [this](const std::string& t, const std::string& init, size_t maxLen, bool numeric, std::function<void(const std::string&)> cb) {
            openPrompt(t, init, maxLen, numeric, cb);
        };
        sh.changed = [this]() { };
        sh.sysInfo = [this](int k) { return sysInfoText(k); };
        sh.printSong = [this]() { printSong(); };
        sh.audioModeName = [this]() { return m_audio.getBackendShortName(); };
        sh.selectAudioDriver = [this]() {
            std::vector<std::string> items = {
                "WIN32 WAVEOUT",
                "DIRECTSOUND (DIRECTX)",
                "WASAPI (LOW LATENCY)"
            };
            auto asioDrvs = PT4Audio::listAsioDrivers();
            if (asioDrvs.empty()) {
                items.push_back("ASIO: (NO DRIVERS INSTALLED)");
            } else {
                for (const auto& d : asioDrvs) items.push_back("ASIO: " + d);
            }
            openMenu("AUDIO OUTPUT DRIVER", items, [this, asioDrvs](int idx) {
                PT4AudioBackend b = PT4AudioBackend::WaveOut;
                std::string asioName;
                if (idx == 0) b = PT4AudioBackend::WaveOut;
                else if (idx == 1) b = PT4AudioBackend::DirectSound;
                else if (idx == 2) b = PT4AudioBackend::Wasapi;
                else if (idx >= 3) {
                    if (asioDrvs.empty()) { setStatusMessage("NO 64-BIT ASIO DRIVERS FOUND"); return; }
                    b = PT4AudioBackend::Asio;
                    asioName = asioDrvs[(size_t)(idx - 3)];
                } else return;

                if (m_audio.switchBackend(b, asioName)) {
                    if (FILE* fp = fopen(cfgPath("pt4_audio.cfg").c_str(), "wb")) {
                        fprintf(fp, "%d\n%s\n", (int)b, asioName.c_str());
                        fclose(fp);
                    }
                    setStatusMessage("AUDIO: " + m_audio.getBackendDisplayName());
                } else {
                    std::string err = m_audio.getLastError();
                    setStatusMessage(err.empty() ? "AUDIO SWITCH FAILED" : err);
                }
            });
        };
        m_setup = std::make_unique<PT4Setup>(m_gfx, m_tracker, sh);
        m_tracker.setNoteMapper([this](int n, int& s, int& o) { return m_setup->mapNote(n, s, o); });
    }
    for (int p = 0; p < 6; ++p) {
        m_gfx.setThemePreset(p);
        for (int c = 0; c < 4; ++c) m_themeSlots[p][c] = m_gfx.getPaletteColor(c);
        m_themeSlots[p][4] = m_gfx.getPatternBg();
    }
    m_gfx.setThemePreset(0);
    loadConfig();
    loadDefaultPaths();
    playlistLoad();
    if (FILE* afp = fopen(cfgPath("pt4_audio.cfg").c_str(), "rb")) {
        char bLine[64] = {}, dLine[256] = {};
        if (fgets(bLine, sizeof(bLine), afp)) {
            int bi = atoi(bLine);
            if (fgets(dLine, sizeof(dLine), afp)) {
                size_t l = std::strlen(dLine);
                while (l > 0 && (dLine[l - 1] == '\n' || dLine[l - 1] == '\r')) dLine[--l] = 0;
            }
            if (bi > 0 && bi <= 3) m_audio.switchBackend((PT4AudioBackend)bi, dLine);
        }
        fclose(afp);
    }
    {
        std::error_code ec;
        if (fs::exists(m_defaultModPath, ec) && fs::is_directory(m_defaultModPath, ec)) {
            m_currentDir = fs::absolute(m_defaultModPath, ec).string();
        } else {
            m_currentDir = fs::current_path(ec).string();
        }
    }
    refreshDiskOpFiles();
}

void PT4UI::saveConfig() {
    if (m_setupThemePreset >= 0 && m_setupThemePreset < 6) {
        for (int c = 0; c < 4; ++c) m_themeSlots[m_setupThemePreset][c] = m_gfx.getPaletteColor(c);
        m_themeSlots[m_setupThemePreset][4] = m_gfx.getPatternBg();
    }
    FILE* fp = fopen(cfgPath("pt4_config.cfg").c_str(), "wb");
    if (fp) {
        uint32_t magic = 0x50543431U; // "PT41"
        fwrite(&magic, sizeof(uint32_t), 1, fp);
        int32_t activeSlot = m_setupThemePreset;
        fwrite(&activeSlot, sizeof(int32_t), 1, fp);
        fwrite(m_themeSlots, sizeof(uint32_t), 6 * 5, fp);
        int32_t vol = m_audio.getMasterVolume();
        int32_t stereo = m_setupStereo;
        int32_t flt = m_setupFilter ? 1 : 0;
        int32_t rSave = (m_opt && m_opt->radioSaveSongs) ? 1 : 0;
        fwrite(&vol, sizeof(int32_t), 1, fp);
        fwrite(&stereo, sizeof(int32_t), 1, fp);
        fwrite(&flt, sizeof(int32_t), 1, fp);
        fwrite(&rSave, sizeof(int32_t), 1, fp);
        int32_t eqEn = m_audio.isEqEnabled() ? 1 : 0;
        float eqPre = m_audio.getEqPreamp();
        float eqB[10];
        for (int i = 0; i < 10; ++i) eqB[i] = m_audio.getEqBand(i);
        fwrite(&eqEn, sizeof(int32_t), 1, fp);
        fwrite(&eqPre, sizeof(float), 1, fp);
        fwrite(eqB, sizeof(float), 10, fp);
        fclose(fp);
    }
    if (m_setup) m_setup->save(cfgPath("pt4_setup.cfg"));
}

void PT4UI::loadConfig() {
    if (m_setup) m_setup->load(cfgPath("pt4_setup.cfg"));
    FILE* fp = fopen(cfgPath("pt4_config.cfg").c_str(), "rb");
    if (!fp) return;
    uint32_t magic = 0;
    if (fread(&magic, sizeof(uint32_t), 1, fp) == 1 && magic == 0x50543431U) {
        int32_t activeSlot = 0;
        if (fread(&activeSlot, sizeof(int32_t), 1, fp) == 1 &&
            fread(m_themeSlots, sizeof(uint32_t), 6 * 5, fp) == 30) {
            m_setupThemePreset = std::clamp((int)activeSlot, 0, 5);
            for (int c = 0; c < 4; ++c) m_gfx.setPaletteColor(c, m_themeSlots[m_setupThemePreset][c]);
            m_gfx.setPatternBg(m_themeSlots[m_setupThemePreset][4]);
            int32_t vol = 64, stereo = 100, flt = 0, rSave = 0;
            if (fread(&vol, sizeof(int32_t), 1, fp) == 1) m_audio.setMasterVolume(vol);
            if (fread(&stereo, sizeof(int32_t), 1, fp) == 1) m_setupStereo = stereo;
            if (fread(&flt, sizeof(int32_t), 1, fp) == 1) m_setupFilter = (flt != 0);
            if (fread(&rSave, sizeof(int32_t), 1, fp) == 1 && m_opt) m_opt->radioSaveSongs = (rSave != 0);
            int32_t eqEn = 0;
            float eqPre = 0.0f;
            float eqB[10] = {};
            if (fread(&eqEn, sizeof(int32_t), 1, fp) == 1 &&
                fread(&eqPre, sizeof(float), 1, fp) == 1 &&
                fread(eqB, sizeof(float), 10, fp) == 10) {
                m_audio.setEqPreamp(eqPre);
                for (int i = 0; i < 10; ++i) m_audio.setEqBand(i, eqB[i]);
                m_audio.setEqEnabled(eqEn != 0);
            }
        }
    }
    fclose(fp);
}

PT4UI::~PT4UI() {
}

void PT4UI::setStatusMessage(const std::string& msg) {
    m_statusMessage = msg;
    m_statusTimer = 180;
}

// parent directory of dir ("" when dir is a root)
static std::string diskParentOf(const std::string& dir) {
    try {
        fs::path cur = fs::path(dir).lexically_normal();
        if (!cur.has_filename()) cur = cur.parent_path();   // strip a trailing separator
        fs::path par = cur.parent_path();
        if (par.empty() || par == cur) return "";
        return par.string();
    } catch (...) { return ""; }
}

void PT4UI::refreshDiskOpFiles() {
    m_diskCat = 0; m_diskCatArg.clear(); m_diskCatItems.clear(); // a directory listing ends the catalog
    m_diskOpFiles.clear();
    m_diskOpIsDir.clear();
    try {
        std::vector<std::string> dirs;
        std::vector<std::string> files;
        std::error_code ec;
        if (!fs::exists(m_currentDir, ec) || !fs::is_directory(m_currentDir, ec)) {
            if (fs::exists(m_defaultModPath, ec) && fs::is_directory(m_defaultModPath, ec)) m_currentDir = m_defaultModPath;
        }
        for (const auto& entry : fs::directory_iterator(m_currentDir, ec)) {
            if (ec) break;
            std::error_code e2;
            std::string name = entry.path().filename().string();
            if (entry.is_directory(e2)) {
                if (m_setup->showDirs && !(m_diskHideInfo && !name.empty() && name[0] == '.')) dirs.push_back(name);
            } else if (entry.is_regular_file(e2)) {
                std::string ext = entry.path().extension().string();
                std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
                bool isSmpExt = (ext == ".smp" || ext == ".wav" || ext == ".iff" || ext == ".8svx" || ext == ".aif" || ext == ".aiff" || ext == ".raw");
                if (m_setup->noSamples && isSmpExt) continue;
                if (diskFilterOk(name)) files.push_back(name);
            }
        }
        std::sort(dirs.begin(), dirs.end());
        std::sort(files.begin(), files.end());
        { // ".." (parent directory) is always the first entry of the list; double click = PARENT
            if (!diskParentOf(m_currentDir).empty()) {
                m_diskOpFiles.push_back("..");
                m_diskOpIsDir.push_back(true);
            }
        }
        for (const auto& d : dirs) {
            m_diskOpFiles.push_back(d);
            m_diskOpIsDir.push_back(true);
        }
        for (const auto& f : files) {
            m_diskOpFiles.push_back(f);
            m_diskOpIsDir.push_back(false);
        }
    } catch (...) {}
    if (m_diskOpSelected >= (int)m_diskOpFiles.size()) {
        m_diskOpSelected = 0;
    }
    if (m_diskOpScroll >= (int)m_diskOpFiles.size()) {
        m_diskOpScroll = 0;
    }
}

void PT4UI::saveDefaultPaths() {
    FILE* fp = fopen(cfgPath("pt4_paths.cfg").c_str(), "wb");
    if (!fp) return;
    fprintf(fp, "%s\n%s\n%s\n%s\n%s\n%s\n%s\n",
            m_defaultModPath.c_str(), m_defaultSmpPath.c_str(), m_vstFolder.c_str(),
            m_sf2Folder.c_str(), m_generalSf2.c_str(), m_radioDir.c_str(),
            m_trkPatDir.c_str());
    fclose(fp);
}

void PT4UI::loadDefaultPaths() {
    FILE* fp = fopen(cfgPath("pt4_paths.cfg").c_str(), "rb");
    if (!fp) return;
    auto rdLine = [&](std::string& dst, bool keepEmpty) {
        char buf[512] = "";
        if (fgets(buf, sizeof(buf), fp)) {
            std::string s(buf);
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
            if (keepEmpty || !s.empty()) dst = s;
        }
    };
    rdLine(m_defaultModPath, false);
    rdLine(m_defaultSmpPath, false);
    rdLine(m_vstFolder, true);
    if (!m_vstFolder.empty()) PT4Vst::get().setFolder(m_vstFolder);
    rdLine(m_sf2Folder, true);
    rdLine(m_generalSf2, true);
    rdLine(m_radioDir, true);
    rdLine(m_trkPatDir, true);
    fclose(fp);
}

std::string PT4UI::browseFolderDialog(HWND owner, const char* title) {
    char path[MAX_PATH] = "";
    BROWSEINFOA bi;
    std::memset(&bi, 0, sizeof(bi));
    bi.hwndOwner = owner;
    bi.lpszTitle = title;
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
    if (pidl) {
        if (SHGetPathFromIDListA(pidl, path)) {
            CoTaskMemFree(pidl);
            return std::string(path);
        }
        CoTaskMemFree(pidl);
    }
    return "";
}


void PT4UI::saveWavFile(const std::string& filepath) {
    pt4_song* song = m_tracker.getLibpt4Song();
    if (!song) {
        setStatusMessage("NO SONG TO RENDER");
        return;
    }

    bool wasPlaying = m_audio.isPlaying();
    if (wasPlaying) m_audio.pause();

    PT4Vst& v = PT4Vst::get();
    if (v.hasAssignments()) v.prepare(m_tracker);
    bool useVst = v.active();
    if (useVst) v.allNotesOff();

    pt4_set_rate(song, 48000);
    pt4_seek_ms(song, 0);

    std::vector<int16_t> pcmAll;
    const size_t chunkFrames = 1024;
    int16_t chunk[chunkFrames * 2];
    int prevOrd = 0;
    const size_t maxFrames = 48000 * 300; // cap 5 minutes

    while (pcmAll.size() / 2 < maxFrames) {
        size_t got = useVst ? v.render(song, chunk, chunkFrames, 48000)
                            : pt4_render_s16(song, chunk, chunkFrames, 48000);
        if (got == 0) break;
        pcmAll.insert(pcmAll.end(), chunk, chunk + got * 2);

        int ord = 0, row = 0;
        pt4_position(song, &ord, &row);
        if (ord < prevOrd && pcmAll.size() > 48000 * 2) {
            break; // completed one full song loop
        }
        prevOrd = ord;
    }
    if (useVst) v.allNotesOff();
    if (wasPlaying) m_audio.play();

    FILE* fp = fopen(filepath.c_str(), "wb");
    if (!fp) {
        setStatusMessage("WAV WRITE ERROR");
        return;
    }
    uint32_t dataBytes = (uint32_t)(pcmAll.size() * sizeof(int16_t));
    uint32_t riffSize = 36 + dataBytes;
    uint16_t audioFmt = 1, channels = 2, blockAlign = 4, bits = 16;
    uint32_t sampleRate = 48000, byteRate = 48000 * 4, fmtSize = 16;

    fwrite("RIFF", 1, 4, fp);
    fwrite(&riffSize, 4, 1, fp);
    fwrite("WAVEfmt ", 1, 8, fp);
    fwrite(&fmtSize, 4, 1, fp);
    fwrite(&audioFmt, 2, 1, fp);
    fwrite(&channels, 2, 1, fp);
    fwrite(&sampleRate, 4, 1, fp);
    fwrite(&byteRate, 4, 1, fp);
    fwrite(&blockAlign, 2, 1, fp);
    fwrite(&bits, 2, 1, fp);
    fwrite("data", 1, 4, fp);
    fwrite(&dataBytes, 4, 1, fp);
    if (!pcmAll.empty()) {
        fwrite(pcmAll.data(), sizeof(int16_t), pcmAll.size(), fp);
    }
    fclose(fp);

    pt4_seek_ms(song, 0);
    if (wasPlaying) m_audio.play();
    setStatusMessage("SAVED WAV FILE");
}

void PT4UI::update() {
    m_opt->tick();
    if (m_heldButton) { // auto repeat of the arrow buttons
        ++m_heldTicks;
        if (m_heldTicks > 12 && (m_heldTicks % 2) == 0) handleButtonClick(m_heldButton);
    }
    if (m_setupHeld && m_screenMode == SCREEN_SETUP && !m_modal.type) { // auto repeat of the setup arrows
        ++m_setupHeldTicks;
        if (m_setupHeldTicks > 12 && (m_setupHeldTicks % 2) == 0) handleSetupGadget(m_setupHeld, m_setupHeldX, m_setupHeldY, m_setupHeldRight);
    }
    if (m_infoDblTimer > 0) --m_infoDblTimer;
    if (m_miniPlDblTimer > 0) --m_miniPlDblTimer;
    m_audio.setLiveChannel(m_tracker.getCurrentChannel());   // live (piano) notes show on the cursor track only
    if (m_infoHeld && m_screenMode == SCREEN_INFO && !m_modal.type) {
        ++m_infoHeldTicks;
        if (m_infoHeldTicks > 10 && (m_infoHeldTicks % 2) == 0) m_infoScrollOffset = std::clamp(m_infoScrollOffset + m_infoHeld, 0, 52);
    }
    if (m_plstHeld && m_screenMode == SCREEN_PLST && !m_modal.type) {
        ++m_plstHeldTicks;
        if (m_plstHeldTicks > 8 && (m_plstHeldTicks % 2) == 0 && m_plstHeld >= 0x1c && m_plstHeld <= 0x1d) handlePlstGadget(m_plstHeld, 0, 0, false);
    }
    if (m_diskDblTimer > 0) --m_diskDblTimer;
    if (m_pFingers.empty() && std::fabs(m_pianoVel) > 0.4f) { // smooth fling after a one finger slide on the piano
        m_pianoScroll -= m_pianoVel;
        m_pianoVel *= 0.93f;
        float before = m_pianoScroll;
        pianoClampScroll();
        if (before != m_pianoScroll) m_pianoVel = 0.0f;
    } else if (m_pFingers.empty()) m_pianoVel = 0.0f;
    if (m_diskHeld && m_screenMode == SCREEN_DISKOP && !m_modal.type) { // auto repeat of the list scroll arrows
        ++m_diskHeldTicks;
        if (m_diskHeldTicks > 8 && (m_diskHeldTicks % 2) == 0 && (m_diskHeld == 0x20 || m_diskHeld == 0x22)) handleDiskGadget(m_diskHeld, 0, 0, false);
    }
    if (++m_liveWarm >= 20) { // load the instrument (VSTi / synth / SF2) of the selected sample in the background
        m_liveWarm = 0;
        int ss = m_tracker.getSelectedSampleIndex();
        if (!PT4Vst::get().instrument(ss).empty()) PT4Vst::get().ensureLive(ss);
    }
    if (++m_presetTick >= 30) { // preset names of the VSTis (also presets picked in the plugin window)
        m_presetTick = 0;
        PT4Vst::get().refreshPresetNames();
    }
    ++m_marqueeTick;
    if (PT4Vst::get().takeEditorClosed()) m_vstHash = 0; // plugin editor closed: adopt its settings
    radioApplyReady();
    if (m_audio.consumeSongFinished()) {
        if (m_radioMode) radioNextTrack();
        else if (m_playlistMode) playlistAdvance();
    }
    if (++m_syncCounter >= (m_audio.isPlaying() ? 2 : 10)) { m_syncCounter = 0; afterInput(); }
    if (m_statusTimer > 0) {
        --m_statusTimer;
        if (m_statusTimer == 0) {
            if (m_audio.isPlaying()) {
                m_statusMessage = "PLAY MODULE....";
            } else if (m_tracker.isEditMode()) {
                m_statusMessage = "EDIT MODULE....";
            } else {
                m_statusMessage = "ALL RIGHT";
            }
        }
    } else {
        if (m_audio.isPlaying()) {
            m_statusMessage = "PLAY MODULE....";
        }
    }

    if (m_audio.isPlaying()) {
        m_tracker.syncPosition(m_audio.getCurrentOrder(), m_audio.getCurrentRow());
        // the display follows Fxx / Axx / Txx of the playing song
        m_tracker.setSpeed(m_audio.getLiveSpeed());
        m_tracker.setTempo(m_audio.getLiveTempo());
    }
}

void PT4UI::render() {
    m_gfx.clear(PT4Colors::Black);
    if (m_miniPlayerMode) {
        renderMiniPlayer();
        return;
    }

    // 1. Always render the 640x138 Top Panel (Left 0..639) + Right 640..1279 Visualizer + Status Line (y=121..137)
    renderTopPanel();
    renderStatusLine();

    // 2. Render Top-Left / Bottom overlays depending on active screen mode (authentic Amiga PT4.1 layout!)
    switch (m_screenMode) {
        case SCREEN_TRACKER:
            if (m_posEditActive) {
                renderPosEditBox();
            }
            renderPatternEditor();
            break;
        case SCREEN_HELP:
            renderHelpScreen();
            renderPatternEditor();
            break;
        case SCREEN_ABOUT:
            if (m_posEditActive) {
                renderPosEditBox();
            }
            renderAboutScreen();
            break;
        case SCREEN_SAMPLER:
            if (m_posEditActive) {
                renderPosEditBox();
            }
            renderSamplerScreen();
            break;
        case SCREEN_DISKOP:
            renderDiskOpScreen();
            renderPatternEditor();
            break;
        case SCREEN_SETUP:
            renderSetupScreen();
            renderPatternEditor();
            break;
        case SCREEN_PLST:
            renderPlstScreen();
            renderPatternEditor();
            break;
        case SCREEN_INFO:
            renderInfoScreen();
            renderPatternEditor();
            break;
        case SCREEN_PLAYLIST:
            renderPlaylistScreen();
            renderPatternEditor();
            break;
    }

    if (m_pianoOpen && m_screenMode != SCREEN_SAMPLER) renderPiano();

    if (m_pathsDialogActive) {
        renderPathsDialog();
    }
    if (m_quitConfirmActive) {
        renderQuitConfirmDialog();
    }
    if (m_panel.active) renderProcPanel();
    if (m_infoModal) renderInfoModal();
    if (m_modal.type) renderModal();
    if (m_vstScanModal) renderVstScanModal();
}

static void formatPaddedUnderscore(char* out, size_t outSize, const std::string& str, int width) {
    int len = (int)str.size();
    for (int i = 0; i < width && (size_t)(i + 1) < outSize; ++i) {
        char c = (i < len) ? str[i] : '_';
        if (c == ' ' || c == '\0') {
            // Keep spaces inside song/sample names, pad trailing with '_'
            if (i >= len) c = '_';
        }
        out[i] = c;
    }
    // Replace trailing spaces with underscores as in Amiga ProTracker
    for (int i = width - 1; i >= 0; --i) {
        if (out[i] == ' ' || out[i] == '_') {
            out[i] = '_';
        } else {
            break;
        }
    }
    out[width] = '\0';
}

// master volume slider geometry (knob travels inside the dithered strip)
static const int kVolTrackY = 2, kVolTrackH = 41, kVolKnobH = 9;

void PT4UI::renderMasterSlider() {
    int vol = std::clamp(m_audio.getMasterVolume(), 0, 64);
    int ky = kVolTrackY + (64 - vol) * (kVolTrackH - kVolKnobH) / 64;
    uint32_t hi = m_gfx.getPaletteColor(1), lo = m_gfx.getPaletteColor(0);
    m_gfx.fillRect(308, ky, 10, kVolKnobH, PT4Colors::Red);
    m_gfx.drawLine(308, ky, 317, ky, hi);
    m_gfx.drawLine(308, ky, 308, ky + kVolKnobH - 1, hi);
    m_gfx.drawLine(308, ky + kVolKnobH - 1, 317, ky + kVolKnobH - 1, lo);
    m_gfx.drawLine(317, ky, 317, ky + kVolKnobH - 1, lo);
}

void PT4UI::setMasterFromSliderY(int y) {
    int span = kVolTrackH - kVolKnobH;
    int vol = 64 - ((y - kVolTrackY - kVolKnobH / 2) * 64 + span / 2) / span;
    vol = std::clamp(vol, 0, 64);
    m_audio.setMasterVolume(vol);
    char msg[48];
    std::snprintf(msg, sizeof(msg), "MASTER VOLUME: %d%%", (vol * 100 + 32) / 64);
    setStatusMessage(msg);
}

void PT4UI::renderTopPanel() {
    // 1. Blit the genuine Amiga 640x138 mainscreen_41.iff bitmap at (0, 0)
    // Map index 3 (blue shadow in original IFF) to index 0 (dark shadow) so left & right halves share 100% unified theme colors!
    m_gfx.blitIndexedBitmap(0, 0, PT4_MAINSCREEN_W, PT4_MAINSCREEN_H, pt4_mainscreen_pixels, true);

    char buf[64];

    // 2. SONGNAME: 20 chars padded with '_', Blue at (64, 25)
    char songPadded[32];
    formatPaddedUnderscore(songPadded, sizeof(songPadded), m_tracker.getSongName(), 20);
    m_gfx.drawText(64, 25, songPadded, m_gfx.getPaletteColor(3));

    // 3. POS, PATTERN, LENGTH: 4-digit %04d, Blue at (64, 47), (64, 58), (64, 69)
    std::snprintf(buf, sizeof(buf), "%04d", m_tracker.getCurrentOrder());
    m_gfx.drawText(64, 47, buf, m_gfx.getPaletteColor(3));

    std::snprintf(buf, sizeof(buf), "%04d", m_tracker.getCurrentPattern());
    m_gfx.drawText(64, 58, buf, m_gfx.getPaletteColor(3));

    std::snprintf(buf, sizeof(buf), "%04d", m_tracker.getSongLength());
    m_gfx.drawText(64, 69, buf, m_gfx.getPaletteColor(3));

    // 4. Channel count badge next to CLEAR (x = 304..318, y = 44..54) and SETUP (y = 55..65)
    // In Amiga PT4.1, for <= 8 channels the top badge shows ' ' and the second badge shows '4'..'8';
    // for >= 10 channels the top badge shows the tens digit ('1'..'3') and the second badge shows the units digit ('0'..'9')!
    int numCh = m_tracker.getNumChannels();
    char chTop = (numCh >= 10) ? (char)('0' + (numCh / 10)) : ' ';
    char chBot = (char)('0' + (numCh % 10));

    m_gfx.fillRect(306, 46, 12, 7, m_gfx.getPaletteColor(2));
    if (chTop != ' ') {
        m_gfx.drawCharBold(306, 46, chTop);
    }
    m_gfx.fillRect(306, 57, 12, 7, m_gfx.getPaletteColor(2));
    m_gfx.drawCharBold(306, 57, chBot);

    // 4b. Master volume slider (Amiga style, red knob on the dithered strip x = 307..318, y = 1..43)
    renderMasterSlider();

    // 4c. The INFO button of the original is the INSTR button here (instrument list screen)
    m_gfx.fillRect(246, 78, 58, 8, m_gfx.getPaletteColor(2));
    m_gfx.drawTextBold(244 + (62 - 5 * 7) / 2, 79, m_screenMode == SCREEN_INFO ? "INSTR" : "INSTR");

    // 5. FILE: (Selected Sample Name!), 22 chars padded with '_', Blue at (48, 80)
    int smpIdx = m_tracker.getSelectedSampleIndex();
    const PT4Sample& smp = m_tracker.getSelectedSample();

    char smpNamePadded[32];
    formatPaddedUnderscore(smpNamePadded, sizeof(smpNamePadded), marquee(instrSlotName(smpIdx), 22), 22);
    m_gfx.drawText(48, 80, smpNamePadded, m_gfx.getPaletteColor(3));

    // 6. SAMPLE (%02d at 80, 91) & LENGTH (%5u at 176, 91)
    std::snprintf(buf, sizeof(buf), "%02d", smpIdx);
    m_gfx.drawText(80, 91, buf, m_gfx.getPaletteColor(3));

    std::snprintf(buf, sizeof(buf), "%5u", smp.length);
    m_gfx.drawText(176, 91, buf, m_gfx.getPaletteColor(3));

    // 7. VOLUME (%2d at 80, 102) & REPEAT (%5u at 176, 102)
    std::snprintf(buf, sizeof(buf), "%2d", (int)smp.volume);
    m_gfx.drawText(80, 102, buf, m_gfx.getPaletteColor(3));

    std::snprintf(buf, sizeof(buf), "%5u", smp.loopStart);
    m_gfx.drawText(176, 102, buf, m_gfx.getPaletteColor(3));

    // 8. FINETUNE (%+2d or " 0" at 80, 113) & REPLEN (%5u at 176, 113)
    if (smp.finetune == 0) {
        std::snprintf(buf, sizeof(buf), " 0");
    } else {
        std::snprintf(buf, sizeof(buf), "%+2d", (int)smp.finetune);
    }
    m_gfx.drawText(80, 113, buf, m_gfx.getPaletteColor(3));

    std::snprintf(buf, sizeof(buf), "%5u", smp.loopLength);
    m_gfx.drawText(176, 113, buf, m_gfx.getPaletteColor(3));

    // Active button highlights on left panel
    if (m_tracker.isEditMode()) {
        m_gfx.invertRect(182, 66, 61, 10); // EDIT
    }
    if (m_posEditActive) {
        m_gfx.invertRect(182, 33, 61, 10); // POSEDIT
    }
    if (m_audio.isPlaying()) {
        if (m_tracker.getPlayState() == PT4_STATE_PLAY_SONG) {
            m_gfx.invertRect(120, 44, 61, 10); // PLAY
        } else if (m_tracker.getPlayState() == PT4_STATE_PLAY_PATTERN) {
            m_gfx.invertRect(182, 44, 61, 10); // PATTERN
        }
    }
    if (m_screenMode == SCREEN_SAMPLER) {
        m_gfx.invertRect(244, 110, 75, 10); // SAMPLER
    }

    // 9. Middle Section (Credits logo, Clock/Help/Exit, Option Pages 1..7)
    renderClockAndSysInfo();

    // 10. Right Full-Width Section (SPECTRUM ANALYZER / 8-CH OSCILLOSCOPES at x = 640..1279, y = 0..137)
    renderTopVisualizer();
}

void PT4UI::renderClockAndSysInfo() {
    // 1. Blit genuine credits_logo_41.bin (200x44) at (320, 0)
    m_gfx.blitIndexedBitmap(320, 0, 200, 44, pt4_credits_logo_pixels);

    // Draw "HAMDI OZKAN" 1px lower (y = 33) with full Amiga 2-plane drop shadow ((x+1,y), (x,y+1), (x+1,y+1))
    // matching the exact font weight and shadow style of HAAVARD PEDERSEN & AKUSTIKRAUSCH!
    {
        auto drawCreditsChar = [&](int x, int y, char ch) -> int {
            struct Glyph { uint8_t w; uint8_t rows[5]; };
            Glyph g = { 4, {0,0,0,0,0} };
            switch (ch) {
                case 'H': g = {4, {0b1001,0b1001,0b1111,0b1001,0b1001}}; break;
                case 'A': g = {4, {0b0110,0b1001,0b1111,0b1001,0b1001}}; break;
                case 'M': g = {5, {0b10001,0b11011,0b10101,0b10001,0b10001}}; break;
                case 'D': g = {4, {0b1110,0b1001,0b1001,0b1001,0b1110}}; break;
                case 'I': g = {1, {0b1,0b1,0b1,0b1,0b1}}; break;
                case 'O': g = {4, {0b0110,0b1001,0b1001,0b1001,0b0110}}; break;
                case 'Z': g = {4, {0b1111,0b0010,0b0100,0b1000,0b1111}}; break;
                case 'K': g = {4, {0b1001,0b1010,0b1100,0b1010,0b1001}}; break;
                case 'N': g = {4, {0b1001,0b1101,0b1011,0b1001,0b1001}}; break;
                case ' ': return 3;
                default:  return 4;
            }
            uint32_t fg = m_gfx.getPaletteColor(1);
            uint32_t sh = m_gfx.getPaletteColor(0);
            // Pass 1: authentic 1px diagonal drop shadow (x+1, y+1) matching AKUSTIKRAUSCH & HAAVARD PEDERSEN
            for (int r = 0; r < 5; ++r) {
                for (int c = 0; c < g.w; ++c) {
                    if ((g.rows[r] >> (g.w - 1 - c)) & 1) {
                        m_gfx.setPixel(x + c + 1, y + r + 1, sh);
                    }
                }
            }
            // Pass 2: bright foreground
            for (int r = 0; r < 5; ++r) {
                for (int c = 0; c < g.w; ++c) {
                    if ((g.rows[r] >> (g.w - 1 - c)) & 1) {
                        m_gfx.setPixel(x + c, y + r, fg);
                    }
                }
            }
            return g.w + 1;
        };
        const char* sig = "HAMDI OZKAN";
        int sx = 436;
        for (int i = 0; sig[i]; ++i) {
            sx += drawCreditsChar(sx, 33, sig[i]);
        }
    }

    // 2. Expand EXIT button over the top-right screen-depth gadget in RTG Wide mode (x = 572..639, y = 0..10)
    m_gfx.fillRect(572, 0, 68, 11, m_gfx.getPaletteColor(2));
    m_gfx.drawLine(572, 0, 638, 0, m_gfx.getPaletteColor(1));
    m_gfx.drawLine(572, 0, 572, 9, m_gfx.getPaletteColor(1));
    m_gfx.drawLine(573, 0, 573, 9, m_gfx.getPaletteColor(1));
    m_gfx.drawLine(572, 10, 639, 10, m_gfx.getPaletteColor(0));
    m_gfx.drawLine(638, 1, 638, 10, m_gfx.getPaletteColor(0));
    m_gfx.drawLine(639, 0, 639, 10, m_gfx.getPaletteColor(0));
    m_gfx.drawTextBold(593, 2, "EXIT");

    // 3. Clear old DATE/TIME/PLAY area, place PLAYLIST & RADIO buttons below HELP & EXIT,
    //    and shift DATE, TIME, PLAY cleanly toward the bottom border without overflowing (y = 22, 29, 36).
    m_gfx.fillRect(521, 12, 118, 30, m_gfx.getPaletteColor(2));
    m_gfx.drawAmigaButton(520, 11, 68, 10, "PLAYLIST", m_playlistMode);
    m_gfx.drawAmigaButton(588, 11, 52, 10, "RADIO", m_radioMode);

    std::time_t t = std::time(nullptr);
    std::tm* now = std::localtime(&t);

    char dateBuf[16];
    const char* months[] = { "JAN", "FEB", "MAR", "APR", "MAY", "JUN", "JUL", "AUG", "SEP", "OCT", "NOV", "DEC" };
    std::snprintf(dateBuf, sizeof(dateBuf), "%02d-%s-%02d", now->tm_mday, months[now->tm_mon], (now->tm_year + 1900) % 100);

    char timeBuf[16];
    std::snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d:%02d", now->tm_hour, now->tm_min, now->tm_sec);

    uint32_t el = m_audio.getElapsedSeconds();
    char playBuf[16];
    std::snprintf(playBuf, sizeof(playBuf), "%02d:%02d:%02d", el / 3600, (el % 3600) / 60, el % 60);

    m_gfx.drawTextBold(524, 22, "DATE");
    m_gfx.drawTextBold(524, 29, "TIME");
    m_gfx.drawTextBold(524, 36, "PLAY");
    m_gfx.drawText(560, 22, dateBuf, m_gfx.getPaletteColor(3));
    m_gfx.drawText(560, 29, timeBuf, m_gfx.getPaletteColor(3));
    m_gfx.drawText(560, 36, playBuf, m_gfx.getPaletteColor(3));

    // 4. Render Option Page 1..7 at (320, 44) (320x77)
    renderEditOptionsBox();
}

void PT4UI::drawCycleRow(int x, int y, int w, int h, const char* label, const char* value, bool active) {
    (void)x; (void)y; (void)w; (void)h; (void)label; (void)value; (void)active;
}

void PT4UI::renderEditOptionsBox() {
    int pg = m_opt->page();
    // Blit the genuine Amiga 320x77 Option Page bitmap (dat_1457..dat_145D) at (320, 44)
    if (pg >= 1 && pg <= 7) m_gfx.blitIndexedBitmap(320, 44, 320, 77, pt4_opt_pages[pg - 1]);
    else if (pg == 8) m_gfx.blitIndexedBitmap(320, 44, 320, 77, pt4_opt_pages[4]);
    m_opt->render();
}

void PT4UI::syncMiniWindow(bool enterMini) {
    LPARAM lp = (m_miniEqOpen ? 1 : 0) | (m_miniPlOpen ? 2 : 0);
    PostMessageA(GetActiveWindow(), WM_APP + 4, enterMini ? 1 : 0, lp);
}

void PT4UI::renderMiniEqPanel(int ox) {
    const int PW = 200, H = 230;
    uint32_t mid = m_gfx.getPaletteColor(2);
    uint32_t fg = m_gfx.getPaletteColor(1);
    uint32_t dark = m_gfx.getPaletteColor(0);
    uint32_t accent = m_gfx.getPaletteColor(3);

    m_gfx.fillRect(ox, 0, PW, H, mid);
    m_gfx.drawLine(ox, 0, ox + PW - 2, 0, fg);
    m_gfx.drawLine(ox, 0, ox, H - 2, fg);
    m_gfx.drawLine(ox, H - 1, ox + PW - 1, H - 1, dark);
    m_gfx.drawLine(ox + PW - 1, 0, ox + PW - 1, H - 1, dark);

    // Header & controls
    m_gfx.drawAmigaButton(ox + 4, 1, 46, 11, m_audio.isEqEnabled() ? "EQ ON" : "EQ OFF", m_audio.isEqEnabled());
    m_gfx.drawAmigaButton(ox + 52, 1, 44, 11, "FLAT", false);
    static const char* eqPresetNames[5] = { "PRESET", "ROCK", "TECHNO", "BASS+", "BRIGHT" };
    m_gfx.drawAmigaButton(ox + 98, 1, 98, 11, eqPresetNames[m_miniEqPreset % 5], false);

    // 11 sliders: Preamp + 10 frequency bands
    static const char* bandLbl[11] = { "PR", "60", "170", "310", "600", "1K", "3K", "6K", "12K", "14K", "16K" };
    m_gfx.fillRect(ox + 4, 15, PW - 8, 210, dark);
    m_gfx.drawLine(ox + 4, 110, ox + PW - 5, 110, 0xFF334466); // 0dB center line
    m_gfx.drawText(ox + 6, 17, "+12", fg);
    m_gfx.drawText(ox + 6, 194, "-12", fg);

    for (int i = 0; i < 11; ++i) {
        int sx = ox + 7 + i * 17;
        float db = (i == 0) ? m_audio.getEqPreamp() : m_audio.getEqBand(i - 1);
        m_gfx.fillRect(sx + 4, 28, 5, 165, 0xFF1A1A28);
        int ky = 110 - (int)std::lrintf((db / 12.0f) * 80.0f);
        ky = std::clamp(ky, 30, 190);
        if (ky < 110) m_gfx.fillRect(sx + 4, ky, 5, 110 - ky, (i == 0) ? 0xFFCC8800 : accent);
        else if (ky > 110) m_gfx.fillRect(sx + 4, 110, 5, ky - 110, (i == 0) ? 0xFFCC8800 : accent);
        m_gfx.fillRect(sx + 1, ky - 2, 11, 5, fg);
        m_gfx.drawRect(sx + 1, ky - 2, 11, 5, dark);
        m_gfx.drawPatternTextNarrow(sx, 204, bandLbl[i], fg, 1);
    }
}

void PT4UI::renderMiniPlPanel(int ox) {
    if (!m_playlistLoaded) playlistLoad();
    const int PW = 240, H = 230;
    uint32_t mid = m_gfx.getPaletteColor(2);
    uint32_t fg = m_gfx.getPaletteColor(1);
    uint32_t dark = m_gfx.getPaletteColor(0);
    uint32_t accent = m_gfx.getPaletteColor(3);

    m_gfx.fillRect(ox, 0, PW, H, mid);
    m_gfx.drawLine(ox, 0, ox + PW - 2, 0, fg);
    m_gfx.drawLine(ox, 0, ox, H - 2, fg);
    m_gfx.drawLine(ox, H - 1, ox + PW - 1, H - 1, dark);
    m_gfx.drawLine(ox + PW - 1, 0, ox + PW - 1, H - 1, dark);

    // Row 0: Header + ON/OFF + Close
    m_gfx.drawTextBold(ox + 6, 2, "PLAYLIST");
    m_gfx.drawAmigaButton(ox + 124, 1, 76, 11, m_playlistMode ? "PLAY:ON" : "PLAY:OFF", m_playlistMode);
    m_gfx.drawAmigaButton(ox + 202, 1, 34, 11, "X", false);

    // Row 1: ADD, ADD+, UP, DN, DEL, CLR
    m_gfx.drawAmigaButton(ox + 4,   14, 42, 12, "ADD");
    m_gfx.drawAmigaButton(ox + 48,  14, 42, 12, "ADD+");
    m_gfx.drawAmigaButton(ox + 92,  14, 34, 12, "UP");
    m_gfx.drawAmigaButton(ox + 128, 14, 34, 12, "DN");
    m_gfx.drawAmigaButton(ox + 164, 14, 36, 12, "DEL");
    m_gfx.drawAmigaButton(ox + 202, 14, 34, 12, "CLR");

    // Row 2: SEQ, RPT, RND, SAVE
    m_gfx.drawAmigaButton(ox + 4,   28, 56, 12, "SEQ", m_playlistPlayType == 0);
    m_gfx.drawAmigaButton(ox + 62,  28, 56, 12, "RPT", m_playlistPlayType == 1);
    m_gfx.drawAmigaButton(ox + 120, 28, 56, 12, "RND", m_playlistPlayType == 2);
    m_gfx.drawAmigaButton(ox + 178, 28, 58, 12, "SAVE");

    // Track list (y=43..225, 22 rows)
    m_gfx.fillRect(ox + 4, 43, PW - 20, 182, dark);
    m_gfx.drawLine(ox + 4, 43, ox + PW - 17, 43, dark);
    m_gfx.drawLine(ox + 4, 224, ox + PW - 17, 224, fg);

    const int rows = 22;
    int maxScroll = std::max(0, (int)m_playlist.size() - rows);
    if (m_playlistScroll > maxScroll) m_playlistScroll = maxScroll;
    for (int i = 0; i < rows; ++i) {
        int idx = m_playlistScroll + i;
        if (idx >= (int)m_playlist.size()) break;
        int py = 45 + i * 8;
        bool isSel = (idx == m_playlistSel);
        bool isPlaying = (idx == m_playlistPlayingIdx);
        if (isSel) m_gfx.fillRect(ox + 5, py - 1, PW - 22, 8, accent);
        uint32_t col = isSel ? dark : (isPlaying ? PT4Colors::White : accent);
        char line[48];
        std::snprintf(line, sizeof(line), "%c%02d.%-22.22s", isPlaying ? '>' : ' ', idx + 1, m_playlist[idx].title.c_str());
        m_gfx.drawText(ox + 6, py, line, col);
    }

    // Scrollbar (x = ox + 225..236)
    m_gfx.drawAmigaButton(ox + 224, 43, 13, 12, "^");
    m_gfx.fillRect(ox + 224, 55, 13, 158, dark);
    int thumbY = 56 + (maxScroll > 0 ? (m_playlistScroll * 140) / maxScroll : 0);
    m_gfx.fillRect(ox + 226, thumbY, 9, 16, mid);
    m_gfx.drawAmigaButton(ox + 224, 213, 13, 12, "v");
}

void PT4UI::renderMiniPlayer() {
    if (!m_playlistLoaded) playlistLoad();
    const int W = 420, H = 230;
    uint32_t mid = m_gfx.getPaletteColor(2);
    uint32_t fg  = m_gfx.getPaletteColor(1);
    uint32_t dark = m_gfx.getPaletteColor(0);
    uint32_t accent = m_gfx.getPaletteColor(3);

    // Outer Winamp-style Amiga frame
    m_gfx.fillRect(0, 0, W, H, mid);
    m_gfx.drawLine(0, 0, W - 2, 0, fg);
    m_gfx.drawLine(0, 0, 0, H - 2, fg);
    m_gfx.drawLine(0, H - 1, W - 1, H - 1, dark);
    m_gfx.drawLine(W - 1, 0, W - 1, H - 1, dark);

    // Row 0: Title bar + EQ + PL + PLAYER return toggle
    m_gfx.fillRect(1, 1, 269, 10, mid);
    m_gfx.drawTextBold(6, 2, "PROTRACKER 4.1 PLAYER");
    m_gfx.drawAmigaButton(272, 0, 38, 11, "EQ", m_miniEqOpen);
    m_gfx.drawAmigaButton(312, 0, 38, 11, "PL", m_miniPlOpen);
    m_gfx.drawAmigaButton(352, 0, 67, 11, "PLAYER", true);

    // Row 1: LCD Track / Time / Mode Display (x=4..415, y=13..42)
    m_gfx.fillRect(4, 13, W - 8, 30, dark);
    m_gfx.drawLine(4, 13, W - 5, 13, dark);
    m_gfx.drawLine(4, 42, W - 5, 42, fg);

    std::string songTitle = m_tracker.getSongName();
    if (songTitle.empty() && !m_modulePath.empty()) songTitle = fs::path(m_modulePath).filename().string();
    if (songTitle.empty()) songTitle = "NO MODULE LOADED";

    std::string srcTag = "[SONG]";
    if (m_radioMode) srcTag = "[RADIO]";
    else if (m_playlistMode) {
        char tb[24];
        std::snprintf(tb, sizeof(tb), "[PL %02d/%02d]", std::max(1, m_playlistPlayingIdx + 1), (int)m_playlist.size());
        srcTag = tb;
    }
    char topLine[64];
    std::snprintf(topLine, sizeof(topLine), "%-31.31s %s", songTitle.c_str(), srcTag.c_str());
    m_gfx.drawText(8, 16, topLine, fg);

    uint32_t el = m_audio.getElapsedSeconds();
    char infoLine[64];
    std::snprintf(infoLine, sizeof(infoLine), "%02u:%02u:%02u  ORD %02d/%02d  SPD %02d BPM %03d",
                  el / 3600, (el % 3600) / 60, el % 60,
                  m_tracker.getCurrentOrder(), m_tracker.getSongLength(),
                  m_tracker.getSpeed(), m_tracker.getTempo());
    m_gfx.drawText(8, 26, infoLine, accent);

    char statBuf[48];
    std::snprintf(statBuf, sizeof(statBuf), "%-38.38s", m_statusMessage.c_str());
    m_gfx.drawText(8, 35, statBuf, m_gfx.getPaletteColor(3));

    // Center Interactive Visualizer (x=4..415, y=45..182, 412x138)
    int visX = 4, visY = 45, visW = 412, visH = 138;
    if (m_visMode == VIS_ANALYZER) {
        float bands[32] = { 0.0f }, peaks[32] = { 0.0f };
        m_audio.getSpectrumData(bands, peaks, 32);
        m_gfx.drawSpectrumAnalyzer(visX, visY, visW, visH, bands, peaks, 32);
    } else if (m_visMode == VIS_8CH_SCOPES) {
        int numChans = std::clamp(m_tracker.getNumChannels(), 1, 32);
        static int16_t waves[32][512];
        bool muted[32];
        for (int c = 0; c < numChans; ++c) { m_audio.getScopeData(c, waves[c], 256); muted[c] = m_audio.isChannelMuted(c); }
        m_gfx.draw8ChannelScopes(visX, visY, visW, visH, numChans, waves, 256, muted);
    } else if (m_visMode == VIS_8CH_BARS_LINES) {
        int numChans = std::clamp(m_tracker.getNumChannels(), 1, 32);
        static int16_t waves[32][512];
        float levels[32]; bool muted[32];
        for (int c = 0; c < numChans; ++c) { m_audio.getScopeData(c, waves[c], 256); levels[c] = m_audio.getChannelLevel(c); muted[c] = m_audio.isChannelMuted(c); }
        m_gfx.drawMultiChannelLineScopes(visX, visY, visW, visH, numChans, waves, 256, levels, muted);
    } else if (m_visMode == VIS_LINE_SPECTRUM) {
        float bands[32] = { 0.0f }, peaks[32] = { 0.0f };
        m_audio.getSpectrumData(bands, peaks, 32);
        m_gfx.drawLineSpectrum(visX, visY, visW, visH, bands, peaks, 32);
    } else {
        int16_t left[256], right[256];
        m_audio.getStereoScopeData(left, right, 256);
        m_gfx.drawStereoLineScope(visX, visY, visW, visH, left, right, 256);
    }
    // Hide the inner fullscreen square on the mini visualizer title bar
    m_gfx.fillRect(visX + visW - 16, visY + 1, 15, 9, mid);

    // Order Progress Bar (x=4..415, y=185..189)
    m_gfx.fillRect(4, 185, visW, 5, dark);
    int slen = std::max(1, m_tracker.getSongLength());
    int ord = std::clamp(m_tracker.getCurrentOrder(), 0, slen - 1);
    int fillW = ((ord + 1) * visW) / slen;
    m_gfx.fillRect(4, 186, fillW, 3, accent);

    // Transport Row (y=192..207)
    m_gfx.drawAmigaButton(4,   192, 52, 16, "|<", false);
    m_gfx.drawAmigaButton(58,  192, 54, 16, "PLAY", m_audio.isPlaying());
    m_gfx.drawAmigaButton(114, 192, 54, 16, "PAUSE", !m_audio.isPlaying() && m_audio.getElapsedSeconds() > 0);
    m_gfx.drawAmigaButton(170, 192, 52, 16, "STOP", false);
    m_gfx.drawAmigaButton(224, 192, 54, 16, ">|", false);

    // Volume Slider (x=284..415, y=192..207)
    int vol = std::clamp(m_audio.getMasterVolume(), 0, 64);
    m_gfx.fillRect(284, 192, 132, 16, dark);
    m_gfx.drawRect(284, 192, 132, 16, fg);
    int vw = (vol * 128) / 64;
    m_gfx.fillRect(286, 194, vw, 12, accent);
    char vbuf[20];
    std::snprintf(vbuf, sizeof(vbuf), "VOL %3d%%", (vol * 100) / 64);
    m_gfx.drawText(318, 197, vbuf, PT4Colors::White);

    // Mode Row (y=210..225)
    m_gfx.drawAmigaButton(4,   210, 102, 16, m_playlistMode ? "PLAYLIST ON" : "PLAYLIST OFF", m_playlistMode);
    static const char* ptypes[3] = { "MODE:SEQ", "MODE:RPT", "MODE:RND" };
    m_gfx.drawAmigaButton(108, 210, 92,  16, ptypes[m_playlistPlayType % 3], false);
    m_gfx.drawAmigaButton(202, 210, 92,  16, m_radioMode ? "RADIO ON" : "RADIO OFF", m_radioMode);
    m_gfx.drawAmigaButton(296, 210, 120, 16, "ADD / OPEN", false);

    // Side Drawers (10-Band EQ & Side Playlist Editor)
    int nextX = W;
    if (m_miniEqOpen) {
        renderMiniEqPanel(nextX);
        nextX += 200;
    }
    if (m_miniPlOpen) {
        renderMiniPlPanel(nextX);
    }
}

bool PT4UI::handleMiniEqClick(int ox, int x, int y) {
    if (y <= 12) {
        if (x >= ox + 4 && x < ox + 50) {
            m_audio.setEqEnabled(!m_audio.isEqEnabled());
            saveConfig();
            setStatusMessage(m_audio.isEqEnabled() ? "10-BAND EQ ON" : "10-BAND EQ OFF");
        } else if (x >= ox + 52 && x < ox + 96) {
            m_audio.resetEq();
            m_miniEqPreset = 0;
            saveConfig();
            setStatusMessage("EQ RESET (FLAT)");
        } else if (x >= ox + 98 && x <= ox + 196) {
            m_miniEqPreset = (m_miniEqPreset + 1) % 5;
            static const float presets[5][10] = {
                { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },                       // FLAT
                { 5, 3, -2, -3, -1, 2, 4, 6, 6, 5 },                    // ROCK
                { 6, 5, 1, -2, 0, 2, 4, 5, 6, 5 },                      // TECHNO
                { 8, 6, 4, 1, 0, 0, 0, 0, 0, 0 },                       // BASS+
                { -1, 0, 0, 1, 2, 4, 6, 8, 8, 7 }                       // BRIGHT
            };
            m_audio.setEqEnabled(true);
            for (int b = 0; b < 10; ++b) m_audio.setEqBand(b, presets[m_miniEqPreset][b]);
            saveConfig();
        }
        return true;
    }
    if (y >= 20 && y <= 200) {
        int band = (x - (ox + 7)) / 17;
        if (band >= 0 && band <= 10) {
            m_miniEqDragBand = band;
            float db = std::clamp(((110 - y) * 12.0f) / 80.0f, -12.0f, 12.0f);
            if (!m_audio.isEqEnabled()) m_audio.setEqEnabled(true);
            if (band == 0) m_audio.setEqPreamp(db);
            else m_audio.setEqBand(band - 1, db);
            saveConfig();
            return true;
        }
    }
    return true;
}

bool PT4UI::handleMiniPlClick(int ox, int x, int y, bool rightButton) {
    if (!m_playlistLoaded) playlistLoad();
    const int rows = 22;
    int maxScroll = std::max(0, (int)m_playlist.size() - rows);

    if (y <= 12) {
        if (x >= ox + 124 && x < ox + 200) {
            setPlaylistMode(!m_playlistMode);
            playlistSave();
        } else if (x >= ox + 202) {
            m_miniPlOpen = false;
            syncMiniWindow(true);
        }
        return true;
    }
    if (y >= 14 && y <= 26) {
        if (x < ox + 48) playlistAddFiles();
        else if (x < ox + 92) {
            if (!m_modulePath.empty()) {
                m_playlist.push_back({ m_modulePath, fs::path(m_modulePath).filename().string() });
                m_playlistSel = (int)m_playlist.size() - 1;
                setPlaylistMode(true);
                playlistSave();
            }
        } else if (x < ox + 128) {
            if (m_playlistSel > 0 && m_playlistSel < (int)m_playlist.size()) {
                std::swap(m_playlist[m_playlistSel], m_playlist[m_playlistSel - 1]);
                if (m_playlistPlayingIdx == m_playlistSel) m_playlistPlayingIdx--;
                else if (m_playlistPlayingIdx == m_playlistSel - 1) m_playlistPlayingIdx++;
                m_playlistSel--; playlistSave();
            }
        } else if (x < ox + 164) {
            if (m_playlistSel >= 0 && m_playlistSel + 1 < (int)m_playlist.size()) {
                std::swap(m_playlist[m_playlistSel], m_playlist[m_playlistSel + 1]);
                if (m_playlistPlayingIdx == m_playlistSel) m_playlistPlayingIdx++;
                else if (m_playlistPlayingIdx == m_playlistSel + 1) m_playlistPlayingIdx--;
                m_playlistSel++; playlistSave();
            }
        } else if (x < ox + 202) {
            if (m_playlistSel >= 0 && m_playlistSel < (int)m_playlist.size()) {
                m_playlist.erase(m_playlist.begin() + m_playlistSel);
                if (m_playlistPlayingIdx == m_playlistSel) m_playlistPlayingIdx = -1;
                else if (m_playlistPlayingIdx > m_playlistSel) m_playlistPlayingIdx--;
                if (m_playlistSel >= (int)m_playlist.size()) m_playlistSel = (int)m_playlist.size() - 1;
                playlistSave();
            }
        } else {
            m_playlist.clear(); m_playlistSel = -1; m_playlistPlayingIdx = -1; m_playlistScroll = 0; playlistSave();
        }
        return true;
    }
    if (y >= 28 && y <= 40) {
        if (x < ox + 62) { m_playlistPlayType = 0; playlistSave(); }
        else if (x < ox + 120) { m_playlistPlayType = 1; playlistSave(); }
        else if (x < ox + 178) { m_playlistPlayType = 2; playlistSave(); }
        else { playlistSave(); setStatusMessage("PLAYLIST SAVED"); }
        return true;
    }
    if (x >= ox + 224 && y >= 43) {
        if (y < 55) m_playlistScroll = std::max(0, m_playlistScroll - 1);
        else if (y >= 213) m_playlistScroll = std::min(maxScroll, m_playlistScroll + 1);
        else m_playlistScroll = std::clamp(((y - 55) * maxScroll) / 158, 0, maxScroll);
        return true;
    }
    if (x >= ox + 4 && x < ox + 223 && y >= 43 && y <= 224) {
        int idx = m_playlistScroll + (y - 44) / 8;
        if (idx >= 0 && idx < (int)m_playlist.size()) {
            bool dbl = (idx == m_miniPlLastClick && m_miniPlDblTimer > 0);
            m_miniPlLastClick = idx; m_miniPlDblTimer = 22;
            if (dbl || rightButton) {
                setPlaylistMode(true);
                playlistPlayIndex(idx);
            } else {
                m_playlistSel = idx;
            }
        }
    }
    return true;
}

void PT4UI::handleMiniPlayerClick(int x, int y, bool rightButton) {
    // Route clicks inside side-opening EQ or Playlist drawers first
    int nextX = 420;
    if (m_miniEqOpen) {
        if (x >= nextX && x < nextX + 200) { handleMiniEqClick(nextX, x, y); return; }
        nextX += 200;
    }
    if (m_miniPlOpen) {
        if (x >= nextX && x < nextX + 240) { handleMiniPlClick(nextX, x, y, rightButton); return; }
    }

    // Top-right EQ, PL, and PLAYER toggles
    if (y <= 11) {
        if (x >= 272 && x < 312) {
            m_miniEqOpen = !m_miniEqOpen;
            syncMiniWindow(true);
            return;
        }
        if (x >= 312 && x < 352) {
            m_miniPlOpen = !m_miniPlOpen;
            syncMiniWindow(true);
            return;
        }
        if (x >= 352 && x < 420) {
            m_miniPlayerMode = false;
            syncMiniWindow(false);
            setStatusMessage("PROTRACKER MODE");
            return;
        }
    }
    // Center Visualizer click -> cycle 5 visualizer modes
    if (y >= 45 && y <= 182 && x >= 4 && x <= 415) {
        int nextMode = ((int)m_visMode + 1) % 5;
        m_visMode = (PT4VisualizerMode)nextMode;
        const char* modeMsgs[5] = {
            "ANALYZER ACTIVE",
            "CHANNEL SCOPES ACTIVE",
            "CHANNEL LINE SCOPES ACTIVE",
            "LINE SPECTRUM ACTIVE",
            "STEREO LINE ACTIVE"
        };
        setStatusMessage(modeMsgs[nextMode]);
        return;
    }
    // Progress bar click -> seek order
    if (y >= 184 && y <= 190 && x >= 4 && x <= 415) {
        int slen = std::max(1, m_tracker.getSongLength());
        int ord = std::clamp(((x - 4) * slen) / 412, 0, slen - 1);
        m_tracker.setOrder(ord);
        if (m_audio.isPlaying()) startPlaybackInternal(2, false);
        return;
    }
    // Transport Row (y=192..207)
    if (y >= 192 && y <= 207) {
        if (x >= 4 && x < 58) { // PREV
            if (m_radioMode) { radioNextTrack(); }
            else if (m_playlistMode && !m_playlist.empty()) {
                int n = (int)m_playlist.size();
                int idx = (m_playlistPlayingIdx > 0) ? (m_playlistPlayingIdx - 1) : (n - 1);
                playlistPlayIndex(idx);
            } else {
                m_tracker.prevOrder();
                if (m_audio.isPlaying()) startPlaybackInternal(0, false);
            }
        } else if (x >= 58 && x < 114) { // PLAY
            startPlayback(0);
        } else if (x >= 114 && x < 170) { // PAUSE
            if (m_audio.isPlaying()) m_audio.pause();
            else m_audio.play();
        } else if (x >= 170 && x < 224) { // STOP
            stopPlayback();
            setStatusMessage("ALL RIGHT");
        } else if (x >= 224 && x < 280) { // NEXT
            if (m_radioMode) { radioNextTrack(); }
            else if (m_playlistMode && !m_playlist.empty()) {
                playlistAdvance();
            } else {
                m_tracker.nextOrder();
                if (m_audio.isPlaying()) startPlaybackInternal(0, false);
            }
        } else if (x >= 284 && x <= 415) { // VOL
            m_miniVolDrag = true;
            int v = std::clamp(((x - 286) * 64) / 128, 0, 64);
            m_audio.setMasterVolume(v);
        }
        return;
    }
    // Mode Row (y=210..226)
    if (y >= 210 && y <= 226) {
        if (x >= 4 && x < 108) {
            if (!m_playlistLoaded) playlistLoad();
            setPlaylistMode(!m_playlistMode);
            playlistSave();
            setStatusMessage(m_playlistMode ? "PLAYLIST ON" : "PLAYLIST OFF");
        } else if (x >= 108 && x < 202) {
            m_playlistPlayType = (m_playlistPlayType + 1) % 3;
            playlistSave();
        } else if (x >= 202 && x < 296) {
            setRadioMode(!m_radioMode);
            setStatusMessage(m_radioMode ? "RADIO ON - PRESS PLAY" : "RADIO OFF");
        } else if (x >= 296 && x <= 415) {
            playlistAddFiles();
        }
    }
}

void PT4UI::renderTopVisualizer() {
    // SPECTRUM ANALYZER / VISUALIZER occupies the entire top-right half: x = 640..1279, y = 0..137 (640x138)
    int visX = 640;
    int visY = 0;
    int visW = 640;
    int visH = 138;
    if (m_setup && m_setup->scope == 0) return; // setup SCOPE: NONE

    if (m_visMode == VIS_ANALYZER) {
        float bands[32] = { 0.0f };
        float peaks[32] = { 0.0f };
        m_audio.getSpectrumData(bands, peaks, 32);
        m_gfx.drawSpectrumAnalyzer(visX, visY, visW, visH, bands, peaks, 32);
    } else if (m_visMode == VIS_8CH_SCOPES) {
        int numChans = std::clamp(m_tracker.getNumChannels(), 1, 32);
        static int16_t waves[32][512];
        bool muted[32];
        for (int c = 0; c < numChans; ++c) {
            m_audio.getScopeData(c, waves[c], 256);
            muted[c] = m_audio.isChannelMuted(c);
        }
        m_gfx.draw8ChannelScopes(visX, visY, visW, visH, numChans, waves, 256, muted);
    } else if (m_visMode == VIS_8CH_BARS_LINES) {
        int numChans = std::clamp(m_tracker.getNumChannels(), 1, 32);
        static int16_t waves[32][512];
        float levels[32];
        bool muted[32];
        for (int c = 0; c < numChans; ++c) {
            m_audio.getScopeData(c, waves[c], 256);
            levels[c] = m_audio.getChannelLevel(c);
            muted[c] = m_audio.isChannelMuted(c);
        }
        m_gfx.drawMultiChannelLineScopes(visX, visY, visW, visH, numChans, waves, 256, levels, muted);
    } else if (m_visMode == VIS_LINE_SPECTRUM) {
        float bands[32] = { 0.0f };
        float peaks[32] = { 0.0f };
        m_audio.getSpectrumData(bands, peaks, 32);
        m_gfx.drawLineSpectrum(visX, visY, visW, visH, bands, peaks, 32);
    } else {
        int16_t left[256], right[256];
        m_audio.getStereoScopeData(left, right, 256);
        m_gfx.drawStereoLineScope(visX, visY, visW, visH, left, right, 256);
    }
    // Player Mode toggle button to the left of top-right Fullscreen square (x = 1206..1263, y = 0..10)
    m_gfx.drawAmigaButton(1206, 0, 58, 11, "PLAYER", m_miniPlayerMode);
}

void PT4UI::renderStatusLine() {
    // The genuine STATUS: bar from mainscreen_41.iff is ALREADY blitted at x = 0..639, y = 121..137!
    // We overlay the exact dynamic fields on top of it:
    char buf[64];

    // 1. "!" indicator at (32, 128)
    m_gfx.drawText(32, 128, "!", m_gfx.getPaletteColor(3));

    // 2. Status message at (104, 128) (up to 26 chars inside the status box)
    char msgClipped[32];
    std::snprintf(msgClipped, sizeof(msgClipped), "%-24.24s", m_statusMessage.c_str());
    m_gfx.drawText(104, 128, msgClipped, m_gfx.getPaletteColor(3));

    // 3. Speed (%02d) in Black at (322, 128)
    std::snprintf(buf, sizeof(buf), "%02d", m_tracker.getSpeed());
    m_gfx.drawText(322, 128, buf, PT4Colors::Black);

    // 4. Tempo / BPM (%03d) in Black at (365, 128)
    std::snprintf(buf, sizeof(buf), "%03d", m_tracker.getTempo());
    m_gfx.drawText(365, 128, buf, PT4Colors::Black);

    // 5. Octave & Note Indicator ("%1dNO") in Blue at (425, 128)
    std::snprintf(buf, sizeof(buf), "%dNO", std::clamp(m_tracker.getOctave(), PT4_NOTE_OCT_MIN, PT4_NOTE_OCT_MAX));
    m_gfx.drawText(425, 128, buf, m_gfx.getPaletteColor(3));

    // 6. TUNE size in Blue at (497, 128)
    uint32_t tuneBytes = (uint32_t)m_tracker.getNumPatterns() * 64U * (uint32_t)m_tracker.getNumChannels() * 4U;
    for (int i = 1; i <= 31; ++i) {
        // Add sample lengths
        const PT4Sample& s = m_tracker.getSample(i);
        tuneBytes += s.length;
    }
    std::snprintf(buf, sizeof(buf), "%6u", tuneBytes);
    m_gfx.drawText(497, 128, buf, m_gfx.getPaletteColor(3));

    // 7. CHIP free memory in Blue at (594, 128)
    m_gfx.drawText(594, 128, "1769K", m_gfx.getPaletteColor(3));
}

void PT4UI::renderPosEditBox() {
    // Genuine POSEDIT overlay (dat_1467, 320x122) blits over (320, 0) in the top panel!
    m_gfx.blitIndexedBitmap(320, 0, 320, 122, pt4_posedit_pixels);

    int curOrd = m_tracker.getCurrentOrder();
    int songLen = m_tracker.getSongLength();

    // Draw order list entries inside PosEdit window
    for (int slot = -5; slot <= 5; ++slot) {
        int ord = curOrd + slot;
        int py = 56 + (slot + 5) * 8;
        if (ord >= 0 && ord < songLen) {
            char line[32];
            std::snprintf(line, sizeof(line), "%03d:%03d", ord, (int)m_tracker.getOrder(ord));
            uint32_t col = (slot == 0) ? PT4Colors::White : m_gfx.getPaletteColor(3);
            m_gfx.drawText(392, py, line, col);
        }
    }
}

// Note, instrument, volume and effect stay at a readable size (16px, or 8px).
// When the track is too narrow for that, the focused track scrolls with the cursor.
struct PatCellLayout {
    int charW;
    bool wideFont;
    bool spaced;
    int nchars;
    int textW;
    int visChars;
};

static PatCellLayout patCellLayout(int cw) {
    int inner = std::max(8, cw - 4);
    PatCellLayout lay{};
    if (inner >= 13 * 16) {
        lay.charW = 16; lay.wideFont = true; lay.spaced = true; lay.nchars = 13;
    } else if (inner >= 13 * 8) {
        lay.charW = 8; lay.wideFont = false; lay.spaced = true; lay.nchars = 13;
    } else {
        lay.charW = 8; lay.wideFont = false; lay.spaced = false; lay.nchars = 10;
    }
    lay.textW = lay.nchars * lay.charW;
    lay.visChars = inner / lay.charW;
    if (lay.visChars < 1) lay.visChars = 1;
    if (lay.visChars > lay.nchars) lay.visChars = lay.nchars;
    return lay;
}

static void patFieldAt(bool spaced, int digit, int& anchor, int& width) {
    static const int spacedAt[8] = { 0, 4, 5, 7, 8, 10, 11, 12 };
    static const int packedAt[8] = { 0, 3, 4, 5, 6, 7, 8, 9 };
    digit = std::clamp(digit, 0, 7);
    anchor = spaced ? spacedAt[digit] : packedAt[digit];
    width = (digit == 0) ? 3 : 1;
}

static int patScroll(const PatCellLayout& lay, int digit) {
    if (lay.visChars >= lay.nchars) return 0;
    int anchor = 0, fieldW = 1;
    patFieldAt(lay.spaced, digit, anchor, fieldW);
    int scroll = 0;
    if (anchor + fieldW > lay.visChars) scroll = anchor + fieldW - lay.visChars;
    int maxScroll = lay.nchars - lay.visChars;
    if (scroll > maxScroll) scroll = maxScroll;
    if (scroll < 0) scroll = 0;
    return scroll;
}

static int patDigitFromIndex(bool spaced, int idx) {
    if (idx < 0) return 0;
    if (spaced) {
        if (idx >= 12) return 7;
        if (idx >= 11) return 6;
        if (idx >= 10) return 5;
        if (idx >= 8) return 4;
        if (idx >= 7) return 3;
        if (idx >= 5) return 2;
        if (idx >= 4) return 1;
        return 0;
    }
    if (idx < 3) return 0;
    return std::min(7, idx - 2);
}

void PT4UI::renderPatternEditor() {
    // Exact Amiga RTG Wide Pattern Editor coordinates (y = 138..359, height = 222):
    // 1. Song Progress Bar / Horizontal Slider at y = 138..139 (2px high across 0..1279)
    m_gfx.fillRect(0, 138, PT4_SCREEN_WIDTH, 2, PT4Colors::Black);
    int songLen = std::max(1, m_tracker.getSongLength());
    int curOrd = std::clamp(m_tracker.getCurrentOrder(), 0, songLen - 1);
    int curRow = std::clamp(m_tracker.getCurrentRow(), 0, PT4_PATTERN_ROWS - 1);
    int curPat = m_tracker.getCurrentPattern();
    int numChans = std::clamp(m_tracker.getNumChannels(), 1, 32);
    int curChan = m_tracker.getCurrentChannel();
    int curDigit = m_tracker.getCurrentDigit();

    int progW = ((curOrd * 64 + curRow + 1) * (PT4_SCREEN_WIDTH - 4)) / (songLen * 64);
    progW = std::clamp(progW, 4, PT4_SCREEN_WIDTH - 4);
    m_gfx.fillRect(2, 138, progW, 2, PT4Colors::Red);

    // 2. Track Header Bar at y = 140..149 (10px high 3D grey bar: "POS", "TRK#1ON".."TRK#8ON" or "1".."32")
    int hdrY = 140;
    int hdrH = 10;
    m_gfx.fillRect(0, hdrY, PT4_SCREEN_WIDTH, hdrH, m_gfx.getPaletteColor(2));
    m_gfx.drawLine(0, hdrY, PT4_SCREEN_WIDTH - 1, hdrY, PT4Colors::White);
    m_gfx.drawLine(0, hdrY + hdrH - 1, PT4_SCREEN_WIDTH - 1, hdrY + hdrH - 1, PT4Colors::Black);

    // "POS" label
    m_gfx.drawTextBold(10, hdrY + 2, "POS");

    int posColW = 42;
    int scrollBarW = 16;
    int availW = PT4_SCREEN_WIDTH - posColW - scrollBarW;
    int chanW = availW / numChans;
    bool wideHeader = (chanW >= 96);
    PatCellLayout cellLay = patCellLayout(chanW);

    for (int c = 0; c < numChans; ++c) {
        int cx = posColW + c * chanW;
        bool muted = m_audio.isChannelMuted(c);
        char hdr[16];
        if (wideHeader) {
            std::snprintf(hdr, sizeof(hdr), "TRK#%d%s", c + 1, muted ? "OFF" : "ON");
            int textW = (int)std::strlen(hdr) * 8;
            int tx = cx + std::max(2, (chanW - textW) / 2);
            m_gfx.drawTextBold(tx, hdrY + 2, hdr);
        } else {
            std::snprintf(hdr, sizeof(hdr), "%d", c + 1);
            int textW = (int)std::strlen(hdr) * 8;
            int tx = cx + std::max(2, (chanW - textW) / 2);
            m_gfx.drawTextBold(tx, hdrY + 2, hdr);
        }
    }

    // 3. Pattern Area at y = 150..357 (25 visible rows, rowH = 8, centerSlot = 12 at centerY = 246)
    int patY = 150;
    int patH = patHeight();          // 208, or 152 while the piano is open
    int bottomY = patY + patH;       // 358 (302 with piano)
    int rowH = 8;
    int totalSlots = patRows();      // 25 (19 with piano)
    int centerSlot = totalSlots / 2;
    int centerY = patY + centerSlot * rowH; // 246

    // Fill deep Amiga blue background (or active theme pattern background)
    uint32_t patBg = m_gfx.getPatternBg();
    uint32_t uiFg = m_gfx.getPaletteColor(1);
    uint32_t uiMid = m_gfx.getPaletteColor(2);
    uint32_t uiAccent = m_gfx.getPaletteColor(3);
    uint32_t uiDark = m_gfx.getPaletteColor(0);

    m_gfx.fillRect(0, patY, PT4_SCREEN_WIDTH - scrollBarW, patH, patBg);
    m_gfx.fillRect(0, bottomY, PT4_SCREEN_WIDTH, 2, uiMid);

    // 3D Recessed Track Column Frames (matching rtgtrk.asm)
    // POS box frame (x = 0..posColW-1)
    m_gfx.drawLine(0, patY, 1, patY, uiMid);
    m_gfx.drawLine(posColW - 2, patY, posColW - 2, bottomY - 1, uiFg);
    m_gfx.drawLine(posColW - 1, patY, posColW - 1, bottomY - 1, uiMid);

    for (int c = 0; c < numChans; ++c) {
        int cx = posColW + c * chanW;
        int cw = (c == numChans - 1) ? (PT4_SCREEN_WIDTH - scrollBarW - cx) : chanW;
        // Left inner shadow (black), right highlight (white) + grey divider
        m_gfx.drawLine(cx, patY, cx, bottomY - 1, uiDark);
        m_gfx.drawLine(cx + cw - 2, patY, cx + cw - 2, bottomY - 1, uiFg);
        m_gfx.drawLine(cx + cw - 1, patY, cx + cw - 1, bottomY - 1, uiMid);
    }

    // 4. Right Vertical Scrollbar at x = 1264..1279, y = 150..357
    int sbX = PT4_SCREEN_WIDTH - scrollBarW;
    m_gfx.fillRect(sbX, patY, scrollBarW, patH, PT4Colors::DarkGrey);
    m_gfx.drawLine(sbX, patY, sbX, bottomY - 1, uiDark);
    m_gfx.drawLine(sbX + scrollBarW - 1, patY, sbX + scrollBarW - 1, bottomY - 1, uiFg);
    // Dithered scrollbar track pattern
    for (int sy = patY + 2; sy < bottomY - 2; sy += 2) {
        for (int sx = sbX + 3; sx < sbX + scrollBarW - 3; sx += 2) {
            m_gfx.setPixel(sx, sy, uiMid);
        }
    }
    // Red Scrollbar Thumb (proportional to curRow / 64)
    int thumbH = 26;
    int thumbY = patY + 2 + (curRow * (patH - 4 - 16 - thumbH)) / 63;
    m_gfx.fillRect(sbX + 3, thumbY, scrollBarW - 6, thumbH, PT4Colors::Red);

    // piano toggle button (bottom of the scrollbar column)
    {
        int tx = sbX, ty = bottomY - 16;
        m_gfx.fillRect(tx, ty, 16, 16, m_pianoOpen ? uiAccent : uiMid);
        m_gfx.drawLine(tx, ty, tx + 15, ty, uiFg);
        m_gfx.drawLine(tx, ty, tx, ty + 15, uiFg);
        m_gfx.drawLine(tx, ty + 15, tx + 15, ty + 15, uiDark);
        m_gfx.drawLine(tx + 15, ty, tx + 15, ty + 15, uiDark);
        // tiny keyboard icon
        m_gfx.fillRect(tx + 2, ty + 3, 12, 10, PT4Colors::White);
        for (int k = 0; k < 3; ++k) m_gfx.drawLine(tx + 5 + k * 3, ty + 3, tx + 5 + k * 3, ty + 12, PT4Colors::Black);
        m_gfx.fillRect(tx + 4, ty + 3, 2, 5, PT4Colors::Black);
        m_gfx.fillRect(tx + 7, ty + 3, 2, 5, PT4Colors::Black);
        m_gfx.fillRect(tx + 10, ty + 3, 2, 5, PT4Colors::Black);
    }

    // 5. Center Active Row Bar at y = centerY - 1 (9px high 3D silver-grey bar across all tracks!)
    m_gfx.fillRect(0, centerY - 1, PT4_SCREEN_WIDTH - scrollBarW, rowH + 1, uiMid);
    m_gfx.drawLine(0, centerY - 1, PT4_SCREEN_WIDTH - scrollBarW - 1, centerY - 1, uiFg);
    m_gfx.drawLine(0, centerY + rowH - 1, PT4_SCREEN_WIDTH - scrollBarW - 1, centerY + rowH - 1, uiDark);

    // 6. Render Pattern Rows (25 slots)
    const int rowBase = m_tracker.extRowBase(curPat);   // XM/IT pattern longer than 64 rows: page shown
    for (int slot = 0; slot < totalSlots; ++slot) {
        int r = curRow - centerSlot + slot;
        int py = patY + slot * rowH;
        bool isCurrent = (slot == centerSlot);

        if (r >= 0 && r < PT4_PATTERN_ROWS) {
            uint32_t rowColor = isCurrent ? uiAccent : uiMid;

            // Row Number ("00".."63") using 16x8 Wide Pattern Font at x = 6; the real row of a
            // longer XM/IT pattern (64..255), three digits in the narrow font to fit the column
            char rowBuf[8];
            const int realRow = rowBase + r;
            std::snprintf(rowBuf, sizeof(rowBuf), "%02d", realRow);
            if (realRow < 100) m_gfx.drawPatternTextWide(6, py, rowBuf, rowColor, 0);
            else m_gfx.drawPatternTextNarrow(6, py, rowBuf, rowColor, 0);

            for (int c = 0; c < numChans; ++c) {
                int cx = posColW + c * chanW;
                const PT4Cell& cell = m_tracker.getCell(curPat, r, c);

                // Authentic Amiga ProTracker 4.1 cell formatting (from pt_TrkCell in protracker.asm):
                // Empty note: " - "
                // Note with #/b: e.g. "C-2", "F#2"
                char notePart[4];
                if (cell.note > 0 && cell.note <= PT4_NOTE_MAX) {
                    std::snprintf(notePart, sizeof(notePart), "%s", pt4_note_names[cell.note]);
                } else {
                    std::snprintf(notePart, sizeof(notePart), " - ");
                }

                // Sample number (2 chars):
                // Upper nibble is space if 0, hex digit 1..F otherwise;
                // Lower nibble is '-' if whole sample == 0, hex digit 0..F otherwise!
                char smpHi = (cell.sample >= 0x10) ? "0123456789ABCDEF"[(cell.sample >> 4) & 0xF] : ' ';
                char smpLo = (cell.sample > 0)     ? "0123456789ABCDEF"[cell.sample & 0xF]        : '-';

                // Effect + Param (3 chars):
                // If effect == 0 && param == 0: " . "
                // Else: "%1X%02X"
                char efxPart[4];
                if (cell.effect == 0 && cell.param == 0) {
                    std::snprintf(efxPart, sizeof(efxPart), m_setup->blankZero ? "   " : " . ");
                } else {
                    std::snprintf(efxPart, sizeof(efxPart), "%1X%02X", (unsigned)(cell.effect & 0xF), (unsigned)cell.param);
                }

                char volHi = (cell.vol <= 64) ? "0123456789ABCDEF"[cell.vol >> 4] : '.';
                char volLo = (cell.vol <= 64) ? "0123456789ABCDEF"[cell.vol & 0xF] : '.';
                char cellText[16];
                if (cellLay.spaced)
                    std::snprintf(cellText, sizeof(cellText), "%s %c%c %c%c %s", notePart, smpHi, smpLo, volHi, volLo, efxPart);
                else
                    std::snprintf(cellText, sizeof(cellText), "%s%c%c%c%c%s", notePart, smpHi, smpLo, volHi, volLo, efxPart);

                int cw = (c == numChans - 1) ? (PT4_SCREEN_WIDTH - scrollBarW - cx) : chanW;
                bool fits = cellLay.visChars >= cellLay.nchars;
                int scroll = (c == curChan) ? patScroll(cellLay, curDigit) : 0;
                int textX = fits ? cx + std::max(2, (cw - cellLay.textW) / 2) : cx + 2;
                char shown[16];
                int shownN = fits ? cellLay.nchars : cellLay.visChars;
                std::memcpy(shown, cellText + scroll, (size_t)shownN);
                shown[shownN] = 0;
                if (cellLay.wideFont)
                    m_gfx.drawPatternTextWide(textX, py, shown, rowColor, 0);
                else
                    m_gfx.drawPatternTextNarrow(textX, py, shown, rowColor, 0);

                if (isCurrent && c == curChan) {
                    int anchor = 0, fieldW = 1;
                    patFieldAt(cellLay.spaced, curDigit, anchor, fieldW);
                    m_gfx.fillRect(textX + (anchor - scroll) * cellLay.charW, py + rowH - 1, fieldW * cellLay.charW, 2, PT4Colors::Red);
                }
            }
        }
    }

    // 7. In-Track Vertical 3D Copper-Bar VU Meters (drawn AFTER pattern rows so they rise cleanly above centerY!)
    // Matches rtgtrk.asm: max height = 48 scanlines (6 pattern rows above center row), rising upwards from centerY - 1!
    for (int c = 0; c < numChans; ++c) {
        if (m_audio.isChannelMuted(c)) continue;
        float lvl = m_audio.getChannelLevel(c);
        if (lvl > 0.01f) {
            int cx = posColW + c * chanW;
            int vuMaxH = 48; // 6 pattern rows = 48 native lines
            int vuW = (chanW >= 140) ? 20 : std::clamp(chanW / 4, 8, 14);
            int vuX = cx + (chanW - vuW) / 2;
            int vuY = (centerY - 1) - vuMaxH;
            m_gfx.drawInTrackVU(vuX, vuY, vuW, vuMaxH, lvl);
        }
    }
}

void PT4UI::renderSamplerScreen() {
    // Authentic Amiga ProTracker 4.1 Sampler Screen (y = 138..359, height = 222):
    // matches pt41_a1200_sampler.png 1:1!
    const PT4Sample& smp = m_tracker.getSelectedSample();
    size_t smpLen = smp.pcmData.size();

    // 1. Top 3px border at y = 138..140
    m_gfx.fillRect(0, 138, PT4_SCREEN_WIDTH, 3, m_gfx.getPaletteColor(2));
    m_gfx.drawLine(0, 138, PT4_SCREEN_WIDTH - 1, 138, PT4Colors::White);
    m_gfx.drawLine(0, 140, PT4_SCREEN_WIDTH - 1, 140, PT4Colors::Black);

    // 2. Waveform Box at y = 141..305 (height = 165, deep blue #000055 with 3D border)
    int waveX = 6;
    int waveY = 141;
    int waveW = PT4_SCREEN_WIDTH - 12;
    int waveH = 165;

    m_gfx.fillRect(0, waveY, 6, waveH, m_gfx.getPaletteColor(2));
    m_gfx.fillRect(PT4_SCREEN_WIDTH - 6, waveY, 6, waveH, m_gfx.getPaletteColor(2));
    m_gfx.fillRect(waveX, waveY, waveW, waveH, PT4Colors::DarkBlue);

    int midY = waveY + waveH / 2;
    m_gfx.drawLine(waveX, midY, waveX + waveW - 1, midY, m_gfx.getPaletteColor(3));

    size_t dispStart = std::min((size_t)m_samplerDispOffset, smpLen);
    size_t dispLen = (m_samplerDispLength > 0) ? std::min((size_t)m_samplerDispLength, smpLen - dispStart) : (smpLen - dispStart);
    if (dispLen == 0) dispLen = 1;

    // Active Selection Highlight
    if (m_samplerSelEnd > m_samplerSelStart && smpLen > 0) {
        int sStart = std::max((int)dispStart, std::min((int)(dispStart + dispLen), m_samplerSelStart));
        int sEnd = std::max((int)dispStart, std::min((int)(dispStart + dispLen), m_samplerSelEnd));
        int sx1 = waveX + (int)((int64_t)(sStart - (int)dispStart) * (waveW - 2) / (int)dispLen);
        int sx2 = waveX + (int)((int64_t)(sEnd - (int)dispStart) * (waveW - 2) / (int)dispLen);
        if (sx2 > sx1) {
            m_gfx.fillRect(sx1, waveY + 1, sx2 - sx1, waveH - 2, m_gfx.getPaletteColor(3));
            m_gfx.drawLine(sx1, waveY + 1, sx1, waveY + waveH - 2, PT4Colors::White);
            m_gfx.drawLine(sx2, waveY + 1, sx2, waveY + waveH - 2, PT4Colors::White);
        }
    }

    // Yellow Waveform + Green Loop Start/End vertical bars (matching pt41_a1200_sampler.png)
    if (!smp.pcmData.empty() && smpLen > 0) {
        int prevY = midY;
        for (int x = 0; x < waveW - 2; ++x) {
            size_t idx = dispStart + ((size_t)x * dispLen) / (size_t)(waveW - 2);
            if (idx >= smpLen) idx = smpLen - 1;
            int8_t val = smp.pcmData[idx];
            int curY = midY - (val * (waveH / 2 - 4)) / 128;
            curY = std::clamp(curY, waveY + 1, waveY + waveH - 2);

            bool inSel = (m_samplerSelEnd > m_samplerSelStart && (int)idx >= m_samplerSelStart && (int)idx < m_samplerSelEnd);
            uint32_t col = inSel ? PT4Colors::White : PT4Colors::Yellow;

            if (x == 0) {
                m_gfx.setPixel(waveX + 1 + x, curY, col);
            } else {
                m_gfx.drawLine(waveX + x, prevY, waveX + 1 + x, curY, col);
            }
            prevY = curY;
        }

        // Loop Start & Loop End markers (Green bars with top/bottom flags)
        int lsSample = (int)smp.loopStart;
        int leSample = (int)(smp.loopStart + smp.loopLength);

        if (lsSample >= (int)dispStart && lsSample <= (int)(dispStart + dispLen)) {
            int lsX = waveX + (int)((int64_t)(lsSample - (int)dispStart) * (waveW - 2) / (int)dispLen);
            m_gfx.fillRect(lsX, waveY + 1, 4, waveH - 2, PT4Colors::Green);
        }
        if (leSample >= (int)dispStart && leSample <= (int)(dispStart + dispLen)) {
            int leX = waveX + (int)((int64_t)(leSample - (int)dispStart) * (waveW - 2) / (int)dispLen);
            m_gfx.fillRect(std::max(waveX, leX - 3), waveY + 1, 4, waveH - 2, PT4Colors::Green);
        }
    }

    // 3. Range Navigation Overview Bar at y = 306..315 (10px high, white inner bar showing visible range)
    int navY = 306;
    m_gfx.fillRect(0, navY, PT4_SCREEN_WIDTH, 10, m_gfx.getPaletteColor(2));
    m_gfx.drawLine(0, navY, PT4_SCREEN_WIDTH - 1, navY, PT4Colors::Black);
    m_gfx.fillRect(6, navY + 2, PT4_SCREEN_WIDTH - 12, 6, PT4Colors::Black);
    if (smpLen > 0) {
        int barTrackW = PT4_SCREEN_WIDTH - 16;
        int viewX = 8 + (int)((int64_t)dispStart * barTrackW / (int)smpLen);
        int viewW = std::max(8, (int)((int64_t)dispLen * barTrackW / (int)smpLen));
        if (viewX + viewW > 8 + barTrackW) viewW = 8 + barTrackW - viewX;
        m_gfx.fillRect(viewX, navY + 3, viewW, 4, PT4Colors::White);
    }

    // 4. Genuine Unpacked Amiga Sampler Button Panel (dat_1461 rows 74..117, 640x44 -> scaled 2x horizontally to 1280x44 at y = 316..359!)
    int btnY = 316;
    m_gfx.blitIndexedBitmapScaledX2(0, btnY, 74, 640, 44, 640, pt4_sampler_pixels);

    // 5. Draw dynamic Blue values inside the genuine Sampler button slots (scaled 2x horizontally using drawPatternTextWide font 0 or drawText!)
    // Let's check the 640-wide coordinates in dat_1461:
    // Row 0 (btnY + 2): DISP: (%5u) at x = 440*2 = 880
    // Row 1 (btnY + 13): LOOP: (ON / OFF) at x = 368*2 = 736; POS: (%5u) at x = 440*2 = 880
    // Row 2 (btnY + 24): NOTE: (C-3) at x = 368*2 = 736; RANG: (%5u) at x = 440*2 = 880
    // Row 3 (btnY + 35): NOTE: (C-3) at x = 368*2 = 736
    const char* noteNames[] = {
        "C-1", "C#1", "D-1", "D#1", "E-1", "F-1", "F#1", "G-1", "G#1", "A-1", "A#1", "B-1",
        "C-2", "C#2", "D-2", "D#2", "E-2", "F-2", "F#2", "G-2", "G#2", "A-2", "A#2", "B-2",
        "C-3", "C#3", "D-3", "D#3", "E-3", "F-3", "F#3", "G-3", "G#3", "A-3", "A#3", "B-3"
    };
    char valBuf[32];

    // Helper lambda to draw 2x horizontally scaled 8x5 font so it matches the 2x horizontally scaled sampler bitmap!
    auto drawTextScaledX2 = [&](int x, int y, const char* str, uint32_t color) {
        int cx = x;
        while (*str) {
            uint8_t uc = (uint8_t)*str++;
            if (uc >= 'a' && uc <= 'z') uc = uc - 'a' + 'A';
            if (uc < 32 || uc >= 128) uc = ' ';
            int charIdx = uc - 32;
            for (int row = 0; row < PT4_FONT_ROWS; ++row) {
                uint8_t bits = pt4_font_normal[row * PT4_FONT_STRIDE + charIdx];
                for (int col = 0; col < 8; ++col) {
                    if (bits & (1 << (7 - col))) {
                        m_gfx.setPixel(cx + col * 2,     y + row, color);
                        m_gfx.setPixel(cx + col * 2 + 1, y + row, color);
                    }
                }
            }
            cx += 16;
        }
    };

    std::snprintf(valBuf, sizeof(valBuf), "%5u", (unsigned)dispLen);
    drawTextScaledX2(440 * 2, btnY + 3, valBuf, m_gfx.getPaletteColor(3));

    drawTextScaledX2(368 * 2, btnY + 14, smp.hasLoop() ? "ON " : "OFF", m_gfx.getPaletteColor(3));

    std::snprintf(valBuf, sizeof(valBuf), "%5u", (unsigned)m_samplerCursorPos);
    drawTextScaledX2(440 * 2, btnY + 14, valBuf, m_gfx.getPaletteColor(3));

    int noteIdx = std::clamp(m_samplerAuditionNote, 0, 35);
    drawTextScaledX2(368 * 2, btnY + 25, noteNames[noteIdx], m_gfx.getPaletteColor(3));

    unsigned rLen = (m_samplerSelEnd > m_samplerSelStart) ? (unsigned)(m_samplerSelEnd - m_samplerSelStart) : 0;
    std::snprintf(valBuf, sizeof(valBuf), "%5u", rLen);
    drawTextScaledX2(440 * 2, btnY + 25, valBuf, m_gfx.getPaletteColor(3));

    drawTextScaledX2(368 * 2, btnY + 36, noteNames[noteIdx], m_gfx.getPaletteColor(3));
}

std::string PT4UI::sysInfoText(int k) {
    char b[128];
    switch (k) {
        case 0: {
            SYSTEM_INFO si; GetNativeSystemInfo(&si);
            const char* arch = si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? "X64" :
                               si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64 ? "ARM64" : "X86";
            std::snprintf(b, sizeof(b), "%s %luC", arch, (unsigned long)si.dwNumberOfProcessors);
            return b;
        }
        case 1: return "SSE2";
        case 2: return "WIN32";
        case 3: {
            typedef LONG (WINAPI* RtlGetVersionFn)(OSVERSIONINFOW*);
            OSVERSIONINFOW vi; std::memset(&vi, 0, sizeof(vi)); vi.dwOSVersionInfoSize = sizeof(vi);
            HMODULE nt = GetModuleHandleW(L"ntdll.dll");
            RtlGetVersionFn fn = nt ? (RtlGetVersionFn)GetProcAddress(nt, "RtlGetVersion") : nullptr;
            if (fn && fn(&vi) == 0) { std::snprintf(b, sizeof(b), vi.dwBuildNumber >= 22000 ? "WIN11" : "WIN%lu", (unsigned long)vi.dwMajorVersion); return b; }
            return "WINDOWS";
        }
        case 4: case 5: {
            MEMORYSTATUSEX ms; ms.dwLength = sizeof(ms);
            if (!GlobalMemoryStatusEx(&ms)) return "?";
            unsigned long long v = (k == 4 ? ms.ullTotalPhys : ms.ullAvailPhys) / (1024ULL * 1024ULL);
            std::snprintf(b, sizeof(b), "%lluM", v);
            return b;
        }
        case 6: return "N/A";
        case 7: return "GDI";
        case 8: return "PT4LIB";
        case 9: return "GDI SOFTWARE BLIT";
        case 10: {
            RECT rc; HWND h = GetActiveWindow();
            if (h && GetClientRect(h, &rc)) { std::snprintf(b, sizeof(b), "WINDOW %ldX%ld", (long)(rc.right - rc.left), (long)(rc.bottom - rc.top)); return b; }
            return "WINDOW";
        }
        case 12: return "SOUND: " + m_audio.getBackendDisplayName() + " 48000 HZ";
        case 13: return PT4Vst::get().active() ? "MIXER: LIBPT4 + VST HOST" : "MIXER: LIBPT4 PAULA REPLAYER";
        case 14: return "GFX: SOFTWARE FRAMEBUFFER 1280X360";
        case 15: return "CLICK A GADGET TO CHANGE IT";
    }
    return "";
}

void PT4UI::leaveSetup() {
    m_screenMode = SCREEN_TRACKER;
    m_setupHeld = 0;
    setStatusMessage("ALL RIGHT");
}

void PT4UI::renderSetupScreen() {
    // Setup screen of the original ProTracker 4.1 (640x121 at x = 0..639, y = 0..120). The value texts
    // sit at the original positions (setup41_layout.i); the settings live in PT4Setup.
    uint32_t accent = m_gfx.getPaletteColor(3);
    char buf[48];
    if (m_setupPage != 0) {
        m_gfx.blitIndexedBitmap(0, 0, 640, 121, pt4_setup2_pixels);
        m_setup->render(1);
        return;
    }
    m_gfx.blitIndexedBitmap(0, 0, 640, 121, pt4_setup1_pixels);
    m_setup->render(0);

    // TEMPO / SPEED / TIMING
    std::snprintf(buf, sizeof(buf), "%3d", m_tracker.getTempo());
    m_gfx.drawTextTight(153, 3, buf, accent, 6);
    std::snprintf(buf, sizeof(buf), "%02d", m_tracker.getSpeed());
    m_gfx.drawTextTight(153, 14, buf, accent, 6);
    m_gfx.drawTextTight(162, 25, m_setupTimingVBL ? "VBL" : "CIA", accent, 6);

    // Color R/G/B sliders (x = 22..76, y = 46..74) + 4 color swatches
    uint32_t selCol = m_gfx.getPaletteColor(m_setupSelectedColor);
    int rVal = (selCol >> 16) & 0xFF, gVal = (selCol >> 8) & 0xFF, bVal = selCol & 0xFF;
    int rx = 22 + (rVal * 49) / 255, gx = 22 + (gVal * 49) / 255, bx = 22 + (bVal * 49) / 255;
    m_gfx.fillRect(22, 46, 54, 7, PT4Colors::Black);
    m_gfx.fillRect(22, 48, rx - 22, 3, 0xFFAA0000);
    m_gfx.fillRect(rx, 46, 4, 7, PT4Colors::Yellow);
    m_gfx.fillRect(22, 57, 54, 7, PT4Colors::Black);
    m_gfx.fillRect(22, 59, gx - 22, 3, 0xFF00AA00);
    m_gfx.fillRect(gx, 57, 4, 7, PT4Colors::Yellow);
    m_gfx.fillRect(22, 68, 54, 7, PT4Colors::Black);
    m_gfx.fillRect(22, 70, bx - 22, 3, 0xFF0044CC);
    m_gfx.fillRect(bx, 68, 4, 7, PT4Colors::Yellow);

    // Vertical rainbow color spectrum bar (x = 111..131, y = 46..96)
    for (int sy = 0; sy < 51; ++sy) {
        float h6 = ((float)sy / 50.0f) * 6.0f;
        int sector = (int)h6;
        float f = h6 - sector;
        int cr = 0, cg = 0, cb = 0;
        switch (sector % 6) {
            case 0: cr = 255; cg = (int)(f * 255); cb = 0; break;
            case 1: cr = (int)((1.0f - f) * 255); cg = 255; cb = 0; break;
            case 2: cr = 0; cg = 255; cb = (int)(f * 255); break;
            case 3: cr = 0; cg = (int)((1.0f - f) * 255); cb = 255; break;
            case 4: cr = (int)(f * 255); cg = 0; cb = 255; break;
            case 5: cr = 255; cg = 0; cb = (int)((1.0f - f) * 255); break;
        }
        m_gfx.drawLine(111, 46 + sy, 131, 46 + sy, 0xFF000000U | ((uint32_t)cr << 16) | ((uint32_t)cg << 8) | (uint32_t)cb);
    }

    // 4 live palette swatches; the selected one is framed, an armed COPY / SWAP / SPREAD blinks
    for (int s = 0; s < 4; ++s) {
        int sx = (s < 2) ? 81 : 94;
        int sy = (s % 2 == 0) ? 46 : 61;
        m_gfx.fillRect(sx, sy, 10, 12, m_gfx.getPaletteColor(s));
        if (s == m_setupSelectedColor) m_gfx.drawRect(sx - 1, sy - 1, 12, 14, m_palOp ? PT4Colors::White : PT4Colors::Yellow);
    }

    // active DEF1..DEF6 preset (grid x = 33, 64, 95 / y = 99, 110)
    if (m_setupThemePreset >= 0 && m_setupThemePreset < 6) {
        int dx = 33 + (m_setupThemePreset / 2) * 31;
        int dy = 99 + (m_setupThemePreset % 2) * 11;
        m_gfx.invertRect(dx + 1, dy + 1, 29, 9);
    }
    // armed palette operation: invert its button
    if (m_palOp == 1) m_gfx.invertRect(1, 78, 29, 9);
    if (m_palOp == 2) m_gfx.invertRect(1, 89, 29, 9);
    if (m_palOp == 3) m_gfx.invertRect(33, 78, 43, 9);

    // SOUND block (right)
    {
        std::string bn = m_audio.getBackendDisplayName();
        char ab[20];
        std::snprintf(ab, sizeof(ab), "%-15.15s", bn.c_str());
        m_gfx.drawText(488, 25, ab, accent);
    }
    std::snprintf(buf, sizeof(buf), "%2dCH", m_tracker.getNumChannels());
    m_gfx.drawText(472, 36, buf, accent);
    m_gfx.drawText(488, 47, "48000 HZ", accent);
    m_gfx.drawText(480, 58, m_setupFilter ? "ON " : "OFF", accent);
    std::snprintf(buf, sizeof(buf), "%3d %%", (m_audio.getMasterVolume() * 100 + 32) / 64);
    m_gfx.drawText(488, 91, buf, accent);
    std::snprintf(buf, sizeof(buf), "%3d %%", m_setupStereo);
    m_gfx.drawText(488, 102, buf, accent);
    {
        std::string bn2 = m_audio.getBackendDisplayName() + " 48 KHZ";
        char ab2[24];
        std::snprintf(ab2, sizeof(ab2), "%-20.20s", bn2.c_str());
        m_gfx.drawText(424, 113, ab2, accent);
    }
}

struct PT4PlstGad { int id, rep, x1, y1, x2, y2; };
static const PT4PlstGad pt4_plst_gads[] = {
    {0x01,1,0,0,11,9},{0x02,1,624,0,639,10},{0x04,1,269,0,320,10},
    {0x0a,0,624,11,639,21},{0x0b,0,624,109,639,120},{0x0e,0,624,22,639,108},
    {0x12,1,1,44,102,54},{0x13,1,1,33,102,43},{0x14,1,1,22,102,32},
    {0x15,1,103,55,210,65},{0x16,0,138,22,307,32},{0x17,1,211,55,320,65},{0x18,1,211,44,320,54},{0x19,1,211,33,320,43},
    {0x1a,0,309,77,320,86},{0x1b,0,309,99,320,109},{0x1c,1,309,66,320,76},{0x1d,1,309,110,320,120},{0x1e,1,103,33,210,43},
    {0x0f,0,2,77,303,118},{0x03,0,321,4,623,118},
};

static std::string plstTrim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    return s;
}

void PT4UI::renderPlstScreen() {
    m_gfx.blitIndexedBitmap(0, 0, 640, 121, pt4_plst_pixels);
    uint32_t mid = m_gfx.getPaletteColor(2);
    // Flatten removed CLEAR PRESETS, 3 DF disk slots, MOUNTL, and DELETE DISK
    m_gfx.fillRect(120, 0, 54, 11, mid);
    m_gfx.fillRect(120, 11, 201, 11, mid);
    m_gfx.fillRect(1, 55, 102, 11, mid);
    // Relabeled BROWSE (0x14) and ADD PATH (0x1e)
    m_gfx.drawAmigaButton(1, 22, 102, 11, "BROWSE");
    m_gfx.drawAmigaButton(103, 33, 108, 11, "ADD PATH");
    if (!m_plstLoaded) plstLoad();
    renderPlstText();
}

void PT4UI::renderPlstText() {
    uint32_t accent = m_gfx.getPaletteColor(3);
    char buf[96];
    // PATH / PRESETS fields
    std::string p = m_plstPath.empty() ? m_defaultSmpPath : m_plstPath;
    if (p.size() > 21) p = "..." + p.substr(p.size() - 18);
    m_gfx.drawText(140, 24, p, accent);
    std::snprintf(buf, sizeof(buf), "%d", (int)m_plst.size());
    m_gfx.drawText(176, 46, buf, accent);

    // lower left: the sample list of the current module (gadget 0x0f)
    int sel = m_tracker.getSelectedSampleIndex();
    for (int i = 0; i < 4; ++i) {
        int idx = m_plstSmpScroll + i + 1;
        if (idx > 31) break;
        const PT4Sample& s = m_tracker.getSample(idx);
        int py = 79 + i * 10;
        uint32_t col = (idx == sel) ? PT4Colors::White : accent;
        std::snprintf(buf, sizeof(buf), "%02d", idx);
        m_gfx.drawText(6, py, buf, col);
        std::string nm(s.name, strnlen(s.name, 22));
        m_gfx.drawText(24, py, nm.empty() ? std::string("----------------") : nm.substr(0, 17), col);
        std::snprintf(buf, sizeof(buf), "%+d", (int)s.finetune);
        m_gfx.drawText(176, py, buf, col);
        std::snprintf(buf, sizeof(buf), "%5u", s.length);
        m_gfx.drawText(192, py, buf, col);
        std::snprintf(buf, sizeof(buf), "%5u", s.loopStart);
        m_gfx.drawText(234, py, buf, col);
        std::snprintf(buf, sizeof(buf), "%4u", std::min<uint32_t>(s.loopLength, 9999));
        m_gfx.drawText(274, py, buf, col);
    }

    // right: the preset list (gadget 0x03), 14 rows
    const int rows = 14;
    for (int i = 0; i < rows; ++i) {
        int idx = m_plstScroll + i;
        if (idx >= (int)m_plst.size()) break;
        const PlstEntry& e = m_plst[idx];
        int py = 5 + i * 8;
        uint32_t col = (idx == m_plstSel) ? m_gfx.getPaletteColor(0) : accent;
        if (idx == m_plstSel) m_gfx.fillRect(322, py - 1, 300, 9, accent);
        std::snprintf(buf, sizeof(buf), "%-4.4s %-22.22s %6u %+d", e.disk.c_str(), e.name.empty() ? "----------------------" : e.name.c_str(), e.length, e.finetune);
        m_gfx.drawText(324, py, buf, col);
    }
    // scroll thumb of the preset list
    int maxScroll = std::max(0, (int)m_plst.size() - rows);
    int ty = 22 + (maxScroll ? (m_plstScroll * 70) / maxScroll : 0);
    m_gfx.fillRect(627, ty, 9, 14, m_gfx.getPaletteColor(2));
}

void PT4UI::plstLoad() {
    m_plstLoaded = true;
    m_plst.clear();
    FILE* f = fopen(cfgPath("pt4_plst.txt").c_str(), "rb");
    if (!f) return;
    char line[2048];
    while (fgets(line, sizeof(line), f)) {
        std::string l = plstTrim(line);
        if (l.rfind("PATH=", 0) == 0) { m_plstPath = l.substr(5); continue; }
        if (l.rfind("DISK=", 0) == 0) { m_plstDisk = l.substr(5); continue; }
        // disk|name|length|loopstart|looplen|finetune|path
        std::vector<std::string> f7;
        size_t pos = 0;
        for (int k = 0; k < 6; ++k) {
            size_t b = l.find('|', pos);
            if (b == std::string::npos) break;
            f7.push_back(l.substr(pos, b - pos));
            pos = b + 1;
        }
        if (f7.size() != 6) continue;
        PlstEntry e;
        e.disk = f7[0]; e.name = f7[1];
        e.length = (uint32_t)strtoul(f7[2].c_str(), nullptr, 10);
        e.loopStart = (uint32_t)strtoul(f7[3].c_str(), nullptr, 10);
        e.loopLength = (uint32_t)strtoul(f7[4].c_str(), nullptr, 10);
        e.finetune = atoi(f7[5].c_str());
        e.path = l.substr(pos);
        m_plst.push_back(e);
    }
    fclose(f);
}

void PT4UI::plstSave() {
    FILE* f = fopen(cfgPath("pt4_plst.txt").c_str(), "wb");
    if (!f) { setStatusMessage("PLST SAVE ERROR"); return; }
    fprintf(f, "PATH=%s\nDISK=%s\n", m_plstPath.c_str(), m_plstDisk.c_str());
    for (const PlstEntry& e : m_plst)
        fprintf(f, "%s|%s|%u|%u|%u|%d|%s\n", e.disk.c_str(), e.name.c_str(), e.length, e.loopStart, e.loopLength, e.finetune, e.path.c_str());
    fclose(f);
    setStatusMessage("PLST SAVED");
}

void PT4UI::plstPrint() {
    FILE* f = fopen(cfgPath("pt4_plst_print.txt").c_str(), "wb");
    if (!f) { setStatusMessage("PRINT ERROR"); return; }
    fprintf(f, "PROTRACKER SAMPLE LIST (%d PRESETS)\r\n\r\n", (int)m_plst.size());
    fprintf(f, "DISK  SAMPLENAME              FINE  LENGTH  REPEAT  REPLEN\r\n");
    for (const PlstEntry& e : m_plst)
        fprintf(f, "%-5.5s %-22.22s %+4d %7u %7u %7u\r\n", e.disk.c_str(), e.name.c_str(), e.finetune, e.length, e.loopStart, e.loopLength);
    fclose(f);
    setStatusMessage("PLST PRINTED");
}

static int detectFileKindByHeader(const std::string& path) {
    FILE* fp = fopen(path.c_str(), "rb");
    if (!fp) return 0;
    uint8_t buf[1084] = {};
    size_t got = fread(buf, 1, sizeof(buf), fp);
    fclose(fp);
    if (got >= 12) {
        if (std::memcmp(buf, "RIFF", 4) == 0 && std::memcmp(buf + 8, "WAVE", 4) == 0) return 1; // WAV sample
        if (std::memcmp(buf, "FORM", 4) == 0 &&
            (std::memcmp(buf + 8, "8SVX", 4) == 0 || std::memcmp(buf + 8, "16SV", 4) == 0 ||
             std::memcmp(buf + 8, "AIFF", 4) == 0 || std::memcmp(buf + 8, "AIFC", 4) == 0)) return 1; // IFF/AIFF sample
        if (std::memcmp(buf, "Extended Module:", 16) == 0) return -1; // XM
        if (std::memcmp(buf, "IMPM", 4) == 0 || std::memcmp(buf, "MThd", 4) == 0) return -1; // IT / MIDI
    }
    if (got >= 48 && std::memcmp(buf + 44, "SCRM", 4) == 0) return -1; // S3M
    if (got >= 1084) {
        const char* sig = (const char*)(buf + 1080);
        if (std::memcmp(sig, "M.K.", 4) == 0 || std::memcmp(sig, "M!K!", 4) == 0 ||
            std::memcmp(sig, "FLT4", 4) == 0 || std::memcmp(sig, "FLT8", 4) == 0 ||
            std::memcmp(sig, "OCTA", 4) == 0 || std::memcmp(sig, "CD81", 4) == 0) return -1;
        if (sig[0] >= '1' && sig[0] <= '9' && std::memcmp(sig + 1, "CHN", 3) == 0) return -1;
        if (sig[0] >= '0' && sig[0] <= '9' && sig[1] >= '0' && sig[1] <= '9' && std::memcmp(sig + 2, "CH", 2) == 0) return -1;
    }
    return 0;
}

static bool saveSampleIff8Svx(const PT4Sample& smp, const std::string& full);

void PT4UI::plstAddPath() {
    std::string dir = m_plstPath.empty() ? m_defaultSmpPath : m_plstPath;
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec)) { setStatusMessage("DIRECTORY NOT FOUND"); return; }
    std::string diskLabel = !m_plstDisk.empty() ? m_plstDisk : std::filesystem::path(dir).filename().string();
    if (diskLabel.empty()) diskLabel = "LOCAL";
    if (diskLabel.size() > 12) diskLabel.resize(12);
    PT4Sample backup = m_tracker.getSelectedSample();
    int added = 0;
    for (auto it = std::filesystem::directory_iterator(dir, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2)) continue;
        std::string ext = it->path().extension().string();
        for (char& c : ext) c = (char)std::tolower((unsigned char)c);
        bool isKnownSmpExt = (ext == ".wav" || ext == ".iff" || ext == ".8svx" || ext == ".svx" ||
                              ext == ".smp" || ext == ".raw" || ext == ".aif" || ext == ".aiff" || ext == ".sam");
        if (!isKnownSmpExt) {
            if (!ext.empty()) continue;
            if (detectFileKindByHeader(it->path().string()) < 0) continue; // skip extensionless modules
        }
        if (it->file_size(e2) > 4u * 1024 * 1024) continue;
        std::string full = it->path().string();
        bool dup = false;
        for (const PlstEntry& pe : m_plst) if (pe.path == full) { dup = true; break; }
        if (dup) continue;
        if (!loadSampleFromFile(full)) continue;
        const PT4Sample& s = m_tracker.getSelectedSample();
        PlstEntry e;
        e.disk = diskLabel; e.path = full;
        e.name = it->path().stem().string().substr(0, 22);
        e.length = s.length; e.loopStart = s.loopStart; e.loopLength = s.loopLength; e.finetune = s.finetune;
        m_plst.push_back(e);
        if (++added >= 1000) break;
    }
    m_tracker.getSelectedSample() = backup; // scanning must not touch the song
    char b[48];
    std::snprintf(b, sizeof(b), "%d PRESETS ADDED", added);
    setStatusMessage(b);
}

void PT4UI::plstLoadEntry(int idx) {
    if (idx < 0 || idx >= (int)m_plst.size()) return;
    const PlstEntry& e = m_plst[idx];
    if (e.path.empty() || !loadSampleFromFile(e.path)) { setStatusMessage("PRESET HAS NO SAMPLE FILE"); return; }
    m_screenMode = SCREEN_TRACKER;
}

void PT4UI::handlePlstGadget(int id, int x, int y, bool right) {
    if (!m_plstLoaded) plstLoad();
    const int rows = 14;
    int maxScroll = std::max(0, (int)m_plst.size() - rows);
    switch (id) {
        case 0x01: case 0x02: case 0x04:
            plstSave();
            m_screenMode = SCREEN_TRACKER;
            setStatusMessage("ALL RIGHT");
            break;
        case 0x0a: m_plstScroll = std::max(0, m_plstScroll - 1); break;
        case 0x0b: m_plstScroll = std::min(maxScroll, m_plstScroll + 1); break;
        case 0x0e: m_plstScroll = std::clamp(((y - 22) * maxScroll) / 86, 0, maxScroll); break;
        case 0x03: {
            int idx = m_plstScroll + (y - 4) / 8;
            if (idx < 0 || idx >= (int)m_plst.size()) break;
            if (idx == m_plstSel || right) plstLoadEntry(idx);
            else m_plstSel = idx;
            break;
        }
        case 0x0f: {
            int idx = m_plstSmpScroll + (y - 78) / 10 + 1;
            if (idx >= 1 && idx <= 31) m_tracker.selectSample(idx);
            break;
        }
        case 0x1a: m_plstSmpScroll = std::max(0, m_plstSmpScroll - 1); break;
        case 0x1b: m_plstSmpScroll = std::min(27, m_plstSmpScroll + 1); break;
        case 0x1c: m_plstSmpScroll = std::max(0, m_plstSmpScroll - 4); break;
        case 0x1d: m_plstSmpScroll = std::min(27, m_plstSmpScroll + 4); break;
        case 0x14: { // BROWSE folder
            std::string picked = browseFolderDialog(GetActiveWindow(), "Select PLST Samples Folder");
            if (!picked.empty()) {
                m_plstPath = picked;
                std::string dn = std::filesystem::path(picked).filename().string();
                m_plstDisk = dn.empty() ? std::string("LOCAL") : dn.substr(0, 12);
                plstSave();
                setStatusMessage("PLST PATH SELECTED");
            }
            break;
        }
        case 0x13: { // INSERT the selected sample as a preset and persist it to an .iff file
            const PT4Sample& s = m_tracker.getSelectedSample();
            if (s.pcmData.empty()) { setStatusMessage("SAMPLE IS EMPTY"); break; }
            std::string dir = !m_plstPath.empty() ? m_plstPath : (!m_defaultSmpPath.empty() ? m_defaultSmpPath : m_currentDir);
            std::error_code ec;
            if (!dir.empty()) std::filesystem::create_directories(dir, ec);
            std::string rawName(s.name, strnlen(s.name, 22));
            std::string fileBase = plstTrim(rawName);
            for (char& c : fileBase) {
                if (c == ' ' || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
                    c = '_';
            }
            if (fileBase.empty()) fileBase = "sample";
            std::filesystem::path outPath = std::filesystem::path(dir) / (fileBase + ".iff");
            for (int n = 1; std::filesystem::exists(outPath, ec) && n < 1000; ++n)
                outPath = std::filesystem::path(dir) / (fileBase + "_" + std::to_string(n) + ".iff");
            if (!saveSampleIff8Svx(s, outPath.string())) { setStatusMessage("SAMPLE SAVE ERROR"); break; }
            PlstEntry e;
            std::string dn = !m_plstDisk.empty() ? m_plstDisk : std::filesystem::path(dir).filename().string();
            e.disk = dn.empty() ? std::string("LOCAL") : dn.substr(0, 12);
            e.name = rawName.empty() ? fileBase.substr(0, 22) : rawName;
            e.length = s.length; e.loopStart = s.loopStart; e.loopLength = s.loopLength; e.finetune = s.finetune;
            e.path = outPath.string();
            int at = (m_plstSel >= 0 && m_plstSel < (int)m_plst.size()) ? m_plstSel + 1 : (int)m_plst.size();
            m_plst.insert(m_plst.begin() + at, e);
            m_plstSel = at;
            plstSave();
            setStatusMessage("PRESET INSERTED");
            break;
        }
        case 0x12:
            if (m_plstSel >= 0 && m_plstSel < (int)m_plst.size()) {
                m_plst.erase(m_plst.begin() + m_plstSel);
                if (m_plstSel >= (int)m_plst.size()) m_plstSel = (int)m_plst.size() - 1;
                setStatusMessage("PRESET DELETED");
            } else setStatusMessage("NO PRESET SELECTED");
            break;
        case 0x15:
            openConfirm("CLEAR PLST ?", [this](bool ok) { if (ok) { m_plst.clear(); m_plstSel = -1; m_plstScroll = 0; } });
            break;
        case 0x16:
            openPrompt("PLST PATH", m_plstPath.empty() ? m_defaultSmpPath : m_plstPath, 200, false,
                       [this](const std::string& s) { m_plstPath = plstTrim(s); });
            break;
        case 0x1e: // ADD PATH
            plstAddPath();
            plstSave();
            break;
        case 0x17: plstPrint(); break;
        case 0x18: plstSave(); break;
        case 0x19: plstLoad(); setStatusMessage("PLST LOADED"); break;
        default: break;
    }
    (void)x;
}

// ---- PLAYLIST & RADIO -------------------------------------------------------
void PT4UI::setPlaylistMode(bool on) {
    m_playlistMode = on;
    if (m_playlistMode) m_radioMode = false;
    m_audio.setSongLoop(!m_playlistMode && !m_radioMode);
}

void PT4UI::setRadioMode(bool on) {
    m_radioMode = on;
    if (m_radioMode && m_playlistMode) {
        m_playlistMode = false;
        playlistSave();
    }
    m_audio.setSongLoop(!m_playlistMode && !m_radioMode);
}

void PT4UI::playlistLoad() {
    m_playlistLoaded = true;
    m_playlist.clear();
    FILE* f = fopen(cfgPath("pt4_playlist.txt").c_str(), "rb");
    if (!f) return;
    char line[2048];
    while (fgets(line, sizeof(line), f)) {
        std::string l = plstTrim(line);
        if (l.empty()) continue;
        if (l.rfind("MODE=", 0) == 0) {
            bool wantPl = (atoi(l.c_str() + 5) != 0);
            if (wantPl && !m_radioMode) m_playlistMode = true;
            continue;
        }
        if (l.rfind("TYPE=", 0) == 0) { m_playlistPlayType = std::clamp(atoi(l.c_str() + 5), 0, 2); continue; }
        if (l.rfind("PLAYING=", 0) == 0) { m_playlistPlayingIdx = atoi(l.c_str() + 8); continue; }
        PlaylistItem item;
        item.path = l;
        item.title = fs::path(l).filename().string();
        m_playlist.push_back(item);
    }
    fclose(f);
    if (m_radioMode) m_playlistMode = false;
    m_audio.setSongLoop(!m_playlistMode && !m_radioMode);
}

void PT4UI::playlistSave() {
    FILE* f = fopen(cfgPath("pt4_playlist.txt").c_str(), "wb");
    if (!f) return;
    fprintf(f, "MODE=%d\nTYPE=%d\nPLAYING=%d\n", m_playlistMode ? 1 : 0, m_playlistPlayType, m_playlistPlayingIdx);
    for (const auto& it : m_playlist) {
        fprintf(f, "%s\n", it.path.c_str());
    }
    fclose(f);
}

void PT4UI::playlistAddFiles() {
    std::vector<char> buf(65536, 0);
    OPENFILENAMEA ofn;
    std::memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = "Tracker Modules (*.mod;*.xmod;*.xm;*.s3m;*.it;*.mid)\0*.mod;*.xmod;*.xm;*.s3m;*.it;*.mid;*.midi\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = (DWORD)buf.size();
    ofn.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameA(&ofn)) return;

    const char* p = buf.data();
    std::string dir(p);
    p += dir.size() + 1;
    int added = 0;
    if (*p == '\0') {
        PlaylistItem item{ dir, fs::path(dir).filename().string() };
        m_playlist.push_back(item);
        added = 1;
    } else {
        while (*p) {
            std::string fn(p);
            p += fn.size() + 1;
            std::string full = (fs::path(dir) / fn).string();
            m_playlist.push_back({ full, fn });
            added++;
        }
    }
    if (added > 0) {
        setPlaylistMode(true);
        if (m_playlistSel < 0) m_playlistSel = 0;
        playlistSave();
        setStatusMessage(std::to_string(added) + " TRACK(S) ADDED");
    }
}

void PT4UI::playlistPlayIndex(int idx) {
    if (idx < 0 || idx >= (int)m_playlist.size()) return;
    stopPlayback();
    m_playlistPlayingIdx = idx;
    m_playlistSel = idx;
    const std::string& path = m_playlist[idx].path;
    if (!loadAnySongFile(path)) {
        setStatusMessage("PLAYLIST LOAD ERR: " + m_playlist[idx].title);
        return;
    }
    playlistSave();
    startPlaybackInternal(0, false);
    setStatusMessage("PLAYLIST: " + m_playlist[idx].title);
}

void PT4UI::playlistAdvance() {
    if (m_playlist.empty()) { stopPlayback(); return; }
    int n = (int)m_playlist.size();
    int nextIdx = m_playlistPlayingIdx;
    if (m_playlistPlayType == 2) { // RANDOM
        if (n == 1) nextIdx = 0;
        else {
            static std::mt19937 rng((unsigned)std::time(nullptr));
            do { nextIdx = (int)(rng() % n); } while (nextIdx == m_playlistPlayingIdx);
        }
    } else if (m_playlistPlayType == 1) { // REPEAT
        nextIdx = (m_playlistPlayingIdx + 1) % n;
    } else { // SEQ
        nextIdx = m_playlistPlayingIdx + 1;
        if (nextIdx >= n) {
            stopPlayback();
            m_playlistPlayingIdx = -1;
            setStatusMessage("PLAYLIST FINISHED");
            return;
        }
    }
    playlistPlayIndex(nextIdx);
}

void PT4UI::renderPlaylistScreen() {
    if (!m_playlistLoaded) playlistLoad();
    uint32_t mid = m_gfx.getPaletteColor(2);
    uint32_t fg  = m_gfx.getPaletteColor(1);
    uint32_t dark = m_gfx.getPaletteColor(0);
    uint32_t accent = m_gfx.getPaletteColor(3);

    // Left panel container (x = 0..319, y = 0..120)
    m_gfx.fillRect(0, 0, 320, 121, mid);
    m_gfx.drawRect(0, 0, 320, 121, dark);

    // Row 0 (y = 0..10): Title + PLAYLIST ON/OFF + EXIT
    m_gfx.fillRect(1, 1, 178, 10, mid);
    m_gfx.drawLine(1, 1, 178, 1, fg);
    m_gfx.drawLine(1, 1, 1, 10, fg);
    m_gfx.drawLine(1, 10, 178, 10, dark);
    m_gfx.drawTextBold(6, 2, "PLAYLIST EDITOR");
    m_gfx.drawAmigaButton(180, 0, 88, 11, m_playlistMode ? "PLAY:ON" : "PLAY:OFF", m_playlistMode);
    m_gfx.drawAmigaButton(268, 0, 52, 11, "EXIT");

    // Row 1 (y = 11..21): ADD FILE, ADD CUR, UP, DN, DEL, CLR
    m_gfx.drawAmigaButton(0,   11, 80, 11, "ADD FILE");
    m_gfx.drawAmigaButton(80,  11, 78, 11, "ADD CUR");
    m_gfx.drawAmigaButton(158, 11, 36, 11, "UP");
    m_gfx.drawAmigaButton(194, 11, 36, 11, "DN");
    m_gfx.drawAmigaButton(230, 11, 44, 11, "DEL");
    m_gfx.drawAmigaButton(274, 11, 46, 11, "CLR");

    // Row 2 (y = 22..32): SEQ, REPEAT, RANDOM, PLAY, SAVE
    m_gfx.drawAmigaButton(0,   22, 64, 11, "SEQ",    m_playlistPlayType == 0);
    m_gfx.drawAmigaButton(64,  22, 66, 11, "REPEAT", m_playlistPlayType == 1);
    m_gfx.drawAmigaButton(130, 22, 66, 11, "RANDOM", m_playlistPlayType == 2);
    m_gfx.drawAmigaButton(196, 22, 62, 11, "PLAY");
    m_gfx.drawAmigaButton(258, 22, 62, 11, "SAVE");

    // List box (x = 2..305, y = 34..119)
    m_gfx.fillRect(2, 34, 304, 85, dark);
    m_gfx.drawLine(2, 34, 305, 34, dark);
    m_gfx.drawLine(2, 118, 305, 118, fg);

    const int rows = 10;
    int maxScroll = std::max(0, (int)m_playlist.size() - rows);
    if (m_playlistScroll > maxScroll) m_playlistScroll = maxScroll;
    for (int i = 0; i < rows; ++i) {
        int idx = m_playlistScroll + i;
        if (idx >= (int)m_playlist.size()) break;
        int py = 36 + i * 8;
        bool isSel = (idx == m_playlistSel);
        bool isPlaying = (idx == m_playlistPlayingIdx);
        if (isSel) m_gfx.fillRect(3, py - 1, 301, 8, accent);
        uint32_t col = isSel ? dark : (isPlaying ? PT4Colors::White : accent);
        char line[64];
        std::snprintf(line, sizeof(line), "%c%02d. %-31.31s", isPlaying ? '>' : ' ', idx + 1, m_playlist[idx].title.c_str());
        m_gfx.drawText(5, py, line, col);
    }

    // Scrollbar (x = 307..319, y = 34..119)
    m_gfx.drawAmigaButton(307, 34, 13, 11, "^");
    m_gfx.fillRect(307, 45, 13, 64, dark);
    int thumbY = 46 + (maxScroll > 0 ? (m_playlistScroll * 48) / maxScroll : 0);
    m_gfx.fillRect(309, thumbY, 9, 14, mid);
    m_gfx.drawAmigaButton(307, 109, 13, 11, "v");
}

void PT4UI::handlePlaylistClick(int x, int y, bool rightButton) {
    if (!m_playlistLoaded) playlistLoad();
    const int rows = 10;
    int maxScroll = std::max(0, (int)m_playlist.size() - rows);

    if (y <= 10) {
        if (x >= 180 && x < 268) {
            setPlaylistMode(!m_playlistMode);
            playlistSave();
            setStatusMessage(m_playlistMode ? "PLAYLIST ON" : "PLAYLIST OFF");
        } else if (x >= 268) {
            playlistSave();
            m_screenMode = SCREEN_TRACKER;
            setStatusMessage("ALL RIGHT");
        }
        return;
    }
    if (y >= 11 && y <= 21) {
        if (x < 80) {
            playlistAddFiles();
        } else if (x < 158) {
            if (!m_modulePath.empty()) {
                m_playlist.push_back({ m_modulePath, fs::path(m_modulePath).filename().string() });
                m_playlistSel = (int)m_playlist.size() - 1;
                if (m_audio.isPlaying() || m_playlistPlayingIdx < 0) m_playlistPlayingIdx = m_playlistSel;
                setPlaylistMode(true);
                playlistSave();
                setStatusMessage("CURRENT MODULE ADDED");
            } else {
                setStatusMessage("NO FILE PATH FOR CURRENT");
            }
        } else if (x < 194) { // UP
            if (m_playlistSel > 0 && m_playlistSel < (int)m_playlist.size()) {
                std::swap(m_playlist[m_playlistSel], m_playlist[m_playlistSel - 1]);
                if (m_playlistPlayingIdx == m_playlistSel) m_playlistPlayingIdx--;
                else if (m_playlistPlayingIdx == m_playlistSel - 1) m_playlistPlayingIdx++;
                m_playlistSel--;
                playlistSave();
            }
        } else if (x < 230) { // DN
            if (m_playlistSel >= 0 && m_playlistSel + 1 < (int)m_playlist.size()) {
                std::swap(m_playlist[m_playlistSel], m_playlist[m_playlistSel + 1]);
                if (m_playlistPlayingIdx == m_playlistSel) m_playlistPlayingIdx++;
                else if (m_playlistPlayingIdx == m_playlistSel + 1) m_playlistPlayingIdx--;
                m_playlistSel++;
                playlistSave();
            }
        } else if (x < 274) { // DEL
            if (m_playlistSel >= 0 && m_playlistSel < (int)m_playlist.size()) {
                m_playlist.erase(m_playlist.begin() + m_playlistSel);
                if (m_playlistPlayingIdx == m_playlistSel) m_playlistPlayingIdx = -1;
                else if (m_playlistPlayingIdx > m_playlistSel) m_playlistPlayingIdx--;
                if (m_playlistSel >= (int)m_playlist.size()) m_playlistSel = (int)m_playlist.size() - 1;
                playlistSave();
                setStatusMessage("TRACK REMOVED");
            }
        } else { // CLR
            m_playlist.clear();
            m_playlistSel = -1;
            m_playlistPlayingIdx = -1;
            m_playlistScroll = 0;
            playlistSave();
            setStatusMessage("PLAYLIST CLEARED");
        }
        return;
    }
    if (y >= 22 && y <= 32) {
        if (x < 64) { m_playlistPlayType = 0; playlistSave(); setStatusMessage("MODE: SEQUENCE"); }
        else if (x < 130) { m_playlistPlayType = 1; playlistSave(); setStatusMessage("MODE: REPEAT"); }
        else if (x < 196) { m_playlistPlayType = 2; playlistSave(); setStatusMessage("MODE: RANDOM"); }
        else if (x < 258) {
            if (!m_playlist.empty()) {
                setPlaylistMode(true);
                int idx = (m_playlistSel >= 0 && m_playlistSel < (int)m_playlist.size()) ? m_playlistSel : 0;
                playlistPlayIndex(idx);
            } else setStatusMessage("PLAYLIST IS EMPTY");
        } else {
            playlistSave();
            setStatusMessage("PLAYLIST SAVED");
        }
        return;
    }
    // Scrollbar
    if (x >= 307 && y >= 34) {
        if (y < 45) m_playlistScroll = std::max(0, m_playlistScroll - 1);
        else if (y >= 109) m_playlistScroll = std::min(maxScroll, m_playlistScroll + 1);
        else m_playlistScroll = std::clamp(((y - 45) * maxScroll) / 64, 0, maxScroll);
        return;
    }
    // Track list click
    if (x >= 2 && x <= 305 && y >= 34 && y <= 118) {
        int idx = m_playlistScroll + (y - 35) / 8;
        if (idx >= 0 && idx < (int)m_playlist.size()) {
            if (idx == m_playlistSel || rightButton) {
                setPlaylistMode(true);
                playlistPlayIndex(idx);
            } else {
                m_playlistSel = idx;
            }
        }
    }
}

static std::string urlDecodeSimple(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit((unsigned char)s[i + 1]) && std::isxdigit((unsigned char)s[i + 2])) {
            char hex[3] = { s[i + 1], s[i + 2], 0 };
            out.push_back((char)std::strtol(hex, nullptr, 16));
            i += 2;
        } else if (s[i] == '+') {
            out.push_back(' ');
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

static bool httpGetBytesWin(const std::string& url, std::vector<uint8_t>& outBytes) {
    outBytes.clear();
    std::wstring wurl(url.begin(), url.end());
    URL_COMPONENTS uc;
    std::memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {}, path[2048] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(wurl.c_str(), (DWORD)wurl.size(), 0, &uc)) return false;

    HINTERNET hSession = WinHttpOpen(L"ProTracker4.1/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return false;
    WinHttpSetTimeouts(hSession, 8000, 8000, 8000, 15000);
    HINTERNET hConn = WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!hConn) { WinHttpCloseHandle(hSession); return false; }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) { WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSession); return false; }

    bool ok = false;
    if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hReq, nullptr)) {
        DWORD status = 0, stSz = sizeof(status);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &stSz, WINHTTP_NO_HEADER_INDEX);
        if (status >= 200 && status < 400) {
            DWORD avail = 0;
            while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                if (outBytes.size() + avail > 16u * 1024 * 1024) break;
                size_t cur = outBytes.size();
                outBytes.resize(cur + avail);
                DWORD read = 0;
                if (!WinHttpReadData(hReq, outBytes.data() + cur, avail, &read)) break;
                outBytes.resize(cur + read);
                ok = true;
            }
        }
    }
    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSession);
    return ok && !outBytes.empty();
}

static bool fetchRandomFromModArchive(std::vector<uint8_t>& outBytes, std::string& outName) {
    std::vector<uint8_t> htmlBytes;
    if (!httpGetBytesWin("https://modarchive.org/index.php?request=view_random", htmlBytes)) return false;
    std::string html(htmlBytes.begin(), htmlBytes.end());
    size_t pos = html.find("downloads.php?moduleid=");
    if (pos == std::string::npos) return false;
    size_t start = html.rfind("http", pos);
    if (start == std::string::npos || pos - start > 64) return false;
    size_t end = html.find_first_of("\"'<> \r\n", pos);
    if (end == std::string::npos) end = html.size();
    std::string dlUrl = html.substr(start, end - start);
    size_t hash = dlUrl.find('#');
    if (hash != std::string::npos) {
        outName = urlDecodeSimple(dlUrl.substr(hash + 1));
        dlUrl = dlUrl.substr(0, hash);
    } else {
        outName = "modarchive_random.mod";
    }
    if (!httpGetBytesWin(dlUrl, outBytes) || outBytes.size() < 128) return false;
    std::string head((const char*)outBytes.data(), std::min<size_t>(outBytes.size(), 16));
    if (head.find("<html") != std::string::npos || head.find("<!DOC") != std::string::npos) return false;
    return true;
}

static std::vector<std::string> extractHrefLinks(const std::string& html) {
    std::vector<std::string> links;
    size_t p = 0;
    while ((p = html.find("href=\"", p)) != std::string::npos) {
        p += 6;
        size_t q = html.find('"', p);
        if (q == std::string::npos) break;
        std::string l = html.substr(p, q - p);
        p = q + 1;
        if (l.empty() || l[0] == '?' || l[0] == '/' || l == "../" || l == "./") continue;
        if (l.rfind("http", 0) == 0) continue;
        links.push_back(l);
    }
    return links;
}

static bool fetchRandomFromModland(std::vector<uint8_t>& outBytes, std::string& outName, std::mt19937& rng) {
    std::string url = "https://modland.ziphoid.com/pub/modules/Protracker/";
    for (int depth = 0; depth < 3; ++depth) {
        std::vector<uint8_t> idxBytes;
        if (!httpGetBytesWin(url, idxBytes)) return false;
        std::string html(idxBytes.begin(), idxBytes.end());
        auto links = extractHrefLinks(html);
        if (links.empty()) return false;
        std::vector<std::string> dirs, files;
        for (const auto& l : links) {
            if (l.back() == '/') dirs.push_back(l);
            else {
                std::string low = l;
                for (char& c : low) c = (char)std::tolower((unsigned char)c);
                if (low.find(".mod") != std::string::npos || low.find(".xm") != std::string::npos ||
                    low.find(".s3m") != std::string::npos || low.find(".it") != std::string::npos)
                    files.push_back(l);
            }
        }
        if (!files.empty() && (dirs.empty() || (rng() % 3) != 0 || depth == 2)) {
            std::string pick = files[rng() % files.size()];
            outName = urlDecodeSimple(pick);
            std::string fullUrl = url + pick;
            if (!httpGetBytesWin(fullUrl, outBytes) || outBytes.size() < 128) return false;
            return true;
        }
        if (dirs.empty()) return false;
        url += dirs[rng() % dirs.size()];
    }
    return false;
}

void PT4UI::radioNextTrack() {
    if (m_radioBusy.load()) {
        setStatusMessage("RADIO: STILL TUNING...");
        return;
    }
    setStatusMessage("RADIO: TUNING...");
    m_radioBusy.store(true);
    std::thread([this]() {
        static std::mt19937 rng((unsigned)(std::time(nullptr) ^ std::clock()));
        std::vector<uint8_t> bytes;
        std::string fname;
        bool firstModland = (rng() % 2) != 0;
        bool ok = firstModland ? fetchRandomFromModland(bytes, fname, rng)
                               : fetchRandomFromModArchive(bytes, fname);
        if (!ok) {
            ok = firstModland ? fetchRandomFromModArchive(bytes, fname)
                              : fetchRandomFromModland(bytes, fname, rng);
        }
        std::lock_guard<std::mutex> lk(m_radioMutex);
        if (ok) {
            m_radioBytes = std::move(bytes);
            m_radioFilename = fname;
            m_radioError.clear();
        } else {
            m_radioError = "RADIO: CONNECTION ERROR";
        }
        m_radioReady = true;
        m_radioBusy.store(false);
    }).detach();
}

void PT4UI::radioApplyReady() {
    std::vector<uint8_t> bytes;
    std::string fname, err;
    {
        std::lock_guard<std::mutex> lk(m_radioMutex);
        if (!m_radioReady) return;
        m_radioReady = false;
        bytes = std::move(m_radioBytes);
        fname = m_radioFilename;
        err = m_radioError;
    }
    if (!m_radioMode) return;
    if (!err.empty() || bytes.empty()) {
        setStatusMessage(err.empty() ? "RADIO: LOAD ERROR" : err);
        return;
    }
    for (char& c : fname) {
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
    }
    if (fname.empty()) fname = "radio_track.mod";

    std::string targetPath;
    bool keepSaved = (m_opt && m_opt->radioSaveSongs);
    std::error_code ec;
    if (keepSaved) {
        std::string radioDir = m_radioDir;
        if (radioDir.empty()) {
            char exeBuf[MAX_PATH] = "";
            if (GetModuleFileNameA(nullptr, exeBuf, MAX_PATH)) {
                radioDir = (fs::path(exeBuf).parent_path() / "RADIO").string();
            } else {
                radioDir = "RADIO";
            }
        }
        fs::create_directories(radioDir, ec);
        fs::path p = fs::path(radioDir) / fname;
        if (fs::exists(p, ec)) {
            std::string stem = p.stem().string(), ext = p.extension().string();
            for (int i = 1; i < 1000 && fs::exists(p, ec); ++i)
                p = fs::path(radioDir) / (stem + "_" + std::to_string(i) + ext);
        }
        targetPath = p.string();
    } else {
        targetPath = cfgPath(("pt4_radio_tmp_" + fname).c_str());
    }

    FILE* fp = fopen(targetPath.c_str(), "wb");
    if (!fp) { setStatusMessage("RADIO: FILE WRITE ERROR"); return; }
    fwrite(bytes.data(), 1, bytes.size(), fp);
    fclose(fp);

    stopPlayback();
    bool loaded = loadAnySongFile(targetPath);
    if (!keepSaved) std::remove(targetPath.c_str());

    if (!loaded) {
        setStatusMessage("RADIO: UNSUPPORTED FORMAT");
        return;
    }
    m_diskOpFileName = fname;
    startPlaybackInternal(0, false);
    setStatusMessage("RADIO: " + fname);
}

std::string PT4UI::infoAuthor() const {
    std::string a = m_tracker.songInfo().author;
    while (!a.empty() && a.back() == ' ') a.pop_back();
    if (!a.empty()) return a;
    // like pt_124E: look for "by", "(c)", "#" or "/" in the sample names
    for (int i = 1; i <= 31; ++i) {
        const PT4Sample& sm = m_tracker.getSample(i);
        std::string n(sm.name, strnlen(sm.name, 22));
        for (int k = (int)n.size() - 1; k >= 0; --k) {
            size_t skip = 0;
            auto low = [&](size_t j) { return j < n.size() ? (char)std::tolower((unsigned char)n[j]) : '\0'; };
            bool boundary = (k == 0 || n[k - 1] == ' ');
            if (boundary && low(k) == 'b' && low(k + 1) == 'y') skip = 2;
            else if (low(k) == '(' && low(k + 1) == 'c' && n[k + 2 < (int)n.size() ? k + 2 : k] == ')') skip = 3;
            else if (n[k] == '#' || n[k] == '/') skip = 1;
            if (!skip) continue;
            size_t b = k + skip;
            while (b < n.size() && (n[b] == ' ' || n[b] == ':')) ++b;
            std::string r = n.substr(b);
            while (!r.empty() && r.back() == ' ') r.pop_back();
            if (!r.empty()) return r;
        }
    }
    return "UNNAMED";
}

// ---------------------------------------------------------------------------------------------
// INSTR screen (formerly INFO): list of all 63 instrument slots with their names, the selected slot is
// the active sample of the tracker; instrument / FX windows live here. Song info is a separate modal.
// ---------------------------------------------------------------------------------------------
struct PT4InstrBtn { int id; int x1, y1, x2, y2; };
static const PT4InstrBtn kInstrBtns[] = {
    { 1, 0, 0, 99, 10 },
    { 3, 0, 11, 155, 21 },  { 4, 156, 11, 311, 21 },
    { 5, 0, 22, 155, 32 },  { 6, 156, 22, 311, 32 },
    { 7, 0, 33, 155, 43 },  { 8, 156, 33, 311, 43 },
    { 9, 0, 44, 155, 54 },  { 10, 156, 44, 311, 54 },
};
static const int kInstrBtnsN = (int)(sizeof(kInstrBtns) / sizeof(kInstrBtns[0]));
static const int kInstrRows = 11, kInstrSlots = 63;

// instrument name of a slot: the sample name, else the name of the assigned plugin.
// A VSTi shows "plugin: preset" (the preset loaded right now, also one picked in the plugin window);
// the automatic "VSTi:..." sample name is replaced by that, a name typed by the user is kept.
std::string PT4UI::instrSlotName(int idx) const {
    const PT4Sample& s = m_tracker.getSample(idx);
    std::string n(s.name, strnlen(s.name, sizeof(s.name)));
    while (!n.empty() && (n.back() == ' ' || n.back() == '_')) n.pop_back();
    std::string p = PT4Vst::get().instrument(idx);
    const bool vsti = !p.empty() && !pt4_is_internal(p);
    if (!n.empty() && !(vsti && n.compare(0, 5, "VSTi:") == 0)) return n;
    if (p.empty()) return "";
    if (pt4_is_internal(p)) return pt4_proc_name(p);
    std::string nm = PT4Vst::get().nameOf(p);
    std::string pr = PT4Vst::get().presetName(idx);
    return pr.empty() ? nm : nm + ": " + pr;
}

// a name longer than the field scrolls (short pause at the start)
std::string PT4UI::marquee(const std::string& s, int width) const {
    if ((int)s.size() <= width || width <= 0) return s;
    const std::string t = s + "   ";
    const int period = (int)t.size() + 8;
    const int k = (m_marqueeTick / 6) % period;
    const int off = k < 8 ? 0 : k - 8;
    return (t + t).substr((size_t)off, (size_t)width);
}

void PT4UI::renderInfoScreen() {
    m_gfx.blitIndexedBitmap(0, 0, 640, 121, pt4_info_pixels);
    uint32_t mid = m_gfx.getPaletteColor(2), fg = m_gfx.getPaletteColor(1), dark = m_gfx.getPaletteColor(0);
    uint32_t accent = m_gfx.getPaletteColor(3);
    PT4Vst& vst = PT4Vst::get();
    const int sel = m_tracker.getSelectedSampleIndex();
    const int track = m_tracker.getCurrentChannel();
    char b[96];

    // left half: cleared, buttons and status fields
    m_gfx.fillRect(0, 0, 312, 121, mid);
    auto cell = [&](int x1, int y1, int x2, int y2) {
        m_gfx.fillRect(x1, y1, x2 - x1 + 1, y2 - y1 + 1, mid);
        m_gfx.drawLine(x1, y1, x2, y1, fg);
        m_gfx.drawLine(x1, y1, x1, y2, fg);
        m_gfx.drawLine(x1, y2, x2, y2, dark);
        m_gfx.drawLine(x2, y1, x2, y2, dark);
    };
    for (int i = 0; i < kInstrBtnsN; ++i) {
        const PT4InstrBtn& g = kInstrBtns[i];
        cell(g.x1, g.y1, g.x2, g.y2);
        const char* t = "";
        switch (g.id) {
            case 1: t = "MAIN MENU"; break;
            case 3: t = "INSTRUMENT (SF2/VSTI)"; break;
            case 4: t = "INSTRUMENT PARAMS"; break;
            case 5: t = "FX (TRACK)"; break;
            case 6: t = "FX PARAMS"; break;
            case 7: t = "RENAME SLOT"; break;
            case 8: t = "CLEAR INSTRUMENT"; break;
            case 9: t = "CLEAR TRACK FX"; break;
            case 10: t = "SONG INFO"; break;
        }
        int w = g.x2 - g.x1 + 1;
        m_gfx.drawTextBold(g.x1 + (w - (int)std::strlen(t) * 7) / 2, g.y1 + 2, t);
    }
    // title bar next to MAIN MENU
    cell(100, 0, 311, 10);
    m_gfx.drawTextBold(100 + (212 - 11 * 7) / 2, 2, "INSTRUMENTS");

    // sunken status fields
    auto field = [&](int y, const char* label, const std::string& val) {
        m_gfx.fillRect(0, y, 312, 11, mid);
        m_gfx.drawLine(0, y, 311, y, dark);
        m_gfx.drawLine(0, y + 10, 311, y + 10, fg);
        m_gfx.drawTextBold(4, y + 2, label);
        char t[64]; std::snprintf(t, sizeof(t), "%-31.31s", val.c_str());
        m_gfx.drawText(64, y + 2, t, accent);
    };
    std::string kind = "EMPTY";
    std::string ip = vst.instrument(sel);
    if (ip.compare(0, 4, "sf2:") == 0) kind = "SOUNDFONT SF2";
    else if (ip.compare(0, 6, "synth:") == 0) kind = "BUILT-IN SYNTH";
    else if (!ip.empty()) kind = "VSTI PLUGIN";
    else if (m_tracker.getSample(sel).length > 0) kind = "SAMPLE (PCM)";
    std::snprintf(b, sizeof(b), "%02d  %s", sel, kind.c_str());
    field(55, "SLOT:", b);
    std::string in = instrSlotName(sel);
    field(66, "NAME:", in.empty() ? "-" : marquee(in, 31));
    std::string fp = vst.trackFx(track);
    std::string fn = "-";
    if (!fp.empty()) {
        if (pt4_is_internal(fp)) fn = pt4_proc_name(fp);
        else fn = vst.nameOf(fp);
    }
    std::snprintf(b, sizeof(b), "%02d  %s", track + 1, fn.c_str());
    field(77, "FX TRK:", b);
    m_gfx.fillRect(0, 88, 312, 33, mid);
    m_gfx.drawLine(0, 88, 311, 88, dark);
    m_gfx.drawText(6, 94, "CLICK = SELECT SLOT (ACTIVE SAMPLE)", accent);
    m_gfx.drawText(6, 104, "DOUBLE CLICK = INSTRUMENT WINDOW", accent);
    m_gfx.drawText(6, 114, "RIGHT CLICK = RENAME", accent);

    // right: slot list
    int maxOff = std::max(0, kInstrSlots - kInstrRows);
    m_infoScrollOffset = std::clamp(m_infoScrollOffset, 0, maxOff);
    for (int i = 0; i < kInstrRows; ++i) {
        int idx = 1 + m_infoScrollOffset + i;
        if (idx > kInstrSlots) break;
        int py = 14 + i * 8;
        bool isSel = (idx == sel);
        if (isSel) m_gfx.fillRect(318, py - 1, 304, 8, accent);
        std::snprintf(b, sizeof(b), "%02d", idx);
        m_gfx.drawText(322, py, b, isSel ? PT4Colors::White : PT4Colors::Cyan);
        std::string nm = instrSlotName(idx);
        if (isSel) nm = marquee(nm, 22);
        std::snprintf(b, sizeof(b), "%-22.22s", nm.c_str());
        m_gfx.drawText(344, py, b, isSel ? PT4Colors::White : PT4Colors::Cyan);
        std::string p = vst.instrument(idx);
        const char* tag = !p.empty() ? (p.compare(0, 4, "sf2:") == 0 ? "SF2" : (p.compare(0, 6, "synth:") == 0 ? "SYN" : "VST"))
                                      : (m_tracker.getSample(idx).length > 0 ? "PCM" : "---");
        m_gfx.drawText(530, py, tag, isSel ? PT4Colors::White : PT4Colors::Yellow);
        if (m_tracker.getSample(idx).length > 0) {
            std::snprintf(b, sizeof(b), "%6u", m_tracker.getSample(idx).length);
            m_gfx.drawText(570, py, b, isSel ? PT4Colors::White : PT4Colors::Cyan);
        }
    }
    // red scroll bar knob (track x = 624..639, y = 22..108)
    {
        const int trackY = 22, trackH = 87;
        int knobH = std::max(10, trackH * kInstrRows / kInstrSlots);
        int span = trackH - knobH;
        int knobY = trackY + (maxOff > 0 ? (m_infoScrollOffset * span + maxOff / 2) / maxOff : 0);
        m_gfx.fillRect(627, knobY, 10, knobH, PT4Colors::Red);
    }
}

void PT4UI::handleInfoClick(int x, int y, bool rightButton) {
    const int maxOff = std::max(0, kInstrSlots - kInstrRows);
    if (x >= 624 && y <= 10) { m_screenMode = SCREEN_TRACKER; setStatusMessage("ALL RIGHT"); return; }
    if (x >= 624) {
        if (y >= 11 && y <= 21) { if (m_infoScrollOffset > 0) m_infoScrollOffset--; m_infoHeld = -1; m_infoHeldTicks = 0; }
        else if (y >= 109) { if (m_infoScrollOffset < maxOff) m_infoScrollOffset++; m_infoHeld = 1; m_infoHeldTicks = 0; }
        else if (y >= 22 && y <= 108) { m_infoSbDrag = true; infoScrollFromY(y); }
        return;
    }
    if (x < 312) {
        for (int i = 0; i < kInstrBtnsN; ++i) {
            const PT4InstrBtn& g = kInstrBtns[i];
            if (x < g.x1 || x > g.x2 || y < g.y1 || y > g.y2) continue;
            const int sample = m_tracker.getSelectedSampleIndex();
            switch (g.id) {
                case 1: m_screenMode = SCREEN_TRACKER; setStatusMessage("ALL RIGHT"); break;
                case 3: openVstMenu(1); break;
                case 4: openVstMenu(3); break;
                case 5: openVstMenu(2); break;
                case 6: openVstMenu(4); break;
                case 7: infoRenameSlot(sample); break;
                case 8: assignInstrument(sample, "", ""); break;
                case 9: assignFx(m_tracker.getCurrentChannel(), "", ""); break;
                case 10: m_infoModal = true; break;
            }
            return;
        }
        return;
    }
    if (y >= 13 && y <= 108) {
        int clicked = 1 + m_infoScrollOffset + (y - 13) / 8;
        if (clicked < 1 || clicked > kInstrSlots) return;
        bool dbl = (m_infoLastClick == clicked && m_infoDblTimer > 0);
        m_tracker.selectSample(clicked);   // the active sample (left side of the main screen) follows at once
        m_audio.stopPreview();
        if (rightButton) { m_infoLastClick = -1; infoRenameSlot(clicked); }
        else if (dbl) { m_infoLastClick = -1; m_infoDblTimer = 0; openVstMenu(1); }
        else { m_infoLastClick = clicked; m_infoDblTimer = 40; }
    }
}

void PT4UI::infoScrollFromY(int y) {
    const int total = kInstrSlots, vis = kInstrRows, maxOff = total - vis;
    const int trackY = 22, trackH = 87;
    int knobH = std::max(10, trackH * vis / total);
    int span = std::max(1, trackH - knobH);
    int pos = std::clamp(y - trackY - knobH / 2, 0, span);
    m_infoScrollOffset = std::clamp((pos * maxOff + span / 2) / span, 0, maxOff);
}

void PT4UI::infoRenameSlot(int sample) {
    char title[40]; std::snprintf(title, sizeof(title), "SAMPLE %02d NAME", sample);
    m_tracker.selectSample(sample);
    openPrompt(title, m_tracker.getSelectedSample().name, 22, false, [this](const std::string& t) {
        PT4Sample& sm = m_tracker.getSelectedSample();
        std::memset(sm.name, 0, sizeof(sm.name));
        std::strncpy(sm.name, t.c_str(), 22);
    });
}

// song information (what the old INFO screen showed) as a modal, opened by DISK OP / SHOW INFO
void PT4UI::renderInfoModal() {
    uint32_t mid = m_gfx.getPaletteColor(2), fg = m_gfx.getPaletteColor(1), dark = m_gfx.getPaletteColor(0);
    uint32_t accent = m_gfx.getPaletteColor(3);
    const int bw = 400, bh = 134;
    const int bx = (PT4_SCREEN_WIDTH - bw) / 2, by = (PT4_SCREEN_HEIGHT - bh) / 2;
    m_gfx.fillRect(bx, by, bw, bh, mid);
    m_gfx.drawLine(bx, by, bx + bw - 1, by, fg);
    m_gfx.drawLine(bx, by, bx, by + bh - 1, fg);
    m_gfx.drawLine(bx, by + bh - 1, bx + bw - 1, by + bh - 1, dark);
    m_gfx.drawLine(bx + bw - 1, by, bx + bw - 1, by + bh - 1, dark);
    m_gfx.drawTextBold(bx + (bw - 9 * 7) / 2, by + 4, "SONG INFO");
    m_gfx.fillRect(bx + 6, by + 16, bw - 12, bh - 34, dark);

    uint64_t totalMs = 0;
    long libMs = m_tracker.getLibpt4Song() ? pt4_length_ms(m_tracker.getLibpt4Song()) : -1;
    if (libMs >= 0) totalMs = (uint64_t)libMs;
    else {
        int songLen = std::max(1, m_tracker.getSongLength());
        int speed = std::max(1, m_tracker.getSpeed());
        int tempo = std::max(32, m_tracker.getTempo());
        totalMs = (uint64_t)songLen * 64ULL * (uint64_t)speed * 2500ULL / (uint64_t)tempo;
    }
    uint32_t patBytes = (uint32_t)m_tracker.getNumPatterns() * 64U * (uint32_t)m_tracker.getNumChannels() * 4U + 1084U;
    uint32_t smpBytes = 0; int used = 0, inst = 0;
    for (int i = 1; i < PT4_MAX_SAMPLES; ++i) {
        const PT4Sample& s = m_tracker.getSample(i);
        if (s.length > 0) { smpBytes += s.length; ++used; }
        if (!PT4Vst::get().instrument(i).empty()) ++inst;
    }
    char b[96];
    int y = by + 20, x = bx + 12;
    auto line = [&](const char* label, const std::string& val) {
        m_gfx.drawText(x, y, label, PT4Colors::Cyan);
        m_gfx.drawText(x + 124, y, val.c_str(), PT4Colors::White);
        y += 11;
    };
    std::snprintf(b, sizeof(b), "%-22.22s", m_tracker.getSongName().c_str()); line("SONG NAME", b);
    std::snprintf(b, sizeof(b), "%-22.22s", infoAuthor().c_str()); line("AUTHOR", b);
    std::snprintf(b, sizeof(b), "%02u:%02u:%02u.%03u", (unsigned)(totalMs / 3600000ULL), (unsigned)((totalMs / 60000ULL) % 60ULL),
                  (unsigned)((totalMs / 1000ULL) % 60ULL), (unsigned)(totalMs % 1000ULL)); line("PLAYTIME", b);
    std::snprintf(b, sizeof(b), "%d  (%d CHANNELS)", m_tracker.getNumPatterns(), m_tracker.getNumChannels()); line("PATTERNS", b);
    std::snprintf(b, sizeof(b), "%d SAMPLES, %d PLUGINS", used, inst); line("INSTRUMENTS", b);
    std::snprintf(b, sizeof(b), "%u BYTES", patBytes); line("PATTERN DATA", b);
    std::snprintf(b, sizeof(b), "%u BYTES", smpBytes); line("SAMPLE DATA", b);
    std::snprintf(b, sizeof(b), "%u BYTES", patBytes + smpBytes); line("TOTAL", b);
    std::snprintf(b, sizeof(b), "%04d / %04d / %04d", m_tracker.getCurrentOrder(), m_tracker.getCurrentPattern(), m_tracker.getSongLength());
    line("POS/PAT/LENGTH", b);
    m_gfx.drawTextBold(bx + (bw - 18 * 7) / 2, by + bh - 13, "CLICK / ESC = CLOSE");
}

// ---------------------------------------------------------------------------------------------
// DISK OP: gadget table of the original (dat_142E, see pt4_disktable.h)
// ---------------------------------------------------------------------------------------------
static const char* const kDiskTypeNames[6] = { "WAV", "Module", "Song", "Track", "Sample", "Pattern" };
static const char* const kDiskTypeExt[6] = { ".wav", ".mod", ".song", ".trk", ".smp", ".pat" };

// Refactored DISK OP left panel (x = 0..319, y = 0..120): 4 columns (100/100/60/60 px) x 11 rows (11 px)
//  col A: MAIN MENU, SAMPFORM, HIDE INFO, LOAD VSTi/SF2/SYNTH/FX/VST FX, PATHS
//  col B: MAKEDIR, RENAME, DELETE, file type (WAV/MODULE/SONG/TRACK/SAMPLE/PATTERN)
//  col C/D: READ DIR / PARENT, quick dirs, LOAD <type> / SAVE <type>;   bottom rows: PATH, FREE, FILE, MASK
struct PT4DiskBtn { int id; int x1, y1, x2, y2; };
static const PT4DiskBtn kDiskBtns[] = {
    { 0x01, 0, 0, 99, 10 },    { 0x0a, 100, 0, 199, 10 },    { 0x10, 200, 0, 259, 10 },    { 0x11, 260, 0, 319, 10 },
    { 0x06, 0, 11, 99, 21 },   { 0x0b, 100, 11, 199, 21 },   { 0x0c, 200, 11, 319, 21 },
    { 0x16, 0, 22, 99, 32 },   { 0x42, 100, 22, 199, 32 },   { 0x43, 200, 22, 319, 32 },
    { 0x1c, 0, 33, 99, 43 },   { 0x45, 100, 33, 199, 43 },
    { 0x1a, 0, 44, 99, 54 },   { 0x46, 100, 44, 199, 54 },
    { 0x38, 0, 55, 99, 65 },   { 0x30, 100, 55, 199, 65 },
    { 0x3a, 0, 66, 99, 76 },   { 0x15, 100, 66, 199, 76 },
    { 0x3b, 0, 77, 99, 87 },   { 0x47, 100, 77, 199, 87 },
    { 0x39, 0, 88, 99, 98 },   { 0x44, 100, 88, 199, 98 },
    { 0x0d, 0, 99, 216, 109 }, { 0x25, 217, 99, 319, 109 },
    { 0x0e, 0, 110, 216, 120 }, { 0x09, 217, 110, 319, 120 },
};
static const int kDiskBtnsN = (int)(sizeof(kDiskBtns) / sizeof(kDiskBtns[0]));

static std::string lowerStr(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

static bool wildMatch(const char* p, const char* s) { // * and ? (case insensitive)
    while (*p) {
        if (*p == '*') {
            while (*p == '*') ++p;
            if (!*p) return true;
            for (; *s; ++s) if (wildMatch(p, s)) return true;
            return false;
        }
        if (!*s) return false;
        if (*p != '?' && std::tolower((unsigned char)*p) != std::tolower((unsigned char)*s)) return false;
        ++p; ++s;
    }
    return *s == 0;
}

bool PT4UI::diskFilterOk(const std::string& name) const {
    if (m_diskHideInfo && !name.empty() && name[0] == '.') return false;
    const std::string& mask = m_diskMask[m_diskType];
    if (!mask.empty()) return wildMatch(mask.c_str(), name.c_str());
    if (m_diskShowAll) return true;
    std::string ext = lowerStr(fs::path(name).extension().string());
    switch (m_diskType) {
        case 0: return ext == ".wav";
        case 1: return ext == ".mod" || ext == ".pt4" || ext == ".m15" || ext == ".nst" || ext == ".xmod" || ext == ".xm" || ext == ".s3m" || ext == ".it" || ext == ".mid" || ext == ".midi" || ext.empty();
        case 2: return ext == ".song" || ext == ".sng" || ext == ".mod";
        case 3: return ext == ".trk";
        case 4: return ext == ".smp" || ext == ".wav" || ext == ".iff" || ext == ".8svx" || ext == ".aif" || ext == ".aiff" || ext == ".raw" || ext == ".sf2" || ext.empty();
        case 5: return ext == ".pat";
    }
    return true;
}

void PT4UI::toggleDiskOp() {
    if (m_screenMode == SCREEN_DISKOP) { m_screenMode = SCREEN_TRACKER; return; }
    refreshDevices();
    refreshDiskOpFiles();
    if (m_diskOpFileName.empty() || m_diskOpFileName == "NEW_SONG.MOD") {
        std::string n = m_tracker.getSongName();
        while (!n.empty() && n.back() == ' ') n.pop_back();
        if (!n.empty()) { for (auto& ch : n) if (ch == ' ' || ch == '/' || ch == '\\' || ch == ':') ch = '_'; m_diskOpFileName = n; }
    }
    m_screenMode = SCREEN_DISKOP;
}

void PT4UI::refreshDevices() {
    m_devices.clear();
    DWORD mask = GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
        if (mask & (1u << i)) {
            std::string d(1, (char)('A' + i)); d += ":";
            m_devices.emplace_back(d, d + "\\");
        }
    m_devices.emplace_back("MODS", fs::absolute(m_defaultModPath).string());
    m_devices.emplace_back("SMPS", fs::absolute(m_defaultSmpPath).string());
    char buf[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_PROFILE, nullptr, 0, buf))) m_devices.emplace_back("HOME", buf);
    if (SUCCEEDED(SHGetFolderPathA(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, buf))) m_devices.emplace_back("DESK", buf);
    if (m_devices.size() > 48) m_devices.resize(48);
}

std::string PT4UI::diskFreeText() const {
    ULARGE_INTEGER freeB, totB, totFree;
    std::string d = m_currentDir;
    if (GetDiskFreeSpaceExA(d.c_str(), &freeB, &totB, &totFree)) {
        unsigned long long mb = freeB.QuadPart / (1024ULL * 1024ULL);
        char b[24];
        if (mb >= 10000) std::snprintf(b, sizeof(b), "%lluG", mb / 1024ULL);
        else std::snprintf(b, sizeof(b), "%lluM", mb);
        return b;
    }
    return "?";
}


static void encodeCell(const PT4Cell& cell, uint8_t* o) {
    uint16_t period = (cell.note > 0 && cell.note <= PT4_NOTE_MAX) ? pt4_note_to_period(pt4_note_fold(cell.note), 0) : 0;   // PTCF files hold classic notes
    o[0] = (uint8_t)((cell.sample & 0xF0) | ((period >> 8) & 0x0F));
    o[1] = (uint8_t)(period & 0xFF);
    o[2] = (uint8_t)(((cell.sample & 0x0F) << 4) | (cell.effect & 0x0F));
    o[3] = cell.param;
}

static void decodeCell(const uint8_t* i, PT4Cell& cell) {
    uint16_t period = (uint16_t)(((i[0] & 0x0F) << 8) | i[1]);
    cell.note = period ? (uint8_t)pt4_period_to_note(period, 0) : 0;
    cell.sample = (uint8_t)((i[0] & 0xF0) | (i[2] >> 4));
    cell.effect = i[2] & 0x0F;
    cell.param = i[3];
}

static bool writeFile(const std::string& path, const std::vector<uint8_t>& d) {
    FILE* fp = fopen(path.c_str(), "wb");
    if (!fp) return false;
    bool ok = fwrite(d.data(), 1, d.size(), fp) == d.size();
    fclose(fp);
    return ok;
}

static void putBE32(std::vector<uint8_t>& v, uint32_t x) { v.push_back((uint8_t)(x >> 24)); v.push_back((uint8_t)(x >> 16)); v.push_back((uint8_t)(x >> 8)); v.push_back((uint8_t)x); }
static void putTag(std::vector<uint8_t>& v, const char* t) { for (int i = 0; i < 4; ++i) v.push_back((uint8_t)t[i]); }

static bool saveSampleIff8Svx(const PT4Sample& smp, const std::string& full) {
    if (smp.pcmData.empty()) return false;
    std::vector<uint8_t> d; putTag(d, "FORM"); putBE32(d, 0); putTag(d, "8SVX");
    putTag(d, "VHDR"); putBE32(d, 20);
    bool loop = smp.loopLength > 2;
    putBE32(d, loop ? smp.loopStart : (uint32_t)smp.pcmData.size());
    putBE32(d, loop ? smp.loopLength : 0);
    putBE32(d, 32);
    d.push_back(0x20); d.push_back(0x5F); d.push_back(1); d.push_back(0);
    putBE32(d, (uint32_t)(smp.volume * 1024));
    std::string nm(smp.name, strnlen(smp.name, 22)); if (nm.empty()) nm = "sample";
    putTag(d, "NAME"); putBE32(d, (uint32_t)nm.size()); d.insert(d.end(), nm.begin(), nm.end()); if (nm.size() & 1) d.push_back(0);
    putTag(d, "BODY"); putBE32(d, (uint32_t)smp.pcmData.size());
    for (int8_t b : smp.pcmData) d.push_back((uint8_t)b);
    if (smp.pcmData.size() & 1) d.push_back(0);
    uint32_t sz = (uint32_t)d.size() - 8;
    d[4] = (uint8_t)(sz >> 24); d[5] = (uint8_t)(sz >> 16); d[6] = (uint8_t)(sz >> 8); d[7] = (uint8_t)sz;
    return writeFile(full, d);
}

bool PT4UI::loadAnySongFile(const std::string& fullPath) {
    m_resumeOrder = 0; m_resumeRow = 0;
    std::string ext = lowerStr(fs::path(fullPath).extension().string());
    std::string err;
    bool ok = false;
    if (ext == ".xmod") {
        ok = pt4_load_xmod(fullPath, m_tracker, err);
        if (ok) { m_modulePath = fullPath; m_vstHash = 0; }
    } else if (ext == ".xm") {
        ok = pt4_load_xm(fullPath, m_tracker, err);
        if (ok) { m_modulePath = fullPath; m_vstHash = 0; }
    } else if (ext == ".s3m") {
        ok = pt4_load_s3m(fullPath, m_tracker, err);
        if (ok) { m_modulePath = fullPath; m_vstHash = 0; }
    } else if (ext == ".it") {
        ok = pt4_load_it(fullPath, m_tracker, err);
        if (ok) { m_modulePath = fullPath; m_vstHash = 0; }
    } else if (ext == ".mid" || ext == ".midi") {
        ok = pt4_load_midi(fullPath, m_tracker, m_generalSf2, err);
        if (ok) { m_modulePath = fullPath; m_vstHash = 0; }
    } else {
        ok = m_tracker.loadModule(fullPath);
        if (ok) onModuleLoaded(fullPath);
    }
    if (!ok) {
        setStatusMessage(err.empty() ? "LOAD ERROR!" : err);
        return false;
    }
    m_diskOpFileName = fs::path(fullPath).filename().string();
    m_audio.setSongLoop(!m_playlistMode && !m_radioMode);
    if (m_tracker.hasExtSong()) {
        m_audio.setExtMixer(m_tracker.getExtMixer());
        m_tracker.getExtMixer()->playSong(0, 0);
    } else {
        m_audio.setSong(m_tracker.getLibpt4Song());
    }
    m_audio.play();
    m_tracker.playSong();
    setStatusMessage(ext == ".mid" || ext == ".midi" ? "MIDI LOADED...." : (ext == ".xm" ? "XM LOADED......" : (ext == ".s3m" ? "S3M LOADED....." : (ext == ".it" ? "IT LOADED......." : (ext == ".xmod" ? "XMOD LOADED...." : "PLAY MODULE....")))));
    return true;
}

bool PT4UI::saveAnySongFile(const std::string& fullPath) {
    std::string ext = lowerStr(fs::path(fullPath).extension().string());
    std::string err;
    if (ext == ".wav") {
        saveWavFile(fullPath);
        return true;
    }
    if (ext == ".xmod") {
        if (!pt4_save_xmod(fullPath, m_tracker, err)) { setStatusMessage(err); return false; }
        m_modulePath = fullPath;
        setStatusMessage("SAVED XMOD: " + fs::path(fullPath).filename().string());
        return true;
    }
    if (ext == ".xm") {
        if (!pt4_save_xm(fullPath, m_tracker, err)) { setStatusMessage(err); return false; }
        setStatusMessage("SAVED XM: " + fs::path(fullPath).filename().string());
        return true;
    }
    if (ext == ".s3m") {
        if (!pt4_save_s3m(fullPath, m_tracker, err)) { setStatusMessage(err); return false; }
        setStatusMessage("SAVED S3M: " + fs::path(fullPath).filename().string());
        return true;
    }
    if (ext == ".it") {
        if (!pt4_save_it(fullPath, m_tracker, err)) { setStatusMessage(err); return false; }
        setStatusMessage("SAVED IT: " + fs::path(fullPath).filename().string());
        return true;
    }
    if (ext == ".mid" || ext == ".midi") {
        if (!pt4_save_midi(fullPath, m_tracker, err)) { setStatusMessage(err); return false; }
        setStatusMessage("SAVED MIDI: " + fs::path(fullPath).filename().string());
        return true;
    }
    // Classic .MOD: automatically render/bake any SF2/Synth/VSTi slots with empty PCM into 8-bit PCM!
    int baked = pt4_bake_instruments_for_mod(m_tracker, false);
    bool ok = m_tracker.saveModule(fullPath);
    if (!ok) { setStatusMessage("SAVE ERROR!"); return false; }
    m_modulePath = fullPath;
    PT4OptPages::saveInfo(m_tracker.songInfo(), m_modulePath);
    PT4Vst::get().save(m_modulePath);
    int folded = m_tracker.lastSaveFolded();
    std::string msg = baked > 0 ? ("SAVED MOD (" + std::to_string(baked) + " INST BAKED)") : ("SAVED " + fs::path(fullPath).filename().string());
    if (folded > 0) msg += " - " + std::to_string(folded) + " NOTES FOLDED TO C-1..B-3";
    setStatusMessage(msg);
    return true;
}

void PT4UI::diskSave(int type) {
    std::string base = m_diskOpFileName.empty() ? (m_tracker.getSongName().empty() ? std::string("NEW_SONG") : m_tracker.getSongName()) : m_diskOpFileName;
    for (auto& ch : base) if (ch == ' ' || ch == '/' || ch == '\\' || ch == ':') ch = '_';
    size_t dot = base.find_last_of('.');
    std::string stem = (dot == std::string::npos) ? base : base.substr(0, dot);
    std::string ext = (dot == std::string::npos) ? std::string() : lowerStr(base.substr(dot));
    auto withExt = [&](const char* e) { return (ext == e) ? base : (stem + e); };

    // For MODULE saves without an explicit conversion extension, use selected format or ask
    if (type == 1 && m_diskModFormat == 0 && ext != ".xmod" && ext != ".xm" && ext != ".s3m" && ext != ".it" && ext != ".mid" && ext != ".midi" && ext != ".mod") {
        std::vector<std::string> fmts = {
            "SAVE .MOD (BAKE SF2/SYN)",
            "SAVE .XMOD (VST/SF2/FX)",
            "SAVE .XM (FASTTRACKER)",
            "SAVE .S3M (SCREAM TRACKER)",
            "SAVE .IT (IMPULSE TRACKER)",
            "SAVE .MID (MIDI FILE)",
            "RENDER .WAV (FULL MIX)"
        };
        openMenu("SAVE / CONVERT FORMAT", fmts, [this, stem](int r) {
            static const char* exts[7] = { ".mod", ".xmod", ".xm", ".s3m", ".it", ".mid", ".wav" };
            if (r < 0 || r >= 7) return;
            std::string full = (fs::path(m_currentDir) / (stem + exts[r])).string();
            auto run = [this, full]() { saveAnySongFile(full); refreshDiskOpFiles(); };
            if (fs::exists(full)) openConfirm("OVERWRITE " + fs::path(full).filename().string() + "?", [run](bool yes) { if (yes) run(); });
            else run();
        });
        return;
    }

    static const char* kModExts[7] = { ".mod", ".mod", ".xmod", ".xm", ".s3m", ".it", ".mid" };
    std::string path;
    switch (type) {
        case 0: path = withExt(".wav"); break;
        case 1: path = (m_diskModFormat > 0) ? (stem + kModExts[m_diskModFormat]) : ((ext == ".xmod" || ext == ".xm" || ext == ".s3m" || ext == ".it" || ext == ".mid" || ext == ".midi") ? base : withExt(".mod")); break;
        case 2: path = withExt(".song"); break;
        case 3: path = withExt(".trk"); break;
        case 4: path = m_diskSampIff ? (stem + ".iff") : withExt(".smp"); break;
        default: path = withExt(".pat"); break;
    }
    std::string full = (fs::path(m_currentDir) / path).string();
    bool exists = fs::exists(full);
    auto doSave = [this, type, full, path]() {
        bool ok = true;
        switch (type) {
            case 0: saveWavFile(full); break;
            case 1:
                ok = saveAnySongFile(full);
                refreshDiskOpFiles();
                return;
            case 2: { // song: module without sample data
                std::vector<uint8_t> d;
                m_tracker.serializeModule(d);
                size_t hdr = 1084;
                int numPats = 1;
                for (int i = 0; i < 128 && hdr + 0 < d.size(); ++i) numPats = std::max(numPats, (int)d[952 + i] + 1);
                size_t keep = hdr + (size_t)numPats * 64 * m_tracker.getNumChannels() * 4;
                if (keep < d.size()) d.resize(keep);
                for (int i = 0; i < 31; ++i) { d[20 + i * 30 + 22] = 0; d[20 + i * 30 + 23] = 0; }
                ok = writeFile(full, d);
                break;
            }
            case 3: {
                std::vector<uint8_t> d; putTag(d, "FORM"); putBE32(d, 0x100); putTag(d, "PTCF"); putTag(d, "TRCK");
                int pat = m_tracker.getCurrentPattern(), ch = m_tracker.getCurrentChannel();
                for (int r = 0; r < 64; ++r) { uint8_t o[4]; encodeCell(m_tracker.getCell(pat, r, ch), o); d.insert(d.end(), o, o + 4); }
                ok = writeFile(full, d);
                break;
            }
            case 4: {
                const PT4Sample& smp = m_tracker.getSelectedSample();
                if (smp.pcmData.empty()) { setStatusMessage("SAMPLE IS EMPTY"); return; }
                if (m_diskSampIff) { // IFF 8SVX
                    ok = saveSampleIff8Svx(smp, full);
                } else {
                    std::vector<uint8_t> d(smp.pcmData.begin(), smp.pcmData.end());
                    ok = writeFile(full, d);
                }
                break;
            }
            default: {
                int n = m_tracker.getNumChannels(), pat = m_tracker.getCurrentPattern();
                std::vector<uint8_t> d; putTag(d, "FORM"); putBE32(d, (uint32_t)(n * 256)); putTag(d, "PTCF"); putTag(d, "PATT");
                for (int r = 0; r < 64; ++r) for (int c = 0; c < n; ++c) { uint8_t o[4]; encodeCell(m_tracker.getCell(pat, r, c), o); d.insert(d.end(), o, o + 4); }
                ok = writeFile(full, d);
                break;
            }
        }
        refreshDiskOpFiles();
        setStatusMessage(ok ? ("SAVED " + path) : std::string("SAVE FAILED"));
    };
    if (exists && type != 0) openConfirm("OVERWRITE " + path + "?", [doSave](bool ok) { if (ok) doSave(); });
    else doSave();
}

// loads a file by its content (module, sample, track, pattern)
void PT4UI::diskLoadPath(const std::string& fullPath) {
    std::string ext = lowerStr(fs::path(fullPath).extension().string());
    char hdr[16] = {};
    size_t got = 0;
    if (FILE* hf = fopen(fullPath.c_str(), "rb")) { got = fread(hdr, 1, 16, hf); fclose(hf); }
    bool ptcf = got >= 16 && std::memcmp(hdr, "FORM", 4) == 0 && std::memcmp(hdr + 8, "PTCF", 4) == 0;
    if (ptcf && (std::memcmp(hdr + 12, "TRCK", 4) == 0 || std::memcmp(hdr + 12, "PATT", 4) == 0)) {
        FILE* fp = fopen(fullPath.c_str(), "rb");
        if (!fp) { setStatusMessage("LOAD ERROR!"); return; }
        std::vector<uint8_t> d; uint8_t tmp[4096]; size_t n;
        while ((n = fread(tmp, 1, sizeof(tmp), fp)) > 0) d.insert(d.end(), tmp, tmp + n);
        fclose(fp);
        int pat = m_tracker.getCurrentPattern();
        if (std::memcmp(hdr + 12, "TRCK", 4) == 0) {
            int ch = m_tracker.getCurrentChannel();
            for (int r = 0; r < 64 && 16 + (size_t)(r + 1) * 4 <= d.size(); ++r) decodeCell(&d[16 + r * 4], m_tracker.getCell(pat, r, ch));
            setStatusMessage("TRACK LOADED");
        } else {
            int fch = (int)((d.size() - 16) / 256);
            for (int r = 0; r < 64; ++r)
                for (int c = 0; c < std::min(fch, m_tracker.getNumChannels()); ++c) {
                    size_t o = 16 + ((size_t)r * fch + c) * 4;
                    if (o + 4 <= d.size()) decodeCell(&d[o], m_tracker.getCell(pat, r, c));
                }
            setStatusMessage("PATTERN LOADED");
        }
        m_screenMode = SCREEN_TRACKER;
        return;
    }
    if (ext == ".sf2" || (got >= 12 && std::memcmp(hdr, "RIFF", 4) == 0 && std::memcmp(hdr + 8, "sfbk", 4) == 0)) {
        m_screenMode = SCREEN_TRACKER;
        openSf2PresetMenu(fullPath, m_tracker.getSelectedSampleIndex());
        return;
    }
    bool isSampleExt = (ext == ".wav" || ext == ".iff" || ext == ".8svx" || ext == ".svx" ||
                        ext == ".smp" || ext == ".aif" || ext == ".aiff" || ext == ".raw" || ext == ".sam");
    int hdrKind = detectFileKindByHeader(fullPath);
    if (hdrKind > 0) isSampleExt = true;
    else if (!isSampleExt && ext.empty()) {
        if (hdrKind < 0) isSampleExt = false; // detected as XM/IT/S3M/MOD/MIDI by header
        else if (m_diskType == 4 || m_diskType == 0) isSampleExt = true;
    }
    if (isSampleExt) {
        if (loadSampleFromFile(fullPath)) m_screenMode = SCREEN_SAMPLER;
        return;
    }
    if (loadAnySongFile(fullPath)) {
        m_screenMode = SCREEN_TRACKER;
    } else if (ext.empty() && hdrKind == 0 && loadSampleFromFile(fullPath)) {
        m_screenMode = SCREEN_SAMPLER;
    }
}

// ---------------------------------------------------------------------------------------------
// DISK OP catalog (as in FastTracker 3): the VSTI/VSTFX, SF2, BUILT-IN SYNTH and BUILT-IN FX buttons
// list their items in the file list instead of opening a menu window. Click = select, click again
// (or LOAD) = assign. SF2 files and synth categories open like folders (".." = back).
// VSTI / VST FX: two tabs above the list. Any directory refresh leaves the catalog.
// ---------------------------------------------------------------------------------------------

int PT4UI::diskListTop() const { return (m_diskCat == 1 || m_diskCat == 2) ? 1 : 0; }
int PT4UI::diskVisibleRows() const { return 13 - diskListTop(); }

void PT4UI::diskOpenCatalog(int cat, const std::string& arg, bool keepPos) {
    const int sample = m_tracker.getSelectedSampleIndex();
    const int track = m_tracker.getCurrentChannel();
    PT4Vst& v = PT4Vst::get();
    const std::string curInst = v.instrument(sample);
    const std::string curFx = v.trackFx(track);
    std::vector<DiskCatItem> items;
    auto add = [&](const std::string& label, const std::string& id, const std::string& name, int kind) {
        DiskCatItem it; it.label = label; it.id = id; it.name = name; it.kind = kind; items.push_back(it);
    };
    auto mark = [](bool cur) { return std::string(cur ? "* " : "  "); };

    if (cat == 1 || cat == 2) {
        if (m_vstFolder.empty()) {
            setStatusMessage("SET THE VST FOLDER FIRST");
            m_pathsDialogActive = true; m_pathsEditField = 2;
            return;
        }
        if (m_vstScanModal) return;
        if (v.folder() != m_vstFolder) v.setFolder(m_vstFolder);
        v.scan(false);
        std::vector<PT4VstInfo> all = v.plugins();
        m_diskVstTab = cat;
        int ni = 0, nf = 0;
        for (const PT4VstInfo& p : all) (p.synth ? ni : nf)++;
        m_diskVstCount[0] = ni; m_diskVstCount[1] = nf;
        const std::string& cur = (cat == 1) ? curInst : curFx;
        add(cat == 1 ? "  NONE (REMOVE VSTI)" : "  NONE (REMOVE VST FX)", "", "", 5);
        for (const PT4VstInfo& p : all) {
            if (p.synth != (cat == 1)) continue;
            add(mark(cur == p.id()) + (p.kind == 2 ? "[VST3] " : "") + p.name, p.id(), p.name, 0);
        }
        add("  RESCAN PLUGINS...", "", "", 4);
        if (all.empty()) startVstScan(); // never scanned: the list is filled when the scan window closes
    } else if (cat == 3) {
        std::vector<std::string> found = scanSf2Files();
        if (found.empty()) {
            setStatusMessage("SET SF2 FOLDER IN PATHS OR LOAD .SF2 IN DISK OP");
            m_pathsDialogActive = true; m_pathsEditField = 3;
            return;
        }
        add("  NONE (REMOVE INSTRUMENT)", "", "", 5);
        for (const std::string& f : found) {
            bool cur = curInst.compare(0, 4 + f.size(), "sf2:" + f) == 0;
            add(mark(cur) + fs::path(f).stem().string(), f, "", 1);
        }
    } else if (cat == 4) {
        std::vector<PT4Sf2Preset> list;
        if (!pt4_sf2_list(arg, list) || list.empty()) { setStatusMessage("NOT A VALID SOUNDFONT (SF2)"); return; }
        add("..", "", "", 2);
        for (const PT4Sf2Preset& p : list) {
            std::string id = "sf2:" + arg + "#" + std::to_string(p.bank) + "#" + std::to_string(p.preset);
            char b[16]; std::snprintf(b, sizeof(b), "%03d ", p.preset);
            add(mark(curInst == id) + (p.bank ? "B" + std::to_string(p.bank) + ":" : std::string()) + b + p.name, id, "SF2:" + p.name, 0);
        }
    } else if (cat == 5) {
        add("  NONE (REMOVE INSTRUMENT)", "", "", 5);
        const int n = pt4_synth_count();
        std::vector<std::string> cats;
        for (int i = 0; i < n; ++i) {
            std::string c = pt4_synth_category(i);
            if (std::find(cats.begin(), cats.end(), c) == cats.end()) cats.push_back(c);
        }
        for (const std::string& c : cats) {
            int cnt = 0; bool cur = false;
            for (int i = 0; i < n; ++i)
                if (c == pt4_synth_category(i)) { ++cnt; if (curInst == "synth:" + std::to_string(i)) cur = true; }
            add(mark(cur) + c + " (" + std::to_string(cnt) + ")", c, "", 1);
        }
    } else if (cat == 6) {
        add("..", "", "", 2);
        const int n = pt4_synth_count();
        for (int i = 0; i < n; ++i) {
            if (arg != pt4_synth_category(i)) continue;
            std::string id = "synth:" + std::to_string(i);
            add(mark(curInst == id) + pt4_synth_name(i), id, std::string("SYN:") + pt4_synth_name(i), 0);
        }
    } else if (cat == 7) {
        add("  NONE (REMOVE FX)", "", "", 5);
        for (int i = 0; i < pt4_fx_count(); ++i) {
            std::string id = "fx:" + std::to_string(i);
            add(mark(curFx == id) + pt4_fx_name(i), id, pt4_fx_name(i), 0);
        }
    } else {
        return;
    }

    const bool same = keepPos && m_diskCat == cat && m_diskCatArg == arg;
    const int oldSel = m_diskOpSelected, oldScroll = m_diskOpScroll;
    m_diskOpEditingFile = false;
    m_diskCat = cat;
    m_diskCatArg = arg;
    m_diskCatItems = items;
    m_diskOpFiles.clear();
    m_diskOpIsDir.clear();
    for (const DiskCatItem& it : items) {
        m_diskOpFiles.push_back(it.label);
        m_diskOpIsDir.push_back(it.kind == 1 || it.kind == 2);
    }
    if (same) {
        m_diskOpSelected = std::clamp(oldSel, -1, (int)items.size() - 1);
        m_diskOpScroll = std::clamp(oldScroll, 0, std::max(0, (int)items.size() - diskVisibleRows()));
    } else {
        m_diskOpSelected = -1;
        m_diskOpScroll = 0;
        // show the current assignment
        for (size_t i = 0; i < items.size(); ++i)
            if (items[i].label.compare(0, 2, "* ") == 0) {
                m_diskOpSelected = (int)i;
                m_diskOpScroll = std::clamp((int)i - 4, 0, std::max(0, (int)items.size() - diskVisibleRows()));
                break;
            }
    }
}

void PT4UI::diskCloseCatalog() {
    if (!m_diskCat) return;
    m_diskCat = 0;
    m_diskCatArg.clear();
    m_diskCatItems.clear();
    m_diskOpSelected = 0; m_diskOpScroll = 0;
    refreshDiskOpFiles();
}

void PT4UI::diskCatalogBack() {
    if (m_diskCat == 4) { diskOpenCatalog(3); return; }
    if (m_diskCat == 6) { diskOpenCatalog(5); return; }
    diskCloseCatalog();
}

void PT4UI::diskCatalogApply(int idx) {
    if (idx < 0 || idx >= (int)m_diskCatItems.size()) return;
    const DiskCatItem it = m_diskCatItems[(size_t)idx];
    const int sample = m_tracker.getSelectedSampleIndex();
    const int track = m_tracker.getCurrentChannel();
    if (it.kind == 2) { diskCatalogBack(); return; }
    if (it.kind == 1) { diskOpenCatalog(m_diskCat == 3 ? 4 : 6, it.id); return; }
    if (it.kind == 4) { startVstScan(); return; }
    const bool fx = (m_diskCat == 2 || m_diskCat == 7);
    if (it.kind == 5) { // NONE
        if (fx) assignFx(track, "", ""); else assignInstrument(sample, "", "");
    } else if (m_diskCat == 1) {
        assignInstrument(sample, it.id, "VSTi:" + it.name);
    } else if (fx) {
        assignFx(track, it.id, it.name);
    } else {
        assignInstrument(sample, it.id, it.name);
    }
    diskOpenCatalog(m_diskCat, m_diskCatArg, true); // update the "*" marks
    m_diskOpSelected = idx;
}

void PT4UI::diskCatalogClick(int row, int x, bool right) {
    if (diskListTop() && row == 0) { // VSTI / VST FX tabs
        int tab = (x < 472) ? 1 : 2;
        if (tab != m_diskCat) diskOpenCatalog(tab);
        return;
    }
    int clicked = m_diskOpScroll + row - diskListTop();
    if (clicked < 0 || clicked >= (int)m_diskCatItems.size()) return;
    const int kind = m_diskCatItems[(size_t)clicked].kind;
    if (kind == 1 || kind == 2 || kind == 4) { m_diskOpSelected = clicked; diskCatalogApply(clicked); return; }
    if (clicked == m_diskOpSelected || right) { diskCatalogApply(clicked); return; }
    m_diskOpSelected = clicked;
    setStatusMessage("CLICK AGAIN (OR LOAD) TO ASSIGN");
}

void PT4UI::diskCatalogButton(int cat, bool right) {
    const int sample = m_tracker.getSelectedSampleIndex();
    const int track = m_tracker.getCurrentChannel();
    if (right) { // right click on the button: remove
        if (cat == 1 || cat == 2) {
            int tab = (m_diskCat == 1 || m_diskCat == 2) ? m_diskCat : m_diskVstTab;
            if (tab == 2) assignFx(track, "", ""); else assignInstrument(sample, "", "");
        } else if (cat == 7) assignFx(track, "", "");
        else assignInstrument(sample, "", "");
        if (m_diskCat) diskOpenCatalog(m_diskCat, m_diskCatArg, true);
        return;
    }
    // the same button again: back to the files
    const bool inVst = (m_diskCat == 1 || m_diskCat == 2);
    if ((cat == 1 && inVst) || (cat == 3 && (m_diskCat == 3 || m_diskCat == 4)) ||
        (cat == 5 && (m_diskCat == 5 || m_diskCat == 6)) || (cat == 7 && m_diskCat == 7)) {
        diskCloseCatalog();
        return;
    }
    if (cat == 3 && !m_diskCat && m_diskOpSelected >= 0 && m_diskOpSelected < (int)m_diskOpFiles.size() &&
        !m_diskOpIsDir[(size_t)m_diskOpSelected]) { // a .sf2 file selected in the file list: its presets
        std::string full = (fs::path(m_currentDir) / m_diskOpFiles[(size_t)m_diskOpSelected]).string();
        if (lowerStr(fs::path(full).extension().string()) == ".sf2") { diskOpenCatalog(4, full); return; }
    }
    if (cat == 1) cat = m_diskVstTab;
    diskOpenCatalog(cat);
}

void PT4UI::handleDiskGadget(int id, int x, int y, bool right) {
    if (m_diskCat) {
        switch (id) {
            case 0x20: case 0x21: case 0x22: case 0x25: case 0x26: case 0x30: case 0x11:
            case 0x38: case 0x39: case 0x3a: case 0x3b: case 0x3c:
            case 0x01: case 0x0f: case 0x05: case 0x06: case 0x47:
                break;
            default:
                diskCloseCatalog(); // any other DISK OP button works on the files again
                break;
        }
    }
    switch (id) {
        case 0x01: case 0x0f:
            m_diskOpEditingFile = false;
            m_screenMode = SCREEN_TRACKER;
            setStatusMessage("ALL RIGHT");
            return;
        case 0x03: case 0x46: {
            static const char* kModFmtNames[7] = { "ASK", "MOD", "XMOD", "XM", "S3M", "IT", "MID" };
            if (m_diskType == 1) {
                m_diskModFormat = right ? ((m_diskModFormat + 6) % 7) : ((m_diskModFormat + 1) % 7);
                setStatusMessage(std::string("MODULE FORMAT: ") + kModFmtNames[m_diskModFormat]);
            } else if (m_diskType == 4) {
                m_diskSampIff = !m_diskSampIff;
                setStatusMessage(m_diskSampIff ? "SAMPLE FORMAT: IFF 8SVX" : "SAMPLE FORMAT: RAW");
            } else if (m_diskType == 3 || m_diskType == 5) {
                m_diskType = (m_diskType == 3) ? 5 : 3;
                m_diskOpSelected = 0; m_diskOpScroll = 0; refreshDiskOpFiles();
                setStatusMessage(m_diskType == 3 ? "FORMAT: TRACK (.TRK)" : "FORMAT: PATTERN (.PAT)");
            } else if (m_diskType == 0) {
                setStatusMessage("WAV FORMAT: PCM 16-BIT");
            } else if (m_diskType == 2) {
                setStatusMessage("SONG FORMAT: .SONG");
            }
            return;
        }
        case 0x05: m_infoModal = !m_infoModal; return;
        case 0x06:
            if (right) {
                openConfirm("RESET ALL PATHS?", [this](bool ok) {
                    if (!ok) return;
                    m_defaultModPath = "Modules"; m_defaultSmpPath = "Samples"; m_vstFolder.clear(); m_radioDir.clear(); m_trkPatDir.clear();
                    PT4Vst::get().setFolder("");
                    saveDefaultPaths();
                    if (fs::exists(m_defaultModPath)) m_currentDir = fs::absolute(m_defaultModPath).string();
                    refreshDevices(); refreshDiskOpFiles();
                    setStatusMessage("PATHS RESET");
                });
            } else {
                m_pathsDialogActive = true; m_pathsEditField = -1;
            }
            return;
        case 0x38: diskCatalogButton(1, right); return;  // VSTI / VST FX (two tabs in the list)
        case 0x39: diskCatalogButton(3, right); return;  // SF2 files -> presets
        case 0x3a: diskCatalogButton(5, right); return;  // built-in synth: categories -> presets
        case 0x3b: diskCatalogButton(7, right); return;  // built-in FX
        case 0x3c: diskCatalogButton(2, right); return;  // VST FX
        // quick directories
        case 0x40: case 0x41: case 0x42: {
            std::string d;
            if (id == 0x40) d = m_defaultModPath;
            else if (id == 0x41) d = m_defaultSmpPath;
            else for (auto& dv : m_devices) if (dv.first == "HOME" || dv.first == "ROOT") { d = dv.second; break; }
            std::error_code ec;
            if (!d.empty() && fs::is_directory(d, ec)) {
                m_currentDir = fs::absolute(d).lexically_normal().string();
                m_diskOpSelected = 0; m_diskOpScroll = 0; refreshDiskOpFiles();
                setStatusMessage("DIR: " + m_currentDir);
            } else setStatusMessage("DIRECTORY NOT FOUND");
            return;
        }
        case 0x43: diskDevicesMenu(); return;
        case 0x44: {
            std::string radioDir = m_radioDir;
            if (radioDir.empty()) {
                char exeBuf[MAX_PATH] = "";
                if (GetModuleFileNameA(nullptr, exeBuf, MAX_PATH))
                    radioDir = (fs::path(exeBuf).parent_path() / "RADIO").string();
                else
                    radioDir = "RADIO";
            }
            std::error_code ec;
            if (fs::is_directory(radioDir, ec)) {
                m_currentDir = fs::absolute(radioDir).lexically_normal().string();
                m_diskOpSelected = 0; m_diskOpScroll = 0; refreshDiskOpFiles();
                setStatusMessage("DIR: RADIO");
            } else setStatusMessage("RADIO DIR NOT FOUND");
            return;
        }
        case 0x45:
            m_diskShowAll = !m_diskShowAll;
            m_diskOpSelected = 0; m_diskOpScroll = 0; refreshDiskOpFiles();
            setStatusMessage(m_diskShowAll ? "SHOWING ALL FILES" : "FILTERED BY TYPE");
            return;
        case 0x30:
            if (m_diskCat) { diskCatalogApply(m_diskOpSelected); return; }
            diskLoadSelected(m_diskType);
            return;
        case 0x09:
            openPrompt("FILE MASK (E.G. *.MOD)", m_diskMask[m_diskType], 7, false, [this](const std::string& t) { m_diskMask[m_diskType] = t; refreshDiskOpFiles(); });
            return;
        case 0x0a:
            openPrompt("MAKE DIRECTORY", "NEWDIR", 40, false, [this](const std::string& t) {
                if (t.empty()) return;
                try { fs::create_directories(fs::path(m_currentDir) / t); refreshDiskOpFiles(); setStatusMessage("DIR CREATED"); }
                catch (...) { setStatusMessage("MAKEDIR FAILED"); }
            });
            return;
        case 0x0b:
            if (m_diskOpSelected >= 0 && m_diskOpSelected < (int)m_diskOpFiles.size() && m_diskOpFiles[m_diskOpSelected] != "..") {
                std::string old = m_diskOpFiles[m_diskOpSelected];
                openPrompt("RENAME " + old + " TO", old, 60, false, [this, old](const std::string& t) {
                    if (t.empty() || t == old) return;
                    try { fs::rename(fs::path(m_currentDir) / old, fs::path(m_currentDir) / t); refreshDiskOpFiles(); setStatusMessage("FILE RENAMED"); }
                    catch (...) { setStatusMessage("RENAME FAILED"); }
                });
            } else setStatusMessage("SELECT A FILE FIRST");
            return;
        case 0x0c:
            if (m_diskOpSelected >= 0 && m_diskOpSelected < (int)m_diskOpFiles.size() && m_diskOpFiles[m_diskOpSelected] != "..") {
                std::string nm = m_diskOpFiles[m_diskOpSelected];
                openConfirm("DELETE " + nm + "?", [this, nm](bool ok) {
                    if (!ok) return;
                    try { fs::remove(fs::path(m_currentDir) / nm); refreshDiskOpFiles(); setStatusMessage("FILE DELETED"); }
                    catch (...) { setStatusMessage("DELETE FAILED"); }
                });
            } else setStatusMessage("SELECT A FILE FIRST");
            return;
        case 0x0d:
            openPrompt("PATH", m_currentDir, 200, false, [this](const std::string& t) {
                std::error_code ec;
                if (!t.empty() && fs::is_directory(t, ec)) { m_currentDir = fs::absolute(t).lexically_normal().string(); m_diskOpSelected = 0; m_diskOpScroll = 0; refreshDiskOpFiles(); }
                else setStatusMessage("DIRECTORY NOT FOUND");
            });
            return;
        case 0x0e:
            openPrompt("FILE NAME", m_diskOpFileName, 60, false, [this](const std::string& t) { m_diskOpFileName = t; });
            return;
        case 0x10: refreshDiskOpFiles(); setStatusMessage("DIR REFRESHED"); return;
        case 0x11: if (m_diskCat) diskCatalogBack(); else diskGoParent(); return;
        case 0x14: case 0x16: case 0x18: case 0x1c: case 0x1e: {
            m_diskType = (id - 0x14) / 2;
            std::string targetDir = (m_diskType == 0 || m_diskType == 4) ? m_defaultSmpPath : m_defaultModPath;
            std::error_code ec;
            if (!targetDir.empty() && fs::is_directory(targetDir, ec)) {
                m_currentDir = fs::absolute(targetDir).lexically_normal().string();
            }
            m_diskOpSelected = 0; m_diskOpScroll = 0; refreshDiskOpFiles();
            setStatusMessage(std::string("FILE TYPE: ") + kDiskTypeNames[m_diskType]);
            return;
        }
        case 0x1a: {
            m_diskType = (m_diskType == 3) ? 5 : 3;
            std::string targetDir = !m_trkPatDir.empty() ? m_trkPatDir : m_defaultModPath;
            std::error_code ec;
            if (!targetDir.empty() && fs::is_directory(targetDir, ec)) {
                m_currentDir = fs::absolute(targetDir).lexically_normal().string();
            }
            m_diskOpSelected = 0; m_diskOpScroll = 0; refreshDiskOpFiles();
            setStatusMessage(m_diskType == 3 ? "FILE TYPE: TRACK" : "FILE TYPE: PATTERN");
            return;
        }
        case 0x47:
            diskSave(0);
            return;
        case 0x15:
            diskSave(m_diskType);
            return;
        case 0x20: if (m_diskOpScroll > 0) --m_diskOpScroll; return;
        case 0x22: { int maxScroll = std::max(0, (int)m_diskOpFiles.size() - diskVisibleRows()); if (m_diskOpScroll < maxScroll) ++m_diskOpScroll; return; }
        case 0x21: // red scroll bar: click / drag the knob
            m_diskSbDrag = true;
            diskScrollFromY(y);
            return;
        case 0x25: setStatusMessage("FREE: " + diskFreeText()); return;
        case 0x26: {
            m_diskOpEditingFile = false;
            if (y < 14) return;
            if (m_diskCat) { diskCatalogClick((y - 14) / 8, x, right); return; }
            int clicked = m_diskOpScroll + (y - 14) / 8;
            if (clicked < 0 || clicked >= (int)m_diskOpFiles.size()) return;
            if (m_diskOpFiles[clicked] == "..") { // first click selects, double click (or right click) = PARENT
                bool dbl = right || (m_diskLastClick == clicked && m_diskDblTimer > 0);
                m_diskOpSelected = clicked;
                if (dbl) { m_diskLastClick = -1; m_diskDblTimer = 0; diskGoParent(); }
                else { m_diskLastClick = clicked; m_diskDblTimer = 40; setStatusMessage("DOUBLE CLICK = PARENT DIR"); }
                return;
            }
            if (m_diskOpIsDir[clicked]) {
                try {
                    m_currentDir = (fs::path(m_currentDir) / m_diskOpFiles[clicked]).lexically_normal().string();
                    m_diskOpSelected = 0; m_diskOpScroll = 0; refreshDiskOpFiles();
                } catch (...) {}
                return;
            }
            if (clicked == m_diskOpSelected || right) {
                m_diskOpSelected = clicked;
                m_diskOpFileName = m_diskOpFiles[clicked];
                diskLoadPath((fs::path(m_currentDir) / m_diskOpFiles[clicked]).string());
                if (m_setup && m_setup->autoExit && m_screenMode == SCREEN_DISKOP) m_screenMode = SCREEN_TRACKER;
            } else {
                m_diskOpSelected = clicked;
                m_diskOpFileName = m_diskOpFiles[clicked];
            }
            return;
        }
        default:
            return;
    }
}

void PT4UI::diskScrollFromY(int y) {
    int total = (int)m_diskOpFiles.size();
    const int rows = diskVisibleRows();
    int maxScroll = std::max(0, total - rows);
    if (maxScroll == 0) { m_diskOpScroll = 0; return; }
    const int trackY = 22, trackH = 87;
    int knobH = std::max(10, trackH * rows / total);
    int span = std::max(1, trackH - knobH);
    int pos = std::clamp(y - trackY - knobH / 2, 0, span);
    m_diskOpScroll = std::clamp((pos * maxScroll + span / 2) / span, 0, maxScroll);
}

void PT4UI::diskGoParent() {
    std::string par = diskParentOf(m_currentDir);
    if (par.empty()) { setStatusMessage("ALREADY AT THE ROOT"); return; }
    std::string from = fs::path(m_currentDir).lexically_normal().filename().string();
    if (from.empty()) from = fs::path(m_currentDir).lexically_normal().parent_path().filename().string();
    m_currentDir = par;
    m_diskOpSelected = 0; m_diskOpScroll = 0;
    refreshDiskOpFiles();
    // select the directory we just came from
    for (int i = 0; i < (int)m_diskOpFiles.size(); ++i)
        if (m_diskOpIsDir[i] && m_diskOpFiles[i] == from) {
            m_diskOpSelected = i;
            m_diskOpScroll = std::clamp(i - 6, 0, std::max(0, (int)m_diskOpFiles.size() - 13));
            break;
        }
    setStatusMessage("PARENT DIR");
}

// LOAD <type>: loads the selected file as that kind of data
void PT4UI::diskLoadSelected(int type) {
    if (m_diskOpSelected < 0 || m_diskOpSelected >= (int)m_diskOpFiles.size() || m_diskOpIsDir[m_diskOpSelected]) {
        setStatusMessage("SELECT A FILE FIRST");
        return;
    }
    const std::string name = m_diskOpFiles[m_diskOpSelected];
    const std::string full = (fs::path(m_currentDir) / name).string();
    std::string ext = lowerStr(fs::path(name).extension().string());
    m_diskOpFileName = name;
    int oldType = m_diskType;
    m_diskType = type;
    if (ext == ".sf2") diskLoadPath(full);
    else if (type == 1 || type == 2) { if (loadAnySongFile(full)) m_screenMode = SCREEN_TRACKER; }
    else if (type == 0 || type == 4) { if (loadSampleFromFile(full)) m_screenMode = SCREEN_SAMPLER; }
    else diskLoadPath(full);
    m_diskType = oldType;
    if (m_setup && m_setup->autoExit && m_screenMode == SCREEN_DISKOP) m_screenMode = SCREEN_TRACKER;
}

// LOAD VSTi / SF2 / SYNTH / FX / VST FX for the selected sample (instruments) or the current track (fx)
// kind: 1 VSTi, 2 SF2, 3 built-in synth, 4 built-in FX, 5 VST FX; remove: right click
void PT4UI::diskLoadInstrument(int kind, bool remove) {
    int sample = m_tracker.getSelectedSampleIndex();
    int track = m_tracker.getCurrentChannel();
    if (remove) {
        if (kind <= 3) assignInstrument(sample, "", "");
        else assignFx(track, "", "");
        return;
    }
    std::string selFull, selExt;
    if (m_diskOpSelected >= 0 && m_diskOpSelected < (int)m_diskOpFiles.size() && !m_diskOpIsDir[m_diskOpSelected]) {
        selFull = (fs::path(m_currentDir) / m_diskOpFiles[m_diskOpSelected]).string();
        selExt = lowerStr(fs::path(selFull).extension().string());
    }
    switch (kind) {
        case 1:
            if (selExt == ".dll") assignInstrument(sample, selFull, "VSTi:" + fs::path(selFull).stem().string());
            else openVstPluginMenu(1);
            break;
        case 2:
            if (selExt == ".sf2") openSf2PresetMenu(selFull, sample);
            else openSf2FileMenu(sample);
            break;
        case 3: openSynthMenu(sample); break;
        case 4: openBuiltinFxMenu(track); break;
        default:
            if (selExt == ".dll") assignFx(track, selFull, fs::path(selFull).stem().string());
            else openVstPluginMenu(2);
            break;
    }
}

void PT4UI::diskDevicesMenu() {
    refreshDevices();
    if (m_devices.empty()) { setStatusMessage("NO DEVICES"); return; }
    std::vector<std::string> items;
    for (auto& d : m_devices) {
        std::string p = d.second;
        if (p.size() > 18) p = "..." + p.substr(p.size() - 15);
        char b[64]; std::snprintf(b, sizeof(b), "%-7.7s %s", d.first.c_str(), p.c_str());
        items.push_back(b);
    }
    auto devs = m_devices;
    openPagedMenu("DEVICES / SHORTCUTS", items, [this, devs](int i) {
        if (i < 0 || i >= (int)devs.size()) return;
        std::error_code ec;
        if (fs::is_directory(devs[(size_t)i].second, ec)) {
            m_currentDir = devs[(size_t)i].second; m_diskOpSelected = 0; m_diskOpScroll = 0; refreshDiskOpFiles();
            setStatusMessage("DIR: " + devs[(size_t)i].first);
        } else setStatusMessage("DEVICE NOT READY");
    });
}

void PT4UI::renderDiskOpScreen() {
    // Disk Op. screen of the original (640x121 at x = 0..639, y = 0..120); values at the original positions
    m_gfx.blitIndexedBitmap(0, 0, 640, 121, pt4_diskop_pixels);

    uint32_t mid = m_gfx.getPaletteColor(2);
    uint32_t fg = m_gfx.getPaletteColor(1);
    uint32_t dark = m_gfx.getPaletteColor(0);
    uint32_t accent = m_gfx.getPaletteColor(3);

    // Clean empty area on the right side of the left panel (x = 200..319, y = 33..98)
    m_gfx.fillRect(200, 33, 120, 66, mid);
    m_gfx.drawLine(200, 33, 319, 33, fg);
    m_gfx.drawLine(200, 33, 200, 98, fg);
    m_gfx.drawLine(200, 98, 319, 98, dark);
    m_gfx.drawLine(319, 33, 319, 98, dark);

    // The left half (x = 0..319) is redrawn as a refactored button grid (see kDiskBtns)
    auto label = [&](const PT4DiskBtn& g, const char* txt, int dx = 4) { m_gfx.drawTextBold(g.x1 + dx, g.y1 + 2, txt); };
    auto center = [&](const PT4DiskBtn& g, const char* txt) {
        int w = g.x2 - g.x1 + 1;
        m_gfx.drawTextBold(g.x1 + (w - (int)std::strlen(txt) * 7) / 2, g.y1 + 2, txt);
    };
    char b[64];
    for (int i = 0; i < kDiskBtnsN; ++i) {
        const PT4DiskBtn& g = kDiskBtns[i];
        int w = g.x2 - g.x1 + 1, h = g.y2 - g.y1 + 1;
        m_gfx.fillRect(g.x1, g.y1, w, h, mid);
        m_gfx.drawLine(g.x1, g.y1, g.x2, g.y1, fg);
        m_gfx.drawLine(g.x1, g.y1, g.x1, g.y2, fg);
        m_gfx.drawLine(g.x1, g.y2, g.x2, g.y2, dark);
        m_gfx.drawLine(g.x2, g.y1, g.x2, g.y2, dark);
        switch (g.id) {
            case 0x01: center(g, "MAIN MENU"); break;
            case 0x0a: center(g, "MAKEDIR"); break;
            case 0x0b: center(g, "RENAME FILE"); break;
            case 0x0c: center(g, "DELETE FILE"); break;
            case 0x10: center(g, "READ DIR"); break;
            case 0x11: center(g, "PARENT"); break;
            case 0x40: center(g, "MODS"); break;
            case 0x41: center(g, "SMPS"); break;
            case 0x42: center(g, "HOME"); break;
            case 0x43: center(g, "DEVICES"); break;
            case 0x44: center(g, "RADIO"); break;
            case 0x45:
                center(g, m_diskShowAll ? "ALL ON" : "FILTER");
                if (m_diskShowAll) m_gfx.invertRect(g.x1 + 1, g.y1 + 1, w - 2, h - 2);
                break;
            case 0x46: {
                static const char* kModFmtNames[7] = { "ASK", "MOD", "XMOD", "XM", "S3M", "IT", "MID" };
                const char* fmt = "PCM16";
                if (m_diskType == 1) fmt = kModFmtNames[m_diskModFormat];
                else if (m_diskType == 2) fmt = "SONG";
                else if (m_diskType == 3) fmt = "TRCK";
                else if (m_diskType == 4) fmt = m_diskSampIff ? "IFF" : "RAW";
                else if (m_diskType == 5) fmt = "PATT";
                label(g, "FORMAT:");
                m_gfx.drawText(g.x1 + 56, g.y1 + 3, fmt, accent);
                break;
            }
            case 0x05: center(g, m_infoModal ? "HIDE INFO" : "SHOW INFO"); break;
            case 0x06: center(g, "SET PATHS"); break;
            case 0x16:
                center(g, "MODULE");
                if (m_diskType == 1) m_gfx.invertRect(g.x1 + 1, g.y1 + 1, w - 2, h - 2);
                break;
            case 0x1c:
                center(g, "INSTR/SAMPLES");
                if (m_diskType == 4) m_gfx.invertRect(g.x1 + 1, g.y1 + 1, w - 2, h - 2);
                break;
            case 0x1a:
                center(g, "TRACK/PATTERN");
                if (m_diskType == 3 || m_diskType == 5) m_gfx.invertRect(g.x1 + 1, g.y1 + 1, w - 2, h - 2);
                break;
            case 0x38: center(g, "VSTI/VSTFX"); break;
            case 0x39: center(g, "SF2"); break;
            case 0x3a: center(g, "BUILT-IN SYNTH"); break;
            case 0x3b: center(g, "BUILT-IN FX"); break;
            case 0x47: center(g, "RENDER"); break;
            case 0x0d: {
                label(g, "PATH:", 2);
                std::string dirShow = m_currentDir;
                if (m_diskCat) { // catalog: what the list shows and where it goes
                    static const char* kT[8] = { "", "VSTI", "VST FX", "SF2", "SF2", "SYNTH", "SYNTH", "FX" };
                    const bool fxCat = (m_diskCat == 2 || m_diskCat == 7);
                    dirShow = std::string(kT[m_diskCat]) + (fxCat ? " TRK " + std::to_string(m_tracker.getCurrentChannel() + 1)
                                                                  : " S" + std::to_string(m_tracker.getSelectedSampleIndex()));
                    if (m_diskCat == 4) dirShow += " " + fs::path(m_diskCatArg).stem().string();
                    if (m_diskCat == 6) dirShow += " " + m_diskCatArg;
                }
                if (dirShow.size() > 20) dirShow = "..." + dirShow.substr(dirShow.size() - 17);
                std::snprintf(b, sizeof(b), "%-20.20s", dirShow.c_str());
                m_gfx.drawText(40, g.y1 + 3, b, accent);
                break;
            }
            case 0x0e: {
                label(g, "FILE:", 2);
                std::string fileShow = m_diskOpFileName;
                if (m_diskCat) {
                    fileShow.clear();
                    if (m_diskOpSelected >= 0 && m_diskOpSelected < (int)m_diskCatItems.size()) {
                        fileShow = m_diskCatItems[(size_t)m_diskOpSelected].label;
                        if (fileShow.size() > 2 && (fileShow[0] == '*' || fileShow[0] == ' ') && fileShow[1] == ' ') fileShow = fileShow.substr(2);
                    }
                }
                if (fileShow.size() > 20) fileShow = fileShow.substr(0, 20);
                std::snprintf(b, sizeof(b), "%-20.20s", fileShow.c_str());
                m_gfx.drawText(40, g.y1 + 3, b, accent);
                break;
            }
            case 0x25:
                label(g, "FREE:", 2);
                std::snprintf(b, sizeof(b), "%-5.5s", diskFreeText().c_str());
                m_gfx.drawText(g.x1 + 44, g.y1 + 3, b, accent);
                break;
            case 0x09:
                label(g, "MASK:", 2);
                std::snprintf(b, sizeof(b), "%-7.7s", m_diskMask[m_diskType].c_str());
                m_gfx.drawText(g.x1 + 44, g.y1 + 3, b, accent);
                break;
            default:
                if (g.id >= 0x14 && g.id <= 0x1e && (g.id & 1) == 0) {          // file type (also the list filter)
                    int t = (g.id - 0x14) / 2;
                    std::string nm = kDiskTypeNames[t];
                    for (auto& ch : nm) ch = (char)std::toupper((unsigned char)ch);
                    std::snprintf(b, sizeof(b), "%s%s", t == m_diskType ? "> " : "  ", nm.c_str());
                    label(g, b, 6);
                    if (t == m_diskType) m_gfx.invertRect(g.x1 + 1, g.y1 + 1, w - 2, h - 2);
                } else if (g.id == 0x15) center(g, "SAVE");
                else if (g.id == 0x30) center(g, "LOAD");
                break;
        }
    }

    // file list (black box x = 322..622, y = 14..118)
    const int listTop = diskListTop();
    int maxVisible = diskVisibleRows();
    int maxScroll = std::max(0, (int)m_diskOpFiles.size() - maxVisible);
    m_diskOpScroll = std::clamp(m_diskOpScroll, 0, maxScroll);
    if (listTop) { // VSTI / VST FX tabs (fixed above the list)
        for (int t = 0; t < 2; ++t) {
            const int tx = t == 0 ? 322 : 472, tw = 149;
            const bool act = (m_diskCat == t + 1);
            if (act) m_gfx.fillRect(tx, 13, tw, 8, accent);
            else m_gfx.drawRect(tx, 13, tw, 8, accent);
            char tb[32];
            std::snprintf(tb, sizeof(tb), "%s (%d)", t == 0 ? "VSTI" : "VST FX", m_diskVstCount[t]);
            m_gfx.drawText(tx + (tw - (int)std::strlen(tb) * 8) / 2, 14, tb, act ? PT4Colors::White : PT4Colors::Cyan);
        }
    }
    for (int i = 0; i < maxVisible && (m_diskOpScroll + i) < (int)m_diskOpFiles.size(); ++i) {
        int idx = m_diskOpScroll + i;
        int py = 14 + (i + listTop) * 8;
        bool isSel = (idx == m_diskOpSelected);
        bool isDir = (idx < (int)m_diskOpIsDir.size() && m_diskOpIsDir[idx]);
        if (isSel) m_gfx.fillRect(321, py - 1, 301, 8, accent);
        std::string label;
        uint32_t col;
        if (m_diskCat) {
            const int kind = idx < (int)m_diskCatItems.size() ? m_diskCatItems[(size_t)idx].kind : 0;
            if (kind == 2) label = "<< BACK";
            else if (kind == 1) label = m_diskOpFiles[idx] + "  >>";
            else label = m_diskOpFiles[idx];
            col = isSel ? PT4Colors::White : (kind == 1 || kind == 2 ? PT4Colors::Yellow : (kind >= 4 ? 0xFFB0B0B0 : PT4Colors::Cyan));
        } else {
            label = (isDir && m_diskOpFiles[idx] == "..") ? std::string("[DIR] ..  (PARENT)")
                  : isDir ? ("[DIR] " + m_diskOpFiles[idx]) : m_diskOpFiles[idx];
            col = isSel ? PT4Colors::White : (isDir ? PT4Colors::Yellow : PT4Colors::Cyan);
        }
        char clip[40];
        std::snprintf(clip, sizeof(clip), "%-36.36s", label.c_str());
        m_gfx.drawText(324, py, clip, col);
    }

    // classic Amiga red scroll bar knob in the track right of the list (x = 624..639, y = 22..108)
    {
        const int trackY = 22, trackH = 87;
        int total = (int)m_diskOpFiles.size();
        int knobH = total > maxVisible ? std::max(10, trackH * maxVisible / total) : trackH;
        int span = trackH - knobH;
        int knobY = trackY + ((maxScroll > 0) ? (m_diskOpScroll * span + maxScroll / 2) / maxScroll : 0);
        m_gfx.fillRect(627, knobY, 10, knobH, PT4Colors::Red);
    }
}

// ---------------------------------------------------------------------------------------------
// VST plugin scan window (same layout as FastTracker 3's): the scan runs on its own thread, every
// file is tried in a child process, the window shows the progress, the file being tried and a log.
// ---------------------------------------------------------------------------------------------
static const int kScanW = 640, kScanH = 300;

void PT4UI::startVstScan() {
    if (m_vstScanModal) return;
    PT4Vst::get().setFolder(m_vstFolder);
    m_vstScan = std::make_shared<VstScanUi>();
    m_vstScanModal = true;
    std::shared_ptr<VstScanUi> ui = m_vstScan;
    std::thread([ui]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        std::vector<PT4VstInfo> added;
        PT4Vst& v = PT4Vst::get();
        v.scan(true, [&](const PT4Vst::ScanEvent& ev) {
            std::lock_guard<std::mutex> lk(ui->mu);
            ui->index = ev.index + (ev.result.empty() ? 0 : 1);
            ui->total = ev.total;
            std::string name = fs::path(ev.file).filename().string();
            if (ev.result.empty()) { ui->current = name; return; }
            char num[32];
            std::snprintf(num, sizeof(num), "[%d/%d] ", ev.index + 1, ev.total);
            ui->lines.push_back(num + name + "  -  " + ev.result);
            while (ui->lines.size() > 300) ui->lines.pop_front();
        }, &added);
        std::lock_guard<std::mutex> lk(ui->mu);
        ui->summary = v.scanSummary();
        ui->added = (int)added.size();
        for (const PT4VstInfo& p : added) {
            (p.synth ? ui->addedInst : ui->addedFx)++;
            if (p.kind == 2) ui->addedVst3++;
            if (p.name.find("(32-bit)") != std::string::npos) ui->added32++;
            if (ui->addedNames.size() < 400) ui->addedNames += (ui->addedNames.empty() ? "" : ", ") + p.name;
        }
        ui->current.clear();
        ui->finished = true;
        CoUninitialize();
    }).detach();
}

bool PT4UI::vstScanMouse(int x, int y) {
    if (!m_vstScan || !m_vstScan->finished) return true; // clicks wait for the scan
    int bx = (PT4_SCREEN_WIDTH - kScanW) / 2, by = (PT4_SCREEN_HEIGHT - kScanH) / 2;
    int cx = bx + (kScanW - 90) / 2, cy = by + kScanH - 22;
    if (x >= cx && x < cx + 90 && y >= cy && y < cy + 16) {
        m_vstScanModal = false;
        setStatusMessage("VST: " + m_vstScan->summary);
        if (m_diskCat == 1 || m_diskCat == 2) diskOpenCatalog(m_diskCat, "", true);
    }
    return true;
}

bool PT4UI::vstScanKey(int vkCode) {
    if (m_vstScan && m_vstScan->finished && (vkCode == VK_ESCAPE || vkCode == VK_RETURN)) {
        m_vstScanModal = false;
        setStatusMessage("VST: " + m_vstScan->summary);
        if (m_diskCat == 1 || m_diskCat == 2) diskOpenCatalog(m_diskCat, "", true);
    }
    return true;
}

void PT4UI::renderVstScanModal() {
    if (!m_vstScan) return;
    uint32_t mid = m_gfx.getPaletteColor(2);
    uint32_t fg = m_gfx.getPaletteColor(1);
    uint32_t dark = m_gfx.getPaletteColor(0);
    const int bx = (PT4_SCREEN_WIDTH - kScanW) / 2, by = (PT4_SCREEN_HEIGHT - kScanH) / 2;
    auto bevel = [&](int x, int y, int w, int h, bool sunk) {
        m_gfx.drawLine(x, y, x + w - 1, y, sunk ? dark : fg);
        m_gfx.drawLine(x, y, x, y + h - 1, sunk ? dark : fg);
        m_gfx.drawLine(x, y + h - 1, x + w - 1, y + h - 1, sunk ? fg : dark);
        m_gfx.drawLine(x + w - 1, y, x + w - 1, y + h - 1, sunk ? fg : dark);
    };
    m_gfx.fillRect(bx, by, kScanW, kScanH, mid);
    bevel(bx, by, kScanW, kScanH, false);
    const bool fin = m_vstScan->finished;
    m_gfx.fillRect(bx + 2, by + 2, kScanW - 4, 12, 0xFF2A3640);
    m_gfx.drawText(bx + 8, by + 4, fin ? "VST PLUGIN SCAN - FINISHED" : "VST PLUGIN SCAN - VST2 (64/32-BIT) / VST3", PT4Colors::White);

    std::lock_guard<std::mutex> lk(m_vstScan->mu);
    const int tot = m_vstScan->total, idx = m_vstScan->index;
    // progress bar
    const int px = bx + 8, py = by + 20, pw = kScanW - 16, ph = 12;
    m_gfx.fillRect(px, py, pw, ph, 0xFF0A0E10);
    bevel(px, py, pw, ph, true);
    const float pct = fin ? 1.0f : (tot > 0 ? (float)idx / (float)tot : 0.0f);
    if (pct > 0.0f) m_gfx.fillRect(px + 1, py + 1, std::max(2, (int)((pw - 2) * pct)), ph - 2, fin ? 0xFF48B060 : 0xFFA86E40);
    char pb[48];
    std::snprintf(pb, sizeof(pb), "%d / %d  (%d%%)", std::min(idx, tot), tot, (int)(pct * 100.0f));
    m_gfx.drawText(px + (pw - (int)std::strlen(pb) * 8) / 2, py + 2, pb, PT4Colors::White);

    const int maxC = (kScanW - 20) / 8;
    auto clip = [](std::string t, int n) {
        for (char& c : t) c = (char)toupper((unsigned char)c);
        if ((int)t.size() > n) t = t.substr(0, (size_t)std::max(0, n - 2)) + "..";
        return t;
    };
    m_gfx.drawText(bx + 8, by + 37, clip(fin ? std::string("DONE.") : "TRYING: " + m_vstScan->current, maxC), PT4Colors::Yellow);

    // log box (newest line at the bottom)
    const int lx = bx + 8, ly = by + 50, lw = kScanW - 16, lh = fin ? 176 : 238;
    m_gfx.fillRect(lx, ly, lw, lh, 0xFF080C0E);
    bevel(lx, ly, lw, lh, true);
    const int rowsFit = (lh - 4) / 10;
    const int n = (int)m_vstScan->lines.size();
    for (int r = 0; r < rowsFit && r < n; ++r) {
        const std::string& t = m_vstScan->lines[(size_t)(n - std::min(n, rowsFit) + r)];
        const bool bad = t.find("crash") != std::string::npos || t.find("timeout") != std::string::npos || t.find("error") != std::string::npos;
        const bool none = t.find("not a plugin") != std::string::npos;
        uint32_t col = bad ? 0xFFE66E64 : (none ? 0xFF8C9696 : 0xFFAAE6AA);
        m_gfx.drawText(lx + 4, ly + 3 + r * 10, clip(t, (lw - 8) / 8), col);
    }
    if (fin) {
        int ty = ly + lh + 6;
        m_gfx.drawText(bx + 8, ty, clip("FOUND IN TOTAL: " + m_vstScan->summary, maxC), PT4Colors::White);
        ty += 11;
        char nb[160];
        std::snprintf(nb, sizeof(nb), "NEW IN THIS SCAN: %d  (%d INST / %d FX, %d VST3, %d 32-BIT)",
                      m_vstScan->added, m_vstScan->addedInst, m_vstScan->addedFx, m_vstScan->addedVst3, m_vstScan->added32);
        m_gfx.drawText(bx + 8, ty, clip(nb, maxC), PT4Colors::White);
        ty += 11;
        if (!m_vstScan->addedNames.empty()) m_gfx.drawText(bx + 8, ty, clip(m_vstScan->addedNames, maxC), PT4Colors::Cyan);
        int cx = bx + (kScanW - 90) / 2, cy = by + kScanH - 22;
        m_gfx.fillRect(cx, cy, 90, 16, mid);
        bevel(cx, cy, 90, 16, false);
        m_gfx.drawTextBold(cx + (90 - 5 * 7) / 2, cy + 4, "CLOSE");
    }
}

void PT4UI::renderPathsDialog() {
    uint32_t mid = m_gfx.getPaletteColor(2);
    uint32_t fg = m_gfx.getPaletteColor(1);
    uint32_t dark = m_gfx.getPaletteColor(0);
    uint32_t bg = m_gfx.getPatternBg();

    int boxW = 480;
    int boxH = 216;
    int bx = (PT4_SCREEN_WIDTH - boxW) / 2;
    int by = (PT4_SCREEN_HEIGHT - boxH) / 2;

    m_gfx.fillRect(bx, by, boxW, boxH, mid);
    m_gfx.drawLine(bx, by, bx + boxW - 1, by, fg);
    m_gfx.drawLine(bx, by, bx, by + boxH - 1, fg);
    m_gfx.drawLine(bx, by + boxH - 1, bx + boxW - 1, by + boxH - 1, dark);
    m_gfx.drawLine(bx + boxW - 1, by, bx + boxW - 1, by + boxH - 1, dark);

    m_gfx.fillRect(bx + 6, by + 14, boxW - 12, boxH - 20, bg);
    m_gfx.drawRect(bx + 6, by + 14, boxW - 12, boxH - 20, dark);
    m_gfx.drawTextBold(bx + 168, by + 4, "DEFAULT PATHS SETUP");

    auto drawBtn = [&](int x, int y, int w, int h, const char* txt) {
        m_gfx.fillRect(x, y, w, h, mid);
        m_gfx.drawLine(x, y, x + w - 1, y, fg);
        m_gfx.drawLine(x, y, x, y + h - 1, fg);
        m_gfx.drawLine(x, y + h - 1, x + w - 1, y + h - 1, dark);
        m_gfx.drawLine(x + w - 1, y, x + w - 1, y + h - 1, dark);
        m_gfx.drawTextBold(x + (w - (int)std::strlen(txt) * 7) / 2, y + 3, txt);
    };

    // Row 1: Default Module Dir
    m_gfx.drawText(bx + 16, by + 24, "MODULES DIR:", PT4Colors::White);
    m_gfx.fillRect(bx + 116, by + 22, 272, 12, dark);
    m_gfx.drawRect(bx + 116, by + 22, 272, 12, (m_pathsEditField == 0) ? PT4Colors::Yellow : mid);
    char modClip[36];
    std::snprintf(modClip, sizeof(modClip), "%-32.32s", m_defaultModPath.c_str());
    m_gfx.drawText(bx + 120, by + 25, modClip, PT4Colors::Cyan);
    drawBtn(bx + 394, by + 22, 72, 12, "BROWSE");

    // Row 2: Default Sample / Instrument Dir
    m_gfx.drawText(bx + 16, by + 46, "INSTR/SMPS:", PT4Colors::White);
    m_gfx.fillRect(bx + 116, by + 44, 272, 12, dark);
    m_gfx.drawRect(bx + 116, by + 44, 272, 12, (m_pathsEditField == 1) ? PT4Colors::Yellow : mid);
    char smpClip[36];
    std::snprintf(smpClip, sizeof(smpClip), "%-32.32s", m_defaultSmpPath.c_str());
    m_gfx.drawText(bx + 120, by + 47, smpClip, PT4Colors::Cyan);
    drawBtn(bx + 394, by + 44, 72, 12, "BROWSE");

    // Row 3: VST plugin folder
    m_gfx.drawText(bx + 16, by + 68, "VSTI/VSTFX:", PT4Colors::White);
    m_gfx.fillRect(bx + 116, by + 66, 272, 12, dark);
    m_gfx.drawRect(bx + 116, by + 66, 272, 12, (m_pathsEditField == 2) ? PT4Colors::Yellow : mid);
    char vstClip[36];
    std::snprintf(vstClip, sizeof(vstClip), "%-32.32s", m_vstFolder.c_str());
    m_gfx.drawText(bx + 120, by + 69, vstClip, PT4Colors::Cyan);
    drawBtn(bx + 394, by + 66, 72, 12, "BROWSE");

    // Row 4: SF2 Folder
    m_gfx.drawText(bx + 16, by + 90, "SF2 DIR:", PT4Colors::White);
    m_gfx.fillRect(bx + 116, by + 88, 272, 12, dark);
    m_gfx.drawRect(bx + 116, by + 88, 272, 12, (m_pathsEditField == 3) ? PT4Colors::Yellow : mid);
    char sf2Clip[36];
    std::snprintf(sf2Clip, sizeof(sf2Clip), "%-32.32s", m_sf2Folder.c_str());
    m_gfx.drawText(bx + 120, by + 91, sf2Clip, PT4Colors::Cyan);
    drawBtn(bx + 394, by + 88, 72, 12, "BROWSE");

    // Row 5: General SF2 (auto-used for MIDI import + live switch)
    m_gfx.drawText(bx + 16, by + 112, "GENERAL SF2:", PT4Colors::White);
    m_gfx.fillRect(bx + 116, by + 110, 272, 12, dark);
    m_gfx.drawRect(bx + 116, by + 110, 272, 12, (m_pathsEditField == 4) ? PT4Colors::Yellow : mid);
    std::string genDisp = m_generalSf2.empty() ? "(NONE)" : fs::path(m_generalSf2).filename().string();
    char genClip[36];
    std::snprintf(genClip, sizeof(genClip), "%-32.32s", genDisp.c_str());
    m_gfx.drawText(bx + 120, by + 113, genClip, m_generalSf2.empty() ? mid : PT4Colors::Yellow);
    drawBtn(bx + 394, by + 110, 72, 12, "PICK");

    // Row 6: Radio Download Folder
    m_gfx.drawText(bx + 16, by + 134, "RADIO DIR:", PT4Colors::White);
    m_gfx.fillRect(bx + 116, by + 132, 272, 12, dark);
    m_gfx.drawRect(bx + 116, by + 132, 272, 12, (m_pathsEditField == 5) ? PT4Colors::Yellow : mid);
    std::string radDisp = m_radioDir.empty() ? "(DEFAULT: RADIO)" : m_radioDir;
    char radClip[36];
    std::snprintf(radClip, sizeof(radClip), "%-32.32s", radDisp.c_str());
    m_gfx.drawText(bx + 120, by + 135, radClip, m_radioDir.empty() ? mid : PT4Colors::Cyan);
    drawBtn(bx + 394, by + 132, 72, 12, "BROWSE");

    // Row 7: Track / Pattern Common Folder
    m_gfx.drawText(bx + 16, by + 156, "TRK/PAT DIR:", PT4Colors::White);
    m_gfx.fillRect(bx + 116, by + 154, 272, 12, dark);
    m_gfx.drawRect(bx + 116, by + 154, 272, 12, (m_pathsEditField == 6) ? PT4Colors::Yellow : mid);
    std::string tpDisp = m_trkPatDir.empty() ? "(DEFAULT: MODULES)" : m_trkPatDir;
    char tpClip[36];
    std::snprintf(tpClip, sizeof(tpClip), "%-32.32s", tpDisp.c_str());
    m_gfx.drawText(bx + 120, by + 157, tpClip, m_trkPatDir.empty() ? mid : PT4Colors::Cyan);
    drawBtn(bx + 394, by + 154, 72, 12, "BROWSE");

    drawBtn(bx + 120, by + 184, 100, 14, "SAVE");
    drawBtn(bx + 260, by + 184, 100, 14, "CANCEL");
}

void PT4UI::renderHelpScreen() {
    // Authentic Amiga ProTracker 4.1 Help Overlay (640x121 at x = 0..639, y = 0..120)
    uint32_t bg = m_gfx.getPatternBg();
    uint32_t mid = m_gfx.getPaletteColor(2);
    uint32_t fg = m_gfx.getPaletteColor(1);
    uint32_t dark = m_gfx.getPaletteColor(0);

    m_gfx.fillRect(0, 0, 640, 121, bg);
    m_gfx.drawRect(0, 0, 640, 121, mid);

    // Top 3D Amiga Toolbar (y = 0..10)
    auto drawBtn = [&](int x, int y, int w, int h, const char* txt) {
        m_gfx.fillRect(x, y, w, h, mid);
        m_gfx.drawLine(x, y, x + w - 1, y, fg);
        m_gfx.drawLine(x, y, x, y + h - 1, fg);
        m_gfx.drawLine(x, y + h - 1, x + w - 1, y + h - 1, dark);
        m_gfx.drawLine(x + w - 1, y, x + w - 1, y + h - 1, dark);
        m_gfx.drawTextBold(x + 6, y + 2, txt);
    };

    drawBtn(0, 0, 84, 11, "MAIN MENU");
    m_gfx.fillRect(84, 0, 340, 11, mid);
    m_gfx.drawLine(84, 0, 423, 0, fg);
    m_gfx.drawLine(84, 10, 423, 10, dark);
    char hdr[48];
    const char* titles[] = {
        "PROTRACKER HELP - EFFECTS 0..A (1/3)",
        "PROTRACKER HELP - EFFECTS B..F & Ex (2/3)",
        "PROTRACKER HELP - KEYBOARD COMMANDS (3/3)"
    };
    std::snprintf(hdr, sizeof(hdr), "%s", titles[m_helpPage % 3]);
    m_gfx.drawTextBold(96, 2, hdr);

    drawBtn(424, 0, 56, 11, "PREV");
    drawBtn(480, 0, 56, 11, "NEXT");
    drawBtn(536, 0, 104, 11, "EXIT HELP");

    if (m_helpPage == 0) {
        const char* leftCol[] = {
            "0xy : ARPEGGIO (CHORD X/Y)",
            "1xx : PORTAMENTO UP (SLIDE UP)",
            "2xx : PORTAMENTO DOWN (SLIDE DN)",
            "3xx : TONE PORTAMENTO (TO NOTE)",
            "4xy : VIBRATO (X=SPD, Y=DEPTH)",
            "5xy : TONEPORTA + VOL SLIDE",
            "6xy : VIBRATO + VOL SLIDE",
            "7xy : TREMOLO (X=SPD, Y=DEPTH)",
            "8xx : SET PANNING (00-FF)",
            "9xx : SAMPLE OFFSET (xx*256)",
            "Axy : VOLUME SLIDE (X=UP, Y=DN)",
            "Bxx : POSITION JUMP (TO ORDER)",
            "Cxx : SET VOLUME (00-40 HEX)"
        };
        const char* rightCol[] = {
            "Dxx : PATTERN BREAK (TO ROW)",
            "E0x : SET LED FILTER (0=ON,1=OFF)",
            "E1x : FINE PORTAMENTO UP",
            "E2x : FINE PORTAMENTO DOWN",
            "E3x : GLISSANDO CONTROL",
            "E4x : SET VIBRATO WAVEFORM",
            "E5x : SET FINETUNE (-8..+7)",
            "E6x : PATTERN LOOP (0=SET, X=CNT)",
            "E7x : SET TREMOLO WAVEFORM",
            "E9x : RETRIG NOTE (EVERY X TICKS)",
            "EAx : FINE VOLUME SLIDE UP",
            "EBx : FINE VOLUME SLIDE DOWN",
            "ECx : NOTE CUT (AFTER X TICKS)"
        };
        for (int i = 0; i < 13; ++i) {
            int py = 14 + i * 8;
            m_gfx.drawText(8, py, leftCol[i], PT4Colors::Cyan);
            m_gfx.drawText(328, py, rightCol[i], PT4Colors::White);
        }
    } else if (m_helpPage == 1) {
        const char* leftCol[] = {
            "EDx : NOTE DELAY (X TICKS)",
            "EEx : PATTERN DELAY (X ROWS)",
            "EFx : INVERT LOOP (FUNKREPEAT)",
            "Fxx : SET SPEED (01-1F) / BPM (20-FF)",
            "--- : EMPTY NOTE SLOT",
            " .. : NO SAMPLE SELECTED",
            "... : NO EFFECT COMMAND",
            "SPACE : TOGGLE EDIT MODE / STOP",
            "F1    : HELP SCREEN (THIS MENU)",
            "F2    : ABOUT WINDOWS EDITION",
            "F3    : SAMPLER / WAVEFORM EDITOR",
            "F4    : DISK OPERATIONS (LOAD/SAVE)",
            "F5/F6 : PLAY SONG / PLAY PATTERN"
        };
        const char* rightCol[] = {
            "F8/ESC  : STOP / MAIN SCREEN",
            "Z-M     : LOWER OCTAVE (C..B)",
            "Q-U     : UPPER OCTAVE (C..B)",
            "ARROWS  : MOVE CURSOR / TRACK",
            "PGUP/DN : JUMP 16 PATTERN ROWS",
            "HOME/END: ROW 00 / ROW 63",
            "DEL/BKSP: CLEAR NOTE OR CELL",
            "INS     : INSERT ROW IN TRACK",
            "CTRL+O  : OPEN MODULE (.MOD)",
            "CTRL+S  : SAVE MODULE (.MOD)",
            "CLICK CH: MUTE / UNMUTE TRACK",
            "CLICK VU: TOGGLE ANALYZER/SCOPE",
            "DRAG&DRP: DROP .MOD TO PLAY"
        };
        for (int i = 0; i < 13; ++i) {
            int py = 14 + i * 8;
            m_gfx.drawText(8, py, leftCol[i], PT4Colors::Yellow);
            m_gfx.drawText(328, py, rightCol[i], PT4Colors::Cyan);
        }
    } else {
        const char* leftCol[] = {
            "SAMPLER WAVEFORM CONTROLS:",
            "LEFT DRAG  : SELECT SAMPLE RANGE",
            "RIGHT CLICK: SET SELECTION END",
            "DRAG GREEN : MOVE LOOP BEG / END",
            "MOUSE WHEEL: ZOOM IN / OUT 2X",
            "BEG / END  : SET LOOP FROM RANGE",
            "SEEK ZERO  : SNAP TO ZERO-CROSS",
            "SHOW RANGE : ZOOM TO SELECTION",
            "SHOW ALL   : RESET FULL VIEW",
            "SWAPBUF    : UNDO / REDO BUFFER",
            "MAXIMIZE   : SCALE PEAK TO 100%",
            "NORMALIZE  : DC + 100% PEAK",
            "NORMALDC   : REMOVE DC OFFSET"
        };
        const char* rightCol[] = {
            "TUNETONE   : 440 HZ SINE WAVE",
            "INTERPOL   : SMOOTH FILTER",
            "UPSAMPLE   : 2X INTERPOLATION",
            "DOWNSAMPLE : 2X DECIMATION",
            "SETUP SCREEN CONTROLS:",
            "DEF1..DEF6 : SWITCH COLOR THEME",
            "R / G / B  : EDIT PALETTE COLOR",
            "CHAN +/-   : 1 TO 32 CHANNELS",
            "VOLUME +/- : MASTER OUTPUT VOL",
            "SAVE/LOAD  : STORE PT4_CONFIG.CFG",
            "RESET ALL  : RESTORE DEFAULTS",
            "EXIT / DOT : QUIT CONFIRMATION",
            "PROTRACKER 4.1 WINDOWS EDITION"
        };
        for (int i = 0; i < 13; ++i) {
            int py = 14 + i * 8;
            m_gfx.drawText(8, py, leftCol[i], PT4Colors::White);
            m_gfx.drawText(328, py, rightCol[i], PT4Colors::Green);
        }
    }
}

void PT4UI::renderQuitConfirmDialog() {
    uint32_t mid = m_gfx.getPaletteColor(2);
    uint32_t fg = m_gfx.getPaletteColor(1);
    uint32_t dark = m_gfx.getPaletteColor(0);
    uint32_t bg = m_gfx.getPatternBg();

    int boxW = 400;
    int boxH = 66;
    int bx = (PT4_SCREEN_WIDTH - boxW) / 2;
    int by = (PT4_SCREEN_HEIGHT - boxH) / 2;

    // Outer 3D Amiga Dialog Frame
    m_gfx.fillRect(bx, by, boxW, boxH, mid);
    m_gfx.drawLine(bx, by, bx + boxW - 1, by, fg);
    m_gfx.drawLine(bx, by, bx, by + boxH - 1, fg);
    m_gfx.drawLine(bx, by + boxH - 1, bx + boxW - 1, by + boxH - 1, dark);
    m_gfx.drawLine(bx + boxW - 1, by, bx + boxW - 1, by + boxH - 1, dark);

    // Inner Dark Blue Box
    m_gfx.fillRect(bx + 6, by + 6, boxW - 12, boxH - 12, bg);
    m_gfx.drawRect(bx + 6, by + 6, boxW - 12, boxH - 12, dark);

    m_gfx.drawText(bx + 20, by + 16, "REALLY QUIT PROTRACKER 4.1 WINDOWS EDITION?", PT4Colors::White);

    auto drawDlgBtn = [&](int x, int y, int w, int h, const char* txt) {
        m_gfx.fillRect(x, y, w, h, mid);
        m_gfx.drawLine(x, y, x + w - 1, y, fg);
        m_gfx.drawLine(x, y, x, y + h - 1, fg);
        m_gfx.drawLine(x, y + h - 1, x + w - 1, y + h - 1, dark);
        m_gfx.drawLine(x + w - 1, y, x + w - 1, y + h - 1, dark);
        m_gfx.drawTextBold(x + (w - (int)std::strlen(txt) * 7) / 2, y + 4, txt);
    };

    drawDlgBtn(bx + 96,  by + 36, 80, 14, "YES");
    drawDlgBtn(bx + 224, by + 36, 80, 14, "NO");
}

void PT4UI::renderAboutScreen() {
    // Render Pattern Editor first, then overlay clean Amiga 3D About box in the pattern area
    renderPatternEditor();

    int boxW = 640;
    int boxH = 180;
    int startX = (PT4_SCREEN_WIDTH - boxW) / 2;
    int startY = 158;

    m_gfx.fillRect(startX, startY, boxW, boxH, m_gfx.getPaletteColor(2));
    m_gfx.drawLine(startX, startY, startX + boxW - 1, startY, PT4Colors::White);
    m_gfx.drawLine(startX, startY, startX, startY + boxH - 1, PT4Colors::White);
    m_gfx.drawLine(startX, startY + boxH - 1, startX + boxW - 1, startY + boxH - 1, PT4Colors::Black);
    m_gfx.drawLine(startX + boxW - 1, startY, startX + boxW - 1, startY + boxH - 1, PT4Colors::Black);

    // Inner Recessed DarkBlue Box
    m_gfx.fillRect(startX + 12, startY + 16, boxW - 24, boxH - 32, PT4Colors::DarkBlue);
    m_gfx.drawRect(startX + 12, startY + 16, boxW - 24, boxH - 32, PT4Colors::Black);

    const char* edition = "PROTRACKER 4.1 WINDOWS EDITION";
    m_gfx.drawTextBold(startX + (boxW - (int)std::strlen(edition) * 7) / 2, startY + 4, edition);
    m_gfx.drawText(startX + 32, startY + 28, "DEDICATED TO ALL AMIGIANS ALL OVER THE WORLD", PT4Colors::White);
    m_gfx.drawText(startX + 32, startY + 44, "WINDOWS EDITION:", PT4Colors::Yellow);
    m_gfx.drawText(startX + 48, startY + 56, "HAMDI OZKAN", PT4Colors::Cyan);

    m_gfx.drawText(startX + 32, startY + 76, "ORIGINAL AMIGA PROTRACKER AUTHORS:", PT4Colors::Yellow);
    m_gfx.drawText(startX + 48, startY + 88, "THOMAS BEYER, OLIVER ICKLER, HAAVARD PEDERSEN", PT4Colors::White);
    m_gfx.drawText(startX + 48, startY + 100, "AKUSTIKRAUSCH (ANDREAS WENDORF)", PT4Colors::White);
    m_gfx.drawText(startX + 48, startY + 112, "AMIGA FREELANCERS (LARS HAMRE) & CRYPTOBURNERS", m_gfx.getPaletteColor(2));

    m_gfx.drawText(startX + 32, startY + 128, "VER: 4.1.20   BUILD: #4102   " __DATE__ "  " __TIME__, PT4Colors::Yellow);
    m_gfx.drawText(startX + 32, startY + 144, "CLICK ANYWHERE OR PRESS ESC TO RETURN TO PATTERN EDITOR", PT4Colors::Green);
}

void PT4UI::onModuleLoaded(const std::string& path) {
    m_modulePath = path;
    PT4OptPages::loadInfo(m_tracker.songInfo(), path);
    PT4Vst::get().load(path); m_vstHash = 0;
    m_samplerSelStart = m_samplerSelEnd = 0;
}

// ---------------------------------------------------------------------------------------------
// Playback / model sync
// ---------------------------------------------------------------------------------------------
bool PT4UI::prepareSong(bool patternOnly) {
    if (m_tracker.hasExtSong()) return true;
    bool need = !m_tracker.getLibpt4Song() || m_tracker.checkModified() || (m_tracker.isSongPatternOnly() != patternOnly);
    if (!need) return true;
    m_audio.setSong(nullptr); // detach before the old song is closed
    return m_tracker.rebuildLibpt4Song(patternOnly);
}

void PT4UI::startPlayback(int mode, bool record) {
    if (mode == 0 && !record) {
        if (m_radioMode) {
            radioNextTrack();
            return;
        }
        if (m_playlistMode && !m_playlist.empty()) {
            if (m_playlistPlayingIdx < 0 || m_playlistPlayingIdx >= (int)m_playlist.size() ||
                m_modulePath != m_playlist[m_playlistPlayingIdx].path) {
                int startIdx = (m_playlistPlayingIdx >= 0 && m_playlistPlayingIdx < (int)m_playlist.size())
                    ? m_playlistPlayingIdx
                    : ((m_playlistPlayType == 2) ? (int)(std::rand() % m_playlist.size()) : 0);
                playlistPlayIndex(startIdx);
                return;
            }
        }
    }
    startPlaybackInternal(mode, record);
}

void PT4UI::startPlaybackInternal(int mode, bool record) {
    bool pat = (mode == 1);
    m_audio.stopPreview();
    if (!prepareSong(pat)) { setStatusMessage("CAN'T PLAY THIS SONG"); return; }
    {
        PT4Vst& v = PT4Vst::get();
        if (v.hasAssignments()) v.prepare(m_tracker);
    }
    m_audio.setSongLoop(pat || (!m_playlistMode && !m_radioMode));
    int order = pat ? 0 : (mode == 0 ? m_resumeOrder : m_tracker.getCurrentOrder());
    int row = (mode == 2) ? m_tracker.getCurrentRow() : (mode == 0 ? m_resumeRow : 0);
    if (order < 0 || order >= m_tracker.getSongLength()) order = 0;
    // XM/IT: the cursor row is inside the 64-row page shown, add the page start
    if (m_tracker.hasExtSong() && (mode == 2 || pat)) row += m_tracker.extRowBase(m_tracker.getCurrentPattern());
    const int maxRow = m_tracker.hasExtSong() ? std::min(255, m_tracker.extPatternRows(pat ? m_tracker.getCurrentPattern() : m_tracker.getOrder(order)) - 1) : 63;
    if (row < 0 || row > maxRow) row = 0;
    m_resumeOrder = 0; m_resumeRow = 0;
    if (!m_audio.isPlaying()) { m_playStartSpeed = m_tracker.getSpeed(); m_playStartTempo = m_tracker.getTempo(); }
    if (m_tracker.hasExtSong()) {
        m_audio.setExtMixer(m_tracker.getExtMixer());
        if (pat) m_tracker.getExtMixer()->playPattern(m_tracker.getCurrentPattern(), row);
        else m_tracker.getExtMixer()->playSong(order, row);
    } else {
        pt4_song* s = m_tracker.getLibpt4Song();
        int sp = m_playStartSpeed, tp = m_playStartTempo;
        if (mode == 0 && (order || row)) { sp = m_resumeSpeed; tp = m_resumeTempo; }   // CONTINUE: the timing it stopped with
        if (order == 0 && row == 0) m_audio.setSongAt(s, -1, 0, sp, tp);
        else m_audio.setSongAt(s, order, row, sp, tp);
        if (sp != 6) m_audio.setLiveTiming(sp, 0);   // a restart begins with speed 6
    }
    m_audio.play();
    if (pat) m_tracker.playPattern(); else m_tracker.playSong();
    m_tracker.setEditMode(record);
    setStatusMessage(record ? (pat ? "RECORD PATTERN." : "RECORD SONG....") : (pat ? "PLAY PATTERN..." : (mode == 2 ? "CONTINUE SONG.." : "PLAY MODULE....")));
}

void PT4UI::stopPlayback() {
    if (m_audio.isPlaying()) {
        m_resumeOrder = std::clamp(m_audio.getCurrentOrder(), 0, std::max(0, m_tracker.getSongLength() - 1));
        m_resumeRow = std::clamp(m_audio.getCurrentRow(), 0, m_tracker.hasExtSong() ? 255 : 63);   // XM/IT rows go past 63
        m_resumeSpeed = m_audio.getLiveSpeed();
        m_resumeTempo = m_audio.getLiveTempo();
        PT4Vst::get().allNotesOff();
        m_audio.softStop();
        m_tracker.stop();
        m_tracker.syncPosition(m_resumeOrder, m_resumeRow);
        m_tracker.setSpeed(m_playStartSpeed);   // the gadgets show the start values again
        m_tracker.setTempo(m_playStartTempo);
    } else {
        m_resumeOrder = 0;
        m_resumeRow = 0;
        PT4Vst::get().allNotesOff();
        m_audio.stop();
        m_tracker.stop();
    }
}

void PT4UI::afterInput() {
    {
        PT4Vst& v = PT4Vst::get();
        if (v.hasAssignments() || v.active()) {
            uint64_t h = v.usageHash(m_tracker);
            if (h != m_vstHash || v.takeEditorClosed()) { m_vstHash = h; v.prepare(m_tracker); }
        }
    }
    if (m_tracker.hasExtSong()) return;
    if (!m_tracker.checkModified()) return;
    if (!m_audio.isPlaying()) return;
    // live edit while playing: rebuild the replayer song and continue at the same position
    pt4_song* old = m_audio.getSong();
    int sp = 6, tp = 125;
    if (old) pt4_get_timing(old, &sp, &tp);
    int ord = m_audio.getCurrentOrder(), row = m_audio.getCurrentRow();
    bool pat = m_tracker.isSongPatternOnly();
    m_audio.setSong(nullptr);
    if (m_tracker.rebuildLibpt4Song(pat)) {
        m_audio.setSongAt(m_tracker.getLibpt4Song(), pat ? 0 : ord, row, sp, tp, !pat); // keep the order history
    } else {
        stopPlayback();
        setStatusMessage("ERROR REBUILDING SONG");
    }
}

void PT4UI::applyAudioOptions() {
    // stereo separation in quarters as AHI: 100 % = 0 .. 0 % = 4 (mono)
    m_audio.setStereoQuarters((100 - std::max(0, std::min(100, m_setupStereo)) + 12) / 25);
    m_audio.setVblTiming(m_setupTimingVBL);
}

void PT4UI::changeTiming(int dSpeed, int dTempo) {
    if (dSpeed) m_tracker.setSpeed(std::clamp(m_tracker.getSpeed() + dSpeed, 1, 31));
    if (dTempo) m_tracker.setTempo(std::clamp(m_tracker.getTempo() + dTempo, 32, 255));
    if (m_audio.isPlaying()) m_audio.setLiveTiming(dSpeed ? m_tracker.getSpeed() : 0, dTempo ? m_tracker.getTempo() : 0);
    else { m_resumeSpeed = m_tracker.getSpeed(); m_resumeTempo = m_tracker.getTempo(); }
}

// ---------------------------------------------------------------------------------------------
// Modal requesters
// ---------------------------------------------------------------------------------------------
struct PT4ModalRect { int x, y, w, h, res; const char* label; };

static void modalLayout(const std::vector<std::string>& items, int type, int& bx, int& by, int& bw, int& bh,
                        std::vector<PT4ModalRect>& r) {
    r.clear();
    if (type == 3) {
        bw = 240; bh = 34 + (int)items.size() * 16;
    } else {
        bw = 320; bh = (type == 2) ? 84 : 66;
    }
    bx = (PT4_SCREEN_WIDTH - bw) / 2; by = (PT4_SCREEN_HEIGHT - bh) / 2;
    if (type == 1) {
        r.push_back({ bx + 56, by + 36, 80, 14, 1, "YES" });
        r.push_back({ bx + 184, by + 36, 80, 14, 0, "NO" });
    } else if (type == 2) {
        r.push_back({ bx + 56, by + 58, 80, 14, 1, "OK" });
        r.push_back({ bx + 184, by + 58, 80, 14, 0, "CANCEL" });
    } else if (type == 3) {
        for (size_t i = 0; i < items.size(); ++i) r.push_back({ bx + 20, by + 26 + (int)i * 16, bw - 40, 14, (int)i, items[i].c_str() });
    }
}

void PT4UI::openConfirm(const std::string& title, std::function<void(bool)> cb) {
    m_modal = Modal();
    m_modal.type = 1; m_modal.title = title;
    m_modal.cb = [cb](int r, const std::string&) { if (cb) cb(r == 1); };
}

void PT4UI::openPrompt(const std::string& title, const std::string& init, size_t maxLen, bool numeric,
                       std::function<void(const std::string&)> cb) {
    m_modal = Modal();
    m_modal.type = 2; m_modal.title = title; m_modal.text = init; m_modal.maxLen = maxLen; m_modal.numeric = numeric;
    m_modal.fresh = !init.empty();
    m_modal.cb = [cb](int r, const std::string& t) { if (r == 1 && cb) cb(t); };
}

void PT4UI::openMenu(const std::string& title, const std::vector<std::string>& items, std::function<void(int)> cb) {
    m_modal = Modal();
    m_modal.type = 3; m_modal.title = title; m_modal.items = items;
    m_modal.cb = [cb](int r, const std::string&) { if (cb) cb(r); };
}

void PT4UI::closeModal(int result) {
    auto cb = m_modal.cb;
    std::string text = m_modal.text;
    m_modal = Modal();
    if (cb) cb(result, text);
}

void PT4UI::renderModal() {
    if (!m_modal.type) return;
    uint32_t mid = m_gfx.getPaletteColor(2), fg = m_gfx.getPaletteColor(1), dark = m_gfx.getPaletteColor(0);
    uint32_t bg = m_gfx.getPatternBg();
    int bx, by, bw, bh; std::vector<PT4ModalRect> rects;
    modalLayout(m_modal.items, m_modal.type, bx, by, bw, bh, rects);
    m_gfx.fillRect(bx, by, bw, bh, mid);
    m_gfx.drawLine(bx, by, bx + bw - 1, by, fg);
    m_gfx.drawLine(bx, by, bx, by + bh - 1, fg);
    m_gfx.drawLine(bx, by + bh - 1, bx + bw - 1, by + bh - 1, dark);
    m_gfx.drawLine(bx + bw - 1, by, bx + bw - 1, by + bh - 1, dark);
    m_gfx.fillRect(bx + 6, by + 6, bw - 12, bh - 12, bg);
    m_gfx.drawRect(bx + 6, by + 6, bw - 12, bh - 12, dark);
    int tw = (int)m_modal.title.size() * 8;
    m_gfx.drawText(bx + std::max(12, (bw - tw) / 2), by + 12, m_modal.title, PT4Colors::White);
    if (m_modal.type == 2) {
        m_gfx.fillRect(bx + 16, by + 30, bw - 32, 14, PT4Colors::Black);
        bool cur = (pt4Ticks() / 350) % 2 == 0;
        std::string t = m_modal.text + (cur ? "_" : " ");
        size_t maxShow = (size_t)((bw - 40) / 8);
        if (t.size() > maxShow) t = t.substr(t.size() - maxShow);
        m_gfx.drawText(bx + 20, by + 34, t, m_gfx.getPaletteColor(3));
    }
    for (const auto& r : rects) {
        m_gfx.fillRect(r.x, r.y, r.w, r.h, mid);
        m_gfx.drawLine(r.x, r.y, r.x + r.w - 1, r.y, fg);
        m_gfx.drawLine(r.x, r.y, r.x, r.y + r.h - 1, fg);
        m_gfx.drawLine(r.x, r.y + r.h - 1, r.x + r.w - 1, r.y + r.h - 1, dark);
        m_gfx.drawLine(r.x + r.w - 1, r.y, r.x + r.w - 1, r.y + r.h - 1, dark);
        m_gfx.drawTextBold(r.x + (r.w - (int)std::strlen(r.label) * 7) / 2, r.y + 4, r.label);
    }
}

bool PT4UI::modalMouse(int x, int y) {
    int bx, by, bw, bh; std::vector<PT4ModalRect> rects;
    modalLayout(m_modal.items, m_modal.type, bx, by, bw, bh, rects);
    for (const auto& r : rects)
        if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) { closeModal(r.res); return true; }
    if (x < bx || x >= bx + bw || y < by || y >= by + bh) closeModal(m_modal.type == 3 ? -1 : 0);
    return true;
}

bool PT4UI::modalKey(int vk) {
    switch (m_modal.type) {
    case 1:
        if (vk == 'Y' || vk == VK_RETURN) closeModal(1);
        else if (vk == 'N' || vk == VK_ESCAPE) closeModal(0);
        break;
    case 2:
        if (vk == VK_RETURN) closeModal(1);
        else if (vk == VK_ESCAPE) closeModal(0);
        break;
    case 3:
        if (vk == VK_ESCAPE) closeModal(-1);
        else if (vk >= '1' && vk < '1' + (int)m_modal.items.size()) closeModal(vk - '1');
        break;
    }
    return true;
}

bool PT4UI::modalChar(char ch) {
    if (m_modal.type != 2) return true;
    if (ch == '\b') { m_modal.fresh = false; if (!m_modal.text.empty()) m_modal.text.pop_back(); return true; }
    if ((unsigned char)ch < 32 || ch == 127) return true;
    if (m_modal.fresh) { m_modal.fresh = false; m_modal.text.clear(); }
    if (m_modal.numeric && !((ch >= '0' && ch <= '9') || (ch == '-' && m_modal.text.empty()))) return true;
    if (m_modal.text.size() < m_modal.maxLen) m_modal.text.push_back(ch);
    return true;
}

// ---------------------------------------------------------------------------------------------
// CLEAR / REPAIR / PRINT
// ---------------------------------------------------------------------------------------------
void PT4UI::doClear(int what) {
    switch (what) {
    case 0: m_tracker.clearTrack(); setStatusMessage("TRACK CLEARED"); break;
    case 1: m_tracker.clearPattern(); setStatusMessage("PATTERN CLEARED"); break;
    case 2:
        openConfirm("CLEAR THE SONG ?", [this](bool yes) {
            if (!yes) return;
            m_tracker.clearSong(); setStatusMessage("SONG CLEARED");
        });
        break;
    case 3:
        openConfirm("CLEAR ALL INSTRUMENTS ?", [this](bool yes) {
            if (!yes) return;
            m_audio.stopPreview();
            m_tracker.clearInstruments(); setStatusMessage("INSTRUMENTS CLEARED");
        });
        break;
    case 4:
        openConfirm("CLEAR EVERYTHING ?", [this](bool yes) {
            if (!yes) return;
            stopPlayback();
            m_tracker.clearAll();
            m_tracker.songInfo() = PT4SongInfo();
            m_samplerSelStart = m_samplerSelEnd = 0;
            setStatusMessage("ALL CLEARED");
        });
        break;
    }
}

void PT4UI::repairSong() {
    int fixes = 0;
    for (int i = 1; i <= 31; ++i) {
        PT4Sample& s = m_tracker.sampleAt(i);
        if (s.pcmData.size() & 1) { s.pcmData.push_back(0); ++fixes; }
        if (s.length != s.pcmData.size()) { s.length = (uint32_t)s.pcmData.size(); ++fixes; }
        if (s.volume > 64) { s.volume = 64; ++fixes; }
        if (s.finetune < -8) { s.finetune = -8; ++fixes; }
        if (s.finetune > 7) { s.finetune = 7; ++fixes; }
        if (s.loopLength > 2) {
            if (s.loopStart >= s.length) { s.loopStart = 0; s.loopLength = 2; ++fixes; }
            else if (s.loopStart + s.loopLength > s.length) { s.loopLength = s.length - s.loopStart; ++fixes; }
        } else if (s.loopLength < 2) { s.loopLength = 2; ++fixes; }
    }
    int sl = m_tracker.getSongLength();
    if (sl < 1 || sl > 128) { m_tracker.setSongLength(std::max(1, std::min(128, sl))); ++fixes; }
    for (int o = 0; o < m_tracker.getSongLength(); ++o) {
        int p = m_tracker.getOrder(o);
        if (p >= PT4_MAX_PATTERNS) { m_tracker.setOrderPattern(o, 0); ++fixes; }
        else if (p >= m_tracker.getNumPatterns()) { m_tracker.ensurePattern(p); ++fixes; }
    }
    for (int p = 0; p < m_tracker.getNumPatterns(); ++p)
        for (int r = 0; r < PT4_PATTERN_ROWS; ++r)
            for (int c = 0; c < m_tracker.getNumChannels(); ++c) {
                PT4Cell& cell = m_tracker.getCell(p, r, c);
                if (cell.sample >= PT4_MAX_SAMPLES) { cell.sample = 0; ++fixes; }
                if (cell.note > PT4_NOTE_MAX) { cell.note = 0; ++fixes; }
            }
    char msg[64]; std::snprintf(msg, sizeof(msg), "MODULE REPAIRED (%d FIXES)", fixes);
    setStatusMessage(msg);
}

void PT4UI::printSong() {
    std::string base = m_modulePath.empty() ? std::string("song") : m_modulePath;
    std::string path = base + ".txt";
    FILE* fp = fopen(path.c_str(), "wb");
    if (!fp) { setStatusMessage("CAN'T OPEN PRINT FILE"); return; }
    fprintf(fp, "PROTRACKER 4.1 SONG LISTING\r\nSONGNAME: %s\r\nAUTHOR:   %s\r\nTRACKS:   %d\r\nLENGTH:   %d\r\n\r\nSAMPLES\r\n",
            m_tracker.getSongName().c_str(), m_tracker.songInfo().author.c_str(), m_tracker.getNumChannels(), m_tracker.getSongLength());
    for (int i = 1; i <= 31; ++i) {
        const PT4Sample& s = m_tracker.getSample(i);
        if (s.length == 0 && !s.name[0]) continue;
        fprintf(fp, "%02d %-22s LEN %6u VOL %02d FINE %+d LOOP %u/%u\r\n", i, s.name, s.length, s.volume, (int)s.finetune, s.loopStart, s.loopLength);
    }
    fprintf(fp, "\r\nORDERS\r\n");
    for (int o = 0; o < m_tracker.getSongLength(); ++o) fprintf(fp, "%03d: %02d\r\n", o, m_tracker.getOrder(o));
    for (int p = 0; p < m_tracker.getNumPatterns(); ++p) {
        fprintf(fp, "\r\nPATTERN %02d\r\n", p);
        for (int r = 0; r < PT4_PATTERN_ROWS; ++r) {
            fprintf(fp, "%02d ", r);
            for (int c = 0; c < m_tracker.getNumChannels(); ++c) {
                const PT4Cell& cell = m_tracker.getCell(p, r, c);
                fprintf(fp, "| %s %02d %X%02X ", (cell.note > 0 && cell.note <= PT4_NOTE_MAX) ? pt4_note_names[cell.note] : "---", cell.sample, cell.effect, cell.param);
            }
            fprintf(fp, "\r\n");
        }
    }
    fclose(fp);
    setStatusMessage("PRINTED TO " + path.substr(path.find_last_of("\\/") == std::string::npos ? 0 : path.find_last_of("\\/") + 1));
}

// ---------------------------------------------------------------------------------------------
// VST host menus
// ---------------------------------------------------------------------------------------------
void PT4UI::openPagedMenu(const std::string& title, const std::vector<std::string>& items, std::function<void(int)> cb, int page) {
    const int per = 10;
    int total = (int)items.size();
    int pages = std::max(1, (total + per - 1) / per);
    page = std::max(0, std::min(pages - 1, page));
    std::vector<std::string> shown; std::vector<int> map;
    for (int i = page * per; i < std::min(total, (page + 1) * per); ++i) { shown.push_back(items[i]); map.push_back(i); }
    if (page > 0) { shown.push_back("<< PREV"); map.push_back(-1); }
    if (page < pages - 1) { shown.push_back("NEXT >>"); map.push_back(-2); }
    shown.push_back("CANCEL"); map.push_back(-3);
    openMenu(title + " " + std::to_string(page + 1) + "/" + std::to_string(pages), shown, [this, title, items, cb, page, map](int r) {
        if (r < 0 || r >= (int)map.size()) return;
        int m = map[r];
        if (m == -1) openPagedMenu(title, items, cb, page - 1);
        else if (m == -2) openPagedMenu(title, items, cb, page + 1);
        else if (m >= 0) cb(m);
    });
}

void PT4UI::requestQuit() {
    PostQuitMessage(0);
}

void PT4UI::openVstPluginMenu(int kind) {
    PT4Vst& v = PT4Vst::get();
    HWND hw = GetActiveWindow();
    int sample = m_tracker.getSelectedSampleIndex();
    int track = m_tracker.getCurrentChannel();
    if (kind == 3 || kind == 4) {
        bool has = (kind == 3) ? !v.instrument(sample).empty() : !v.trackFx(track).empty();
        if (!has) { setStatusMessage(kind == 3 ? "NO VSTI ON THIS SAMPLE" : "NO VST FX ON THIS TRACK"); return; }
        v.prepare(m_tracker);
        bool ok = (kind == 3) ? v.openInstrumentEditor(sample, hw) : v.openFxEditor(track, hw);
        if (!ok) setStatusMessage(v.lastError().empty() ? "PLUGIN HAS NO EDITOR" : "VST: " + v.lastError());
        return;
    }
    if (m_vstFolder.empty()) {
        setStatusMessage("SET THE VST FOLDER FIRST");
        m_pathsDialogActive = true; m_pathsEditField = 2;
        return;
    }
    if (m_vstScanModal) return;
    if (v.folder() != m_vstFolder) v.setFolder(m_vstFolder);
    v.scan(false); // the list of the last scan (pt4_vstcache.txt)
    std::vector<PT4VstInfo> all = v.plugins();
    if (all.empty()) { // never scanned (or nothing found last time): scan now, with the progress window
        startVstScan();
        return;
    }
    std::vector<std::string> items = { "NONE" };
    std::vector<std::string> paths = { "" };
    std::string cur = (kind == 1) ? v.instrument(sample) : v.trackFx(track);
    for (const PT4VstInfo& p : all) {
        if (p.synth != (kind == 1)) continue;
        std::string tag = p.kind == 2 ? "[VST3] " : "";
        items.push_back((cur == p.id() ? "* " : "") + tag + p.name.substr(0, 30));
        paths.push_back(p.id());
    }
    items.push_back("RESCAN PLUGINS...");
    paths.push_back("\x01rescan");
    if (items.size() == 2) {
        setStatusMessage(kind == 1 ? "NO VSTI IN THE LIST (FX ONLY?)" : "NO VST FX IN THE LIST (VSTI ONLY?)");
    }
    std::string title = (kind == 1) ? ("VSTI FOR SAMPLE " + std::to_string(sample)) : ("VST FX FOR TRACK " + std::to_string(track + 1));
    openPagedMenu(title, items, [this, kind, sample, track, paths, items](int i) {
        PT4Vst& vv = PT4Vst::get();
        const std::string& path = paths[i];
        if (path == "\x01rescan") { startVstScan(); return; }
        if (kind == 1) {
            vv.setInstrument(sample, path);
            PT4Sample& s = m_tracker.sampleAt(sample);
            if (!path.empty() && s.length == 0) { // slot name shows the plugin
                std::memset(s.name, 0, sizeof(s.name));
                std::strncpy(s.name, ("VSTi:" + items[i]).substr(0, 22).c_str(), 22);
            }
        } else {
            vv.setTrackFx(track, path);
        }
        m_vstHash = 0;
        vv.prepare(m_tracker);
        setStatusMessage(path.empty() ? "VST REMOVED" : "VST ASSIGNED");
    });
}

// ---------------------------------------------------------------------------------------------
// Built-in instruments / effects: synth presets, SoundFonts, FX
// ---------------------------------------------------------------------------------------------
void PT4UI::assignInstrument(int sample, const std::string& path, const std::string& label) {
    PT4Vst& vv = PT4Vst::get();
    m_panel = ProcPanel();
    vv.setInstrument(sample, path);
    PT4Sample& s = m_tracker.sampleAt(sample);
    if (!path.empty() && s.length == 0) {
        std::memset(s.name, 0, sizeof(s.name));
        std::strncpy(s.name, label.substr(0, 22).c_str(), 22);
    }
    m_vstHash = 0;
    vv.prepare(m_tracker);
    if (!path.empty()) vv.ensureLive(sample);
    setStatusMessage(path.empty() ? "INSTRUMENT REMOVED" : "INSTRUMENT ASSIGNED");
}

void PT4UI::assignFx(int track, const std::string& path, const std::string&) {
    PT4Vst& vv = PT4Vst::get();
    m_panel = ProcPanel();
    vv.setTrackFx(track, path);
    m_vstHash = 0;
    vv.prepare(m_tracker);
    setStatusMessage(path.empty() ? "FX REMOVED" : "FX ASSIGNED");
}

std::vector<std::string> PT4UI::scanSf2Files() const {
    std::vector<std::string> dirs = { m_sf2Folder, m_defaultSmpPath, m_defaultModPath, m_vstFolder, "Soundfonts", "SoundFonts", "." };
    std::vector<std::string> found;
    for (const std::string& d : dirs) {
        if (d.empty()) continue;
        std::error_code ec;
        if (!fs::is_directory(d, ec)) continue;
        int budget = 4000;
        for (auto it = fs::recursive_directory_iterator(d, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::recursive_directory_iterator() && budget > 0; it.increment(ec), --budget) {
            std::error_code e2;
            if (it.depth() > 3) { it.disable_recursion_pending(); }
            if (!it->is_regular_file(e2)) continue;
            if (lowerStr(it->path().extension().string()) != ".sf2") continue;
            std::string full = it->path().string();
            if (std::find(found.begin(), found.end(), full) == found.end()) found.push_back(full);
        }
    }
    return found;
}

void PT4UI::applyGeneralSf2Change(const std::string& oldSf2) {
    if (m_generalSf2 == oldSf2 || m_generalSf2.empty()) return;
    int swapped = PT4Vst::get().replaceSf2File(oldSf2, m_generalSf2, m_tracker);
    if (swapped > 0) {
        // Refresh sample slot names and live instances immediately
        PT4Vst& vv = PT4Vst::get();
        for (int s = 1; s < 64; ++s) {
            std::string sp = vv.instrument(s);
            if (sp.compare(0, 4, "sf2:") == 0) {
                PT4Sample& smp = m_tracker.sampleAt(s);
                if (smp.length == 0) {
                    std::memset(smp.name, 0, sizeof(smp.name));
                    std::strncpy(smp.name, ("SF2:" + pt4_proc_name(sp)).substr(0, 22).c_str(), 22);
                }
            }
        }
        m_vstHash = 0;
        int curS = m_tracker.getSelectedSampleIndex();
        if (!vv.instrument(curS).empty()) vv.ensureLive(curS);
        setStatusMessage("GENERAL SF2 SWITCHED (" + std::to_string(swapped) + " SLOTS)");
    } else {
        setStatusMessage("GENERAL SF2: " + fs::path(m_generalSf2).filename().string());
    }
}

void PT4UI::openGeneralSf2Picker() {
    std::vector<std::string> found = scanSf2Files();
    std::vector<std::string> items = { "(NONE)" };
    for (const std::string& f : found) items.push_back(fs::path(f).filename().string().substr(0, 26));
    items.push_back("BROWSE FILE...");
    openPagedMenu("SELECT GENERAL SF2", items, [this, found](int i) {
        std::string old = m_generalSf2;
        if (i == 0) {
            m_generalSf2.clear();
            saveDefaultPaths();
            setStatusMessage("GENERAL SF2 CLEARED");
            return;
        }
        if (i >= 1 && i <= (int)found.size()) {
            m_generalSf2 = found[(size_t)(i - 1)];
            saveDefaultPaths();
            applyGeneralSf2Change(old);
            return;
        }
        OPENFILENAMEA ofn; char szFile[512] = { 0 };
        std::memset(&ofn, 0, sizeof(ofn));
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = GetActiveWindow();
        ofn.lpstrFilter = "SoundFont 2 (*.sf2)\0*.sf2\0All Files (*.*)\0*.*\0";
        ofn.lpstrFile = szFile;
        ofn.nMaxFile = sizeof(szFile);
        ofn.lpstrInitialDir = m_sf2Folder.empty() ? NULL : m_sf2Folder.c_str();
        ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;
        if (GetOpenFileNameA(&ofn)) {
            m_generalSf2 = szFile;
            saveDefaultPaths();
            applyGeneralSf2Change(old);
        }
    });
}

void PT4UI::openSf2PresetMenu(const std::string& file, int sample) {
    std::vector<PT4Sf2Preset> list;
    if (!pt4_sf2_list(file, list)) { setStatusMessage("NOT A VALID SOUNDFONT (SF2)"); return; }
    std::vector<std::string> items;
    for (const PT4Sf2Preset& p : list) {
        char b[8]; std::snprintf(b, sizeof(b), "%03d ", p.preset);
        items.push_back(std::string(p.bank ? "B" + std::to_string(p.bank) + ":" : "") + b + p.name.substr(0, 20));
    }
    openPagedMenu("SF2 PRESET", items, [this, file, sample, list](int i) {
        const PT4Sf2Preset& p = list[(size_t)i];
        assignInstrument(sample, "sf2:" + file + "#" + std::to_string(p.bank) + "#" + std::to_string(p.preset), "SF2:" + p.name);
        openProcParamMenu(false, sample, 0);
    });
}

void PT4UI::openSf2FileMenu(int sample) {
    std::vector<std::string> found = scanSf2Files();
    if (found.empty()) {
        setStatusMessage("SET SF2 FOLDER IN PATHS OR LOAD .SF2 IN DISK OP");
        m_pathsDialogActive = true; m_pathsEditField = 3;
        return;
    }
    std::vector<std::string> items;
    for (const std::string& f : found) items.push_back(fs::path(f).stem().string().substr(0, 26));
    openPagedMenu("SOUNDFONT FILE", items, [this, found, sample](int i) {
        const std::string& file = found[(size_t)i];
        std::vector<PT4Sf2Preset> list;
        if (!pt4_sf2_list(file, list) || list.empty()) { setStatusMessage("NOT A VALID SOUNDFONT (SF2)"); return; }
        // Assign the first preset directly and open its settings panel (with combo to switch presets anytime)
        const PT4Sf2Preset& p0 = list[0];
        assignInstrument(sample, "sf2:" + file + "#" + std::to_string(p0.bank) + "#" + std::to_string(p0.preset), "SF2:" + p0.name);
        openProcParamMenu(false, sample, 0);
    });
}

void PT4UI::openSynthMenu(int sample) {
    std::vector<std::string> cats;
    int n = pt4_synth_count();
    for (int i = 0; i < n; ++i) {
        std::string c = pt4_synth_category(i);
        if (std::find(cats.begin(), cats.end(), c) == cats.end()) cats.push_back(c);
    }
    std::vector<std::string> items;
    for (const std::string& c : cats) {
        int cnt = 0;
        for (int i = 0; i < n; ++i) if (c == pt4_synth_category(i)) ++cnt;
        items.push_back(c + " (" + std::to_string(cnt) + ")");
    }
    openPagedMenu("SYNTH: " + std::to_string(n) + " PRESETS", items, [this, cats, n, sample](int ci) {
        std::vector<std::string> names; std::vector<int> ids;
        for (int i = 0; i < n; ++i) if (cats[(size_t)ci] == pt4_synth_category(i)) { names.push_back(pt4_synth_name(i)); ids.push_back(i); }
        openPagedMenu(cats[(size_t)ci], names, [this, names, ids, sample](int k) {
            assignInstrument(sample, "synth:" + std::to_string(ids[(size_t)k]), "SYN:" + names[(size_t)k]);
        });
    });
}

void PT4UI::openBuiltinFxMenu(int track) {
    std::vector<std::string> items;
    for (int i = 0; i < pt4_fx_count(); ++i) items.push_back(pt4_fx_name(i));
    openPagedMenu("FX FOR TRACK " + std::to_string(track + 1), items, [this, track](int i) {
        assignFx(track, "fx:" + std::to_string(i), pt4_fx_name(i));
    });
}

static int pt4KeyNoteOffset(int vk, int scan, bool gerSwap);
void PT4UI::openProcParamMenu(bool fx, int idx, int) {
    PT4Vst& v = PT4Vst::get();
    std::vector<PT4Vst::PT4ProcParam> ps;
    if (!v.procParams(fx, idx, ps) || ps.empty()) { setStatusMessage("NO PARAMETERS"); return; }
    std::string path = fx ? v.trackFx(idx) : v.instrument(idx);
    m_panel = ProcPanel();
    m_panel.active = true; m_panel.fx = fx; m_panel.idx = idx;
    m_panel.title = (fx ? "FX TRACK " + std::to_string(idx + 1) + ": " : "INST S" + std::to_string(idx) + ": ") + pt4_proc_name(path);
    m_panel.disp.reset(pt4_proc_create(path, 48000));
    for (size_t i = 0; i < ps.size(); ++i) {
        m_panel.names.push_back(ps[i].name);
        m_panel.vals.push_back(ps[i].value);
        if (m_panel.disp) m_panel.disp->setParam((int)i, ps[i].value);
        m_panel.texts.push_back(ps[i].text);
    }
    // If this is an SF2 instrument, populate the preset combo list so the user can switch presets anytime
    if (!fx && path.compare(0, 4, "sf2:") == 0) {
        size_t b = path.rfind('#');
        size_t a = (b != std::string::npos && b > 4) ? path.rfind('#', b - 1) : std::string::npos;
        if (a != std::string::npos && a >= 4) {
            m_panel.sf2File = path.substr(4, a - 4);
            int bk = std::atoi(path.substr(a + 1, b - a - 1).c_str());
            int pr = std::atoi(path.substr(b + 1).c_str());
            if (pt4_sf2_list(m_panel.sf2File, m_panel.sf2Presets) && !m_panel.sf2Presets.empty()) {
                m_panel.isSf2 = true;
                m_panel.sf2Cur = 0;
                for (size_t i = 0; i < m_panel.sf2Presets.size(); ++i) {
                    if (m_panel.sf2Presets[i].bank == bk && m_panel.sf2Presets[i].preset == pr) { m_panel.sf2Cur = (int)i; break; }
                }
            }
        }
    }
}

void PT4UI::selectSf2PanelPreset(int presetIdx) {
    if (!m_panel.active || !m_panel.isSf2 || m_panel.sf2Presets.empty()) return;
    int n = (int)m_panel.sf2Presets.size();
    presetIdx = ((presetIdx % n) + n) % n;
    m_panel.sf2Cur = presetIdx;
    const PT4Sf2Preset& p = m_panel.sf2Presets[(size_t)presetIdx];
    std::string spec = "sf2:" + m_panel.sf2File + "#" + std::to_string(p.bank) + "#" + std::to_string(p.preset);
    int sample = m_panel.idx;
    float gainVal = m_panel.vals.empty() ? 0.7f : m_panel.vals[0];
    PT4Vst& vv = PT4Vst::get();
    vv.setInstrument(sample, spec);
    vv.setProcParam(false, sample, 0, gainVal);
    PT4Sample& s = m_tracker.sampleAt(sample);
    if (s.length == 0) {
        std::memset(s.name, 0, sizeof(s.name));
        std::strncpy(s.name, ("SF2:" + p.name).substr(0, 22).c_str(), 22);
    }
    m_panel.title = "INST S" + std::to_string(sample) + ": " + p.name;
    m_vstHash = 0;
    vv.prepare(m_tracker);
    vv.ensureLive(sample);
    setStatusMessage("SF2 PRESET: " + p.name);
}

void PT4UI::panelGeometry(int& x, int& y, int& w, int& h, int& cols, int& rowsPer) const {
    int n = (int)m_panel.names.size();
    cols = n > 10 ? 2 : 1;
    rowsPer = (n + cols - 1) / cols;
    w = cols * 340 + 20;
    int sf2Extra = m_panel.isSf2 ? 22 : 0;
    h = 30 + sf2Extra + rowsPer * 16 + 26;
    x = (PT4_SCREEN_WIDTH - w) / 2;
    y = std::max(4, (PT4_SCREEN_HEIGHT - h) / 2 - (m_pianoOpen ? 30 : 0));
}

// slider column: x offset of the bar inside a column, and its width
static const int PT4_PANEL_BAR_X = 104, PT4_PANEL_BAR_W = 150;

void PT4UI::renderProcPanel() {
    int px, py, pw, ph, cols, rowsPer;
    panelGeometry(px, py, pw, ph, cols, rowsPer);
    uint32_t mid = m_gfx.getPaletteColor(2), fg = m_gfx.getPaletteColor(1), dark = m_gfx.getPaletteColor(0), accent = m_gfx.getPaletteColor(3);
    m_gfx.fillRect(px, py, pw, ph, mid);
    m_gfx.drawLine(px, py, px + pw - 1, py, fg); m_gfx.drawLine(px, py, px, py + ph - 1, fg);
    m_gfx.drawLine(px, py + ph - 1, px + pw - 1, py + ph - 1, dark); m_gfx.drawLine(px + pw - 1, py, px + pw - 1, py + ph - 1, dark);
    m_gfx.drawTextBold(px + 10, py + 8, m_panel.title.substr(0, (size_t)(pw - 20) / 7).c_str());

    int paramTop = py + 26;
    if (m_panel.isSf2 && !m_panel.sf2Presets.empty()) {
        // SF2 Preset combo bar: PRESET: [ < ] [ 000 Preset Name        v ] [ > ]
        int cy = py + 24;
        m_gfx.drawText(px + 10, cy + 3, "PRESET", PT4Colors::Black);
        int bx = px + 10 + PT4_PANEL_BAR_X;
        auto drawBtn = [&](int x, int y, int w, int h, const char* lbl) {
            m_gfx.fillRect(x, y, w, h, mid);
            m_gfx.drawLine(x, y, x + w - 1, y, fg); m_gfx.drawLine(x, y, x, y + h - 1, fg);
            m_gfx.drawLine(x, y + h - 1, x + w - 1, y + h - 1, dark); m_gfx.drawLine(x + w - 1, y, x + w - 1, y + h - 1, dark);
            m_gfx.drawTextBold(x + (w - (int)std::strlen(lbl) * 7) / 2, y + 3, lbl);
        };
        drawBtn(bx, cy, 18, 14, "<");
        int comboX = bx + 20, comboW = 196;
        m_gfx.fillRect(comboX, cy, comboW, 14, PT4Colors::Black);
        m_gfx.drawRect(comboX, cy, comboW, 14, dark);
        const PT4Sf2Preset& cp = m_panel.sf2Presets[(size_t)m_panel.sf2Cur];
        char pbuf[40];
        std::snprintf(pbuf, sizeof(pbuf), "%03d %-17.17s v", cp.preset, cp.name.c_str());
        m_gfx.drawText(comboX + 4, cy + 3, pbuf, PT4Colors::Yellow);
        drawBtn(comboX + comboW + 2, cy, 18, 14, ">");
        paramTop += 22;
    }

    int n = (int)m_panel.names.size();
    for (int i = 0; i < n; ++i) {
        int col = i / rowsPer, r = i % rowsPer;
        int rx = px + 10 + col * 340, ry = paramTop + r * 16;
        m_gfx.drawText(rx, ry + 1, m_panel.names[(size_t)i].substr(0, 13), PT4Colors::Black);
        int bx = rx + PT4_PANEL_BAR_X, bw = PT4_PANEL_BAR_W;
        m_gfx.fillRect(bx, ry, bw, 10, PT4Colors::Black);
        int fill = (int)std::lround(std::clamp(m_panel.vals[(size_t)i], 0.f, 1.f) * (bw - 2));
        m_gfx.fillRect(bx + 1, ry + 1, fill, 8, m_panel.drag == i ? PT4Colors::Yellow : accent);
        m_gfx.fillRect(std::min(bx + bw - 5, bx + 1 + fill - 2), ry - 1, 4, 12, PT4Colors::White);
        const std::string& tx = m_panel.texts[(size_t)i];
        if (!tx.empty() && tx.back() != '%') m_gfx.drawText(bx + bw + 6, ry + 1, tx.substr(0, 8), PT4Colors::Black); // names only, no numbers
    }
    int cx = px + pw / 2 - 40, cy = py + ph - 20;
    m_gfx.fillRect(cx, cy, 80, 14, mid);
    m_gfx.drawLine(cx, cy, cx + 79, cy, fg); m_gfx.drawLine(cx, cy, cx, cy + 13, fg);
    m_gfx.drawLine(cx, cy + 13, cx + 79, cy + 13, dark); m_gfx.drawLine(cx + 79, cy, cx + 79, cy + 13, dark);
    m_gfx.drawTextBold(cx + 21, cy + 4, "CLOSE");
}

void PT4UI::procPanelSet(int i, int x) {
    int px, py, pw, ph, cols, rowsPer;
    panelGeometry(px, py, pw, ph, cols, rowsPer);
    int col = i / rowsPer;
    int bx = px + 10 + col * 340 + PT4_PANEL_BAR_X;
    float v = std::clamp((float)(x - bx - 1) / (float)(PT4_PANEL_BAR_W - 3), 0.f, 1.f);
    m_panel.vals[(size_t)i] = v;
    if (m_panel.disp) { m_panel.disp->setParam(i, v); m_panel.texts[(size_t)i] = m_panel.disp->paramText(i); }
    PT4Vst::get().setProcParam(m_panel.fx, m_panel.idx, i, v);
}

bool PT4UI::procPanelMouse(int x, int y) {
    int px, py, pw, ph, cols, rowsPer;
    panelGeometry(px, py, pw, ph, cols, rowsPer);
    if (x < px || x >= px + pw || y < py || y >= py + ph) return false;
    int cx = px + pw / 2 - 40, cy = py + ph - 20;
    if (x >= cx && x < cx + 80 && y >= cy && y < cy + 14) { m_panel = ProcPanel(); return true; }

    int paramTop = py + 26;
    if (m_panel.isSf2 && !m_panel.sf2Presets.empty()) {
        int py0 = py + 24;
        int bx = px + 10 + PT4_PANEL_BAR_X;
        int comboX = bx + 20, comboW = 196;
        if (y >= py0 && y < py0 + 14) {
            if (x >= bx && x < bx + 18) { selectSf2PanelPreset(m_panel.sf2Cur - 1); return true; }
            if (x >= comboX + comboW + 2 && x < comboX + comboW + 20) { selectSf2PanelPreset(m_panel.sf2Cur + 1); return true; }
            if (x >= comboX && x < comboX + comboW) {
                std::vector<std::string> items;
                for (const PT4Sf2Preset& p : m_panel.sf2Presets) {
                    char b[12]; std::snprintf(b, sizeof(b), "%03d ", p.preset);
                    items.push_back(std::string(p.bank ? "B" + std::to_string(p.bank) + ":" : "") + b + p.name.substr(0, 18));
                }
                openPagedMenu("SELECT SF2 PRESET", items, [this](int i) { selectSf2PanelPreset(i); }, m_panel.sf2Cur / 10);
                return true;
            }
        }
        paramTop += 22;
    }

    int n = (int)m_panel.names.size();
    for (int i = 0; i < n; ++i) {
        int col = i / rowsPer, r = i % rowsPer;
        int rx = px + 10 + col * 340, ry = paramTop + r * 16;
        int bx = rx + PT4_PANEL_BAR_X;
        if (x >= bx - 3 && x < bx + PT4_PANEL_BAR_W + 3 && y >= ry - 2 && y < ry + 13) {
            m_panel.drag = i;
            procPanelSet(i, x);
            return true;
        }
    }
    return true;
}

bool PT4UI::isLiveKey(int vk, int scan) const {
    if (vk == VK_MULTIPLY || vk == VK_DIVIDE) return true;
    if (scan == 0 && vk != 0) {
        scan = (int)MapVirtualKeyA((UINT)vk, 0);
    }
    return pt4KeyNoteOffset(vk, scan, m_setup->keyb == 1) >= 0;
}

void PT4UI::openVstMenu(int kind) {
    PT4Vst& v = PT4Vst::get();
    int sample = m_tracker.getSelectedSampleIndex();
    int track = m_tracker.getCurrentChannel();
    if (kind == 3 || kind == 4) {
        std::string cur = (kind == 3) ? v.instrument(sample) : v.trackFx(track);
        if (cur.empty()) { setStatusMessage(kind == 3 ? "NO INSTRUMENT ON THIS SAMPLE" : "NO FX ON THIS TRACK"); return; }
        if (pt4_is_internal(cur)) { openProcParamMenu(kind == 4, kind == 3 ? sample : track, 0); return; }
        openVstPluginMenu(kind);
        return;
    }
    if (kind == 1) {
        std::vector<std::string> items = { "NONE (REMOVE)", "SYNTH PRESETS", "SOUNDFONT SF2", "GENERAL SF2..." };
        items.push_back("VSTI PLUGINS");
        openMenu("INSTRUMENT S" + std::to_string(sample), items, [this, sample](int r) {
            if (r == 0) assignInstrument(sample, "", "");
            else if (r == 1) openSynthMenu(sample);
            else if (r == 2) openSf2FileMenu(sample);
            else if (r == 3) openGeneralSf2Picker();
            else if (r == 4) openVstPluginMenu(1);
        });
    } else {
        std::vector<std::string> items = { "NONE (REMOVE)", "BUILT-IN FX" };
        items.push_back("VST FX PLUGINS");
        openMenu("FX TRACK " + std::to_string(track + 1), items, [this, track](int r) {
            if (r == 0) assignFx(track, "", "");
            else if (r == 1) openBuiltinFxMenu(track);
            else if (r == 2) openVstPluginMenu(2);
        });
    }
}

// ---------------------------------------------------------------------------------------------
// Main (left panel) buttons. Ids are the ids of the original button table.
// ---------------------------------------------------------------------------------------------
void PT4UI::handleButtonClick(int buttonId) {
    PT4Sample& smp = m_tracker.getSelectedSample();
    auto numPrompt = [this](const std::string& title, int cur, std::function<void(int)> fn) {
        openPrompt(title, std::to_string(cur), 6, true, [fn](const std::string& t) { fn(std::atoi(t.c_str())); });
    };
    switch (buttonId) {
        case 1: // Quit
        case 2:
            m_quitConfirmActive = true;
            break;
        case 3: // song name
            openPrompt("SONG NAME", m_tracker.getSongName(), 20, false, [this](const std::string& t) { m_tracker.setSongName(t); });
            break;
        case 4: // master volume
            m_audio.setMasterVolume(m_audio.getMasterVolume() - 1); break;
        case 5:
            m_audio.setMasterVolume(m_audio.getMasterVolume() + 1); break;
        case 6: // title side: toggles the song info (INFO screen)
            break;
        case 7: // pos insert
            m_tracker.insertOrder();
            setStatusMessage("POSITION INSERTED");
            break;
        case 8: // pos delete
            m_tracker.deleteOrder();
            setStatusMessage("POSITION DELETED");
            break;
        case 9: // position value
            numPrompt("POSITION (0-127)", m_tracker.getCurrentOrder(), [this](int v) {
                int ord = std::max(0, std::min(m_tracker.getSongLength() - 1, v));
                m_tracker.setOrder(ord);
                m_resumeOrder = ord; m_resumeRow = 0;
                if (m_audio.isPlaying()) m_audio.jumpTo(ord, 0, m_tracker.getSpeed(), m_tracker.getTempo());
            });
            break;
        case 10: // pattern value
            numPrompt("PATTERN (0-99)", m_tracker.getCurrentPattern(), [this](int v) {
                v = std::max(0, std::min(PT4_MAX_PATTERNS - 1, v));
                m_tracker.ensurePattern(v);
                m_tracker.setOrderPattern(m_tracker.getCurrentOrder(), (uint8_t)v);
            });
            break;
        case 11: // length value
            numPrompt("SONG LENGTH (1-128)", m_tracker.getSongLength(), [this](int v) { m_tracker.setSongLength(std::max(1, std::min(128, v))); });
            break;
        case 12: // PLST
            m_screenMode = (m_screenMode == SCREEN_PLST) ? SCREEN_TRACKER : SCREEN_PLST;
            break;
        case 13: // POSEDIT
            m_posEditActive = !m_posEditActive;
            setStatusMessage(m_posEditActive ? "POSITION EDITOR ACTIVE" : "ALL RIGHT");
            break;
        case 14:
            m_tracker.prevOrder();
            m_resumeOrder = m_tracker.getCurrentOrder(); m_resumeRow = 0;
            if (m_audio.isPlaying()) m_audio.jumpTo(m_resumeOrder, 0, m_tracker.getSpeed(), m_tracker.getTempo());
            break;
        case 15:
            m_tracker.nextOrder();
            m_resumeOrder = m_tracker.getCurrentOrder(); m_resumeRow = 0;
            if (m_audio.isPlaying()) m_audio.jumpTo(m_resumeOrder, 0, m_tracker.getSpeed(), m_tracker.getTempo());
            break;
        case 16: m_tracker.prevPattern(); break;
        case 17: m_tracker.nextPattern(); break;
        case 18:
            if (m_tracker.getSongLength() > 1) m_tracker.setSongLength(m_tracker.getSongLength() - 1);
            break;
        case 19:
            if (m_tracker.getSongLength() < 128) m_tracker.setSongLength(m_tracker.getSongLength() + 1);
            break;
        case 20: startPlayback(0); break;                 // PLAY
        case 21: stopPlayback(); m_tracker.setEditMode(false); setStatusMessage("ALL RIGHT"); break; // STOP
        case 22: startPlayback(2); break;                 // CONTINUE
        case 23: startPlayback(1); break;                 // PATTERN
        case 24: startPlayback(m_opt->recordSong ? 0 : 1, true); break; // RECORD
        case 25: // EDIT
            m_tracker.toggleEditMode();
            setStatusMessage(m_tracker.isEditMode() ? "EDIT MODULE...." : "ALL RIGHT");
            break;
        case 26: // CLEAR: TRACK / PATTERN / SONG / INSTRUMENTS / ALL
            openMenu("CLEAR", { "TRACK", "PATTERN", "SONG", "INSTRUMENTS", "ALL", "CANCEL" }, [this](int i) {
                if (i >= 0 && i <= 4) doClear(i);
            });
            break;
        case 27: // SETUP
            m_screenMode = (m_screenMode == SCREEN_SETUP) ? SCREEN_TRACKER : SCREEN_SETUP;
            break;
        case 28: // DISK OP
            toggleDiskOp();
            break;
        case 29: // sample name
            openPrompt("SAMPLE NAME", smp.name, 22, false, [this](const std::string& t) {
                PT4Sample& s = m_tracker.getSelectedSample();
                std::memset(s.name, 0, sizeof(s.name));
                std::strncpy(s.name, t.c_str(), 22);
            });
            break;
        case 30: if (m_tracker.getSelectedSampleIndex() > 1) m_tracker.selectSample(m_tracker.getSelectedSampleIndex() - 1); break;
        case 31: if (m_tracker.getSelectedSampleIndex() < 31) m_tracker.selectSample(m_tracker.getSelectedSampleIndex() + 1); break;
        case 32: if (smp.volume > 0) smp.volume--; break;
        case 33: if (smp.volume < 64) smp.volume++; break;
        case 34: if (smp.finetune > -8) smp.finetune--; break;
        case 35: if (smp.finetune < 7) smp.finetune++; break;
        case 36:
            if (smp.length >= 2) {
                smp.length -= 2; smp.pcmData.resize(smp.length);
                if (smp.loopLength > 2 && smp.loopStart + smp.loopLength > smp.length) { smp.loopStart = 0; smp.loopLength = 2; }
            }
            break;
        case 37:
            if (smp.length < 131070) { smp.length += 2; smp.pcmData.resize(smp.length, 0); }
            break;
        case 38: if (smp.loopStart >= 2) smp.loopStart -= 2; break;
        case 39: if (smp.loopStart + 2 < smp.length) smp.loopStart += 2; break;
        case 40: if (smp.loopLength > 2) smp.loopLength -= 2; break;
        case 41: if (smp.loopStart + smp.loopLength + 2 <= smp.length) smp.loopLength += 2; break;
        case 42: numPrompt("SAMPLE (1-31)", m_tracker.getSelectedSampleIndex(), [this](int v) { m_tracker.selectSample(std::max(1, std::min(31, v))); }); break;
        case 43: numPrompt("VOLUME (0-64)", smp.volume, [this](int v) { m_tracker.getSelectedSample().volume = (uint8_t)std::max(0, std::min(64, v)); }); break;
        case 44: numPrompt("FINETUNE (-8..7)", smp.finetune, [this](int v) { m_tracker.getSelectedSample().finetune = (int8_t)std::max(-8, std::min(7, v)); }); break;
        case 45: numPrompt("LENGTH (BYTES)", (int)smp.length, [this](int v) {
            PT4Sample& s = m_tracker.getSelectedSample();
            v = std::max(0, std::min(131070, v)) & ~1;
            s.pcmData.resize((size_t)v, 0); s.length = (uint32_t)v;
            if (s.loopLength > 2 && s.loopStart + s.loopLength > s.length) { s.loopStart = 0; s.loopLength = 2; }
        }); break;
        case 46: numPrompt("REPEAT START (BYTES)", (int)smp.loopStart, [this](int v) {
            PT4Sample& s = m_tracker.getSelectedSample();
            v = std::max(0, v) & ~1; if ((uint32_t)v >= s.length) v = 0;
            s.loopStart = (uint32_t)v;
            if (s.loopStart + s.loopLength > s.length) s.loopLength = std::max<uint32_t>(2, s.length - s.loopStart);
        }); break;
        case 47: numPrompt("REPEAT LENGTH (BYTES)", (int)smp.loopLength, [this](int v) {
            PT4Sample& s = m_tracker.getSelectedSample();
            v = std::max(2, v) & ~1;
            if (s.loopStart + (uint32_t)v > s.length) v = (int)std::max<uint32_t>(2, s.length - s.loopStart);
            s.loopLength = (uint32_t)v;
        }); break;
        case 48: loadSampleFileDialog(); break;
        case 49: // KILL SAMPLE (asks first)
            openConfirm("KILL SAMPLE " + std::to_string(m_tracker.getSelectedSampleIndex()) + " ?", [this](bool yes) {
                if (!yes) return;
                m_audio.stopPreview();
                m_tracker.sampleClear(m_tracker.getSelectedSampleIndex());
                setStatusMessage("SAMPLE KILLED");
            });
            break;
        case 50: m_screenMode = (m_screenMode == SCREEN_SAMPLER) ? SCREEN_TRACKER : SCREEN_SAMPLER; break;
        case 68: // REPAIR
            openConfirm("REPAIR MODULE ?", [this](bool yes) { if (yes) repairSong(); });
            break;
        case 69: m_screenMode = (m_screenMode == SCREEN_INFO) ? SCREEN_TRACKER : SCREEN_INFO; break;
        case 70: printSong(); break;
        case 72: m_screenMode = (m_screenMode == SCREEN_ABOUT) ? SCREEN_TRACKER : SCREEN_ABOUT; break;
        case 74:
        case 75: {
            m_tracker.cycleNumChannels();
            char msg[64];
            std::snprintf(msg, sizeof(msg), "TRACKS: %d CHANNELS", m_tracker.getNumChannels());
            setStatusMessage(msg);
            break; }
        case 76: openFileDialog(GetActiveWindow()); break;
        case 77: // F: LED filter
            m_setupFilter = !m_setupFilter;
            setStatusMessage(m_setupFilter ? "LED FILTER: ON" : "LED FILTER: OFF");
            break;
        case 79: m_screenMode = (m_screenMode == SCREEN_HELP) ? SCREEN_TRACKER : SCREEN_HELP; break;
        default: break;
    }
}

static void getSampleRange(const PT4Sample& smp, int selStart, int selEnd, size_t& start, size_t& end) {
    if (smp.pcmData.empty()) {
        start = 0;
        end = 0;
        return;
    }
    if (selEnd > selStart && selStart < (int)smp.pcmData.size()) {
        start = (size_t)std::max(0, selStart);
        end = (size_t)std::min((int)smp.pcmData.size(), selEnd);
    } else {
        start = 0;
        end = smp.pcmData.size();
    }
}

// Sample Editor Functions
void PT4UI::samplerMaximize() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    m_samplerUndoSample = smp; m_samplerHasUndo = true;

    size_t start, end;
    getSampleRange(smp, m_samplerSelStart, m_samplerSelEnd, start, end);
    if (end <= start) return;

    int8_t maxVal = 0;
    for (size_t i = start; i < end; ++i) {
        int8_t a = (int8_t)std::abs((int)smp.pcmData[i]);
        if (a > maxVal) maxVal = a;
    }
    if (maxVal > 0) {
        float factor = 127.0f / (float)maxVal;
        for (size_t i = start; i < end; ++i) {
            int scaled = (int)(smp.pcmData[i] * factor);
            smp.pcmData[i] = (int8_t)std::clamp(scaled, -128, 127);
        }
        setStatusMessage("MAXIMIZED SAMPLE");
    }
}

void PT4UI::samplerNormalize() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    m_samplerUndoSample = smp; m_samplerHasUndo = true;

    size_t start, end;
    getSampleRange(smp, m_samplerSelStart, m_samplerSelEnd, start, end);
    if (end <= start) return;

    int64_t sum = 0;
    for (size_t i = start; i < end; ++i) sum += smp.pcmData[i];
    int8_t dc = (int8_t)(sum / (int64_t)(end - start));

    int8_t maxPeak = 0;
    for (size_t i = start; i < end; ++i) {
        int centered = (int)smp.pcmData[i] - (int)dc;
        int absVal = std::abs(centered);
        if (absVal > maxPeak) maxPeak = (int8_t)absVal;
    }
    if (maxPeak > 0) {
        float factor = 127.0f / (float)maxPeak;
        for (size_t i = start; i < end; ++i) {
            int scaled = (int)(((int)smp.pcmData[i] - (int)dc) * factor);
            smp.pcmData[i] = (int8_t)std::clamp(scaled, -128, 127);
        }
    }
    setStatusMessage("NORMALIZED SAMPLE");
}

void PT4UI::samplerNormalDC() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    m_samplerUndoSample = smp; m_samplerHasUndo = true;

    size_t start, end;
    getSampleRange(smp, m_samplerSelStart, m_samplerSelEnd, start, end);
    if (end <= start) return;

    int64_t sum = 0;
    for (size_t i = start; i < end; ++i) sum += smp.pcmData[i];
    int8_t dc = (int8_t)(sum / (int64_t)(end - start));
    for (size_t i = start; i < end; ++i) {
        int centered = (int)smp.pcmData[i] - (int)dc;
        smp.pcmData[i] = (int8_t)std::clamp(centered, -128, 127);
    }
    setStatusMessage("DC OFFSET REMOVED");
}

void PT4UI::samplerBoost() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    m_samplerUndoSample = smp; m_samplerHasUndo = true;

    size_t start, end;
    getSampleRange(smp, m_samplerSelStart, m_samplerSelEnd, start, end);
    for (size_t i = start; i < end; ++i) {
        int boosted = (int)(smp.pcmData[i] * 1.5f);
        smp.pcmData[i] = (int8_t)std::clamp(boosted, -128, 127);
    }
    setStatusMessage("SAMPLE BOOSTED");
}

void PT4UI::samplerInvert() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    m_samplerUndoSample = smp; m_samplerHasUndo = true;

    size_t start, end;
    getSampleRange(smp, m_samplerSelStart, m_samplerSelEnd, start, end);
    for (size_t i = start; i < end; ++i) {
        smp.pcmData[i] = (smp.pcmData[i] == -128) ? 127 : -smp.pcmData[i];
    }
    setStatusMessage("SAMPLE INVERTED");
}

void PT4UI::samplerBackwards() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    m_samplerUndoSample = smp; m_samplerHasUndo = true;

    size_t start, end;
    getSampleRange(smp, m_samplerSelStart, m_samplerSelEnd, start, end);
    if (end > start) {
        std::reverse(smp.pcmData.begin() + start, smp.pcmData.begin() + end);
        setStatusMessage("SAMPLE REVERSED");
    }
}

void PT4UI::samplerInterpolate() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    m_samplerUndoSample = smp; m_samplerHasUndo = true;

    size_t start, end;
    getSampleRange(smp, m_samplerSelStart, m_samplerSelEnd, start, end);
    if (end - start < 3) return;

    std::vector<int8_t> tmp(smp.pcmData.begin() + start, smp.pcmData.begin() + end);
    for (size_t i = 1; i < tmp.size() - 1; ++i) {
        int smoothed = ((int)tmp[i - 1] + 2 * (int)tmp[i] + (int)tmp[i + 1]) / 4;
        smp.pcmData[start + i] = (int8_t)std::clamp(smoothed, -128, 127);
    }
    setStatusMessage("SAMPLE INTERPOLATED");
}

void PT4UI::samplerToggleLoop() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.hasLoop()) {
        smp.loopLength = 2;
        setStatusMessage("SAMPLE LOOP: OFF");
    } else {
        smp.loopStart = (m_samplerSelStart > 0 && m_samplerSelStart < (int)smp.length) ? (uint32_t)m_samplerSelStart : 0;
        uint32_t lEnd = (m_samplerSelEnd > m_samplerSelStart && m_samplerSelEnd <= (int)smp.length) ? (uint32_t)m_samplerSelEnd : smp.length;
        smp.loopLength = (lEnd > smp.loopStart) ? (lEnd - smp.loopStart) : 2;
        if (smp.loopLength < 2) smp.loopLength = 2;
        setStatusMessage("SAMPLE LOOP: ON");
    }
}

void PT4UI::samplerSetLoopStart() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    m_samplerUndoSample = smp; m_samplerHasUndo = true;
    smp.loopStart = std::min((uint32_t)m_samplerSelStart, smp.length);
    if (smp.loopStart + smp.loopLength > smp.length) {
        smp.loopLength = std::max((uint32_t)2, smp.length - smp.loopStart);
    }
    setStatusMessage("LOOP START SET");
}

void PT4UI::samplerSetLoopEnd() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    m_samplerUndoSample = smp; m_samplerHasUndo = true;
    uint32_t loopEnd = std::min((uint32_t)m_samplerSelEnd, smp.length);
    if (loopEnd > smp.loopStart) {
        smp.loopLength = loopEnd - smp.loopStart;
    } else {
        smp.loopLength = 2;
    }
    setStatusMessage("LOOP END SET");
}

void PT4UI::samplerShowRange() {
    if (m_samplerSelEnd > m_samplerSelStart) {
        m_samplerDispOffset = m_samplerSelStart;
        m_samplerDispLength = m_samplerSelEnd - m_samplerSelStart;
        setStatusMessage("SHOWING RANGE");
    }
}

void PT4UI::samplerZoomOut() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (m_samplerDispLength <= 0) m_samplerDispLength = (int)smp.length;
    int center = m_samplerDispOffset + m_samplerDispLength / 2;
    m_samplerDispLength = std::min((int)smp.length, m_samplerDispLength * 2);
    m_samplerDispOffset = std::max(0, std::min((int)smp.length - m_samplerDispLength, center - m_samplerDispLength / 2));
    setStatusMessage("ZOOMED OUT");
}

void PT4UI::samplerShowAll() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    m_samplerDispOffset = 0;
    m_samplerDispLength = (int)smp.length;
    setStatusMessage("SHOWING ALL");
}

void PT4UI::samplerRangeAll() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    m_samplerSelStart = 0;
    m_samplerSelEnd = (int)smp.length;
    setStatusMessage("RANGED ALL");
}

void PT4UI::samplerSeekZero() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    int len = (int)smp.pcmData.size();

    auto findZero = [&](int pos) {
        int best = pos;
        int minDiff = 255;
        for (int d = -64; d <= 64; ++d) {
            int p = pos + d;
            if (p >= 0 && p < len) {
                int diff = std::abs((int)smp.pcmData[p]);
                if (diff < minDiff) {
                    minDiff = diff;
                    best = p;
                    if (diff == 0) break;
                }
                if (p + 1 < len) {
                    if ((smp.pcmData[p] <= 0 && smp.pcmData[p + 1] >= 0) ||
                        (smp.pcmData[p] >= 0 && smp.pcmData[p + 1] <= 0)) {
                        best = p;
                        break;
                    }
                }
            }
        }
        return best;
    };

    if (m_samplerSelEnd > m_samplerSelStart) {
        m_samplerSelStart = findZero(m_samplerSelStart);
        m_samplerSelEnd = findZero(m_samplerSelEnd);
    } else {
        m_samplerCursorPos = findZero(m_samplerCursorPos);
    }
    setStatusMessage("ZERO CROSSING FOUND");
}

void PT4UI::samplerSwapBuf() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (m_samplerHasUndo) {
        std::swap(smp, m_samplerUndoSample);
        setStatusMessage("BUFFERS SWAPPED");
    } else {
        m_samplerUndoSample = smp;
        m_samplerHasUndo = true;
        setStatusMessage("SAVED TO SWAPBUF");
    }
}

void PT4UI::samplerNextSample() {
    int next = (m_tracker.getSelectedSampleIndex() % 31) + 1;
    m_tracker.selectSample(next);
    const PT4Sample& smp = m_tracker.getSelectedSample();
    m_samplerSelStart = 0;
    m_samplerSelEnd = (int)smp.length;
    m_samplerDispOffset = 0;
    m_samplerDispLength = (int)smp.length;
    setStatusMessage("NEXT SAMPLE");
}

void PT4UI::samplerPlayRange() {
    const PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    size_t start, end;
    getSampleRange(smp, m_samplerSelStart, m_samplerSelEnd, start, end);
    if (end > start) {
        m_audio.previewSample(smp.pcmData.data() + start, end - start, 0, 0, 8287.0f, smp.volume > 0 ? smp.volume : 64);
        setStatusMessage("PLAYING RANGE");
    }
}

void PT4UI::samplerPlayFull() {
    const PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    m_audio.previewSample(smp.pcmData.data(), smp.length, smp.loopStart, smp.loopLength, 8287.0f, smp.volume > 0 ? smp.volume : 64);
    setStatusMessage("PLAYING WAVEFORM");
}

void PT4UI::samplerPlayDisplay() {
    const PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    size_t smpLen = smp.pcmData.size();
    size_t dStart = std::min((size_t)m_samplerDispOffset, smpLen);
    size_t dLen = (m_samplerDispLength > 0) ? std::min((size_t)m_samplerDispLength, smpLen - dStart) : (smpLen - dStart);
    if (dLen > 0) {
        m_audio.previewSample(smp.pcmData.data() + dStart, dLen, 0, 0, 8287.0f, smp.volume > 0 ? smp.volume : 64);
        setStatusMessage("PLAYING DISPLAY");
    }
}

void PT4UI::samplerAuditionNote(int dir) {
    if (dir != 0) {
        m_samplerAuditionNote = std::clamp(m_samplerAuditionNote + dir, 0, 35);
    }
    const PT4Sample& smp = m_tracker.getSelectedSample();
    if (!smp.pcmData.empty()) {
        float freq = 8287.0f * std::pow(2.0f, (float)(m_samplerAuditionNote - 24) / 12.0f);
        m_audio.previewSample(smp.pcmData.data(), smp.length, smp.loopStart, smp.loopLength, freq, smp.volume > 0 ? smp.volume : 64);
    }
    setStatusMessage("AUDITION NOTE");
}

void PT4UI::samplerCut() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    m_samplerUndoSample = smp; m_samplerHasUndo = true;

    size_t start, end;
    getSampleRange(smp, m_samplerSelStart, m_samplerSelEnd, start, end);
    if (end > start) {
        if (m_setup->cutToBuff) m_sampleClipboard.assign(smp.pcmData.begin() + start, smp.pcmData.begin() + end);
        smp.pcmData.erase(smp.pcmData.begin() + start, smp.pcmData.begin() + end);
        smp.length = (uint32_t)smp.pcmData.size();
        if (smp.loopStart >= (uint32_t)start) {
            smp.loopStart = (smp.loopStart > (uint32_t)end) ? (smp.loopStart - (uint32_t)(end - start)) : (uint32_t)start;
        }
        if (smp.loopStart + smp.loopLength > smp.length) {
            smp.loopLength = std::max((uint32_t)2, smp.length - smp.loopStart);
        }
        m_samplerSelStart = (int)start;
        m_samplerSelEnd = (int)start;
        setStatusMessage("RANGE CUT");
    }
}

void PT4UI::samplerCopy() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    size_t start, end;
    getSampleRange(smp, m_samplerSelStart, m_samplerSelEnd, start, end);
    if (end > start) {
        m_sampleClipboard.assign(smp.pcmData.begin() + start, smp.pcmData.begin() + end);
        setStatusMessage("RANGE COPIED");
    }
}

void PT4UI::samplerPaste() {
    if (m_sampleClipboard.empty()) return;
    PT4Sample& smp = m_tracker.getSelectedSample();
    m_samplerUndoSample = smp; m_samplerHasUndo = true;

    size_t insertPos = std::min((size_t)m_samplerSelStart, smp.pcmData.size());
    smp.pcmData.insert(smp.pcmData.begin() + insertPos, m_sampleClipboard.begin(), m_sampleClipboard.end());
    smp.length = (uint32_t)smp.pcmData.size();
    m_samplerSelEnd = (int)(insertPos + m_sampleClipboard.size());
    setStatusMessage("RANGE PASTED");
}

void PT4UI::samplerUpsample() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    m_samplerUndoSample = smp; m_samplerHasUndo = true;

    size_t start, end;
    getSampleRange(smp, m_samplerSelStart, m_samplerSelEnd, start, end);
    if (end <= start) return;

    std::vector<int8_t> up;
    up.reserve((end - start) * 2);
    for (size_t i = start; i < end; ++i) {
        up.push_back(smp.pcmData[i]);
        int next = (i + 1 < end) ? smp.pcmData[i + 1] : smp.pcmData[i];
        up.push_back((int8_t)(((int)smp.pcmData[i] + next) / 2));
    }
    smp.pcmData.erase(smp.pcmData.begin() + start, smp.pcmData.begin() + end);
    smp.pcmData.insert(smp.pcmData.begin() + start, up.begin(), up.end());
    smp.length = (uint32_t)smp.pcmData.size();
    m_samplerSelEnd = (int)(start + up.size());
    setStatusMessage("UPSAMPLED 2X");
}

void PT4UI::samplerDownsample() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.size() < 2) return;
    m_samplerUndoSample = smp; m_samplerHasUndo = true;

    size_t start, end;
    getSampleRange(smp, m_samplerSelStart, m_samplerSelEnd, start, end);
    if (end - start < 2) return;

    std::vector<int8_t> down;
    down.reserve((end - start) / 2);
    for (size_t i = start; i + 1 < end; i += 2) {
        down.push_back((int8_t)(((int)smp.pcmData[i] + (int)smp.pcmData[i + 1]) / 2));
    }
    smp.pcmData.erase(smp.pcmData.begin() + start, smp.pcmData.begin() + end);
    smp.pcmData.insert(smp.pcmData.begin() + start, down.begin(), down.end());
    smp.length = (uint32_t)smp.pcmData.size();
    m_samplerSelEnd = (int)(start + down.size());
    setStatusMessage("DOWNSAMPLED 2X");
}

void PT4UI::samplerChangeVolume() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    if (smp.pcmData.empty()) return;
    m_samplerUndoSample = smp; m_samplerHasUndo = true;

    size_t start, end;
    getSampleRange(smp, m_samplerSelStart, m_samplerSelEnd, start, end);
    for (size_t i = start; i < end; ++i) {
        smp.pcmData[i] = (int8_t)(((int)smp.pcmData[i] * 3) / 4);
    }
    setStatusMessage("VOLUME SCALED");
}

void PT4UI::samplerTuneTone() {
    PT4Sample& smp = m_tracker.getSelectedSample();
    m_samplerUndoSample = smp; m_samplerHasUndo = true;

    smp.pcmData.resize(1024);
    smp.length = 1024;
    // setup TUNENOTE / TUNE VOL: pitch of the tone and the sample volume
    double tuneHz = 440.0 * std::pow(2.0, (m_setup->tuneNote - 24) / 12.0);
    for (size_t i = 0; i < 1024; ++i) {
        double phase = 2.0 * 3.14159265358979323846 * tuneHz * (double)i / 8287.0;
        smp.pcmData[i] = (int8_t)(120.0 * std::sin(phase));
    }
    smp.volume = (uint8_t)m_setup->tuneVol;
    smp.loopStart = 0;
    smp.loopLength = 1024;
    m_samplerSelStart = 0;
    m_samplerSelEnd = 1024;
    m_samplerDispOffset = 0;
    m_samplerDispLength = 1024;
    setStatusMessage("TUNETONE GENERATED");
}

// colors: sliders, rainbow, swatches (also used while dragging)
void PT4UI::setupPaletteAt(int id, int x, int y) {
    auto store = [&](uint32_t c) {
        m_gfx.setPaletteColor(m_setupSelectedColor, c);
        if (m_setupThemePreset >= 0 && m_setupThemePreset < 6) m_themeSlots[m_setupThemePreset][m_setupSelectedColor] = c;
    };
    if (id >= 0x49 && id <= 0x4b) {
        for (int i = 0; i < 4; ++i) m_themeUndo[i] = m_gfx.getPaletteColor(i);
        int val = std::clamp(((x - 22) * 255) / 49, 0, 255);
        uint32_t col = m_gfx.getPaletteColor(m_setupSelectedColor);
        int r = (col >> 16) & 0xFF, g = (col >> 8) & 0xFF, b = col & 0xFF;
        if (id == 0x49) { r = val; m_setupDraggingSlider = 0; }
        else if (id == 0x4a) { g = val; m_setupDraggingSlider = 1; }
        else { b = val; m_setupDraggingSlider = 2; }
        store(0xFF000000U | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b);
    } else if (id == 0x48) {
        for (int i = 0; i < 4; ++i) m_themeUndo[i] = m_gfx.getPaletteColor(i);
        m_setupDraggingSlider = 3;
        float h6 = std::clamp((float)(y - 46) / 50.0f, 0.0f, 1.0f) * 6.0f;
        int sector = (int)h6;
        float f = h6 - sector;
        int cr = 0, cg = 0, cb = 0;
        switch (sector % 6) {
            case 0: cr = 255; cg = (int)(f * 255); cb = 0; break;
            case 1: cr = (int)((1.0f - f) * 255); cg = 255; cb = 0; break;
            case 2: cr = 0; cg = 255; cb = (int)(f * 255); break;
            case 3: cr = 0; cg = (int)((1.0f - f) * 255); cb = 255; break;
            case 4: cr = (int)(f * 255); cg = 0; cb = 255; break;
            case 5: cr = 255; cg = 0; cb = (int)((1.0f - f) * 255); break;
        }
        store(0xFF000000U | ((uint32_t)cr << 16) | ((uint32_t)cg << 8) | (uint32_t)cb);
    } else if (id == 0x47) {
        int col = (x >= 93) ? 2 : 0;
        int row = (y >= 60) ? 1 : 0;
        int target = col + row;
        if (m_palOp) {
            for (int i = 0; i < 4; ++i) m_themeUndo[i] = m_gfx.getPaletteColor(i);
            int src = m_setupSelectedColor;
            uint32_t a = m_gfx.getPaletteColor(src), b = m_gfx.getPaletteColor(target);
            auto put = [&](int idx, uint32_t c) {
                m_gfx.setPaletteColor(idx, c);
                if (m_setupThemePreset >= 0 && m_setupThemePreset < 6) m_themeSlots[m_setupThemePreset][idx] = c;
            };
            if (m_palOp == 1) put(target, a);
            else if (m_palOp == 2) { put(target, a); put(src, b); }
            else { // SPREAD: gradient between the two colors over the colors between them
                int lo = std::min(src, target), hi = std::max(src, target);
                uint32_t c0 = m_gfx.getPaletteColor(lo), c1 = m_gfx.getPaletteColor(hi);
                for (int i = lo + 1; i < hi; ++i) {
                    int t = i - lo, n = hi - lo;
                    auto mix = [&](int sh) { int v0 = (c0 >> sh) & 0xFF, v1 = (c1 >> sh) & 0xFF; return (uint32_t)(v0 + (v1 - v0) * t / n); };
                    put(i, 0xFF000000U | (mix(16) << 16) | (mix(8) << 8) | mix(0));
                }
            }
            m_palOp = 0;
            setStatusMessage("PALETTE EDITED");
        }
        m_setupSelectedColor = target;
    }
}

void PT4UI::handleSetupGadget(int id, int x, int y, bool right) {
    // gadgets of both pages
    if (id == 0x01 || id == 0x63) { leaveSetup(); return; }
    if (id == 0xa0) { m_setupPage = 0; return; }
    if (id == 0xa1) { m_setupPage = 1; return; }
    if (m_setupPage == 1) {
        if (!m_setup->click(1, id, right, x, y)) { /* label only */ }
        return;
    }
    auto presetOf = [](int gid) { switch (gid) { case 0x13: return 0; case 0x16: return 1; case 0x14: return 2; case 0x17: return 3; case 0x15: return 4; default: return 5; } };
    switch (id) {
        case 0x02:
            openConfirm("LOAD CONFIG?", [this](bool ok) { if (ok) { loadConfig(); setStatusMessage("CONFIG LOADED"); } });
            return;
        case 0x03:
            openConfirm("SAVE CONFIG?", [this](bool ok) {
                if (!ok) return;
                saveConfig();
                char msg[40]; std::snprintf(msg, sizeof(msg), "SAVED CONFIG (DEF%d)", std::max(1, m_setupThemePreset + 1));
                setStatusMessage(msg);
            });
            return;
        case 0x05:
            openConfirm("RESET ALL SETTINGS?", [this](bool ok) {
                if (!ok) return;
                for (int p = 0; p < 6; ++p) {
                    m_gfx.setThemePreset(p);
                    for (int c = 0; c < 4; ++c) m_themeSlots[p][c] = m_gfx.getPaletteColor(c);
                    m_themeSlots[p][4] = m_gfx.getPatternBg();
                }
                m_setupThemePreset = 0;
                m_gfx.setThemePreset(0);
                m_audio.setMasterVolume(64);
                m_setupStereo = 100;
                m_setupFilter = false;
                m_setup->reset();
                applyAudioOptions();
                setStatusMessage("ALL SETTINGS RESET");
            });
            return;
        case 0x07: changeTiming(0, 1); return;
        case 0x08: changeTiming(0, -1); return;
        case 0x0a: changeTiming(1, 0); return;
        case 0x0b: changeTiming(-1, 0); return;
        case 0x0c:
            m_setupTimingVBL = !m_setupTimingVBL;
            m_audio.setVblTiming(m_setupTimingVBL);
            setStatusMessage(m_setupTimingVBL ? "TIMING: VBL" : "TIMING: CIA");
            return;
        case 0x13: case 0x14: case 0x15: case 0x16: case 0x17: case 0x18: {
            int preset = presetOf(id);
            for (int i = 0; i < 4; ++i) m_themeUndo[i] = m_gfx.getPaletteColor(i);
            m_setupThemePreset = preset;
            for (int i = 0; i < 4; ++i) m_gfx.setPaletteColor(i, m_themeSlots[preset][i]);
            m_gfx.setPatternBg(m_themeSlots[preset][4]);
            char msg[32]; std::snprintf(msg, sizeof(msg), "THEME DEF%d ACTIVE", preset + 1);
            setStatusMessage(msg);
            return;
        }
        case 0x40: m_palOp = (m_palOp == 1) ? 0 : 1; if (m_palOp) setStatusMessage("COPY: CLICK TARGET COLOR"); return;
        case 0x41: m_palOp = (m_palOp == 3) ? 0 : 3; if (m_palOp) setStatusMessage("SPREAD: CLICK END COLOR"); return;
        case 0x42: m_palOp = (m_palOp == 2) ? 0 : 2; if (m_palOp) setStatusMessage("SWAP: CLICK TARGET COLOR"); return;
        case 0x43:
            m_palOp = 0;
            for (int i = 0; i < 4; ++i) m_gfx.setPaletteColor(i, m_themeUndo[i]);
            setStatusMessage("PALETTE CANCELED");
            return;
        case 0x44:
            m_palOp = 0; m_setupThemePreset = 0; m_gfx.setThemePreset(0);
            setStatusMessage("DEFAULT THEME");
            return;
        case 0x45: case 0x46: { // rotate the four colors
            uint32_t c[4];
            for (int i = 0; i < 4; ++i) c[i] = m_gfx.getPaletteColor(i);
            for (int i = 0; i < 4; ++i) m_gfx.setPaletteColor(i, c[(i + (id == 0x45 ? 1 : 3)) % 4]);
            return;
        }
        case 0x47: case 0x48: case 0x49: case 0x4a: case 0x4b: setupPaletteAt(id, x, y); return;
        case 0x4c: setStatusMessage("SCREEN POSITION IS FIXED ON PC"); return;
        case 0x69:
            m_setupFilter = !m_setupFilter;
            setStatusMessage(m_setupFilter ? "LED FILTER: ON" : "LED FILTER: OFF");
            return;
        case 0x87:
            if (right) { if (m_tracker.getNumChannels() > 1) m_tracker.setNumChannels(m_tracker.getNumChannels() - 1); }
            else m_tracker.cycleNumChannels();
            return;
        case 0xb8: if (m_tracker.getNumChannels() < 32) m_tracker.setNumChannels(m_tracker.getNumChannels() + 1); return;
        case 0xb9: if (m_tracker.getNumChannels() > 1) m_tracker.setNumChannels(m_tracker.getNumChannels() - 1); return;
        case 0xa6: case 0xa7: {
            int pct = (m_audio.getMasterVolume() * 100 + 32) / 64;
            pct = std::clamp(pct + (id == 0xa6 ? 10 : -10), 0, 100);
            m_audio.setMasterVolume((pct * 64 + 50) / 100);
            return;
        }
        case 0xa8: case 0xa9:
            m_setupStereo = std::clamp(m_setupStereo + (id == 0xa8 ? 25 : -25), 0, 100);
            applyAudioOptions();
            return;
        case 0x88:
            openConfirm("REPAIR SONG?", [this](bool ok) { if (ok) repairSong(); });
            return;
        default:
            m_setup->click(0, id, right, x, y);
            return;
    }
}

void PT4UI::onMouseDown(int x, int y, bool rightButton) {
    if (m_vstScanModal) { vstScanMouse(x, y); return; }
    if (m_modal.type) { modalMouse(x, y); return; }
    if (m_miniPlayerMode) { handleMiniPlayerClick(x, y, rightButton); return; }
    if (m_panel.active && !rightButton && procPanelMouse(x, y)) return;
    if (m_infoModal) { m_infoModal = false; return; }
    // 0. Quit Confirmation Dialog Modal (YES / NO)
    // 0. Modal Dialogs (Paths Setup / Quit Confirmation)
    if (m_pathsDialogActive) {
        int boxW = 480, boxH = 216;
        int bx = (PT4_SCREEN_WIDTH - boxW) / 2;
        int by = (PT4_SCREEN_HEIGHT - boxH) / 2;
        if (y >= by + 22 && y <= by + 34) {
            if (x >= bx + 116 && x <= bx + 388) { m_pathsEditField = 0; return; }
            if (x >= bx + 394 && x <= bx + 466) {
                m_pathsEditField = 0;
                std::string picked = browseFolderDialog(GetActiveWindow(), "Select Default Modules Folder");
                if (!picked.empty()) m_defaultModPath = picked;
                return;
            }
        }
        if (y >= by + 44 && y <= by + 56) {
            if (x >= bx + 116 && x <= bx + 388) { m_pathsEditField = 1; return; }
            if (x >= bx + 394 && x <= bx + 466) {
                m_pathsEditField = 1;
                std::string picked = browseFolderDialog(GetActiveWindow(), "Select Default Samples Folder");
                if (!picked.empty()) m_defaultSmpPath = picked;
                return;
            }
        }
        if (y >= by + 66 && y <= by + 78) {
            if (x >= bx + 116 && x <= bx + 388) { m_pathsEditField = 2; return; }
            if (x >= bx + 394 && x <= bx + 466) {
                m_pathsEditField = 2;
                std::string picked = browseFolderDialog(GetActiveWindow(), "Select VST Plugins Folder");
                if (!picked.empty()) m_vstFolder = picked;
                return;
            }
        }
        if (y >= by + 88 && y <= by + 100) {
            if (x >= bx + 116 && x <= bx + 388) { m_pathsEditField = 3; return; }
            if (x >= bx + 394 && x <= bx + 466) {
                m_pathsEditField = 3;
                std::string picked = browseFolderDialog(GetActiveWindow(), "Select SoundFont (SF2) Folder");
                if (!picked.empty()) m_sf2Folder = picked;
                return;
            }
        }
        if (y >= by + 110 && y <= by + 122) {
            if (x >= bx + 116 && x <= bx + 388) { m_pathsEditField = 4; return; }
            if (x >= bx + 394 && x <= bx + 466) {
                m_pathsEditField = 4;
                openGeneralSf2Picker();
                return;
            }
        }
        if (y >= by + 132 && y <= by + 144) {
            if (x >= bx + 116 && x <= bx + 388) { m_pathsEditField = 5; return; }
            if (x >= bx + 394 && x <= bx + 466) {
                m_pathsEditField = 5;
                std::string f = browseFolderDialog(nullptr, "Select Radio Download Folder");
                if (!f.empty()) m_radioDir = f;
                return;
            }
        }
        if (y >= by + 154 && y <= by + 166) {
            if (x >= bx + 116 && x <= bx + 388) { m_pathsEditField = 6; return; }
            if (x >= bx + 394 && x <= bx + 466) {
                m_pathsEditField = 6;
                std::string f = browseFolderDialog(nullptr, "Select Track / Pattern Folder");
                if (!f.empty()) m_trkPatDir = f;
                return;
            }
        }
        if (y >= by + 184 && y <= by + 198) {
            if (x >= bx + 120 && x <= bx + 220) {
                saveDefaultPaths();
                PT4Vst::get().setFolder(m_vstFolder);
                if (fs::exists(m_defaultModPath) && fs::is_directory(m_defaultModPath)) {
                    m_currentDir = m_defaultModPath;
                    refreshDiskOpFiles();
                }
                m_pathsDialogActive = false;
                m_pathsEditField = -1;
                setStatusMessage("DEFAULT PATHS SAVED");
                startVstScan(); // VST2 (64 + 32-bit) and VST3, shown in the scan window
                return;
            }
            if (x >= bx + 260 && x <= bx + 360) {
                m_pathsDialogActive = false;
                m_pathsEditField = -1;
                return;
            }
        }
        return;
    }

    if (m_quitConfirmActive) {
        int boxW = 320;
        int boxH = 66;
        int bx = (PT4_SCREEN_WIDTH - boxW) / 2;
        int by = (PT4_SCREEN_HEIGHT - boxH) / 2;
        if (y >= by + 36 && y <= by + 50) {
            if (x >= bx + 56 && x <= bx + 136) {
                requestQuit();
                return;
            }
            if (x >= bx + 184 && x <= bx + 264) {
                m_quitConfirmActive = false;
                return;
            }
        }
        return;
    }

    // 1. Top-Right Fullscreen / Windowed toggle square button (x >= 1264, y <= 11)
    if (x >= 1264 && y <= 11) {
        PostMessageA(GetActiveWindow(), WM_APP + 1, 0, 0);
        return;
    }
    // Player Mode toggle button to the left of Fullscreen square (x = 1206..1263, y <= 11)
    if (x >= 1206 && x < 1264 && y <= 11) {
        m_miniPlayerMode = true;
        syncMiniWindow(true);
        setStatusMessage("MINI PLAYER MODE");
        return;
    }

    // 2. Right-half Visualizer (x >= 640, y < 138) -> cycle 5 Visualizer Modes
    if (x >= 640 && y < 138) {
        int nextMode = ((int)m_visMode + 1) % 5;
        m_visMode = (PT4VisualizerMode)nextMode;
        const char* modeMsgs[5] = {
            "ANALYZER ACTIVE",
            "CHANNEL SCOPES ACTIVE",
            "CHANNEL LINE SCOPES ACTIVE",
            "LINE SPECTRUM ACTIVE",
            "STEREO LINE ACTIVE"
        };
        setStatusMessage(modeMsgs[nextMode]);
        return;
    }

    // 2. STATUS bar Speed & Tempo Up/Down buttons (y = 121..137, x = 0..639)
    if (y >= 121 && y <= 137 && x < 640) {
        if (x >= 338 && x <= 348) { changeTiming(1, 0); return; }
        if (x >= 349 && x <= 359) { changeTiming(-1, 0); return; }
        if (x >= 388 && x <= 398) { changeTiming(0, 1); return; }
        if (x >= 399 && x <= 409) { changeTiming(0, -1); return; }
        // keyboard octave indicator ("1NO"): left click up, right click down (mouse wheel too)
        if (x >= 418 && x <= 466) {
            shiftKeyboardOctave(rightButton ? -1 : 1);
            return;
        }
        return;
    }

    // 3. Top-left 640x121 Overlays (SETUP, DISK OP, PLST, INFO, HELP) when active!
    if (y < 121 && x < 640) {
        if (m_screenMode == SCREEN_SETUP) {
            bool rep = false;
            int id = m_setup->hit(m_setupPage, x, y, rep);
            if (id) {
                handleSetupGadget(id, x, y, rightButton);
                m_setupHeld = rep ? id : 0;
                m_setupHeldTicks = 0; m_setupHeldX = x; m_setupHeldY = y; m_setupHeldRight = rightButton;
            } else if (m_setupPage == 0 && x <= 31 && y >= 99) {
                if (y <= 109) { // UNDO
                    for (int i = 0; i < 4; ++i) m_gfx.setPaletteColor(i, m_themeUndo[i]);
                    setStatusMessage("PALETTE UNDONE");
                } else { // FLIP
                    uint32_t c1 = m_gfx.getPaletteColor(1), c2 = m_gfx.getPaletteColor(2);
                    m_gfx.setPaletteColor(1, c2); m_gfx.setPaletteColor(2, c1);
                }
            }
            return;
        }

        if (m_screenMode == SCREEN_DISKOP) {
            if (x < 320) {
                for (int i = 0; i < kDiskBtnsN; ++i) {
                    const PT4DiskBtn& g = kDiskBtns[i];
                    if (x >= g.x1 && x <= g.x2 && y >= g.y1 && y <= g.y2) {
                        handleDiskGadget(g.id, x, y, rightButton);
                        m_diskHeld = 0;
                        break;
                    }
                }
                return;
            }
            for (int i = 0; i < pt4_disk_gads_n; ++i) { // list, scroll arrows / bar (right half of the original table)
                const PT4DiskGad& g = pt4_disk_gads[i];
                if (g.x1 < 320) continue;
                if (x >= g.x1 && x <= g.x2 && y >= g.y1 && y <= g.y2) {
                    handleDiskGadget(g.id, x, y, rightButton);
                    m_diskHeld = g.rep ? g.id : 0;
                    m_diskHeldTicks = 0;
                    break;
                }
            }
            return;
        }

        if (m_screenMode == SCREEN_PLST) {
            for (const PT4PlstGad& g : pt4_plst_gads) {
                if (x >= g.x1 && x <= g.x2 && y >= g.y1 && y <= g.y2) {
                    handlePlstGadget(g.id, x, y, rightButton);
                    m_plstHeld = g.rep ? g.id : 0;
                    m_plstHeldTicks = 0;
                    break;
                }
            }
            return;
        }

        if (m_screenMode == SCREEN_INFO) { handleInfoClick(x, y, rightButton); return; }

        if (m_screenMode == SCREEN_PLAYLIST && x >= 0 && x < 320 && y < 121) {
            handlePlaylistClick(x, y, rightButton);
            return;
        }

        if (m_screenMode == SCREEN_HELP) {
            if (y <= 10) {
                if (x >= 424 && x < 480) {
                    m_helpPage = (m_helpPage + 2) % 3;
                    return;
                }
                if (x >= 480 && x < 536) {
                    m_helpPage = (m_helpPage + 1) % 3;
                    return;
                }
                if (x <= 84 || x >= 536) {
                    m_screenMode = SCREEN_TRACKER;
                    setStatusMessage("ALL RIGHT");
                    return;
                }
            }
            if (!rightButton) {
                m_helpPage = (m_helpPage + 1) % 3;
            } else {
                m_screenMode = SCREEN_TRACKER;
            }
            return;
        }
    }

    // 4. POSEDIT overlay clicks (x = 320..639, y = 0..121) when m_posEditActive
    if (m_posEditActive && x >= 320 && x < 640 && y < 121) {
        // EXIT button on PosEdit (bottom right x = 576..639, y = 110..120)
        if (x >= 570 && y >= 108) {
            m_posEditActive = false;
            return;
        }
        // INS / DEL / UP / DOWN in PosEdit
        if (y >= 22 && y <= 44 && x < 390) {
            if (y < 33) m_tracker.insertOrder();
            else m_tracker.deleteOrder();
            return;
        }
        return;
    }

    // 5. Middle Section Clicks (x = 320..639, y = 0..120)
    if (x >= 320 && x < 640 && y < 121) {
        // 5a. Credits Logo box (x = 320..519, y = 0..43) -> toggle ABOUT screen
        if (x >= 320 && x <= 519 && y >= 0 && y <= 43) {
            m_screenMode = (m_screenMode == SCREEN_ABOUT) ? SCREEN_TRACKER : SCREEN_ABOUT;
            return;
        }

        // 5b. HELP & EXIT buttons (x = 520..639, y = 0..10) + PLAYLIST & RADIO (y = 11..20)
        if (y >= 0 && y <= 10) {
            if (x >= 520 && x <= 571) {
                m_screenMode = (m_screenMode == SCREEN_HELP) ? SCREEN_TRACKER : SCREEN_HELP;
                setStatusMessage(m_screenMode == SCREEN_HELP ? "HELP SCREEN" : "ALL RIGHT");
                return;
            }
            if (x >= 572 && x <= 639) {
                m_quitConfirmActive = true;
                return;
            }
        }
        if (y >= 11 && y <= 20 && x >= 520 && x <= 639) {
            if (x <= 587) { // PLAYLIST
                if (!m_playlistLoaded) playlistLoad();
                if (rightButton) {
                    setPlaylistMode(!m_playlistMode);
                    playlistSave();
                    setStatusMessage(m_playlistMode ? "PLAYLIST ON" : "PLAYLIST OFF");
                } else {
                    m_screenMode = (m_screenMode == SCREEN_PLAYLIST) ? SCREEN_TRACKER : SCREEN_PLAYLIST;
                }
            } else { // RADIO toggle
                setRadioMode(!m_radioMode);
                setStatusMessage(m_radioMode ? "RADIO ON - PRESS PLAY" : "RADIO OFF");
            }
            return;
        }

        // 5c. Option Page Tab Buttons 1..7 (x = 320..347, y = 44..120, each 11px high!)
        if (x >= 320 && x <= 347 && y >= 44 && y <= 120) {
            int clickedPage = (y - 44) / 11 + 1;
            clickedPage = std::clamp(clickedPage, 1, 7);
            if (rightButton) {
                m_tracker.setOctave(clickedPage);
            } else {
                m_opt->setPage(clickedPage);
            }
            const char* pageNames[] = {
                "EDIT OPTIONS",
                "SAMPLE EDITOR OPTIONS",
                "CHORD EDITOR",
                "FILTER EDITOR",
                "COMMENT / SONG OPTIONS",
                "MOD2SAMPLE OPTIONS",
                "PATTERN EDITOR OPTIONS"
            };
            setStatusMessage(pageNames[clickedPage - 1]);
            return;
        }

        // 5d. Option pages (shared module, button geometry from the original tables)
        if (y >= 44 && y <= 120) {
            if (m_opt->mouseDown(x, y, rightButton)) {
                afterInput();
                return;
            }
        }
        return;
    }

    // 6. Left Panel Buttons (x = 0..319, y = 0..120)
    if (x < 320 && y < 121) {
        // Top-left Amiga close dot/gadget (x = 0..19, y = 0..10) -> Quit Confirmation (YES / NO)
        if (x <= 19 && y <= 10) {
            m_quitConfirmActive = true;
            return;
        }

        // Master volume slider strip (x = 307..319, y = 0..43): drag = volume, right click = 100%
        if (x >= 307 && y <= 43) {
            if (rightButton) { m_audio.setMasterVolume(64); setStatusMessage("MASTER VOLUME: 100%"); }
            else { m_volDrag = true; setMasterFromSliderY(y); }
            return;
        }

        // Channel count badge beside CLEAR/SETUP (x = 304..319, y = 44..65)
        if (x >= 304 && y >= 44 && y <= 65) {
            m_tracker.cycleNumChannels();
            char msg[64];
            std::snprintf(msg, sizeof(msg), "TRACKS: %d CHANNELS", m_tracker.getNumChannels());
            setStatusMessage(msg);
            return;
        }

        for (size_t i = 0; i < sizeof(pt4_buttons) / sizeof(pt4_buttons[0]); ++i) {
            const auto& btn = pt4_buttons[i];
            if (x >= btn.x1 && x <= btn.x2 && y >= btn.y1 && y <= btn.y2) {
                handleButtonClick(btn.id);
                int id = btn.id;
                bool rep = (id == 4 || id == 5 || (id >= 14 && id <= 19) || (id >= 30 && id <= 41));
                m_heldButton = rep ? id : 0;
                m_heldTicks = 0;
                return;
            }
        }
        return;
    }

    // 7. About Screen Click -> return to Pattern Editor
    if (m_screenMode == SCREEN_ABOUT && y >= 138) {
        m_screenMode = SCREEN_TRACKER;
        return;
    }

    // 8. Sampler Screen Interaction (y = 138..359)
    if (m_screenMode == SCREEN_SAMPLER && y >= 138) {
        PT4Sample& smp = m_tracker.getSelectedSample();
        size_t smpLen = smp.pcmData.size();

        int waveX = 6;
        int waveY = 141;
        int waveW = PT4_SCREEN_WIDTH - 12;
        int waveH = 165;
        int navY = 306;
        int navH = 10;
        int btnY = 316;

        size_t dispStart = std::min((size_t)m_samplerDispOffset, smpLen);
        size_t dispLen = (m_samplerDispLength > 0) ? std::min((size_t)m_samplerDispLength, smpLen - dispStart) : (smpLen - dispStart);
        if (dispLen == 0) dispLen = 1;

        // 8a. Waveform Selection & Loop Marker Dragging (y = 141..305)
        if (y >= waveY && y < waveY + waveH && x >= waveX && x < waveX + waveW) {
            int curSample = (int)dispStart + (int)((int64_t)(x - waveX) * (int)dispLen / (waveW - 2));
            curSample = std::clamp(curSample, 0, (int)smpLen);
            m_samplerCursorPos = curSample;

            if (smp.hasLoop() && smpLen > 0) {
                int lsSample = (int)smp.loopStart;
                int leSample = (int)(smp.loopStart + smp.loopLength);
                int lsX = waveX + (int)((int64_t)(lsSample - (int)dispStart) * (waveW - 2) / (int)dispLen);
                int leX = waveX + (int)((int64_t)(leSample - (int)dispStart) * (waveW - 2) / (int)dispLen);

                if (std::abs(x - lsX) <= 8) {
                    m_samplerDraggingLoopStart = true;
                    m_samplerDraggingLoopEnd = false;
                    m_samplerSelecting = false;
                    return;
                }
                if (std::abs(x - leX) <= 8) {
                    m_samplerDraggingLoopEnd = true;
                    m_samplerDraggingLoopStart = false;
                    m_samplerSelecting = false;
                    return;
                }
            }

            if (rightButton) {
                if (curSample >= m_samplerSelStart) m_samplerSelEnd = curSample;
                else m_samplerSelStart = curSample;
            } else {
                m_samplerSelecting = true;
                m_samplerDraggingLoopStart = false;
                m_samplerDraggingLoopEnd = false;
                m_samplerSelStart = curSample;
                m_samplerSelEnd = curSample;
            }
            return;
        }

        // 8b. Range Navigation Bar (y = 306..315)
        if (y >= navY && y < navY + navH && smpLen > 0) {
            int targetOffset = (int)((int64_t)(x - waveX) * (int)smpLen / waveW) - (int)dispLen / 2;
            targetOffset = std::clamp(targetOffset, 0, std::max(0, (int)smpLen - (int)dispLen));
            m_samplerDispOffset = targetOffset;
            return;
        }

        // 8c. Genuine Sampler Button Bank (y = 316..359, 4 rows of 11px each, x scaled 2x from 640 to 1280)
        if (y >= btnY && y < 360) {
            int sx = x / 2; // Convert 1280-wide x to 640-wide Amiga Sampler x coordinate!
            int row = (y - btnY) / 11; // 0..3

            // Column 0: EXIT (rows 0..2: y = 316..348) / STOP (rows 1..2) / CUT (row 3)
            if (sx < 44) {
                if (row == 0) {
                    m_screenMode = SCREEN_TRACKER;
                    m_audio.stopPreview();
                    setStatusMessage("ALL RIGHT");
                } else if (row == 1 || row == 2) {
                    m_audio.stopPreview();
                    setStatusMessage("STOPPED");
                } else if (row == 3) {
                    samplerCut();
                }
                return;
            }
            // Column 1: WAVEFORM / DISPLAY / RANGE / COPY+PASTE (sx = 44..123)
            if (sx >= 44 && sx < 124) {
                if (row == 0) samplerPlayFull();
                else if (row == 1) samplerPlayDisplay();
                else if (row == 2) samplerPlayRange();
                else if (row == 3) {
                    if (sx < 84) samplerCopy();
                    else samplerPaste();
                }
                return;
            }
            // Column 2: SHOW RANGE / SHOW ALL / BEG+END+SWAPBUF / VOLUME+TUNETONE (sx = 124..239)
            if (sx >= 124 && sx < 240) {
                if (row == 0) samplerShowRange();
                else if (row == 1) samplerShowAll();
                else if (row == 2) {
                    if (sx < 151) samplerSetLoopStart();
                    else if (sx < 178) samplerSetLoopEnd();
                    else samplerSwapBuf();
                } else if (row == 3) {
                    if (sx < 178) samplerChangeVolume();
                    else samplerTuneTone();
                }
                return;
            }
            // Column 3: ZOOM OUT / RANGE ALL / SAMPLE -> / RESAMPLE -> (sx = 240..319)
            if (sx >= 240 && sx < 320) {
                if (row == 0) samplerZoomOut();
                else if (row == 1) samplerRangeAll();
                else if (row == 2) samplerNextSample();
                else if (row == 3) samplerUpsample();
                return;
            }
            // Column 4: SEEK ZERO / LOOP: ON / NOTE: C-3 / NOTE: C-3 (sx = 320..399)
            if (sx >= 320 && sx < 400) {
                if (row == 0) samplerSeekZero();
                else if (row == 1) samplerToggleLoop();
                else if (row == 2 || row == 3) samplerAuditionNote(rightButton ? -1 : 1);
                return;
            }
            // Column 5: DISP / POS / RANG / INVERT (sx = 400..479)
            if (sx >= 400 && sx < 480) {
                if (row == 0) samplerShowRange();
                else if (row == 1) samplerShowAll();
                else if (row == 2) samplerPlayRange();
                else if (row == 3) samplerInvert();
                return;
            }
            // Column 6: MAXIMIZE / NORMALIZE / NORMALDC / BACKWARDS (sx = 480..559)
            if (sx >= 480 && sx < 560) {
                if (row == 0) samplerMaximize();
                else if (row == 1) samplerNormalize();
                else if (row == 2) samplerNormalDC();
                else if (row == 3) samplerBackwards();
                return;
            }
            // Column 7: BOOST / INTERPOL / UPSAMPLE / DOWNSAMPLE (sx = 560..639)
            if (sx >= 560) {
                if (row == 0) samplerBoost();
                else if (row == 1) samplerInterpolate();
                else if (row == 2) samplerUpsample();
                else if (row == 3) samplerDownsample();
                return;
            }
        }
        return;
    }

    // 8b. on-screen piano and its toggle button (not on the sampler screen)
    if (m_screenMode != SCREEN_SAMPLER) {
        int bottomY = 150 + patHeight();
        if (x >= PT4_SCREEN_WIDTH - 16 && y >= bottomY - 16 && y < bottomY) {
            if (m_pianoOpen) releaseAllNotes();
            m_pianoOpen = !m_pianoOpen;
            setStatusMessage(m_pianoOpen ? "PIANO KEYBOARD ON" : "PIANO KEYBOARD OFF");
            return;
        }
        if (m_pianoOpen && pianoGripHit(y) && y < PT4_SCREEN_HEIGHT - m_pianoH + PT4_PIANO_GRIP + 2) {
            m_pianoHDrag = true; m_pianoHDragOff = y - (PT4_SCREEN_HEIGHT - m_pianoH);
            return;
        }
        if (m_pianoOpen && y >= PT4_SCREEN_HEIGHT - m_pianoH) {
            int k = pianoKeyAt(x, y);
            if (k >= 0 && rightButton) { // right click: the PC keys start at the octave of this key
                m_tracker.setOctave((k - 36 + 120) / 12 - 10 + 1);
                setStatusMessage("KEYBOARD OCTAVE " + std::to_string(m_tracker.getOctave()));
            } else if (k >= 0) { m_mousePianoKey = k; liveNoteOn(0x10000 + k, k - 36); pianoRecordNote(k - 36); }
            return;
        }
    }

    // 9. Song Progress Bar Click (y = 138..139) -> jump to song order
    if (y >= 138 && y <= 139) {
        int songLen = std::max(1, m_tracker.getSongLength());
        int targetOrd = (x * songLen) / PT4_SCREEN_WIDTH;
        targetOrd = std::clamp(targetOrd, 0, songLen - 1);
        m_tracker.setOrder(targetOrd);
        return;
    }

    // 10. Track Header Bar Click (y = 140..149) -> Toggle Track Mute
    if (y >= 140 && y <= 149) {
        int numChans = std::clamp(m_tracker.getNumChannels(), 1, 32);
        int posColW = 42;
        int scrollBarW = 16;
        int chanW = (PT4_SCREEN_WIDTH - posColW - scrollBarW) / numChans;
        if (x >= posColW && x < PT4_SCREEN_WIDTH - scrollBarW) {
            int clickedChan = (x - posColW) / chanW;
            if (clickedChan >= 0 && clickedChan < numChans) {
                bool curMute = m_audio.isChannelMuted(clickedChan);
                m_audio.muteChannel(clickedChan, !curMute);
                setStatusMessage(curMute ? "TRACK ON" : "TRACK OFF");
            }
        }
        return;
    }

    // 11. Pattern Rows & Right Scrollbar Click (y = 150..357)
    if (y >= 150 && y < 150 + patHeight()) {
        int posColW = 42;
        int scrollBarW = 16;
        if (x >= PT4_SCREEN_WIDTH - scrollBarW) {
            int targetRow = ((y - 150) * 64) / (patHeight() - 16);
            m_tracker.setRow(std::clamp(targetRow, 0, 63));
            return;
        }

        int rowH = 8;
        int centerSlot = patRows() / 2;
        int clickedSlot = (y - 150) / rowH;
        if (clickedSlot >= patRows()) return;
        int newRow = m_tracker.getCurrentRow() - centerSlot + clickedSlot;
        if (newRow >= 0 && newRow < PT4_PATTERN_ROWS) {
            m_tracker.setRow(newRow);
        }

        if (x >= posColW) {
            int numChans = std::clamp(m_tracker.getNumChannels(), 1, 32);
            int chanW = (PT4_SCREEN_WIDTH - posColW - scrollBarW) / numChans;
            int clickedChan = (x - posColW) / chanW;
            if (clickedChan >= 0 && clickedChan < numChans) {
                int cx = posColW + clickedChan * chanW;
                int cw = (clickedChan == numChans - 1) ? (PT4_SCREEN_WIDTH - scrollBarW - cx) : chanW;
                PatCellLayout lay = patCellLayout(chanW);
                bool fits = lay.visChars >= lay.nchars;
                int scroll = (clickedChan == m_tracker.getCurrentChannel()) ? patScroll(lay, m_tracker.getCurrentDigit()) : 0;
                int textX = fits ? cx + std::max(2, (cw - lay.textW) / 2) : cx + 2;
                int idx = (x - textX) / std::max(1, lay.charW) + scroll;
                m_tracker.setChannel(clickedChan);
                m_tracker.setDigit(patDigitFromIndex(lay.spaced, idx));
            }
        }
    }
}

void PT4UI::onMouseUp(int x, int y, bool rightButton) {
    (void)x; (void)y; (void)rightButton;
    m_panel.drag = -1;
    m_opt->mouseUp(); m_heldButton = 0; m_setupHeld = 0; m_diskHeld = 0; m_infoHeld = 0; m_infoSbDrag = false; m_pianoHDrag = false; m_plstHeld = 0;
    m_volDrag = false; m_diskSbDrag = false; m_miniVolDrag = false; m_miniEqDragBand = -1;
    m_setupDraggingSlider = -1;
    if (m_mousePianoKey >= 0) { liveNoteOff(0x10000 + m_mousePianoKey); m_mousePianoKey = -1; }
    if (m_screenMode == SCREEN_SAMPLER) {
        if (m_samplerSelecting) {
            m_samplerSelecting = false;
            if (m_samplerSelStart > m_samplerSelEnd) {
                std::swap(m_samplerSelStart, m_samplerSelEnd);
            }
        }
        m_samplerDraggingLoopStart = false;
        m_samplerDraggingLoopEnd = false;
    }
}

void PT4UI::onMouseMove(int x, int y) {
    if (m_miniPlayerMode && m_miniVolDrag) {
        int v = std::clamp(((x - 286) * 64) / 128, 0, 64);
        m_audio.setMasterVolume(v);
        return;
    }
    if (m_miniPlayerMode && m_miniEqDragBand >= 0) {
        float db = std::clamp(((110 - y) * 12.0f) / 80.0f, -12.0f, 12.0f);
        if (m_miniEqDragBand == 0) m_audio.setEqPreamp(db);
        else m_audio.setEqBand(m_miniEqDragBand - 1, db);
        saveConfig();
        return;
    }
    if (m_panel.active && m_panel.drag >= 0) { procPanelSet(m_panel.drag, x); return; }
    if (m_volDrag) { setMasterFromSliderY(y); return; }
    if (m_diskSbDrag) { diskScrollFromY(y); return; }
    if (m_infoSbDrag) { infoScrollFromY(y); return; }
    if (m_pianoHDrag) { pianoSetHeightFromY(y); return; }
    m_opt->mouseMove(x, y);
    if (m_screenMode == SCREEN_SETUP && m_setupDraggingSlider >= 0) {
        if (m_setupDraggingSlider <= 2) {
            int val = std::clamp(((x - 22) * 255) / 49, 0, 255);
            uint32_t col = m_gfx.getPaletteColor(m_setupSelectedColor);
            int r = (col >> 16) & 0xFF, g = (col >> 8) & 0xFF, b = col & 0xFF;
            if (m_setupDraggingSlider == 0) r = val;
            else if (m_setupDraggingSlider == 1) g = val;
            else b = val;
            uint32_t newCol = 0xFF000000U | (r << 16) | (g << 8) | b;
            m_gfx.setPaletteColor(m_setupSelectedColor, newCol);
            if (m_setupThemePreset >= 0 && m_setupThemePreset < 6) {
                m_themeSlots[m_setupThemePreset][m_setupSelectedColor] = newCol;
            }
        } else if (m_setupDraggingSlider == 3) {
            float hue = std::clamp((float)(y - 46) / 50.0f, 0.0f, 1.0f);
            float h6 = hue * 6.0f;
            int sector = (int)h6;
            float f = h6 - sector;
            int cr = 0, cg = 0, cb = 0;
            switch (sector % 6) {
                case 0: cr = 255; cg = (int)(f * 255); cb = 0; break;
                case 1: cr = (int)((1.0f - f) * 255); cg = 255; cb = 0; break;
                case 2: cr = 0; cg = 255; cb = (int)(f * 255); break;
                case 3: cr = 0; cg = (int)((1.0f - f) * 255); cb = 255; break;
                case 4: cr = (int)(f * 255); cg = 0; cb = 255; break;
                case 5: cr = 255; cg = 0; cb = (int)((1.0f - f) * 255); break;
            }
            uint32_t newCol = 0xFF000000U | ((uint32_t)cr << 16) | ((uint32_t)cg << 8) | (uint32_t)cb;
            m_gfx.setPaletteColor(m_setupSelectedColor, newCol);
            if (m_setupThemePreset >= 0 && m_setupThemePreset < 6) {
                m_themeSlots[m_setupThemePreset][m_setupSelectedColor] = newCol;
            }
        }
        return;
    }

    (void)y;
    if (m_screenMode == SCREEN_SAMPLER) {
        PT4Sample& smp = m_tracker.getSelectedSample();
        size_t smpLen = smp.pcmData.size();
        if (smpLen == 0) return;

        int waveX = 6;
        int waveW = PT4_SCREEN_WIDTH - 12;
        size_t dispStart = std::min((size_t)m_samplerDispOffset, smpLen);
        size_t dispLen = (m_samplerDispLength > 0) ? std::min((size_t)m_samplerDispLength, smpLen - dispStart) : (smpLen - dispStart);
        if (dispLen == 0) dispLen = 1;

        int curSample = (int)dispStart + (int)((int64_t)(x - waveX) * (int)dispLen / (waveW - 2));
        curSample = std::clamp(curSample, 0, (int)smpLen);
        m_samplerCursorPos = curSample;

        if (m_samplerSelecting) {
            m_samplerSelEnd = curSample;
        } else if (m_samplerDraggingLoopStart) {
            int newStart = curSample & ~1;
            int currentEnd = (int)(smp.loopStart + smp.loopLength);
            newStart = std::clamp(newStart, 0, std::max(0, currentEnd - 2));
            int newLen = std::max(2, currentEnd - newStart);
            smp.loopStart = (uint32_t)newStart;
            smp.loopLength = (uint32_t)newLen;
        } else if (m_samplerDraggingLoopEnd) {
            int newEnd = curSample & ~1;
            int currentStart = (int)smp.loopStart;
            newEnd = std::clamp(newEnd, currentStart + 2, (int)smpLen);
            smp.loopLength = (uint32_t)std::max(2, newEnd - currentStart);
        }
    }
}

void PT4UI::onMouseWheel(int delta, int x, int y) {
    // wheel over the keyboard octave indicator of the status bar
    if (!m_vstScanModal && !m_modal.type && !m_pathsDialogActive && delta != 0 &&
        y >= 121 && y <= 137 && x >= 418 && x <= 466) {
        shiftKeyboardOctave(delta > 0 ? 1 : -1);
        return;
    }
    if (m_miniPlayerMode) {
        if (m_miniPlOpen && x >= 420) {
            int maxScroll = std::max(0, (int)m_playlist.size() - 22);
            m_playlistScroll = std::clamp(m_playlistScroll + (delta > 0 ? -3 : 3), 0, maxScroll);
        }
        return;
    }
    // 0. piano: the wheel over the keys scrolls a zoomed piano sideways
    if (m_pianoOpen && m_screenMode != SCREEN_SAMPLER && y >= PT4_SCREEN_HEIGHT - m_pianoH) {
        m_pianoScroll -= (delta > 0 ? 1.0f : -1.0f) * 88.0f;
        pianoClampScroll();
        return;
    }

    // 1. DISK OP file list scroll when mouse is over the file list area (x = 320..639, y = 11..120)
    if (m_screenMode == SCREEN_DISKOP && x >= 320 && x <= 639 && y >= 11 && y <= 120) {
        int maxScroll = std::max(0, (int)m_diskOpFiles.size() - diskVisibleRows());
        int step = (delta > 0) ? -2 : 2;
        m_diskOpScroll = std::clamp(m_diskOpScroll + step, 0, maxScroll);
        return;
    }

    // 2. INFO sample list scroll when mouse is over the sample table (x = 312..639, y = 11..120)
    if (m_screenMode == SCREEN_INFO && x >= 312 && x <= 639 && y >= 11 && y <= 120) {
        int step = (delta > 0) ? -2 : 2;
        m_infoScrollOffset = std::clamp(m_infoScrollOffset + step, 0, 52);
        return;
    }

    // 2b. PLST: preset list scroll
    if (m_screenMode == SCREEN_PLST && x >= 321 && y >= 4 && y <= 118) {
        int maxScroll = std::max(0, (int)m_plst.size() - 14);
        m_plstScroll = std::clamp(m_plstScroll + ((delta > 0) ? -3 : 3), 0, maxScroll);
        return;
    }

    // 3. SAMPLER waveform zoom
    if (m_screenMode == SCREEN_SAMPLER && (y < 0 || y >= 138)) {
        const PT4Sample& smp = m_tracker.getSelectedSample();
        size_t smpLen = smp.pcmData.size();
        if (smpLen > 0) {
            size_t curLen = (m_samplerDispLength > 0) ? m_samplerDispLength : smpLen;
            if (delta > 0) {
                if (curLen > 64) {
                    size_t newLen = curLen / 2;
                    int center = m_samplerDispOffset + (int)curLen / 2;
                    int newOff = std::clamp(center - (int)newLen / 2, 0, (int)smpLen - (int)newLen);
                    m_samplerDispOffset = newOff;
                    m_samplerDispLength = (int)newLen;
                }
            } else {
                size_t newLen = std::min(smpLen, curLen * 2);
                int center = m_samplerDispOffset + (int)curLen / 2;
                int newOff = std::clamp(center - (int)newLen / 2, 0, (int)smpLen - (int)newLen);
                m_samplerDispOffset = newOff;
                m_samplerDispLength = (int)newLen;
            }
        }
        return;
    }

    if (delta > 0) {
        if (m_tracker.getCurrentRow() > 0) {
            m_tracker.setRow(m_tracker.getCurrentRow() - 1);
        }
    } else if (delta < 0) {
        if (m_tracker.getCurrentRow() < PT4_PATTERN_ROWS - 1) {
            m_tracker.setRow(m_tracker.getCurrentRow() + 1);
        }
    }
}

void PT4UI::onTextInput(char ch) {
    if (m_modal.type) { modalChar(ch); return; }
    if (m_opt->editing()) { m_opt->onChar(ch); return; }
    if (m_pathsDialogActive && m_pathsEditField >= 0 && m_pathsEditField <= 6) {
        std::string& target = (m_pathsEditField == 0) ? m_defaultModPath
                            : (m_pathsEditField == 1) ? m_defaultSmpPath
                            : (m_pathsEditField == 2) ? m_vstFolder
                            : (m_pathsEditField == 3) ? m_sf2Folder
                            : (m_pathsEditField == 4) ? m_generalSf2
                            : (m_pathsEditField == 5) ? m_radioDir : m_trkPatDir;
        if (ch == '\b') {
            if (!target.empty()) target.pop_back();
        } else if (ch == '\r' || ch == '\n') {
            m_pathsEditField = -1;
        } else if (ch >= 32 && ch < 127) {
            if (target.size() < 240) target.push_back(ch);
        }
        return;
    }

    if (m_screenMode == SCREEN_DISKOP && m_diskOpEditingFile) {
        if (ch == '\b') {
            if (!m_diskOpFileName.empty()) m_diskOpFileName.pop_back();
        } else if (ch == '\r' || ch == '\n') {
            m_diskOpEditingFile = false;
        } else if (ch >= 32 && ch < 127) {
            if (m_diskOpFileName.size() < 32) m_diskOpFileName.push_back(ch);
        }
    }
}

// ---------------------------------------------------------------------------------------------
// Live play: PC keyboard (Renoise layout, physical keys) and the on-screen piano
// ---------------------------------------------------------------------------------------------
// semitone offset from the base C of the keyboard, or -1
static int pt4KeyNoteOffset(int vk, int scan, bool gerSwap) {
    if (scan > 0 && scan < 0x100) {
        // 0x2E C, 0x2F V, 0x30 B, 0x31 N, 0x32 M, 0x33 ',', 0x34 '.', 0x35 '/'
        switch (scan) {
            case 0x2C: return 0;  case 0x1F: return 1;  case 0x2D: return 2;  case 0x20: return 3;
            case 0x2E: return 4;  case 0x2F: return 5;  case 0x22: return 6;  case 0x30: return 7;
            case 0x23: return 8;  case 0x31: return 9;  case 0x24: return 10; case 0x32: return 11;
            case 0x33: return 12; case 0x26: return 13; case 0x34: return 14; case 0x27: return 15; case 0x35: return 16;
            case 0x10: return 12; case 0x03: return 13; case 0x11: return 14; case 0x04: return 15;
            case 0x12: return 16; case 0x13: return 17; case 0x06: return 18; case 0x14: return 19;
            case 0x07: return 20; case 0x15: return 21; case 0x08: return 22; case 0x16: return 23;
            case 0x17: return 24; case 0x0A: return 25; case 0x18: return 26; case 0x0B: return 27;
            case 0x19: return 28; case 0x1A: return 29; case 0x0D: return 30; case 0x1B: return 31;
            default: break;
        }
        return -1;
    }
    // no scan code: US layout by virtual key code
    if (gerSwap) { if (vk == 'Y') vk = 'Z'; else if (vk == 'Z') vk = 'Y'; }
    switch (vk) {
        case 'Z': return 0;  case 'S': return 1;  case 'X': return 2;  case 'D': return 3;
        case 'C': return 4;  case 'V': return 5;  case 'G': return 6;  case 'B': return 7;
        case 'H': return 8;  case 'N': return 9;  case 'J': return 10; case 'M': return 11;
        case 0xBC: return 12; case 'L': return 13; case 0xBE: return 14; case 0xBA: return 15; case 0xBF: return 16;
        case 'Q': return 12; case '2': return 13; case 'W': return 14; case '3': return 15;
        case 'E': return 16; case 'R': return 17; case '5': return 18; case 'T': return 19;
        case '6': return 20; case 'Y': return 21; case '7': return 22; case 'U': return 23;
        case 'I': return 24; case '9': return 25; case 'O': return 26; case '0': return 27;
        case 'P': return 28; case 0xDB: return 29; case 0xBB: return 30; case 0xDD: return 31;
        default: return -1;
    }
}

static float pt4NoteFreq(int s, int finetune) { // s = 0 is C-1 (PAL Paula rate = 3546894.6 / period)
    if (s >= 0 && s < 36) {
        int per = pt4_note_to_period(s + 1, finetune);
        if (per > 0) return 3546894.6f / (float)per;
    }
    float f = (3546894.6f / 856.0f) * std::pow(2.0f, (float)s / 12.0f);
    return std::clamp(f, 60.0f, 96000.0f);
}

// EDIT mode: a note played on the piano is written to the cursor track just like a PC key
void PT4UI::pianoRecordNote(int s) {
    if (!m_tracker.isEditMode() || m_tracker.getCurrentDigit() != 0) return;
    m_tracker.inputNoteKey(s - (m_tracker.getOctave() - 1) * 12);
}

void PT4UI::liveNoteOn(int id, int s) {
    liveNoteOff(id);
    int sample = m_tracker.getSelectedSampleIndex();
    bool vst = false;
    PT4Vst& v = PT4Vst::get();
    if (!v.instrument(sample).empty()) {
        vst = true;
        if (!v.liveNote(sample, 48 + s, 100, true)) {
            v.ensureLive(sample);
            setStatusMessage("INSTRUMENT LOADING... TRY AGAIN");
        }
    }
    if (!vst) {
        const PT4Sample& smp = m_tracker.getSelectedSample();
        size_t len = std::min((size_t)smp.length, smp.pcmData.size());
        if (len > 0) {
            m_audio.previewSample(smp.pcmData.data(), len, (int)smp.loopStart, (int)smp.loopLength,
                                  pt4NoteFreq(s, smp.finetune), smp.volume > 0 ? smp.volume : 64);
        }
    }
    LiveKey k; k.id = id; k.s = s; k.sample = sample; k.vst = vst;
    m_liveKeys.push_back(k);
}

void PT4UI::liveNoteOff(int id) {
    for (size_t i = 0; i < m_liveKeys.size(); ++i) {
        if (m_liveKeys[i].id != id) continue;
        LiveKey k = m_liveKeys[i];
        m_liveKeys.erase(m_liveKeys.begin() + i);
        if (k.vst) PT4Vst::get().liveNote(k.sample, 48 + k.s, 0, false);
        if (!k.vst) {
            const PT4Sample& smp = m_tracker.getSample(k.sample);
            if (smp.loopLength > 2 && m_liveKeys.empty()) m_audio.stopPreview(); // sustained sample ends with the key
        }
        return;
    }
}

void PT4UI::releaseAllNotes() {
    m_pFingers.clear(); m_pPinch = false;
    while (!m_liveKeys.empty()) liveNoteOff(m_liveKeys.back().id);
    m_mousePianoKey = -1;
}

void PT4UI::onKeyUp(int vkCode, int scanCode) {
    liveNoteOff(scanCode ? scanCode : (0x1000 + vkCode));
}

// ---- on-screen piano: 8 octaves (96 keys), key index k, k = 36 is C-1 of the pattern ----
// The 3 octaves of a ProTracker pattern are C-1 .. B-3 (k = 36..71). The keys below (C-0 and two
// more octaves, k = 0..35) and above (C-4 .. B-6) show the TRUE pitch of imported XM songs
// (C-0 .. B-7 of an XM song, notes 13..108 of the cell scale) and of synth / SF2 / VSTi notes.
static const int PT4_PIANO_X0 = 10;
static const int PT4_PIANO_WW0 = 22; // white key width
static const int PT4_PIANO_BW0 = 14; // black key width
static const int PT4_PIANO_BH = 32; // black key height
static const int PT4_PIANO_KEYS = 96;
static const int PT4_PIANO_C1 = 36;  // key index of the pattern's C-1

static bool pianoIsBlack(int k) { int n = k % 12; return n == 1 || n == 3 || n == 6 || n == 8 || n == 10; }
static int pianoWhiteIndex(int k) {
    static const int w[12] = { 0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6 };
    return (k / 12) * 7 + w[k % 12];
}
// zoom (key size) and horizontal scroll of the piano, copied from the PT4UI members before drawing / hit testing
static float s_pianoZoom = 1.0f, s_pianoScroll = 0.0f;
static int pWW() { return std::max(8, (int)std::lround(PT4_PIANO_WW0 * s_pianoZoom)); }
static int pBW() { return std::max(5, (int)std::lround(PT4_PIANO_BW0 * s_pianoZoom)); }
static int pianoKeyX(int k) { // left edge of a white key / of a black key
    int wi = pianoWhiteIndex(k);
    int sc = (int)std::lround(s_pianoScroll);
    return (pianoIsBlack(k) ? PT4_PIANO_X0 + (wi + 1) * pWW() - pBW() / 2 : PT4_PIANO_X0 + wi * pWW()) - sc;
}
static const int kPianoWhiteKeys = 56;
static float pianoMaxScroll(float zoom) {
    int ww = std::max(8, (int)std::lround(PT4_PIANO_WW0 * zoom));
    return (float)std::max(0, 2 * PT4_PIANO_X0 + kPianoWhiteKeys * ww - PT4_SCREEN_WIDTH);
}

// returns the key index k (0..95) or -1; the semitone relative to C-1 is k - 36
int PT4UI::pianoKeyAt(int x, int y) const {
    s_pianoZoom = m_pianoZoom; s_pianoScroll = m_pianoScroll;
    int top = PT4_SCREEN_HEIGHT - m_pianoH;
    if (y < top + PT4_PIANO_GRIP + 2) return -1;
    if (y < top + PT4_PIANO_GRIP + 2 + PT4_PIANO_BH) { // black keys first
        for (int k = 0; k < PT4_PIANO_KEYS; ++k) if (pianoIsBlack(k) && x >= pianoKeyX(k) && x < pianoKeyX(k) + pBW()) return k;
    }
    for (int k = 0; k < PT4_PIANO_KEYS; ++k) if (!pianoIsBlack(k) && x >= pianoKeyX(k) && x < pianoKeyX(k) + pWW()) return k;
    return -1;
}

// Keys sounding right now while the song plays: the notes of the selected sample (any track) and of
// the current track. The key is the note of the cell (key k = note - 13).
void PT4UI::collectPlayingKeys(bool* out, int nKeys) const {
    for (int i = 0; i < nKeys; ++i) out[i] = false;
    if (!m_audio.isPlaying()) return;
    const int ord = m_audio.getCurrentOrder(), row = std::clamp(m_audio.getCurrentRow(), 0, PT4_PATTERN_ROWS - 1);
    const int selSmp = m_tracker.getSelectedSampleIndex(), curCh = m_tracker.getCurrentChannel();
    const int numCh = std::min(m_tracker.getNumChannels(), (int)PT4_MAX_CHANNELS);
    const PT4Vst& vst = PT4Vst::get();
    for (int ch = 0; ch < numCh; ++ch) {
        // walk back from the current row to the note that is still sounding on this track
        int o = ord, r = row, note = 0, smp = 0;
        bool silent = false;
        for (int steps = 0; steps < 192 && o >= 0; ++steps) {
            const PT4Cell& c = m_tracker.getCell(m_tracker.getOrder(o), r, ch);
            if (c.note >= 1 && c.note <= PT4_NOTE_MAX) {
                note = c.note; smp = c.sample;
                if (c.effect == 0x0C && c.param == 0) silent = true;   // note with volume 0
                break;
            }
            if (c.effect == 0x0C && c.param == 0) { silent = true; break; }   // C00: cut
            if (c.sample > 0 && smp == 0) smp = c.sample;
            if (--r < 0) { r = PT4_PATTERN_ROWS - 1; --o; }
        }
        if (note == 0 || silent) continue;
        if (smp == 0) {   // note without a sample number: the track's previous sample
            for (int steps = 0; steps < 192 && o >= 0; ++steps) {
                const PT4Cell& c = m_tracker.getCell(m_tracker.getOrder(o), r, ch);
                if (c.sample > 0) { smp = c.sample; break; }
                if (--r < 0) { r = PT4_PATTERN_ROWS - 1; --o; }
            }
        }
        if (smp <= 0 || smp >= PT4_MAX_SAMPLES) continue;
        if (smp != selSmp && ch != curCh) continue;
        // a sampled instrument stops sounding when its data (or envelope / volume) ends
        if (vst.instrument(smp).empty() && m_audio.getChannelLevel(ch) < 0.02f) continue;
        int k = note - PT4_NOTE_C1 + PT4_PIANO_C1;   // the piano covers the notes 13..108
        if (k >= 0 && k < nKeys) out[k] = true;
    }
}

void PT4UI::renderPiano() {
    s_pianoZoom = m_pianoZoom; s_pianoScroll = m_pianoScroll;
    int top = PT4_SCREEN_HEIGHT - m_pianoH;
    uint32_t mid = m_gfx.getPaletteColor(2), fg = m_gfx.getPaletteColor(1), dark = m_gfx.getPaletteColor(0);
    uint32_t accent = m_gfx.getPaletteColor(3);
    m_gfx.fillRect(0, top, PT4_SCREEN_WIDTH, m_pianoH, mid);
    m_gfx.drawLine(0, top, PT4_SCREEN_WIDTH - 1, top, fg);

    bool down[PT4_PIANO_KEYS] = {};
    for (const LiveKey& k : m_liveKeys) { int kk = k.s + PT4_PIANO_C1; if (kk >= 0 && kk < PT4_PIANO_KEYS) down[kk] = true; }
    bool play[PT4_PIANO_KEYS];
    collectPlayingKeys(play, PT4_PIANO_KEYS);

    // range played by the PC keys from the current octave (marker above the keys)
    int s0 = std::clamp((m_tracker.getOctave() - 1) * 12 + PT4_PIANO_C1, 0, PT4_PIANO_KEYS - 1);
    int s1 = std::min(PT4_PIANO_KEYS - 1, s0 + 31);
    int mx0 = pianoKeyX(s0);
    int mx1 = pianoKeyX(s1) + (pianoIsBlack(s1) ? pBW() : pWW());
    m_gfx.fillRect(mx0, top + PT4_PIANO_GRIP, mx1 - mx0, 1, accent);
    { // grip: two raised lines in the middle of the top band
        int gx = PT4_SCREEN_WIDTH / 2 - 40;
        m_gfx.drawLine(gx, top + 1, gx + 79, top + 1, fg); m_gfx.drawLine(gx, top + 2, gx + 79, top + 2, dark);
        m_gfx.drawLine(gx, top + 3, gx + 79, top + 3, fg); m_gfx.drawLine(gx, top + 4, gx + 79, top + 4, dark);
    }
    bool hasInst = !PT4Vst::get().instrument(m_tracker.getSelectedSampleIndex()).empty();

    // white keys
    for (int k = 0; k < PT4_PIANO_KEYS; ++k) {
        if (pianoIsBlack(k)) continue;
        int x = pianoKeyX(k);
        // grey = outside the 3 octaves of a ProTracker pattern (playable, but cannot be recorded)
        bool inPat = k >= PT4_PIANO_C1 && k < PT4_PIANO_C1 + 36;
        uint32_t col = down[k] ? PT4Colors::Yellow : (play[k] ? 0xFF55EE77 : ((inPat || hasInst) ? PT4Colors::White : 0xFFCCCCCC));
        m_gfx.fillRect(x, top + PT4_PIANO_GRIP + 2, pWW() - 1, m_pianoH - 3 - PT4_PIANO_GRIP, col);
        m_gfx.drawLine(x + pWW() - 1, top + PT4_PIANO_GRIP + 2, x + pWW() - 1, top + m_pianoH - 2, dark);
    }
    // black keys
    for (int k = 0; k < PT4_PIANO_KEYS; ++k) {
        if (!pianoIsBlack(k)) continue;
        int x = pianoKeyX(k);
        m_gfx.fillRect(x, top + PT4_PIANO_GRIP + 2, pBW(), PT4_PIANO_BH, down[k] ? PT4Colors::Yellow : (play[k] ? 0xFF1FA83E : PT4Colors::Black));
        m_gfx.drawRect(x, top + PT4_PIANO_GRIP + 2, pBW(), PT4_PIANO_BH, PT4Colors::Black);
    }
    // octave labels on every C (second pass so the next key does not cover them): the pattern octaves
    // are C-1..C-3, C-0 is the octave below, "C<1", "C<2" the ones under that
    for (int k = 0; k < PT4_PIANO_KEYS; k += 12) {
        int oct = (k - PT4_PIANO_C1) / 12 + 1;   // k and 36 are multiples of 12, so the division is exact
        char lb[8];
        if (oct >= 0) std::snprintf(lb, sizeof(lb), "C-%d", oct);
        else          std::snprintf(lb, sizeof(lb), "C<%d", -oct);
        m_gfx.drawText(pianoKeyX(k) + 2, top + m_pianoH - 9, lb, PT4Colors::Black);
    }
    // octave of the PC keys (change: numpad * and /, or right click a piano key)
    char ob[16]; std::snprintf(ob, sizeof(ob), "OCT %d", m_tracker.getOctave());
    m_gfx.drawText(mx0 + 3, top + 39, ob, PT4Colors::Black);
}

// ---- direct touch on the piano: finger on a key plays it, one finger slide = smooth scroll (with fling),
// two fingers = pinch zoom of the key size (+ two finger pan). Chords with two fingers still work: the
// pinch only starts when the two fingers really move apart / together or travel sideways.
void PT4UI::pianoClampScroll() {
    m_pianoScroll = std::clamp(m_pianoScroll, 0.0f, pianoMaxScroll(m_pianoZoom));
}

void PT4UI::pianoReleaseFinger(PianoFinger& f) {
    if (f.key >= 0) { liveNoteOff(0x20000 + (int)(f.id & 0xFFFF)); f.key = -1; }
}

void PT4UI::pianoBeginPinch() {
    for (PianoFinger& f : m_pFingers) pianoReleaseFinger(f);
    if (m_pFingers.size() < 2) return;
    float x0 = m_pFingers[0].x, x1 = m_pFingers[1].x;
    m_pPinch = true;
    m_pDist0 = std::max(24.0f, std::fabs(x0 - x1));
    m_pZoom0 = m_pianoZoom;
    m_pU0 = ((x0 + x1) * 0.5f + m_pianoScroll) / m_pianoZoom;
}

bool PT4UI::pianoTouchDown(int64_t fid, float nx, float ny) {
    if (!m_pianoOpen || m_screenMode == SCREEN_SAMPLER || m_modal.type || m_pathsDialogActive || m_quitConfirmActive) return false;
    float lx = nx * (float)PT4_SCREEN_WIDTH, ly = ny * (float)PT4_SCREEN_HEIGHT;
    if (pianoGripHit((int)ly) && ly < (float)(PT4_SCREEN_HEIGHT - m_pianoH + PT4_PIANO_GRIP + 2)) { // grip: drag = piano height
        m_pianoHDragFid = fid; m_pianoHDragOff = (int)ly - (PT4_SCREEN_HEIGHT - m_pianoH);
        return true;
    }
    if (ly < (float)(PT4_SCREEN_HEIGHT - m_pianoH)) return false;
    m_pianoVel = 0.0f;
    PianoFinger f = { fid, lx, ly, lx, lx, -1, false };
    if (m_pFingers.size() == 1 && m_pFingers[0].pan) { // a finger is already sliding: the second one starts the pinch
        m_pFingers.push_back(f);
        pianoBeginPinch();
        return true;
    }
    int k = pianoKeyAt((int)lx, (int)ly);
    if (k >= 0 && m_pFingers.size() < 8) { f.key = k; liveNoteOn(0x20000 + (int)(fid & 0xFFFF), k - PT4_PIANO_C1); pianoRecordNote(k - PT4_PIANO_C1); }
    m_pFingers.push_back(f);
    if (m_pFingers.size() == 2) {
        m_pDist0 = std::max(1.0f, std::fabs(m_pFingers[0].x - m_pFingers[1].x));
        m_pMid0 = (m_pFingers[0].x + m_pFingers[1].x) * 0.5f;
    }
    return true;
}

bool PT4UI::pianoTouchMove(int64_t fid, float nx, float ny) {
    if (m_pianoHDragFid == fid) { pianoSetHeightFromY((int)(ny * (float)PT4_SCREEN_HEIGHT)); return true; }
    size_t i = 0;
    for (; i < m_pFingers.size(); ++i) if (m_pFingers[i].id == fid) break;
    if (i >= m_pFingers.size()) return false;
    PianoFinger& f = m_pFingers[i];
    float lx = nx * (float)PT4_SCREEN_WIDTH, ly = ny * (float)PT4_SCREEN_HEIGHT;
    f.x = lx; f.y = ly;
    if (m_pPinch && m_pFingers.size() >= 2) {
        float x0 = m_pFingers[0].x, x1 = m_pFingers[1].x;
        float dist = std::max(24.0f, std::fabs(x0 - x1)), mid = (x0 + x1) * 0.5f;
        m_pianoZoom = std::clamp(m_pZoom0 * dist / m_pDist0, 1.0f, 5.0f);
        m_pianoScroll = m_pU0 * m_pianoZoom - mid;
        pianoClampScroll();
        return true;
    }
    if (m_pFingers.size() == 2) {
        float dist = std::max(1.0f, std::fabs(m_pFingers[0].x - m_pFingers[1].x));
        float mid = (m_pFingers[0].x + m_pFingers[1].x) * 0.5f;
        if (std::fabs(dist - m_pDist0) > 14.0f || std::fabs(mid - m_pMid0) > 22.0f) pianoBeginPinch();
        return true;
    }
    if (m_pFingers.size() == 1) {
        if (!f.pan && std::fabs(lx - f.startX) > 16.0f) { f.pan = true; pianoReleaseFinger(f); f.lastX = lx; m_pianoVel = 0.0f; }
        if (f.pan) {
            float dx = lx - f.lastX;
            f.lastX = lx;
            m_pianoScroll -= dx;
            pianoClampScroll();
            m_pianoVel = m_pianoVel * 0.6f + dx * 0.4f;
        }
    }
    return true;
}

bool PT4UI::pianoTouchUp(int64_t fid) {
    if (m_pianoHDragFid == fid) { m_pianoHDragFid = -1; return true; }
    size_t i = 0;
    for (; i < m_pFingers.size(); ++i) if (m_pFingers[i].id == fid) break;
    if (i >= m_pFingers.size()) return false;
    pianoReleaseFinger(m_pFingers[i]);
    bool wasPan = m_pFingers[i].pan;
    m_pFingers.erase(m_pFingers.begin() + (long)i);
    if (m_pPinch && m_pFingers.size() < 2) {
        m_pPinch = false;
        if (m_pFingers.size() == 1) { // the remaining finger keeps sliding smoothly (no note)
            m_pFingers[0].pan = true; m_pFingers[0].lastX = m_pFingers[0].x; pianoReleaseFinger(m_pFingers[0]);
        }
        m_pianoVel = 0.0f;
    } else if (!wasPan) m_pianoVel = 0.0f;
    if (m_pFingers.empty()) m_pPinch = false;
    return true;
}

// keyboard octave of the PC piano keys (Z/Q rows): status bar indicator, Ctrl+Up/Down, numpad * and /
void PT4UI::shiftKeyboardOctave(int delta) {
    m_tracker.setOctave(m_tracker.getOctave() + delta);
    const int o = m_tracker.getOctave();
    setStatusMessage("KEYBOARD OCTAVE " + std::to_string(o) + "  (Z = C-" + std::to_string(o) + ", Q = C-" + std::to_string(o + 1) + ")");
}

void PT4UI::onKeyDown(int vkCode, bool shift, bool ctrl, bool alt) {
    (void)shift; (void)alt;
    if (m_vstScanModal) { vstScanKey(vkCode); return; }
    if (m_modal.type) { modalKey(vkCode); return; }
    if (m_infoModal) { m_infoModal = false; return; }
    if (m_panel.active && vkCode == VK_ESCAPE) { m_panel = ProcPanel(); return; }
    if (m_opt->onKey(vkCode)) return;
    if (m_pathsDialogActive) {
        if (vkCode == VK_ESCAPE) {
            m_pathsDialogActive = false;
            m_pathsEditField = -1;
        }
        return;
    }

    if (m_screenMode == SCREEN_DISKOP && m_diskOpEditingFile) {
        if (vkCode == VK_ESCAPE || vkCode == VK_RETURN) {
            m_diskOpEditingFile = false;
        }
        return;
    }

    if (m_quitConfirmActive) {
        if (vkCode == 'Y' || vkCode == VK_RETURN) {
            requestQuit();
        } else if (vkCode == 'N' || vkCode == VK_ESCAPE) {
            m_quitConfirmActive = false;
        }
        return;
    }

    if (vkCode == VK_ESCAPE) {
        if (m_posEditActive) {
            m_posEditActive = false;
            return;
        }
        if (m_screenMode != SCREEN_TRACKER) {
            m_screenMode = SCREEN_TRACKER;
            return;
        }
        if (m_audio.isPlaying()) {
            handleButtonClick(21); // STOP
        } else {
            m_quitConfirmActive = true;
        }
        return;
    }

    if (vkCode == VK_F1) {
        m_screenMode = (m_screenMode == SCREEN_HELP) ? SCREEN_TRACKER : SCREEN_HELP;
        return;
    }
    if (vkCode == VK_F2) {
        m_screenMode = (m_screenMode == SCREEN_ABOUT) ? SCREEN_TRACKER : SCREEN_ABOUT;
        return;
    }
    if (vkCode == VK_F3) {
        m_screenMode = (m_screenMode == SCREEN_SAMPLER) ? SCREEN_TRACKER : SCREEN_SAMPLER;
        return;
    }
    if (vkCode == VK_F4) {
        toggleDiskOp();
        return;
    }

    if (ctrl && vkCode == 'O') {
        openFileDialog(GetActiveWindow());
        return;
    }
    if (ctrl && vkCode == 'S') {
        m_tracker.saveModule("saved_module.mod"); m_modulePath = "saved_module.mod"; PT4OptPages::saveInfo(m_tracker.songInfo(), m_modulePath); PT4Vst::get().save(m_modulePath);
        setStatusMessage("SAVED MODULE");
        return;
    }

    if (vkCode == VK_F5) {
        handleButtonClick(20); // PLAY
        return;
    }
    if (vkCode == VK_F6) {
        handleButtonClick(23); // PATTERN
        return;
    }
    if (vkCode == VK_F8) {
        handleButtonClick(21); // STOP
        return;
    }

    if (vkCode == VK_SPACE) {
        if (m_audio.isPlaying()) {
            handleButtonClick(21); // STOP
        } else {
            m_tracker.toggleEditMode();
            setStatusMessage(m_tracker.isEditMode() ? "EDIT MODULE...." : "ALL RIGHT");
        }
        return;
    }

    // TAB / SHIFT+TAB: next / previous track (wraps around), cursor on the note column
    if (vkCode == VK_TAB && !ctrl && !alt) {
        const int n = std::max(1, m_tracker.getNumChannels());
        m_tracker.setChannel((m_tracker.getCurrentChannel() + (shift ? n - 1 : 1)) % n);
        m_tracker.setDigit(0);
        return;
    }
    // CTRL+UP / CTRL+DOWN: keyboard octave up / down (also numpad * and /)
    if (ctrl && (vkCode == VK_UP || vkCode == VK_DOWN)) {
        shiftKeyboardOctave(vkCode == VK_UP ? 1 : -1);
        return;
    }
    if (vkCode == VK_UP) {
        if (m_tracker.getCurrentRow() > 0) m_tracker.setRow(m_tracker.getCurrentRow() - 1);
        return;
    }
    if (vkCode == VK_DOWN) {
        if (m_tracker.getCurrentRow() < PT4_PATTERN_ROWS - 1) m_tracker.setRow(m_tracker.getCurrentRow() + 1);
        return;
    }
    if (vkCode == VK_LEFT) {
        if (m_tracker.getCurrentDigit() > 0) {
            m_tracker.setDigit(m_tracker.getCurrentDigit() - 1);
        } else if (m_tracker.getCurrentChannel() > 0) {
            m_tracker.setChannel(m_tracker.getCurrentChannel() - 1);
            m_tracker.setDigit(7);
        }
        return;
    }
    if (vkCode == VK_RIGHT) {
        if (m_tracker.getCurrentDigit() < 7) {
            m_tracker.setDigit(m_tracker.getCurrentDigit() + 1);
        } else if (m_tracker.getCurrentChannel() < m_tracker.getNumChannels() - 1) {
            m_tracker.setChannel(m_tracker.getCurrentChannel() + 1);
            m_tracker.setDigit(0);
        }
        return;
    }
    if (vkCode == VK_PRIOR) {
        m_tracker.setRow(std::max(0, m_tracker.getCurrentRow() - 16));
        return;
    }
    if (vkCode == VK_NEXT) {
        m_tracker.setRow(std::min(PT4_PATTERN_ROWS - 1, m_tracker.getCurrentRow() + 16));
        return;
    }
    if (vkCode == VK_HOME) {
        m_tracker.setRow(0);
        return;
    }
    if (vkCode == VK_END) {
        m_tracker.setRow(PT4_PATTERN_ROWS - 1);
        return;
    }

    if (vkCode == VK_DELETE || vkCode == VK_BACK) {
        m_tracker.deleteCurrent();
        return;
    }
    if (vkCode == VK_INSERT) {
        m_tracker.insertRow();
        return;
    }

    // octave keys (numpad * and /, like Renoise)
    if (vkCode == VK_MULTIPLY) { shiftKeyboardOctave(1); return; }
    if (vkCode == VK_DIVIDE)   { shiftKeyboardOctave(-1); return; }

    // Live play / note entry. The keys are the PHYSICAL keys of the Renoise layout:
    //   Z S X D C V G B H N J M , L . ; /   (lower row, from C)
    //   Q 2 W 3 E R 5 T 6 Y 7 U I 9 O 0 P [ = ]   (upper row, one octave higher)
    {
        int off = -1;
        if (!ctrl && !alt) {
            int scan = m_keyScan;
            if (scan == 0 && vkCode != 0) { // no scan code (synthetic key event)
                scan = (int)MapVirtualKeyA((UINT)vkCode, 0 /*MAPVK_VK_TO_VSC*/);
            }
            off = pt4KeyNoteOffset(vkCode, scan, m_setup->keyb == 1);
        }
        bool editDigit0 = m_tracker.isEditMode() && m_tracker.getCurrentDigit() == 0;
        bool hexMode = m_tracker.isEditMode() && m_tracker.getCurrentDigit() != 0;
        if (hexMode) { // editing sample / effect digits of the cell
            uint8_t hexVal = 0xFF;
            if (vkCode >= '0' && vkCode <= '9') hexVal = (uint8_t)(vkCode - '0');
            else if (vkCode >= 'A' && vkCode <= 'F') hexVal = (uint8_t)(vkCode - 'A' + 10);
            if (hexVal != 0xFF) { m_tracker.inputHexDigit(hexVal); return; }
            // other note keys: the note sounds, but is only written from the note column
            if (off >= 0 && !m_keyRepeat && !m_opt->wantsNoteKeys()) {
                int id = m_keyScan ? m_keyScan : (0x1000 + vkCode);
                liveNoteOn(id, (m_tracker.getOctave() - 1) * 12 + off);
                setStatusMessage("MOVE CURSOR TO NOTE COLUMN (LEFT) TO RECORD");
            }
            return;
        }
        if (off >= 0) {
            if (m_keyRepeat) return;             // held key: no retrigger
            if (m_opt->wantsNoteKeys()) { m_opt->onNoteKey(off); return; }
            int id = m_keyScan ? m_keyScan : (0x1000 + vkCode);
            int idx = (m_tracker.getOctave() - 1) * 12 + off; // 0 = C-1
            if (editDigit0) m_tracker.inputNoteKey(off);
            liveNoteOn(id, idx);
            return;
        }
    }
}

void PT4UI::openFileDialog(HWND hwnd) {
    char szFile[MAX_PATH] = "";
    OPENFILENAMEA ofn;
    std::memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = hwnd;
    ofn.lpstrFilter = "All Songs (*.mod;*.xmod;*.xm;*.s3m;*.it;*.mid)\0*.mod;*.xmod;*.xm;*.s3m;*.it;*.mid;*.midi\0ProTracker MOD (*.mod)\0*.mod\0Extended XMOD (*.xmod)\0*.xmod\0XM XM (*.xm)\0*.xm\0Scream Tracker S3M (*.s3m)\0*.s3m\0Impulse Tracker IT (*.it)\0*.it\0MIDI Files (*.mid)\0*.mid;*.midi\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = sizeof(szFile);
    ofn.lpstrInitialDir = m_defaultModPath.empty() ? NULL : m_defaultModPath.c_str();
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;

    if (GetOpenFileNameA(&ofn)) {
        loadAnySongFile(szFile);
    }
}

bool PT4UI::loadSampleFromFile(const std::string& filepath) {
    FILE* fp = fopen(filepath.c_str(), "rb");
    if (!fp) {
        setStatusMessage("SAMPLE OPEN ERROR");
        return false;
    }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 32 * 1024 * 1024) {
        fclose(fp);
        setStatusMessage("SAMPLE SIZE ERROR");
        return false;
    }
    std::vector<uint8_t> raw((size_t)sz);
    if (fread(raw.data(), 1, (size_t)sz, fp) != (size_t)sz) {
        fclose(fp);
        setStatusMessage("SAMPLE READ ERROR");
        return false;
    }
    fclose(fp);

    auto readU16BE = [&](size_t off) -> uint16_t {
        return (uint16_t)(((uint16_t)raw[off] << 8) | raw[off + 1]);
    };
    auto readU32BE = [&](size_t off) -> uint32_t {
        return ((uint32_t)raw[off] << 24) | ((uint32_t)raw[off + 1] << 16) |
               ((uint32_t)raw[off + 2] << 8) | (uint32_t)raw[off + 3];
    };
    auto readU16LE = [&](size_t off) -> uint16_t {
        return (uint16_t)(raw[off] | ((uint16_t)raw[off + 1] << 8));
    };
    auto readU32LE = [&](size_t off) -> uint32_t {
        return (uint32_t)raw[off] | ((uint32_t)raw[off + 1] << 8) |
               ((uint32_t)raw[off + 2] << 16) | ((uint32_t)raw[off + 3] << 24);
    };

    std::vector<int8_t> pcm;
    uint32_t loopStart = 0;
    uint32_t loopLength = 2;
    int volume = 64;
    std::string parsedName;

    // 1. Amiga IFF / 8SVX / 16SV ("FORM" ... "8SVX" / "16SV")
    if (raw.size() >= 12 && std::memcmp(raw.data(), "FORM", 4) == 0 &&
        (std::memcmp(raw.data() + 8, "8SVX", 4) == 0 ||
         std::memcmp(raw.data() + 8, "16SV", 4) == 0)) {
        bool is16SV = (std::memcmp(raw.data() + 8, "16SV", 4) == 0);
        uint32_t oneShotSamples = 0;
        uint32_t repeatSamples = 0;
        uint8_t compression = 0;
        uint8_t ctOctave = 1;
        uint32_t chanMask = 0;
        bool hasVhdr = false;
        size_t bodyOff = 0, bodySize = 0;

        size_t pos = 12;
        while (pos + 8 <= raw.size()) {
            uint32_t chunkSize = readU32BE(pos + 4);
            size_t dataPos = pos + 8;
            size_t safeSize = std::min((size_t)chunkSize, raw.size() - dataPos);

            if (std::memcmp(raw.data() + pos, "VHDR", 4) == 0 && safeSize >= 20) {
                oneShotSamples = readU32BE(dataPos + 0);
                repeatSamples  = readU32BE(dataPos + 4);
                ctOctave       = raw[dataPos + 14];
                compression    = raw[dataPos + 15];
                uint32_t vol16 = readU32BE(dataPos + 16);
                volume = std::clamp((int)((vol16 * 64 + 32768) >> 16), 0, 64);
                if (volume == 0 && vol16 == 0) volume = 64;
                hasVhdr = true;
            } else if (std::memcmp(raw.data() + pos, "CHAN", 4) == 0 && safeSize >= 4) {
                chanMask = readU32BE(dataPos);
            } else if (std::memcmp(raw.data() + pos, "NAME", 4) == 0 && safeSize > 0) {
                parsedName.assign((const char*)(raw.data() + dataPos), safeSize);
            } else if (std::memcmp(raw.data() + pos, "BODY", 4) == 0) {
                bodyOff = dataPos;
                bodySize = safeSize;
            }

            size_t step = 8 + (size_t)chunkSize + (chunkSize & 1U);
            if (step < 8) break;
            pos += step;
        }

        if (bodySize == 0) {
            setStatusMessage("IFF BODY MISSING");
            return false;
        }

        if (is16SV && compression == 0) {
            size_t frames = bodySize / 2;
            pcm.resize(frames);
            for (size_t i = 0; i < frames; ++i) {
                int16_t s16 = (int16_t)readU16BE(bodyOff + i * 2);
                pcm[i] = (int8_t)(s16 >> 8);
            }
        } else if (compression == 0) {
            if (chanMask == 6 && bodySize >= 2) {
                size_t half = bodySize / 2;
                pcm.resize(half);
                for (size_t i = 0; i < half; ++i) {
                    int l = (int8_t)raw[bodyOff + i];
                    int r = (int8_t)raw[bodyOff + half + i];
                    pcm[i] = (int8_t)((l + r) / 2);
                }
            } else {
                size_t useLen = bodySize;
                if (hasVhdr && ctOctave > 1 && (oneShotSamples + repeatSamples) > 0 &&
                    (size_t)(oneShotSamples + repeatSamples) < bodySize) {
                    useLen = (size_t)(oneShotSamples + repeatSamples);
                }
                pcm.resize(useLen);
                std::memcpy(pcm.data(), raw.data() + bodyOff, useLen);
            }
        } else if (compression == 1 && bodySize >= 2) {
            // Amiga 8SVX Fibonacci Delta compression
            static const int8_t kFib[16] = {-34,-21,-13,-8,-5,-3,-2,-1,0,1,2,3,5,8,13,21};
            int cur = (int8_t)raw[bodyOff + 1];
            pcm.reserve((bodySize - 2) * 2 + 1);
            pcm.push_back((int8_t)cur);
            for (size_t i = 2; i < bodySize; ++i) {
                uint8_t b = raw[bodyOff + i];
                cur = std::clamp(cur + kFib[(b >> 4) & 0x0F], -128, 127);
                pcm.push_back((int8_t)cur);
                cur = std::clamp(cur + kFib[b & 0x0F], -128, 127);
                pcm.push_back((int8_t)cur);
            }
        } else if (compression == 2 && bodySize >= 2) {
            // Amiga 8SVX Exponential Delta compression
            static const int8_t kExp[16] = {-128,-64,-32,-16,-8,-4,-2,-1,0,1,2,4,8,16,32,64};
            int cur = (int8_t)raw[bodyOff + 1];
            pcm.reserve((bodySize - 2) * 2 + 1);
            pcm.push_back((int8_t)cur);
            for (size_t i = 2; i < bodySize; ++i) {
                uint8_t b = raw[bodyOff + i];
                cur = std::clamp(cur + kExp[(b >> 4) & 0x0F], -128, 127);
                pcm.push_back((int8_t)cur);
                cur = std::clamp(cur + kExp[b & 0x0F], -128, 127);
                pcm.push_back((int8_t)cur);
            }
        } else {
            setStatusMessage("UNSUPPORTED IFF COMP");
            return false;
        }

        if (hasVhdr && repeatSamples > 2 && (size_t)(oneShotSamples + repeatSamples) <= pcm.size()) {
            loopStart = oneShotSamples & ~1U;
            loopLength = repeatSamples & ~1U;
            if (loopLength < 2) loopLength = 2;
        }
    }
    // 2. RIFF / WAVE ("RIFF" ... "WAVE")
    else if (raw.size() >= 12 && std::memcmp(raw.data(), "RIFF", 4) == 0 &&
             std::memcmp(raw.data() + 8, "WAVE", 4) == 0) {
        uint16_t audioFmt = 0, numCh = 0, bitsPerSample = 0;
        bool hasFmt = false;
        size_t dataOff = 0, dataSize = 0;

        size_t pos = 12;
        while (pos + 8 <= raw.size()) {
            uint32_t chunkSize = readU32LE(pos + 4);
            size_t dataPos = pos + 8;
            size_t safeSize = std::min((size_t)chunkSize, raw.size() - dataPos);

            if (std::memcmp(raw.data() + pos, "fmt ", 4) == 0 && safeSize >= 16) {
                audioFmt      = readU16LE(dataPos + 0);
                numCh         = readU16LE(dataPos + 2);
                bitsPerSample = readU16LE(dataPos + 14);
                hasFmt = true;
            } else if (std::memcmp(raw.data() + pos, "data", 4) == 0) {
                dataOff = dataPos;
                dataSize = safeSize;
            } else if (std::memcmp(raw.data() + pos, "smpl", 4) == 0 && safeSize >= 60) {
                uint32_t numLoops = readU32LE(dataPos + 28);
                if (numLoops > 0) {
                    uint32_t ls = readU32LE(dataPos + 36 + 8);
                    uint32_t le = readU32LE(dataPos + 36 + 12);
                    if (le > ls + 2) {
                        loopStart = ls & ~1U;
                        loopLength = (le - ls) & ~1U;
                    }
                }
            }

            size_t step = 8 + (size_t)chunkSize + (chunkSize & 1U);
            if (step < 8) break;
            pos += step;
        }

        if (!hasFmt || dataSize == 0 || numCh == 0 || (audioFmt != 1 && audioFmt != 3)) {
            setStatusMessage("UNSUPPORTED WAV");
            return false;
        }

        size_t bytesPerSample = bitsPerSample / 8;
        size_t frameBytes = bytesPerSample * numCh;
        if (bytesPerSample == 0 || frameBytes == 0) {
            setStatusMessage("WAV FORMAT ERROR");
            return false;
        }
        size_t numFrames = dataSize / frameBytes;
        pcm.resize(numFrames);

        for (size_t f = 0; f < numFrames; ++f) {
            double sum = 0.0;
            for (uint16_t ch = 0; ch < numCh; ++ch) {
                size_t off = dataOff + f * frameBytes + ch * bytesPerSample;
                double s = 0.0;
                if (audioFmt == 1 && bitsPerSample == 8) {
                    s = ((int)raw[off] - 128) / 128.0;
                } else if (audioFmt == 1 && bitsPerSample == 16) {
                    int16_t v = (int16_t)readU16LE(off);
                    s = v / 32768.0;
                } else if (audioFmt == 1 && bitsPerSample == 24) {
                    int32_t v = (int32_t)(raw[off] | (raw[off + 1] << 8) | ((int8_t)raw[off + 2] << 16));
                    s = v / 8388608.0;
                } else if (audioFmt == 1 && bitsPerSample == 32) {
                    int32_t v = (int32_t)readU32LE(off);
                    s = v / 2147483648.0;
                } else if (audioFmt == 3 && bitsPerSample == 32) {
                    float fv = 0.0f;
                    std::memcpy(&fv, raw.data() + off, 4);
                    s = std::clamp((double)fv, -1.0, 1.0);
                }
                sum += s;
            }
            int v8 = (int)std::lround((sum / numCh) * 127.0);
            pcm[f] = (int8_t)std::clamp(v8, -128, 127);
        }
    }
    // 3. AIFF / AIFC ("FORM" ... "AIFF" / "AIFC")
    else if (raw.size() >= 12 && std::memcmp(raw.data(), "FORM", 4) == 0 &&
             (std::memcmp(raw.data() + 8, "AIFF", 4) == 0 || std::memcmp(raw.data() + 8, "AIFC", 4) == 0)) {
        uint16_t numCh = 0, sampleSize = 0;
        uint32_t numFrames = 0;
        bool hasComm = false;
        size_t ssndOff = 0, ssndSize = 0;

        size_t pos = 12;
        while (pos + 8 <= raw.size()) {
            uint32_t chunkSize = readU32BE(pos + 4);
            size_t dataPos = pos + 8;
            size_t safeSize = std::min((size_t)chunkSize, raw.size() - dataPos);

            if (std::memcmp(raw.data() + pos, "COMM", 4) == 0 && safeSize >= 18) {
                numCh      = readU16BE(dataPos + 0);
                numFrames  = readU32BE(dataPos + 2);
                sampleSize = readU16BE(dataPos + 6);
                hasComm = true;
            } else if (std::memcmp(raw.data() + pos, "SSND", 4) == 0 && safeSize >= 8) {
                uint32_t offset = readU32BE(dataPos + 0);
                if (8 + offset < safeSize) {
                    ssndOff = dataPos + 8 + offset;
                    ssndSize = safeSize - 8 - offset;
                }
            }

            size_t step = 8 + (size_t)chunkSize + (chunkSize & 1U);
            if (step < 8) break;
            pos += step;
        }

        size_t bytesPerSample = (sampleSize + 7) / 8;
        if (!hasComm || ssndSize == 0 || numCh == 0 || bytesPerSample == 0) {
            setStatusMessage("UNSUPPORTED AIFF");
            return false;
        }
        size_t frameBytes = bytesPerSample * numCh;
        size_t availFrames = std::min((size_t)numFrames, ssndSize / frameBytes);
        pcm.resize(availFrames);

        for (size_t f = 0; f < availFrames; ++f) {
            double sum = 0.0;
            for (uint16_t ch = 0; ch < numCh; ++ch) {
                size_t off = ssndOff + f * frameBytes + ch * bytesPerSample;
                double s = 0.0;
                if (bytesPerSample == 1) {
                    s = ((int8_t)raw[off]) / 128.0;
                } else if (bytesPerSample == 2) {
                    int16_t v = (int16_t)readU16BE(off);
                    s = v / 32768.0;
                } else if (bytesPerSample == 3) {
                    int32_t v = (int32_t)(((int8_t)raw[off] << 16) | (raw[off + 1] << 8) | raw[off + 2]);
                    s = v / 8388608.0;
                } else if (bytesPerSample == 4) {
                    int32_t v = (int32_t)readU32BE(off);
                    s = v / 2147483648.0;
                }
                sum += s;
            }
            int v8 = (int)std::lround((sum / numCh) * 127.0);
            pcm[f] = (int8_t)std::clamp(v8, -128, 127);
        }
    }
    // 4. Raw Amiga signed 8-bit PCM (.raw / .smp)
    else {
        pcm.resize(raw.size());
        for (size_t i = 0; i < raw.size(); ++i) {
            pcm[i] = (int8_t)raw[i];
        }
    }

    if (pcm.empty()) {
        setStatusMessage("EMPTY SAMPLE");
        return false;
    }

    // Amiga ProTracker samples have even byte lengths
    if (pcm.size() & 1U) {
        pcm.push_back(0);
    }

    PT4Sample& smp = m_tracker.getSelectedSample();
    smp.pcmData = std::move(pcm);
    smp.length = (uint32_t)smp.pcmData.size();
    smp.loopStart = (loopStart < smp.length) ? loopStart : 0;
    smp.loopLength = (loopStart + loopLength <= smp.length && loopLength >= 2) ? loopLength : 2;
    smp.volume = (uint8_t)volume;
    smp.finetune = 0;

    std::string dispName = parsedName;
    if (dispName.empty()) {
        dispName = fs::path(filepath).filename().string();
    }
    std::memset(smp.name, 0, sizeof(smp.name));
    std::strncpy(smp.name, dispName.c_str(), sizeof(smp.name) - 1);

    m_samplerDispOffset = 0;
    m_samplerDispLength = smp.length;
    m_samplerSelStart = 0;
    m_samplerSelEnd = 0;
    m_samplerCursorPos = 0;

    setStatusMessage("SAMPLE LOADED");
    return true;
}

void PT4UI::loadSampleFileDialog() {
    char szFile[MAX_PATH] = "";
    OPENFILENAMEA ofn;
    std::memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = GetActiveWindow();
    ofn.lpstrFilter = "All Sample Files (*.*)\0*.*\0Audio Samples (*.iff;*.8svx;*.wav;*.aif;*.aiff;*.smp;*.raw)\0*.iff;*.8svx;*.wav;*.aif;*.aiff;*.smp;*.raw\0";
    ofn.lpstrFile = szFile;
    ofn.nMaxFile = sizeof(szFile);
    ofn.lpstrInitialDir = m_defaultSmpPath.empty() ? NULL : m_defaultSmpPath.c_str();
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST;

    if (GetOpenFileNameA(&ofn)) {
        loadSampleFromFile(szFile);
    }
}
