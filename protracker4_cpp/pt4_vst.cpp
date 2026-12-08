#include "pt4_vst.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <thread>
#include <sstream>
#include "pt4_dsp.h"
#ifdef PT4_ANDROID
typedef void* HMODULE;
#else
#include <objbase.h>
#endif

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------------------------
// Minimal VST 2.x ABI (same layout as the public "aeffect.h"/"aeffectx.h" structures)
// ---------------------------------------------------------------------------------------------
namespace {
struct AEffect;
typedef intptr_t (*HostCb)(AEffect*, int32_t, int32_t, intptr_t, void*, float);
typedef intptr_t (*Dispatcher)(AEffect*, int32_t, int32_t, intptr_t, void*, float);
typedef void (*ProcessF)(AEffect*, float**, float**, int32_t);
typedef void (*SetParam)(AEffect*, int32_t, float);
typedef float (*GetParam)(AEffect*, int32_t);
struct AEffect {
    int32_t magic;
    Dispatcher dispatcher;
    ProcessF process;
    SetParam setParameter;
    GetParam getParameter;
    int32_t numPrograms, numParams, numInputs, numOutputs, flags;
    intptr_t resvd1, resvd2;
    int32_t initialDelay, realQualities, offQualities;
    float ioRatio;
    void* object;
    void* user;
    int32_t uniqueID, version;
    ProcessF processReplacing;
    void* processDoubleReplacing;
    char future[56];
};
struct ERect { int16_t top, left, bottom, right; };
struct VstMidiEvent {
    int32_t type, byteSize, deltaFrames, flags, noteLength, noteOffset;
    char midiData[4];
    char detune, noteOffVelocity, reserved1, reserved2;
};
struct VstEventsN { int32_t numEvents; intptr_t reserved; VstMidiEvent* events[512]; };
struct VstTimeInfo {
    double samplePos, sampleRate, nanoSeconds, ppqPos, tempo, barStartPos, cycleStartPos, cycleEndPos;
    int32_t timeSigNumerator, timeSigDenominator, smpteOffset, smpteFrameRate, samplesToNextClock, flags;
};
enum {
    kMagic = 0x56737450, // 'VstP'
    effOpen = 0, effClose = 1, effGetProgram = 3, effSetProgram = 4, effSetSampleRate = 10, effSetBlockSize = 11, effMainsChanged = 12,
    effEditGetRect = 13, effEditOpen = 14, effEditClose = 15, effEditIdle = 19, effGetChunk = 23, effSetChunk = 24,
    effProcessEvents = 25, effGetEffectName = 45, effGetVendorString = 47, effGetProductString = 48,
    effCanDo = 51, effStartProcess = 71, effStopProcess = 72,
    flagHasEditor = 1, flagReplacing = 16, flagChunks = 32, flagIsSynth = 256,
    amVersion = 1, amCurrentId = 2, amIdle = 3, amGetTime = 7, amGetSampleRate = 16, amGetBlockSize = 17,
    amGetVendorString = 32, amGetProductString = 33, amGetVendorVersion = 34, amCanDo = 37, amGetLanguage = 38
};
VstTimeInfo g_time;
int g_tempo = 125;
double g_sr = 48000.0;

intptr_t hostCallback(AEffect*, int32_t op, int32_t, intptr_t, void* ptr, float) {
    switch (op) {
    case amVersion: return 2400;
    case amCurrentId: return 0;
    case amIdle: return 0;
    case amGetTime:
        std::memset(&g_time, 0, sizeof(g_time));
        g_time.sampleRate = g_sr; g_time.tempo = g_tempo; g_time.timeSigNumerator = 4; g_time.timeSigDenominator = 4;
        g_time.flags = (1 << 10) | (1 << 13); // tempo valid, time sig valid
        return (intptr_t)&g_time;
    case amGetSampleRate: return (intptr_t)g_sr;
    case amGetBlockSize: return 1024;
    case amGetVendorString:
        if (!ptr) return 0;
#ifdef PT4_ANDROID
        std::strcpy((char*)ptr, "ProTracker 4.1 Native");
#else
        std::strcpy((char*)ptr, "Protracker 4.1 Windows Edition");
#endif
        return 1;
    case amGetProductString: if (!ptr) return 0; std::strcpy((char*)ptr, "PT4 VST Host"); return 1;
    case amGetVendorVersion: return 1;
    case amGetLanguage: return 1;
    case amCanDo: {
        const char* s = (const char*)ptr;
        if (!s) return 0;
        if (!std::strcmp(s, "sendVstEvents") || !std::strcmp(s, "sendVstMidiEvent") || !std::strcmp(s, "sizeWindow") ||
            !std::strcmp(s, "receiveVstTimeInfo")) return 1;
        return 0; }
    }
    return 0;
}

const wchar_t* kEditorClass = L"PT4VstEditor";
}

// ---------------------------------------------------------------------------------------------
struct PT4Vst::Plugin {
    HMODULE mod = nullptr;
    AEffect* fx = nullptr;
    PT4Proc* proc = nullptr;   // built-in synth / SoundFont / effect (path starts with "fx:", "synth:", "sf2:")
    std::string path, name;
    bool synth = false;
    int sample = 0, track = -1; // VSTi: sample slot and track; FX: track
    bool isFx = false;
    std::vector<float> in[2], out[2];
    std::vector<VstMidiEvent> evs;
    HWND editor = nullptr;
    int numIn = 2, numOut = 2;
    bool wasActive = false;
    bool started = false;
    int live = 0; // frames left until a live instrument is considered silent

    intptr_t disp(int32_t op, int32_t idx = 0, intptr_t val = 0, void* ptr = nullptr, float opt = 0.f) {
        return fx ? fx->dispatcher(fx, op, idx, val, ptr, opt) : 0;
    }
};

