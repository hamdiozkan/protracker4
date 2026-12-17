#include "pt4_vst.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <thread>
#include <sstream>
#include "pt4_dsp.h"
#include <deque>
#include <functional>
#include "pt4_plughost.h"
#include <objbase.h>

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------------------------
// MIDI queue entry (VST2 layout, kept for the built-in processors and the plugin back end)
// ---------------------------------------------------------------------------------------------
namespace {
struct VstMidiEvent {
    int32_t type, byteSize, deltaFrames, flags, noteLength, noteOffset;
    char midiData[4];
    char detune, noteOffVelocity, reserved1, reserved2;
};
int g_tempo = 125;
double g_sr = 48000.0;
const wchar_t* kEditorClass = L"PT4PluginEditor"; // window class of pt4_plughost editors

// id of an assignment: a VST2 dll path, or "vst3:<class id hex>:<path of the .vst3>"
bool parseId(const std::string& id, int& kind, std::string& path, uint8_t cid[16]) {
    std::memset(cid, 0, 16);
    if (id.compare(0, 5, "vst3:") == 0 && id.size() > 5 + 32 + 1 && id[5 + 32] == ':') {
        kind = 2;
        pt4ph::parseCid(id.substr(5, 32), cid);
        path = id.substr(5 + 33);
        return true;
    }
    kind = 1;
    path = id;
    return true;
}
}

// plugins without chunks are restored from "program + parameters": the program index matters
static bool usesProgramIndex(const PT4Vst::Plugin* p);

std::string PT4VstInfo::id() const {
    if (kind == 2) return "vst3:" + pt4ph::hexCid(cid) + ":" + path;
    return path;
}

// ---------------------------------------------------------------------------------------------
struct PT4Vst::Plugin {
    std::unique_ptr<pt4ph::Instance> inst; // VST2 (64-bit or bridged 32-bit) / VST3
    PT4Proc* proc = nullptr;   // built-in synth / SoundFont / effect (path starts with "fx:", "synth:", "sf2:")
    std::string path, name;
    bool synth = false;
    int sample = 0, track = -1; // VSTi: sample slot and track; FX: track
    bool isFx = false;
    std::vector<float> in[2], out[2];
    std::vector<VstMidiEvent> evs;
    int numIn = 2, numOut = 2;
    bool wasActive = false;
    bool started = false;
    int live = 0; // frames left until a live instrument is considered silent

    bool ext() const {
        return inst != nullptr;
    }
};

PT4Vst& PT4Vst::get() { static PT4Vst inst; return inst; }
PT4Vst::PT4Vst() {
    pt4ph::setEditorClosedCallback([]() { PT4Vst::get().noteEditorClosed(); });
}
PT4Vst::~PT4Vst() {}

// ---------------------------------------------------------------------------------------------
void PT4Vst::refreshPresetNames() {
    // instances replaced by a background load are closed here, on the UI thread: so the instances
    // read below cannot be destroyed meanwhile (every other destroy runs on this thread too)
    std::vector<Plugin*> dead;
    std::vector<std::pair<int, Plugin*>> todo;
    {
        std::lock_guard<std::mutex> lk(m_mx);
        dead.swap(m_deferredTrash);
        for (int s = 0; s < 64; ++s) {
            if (m_instPath[s].empty() || pt4_is_internal(m_instPath[s])) { m_presetName[s].clear(); continue; }
            Plugin* p = (m_live[s] && m_live[s]->path == m_instPath[s] && m_live[s]->inst) ? m_live[s] : nullptr;
            if (!p) for (Plugin* i : m_insts) if (i->sample == s && i->path == m_instPath[s] && i->inst) { p = i; break; }
            if (p) todo.emplace_back(s, p); // not loaded yet: keep the last name
        }
    }
    for (Plugin* d : dead) destroy(d);
    // as FT3: asked without the audio lock, a slow plugin GUI must not hold up the sound
    for (auto& t : todo) m_presetName[t.first] = pt4ph::presetNameOf(*t.second->inst);
}

bool PT4Vst::lookup(const std::string& id, PT4VstInfo& out) const {
    std::lock_guard<std::mutex> lk(m_listMx);
    for (const PT4VstInfo& i : m_plugins) if (i.id() == id) { out = i; return true; }
    return false;
}

