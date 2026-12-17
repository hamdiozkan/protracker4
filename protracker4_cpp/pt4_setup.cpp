#include "pt4_setup.h"
#include "pt4_types.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <algorithm>

static const char* const kOnOff[] = { "OFF", "ON" };
static const char* const kKeyb[] = { "USA", "GER", "EXT" };
static const char* const kVu[] = { "None", "Fake", "Real" };
static const char* const kScope[] = { "    NONE", "STANDARD", "   SOLID", "   LINES", "    2WAY", "  2WAY-S" };
static const char* const kFont[] = { "TOPAZ", "POTNOODL", "BOLD" };
static const char* const kPack[] = { "PP20", "XPK" };
static const char* const kPpEff[] = { "FAST", "MEDIUM", "GOOD", "BETTER", "BEST" };
static const char* const kXpk[] = { "BLZW", "CBR0", "CRM2", "CRMS", "DMCB", "DUKE", "FAST", "FEAL", "FRLE", "GZIP", "HFMN", "HUFF",
                                    "ILBM", "LHLB", "LZRW", "NUKE", "PASH", "PPMQ", "PWPK", "RAKE", "RDCN", "RLEN", "SHRI", "SQSH", "SMPL", "ZIP", "LIN1", "NONE" };
static const char* const kAspect[] = { "1X (PIXEL PERFECT)", "ASPECT CORRECT", "STRETCH TO WINDOW" };
static const char* const kFps[] = { "AUTO", "60", "50", "30" };
static const char* const kNtsc[] = { "PAL", "NTSC" };

const char* PT4Setup::scopeName(int m) { return kScope[(m < 0 || m > 5) ? 1 : m]; }

void PT4Setup::applyFlatNames(bool flats) {
    pt4_build_note_names(flats);
}

PT4Setup::PT4Setup(PT4Graphics& gfx, PT4Tracker& tracker, PT4SetupHost host)
    : m_gfx(gfx), m_tr(tracker), m_host(std::move(host)) {
    reset();
}

void PT4Setup::reset() {
    dmaWait = 0; plstSpeed = 0; raster = false; lchars = false; notesExt = false; pattern100 = false;
    keyb = 0; flats = false; split = false; transDel = false; vuMeter = 1; blankZero = false; showDec = false;
    scope = 1; softInt = false; loadKeep = false; tuneNote = 24; tuneVol = 64; cfgSlot = 0;
    std::memset(tune, 0, sizeof(tune));
    xeff = 0;
    design = 0; ntsc = 0; laced = 0; aspect = 0; fps = 0; rows = 0; rtgMode = 0;
    noMod = noDate = undynIff = undynMod = false;
    pack = 0; xpk = 0; ppEff = 2; font = 0;
    override_ = false; noSamples = false; showDirs = true; loadLoop = true;
    autoDir = false; autoExit = false; multiCache = false; cutToBuff = true;
    prtField = "SONG.TXT";
    applyFlatNames(false);
}

// ---------------------------------------------------------------------------------------------
// persistence: "key value" lines
// ---------------------------------------------------------------------------------------------
template <class F>
static void visitSettings(PT4Setup& s, F&& f) {
    auto fb = [&](const char* k, bool& v) { int t = v ? 1 : 0; f(k, t); v = (t != 0); };
    f("dmaWait", s.dmaWait); f("plstSpeed", s.plstSpeed); fb("raster", s.raster); fb("lchars", s.lchars);
    fb("notesExt", s.notesExt); fb("pattern100", s.pattern100); f("keyb", s.keyb); fb("flats", s.flats);
    fb("split", s.split); fb("transDel", s.transDel); f("vuMeter", s.vuMeter); fb("blankZero", s.blankZero);
    fb("showDec", s.showDec); f("scope", s.scope); fb("softInt", s.softInt); fb("loadKeep", s.loadKeep);
    f("tuneNote", s.tuneNote); f("tuneVol", s.tuneVol); f("xeff", s.xeff);
    f("design", s.design); f("ntsc", s.ntsc); f("laced", s.laced); f("aspect", s.aspect); f("fps", s.fps); f("rows", s.rows);
    fb("noMod", s.noMod); fb("noDate", s.noDate); fb("undynIff", s.undynIff); fb("undynMod", s.undynMod);
    f("pack", s.pack); f("xpk", s.xpk); f("ppEff", s.ppEff); f("font", s.font);
    fb("override", s.override_); fb("noSamples", s.noSamples); fb("showDirs", s.showDirs); fb("loadLoop", s.loadLoop);
    fb("autoDir", s.autoDir); fb("autoExit", s.autoExit); fb("multiCache", s.multiCache); fb("cutToBuff", s.cutToBuff);
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 3; ++c) {
            char k[16]; std::snprintf(k, sizeof(k), "tune%d%d", r, c);
            int t = s.tune[r][c]; f(k, t); s.tune[r][c] = (uint8_t)t;
        }
}