#ifndef PT4_ANDROID
static LRESULT CALLBACK EditorProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    PT4Vst::Plugin* p = (PT4Vst::Plugin*)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (m) {
    case WM_TIMER:
        if (p && p->fx) p->disp(effEditIdle);
        return 0;
    case WM_CLOSE:
        KillTimer(h, 1);
        if (p && p->fx) { p->disp(effEditClose); p->editor = nullptr; PT4Vst::get().noteEditorClosed(); }
        DestroyWindow(h);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
#endif

PT4Vst& PT4Vst::get() { static PT4Vst inst; return inst; }
PT4Vst::PT4Vst() {}
PT4Vst::~PT4Vst() {}

// ---------------------------------------------------------------------------------------------
PT4Vst::Plugin* PT4Vst::loadPlugin(const std::string& path, bool forScan) {
    if (pt4_is_internal(path)) {
        PT4Proc* pr = pt4_proc_create(path, g_sr);
        if (!pr) { m_error = "can't load " + path; return nullptr; }
        Plugin* p = new Plugin();
        p->proc = pr; p->path = path; p->name = pt4_proc_name(path);
        p->synth = pr->synth; p->numIn = 2; p->numOut = 2;
        if (forScan) return p;
        for (int c = 0; c < 2; ++c) { p->in[c].assign(1024, 0.f); p->out[c].assign(1024, 0.f); }
        return p;
    }
#ifdef PT4_ANDROID
    (void)forScan;
    m_error = "VST plugins are not available on Android";
    return nullptr;
#else
    // dependencies that sit next to the plugin must be found as well
    HMODULE mod = LoadLibraryExA(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!mod) { m_error = "can't load " + path + " (error " + std::to_string((unsigned)GetLastError()) + ")"; return nullptr; }
    typedef AEffect* (*EntryFn)(HostCb);
    EntryFn entry = (EntryFn)GetProcAddress(mod, "VSTPluginMain");
    if (!entry) entry = (EntryFn)GetProcAddress(mod, "main");
    if (!entry) { FreeLibrary(mod); m_error = "no VST2 entry in " + path; return nullptr; }
    AEffect* fx = entry(hostCallback);
    if (!fx || fx->magic != kMagic || !fx->dispatcher) { FreeLibrary(mod); m_error = "not a VST2 plugin: " + path; return nullptr; }
    Plugin* p = new Plugin();
    p->mod = mod; p->fx = fx; p->path = path;
    p->disp(effOpen);
    char nm[256] = "";
    p->disp(effGetEffectName, 0, 0, nm);
    if (!nm[0]) p->disp(effGetProductString, 0, 0, nm);
    p->name = nm[0] ? nm : fs::path(path).stem().string();
    p->synth = (fx->flags & flagIsSynth) != 0 || (fx->numInputs == 0 && fx->numOutputs > 0);
    if (forScan) return p;
    p->numIn = std::max(0, fx->numInputs); p->numOut = std::max(1, fx->numOutputs);
    p->disp(effSetSampleRate, 0, 0, nullptr, (float)g_sr);
    p->disp(effSetBlockSize, 0, 1024);
    p->disp(effMainsChanged, 0, 1);
    p->disp(effStartProcess);
    p->started = true;
    for (int c = 0; c < 2; ++c) { p->in[c].assign(1024, 0.f); p->out[c].assign(1024, 0.f); }
    return p;
#endif
}

void PT4Vst::destroy(Plugin* p) {
    if (!p) return;
#ifndef PT4_ANDROID
    if (p->editor) SendMessageW(p->editor, WM_CLOSE, 0, 0);
#endif
    delete p->proc;
    if (p->fx) {
        if (p->started) {
            p->disp(effStopProcess);
            p->disp(effMainsChanged, 0, 0);
        }
        p->disp(effClose);
    }
#ifndef PT4_ANDROID
    if (p->mod) FreeLibrary(p->mod);
#endif
    delete p;
}

// ---------------------------------------------------------------------------------------------
#ifdef PT4_ANDROID
void PT4Vst::scan(bool) {
    m_scanned = true; m_plugins.clear(); m_scanLog.clear();
    m_scanSummary = "VST PLUGINS ARE NOT AVAILABLE ON ANDROID";
}
#else
// 0 = unreadable, 32 or 64 = machine type of a PE file
static int peBits(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return 0;
    unsigned char h[64];
    int bits = 0;
    if (fread(h, 1, 64, f) == 64 && h[0] == 'M' && h[1] == 'Z') {
        uint32_t off = h[0x3c] | (h[0x3d] << 8) | (h[0x3e] << 16) | ((uint32_t)h[0x3f] << 24);
        unsigned char pe[6];
        if (fseek(f, (long)off, SEEK_SET) == 0 && fread(pe, 1, 6, f) == 6 && pe[0] == 'P' && pe[1] == 'E') {
            unsigned m = pe[4] | (pe[5] << 8);
            bits = (m == 0x8664 || m == 0xAA64) ? 64 : (m == 0x14c ? 32 : 0);
        }
    }
    fclose(f);
    return bits;
}

void PT4Vst::scan(bool force) {
    if (m_scanned && !force) return;
    m_plugins.clear();
    m_scanned = true;
    m_scanLog.clear();
    m_scanSummary.clear();
    if (m_folder.empty() || !fs::exists(m_folder)) { m_scanSummary = "VST FOLDER NOT FOUND"; return; }
    const int hostBits = (int)(sizeof(void*) * 8);
    // cache: path|synth|name
    std::string cacheFile = "pt4_vstcache.txt";
    std::set<std::string> known;
    if (!force) {
        std::ifstream c(cacheFile);
        std::string l;
        while (std::getline(c, l)) {
            size_t a = l.find('|'), b = l.find('|', a + 1);
            if (a == std::string::npos || b == std::string::npos) continue;
            PT4VstInfo i; i.path = l.substr(0, a); i.synth = l.substr(a + 1, b - a - 1) == "1"; i.name = l.substr(b + 1);
            if (i.path.compare(0, m_folder.size(), m_folder) == 0 && fs::exists(i.path)) { m_plugins.push_back(i); known.insert(i.path); }
        }
    }
    int dlls = 0, wrongBits = 0, vst3 = 0, failed = 0;
    int plugBits = 0;
    try {
        for (auto& e : fs::recursive_directory_iterator(m_folder, fs::directory_options::skip_permission_denied)) {
            if (!e.is_regular_file()) continue;
            std::string ext = e.path().extension().string();
            for (auto& ch : ext) ch = (char)tolower((unsigned char)ch);
            if (ext == ".vst3") { ++vst3; m_scanLog += e.path().string() + ": VST3 is not supported (VST2 .dll only)\n"; continue; }
            if (ext != ".dll") continue;
            std::string p = e.path().string();
            if (known.count(p)) continue;
            ++dlls;
            int bits = peBits(p);
            if (bits && bits != hostBits) {
                ++wrongBits; plugBits = bits;
                m_scanLog += p + ": " + std::to_string(bits) + "-bit plugin, but this program is " + std::to_string(hostBits) + "-bit\n";
                continue;
            }
            Plugin* pl = loadPlugin(p, true);
            if (!pl) { ++failed; m_scanLog += p + ": " + m_error + "\n"; continue; }
            PT4VstInfo i; i.path = p; i.name = pl->name; i.synth = pl->synth;
            m_plugins.push_back(i);
            destroy(pl);
        }
    } catch (...) { m_scanLog += "scan aborted by an exception\n"; }
    std::sort(m_plugins.begin(), m_plugins.end(), [](const PT4VstInfo& a, const PT4VstInfo& b) { return a.name < b.name; });
    std::ofstream c(cacheFile);
    for (auto& i : m_plugins) c << i.path << "|" << (i.synth ? 1 : 0) << "|" << i.name << "\n";
    c.close();
    if (!m_scanLog.empty()) { std::ofstream lg("pt4_vst_log.txt"); lg << m_scanLog; }
    if (m_plugins.empty()) {
        if (wrongBits) m_scanSummary = std::to_string(plugBits) + "-BIT PLUGIN, PROGRAM IS " + std::to_string(hostBits) + "-BIT";
        else if (vst3 && !dlls) m_scanSummary = "ONLY VST3 FOUND (NOT SUPPORTED)";
        else if (failed) m_scanSummary = "PLUGIN LOAD FAILED: SEE pt4_vst_log.txt";
        else m_scanSummary = "NO .DLL FOUND IN VST FOLDER";
    }
}
#endif

// ---------------------------------------------------------------------------------------------
bool PT4Vst::hasAssignments() const {
    for (int i = 0; i < 64; ++i) if (!m_instPath[i].empty()) return true;
    for (int i = 0; i < 32; ++i) if (!m_fxPath[i].empty()) return true;
    return false;
}

void PT4Vst::setInstrument(int s, const std::string& path) {
    if (s < 0 || s >= 64) return;
    m_instPath[s] = path; m_instState[s].clear(); m_instProgram[s] = -1;
}
void PT4Vst::setTrackFx(int t, const std::string& path) {
    if (t < 0 || t >= 32) return;
    m_fxPath[t] = path; m_fxState[t].clear();
}

void PT4Vst::clearAll() {
    std::vector<Plugin*> old;
    {
        std::lock_guard<std::mutex> lk(m_mx);
        old = m_insts; m_insts.clear();
        for (int s = 0; s < 64; ++s) { if (m_live[s]) old.push_back(m_live[s]); m_live[s] = nullptr; }
        m_liveAny = false;
        for (int t = 0; t < 32; ++t) { if (m_fxInst[t]) old.push_back(m_fxInst[t]); m_fxInst[t] = nullptr; }
        for (auto& s : m_instPath) s.clear();
        for (auto& s : m_fxPath) s.clear();
        for (auto& v : m_instState) v.clear();
        for (auto& v : m_fxState) v.clear();
        for (int s = 0; s < 64; ++s) m_instProgram[s] = -1;
        m_active = false;
    }
    for (Plugin* p : old) destroy(p);
}

uint64_t PT4Vst::usageHash(const PT4Tracker& tr) const {
    uint64_t h = 1469598103934665603ULL;
    auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ULL; };
    for (int s = 0; s < 64; ++s) if (!m_instPath[s].empty()) { mix(s + 1); for (char c : m_instPath[s]) mix((uint8_t)c); }
    for (int t = 0; t < 32; ++t) if (!m_fxPath[t].empty()) { mix(1000 + t); for (char c : m_fxPath[t]) mix((uint8_t)c); }
    bool any = false;
    for (int s = 0; s < 64; ++s) if (!m_instPath[s].empty()) any = true;
    if (any) {
        std::set<int> used;
        int last[32] = {};
        int nch = tr.getNumChannels();
        for (int p = 0; p < tr.getNumPatterns(); ++p)
            for (int r = 0; r < PT4_PATTERN_ROWS; ++r)
                for (int c = 0; c < nch && c < 32; ++c) {
                    const PT4Cell& cell = tr.getCell(p, r, c);
                    if (cell.sample) last[c] = cell.sample;
                    if (cell.note && last[c] && !m_instPath[last[c]].empty()) used.insert(last[c] * 64 + c);
                }
        for (int u : used) mix(100000 + u);
    }
    return h;
}