std::string PT4Vst::nameOf(const std::string& id) const {
    PT4VstInfo i;
    if (lookup(id, i)) return i.name;
    int kind = 1; std::string path; uint8_t cid[16];
    parseId(id, kind, path, cid);
    return fs::path(path).stem().string();
}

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
    int kind = 1; std::string file; uint8_t cid[16];
    parseId(path, kind, file, cid);
    pt4ph::setHostTiming(g_sr, g_tempo);
    std::string err;
    std::unique_ptr<pt4ph::Instance> inst = pt4ph::open(kind, file, cid, err);
    if (!inst) { m_error = err.empty() ? "can't load " + file : err; return nullptr; }
    Plugin* p = new Plugin();
    p->inst = std::move(inst);
    p->path = path;
    PT4VstInfo info;
    if (lookup(path, info)) { p->name = info.name; p->synth = info.synth; }
    else { p->name = fs::path(file).stem().string(); p->synth = false; }
    (void)forScan;
    for (int c = 0; c < 2; ++c) { p->in[c].assign(1024, 0.f); p->out[c].assign(1024, 0.f); }
    return p;
}

void PT4Vst::destroy(Plugin* p) {
    if (!p) return;
    delete p->proc;
    if (p->inst) pt4ph::forgetPresetState(p->inst.get());
    p->inst.reset(); // closes the editor, stops the plugin, unloads it / ends the 32-bit server
    delete p;
}

// ---------------------------------------------------------------------------------------------
// plugin list: VST2 .dll (64-bit and 32-bit) in the VST folder, VST3 in the VST folder and in
// C:\Program Files\Common Files\VST3. Every file is tried in a child process (pt4ph::scanFileIsolated).
static const char* kVstCache = "pt4_vstcache.txt";

int PT4Vst::scanChild() { return pt4ph::scanChild(); }

static void sortPlugins(std::vector<PT4VstInfo>& v) {
    std::sort(v.begin(), v.end(), [](const PT4VstInfo& a, const PT4VstInfo& b) {
        std::string la = a.name, lb = b.name;
        for (char& c : la) c = (char)tolower((unsigned char)c);
        for (char& c : lb) c = (char)tolower((unsigned char)c);
        return la < lb;
    });
}

static bool readCache(std::vector<PT4VstInfo>& out) {
    std::ifstream c(kVstCache);
    if (!c) return false;
    std::string l;
    while (std::getline(c, l)) {
        while (!l.empty() && (l.back() == '\r' || l.back() == '\n')) l.pop_back();
        if (l.empty() || l[0] == '#') continue;
        PT4VstInfo i;
        if (l.find('\t') != std::string::npos) { // kind \t synth \t cid \t name \t path
            std::vector<std::string> f; std::string cur;
            for (char ch : l) { if (ch == '\t') { f.push_back(cur); cur.clear(); } else cur.push_back(ch); }
            f.push_back(cur);
            if (f.size() < 5) continue;
            i.kind = std::atoi(f[0].c_str()); i.synth = f[1] == "1"; pt4ph::parseCid(f[2], i.cid); i.name = f[3]; i.path = f[4];
            if (i.kind != 1 && i.kind != 2) continue;
        } else { // old cache: path|synth|name (VST2)
            size_t a = l.find('|'), b = l.find('|', a + 1);
            if (a == std::string::npos || b == std::string::npos) continue;
            i.path = l.substr(0, a); i.synth = l.substr(a + 1, b - a - 1) == "1"; i.name = l.substr(b + 1); i.kind = 1;
        }
        std::error_code ec;
        if (fs::exists(i.path, ec)) out.push_back(i);
    }
    return true;
}