bool PT4Setup::save(const std::string& path) const {
    FILE* fp = fopen(path.c_str(), "wb");
    if (!fp) return false;
    visitSettings(const_cast<PT4Setup&>(*this), [&](const char* k, int& v) { fprintf(fp, "%s %d\n", k, v); });
    fprintf(fp, "prtField %s\n", prtField.c_str());
    fclose(fp);
    return true;
}

bool PT4Setup::load(const std::string& path) {
    FILE* fp = fopen(path.c_str(), "rb");
    if (!fp) return false;
    char line[256];
    std::vector<std::pair<std::string, std::string>> kv;
    while (fgets(line, sizeof(line), fp)) {
        std::string l(line);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        size_t sp = l.find(' ');
        if (sp == std::string::npos) continue;
        kv.emplace_back(l.substr(0, sp), l.substr(sp + 1));
    }
    fclose(fp);
    visitSettings(*this, [&](const char* k, int& v) {
        for (auto& p : kv) if (p.first == k) { v = atoi(p.second.c_str()); break; }
    });
    for (auto& p : kv) if (p.first == "prtField" && !p.second.empty()) prtField = p.second;
    dmaWait = std::clamp(dmaWait, 0, 9999); plstSpeed = std::clamp(plstSpeed, 0, 9999);
    keyb = std::clamp(keyb, 0, 2); vuMeter = std::clamp(vuMeter, 0, 2); scope = std::clamp(scope, 0, 5);
    tuneNote = std::clamp(tuneNote, 0, 35); tuneVol = std::clamp(tuneVol, 0, 64); xeff = std::clamp(xeff, 0, 100);
    xpk = std::clamp(xpk, 0, 27); pack = std::clamp(pack, 0, 1); ppEff = std::clamp(ppEff, 0, 4); font = std::clamp(font, 0, 2);
    aspect = std::clamp(aspect, 0, 2); fps = std::clamp(fps, 0, 3); design = std::clamp(design, 0, 1);
    ntsc = std::clamp(ntsc, 0, 1); laced = std::clamp(laced, 0, 1); rows = std::clamp(rows, 0, 3);
    for (int r = 0; r < 4; ++r) { tune[r][0] = std::min<int>(tune[r][0], 31); tune[r][1] = std::min<int>(tune[r][1], 35); tune[r][2] = std::min<int>(tune[r][2], 35); }
    applyFlatNames(flats);
    return true;
}

// ---------------------------------------------------------------------------------------------
// keyboard split table
// ---------------------------------------------------------------------------------------------
bool PT4Setup::mapNote(int note, int& sample, int& outNote) const {
    if (!split || note < PT4_NOTE_C1 || note > PT4_NOTE_B3) return false;
    bool any = false;
    for (int r = 0; r < 4; ++r) if (tune[r][0] > 0) any = true;
    if (!any) return false;
    int mapS[36] = {}, mapN[36] = {};
    bool used[4] = {};
    for (int pass = 0; pass < 4; ++pass) {
        int best = -1;
        for (int r = 0; r < 4; ++r)
            if (!used[r] && (best < 0 || tune[r][1] < tune[best][1])) best = r;
        used[best] = true;
        if (tune[best][0] == 0) continue;
        int n = tune[best][2];
        for (int k = tune[best][1]; k < 36; ++k) {
            mapS[k] = tune[best][0]; mapN[k] = n;
            if (n < 35) ++n;
        }
    }
    int k = note - PT4_NOTE_C1;
    if (mapS[k] == 0) return false;
    sample = mapS[k];
    outNote = mapN[k] + PT4_NOTE_C1;
    return true;
}