void PT4Vst::prepare(const PT4Tracker& tr) {
    // 1. which (sample, track) pairs need an instrument instance?
    std::set<std::pair<int, int>> need;
    int last[32] = {};
    int nch = tr.getNumChannels();
    for (int p = 0; p < tr.getNumPatterns(); ++p)
        for (int r = 0; r < PT4_PATTERN_ROWS; ++r)
            for (int c = 0; c < nch && c < 32; ++c) {
                const PT4Cell& cell = tr.getCell(p, r, c);
                if (cell.sample) last[c] = cell.sample;
                if (cell.note && last[c] && !m_instPath[last[c]].empty()) need.insert({ last[c], c });
            }
    if (need.size() > 24) { auto it = need.begin(); std::advance(it, 24); need.erase(it, need.end()); }

    // 1b. the live instance is the one whose editor the user touches: adopt its state & program
    bool stale[64] = {};
    {
        std::lock_guard<std::mutex> lk(m_mx);
        for (int s = 0; s < 64; ++s) {
            Plugin* lv = m_live[s];
            if (!lv || lv->path != m_instPath[s] || !(lv->proc || lv->fx)) continue;
            std::vector<uint8_t> cur;
            captureState(lv, cur);
            if (!cur.empty() && cur != m_instState[s]) { m_instState[s] = cur; stale[s] = true; }
            if (lv->fx && !(lv->fx->flags & flagChunks) && lv->fx->numPrograms > 0) {
                int prog = (int)lv->disp(effGetProgram);
                if (prog >= 0 && prog < lv->fx->numPrograms && prog != m_instProgram[s]) {
                    m_instProgram[s] = prog;
                    stale[s] = true;
                }
            }
        }
    }

    // 2. keep what is still valid, create the rest outside of the audio lock
    std::vector<Plugin*> keepInst, drop;
    std::vector<Plugin*> newInst;
    Plugin* newFx[32] = {};
    Plugin* oldFx[32] = {};
    {
        std::lock_guard<std::mutex> lk(m_mx);
        for (Plugin* p : m_insts) {
            if (need.count({ p->sample, p->track }) && p->path == m_instPath[p->sample] && !stale[p->sample]) keepInst.push_back(p); else drop.push_back(p);
        }
        for (int t = 0; t < 32; ++t) oldFx[t] = m_fxInst[t];
    }
    for (auto& n : need) {
        bool have = false;
        for (Plugin* p : keepInst) if (p->sample == n.first && p->track == n.second) have = true;
        if (have) continue;
        Plugin* p = loadPlugin(m_instPath[n.first]);
        if (!p) continue;
        p->sample = n.first; p->track = n.second;
        applyState(p, m_instState[n.first]);
        if (p->fx && !(p->fx->flags & flagChunks) && p->fx->numPrograms > 0 &&
            m_instProgram[n.first] >= 0 && m_instProgram[n.first] < p->fx->numPrograms) {
            p->disp(effSetProgram, 0, m_instProgram[n.first]);
        }
        newInst.push_back(p);
    }
    for (int t = 0; t < 32; ++t) {
        if (m_fxPath[t].empty()) continue;
        if (oldFx[t] && oldFx[t]->path == m_fxPath[t]) continue;
        Plugin* p = loadPlugin(m_fxPath[t]);
        if (!p) continue;
        p->isFx = true; p->track = t;
        applyState(p, m_fxState[t]);
        newFx[t] = p;
    }
    // 3. swap under the lock
    std::vector<Plugin*> trash = drop;
    {
        std::lock_guard<std::mutex> lk(m_mx);
        m_insts = keepInst;
        for (Plugin* p : newInst) m_insts.push_back(p);
        for (int t = 0; t < 32; ++t) {
            if (newFx[t]) { if (m_fxInst[t]) trash.push_back(m_fxInst[t]); m_fxInst[t] = newFx[t]; }
            else if (m_fxPath[t].empty() && m_fxInst[t]) { trash.push_back(m_fxInst[t]); m_fxInst[t] = nullptr; }
        }
        for (int i = 0; i < 32; ++i) m_cs[i] = ChanState();
        updateActive();
    }
    for (Plugin* p : trash) destroy(p);
}

void PT4Vst::updateActive() {
    bool a = !m_insts.empty();
    for (int t = 0; t < 32; ++t) if (m_fxInst[t]) a = true;
    m_active = a;
}