void PT4Vst::scan(bool force, const std::function<void(const ScanEvent&)>& progress, std::vector<PT4VstInfo>* added) {
    if (m_scanned && !force) return;
    if (!force) {
        std::vector<PT4VstInfo> cached;
        if (readCache(cached)) {
            sortPlugins(cached);
            std::lock_guard<std::mutex> lk(m_listMx);
            m_plugins = cached;
            m_scanned = true;
            m_scanSummary = cached.empty() ? "NO PLUGINS IN THE LIST: SAVE PATHS TO SCAN" : "";
            return;
        }
    }
    std::vector<PT4VstInfo> before;
    { std::lock_guard<std::mutex> lk(m_listMx); before = m_plugins; }

    // 1. collect the files
    std::vector<std::pair<std::string, int>> files;
    std::set<std::string> seen;
    auto walk = [&](const std::string& folder, bool dlls) {
        std::error_code ec;
        if (folder.empty() || !fs::is_directory(folder, ec)) return;
        for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
             !ec && it != end && files.size() < 600; it.increment(ec)) {
            std::error_code iec;
            const bool dir = it->is_directory(iec);
            if (!dir && !it->is_regular_file(iec)) continue;
            std::string ext = it->path().extension().string();
            for (auto& ch : ext) ch = (char)tolower((unsigned char)ch);
            int kind = 0;
            if (ext == ".vst3") kind = 2;
            else if (ext == ".dll" && dlls && !dir) kind = 1;
            if (!kind) continue;
            if (dir) it.disable_recursion_pending(); // a VST3 bundle folder
            std::string p = it->path().string();
            std::string key = p; for (auto& ch : key) ch = (char)tolower((unsigned char)ch);
            if (seen.insert(key).second) files.emplace_back(p, kind);
        }
    };
    walk(m_folder, true);
    walk(pt4ph::vst3Folder(), false);

    // 2. try them one by one
    std::ofstream lg("pt4_vst_log.txt", std::ios::trunc);
    UINT prevMode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    std::vector<pt4ph::ScanItem> items;
    const int total = (int)files.size();
    for (int i = 0; i < total; ++i) {
        ScanEvent ev;
        ev.index = i; ev.total = total; ev.file = files[(size_t)i].first;
        if (progress) progress(ev);
        ev.result = pt4ph::scanFileIsolated(files[(size_t)i].first, files[(size_t)i].second, lg, items);
        if (progress) progress(ev);
    }
    SetErrorMode(prevMode);

    std::vector<PT4VstInfo> list;
    for (const pt4ph::ScanItem& it : items) {
        PT4VstInfo i;
        i.path = it.path; i.name = it.name; i.kind = it.kind; i.synth = it.synth;
        std::memcpy(i.cid, it.cid, 16);
        list.push_back(i);
    }
    sortPlugins(list);
    if (added) {
        added->clear();
        for (const PT4VstInfo& f : list) {
            bool known = false;
            for (const PT4VstInfo& b : before) if (b.id() == f.id()) { known = true; break; }
            if (!known) added->push_back(f);
        }
    }
    {
        std::ofstream c(kVstCache, std::ios::trunc);
        c << "# PT4 plugin list v2: kind(1 VST2, 2 VST3) synth cid name path\n";
        for (const PT4VstInfo& p : list) {
            std::string nm = p.name;
            for (char& ch : nm) if (ch == '\t' || ch == '\n' || ch == '\r') ch = ' ';
            c << p.kind << '\t' << (p.synth ? 1 : 0) << '\t' << pt4ph::hexCid(p.cid) << '\t' << nm << '\t' << p.path << '\n';
        }
    }
    int si = 0, sf = 0, ti = 0, tf = 0;
    for (const PT4VstInfo& p : list) { if (p.kind == 1) (p.synth ? si : sf)++; else (p.synth ? ti : tf)++; }
    std::string summary = "VST2 " + std::to_string(si) + " INST / " + std::to_string(sf) + " FX, VST3 " +
                          std::to_string(ti) + " INST / " + std::to_string(tf) + " FX";
    std::lock_guard<std::mutex> lk(m_listMx);
    m_plugins = std::move(list);
    m_scanned = true;
    m_scanLog.clear();
    m_scanSummary = total == 0 ? "NO .DLL / .VST3 FOUND" : summary;
}

// ---------------------------------------------------------------------------------------------
bool PT4Vst::hasAssignments() const {
    for (int i = 0; i < 64; ++i) if (!m_instPath[i].empty()) return true;
    for (int i = 0; i < 32; ++i) if (!m_fxPath[i].empty()) return true;
    return false;
}