// ---------------------------------------------------------------------------------------------
// hit test and clicks
// ---------------------------------------------------------------------------------------------
int PT4Setup::hit(int page, int x, int y, bool& rep) const {
    const PT4SetupGad* t = page ? pt4_setup_gads2 : pt4_setup_gads1;
    int n = page ? pt4_setup_gads2_n : pt4_setup_gads1_n;
    for (int i = 0; i < n; ++i)
        if (x >= t[i].x1 && x <= t[i].x2 && y >= t[i].y1 && y <= t[i].y2) { rep = t[i].rep != 0; return t[i].id; }
    return 0;
}

void PT4Setup::toggle(bool& b, const char* name) {
    b = !b;
    say(std::string(name) + ": " + (b ? "ON" : "OFF"));
}

void PT4Setup::cycle(int& v, int n, bool right, const char* name, const char* const* names) {
    v = right ? (v + n - 1) % n : (v + 1) % n;
    std::string s = name;
    if (names) { s += ": "; s += names[v]; }
    say(s);
}

void PT4Setup::tuneClick(int x, int y) {
    int row = std::clamp((y - 11) / 11, 0, 3);
    int col = (x < 348) ? 0 : (x < 388 ? 1 : 2);
    char title[48];
    if (!m_host.prompt) return;
    if (col == 0) {
        m_host.prompt("SPLIT SAMPLE (0 = OFF)", std::to_string(tune[row][0]), 2, true, [this, row](const std::string& t) {
            int v = std::clamp(atoi(t.c_str()), 0, 31); tune[row][0] = (uint8_t)v;
        });
    } else {
        std::snprintf(title, sizeof(title), col == 1 ? "SPLIT FROM KEY (C-1 OR 1..36)" : "PLAY NOTE (C-1 OR 1..36)");
        m_host.prompt(title, pt4_note_names[tune[row][col] + PT4_NOTE_C1], 3, false, [this, row, col](const std::string& t) {
            int v = -1;
            if (!t.empty() && isdigit((unsigned char)t[0])) v = atoi(t.c_str()) - 1;
            else {
                std::string u = t;
                for (auto& ch : u) ch = (char)toupper((unsigned char)ch);
                for (int n = PT4_NOTE_C1; n <= PT4_NOTE_B3; ++n) {
                    std::string nm = pt4_note_names[n];
                    for (auto& ch : nm) ch = (char)toupper((unsigned char)ch);
                    std::string nm2 = nm; if (nm2[1] == '-') nm2.erase(1, 1);
                    std::string u2 = u; if (u2.size() == 3 && u2[1] == '-') u2.erase(1, 1);
                    if (nm == u || nm2 == u2) { v = n - PT4_NOTE_C1; break; }
                }
            }
            if (v >= 0 && v <= 35) tune[row][col] = (uint8_t)v;
        });
    }
}