// ---------------------------------------------------------------------------------------------
void PT4Vst::captureState(Plugin* p, std::vector<uint8_t>& out) {
    out.clear();
    if (p && p->proc) {   // built-in: every parameter as 16 bit
        for (int i = 0; i < p->proc->paramCount(); ++i) {
            int v = (int)std::lrintf(std::max(0.f, std::min(1.f, p->proc->getParam(i))) * 65535.f);
            out.push_back((uint8_t)(v & 255)); out.push_back((uint8_t)(v >> 8));
        }
        return;
    }
    if (!p || !p->fx) return;
    if (p->fx->flags & flagChunks) {
        void* d0 = nullptr;
        intptr_t n0 = p->disp(effGetChunk, 0, 0, &d0);
        void* d1 = nullptr;
        intptr_t n1 = p->disp(effGetChunk, 1, 0, &d1);
        if ((n0 > 0 && d0) || (n1 > 0 && d1)) {
            int32_t prog = (p->fx->numPrograms > 0) ? (int32_t)p->disp(effGetProgram) : -1;
            uint32_t sz0 = (n0 > 0 && d0) ? (uint32_t)n0 : 0;
            uint32_t sz1 = (n1 > 0 && d1) ? (uint32_t)n1 : 0;
            out.resize(16 + sz0 + sz1);
            std::memcpy(out.data(), "PT4K", 4);
            std::memcpy(out.data() + 4, &prog, 4);
            std::memcpy(out.data() + 8, &sz0, 4);
            std::memcpy(out.data() + 12, &sz1, 4);
            if (sz0) std::memcpy(out.data() + 16, d0, sz0);
            if (sz1) std::memcpy(out.data() + 16 + sz0, d1, sz1);
            return;
        }
    }
    // Non-chunk VST2 plugins (or plugins whose effGetChunk returned 0): save program index + all parameters
    int32_t prog = (p->fx->numPrograms > 0) ? (int32_t)p->disp(effGetProgram) : 0;
    int32_t np = std::max(0, p->fx->numParams);
    out.resize(12 + (size_t)np * 4);
    std::memcpy(out.data(), "PT4P", 4);
    std::memcpy(out.data() + 4, &prog, 4);
    std::memcpy(out.data() + 8, &np, 4);
    for (int32_t i = 0; i < np; ++i) {
        float v = p->fx->getParameter ? p->fx->getParameter(p->fx, i) : 0.f;
        std::memcpy(out.data() + 12 + (size_t)i * 4, &v, 4);
    }
}

void PT4Vst::applyState(Plugin* p, const std::vector<uint8_t>& st) {
    if (p && p->proc) {
        for (int i = 0; i < p->proc->paramCount() && (size_t)i * 2 + 1 < st.size(); ++i)
            p->proc->setParam(i, (st[(size_t)i * 2] | (st[(size_t)i * 2 + 1] << 8)) / 65535.f);
        return;
    }
    if (!p || !p->fx || st.empty()) return;
    if (st.size() >= 12 && std::memcmp(st.data(), "PT4P", 4) == 0) {
        int32_t prog = 0, np = 0;
        std::memcpy(&prog, st.data() + 4, 4);
        std::memcpy(&np, st.data() + 8, 4);
        if (p->fx->numPrograms > 0 && prog >= 0 && prog < p->fx->numPrograms) {
            p->disp(effSetProgram, 0, prog);
        }
        if (p->fx->setParameter) {
            int count = std::min(np, p->fx->numParams);
            for (int i = 0; i < count && (size_t)(12 + (i + 1) * 4) <= st.size(); ++i) {
                float v = 0.f;
                std::memcpy(&v, st.data() + 12 + (size_t)i * 4, 4);
                p->fx->setParameter(p->fx, i, v);
            }
        }
        return;
    }
    if (st.size() >= 16 && std::memcmp(st.data(), "PT4K", 4) == 0) {
        int32_t prog = -1;
        uint32_t sz0 = 0, sz1 = 0;
        std::memcpy(&prog, st.data() + 4, 4);
        std::memcpy(&sz0, st.data() + 8, 4);
        std::memcpy(&sz1, st.data() + 12, 4);
        if ((p->fx->flags & flagChunks) && sz0 > 0 && 16 + (size_t)sz0 <= st.size()) {
            p->disp(effSetChunk, 0, (intptr_t)sz0, (void*)(st.data() + 16));
        }
        if (p->fx->numPrograms > 0 && prog > 0 && prog < p->fx->numPrograms) {
            p->disp(effSetProgram, 0, prog);
        }
        if ((p->fx->flags & flagChunks) && sz1 > 0 && 16 + (size_t)sz0 + (size_t)sz1 <= st.size()) {
            p->disp(effSetChunk, 1, (intptr_t)sz1, (void*)(st.data() + 16 + sz0));
        }
        return;
    }
    if (st.size() >= 8 && std::memcmp(st.data(), "PT4C", 4) == 0) {
        int32_t prog = -1;
        std::memcpy(&prog, st.data() + 4, 4);
        if ((p->fx->flags & flagChunks) && st.size() > 8) {
            p->disp(effSetChunk, 0, (intptr_t)(st.size() - 8), (void*)(st.data() + 8));
        }
        if (p->fx->numPrograms > 0 && prog >= 0 && prog < p->fx->numPrograms) {
            p->disp(effSetProgram, 0, prog);
        }
        return;
    }
    if (!(p->fx->flags & flagChunks)) return;
    p->disp(effSetChunk, 0, (intptr_t)st.size(), (void*)st.data());
}

// ---------------------------------------------------------------------------------------------
#ifdef PT4_ANDROID
static bool openEditorWindow(PT4Vst::Plugin*, HWND) { return false; }
#else
// Keys typed while a plugin editor has the focus: forwarded to the main window (WM_APP+2 down, WM_APP+3 up)
// so that the PC keyboard keeps playing the instrument. The main window decides which keys are note keys.
static HHOOK g_kbHook = nullptr;
static HWND g_kbMain = nullptr;
static bool isEditorWindow(HWND w) {
    wchar_t cls[64] = L"";
    GetClassNameW(w, cls, 64);
    return std::wcscmp(cls, kEditorClass) == 0;
}
static LRESULT CALLBACK kbHookProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && g_kbMain && IsWindow(g_kbMain)) {
        HWND f = GetFocus();
        if (!f) f = GetActiveWindow();
        if (f) {
            HWND root = GetAncestor(f, GA_ROOT);
            bool ours = root && (isEditorWindow(root) || (GetWindow(root, GW_OWNER) && isEditorWindow(GetWindow(root, GW_OWNER))));
            if (ours) PostMessageW(g_kbMain, (lp & (1u << 31)) ? WM_APP + 3 : WM_APP + 2, wp, lp);
        }
    }
    return CallNextHookEx(g_kbHook, code, wp, lp);
}