void PT4Vst::setInstrument(int s, const std::string& path) {
    if (s < 0 || s >= 64) return;
    m_instPath[s] = path; m_instState[s].clear(); m_instProgram[s] = -1; m_presetName[s].clear();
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
            if (!lv || lv->path != m_instPath[s] || !(lv->proc || lv->ext())) continue;
            std::vector<uint8_t> cur;
            captureState(lv, cur);
            if (!cur.empty() && cur != m_instState[s]) { m_instState[s] = cur; stale[s] = true; }
            if (usesProgramIndex(lv)) {
                int prog = lv->inst->program();
                if (prog >= 0 && prog < lv->inst->programCount() && prog != m_instProgram[s]) {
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
        if (usesProgramIndex(p) && m_instProgram[n.first] >= 0 && m_instProgram[n.first] < p->inst->programCount()) {
            p->inst->setProgram(m_instProgram[n.first]);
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
    if (!p || !p->inst) return;
    pt4ph::Instance& in = *p->inst;
    if (in.usesChunks()) {
        // "PT4K": program, bank chunk, program chunk (VST3 / 32-bit: the state blob as bank chunk)
        std::vector<uint8_t> c0 = in.bankChunk();
        std::vector<uint8_t> c1 = in.programChunk();
        if (!c0.empty() || !c1.empty()) {
            int32_t prog = in.programCount() > 0 ? (int32_t)in.program() : -1;
            uint32_t sz0 = (uint32_t)c0.size(), sz1 = (uint32_t)c1.size();
            out.resize(16 + sz0 + sz1);
            std::memcpy(out.data(), "PT4K", 4);
            std::memcpy(out.data() + 4, &prog, 4);
            std::memcpy(out.data() + 8, &sz0, 4);
            std::memcpy(out.data() + 12, &sz1, 4);
            if (sz0) std::memcpy(out.data() + 16, c0.data(), sz0);
            if (sz1) std::memcpy(out.data() + 16 + sz0, c1.data(), sz1);
            return;
        }
    }
    // no chunk: program index + all parameters ("PT4P")
    int32_t prog = in.programCount() > 0 ? (int32_t)in.program() : 0;
    int32_t np = std::max(0, in.paramCount());
    out.resize(12 + (size_t)np * 4);
    std::memcpy(out.data(), "PT4P", 4);
    std::memcpy(out.data() + 4, &prog, 4);
    std::memcpy(out.data() + 8, &np, 4);
    for (int32_t i = 0; i < np; ++i) {
        float v = in.getParam(i);
        std::memcpy(out.data() + 12 + (size_t)i * 4, &v, 4);
    }
}

static bool usesProgramIndex(const PT4Vst::Plugin* p) {
    return p && p->inst && !p->inst->usesChunks() && p->inst->programCount() > 0;
}

void PT4Vst::applyState(Plugin* p, const std::vector<uint8_t>& st) {
    if (p && p->proc) {
        for (int i = 0; i < p->proc->paramCount() && (size_t)i * 2 + 1 < st.size(); ++i)
            p->proc->setParam(i, (st[(size_t)i * 2] | (st[(size_t)i * 2 + 1] << 8)) / 65535.f);
        return;
    }
    if (!p || !p->inst || st.empty()) return;
    pt4ph::Instance& in = *p->inst;
    if (st.size() >= 12 && std::memcmp(st.data(), "PT4P", 4) == 0) {
        int32_t prog = 0, np = 0;
        std::memcpy(&prog, st.data() + 4, 4);
        std::memcpy(&np, st.data() + 8, 4);
        if (in.programCount() > 0 && prog >= 0 && prog < in.programCount()) in.setProgram(prog);
        int count = std::min(np, in.paramCount());
        for (int i = 0; i < count && (size_t)(12 + (i + 1) * 4) <= st.size(); ++i) {
            float v = 0.f;
            std::memcpy(&v, st.data() + 12 + (size_t)i * 4, 4);
            in.setParam(i, v);
        }
        return;
    }
    if (st.size() >= 16 && std::memcmp(st.data(), "PT4K", 4) == 0) {
        int32_t prog = -1;
        uint32_t sz0 = 0, sz1 = 0;
        std::memcpy(&prog, st.data() + 4, 4);
        std::memcpy(&sz0, st.data() + 8, 4);
        std::memcpy(&sz1, st.data() + 12, 4);
        if (sz0 > 0 && 16 + (size_t)sz0 <= st.size()) in.setBankChunk(st.data() + 16, (int)sz0);
        if (in.programCount() > 0 && prog > 0 && prog < in.programCount()) in.setProgram(prog);
        if (sz1 > 0 && 16 + (size_t)sz0 + (size_t)sz1 <= st.size()) in.setProgramChunk(st.data() + 16 + sz0, (int)sz1);
        return;
    }
    if (st.size() >= 8 && std::memcmp(st.data(), "PT4C", 4) == 0) {
        int32_t prog = -1;
        std::memcpy(&prog, st.data() + 4, 4);
        if (st.size() > 8) in.setBankChunk(st.data() + 8, (int)(st.size() - 8));
        if (in.programCount() > 0 && prog >= 0 && prog < in.programCount()) in.setProgram(prog);
        return;
    }
    if (in.usesChunks()) in.setBankChunk(st.data(), (int)st.size()); // raw chunk of very old files
}

// ---------------------------------------------------------------------------------------------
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

static bool openEditorWindow(PT4Vst::Plugin* p, HWND owner, std::string& err) {
    if (!p || !p->inst) { err = "PLUGIN HAS NO EDITOR"; return false; }
    if (owner) { g_kbMain = owner; pt4ph::setEditorOwner(owner); }
    if (!g_kbHook) g_kbHook = SetWindowsHookExW(WH_KEYBOARD, kbHookProc, nullptr, GetCurrentThreadId());
    if (HWND w = (HWND)p->inst->editorWindow()) {
        if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
        SetForegroundWindow(w);
        return true;
    }
    std::string e = p->inst->openEditor();
    if (!e.empty()) { err = e; return false; }
    return true;
}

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
    return openEditorWindow(target, owner, m_error);
}

bool PT4Vst::openFxEditor(int track, HWND owner) {
    Plugin* p = nullptr;
    { std::lock_guard<std::mutex> lk(m_mx); p = (track >= 0 && track < 32) ? m_fxInst[track] : nullptr; }
    return openEditorWindow(p, owner, m_error);
}

void PT4Vst::closeAllEditors() {
    std::vector<Plugin*> all;
    { std::lock_guard<std::mutex> lk(m_mx); all = m_insts; for (int t = 0; t < 32; ++t) if (m_fxInst[t]) all.push_back(m_fxInst[t]); for (int s = 0; s < 64; ++s) if (m_live[s]) all.push_back(m_live[s]); }
    for (Plugin* p : all) if (p->inst) p->inst->closeEditor();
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
    if (usesProgramIndex(p) && m_instProgram[sample] >= 0 && m_instProgram[sample] < p->inst->programCount()) {
        p->inst->setProgram(m_instProgram[sample]);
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
    auto load = [this, s, path](bool onUiThread) {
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
            if (trash && !onUiThread) { m_deferredTrash.push_back(trash); trash = nullptr; } // closed on the UI thread
        }
        if (trash) destroy(trash);
    };
    // Native VST2 / VST3 plugins must be created on the UI thread (as FT3 does): many of them (JUCE)
    // bind their message thread to the creating thread. Created on a worker thread that then ends,
    // their editor and state calls wait for that dead thread forever and the program locks up.
    // Built-in processors and 32-bit plugins (separate server process) can load in the background.
    bool background = pt4_is_internal(path);
    if (!background) {
        int kind = 1; std::string file; uint8_t cid[16];
        parseId(path, kind, file, cid);
        background = (kind == 1 && pt4ph::isPe32File(file));
    }
    if (!background) { load(true); return; }
    std::thread([load]() {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        load(false);
        CoUninitialize();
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
    if (!p || !p->inst) { if (!synth) { std::memcpy(outL, inL, n * 4); std::memcpy(outR, inR, n * 4); } else { std::fill(outL, outL + n, 0.f); std::fill(outR, outR + n, 0.f); } return; }
    if (!p->evs.empty()) {
        std::stable_sort(p->evs.begin(), p->evs.end(), [](const VstMidiEvent& a, const VstMidiEvent& b) { return a.deltaFrames < b.deltaFrames; });
        for (const VstMidiEvent& e : p->evs) {
            pt4ph::NoteEv ne;
            ne.offset = std::max(0, std::min((int)n - 1, (int)e.deltaFrames));
            const uint8_t st = (uint8_t)e.midiData[0], d1 = (uint8_t)e.midiData[1] & 127, d2 = (uint8_t)e.midiData[2] & 127;
            const int type = st & 0xF0;
            if (type == 0x90 && d2 > 0) { ne.on = true; ne.midi = d1; ne.vel = d2 / 127.f; }
            else if (type == 0x80 || type == 0x90) { ne.on = false; ne.midi = d1; ne.vel = 0.f; }
            else { ne.raw[0] = st; ne.raw[1] = d1; ne.raw[2] = d2; }
            p->inst->note(ne);
        }
        p->evs.clear();
    }
    // the plugin may read its inputs in place: give it private copies
    if (p->in[0].size() < n) { for (int c = 0; c < 2; ++c) { p->in[c].assign(n, 0.f); p->out[c].assign(n, 0.f); } }
    std::memcpy(p->in[0].data(), inL, n * 4); std::memcpy(p->in[1].data(), inR, n * 4);
    std::fill(outL, outL + n, 0.f); std::fill(outR, outR + n, 0.f);
    p->inst->process(p->in[0].data(), p->in[1].data(), outL, outR, (int)n, (int)g_sr);
}

size_t PT4Vst::render(pt4_song* song, int16_t* out, size_t frames, unsigned rate) {
    std::lock_guard<std::mutex> lk(m_mx);
    g_sr = rate;
    pt4ph::setHostTiming(g_sr, g_tempo);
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
    return got;
}