bool PT4Setup::click(int page, int id, bool right, int x, int y) {
    int d = right ? -1 : 1;
    if (page == 0) {
        switch (id) {
            case 0x04:
                if (m_host.prompt) m_host.prompt("CONFIG SLOT (0-99)", std::to_string(cfgSlot), 2, true, [this](const std::string& t) { cfgSlot = std::clamp(atoi(t.c_str()), 0, 99); });
                return true;
            case 0x0e: dmaWait = std::max(0, ((dmaWait + 1) / 10 - 1) * 10); return true;
            case 0x0f: dmaWait = std::min(9999, dmaWait + 10); return true;
            case 0x10: plstSpeed = std::max(0, ((plstSpeed + 1) / 10 - 1) * 10); return true;
            case 0x11: plstSpeed = std::min(9999, plstSpeed + 10); return true;
            case 0x12: toggle(raster, "RASTER"); return true;
            case 0x89: toggle(lchars, "LCHARS"); return true;
            case 0xb3: toggle(notesExt, "EXTENDED NOTES"); if (m_host.changed) m_host.changed(); return true;
            case 0x1a:
                if (m_host.confirm) m_host.confirm("CLEAR SPLIT TABLE?", [this](bool ok) { if (ok) { std::memset(tune, 0, sizeof(tune)); say("SPLIT TABLE CLEARED"); } });
                return true;
            case 0x1b: tuneClick(x, y); return true;
            case 0x50: return true;
            case 0x51: tuneNote = (tuneNote + d + 36) % 36; say(std::string("TUNE NOTE: ") + pt4_note_names[tuneNote + PT4_NOTE_C1]); return true;
            case 0x52:
                if (m_host.prompt) m_host.prompt("TUNE VOLUME (0-64)", std::to_string(tuneVol), 2, true, [this](const std::string& t) { tuneVol = std::clamp(atoi(t.c_str()), 0, 64); });
                return true;
            case 0x53: stepNum(tuneVol, 1, 64); return true;
            case 0x54: stepNum(tuneVol, -1, 64); return true;
            case 0x76: stepNum(xeff, 1, 100); return true;
            case 0x86: stepNum(xeff, -1, 100); return true;
            case 0x83:
                say("PATTERN LENGTH: 64 ROWS (MOD FORMAT)");
                return true;
            case 0x80: cycle(keyb, 3, right, "KEYBOARD", kKeyb); return true;
            case 0x2b:
                flats = !flats; applyFlatNames(flats);
                say(flats ? "ACCIDENTAL: FLATS" : "ACCIDENTAL: SHARPS");
                if (m_host.changed) m_host.changed();
                return true;
            case 0x64: toggle(split, "SPLIT"); return true;
            case 0x65: toggle(transDel, "TRANSDEL"); return true;
            case 0x2f: cycle(vuMeter, 3, right, "VUMETER", kVu); return true;
            case 0x67: toggle(blankZero, "BLANKZERO"); if (m_host.changed) m_host.changed(); return true;
            case 0x68: toggle(showDec, "SHOWDEC"); if (m_host.changed) m_host.changed(); return true;
            case 0x66: cycle(scope, 6, right, "SCOPE"); if (m_host.changed) m_host.changed(); return true;
            case 0x84: toggle(softInt, "SOFTINT"); return true;
            case 0xb6: loadKeep = !loadKeep; say(loadKeep ? "4CH MODS: LOAD INTO 8CHN" : "4CH MODS: SWITCH TO 4CHN"); return true;
            case 0xa2:
            case 0xa5:
                if (m_host.selectAudioDriver) m_host.selectAudioDriver();
                else say("OUTPUT: WIN32 WAVEOUT");
                return true;
            case 0xb4: case 0xb5: say("MIDI IN: NOT AVAILABLE"); return true;
            case 0xb7: say("AHI FILTER: ONLY WITH AHI"); return true;
            case 0xa3: case 0xa4: say("MIX RATE: FIXED 48000 HZ"); return true;
            default: return false;
        }
    }
    switch (id) {
        case 0xaa: rtgMode = (rtgMode + 1) % 2; say(rtgMode ? "RTG: FULL SPEED REDRAW" : "RTG: GDI SOFTWARE BLIT"); return true;
        case 0xab: say("SCREENMODE: " + (m_host.sysInfo ? m_host.sysInfo(10) : std::string("WINDOW"))); return true;
        case 0xac: case 0xad: cycle(aspect, 3, id == 0xad, "ASPECT", kAspect); if (m_host.changed) m_host.changed(); return true;
        case 0xae: fps = (fps + 1) % 4; say(std::string("FPS: ") + kFps[fps]); return true;
        case 0xaf: fps = (fps + 3) % 4; say(std::string("FPS: ") + kFps[fps]); return true;
        case 0xb1: rows = (rows + 1) % 4; return true;
        case 0xb2: rows = (rows + 3) % 4; return true;
        case 0x6a: ntsc = !ntsc; say(std::string("VIDEO: ") + kNtsc[ntsc]); return true;
        case 0x6b: laced = !laced; say(laced ? "LACED: ON" : "LACED: OFF"); return true;
        case 0xb0: design = !design; say(design ? "DESIGN: OLD COLORS" : "DESIGN: 4.1 COLORS"); return true;
        case 0x81: toggle(noMod, "NO.MOD"); return true;
        case 0x82: toggle(noDate, "NO DATE"); return true;
        case 0x78: cycle(pack, 2, right, "PACK", kPack); return true;
        case 0x77: cycle(xpk, 28, right, "XPK", kXpk); return true;
        case 0x2e: cycle(ppEff, 5, right, "PP EFFICIENCY", kPpEff); return true;
        case 0x6c: toggle(undynIff, "UNDYN IFF"); return true;
        case 0x6d: toggle(undynMod, "UNDYN MOD"); return true;
        case 0x8a: cycle(font, 3, right, "FONT", kFont); if (m_host.changed) m_host.changed(); return true;
        case 0x6e: toggle(override_, "OVERRIDE"); return true;
        case 0x6f: toggle(noSamples, "NOSAMPLES"); if (m_host.changed) m_host.changed(); return true;
        case 0x70: toggle(showDirs, "SHOW DIRS"); if (m_host.changed) m_host.changed(); return true;
        case 0x71: toggle(loadLoop, "LOAD LOOP"); return true;
        case 0x72: toggle(autoDir, "AUTODIR"); return true;
        case 0x73: toggle(autoExit, "AUTOEXIT"); return true;
        case 0x74: toggle(multiCache, "MULTICACHE"); return true;
        case 0x75: toggle(cutToBuff, "CUTTOBUFF"); return true;
        case 0x2c: if (m_host.printSong) m_host.printSong(); return true;
        case 0x2d:
            if (m_host.prompt) m_host.prompt("PRINT TO FILE", prtField, 12, false, [this](const std::string& t) { if (!t.empty()) prtField = t; });
            return true;
        default: return false;
    }
}