static bool openEditorWindow(PT4Vst::Plugin* p, HWND owner) {
    if (!p || !p->fx || !(p->fx->flags & flagHasEditor)) return false;
    if (owner) g_kbMain = owner;
    if (!g_kbHook) g_kbHook = SetWindowsHookExW(WH_KEYBOARD, kbHookProc, nullptr, GetCurrentThreadId());
    if (p->editor) { SetForegroundWindow(p->editor); return true; }
    static bool reg = false;
    if (!reg) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = EditorProc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = kEditorClass;
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        RegisterClassW(&wc);
        reg = true;
    }
    ERect* r = nullptr;
    p->disp(effEditGetRect, 0, 0, &r);
    int w = 400, h = 300;
    if (r) { w = r->right - r->left; h = r->bottom - r->top; }
    RECT rc = { 0, 0, w, h };
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&rc, style, FALSE);
    std::wstring title(p->name.begin(), p->name.end());
    HWND hw = CreateWindowExW(0, kEditorClass, title.c_str(), style, CW_USEDEFAULT, CW_USEDEFAULT,
                              rc.right - rc.left, rc.bottom - rc.top, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!hw) return false;
    SetWindowLongPtrW(hw, GWLP_USERDATA, (LONG_PTR)p);
    p->editor = hw;
    p->disp(effEditOpen, 0, 0, hw);
    ERect* r2 = nullptr;
    p->disp(effEditGetRect, 0, 0, &r2);
    if (r2) {
        RECT rc2 = { 0, 0, r2->right - r2->left, r2->bottom - r2->top };
        AdjustWindowRect(&rc2, style, FALSE);
        SetWindowPos(hw, nullptr, 0, 0, rc2.right - rc2.left, rc2.bottom - rc2.top, SWP_NOMOVE | SWP_NOZORDER);
    }
    ShowWindow(hw, SW_SHOW);
    SetTimer(hw, 1, 40, nullptr);
    return true;
}
#endif

bool PT4Vst::openInstrumentEditor(int sample, HWND owner) {
    if (sample < 0 || sample >= 64 || m_instPath[sample].empty()) return false;
    Plugin* target = nullptr;
    bool busy = false;
    {
        std::lock_guard<std::mutex> lk(m_mx);
        busy = m_liveBusy[sample];
        if (m_live[sample] && m_live[sample]->path == m_instPath[sample]) target = m_live[sample];
    }
    if (!target) {
        if (busy) { m_error = "PLUGIN IS STILL LOADING"; return false; }
        Plugin* tmp = loadPlugin(m_instPath[sample]);
        if (!tmp) return false;
        tmp->sample = sample; tmp->track = -2;
        applyState(tmp, m_instState[sample]);
        Plugin* old = nullptr;
        {
            std::lock_guard<std::mutex> lk(m_mx);
            old = m_live[sample]; m_live[sample] = tmp;
        }
        destroy(old);
        target = tmp;
    }
    return openEditorWindow(target, owner);
}

bool PT4Vst::openFxEditor(int track, HWND owner) {
    Plugin* p = nullptr;
    { std::lock_guard<std::mutex> lk(m_mx); p = (track >= 0 && track < 32) ? m_fxInst[track] : nullptr; }
    return openEditorWindow(p, owner);
}

void PT4Vst::closeAllEditors() {
    std::vector<Plugin*> all;
    { std::lock_guard<std::mutex> lk(m_mx); all = m_insts; for (int t = 0; t < 32; ++t) if (m_fxInst[t]) all.push_back(m_fxInst[t]); for (int s = 0; s < 64; ++s) if (m_live[s]) all.push_back(m_live[s]); }
#ifndef PT4_ANDROID
    for (Plugin* p : all) if (p->editor) SendMessageW(p->editor, WM_CLOSE, 0, 0);
#endif
}

// ---------------------------------------------------------------------------------------------
// parameters of built-in processors
bool PT4Vst::procParams(bool fx, int idx, std::vector<PT4ProcParam>& out) {
    out.clear();
    if (idx < 0 || idx >= (fx ? 32 : 64)) return false;
    std::string path = fx ? m_fxPath[idx] : m_instPath[idx];
    if (!pt4_is_internal(path)) return false;
    Plugin tmp;
    tmp.proc = pt4_proc_create(path, g_sr);
    if (!tmp.proc) return false;
    applyState(&tmp, fx ? m_fxState[idx] : m_instState[idx]);
    for (int i = 0; i < tmp.proc->paramCount(); ++i) {
        PT4ProcParam q; q.name = tmp.proc->paramName(i); q.value = tmp.proc->getParam(i); q.text = tmp.proc->paramText(i);
        out.push_back(q);
    }
    delete tmp.proc; tmp.proc = nullptr;
    return true;
}

void PT4Vst::setProcParam(bool fx, int idx, int param, float v) {
    if (idx < 0 || idx >= (fx ? 32 : 64)) return;
    std::string path = fx ? m_fxPath[idx] : m_instPath[idx];
    if (!pt4_is_internal(path)) return;
    std::vector<uint8_t>& st = fx ? m_fxState[idx] : m_instState[idx];
    Plugin tmp;
    tmp.proc = pt4_proc_create(path, g_sr);
    if (!tmp.proc) return;
    applyState(&tmp, st);
    tmp.proc->setParam(param, v);
    captureState(&tmp, st);
    delete tmp.proc; tmp.proc = nullptr;
    std::lock_guard<std::mutex> lk(m_mx);   // running instances follow immediately
    auto apply = [&](Plugin* p) { if (p && p->proc && p->path == path) p->proc->setParam(param, v); };
    if (fx) apply(m_fxInst[idx]);
    else { apply(m_live[idx]); for (Plugin* p : m_insts) if (p->sample == idx) apply(p); }
}

// ---------------------------------------------------------------------------------------------
// persistence
static std::string toHex(const std::vector<uint8_t>& v) {
    static const char* d = "0123456789abcdef"; std::string s;
    for (uint8_t b : v) { s += d[b >> 4]; s += d[b & 15]; }
    return s;
}
static std::vector<uint8_t> fromHex(const std::string& s) {
    std::vector<uint8_t> v;
    for (size_t i = 0; i + 1 < s.size(); i += 2) v.push_back((uint8_t)std::stoi(s.substr(i, 2), nullptr, 16));
    return v;
}

bool PT4Vst::save(const std::string& modulePath) {
    std::string p = modulePath + ".pt4vst";
    if (!hasAssignments()) { std::remove(p.c_str()); return true; }
    // refresh the states from live instances
    {
        std::lock_guard<std::mutex> lk(m_mx);
        for (int s = 0; s < 64; ++s) {
            Plugin* first = nullptr;
            for (Plugin* i : m_insts) if (i->sample == s && (!first || i->track < first->track)) first = i;
            if (m_live[s] && m_live[s]->path == m_instPath[s]) first = m_live[s];
            if (first) captureState(first, m_instState[s]);
        }
        for (int t = 0; t < 32; ++t) if (m_fxInst[t]) captureState(m_fxInst[t], m_fxState[t]);
    }
    std::ofstream f(p, std::ios::binary);
    if (!f) return false;
    f << "PT4VST1\n";
    for (int s = 0; s < 64; ++s) if (!m_instPath[s].empty()) {
        f << "INST|" << s << "|" << m_instPath[s] << "|" << toHex(m_instState[s]) << "\n";
    }
    for (int t = 0; t < 32; ++t) if (!m_fxPath[t].empty()) {
        f << "FX|" << t << "|" << m_fxPath[t] << "|" << toHex(m_fxState[t]) << "\n";
    }
    return true;
}