// ---------------------------------------------------------------------------------------------
// drawing
// ---------------------------------------------------------------------------------------------
void PT4Setup::txt(const PT4SetupPos& p, const std::string& s) {
    char buf[64];
    int n = std::min(p.n, 60);
    std::snprintf(buf, sizeof(buf), "%-*.*s", n, n, s.c_str());
    m_gfx.drawText(p.x, p.y, buf, m_gfx.getPaletteColor(3));
}

void PT4Setup::render(int page) {
    char b[48];
    auto onoff = [](bool v) { return std::string(v ? "ON" : "OFF"); };
    if (page == 0) {
        std::snprintf(b, sizeof(b), "%02d", cfgSlot);
        m_gfx.drawText(88, 25, b, m_gfx.getPaletteColor(3));
        std::snprintf(b, sizeof(b), "%4d", dmaWait);   m_gfx.drawText(160, 36, b, m_gfx.getPaletteColor(3));
        std::snprintf(b, sizeof(b), "%4d", plstSpeed); m_gfx.drawText(256, 36, b, m_gfx.getPaletteColor(3));
        txt(pt4_sv_notes, notesExt ? "EXT" : "STD");
        txt({ 192, 91, 3 }, onoff(raster));
        txt({ 192, 102, 3 }, onoff(lchars));
        txt(pt4_sv_pattern, pattern100 ? "100" : "64");
        txt(pt4_sv_keyb, kKeyb[keyb]);
        txt(pt4_sv_accidental, flats ? "b" : "#");
        txt(pt4_sv_split, onoff(split));
        txt(pt4_sv_transdel, onoff(transDel));
        txt(pt4_sv_vumeter, kVu[vuMeter]);
        txt(pt4_sv_blankzero, onoff(blankZero));
        txt(pt4_sv_showdec, onoff(showDec));
        txt(pt4_sv_scopeval, kScope[scope]);
        txt(pt4_sv_softint, onoff(softInt));
        txt(pt4_sv_onload, loadKeep ? "KEEP" : "AUTO");
        txt(pt4_sv_midi, "OFF");
        txt(pt4_sv_ahiflt, "N/A");
        txt(pt4_sv_ahimode, m_host.audioModeName ? m_host.audioModeName() : std::string("WAVEOUT"));
        // tune table
        for (int r = 0; r < 4; ++r) {
            int y = 14 + r * 11;
            std::snprintf(b, sizeof(b), "%02d", tune[r][0]);
            m_gfx.drawText(324, y, b, m_gfx.getPaletteColor(3));
            m_gfx.drawText(352, y, pt4_note_names[tune[r][1] + PT4_NOTE_C1], m_gfx.getPaletteColor(3));
            m_gfx.drawText(392, y, pt4_note_names[tune[r][2] + PT4_NOTE_C1], m_gfx.getPaletteColor(3));
        }
        m_gfx.drawText(284, 14, pt4_note_names[tuneNote + PT4_NOTE_C1], m_gfx.getPaletteColor(3));
        std::snprintf(b, sizeof(b), "%02d", tuneVol);
        m_gfx.drawText(276, 25, b, m_gfx.getPaletteColor(3));
        std::snprintf(b, sizeof(b), "%3d", xeff);
        m_gfx.drawText(264, 113, b, m_gfx.getPaletteColor(3));
        return;
    }
    auto si = [&](int k) { return m_host.sysInfo ? m_host.sysInfo(k) : std::string(); };
    txt(pt4_sv_cpu, si(0)); txt(pt4_sv_fpu, si(1)); txt(pt4_sv_kick, si(2)); txt(pt4_sv_os, si(3));
    txt(pt4_sv_chip, si(4)); txt(pt4_sv_fast, si(5)); txt(pt4_sv_ahi, si(6)); txt(pt4_sv_rtgcard, si(7)); txt(pt4_sv_mixer, si(8));
    txt(pt4_sv_rtg, si(9)); txt(pt4_sv_screenmode, si(10)); txt(pt4_sv_scale, kAspect[aspect]);
    txt(pt4_sv_fps, kFps[fps]);
    std::snprintf(b, sizeof(b), "%d", 64 + rows * 16);
    txt(pt4_sv_rows, b);
    txt(pt4_sv_ntsc, ntsc ? "ON" : "OFF"); txt(pt4_sv_laced, onoff(laced)); txt(pt4_sv_design, design ? "OLD" : "4.1");
    txt(pt4_sv_stat_snd, si(12)); txt(pt4_sv_stat_mix, si(13)); txt(pt4_sv_stat_gfx, si(14)); txt(pt4_sv_hint, si(15));
    txt(pt4_sv_nomod, onoff(noMod)); txt(pt4_sv_nodate, onoff(noDate)); txt(pt4_sv_pack, kPack[pack]); txt(pt4_sv_xpk, kXpk[xpk]);
    txt(pt4_sv_ppeff, kPpEff[ppEff]); txt(pt4_sv_undyniff, onoff(undynIff)); txt(pt4_sv_undynmod, onoff(undynMod));
    txt(pt4_sv_font, kFont[font]);
    txt(pt4_sv_override, onoff(override_)); txt(pt4_sv_nosamples, onoff(noSamples)); txt(pt4_sv_showdirs, onoff(showDirs));
    txt(pt4_sv_loadloop, onoff(loadLoop)); txt(pt4_sv_autodir, onoff(autoDir)); txt(pt4_sv_autoexit, onoff(autoExit));
    txt(pt4_sv_multicache, onoff(multiCache)); txt(pt4_sv_cuttobuff, onoff(cutToBuff));
    txt(pt4_sv_prtfield, prtField);
}