bool PT4Vst::load(const std::string& modulePath) {
    clearAll();
    std::ifstream f(modulePath + ".pt4vst", std::ios::binary);
    if (!f) return false;
    std::string l;
    if (!std::getline(f, l) || l.compare(0, 7, "PT4VST1") != 0) return false;
    while (std::getline(f, l)) {
        while (!l.empty() && l.back() == '\r') l.pop_back();
        std::vector<std::string> parts; std::stringstream ss(l); std::string part;
        while (std::getline(ss, part, '|')) parts.push_back(part);
        if (parts.size() < 3) continue;
        int idx = std::atoi(parts[1].c_str());
        std::vector<uint8_t> st = parts.size() > 3 ? fromHex(parts[3]) : std::vector<uint8_t>();
        if (parts[0] == "INST" && idx >= 0 && idx < 64) { m_instPath[idx] = parts[2]; m_instState[idx] = st; }
        else if (parts[0] == "FX" && idx >= 0 && idx < 32) { m_fxPath[idx] = parts[2]; m_fxState[idx] = st; }
    }
    return true;
}

void PT4Vst::refreshAllStates() {
    std::lock_guard<std::mutex> lk(m_mx);
    for (int s = 0; s < 64; ++s) {
        Plugin* first = nullptr;
        for (Plugin* i : m_insts) if (i->sample == s && (!first || i->track < first->track)) first = i;
        if (m_live[s] && m_live[s]->path == m_instPath[s]) first = m_live[s];
        if (first) captureState(first, m_instState[s]);
    }
    for (int t = 0; t < 32; ++t) if (m_fxInst[t]) captureState(m_fxInst[t], m_fxState[t]);
}

const std::vector<uint8_t>& PT4Vst::instrumentState(int s) const {
    static const std::vector<uint8_t> empty;
    return (s >= 0 && s < 64) ? m_instState[s] : empty;
}

const std::vector<uint8_t>& PT4Vst::trackFxState(int t) const {
    static const std::vector<uint8_t> empty;
    return (t >= 0 && t < 32) ? m_fxState[t] : empty;
}

void PT4Vst::setInstrumentWithState(int s, const std::string& path, const std::vector<uint8_t>& st) {
    if (s < 0 || s >= 64) return;
    m_instPath[s] = path;
    m_instState[s] = st;
}

void PT4Vst::setTrackFxWithState(int t, const std::string& path, const std::vector<uint8_t>& st) {
    if (t < 0 || t >= 32) return;
    m_fxPath[t] = path;
    m_fxState[t] = st;
}

int PT4Vst::replaceSf2File(const std::string& oldFile, const std::string& newFile, const PT4Tracker& tr) {
    if (newFile.empty()) return 0;
    std::vector<PT4Sf2Preset> avail;
    if (!pt4_sf2_list(newFile, avail) || avail.empty()) return 0;
    int changed = 0;
    std::vector<Plugin*> trash;
    {
        std::lock_guard<std::mutex> lk(m_mx);
        for (int s = 0; s < 64; ++s) {
            const std::string& sp = m_instPath[s];
            if (sp.compare(0, 4, "sf2:") != 0) continue;
            size_t b = sp.rfind('#');
            if (b == std::string::npos || b < 5) continue;
            size_t a = sp.rfind('#', b - 1);
            if (a == std::string::npos || a < 4) continue;
            std::string file = sp.substr(4, a - 4);
            if (!oldFile.empty() && file != oldFile) continue;
            int bank = std::atoi(sp.substr(a + 1, b - a - 1).c_str());
            int prog = std::atoi(sp.substr(b + 1).c_str());
            // verify bank/prog exists in newFile, else fall back to same prog in bank 0, else first preset
            bool exact = false, sameProg = false;
            int fbBank = avail[0].bank, fbProg = avail[0].preset;
            for (const auto& p : avail) {
                if (p.bank == bank && p.preset == prog) { exact = true; break; }
                if (!sameProg && p.preset == prog) { sameProg = true; fbBank = p.bank; fbProg = p.preset; }
            }
            if (!exact) { bank = fbBank; prog = fbProg; }
            m_instPath[s] = "sf2:" + newFile + "#" + std::to_string(bank) + "#" + std::to_string(prog);
            m_liveFail[s].clear();
            if (m_live[s]) { trash.push_back(m_live[s]); m_live[s] = nullptr; }
            ++changed;
        }
    }
    for (Plugin* p : trash) destroy(p);
    if (changed > 0) prepare(tr);
    return changed;
}

bool PT4Vst::renderSampleSlot(int sample, int midiNote, float seconds, std::vector<float>& outMono, unsigned rate) {
    outMono.clear();
    if (sample < 0 || sample >= 64 || m_instPath[sample].empty()) return false;
    std::string path = m_instPath[sample];
    std::vector<uint8_t> st = m_instState[sample];
    double savedSr = g_sr;
    g_sr = rate;
    Plugin* p = loadPlugin(path, false);
    if (!p) { g_sr = savedSr; return false; }
    applyState(p, st);
    if (p->fx && !(p->fx->flags & flagChunks) && p->fx->numPrograms > 0 &&
        m_instProgram[sample] >= 0 && m_instProgram[sample] < p->fx->numPrograms) {
        p->disp(effSetProgram, 0, m_instProgram[sample]);
    }
    size_t total = (size_t)(seconds * rate);
    size_t hold = (size_t)(seconds * 0.72f * rate);
    outMono.resize(total, 0.f);
    std::vector<float> zero(512, 0.f), tL(512, 0.f), tR(512, 0.f);
    queue(p, 0, 0x90, (uint8_t)std::clamp(midiNote, 0, 127), 110);
    bool sentOff = false;
    size_t pos = 0;
    while (pos < total) {
        size_t n = std::min<size_t>(512, total - pos);
        if (!sentOff && pos + n >= hold) {
            queue(p, (unsigned)(hold > pos ? hold - pos : 0), 0x80, (uint8_t)std::clamp(midiNote, 0, 127), 0);
            sentOff = true;
        }
        process(p, zero.data(), zero.data(), tL.data(), tR.data(), n, true);
        for (size_t i = 0; i < n; ++i) outMono[pos + i] = 0.5f * (tL[i] + tR[i]);
        pos += n;
    }
    destroy(p);
    g_sr = savedSr;
    return true;
}

// ---------------------------------------------------------------------------------------------
// live play
void PT4Vst::ensureLive(int s) {
    if (s < 0 || s >= 64 || m_instPath[s].empty()) return;
    std::string path = m_instPath[s];
    {
        std::lock_guard<std::mutex> lk(m_mx);
        if (m_live[s] && m_live[s]->path == path) return;
        if (m_liveBusy[s] || m_liveFail[s] == path) return;
        m_liveBusy[s] = true;
    }
    std::thread([this, s, path]() {
#ifndef PT4_ANDROID
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
#endif
        Plugin* p = loadPlugin(path);
        if (p) { p->sample = s; p->track = -2; applyState(p, m_instState[s]); }
        Plugin* trash = nullptr;
        {
            std::lock_guard<std::mutex> lk(m_mx);
            m_liveBusy[s] = false;
            if (!p) m_liveFail[s] = path;
            if (p && m_instPath[s] == path && !(m_live[s] && m_live[s]->path == path)) {
                trash = m_live[s]; m_live[s] = p;
            } else trash = p; // path changed meanwhile / someone else was faster
        }
        if (trash) destroy(trash);
    }).detach();
}

bool PT4Vst::liveNote(int s, int note, int vel, bool on) {
    if (s < 0 || s >= 64) return false;
    std::lock_guard<std::mutex> lk(m_mx);
    Plugin* p = m_live[s];
    if (!p || p->path != m_instPath[s]) return false;
    queue(p, 0, on ? 0x90 : 0x80, (uint8_t)std::max(0, std::min(127, note)), on ? (uint8_t)std::max(1, std::min(127, vel)) : 0);
    if (on) p->live = (int)(g_sr * 12);
    m_liveAny = true;
    return true;
}

void PT4Vst::liveAllOff() {
    std::lock_guard<std::mutex> lk(m_mx);
    for (int s = 0; s < 64; ++s) if (m_live[s]) { queue(m_live[s], 0, 0xB0, 123, 0); queue(m_live[s], 0, 0xB0, 120, 0); }
}

void PT4Vst::renderLive(int16_t* out, size_t frames, unsigned rate) {
    if (!m_liveAny) return;
    while (frames > 1024) { renderLive(out, 1024, rate); out += 2048; frames -= 1024; }
    std::lock_guard<std::mutex> lk(m_mx);
    g_sr = rate;
    static thread_local std::vector<float> zero, tL, tR;
    if (zero.size() < frames) { zero.assign(frames, 0.f); tL.assign(frames, 0.f); tR.assign(frames, 0.f); }
    bool any = false;
    for (int s = 0; s < 64; ++s) {
        Plugin* p = m_live[s];
        if (!p || (p->live <= 0 && p->evs.empty())) continue;
        any = true;
        process(p, zero.data(), zero.data(), tL.data(), tR.data(), frames, true);
        p->live -= (int)frames;
        for (size_t i = 0; i < frames; ++i) {
            int l = out[i * 2] + (int)std::lrintf(std::max(-1.f, std::min(1.f, tL[i])) * 32767.f);
            int r = out[i * 2 + 1] + (int)std::lrintf(std::max(-1.f, std::min(1.f, tR[i])) * 32767.f);
            out[i * 2] = (int16_t)std::max(-32768, std::min(32767, l));
            out[i * 2 + 1] = (int16_t)std::max(-32768, std::min(32767, r));
        }
    }
    if (!any) m_liveAny = false;
}

// ---------------------------------------------------------------------------------------------
// audio thread
void PT4Vst::evCb(void* user, const pt4_event* ev) { ((PT4Vst*)user)->onEvent(ev); }

PT4Vst::Plugin* PT4Vst::findInst(int sample, int track) {
    for (Plugin* p : m_insts) if (p->sample == sample && p->track == track) return p;
    return nullptr;
}

void PT4Vst::queue(Plugin* p, unsigned frame, uint8_t st, uint8_t d1, uint8_t d2) {
    if (p->evs.size() >= 500) return;
    VstMidiEvent e; std::memset(&e, 0, sizeof(e));
    e.type = 1; e.byteSize = sizeof(VstMidiEvent); e.deltaFrames = (int32_t)frame;
    e.midiData[0] = (char)st; e.midiData[1] = (char)d1; e.midiData[2] = (char)d2;
    p->evs.push_back(e);
}

void PT4Vst::onEvent(const pt4_event* ev) {
    if (ev->chan < 0 || ev->chan >= 32) return;
    ChanState& cs = m_cs[ev->chan];
    if (ev->type == PT4_EV_NOTE) {
        if (cs.inst) { queue(cs.inst, ev->frame, 0x80, (uint8_t)cs.note, 0); cs.inst = nullptr; }
        if (ev->period <= 0 || ev->note <= 0) return;
        Plugin* p = findInst(ev->sample, ev->chan);
        if (!p) return;
        int note = std::max(0, std::min(127, ev->note - 1));   // cell note scale = MIDI + 1
        int vel = std::max(1, std::min(127, ev->volume * 127 / 64));
        queue(p, ev->frame, 0x90, (uint8_t)note, (uint8_t)vel);
        cs.inst = p; cs.note = note; cs.period = ev->period; cs.vol = ev->volume; cs.bend = 8192;
    } else if (ev->type == PT4_EV_TICK) {
        if (!cs.inst) return;
        if (ev->volume <= 0) { queue(cs.inst, ev->frame, 0x80, (uint8_t)cs.note, 0); cs.inst = nullptr; return; }
        if (ev->volume != cs.vol) { cs.vol = ev->volume; queue(cs.inst, ev->frame, 0xB0, 7, (uint8_t)std::min(127, ev->volume * 127 / 64)); }
        if (ev->period > 0 && ev->period != cs.period) {
            double semis = 12.0 * std::log2((double)cs.period / (double)ev->period); // slides / vibrato
            int bend = 8192 + (int)std::lround(semis / 2.0 * 8191.0);
            bend = std::max(0, std::min(16383, bend));
            if (bend != cs.bend) { cs.bend = bend; queue(cs.inst, ev->frame, 0xE0, (uint8_t)(bend & 0x7f), (uint8_t)(bend >> 7)); }
        }
    }
}

void PT4Vst::process(Plugin* p, const float* inL, const float* inR, float* outL, float* outR, size_t n, bool synth) {
    if (p && p->proc) {
        std::stable_sort(p->evs.begin(), p->evs.end(), [](const VstMidiEvent& a, const VstMidiEvent& b) { return a.deltaFrames < b.deltaFrames; });
        size_t pos = 0, ei = 0;
        while (pos < n) {
            while (ei < p->evs.size() && (size_t)std::max(0, p->evs[ei].deltaFrames) <= pos) {
                const VstMidiEvent& e = p->evs[ei++];
                p->proc->midi((uint8_t)e.midiData[0], (uint8_t)e.midiData[1], (uint8_t)e.midiData[2]);
            }
            size_t next = ei < p->evs.size() ? std::min(n, (size_t)p->evs[ei].deltaFrames) : n;
            if (next <= pos) next = n;
            p->proc->process(inL + pos, inR + pos, outL + pos, outR + pos, (int)(next - pos));
            pos = next;
        }
        while (ei < p->evs.size()) { const VstMidiEvent& e = p->evs[ei++]; p->proc->midi((uint8_t)e.midiData[0], (uint8_t)e.midiData[1], (uint8_t)e.midiData[2]); }
        p->evs.clear();
        return;
    }
    if (!p || !p->fx || !p->fx->processReplacing) { if (!synth) { std::memcpy(outL, inL, n * 4); std::memcpy(outR, inR, n * 4); } return; }
    // MIDI first
    if (!p->evs.empty()) {
        VstEventsN evs; evs.numEvents = (int32_t)std::min<size_t>(p->evs.size(), 512); evs.reserved = 0;
        std::stable_sort(p->evs.begin(), p->evs.end(), [](const VstMidiEvent& a, const VstMidiEvent& b) { return a.deltaFrames < b.deltaFrames; });
        for (int i = 0; i < evs.numEvents; ++i) evs.events[i] = &p->evs[i];
        p->disp(effProcessEvents, 0, 0, &evs);
        p->evs.clear();
    }
    int nin = std::max(2, p->numIn), nout = std::max(2, p->numOut);
    std::vector<float*> ins(nin), outs(nout);
    static thread_local std::vector<float> dummy;
    if (dummy.size() < n) dummy.assign(n, 0.f);
    for (int c = 0; c < nin; ++c) ins[c] = c < 2 ? p->in[c].data() : dummy.data();
    for (int c = 0; c < nout; ++c) outs[c] = c < 2 ? p->out[c].data() : dummy.data();
    std::memcpy(p->in[0].data(), inL, n * 4); std::memcpy(p->in[1].data(), inR, n * 4);
    std::fill(p->out[0].begin(), p->out[0].begin() + n, 0.f); std::fill(p->out[1].begin(), p->out[1].begin() + n, 0.f);
    p->fx->processReplacing(p->fx, ins.data(), outs.data(), (int32_t)n);
    std::memcpy(outL, p->out[0].data(), n * 4);
    if (p->numOut >= 2) std::memcpy(outR, p->out[1].data(), n * 4); else std::memcpy(outR, p->out[0].data(), n * 4);
}

size_t PT4Vst::render(pt4_song* song, int16_t* out, size_t frames, unsigned rate) {
    std::lock_guard<std::mutex> lk(m_mx);
    g_sr = rate;
    int sp = 6, tp = 125; pt4_get_timing(song, &sp, &tp); g_tempo = tp;
    if (frames > 1024) frames = 1024;

    uint32_t mask = 0;
    for (int t = 0; t < 32; ++t) if (m_fxInst[t]) mask |= 1u << t;
    pt4_set_event_cb(song, evCb, this);
    pt4_set_tap_mask(song, mask);

    if (m_panic) {
        m_panic = false;
        for (Plugin* p : m_insts) for (int n = 0; n < 128 && false; ++n) queue(p, 0, 0x80, (uint8_t)n, 0);
        for (Plugin* p : m_insts) queue(p, 0, 0xB0, 123, 0);
        for (int i = 0; i < 32; ++i) m_cs[i] = ChanState();
    }

    static thread_local std::vector<int32_t> lr, tapBuf[32];
    lr.assign(frames * 2, 0);
    int32_t* taps[32] = {};
    for (int t = 0; t < 32; ++t) if (mask & (1u << t)) { tapBuf[t].assign(frames, 0); taps[t] = tapBuf[t].data(); }
    size_t got = pt4_render_tap(song, lr.data(), taps, frames, rate);
    if (got < frames) { /* song ended: the rest stays silent */ }

    static thread_local std::vector<float> mixL, mixR, tL, tR, fxL[32], fxR[32];
    mixL.assign(frames, 0.f); mixR.assign(frames, 0.f); tL.assign(frames, 0.f); tR.assign(frames, 0.f);
    const float k = 1.0f / 32768.0f;
    for (size_t i = 0; i < frames; ++i) { mixL[i] = lr[i * 2] * k; mixR[i] = lr[i * 2 + 1] * k; }
    for (int t = 0; t < 32; ++t) {
        if (!(mask & (1u << t))) continue;
        fxL[t].assign(frames, 0.f); fxR[t].assign(frames, 0.f);
        float gl = 1.f, gr = 1.f; pt4_tap_gains(song, t, &gl, &gr);
        for (size_t i = 0; i < frames; ++i) { float v = tapBuf[t][i] * k; fxL[t][i] = v * gl; fxR[t][i] = v * gr; }
    }
    // instruments
    static thread_local std::vector<float> scopeAcc[32];
    uint32_t scopeMask = 0;
    for (Plugin* p : m_insts) {
        static thread_local std::vector<float> zero;
        if (zero.size() < frames) zero.assign(frames, 0.f);
        process(p, zero.data(), zero.data(), tL.data(), tR.data(), frames, true);
        bool toFx = p->track >= 0 && p->track < 32 && m_fxInst[p->track] && (mask & (1u << p->track));
        if (p->track >= 0 && p->track < 32) {
            if (!(scopeMask & (1u << p->track))) { scopeMask |= 1u << p->track; scopeAcc[p->track].assign(frames, 0.f); }
            std::vector<float>& sa = scopeAcc[p->track];
            for (size_t i = 0; i < frames; ++i) sa[i] += (tL[i] + tR[i]) * 0.5f;
        }
        for (size_t i = 0; i < frames; ++i) {
            if (toFx) { fxL[p->track][i] += tL[i]; fxR[p->track][i] += tR[i]; }
            else { mixL[i] += tL[i]; mixR[i] += tR[i]; }
        }
    }
    // per-channel oscilloscope / VU taps for channels driven by VSTi / SF2 / Synth
    for (int t = 0; t < 32; ++t) {
        if (!(scopeMask & (1u << t))) { m_scopeLevel[t] = 0.f; m_scopeAny &= ~(1u << t); continue; }
        const std::vector<float>& sa = scopeAcc[t];
        // 4:1 box-filtered, so the scope window covers ~2 cycles of a bass note instead of a few % of one
        const size_t n = std::min<size_t>(frames / 4, 512);
        float peak = 0.f;
        if (n == 0) continue;
        if (n < 512) std::memmove(m_scopeBuf[t], m_scopeBuf[t] + n, (512 - n) * sizeof(int16_t));
        for (size_t i = 0; i < n; ++i) {
            const size_t base = frames - n * 4 + i * 4;
            float acc = 0.f;
            for (size_t j = 0; j < 4; ++j) { float s = sa[base + j]; acc += s; peak = std::max(peak, std::fabs(s)); }
            float v = std::max(-1.f, std::min(1.f, acc * 0.25f * 3.0f));   // small gain: plugin output is usually quiet
            m_scopeBuf[t][512 - n + i] = (int16_t)std::lrintf(v * 32767.f);
        }
        peak = std::min(1.f, peak);
        m_scopeLevel[t] = peak;
        m_scopeAny |= 1u << t;
    }
    // effects
    for (int t = 0; t < 32; ++t) {
        if (!(mask & (1u << t))) continue;
        process(m_fxInst[t], fxL[t].data(), fxR[t].data(), tL.data(), tR.data(), frames, false);
        for (size_t i = 0; i < frames; ++i) { mixL[i] += tL[i]; mixR[i] += tR[i]; }
    }
    for (size_t i = 0; i < frames; ++i) {
        float l = std::max(-1.f, std::min(1.f, mixL[i])), r = std::max(-1.f, std::min(1.f, mixR[i]));
        out[i * 2] = (int16_t)std::lrintf(l * 32767.f);
        out[i * 2 + 1] = (int16_t)std::lrintf(r * 32767.f);
    }
    return frames;
}
