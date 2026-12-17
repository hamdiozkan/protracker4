// Plugin back end of the Windows edition. Taken from FastTracker 3 (ft3-reborn, src/core/Plugin.cpp):
// the VST2 / 32-bit bridge / VST3 instances and the isolated scanner, adapted to Protracker 4.1.

#include "pt4_plughost.h"
#include "pt4_plugbridge.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <vector>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

namespace pt4ph {

std::string hexCid(const uint8_t* c) {
    char b[33];
    for (int i = 0; i < 16; ++i) std::snprintf(b + i * 2, 3, "%02x", c[i]);
    return b;
}

void parseCid(const std::string& s, uint8_t* c) {
    std::memset(c, 0, 16);
    for (int i = 0; i < 16 && i * 2 + 1 < int(s.size()); ++i) {
        unsigned v = 0;
        std::sscanf(s.c_str() + i * 2, "%02x", &v);
        c[i] = uint8_t(v);
    }
}

namespace {

double g_rate = 48000.0;
int g_tempo = 125;
HWND g_owner = nullptr;
void (*g_editorClosed)() = nullptr;
const wchar_t* const kEditorClassName = L"PT4PluginEditor";

void uidBytes(uint8_t out[16], uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    // Steinberg COM_COMPATIBLE=1 (Windows GUID mixed-endian byte order)
    out[0] = uint8_t(a);
    out[1] = uint8_t(a >> 8);
    out[2] = uint8_t(a >> 16);
    out[3] = uint8_t(a >> 24);
    out[4] = uint8_t(b >> 16);
    out[5] = uint8_t(b >> 24);
    out[6] = uint8_t(b);
    out[7] = uint8_t(b >> 8);
    out[8] = uint8_t(c >> 24);
    out[9] = uint8_t(c >> 16);
    out[10] = uint8_t(c >> 8);
    out[11] = uint8_t(c);
    out[12] = uint8_t(d >> 24);
    out[13] = uint8_t(d >> 16);
    out[14] = uint8_t(d >> 8);
    out[15] = uint8_t(d);
}

bool uidIs(const void* p, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    uint8_t u[16];
    uidBytes(u, a, b, c, d);
    return std::memcmp(p, u, 16) == 0;
}

constexpr int32_t kOk = 0;
constexpr int32_t kNoInterface = static_cast<int32_t>(0x80004002);
constexpr int32_t kFalse = 1;

template <class F>
F vt(void* obj, int slot) {
    auto** table = *reinterpret_cast<void***>(obj);
    return reinterpret_cast<F>(table[slot]);
}

using FnQI = int32_t(__stdcall*)(void*, const char*, void**);
using FnU32 = uint32_t(__stdcall*)(void*);
using FnI32 = int32_t(__stdcall*)(void*);

void* query(void* obj, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    if (!obj) return nullptr;
    uint8_t id[16];
    uidBytes(id, a, b, c, d);
    void* out = nullptr;
    if (vt<FnQI>(obj, 0)(obj, reinterpret_cast<const char*>(id), &out) != kOk) return nullptr;
    return out;
}

void release(void* obj) {
    if (obj) vt<FnU32>(obj, 2)(obj);
}

// Which name to show for the current preset (from FT3). Plugins tell it two ways: the "current
// program" name (Serum renames it when a preset is loaded) or the bank list at the current index
// (Roland Cloud loads tones into the list). The one that changed last wins.
struct PresetNamePick {
    std::string last5, last29, pick;
    int lastIdx = -2;
    bool init = false;
    std::string choose(int idx, const std::string& n5, const std::string& n29) {
        if (!init || idx != lastIdx) pick = !n29.empty() && (idx != lastIdx && init) ? n29 : (!n5.empty() ? n5 : n29);
        else if (n29 != last29 && !n29.empty()) pick = n29;
        else if (n5 != last5 && !n5.empty()) pick = n5;
        init = true;
        lastIdx = idx;
        last5 = n5;
        last29 = n29;
        return pick;
    }
};

struct AEffect {
    int32_t magic;
    intptr_t dispatcher;
    intptr_t process;
    intptr_t setParameter;
    intptr_t getParameter;
    int32_t numPrograms;
    int32_t numParams;
    int32_t numInputs;
    int32_t numOutputs;
    int32_t flags;
    intptr_t resvd1;
    intptr_t resvd2;
    int32_t initialDelay;
    int32_t unused1;
    int32_t unused2;
    float ioRatio;
    void* object;
    void* user;
    int32_t uniqueID;
    int32_t version;
    intptr_t processReplacing;
    intptr_t processDouble;
};

static_assert(offsetof(AEffect, flags) == 56, "VST2 flags offset");
static_assert(offsetof(AEffect, processReplacing) == 120, "VST2 process offset");

using Dispatch = intptr_t(__cdecl*)(AEffect*, int32_t, int32_t, intptr_t, void*, float);
using SetParamFn = void(__cdecl*)(AEffect*, int32_t, float);
using GetParamFn = float(__cdecl*)(AEffect*, int32_t);
using ProcessFn = void(__cdecl*)(AEffect*, float**, float**, int32_t);
using MainFn = AEffect*(__cdecl*)(Dispatch);

std::wstring wideTitle(const char* s) {
    if (!s || !s[0]) return L"VSTi";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? static_cast<size_t>(n) : 1, L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
    if (!w.empty() && w.back() == L'\0') w.pop_back();
    return w.empty() ? L"VSTi" : w;
}

constexpr int kPresetBarH = 26;
constexpr int kComboId = 1001;
constexpr int kHostPaneId = 1002;

LRESULT CALLBACK pluginWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    auto* inst = reinterpret_cast<Instance*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_TIMER) {
        if (inst) inst->idleEditor();
        return 0;
    }
    if (msg == WM_CLOSE) {
        if (inst) inst->closeEditor();
        if (g_editorClosed) g_editorClosed();
        return 0;
    }
    if (msg == WM_COMMAND && inst && LOWORD(wp) == kComboId && HIWORD(wp) == CBN_SELCHANGE) {
        HWND cb = reinterpret_cast<HWND>(lp);
        int sel = int(SendMessageW(cb, CB_GETCURSEL, 0, 0));
        if (sel >= 0) inst->setProgram(sel);
        return 0;
    }
    if (msg == WM_SIZE && inst && wp != SIZE_MINIMIZED) {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HWND cb = GetDlgItem(hwnd, kComboId);
        HWND pane = GetDlgItem(hwnd, kHostPaneId);
        const int barH = cb ? kPresetBarH : 0;
        if (cb) SetWindowPos(cb, nullptr, 4, 2, std::max(80, int(rc.right) - 8), 240, SWP_NOZORDER);
        if (pane) SetWindowPos(pane, nullptr, 0, barH, int(rc.right), std::max(1, int(rc.bottom) - barH), SWP_NOZORDER);
        inst->editorResized(int(rc.right), std::max(1, int(rc.bottom) - barH));
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

HWND makePluginWindow(const wchar_t* title, int clientW, int clientH, Instance* inst) {
    static bool ready = false;
    if (!ready) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = pluginWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = kEditorClassName;
        RegisterClassW(&wc);
        ready = true;
    }
    const int nProg = inst ? inst->programCount() : 0;
    const int barH = nProg > 1 ? kPresetBarH : 0;
    const int w = std::max(120, clientW);
    const int h = std::max(80, clientH) + barH;
    RECT rc{0, 0, w, h};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowExW(0, kEditorClassName, title, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, CW_USEDEFAULT, CW_USEDEFAULT,
                                 rc.right - rc.left, rc.bottom - rc.top, g_owner, nullptr, GetModuleHandleW(nullptr), inst);
    if (hwnd) {
        if (barH > 0) {
            HWND cb = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST,
                                      4, 2, std::max(80, w - 8), 240, hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(kComboId)),
                                      GetModuleHandleW(nullptr), nullptr);
            if (cb) {
                SendMessageW(cb, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
                const int cap = std::min(nProg, 256);
                for (int i = 0; i < cap; ++i) {
                    std::string nm = inst->programName(i);
                    if (nm.empty()) nm = "Preset " + std::to_string(i + 1);
                    std::wstring wnm = wideTitle(nm.c_str());
                    SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wnm.c_str()));
                }
                SendMessageW(cb, CB_SETCURSEL, std::clamp(inst->program(), 0, std::max(0, cap - 1)), 0);
            }
        }
        CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                        0, barH, w, std::max(80, clientH), hwnd, reinterpret_cast<HMENU>(static_cast<intptr_t>(kHostPaneId)),
                        GetModuleHandleW(nullptr), nullptr);
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
        SetTimer(hwnd, 1, 30, nullptr); // effEditIdle for VST2 editors
    }
    return hwnd;
}

intptr_t __cdecl audioMaster(AEffect* fx, int32_t opcode, int32_t index, intptr_t value, void* ptr, float) {
    if (opcode == 1) return 2400;
    if (opcode == 6) return 1; // audioMasterWantMidi
    if (opcode == 7) {
        struct VstTimeInfo {
            double samplePos;
            double sampleRate;
            double nanoSeconds;
            double ppqPos;
            double tempo;
            double barStartPos;
            double cycleStartPos;
            double cycleEndPos;
            int32_t timeSigNumerator;
            int32_t timeSigDenominator;
            int32_t smpteOffset;
            int32_t smpteFrameRate;
            int32_t samplesToNextClock;
            int32_t flags;
        };
        static VstTimeInfo ti{};
        ti.sampleRate = g_rate;
        ti.tempo = double(g_tempo);
        ti.timeSigNumerator = 4;
        ti.timeSigDenominator = 4;
        ti.flags = (1 << 10) | (1 << 13);
        return reinterpret_cast<intptr_t>(&ti);
    }
    if (opcode == 14) return 1; // audioMasterNeedIdle
    if (opcode == 15 && fx && fx->user && index > 0 && value > 0) {
        HWND top = static_cast<HWND>(fx->user);
        const int barH = GetDlgItem(top, kComboId) ? kPresetBarH : 0;
        RECT outer{0, 0, index, int(value) + barH};
        AdjustWindowRect(&outer, WS_OVERLAPPEDWINDOW, FALSE);
        SetWindowPos(top, nullptr, 0, 0, outer.right - outer.left, outer.bottom - outer.top,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        return 1;
    }
    if (opcode == 16) return intptr_t(g_rate);
    if (opcode == 17) return 1024;
    if (opcode == 32 && ptr) {
        std::snprintf(static_cast<char*>(ptr), 64, "Protracker 4.1");
        return 1;
    }
    if (opcode == 33 && ptr) {
        std::snprintf(static_cast<char*>(ptr), 64, "PT4 VST Host");
        return 1;
    }
    if (opcode == 34) return 1;
    if (opcode == 37 && ptr) return 1;
    if (opcode == 42) return 1; // audioMasterUpdateDisplay
    return 0;
}

struct VstMidi {
    int32_t type;
    int32_t byteSize;
    int32_t delta;
    int32_t flags;
    int32_t noteLength;
    int32_t noteOffset;
    char midi[4];
    char detune;
    char offVel;
    char reserved1;
    char reserved2;
};

struct Vst2 : Instance {
    HMODULE lib = nullptr;
    AEffect* fx = nullptr;
    Dispatch dispatch = nullptr;
    HWND hwnd = nullptr;
    bool editOpen = false;
    ~Vst2() override {
        closeEditor();
        if (fx && dispatch) {
            dispatch(fx, 12, 0, 0, nullptr, 0.f);
            dispatch(fx, 1, 0, 0, nullptr, 0.f);
        }
        if (lib) FreeLibrary(lib);
    }
    std::string openEditor() override {
        if (!fx || !dispatch) return "this plugin has no window";
        closeEditor();
        struct ERect {
            int16_t top, left, bottom, right;
        };
        ERect* rect = nullptr;
        dispatch(fx, 13, 0, 0, &rect, 0.f);
        int w = 640, h = 400;
        if (rect && rect->right > rect->left && rect->bottom > rect->top) {
            w = rect->right - rect->left;
            h = rect->bottom - rect->top;
        }
        char name[64] = {};
        dispatch(fx, 45, 0, 0, name, 0.f);
        hwnd = makePluginWindow(wideTitle(name).c_str(), w, h, this);
        if (!hwnd) return "could not open the window";
        fx->user = hwnd;
        HWND pane = GetDlgItem(hwnd, kHostPaneId);
        const bool hasEditor = (fx->flags & 1) != 0;
        const intptr_t opened = dispatch(fx, 14, 0, 0, pane ? pane : hwnd, 0.f);
        if (opened == 0 && !hasEditor) {
            fx->user = nullptr;
            DestroyWindow(hwnd);
            hwnd = nullptr;
            return "this plugin has no window";
        }
        editOpen = true;
        dispatch(fx, 13, 0, 0, &rect, 0.f);
        if (rect && rect->right > rect->left && rect->bottom > rect->top) {
            const int barH = GetDlgItem(hwnd, kComboId) ? kPresetBarH : 0;
            RECT outer{0, 0, rect->right - rect->left, (rect->bottom - rect->top) + barH};
            AdjustWindowRect(&outer, WS_OVERLAPPEDWINDOW, FALSE);
            SetWindowPos(hwnd, nullptr, 0, 0, outer.right - outer.left, outer.bottom - outer.top, SWP_NOMOVE | SWP_NOZORDER);
        }
        return {};
    }
    void closeEditor() override {
        if (editOpen && dispatch && fx) dispatch(fx, 15, 0, 0, nullptr, 0.f);
        editOpen = false;
        if (fx) fx->user = nullptr;
        if (hwnd) {
            HWND w = hwnd;
            hwnd = nullptr;
            DestroyWindow(w);
        }
    }
    void idleEditor() override {
        if (editOpen && dispatch && fx) dispatch(fx, 19, 0, 0, nullptr, 0.f);
    }
    void* editorWindow() const override { return hwnd; }
    int paramCount() const override { return fx ? std::max(0, fx->numParams) : 0; }
    int programCount() const override { return fx ? std::max(0, fx->numPrograms) : 0; }
    int program() const override { return (fx && dispatch) ? int(dispatch(fx, 3, 0, 0, nullptr, 0.f)) : 0; }
    std::string programName(int i) const override {
        if (!fx || !dispatch || i < 0 || i >= programCount()) return {};
        char buf[64] = {};
        if (dispatch(fx, 29, i, 0, buf, 0.f) != 0 && buf[0]) {
            buf[63] = 0;
            return buf;
        }
        return "Preset " + std::to_string(i + 1);
    }
    mutable PresetNamePick namePick;
    std::string currentProgramName() const override {
        if (!fx || !dispatch) return {};
        const int idx = int(dispatch(fx, 3, 0, 0, nullptr, 0.f));
        char buf[256] = {};
        dispatch(fx, 5, 0, 0, buf, 0.f); // effGetProgramName: follows presets loaded in the plugin window
        buf[255] = 0;
        char ib[256] = {};
        if (idx >= 0 && idx < programCount() && dispatch(fx, 29, idx, 0, ib, 0.f) == 0) ib[0] = 0;
        ib[255] = 0;
        return namePick.choose(idx, buf, ib);
    }
    void setProgram(int i) override {
        if (!fx || !dispatch || i < 0 || i >= programCount()) return;
        dispatch(fx, 2, 0, i, nullptr, 0.f);
    }
    std::string paramName(int i) const override {
        char name[64] = {};
        if (dispatch) dispatch(fx, 8, i, 0, name, 0.f);
        name[63] = 0;
        return name[0] ? name : ("P" + std::to_string(i));
    }
    float getParam(int i) const override {
        if (!fx || !fx->getParameter) return 0;
        return reinterpret_cast<GetParamFn>(fx->getParameter)(fx, i);
    }
    void setParam(int i, float v) override {
        if (!fx || !fx->setParameter) return;
        reinterpret_cast<SetParamFn>(fx->setParameter)(fx, i, std::clamp(v, 0.f, 1.f));
    }
    void note(const NoteEv& e) override { notes.push_back(e); }
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, int rate) override {
        if (!fx || !fx->processReplacing || n <= 0) return;
        if (this->rate != rate) {
            dispatch(fx, 10, 0, 0, nullptr, float(rate));
            dispatch(fx, 11, 0, n, nullptr, 0.f);
            this->rate = rate;
        }
        if (!notes.empty()) {
            const int count = std::min(1024, int(notes.size()));
            std::vector<VstMidi> midi(static_cast<size_t>(count));
            // VstEvents: int32 numEvents, intptr reserved, VstEvent* events[numEvents]
            std::vector<intptr_t> block(2 + static_cast<size_t>(count), 0);
            for (int i = 0; i < count; ++i) {
                const NoteEv& e = notes[static_cast<size_t>(i)];
                VstMidi& m = midi[static_cast<size_t>(i)];
                std::memset(&m, 0, sizeof(m));
                m.type = 1;
                m.byteSize = 32;
                m.delta = std::max(0, e.offset);
                m.flags = 1;
                if (e.isRaw()) {
                    m.midi[0] = char(e.raw[0]);
                    m.midi[1] = char(e.raw[1]);
                    m.midi[2] = char(e.raw[2]);
                } else {
                    const int vel = std::clamp(int(e.vel * 127.f), 1, 127);
                    m.midi[0] = char(e.on ? 0x90 : 0x80);
                    m.midi[1] = char(std::clamp(e.midi, 0, 127));
                    m.midi[2] = char(e.on ? vel : 0);
                }
                block[2 + static_cast<size_t>(i)] = reinterpret_cast<intptr_t>(&m);
            }
            *reinterpret_cast<int32_t*>(block.data()) = count;
            dispatch(fx, 25, 0, 0, block.data(), 0.f);
            notes.clear();
        }
        const int nIn = std::max(2, fx->numInputs);
        const int nOut = std::max(2, fx->numOutputs);
        std::vector<float> dummyIn, dummyOut;
        if (nIn > 2) dummyIn.assign(static_cast<size_t>(n), 0.f);
        if (nOut > 2) dummyOut.assign(static_cast<size_t>(n), 0.f);
        std::vector<float*> ins(static_cast<size_t>(nIn));
        std::vector<float*> outs(static_cast<size_t>(nOut));
        ins[0] = const_cast<float*>(inL);
        ins[1] = const_cast<float*>(inR);
        for (int i = 2; i < nIn; ++i) ins[static_cast<size_t>(i)] = dummyIn.data();
        outs[0] = outL;
        outs[1] = outR;
        for (int i = 2; i < nOut; ++i) outs[static_cast<size_t>(i)] = dummyOut.data();
        reinterpret_cast<ProcessFn>(fx->processReplacing)(fx, ins.data(), outs.data(), n);
    }
    std::vector<uint8_t> chunk() const override {
        std::vector<uint8_t> out;
        if (!dispatch || !(fx->flags & (1 << 5))) return out;
        void* data = nullptr;
        const intptr_t n = dispatch(fx, 23, 1, 0, &data, 0.f);
        if (n > 0 && n < 8 * 1024 * 1024 && data) {
            out.resize(static_cast<size_t>(n));
            std::memcpy(out.data(), data, static_cast<size_t>(n));
        }
        return out;
    }
    void setChunk(const uint8_t* data, int n) override {
        if (dispatch && data && n > 0) dispatch(fx, 24, 1, n, const_cast<uint8_t*>(data), 0.f);
    }
    // PT4: bank chunk (index 0) and program chunk (index 1), as the old PT4 host saved them
    bool usesChunks() const override { return fx && (fx->flags & (1 << 5)) != 0; }
    bool hasEditor() const override { return fx && (fx->flags & 1) != 0; }
    std::vector<uint8_t> chunkAt(int index) const {
        std::vector<uint8_t> out;
        if (!dispatch || !fx || !(fx->flags & (1 << 5))) return out;
        void* data = nullptr;
        const intptr_t n = dispatch(fx, 23, index, 0, &data, 0.f);
        if (n > 0 && n < 64 * 1024 * 1024 && data) out.assign(static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + n);
        return out;
    }
    std::vector<uint8_t> bankChunk() const override { return chunkAt(0); }
    std::vector<uint8_t> programChunk() const override { return chunkAt(1); }
    void setBankChunk(const uint8_t* data, int n) override {
        if (dispatch && fx && data && n > 0) dispatch(fx, 24, 0, n, const_cast<uint8_t*>(data), 0.f);
    }
    void setProgramChunk(const uint8_t* data, int n) override { setChunk(data, n); }
};

// Set in the "--ft3scan" child: plugins are never unloaded there (the process is simply
// terminated once the result is written), because many crash in FreeLibrary / effClose.
bool g_scanChild = false;

std::unique_ptr<Vst2> openVst2(const std::wstring& path, std::string& name, bool& synth, bool scanOnly) {
    auto plug = std::make_unique<Vst2>();
    plug->lib = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!plug->lib) return nullptr;
    auto main = reinterpret_cast<MainFn>(GetProcAddress(plug->lib, "VSTPluginMain"));
    if (!main) main = reinterpret_cast<MainFn>(GetProcAddress(plug->lib, "main"));
    if (!main) return nullptr;
    plug->fx = main(audioMaster);
    if (!plug->fx || plug->fx->magic != 0x56737450) return nullptr;
    plug->dispatch = reinterpret_cast<Dispatch>(plug->fx->dispatcher);
    if (!plug->dispatch) return nullptr;
    plug->dispatch(plug->fx, 0, 0, 0, nullptr, 0.f);
    char buf[64] = {};
    plug->dispatch(plug->fx, 45, 0, 0, buf, 0.f);
    name = buf[0] ? buf : "VST2";
    const intptr_t cat = plug->dispatch(plug->fx, 35, 0, 0, nullptr, 0.f);
    synth = (plug->fx->flags & (1 << 8)) != 0 || cat == 2 || cat == 11;
    if (scanOnly) {
        if (g_scanChild) {
            plug->lib = nullptr; // leak on purpose, see g_scanChild
            plug->fx = nullptr;
            plug->dispatch = nullptr;
            return plug;
        }
        plug->dispatch(plug->fx, 1, 0, 0, nullptr, 0.f);
        FreeLibrary(plug->lib);
        plug->lib = nullptr;
        plug->fx = nullptr;
        plug->dispatch = nullptr;
        return plug;
    }
    plug->dispatch(plug->fx, 10, 0, 0, nullptr, float(g_rate));
    plug->dispatch(plug->fx, 11, 0, 1024, nullptr, 0.f);
    plug->rate = int(g_rate);
    plug->dispatch(plug->fx, 12, 0, 1, nullptr, 0.f);
    plug->dispatch(plug->fx, 71, 0, 0, nullptr, 0.f);
    return plug;
}

// ---- 32-bit VST2 plugins: hosted by ft3-pluginserver32.exe, audio/MIDI over shared memory ----

bool isPe32(const std::wstring& path) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    bool r = false;
    uint8_t dos[64];
    DWORD got = 0;
    if (ReadFile(f, dos, 64, &got, nullptr) && got == 64 && dos[0] == 'M' && dos[1] == 'Z') {
        uint32_t off = 0;
        std::memcpy(&off, dos + 60, 4);
        if (SetFilePointer(f, LONG(off), nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER) {
            uint8_t pe[6];
            if (ReadFile(f, pe, 6, &got, nullptr) && got == 6 && pe[0] == 'P' && pe[1] == 'E') {
                uint16_t machine = 0;
                std::memcpy(&machine, pe + 4, 2);
                r = machine == 0x014c;
            }
        }
    }
    CloseHandle(f);
    return r;
}

std::wstring serverExePath() {
    wchar_t buf[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    std::filesystem::path p(buf);
    return (p.parent_path() / L"pt4-pluginserver32.exe").wstring();
}

bool bridgeScan(const std::wstring& dll, std::string& name, bool& synth) {
    const std::wstring exe = serverExePath();
    std::error_code ec;
    if (!std::filesystem::exists(exe, ec)) return false;
    static std::atomic<int> counter{0};
    wchar_t tmpDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmpDir);
    const std::wstring out = std::wstring(tmpDir) + L"pt4scan32_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
                             std::to_wstring(counter++) + L".txt";
    std::wstring cmd = L"\"" + exe + L"\" --scan \"" + dll + L"\" \"" + out + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return false;
    bool ok = false;
    if (WaitForSingleObject(pi.hProcess, 15000) == WAIT_OBJECT_0) {
        DWORD code = 1;
        GetExitCodeProcess(pi.hProcess, &code);
        ok = code == 0;
    } else {
        TerminateProcess(pi.hProcess, 1);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (ok) {
        std::ifstream in{std::filesystem::path(out)};
        std::string line;
        std::getline(in, name);
        if (!name.empty() && name.back() == '\r') name.pop_back();
        std::getline(in, line);
        synth = line == "1";
        ok = !name.empty();
    }
    std::filesystem::remove(out, ec);
    return ok;
}

struct BridgedVst2 : Instance {
    HANDLE proc = nullptr;
    HANDLE map = nullptr;
    HANDLE req = nullptr;
    HANDLE ack = nullptr;
    pt4bridge::Block* blk = nullptr;
    mutable std::mutex mu;
    bool dead = false;
    bool pending = false; // a request timed out and its answer has not arrived yet
    int32_t seq = 0;
    bool editOpen = false;
    mutable HWND editHwnd = nullptr;
    int progIdx = 0;
    std::string pluginName;
    bool isSynth = false;

    ~BridgedVst2() override {
        if (blk && !dead) {
            std::lock_guard<std::mutex> lk(mu);
            call(pt4bridge::kQuit, 1500, [] {});
        }
        if (proc) {
            if (WaitForSingleObject(proc, 2000) != WAIT_OBJECT_0) TerminateProcess(proc, 0);
            CloseHandle(proc);
        }
        if (blk) UnmapViewOfFile(blk);
        if (map) CloseHandle(map);
        if (req) CloseHandle(req);
        if (ack) CloseHandle(ack);
    }

    bool serverGone() {
        if (proc && WaitForSingleObject(proc, 0) == WAIT_OBJECT_0) dead = true;
        return dead;
    }

    // mu must be held. Waits for the answer of an earlier, timed-out request so the
    // shared block is free again. Only a crashed server makes the bridge dead.
    bool settle(DWORD timeoutMs) {
        if (dead || !blk) return false;
        while (pending) {
            HANDLE waits[2] = {ack, proc};
            const DWORD r = WaitForMultipleObjects(2, waits, FALSE, timeoutMs);
            if (r == WAIT_OBJECT_0) {
                if (blk->ackSeq == seq) pending = false;
                continue;
            }
            if (r == WAIT_OBJECT_0 + 1) dead = true;
            return false;
        }
        return true;
    }

    // mu must be held. fill() writes the request fields once the block is free.
    template <class Fill>
    bool call(int cmd, DWORD timeoutMs, Fill fill) {
        if (!settle(timeoutMs)) return false;
        fill();
        blk->cmd = cmd;
        blk->result = 0;
        blk->seq = ++seq;
        SetEvent(req);
        HANDLE waits[2] = {ack, proc};
        for (;;) {
            const DWORD r = WaitForMultipleObjects(2, waits, FALSE, timeoutMs);
            if (r == WAIT_OBJECT_0) {
                if (blk->ackSeq == seq) return true;
                continue; // stray signal from an older request
            }
            if (r == WAIT_OBJECT_0 + 1) {
                dead = true;
                return false;
            }
            pending = true; // the server is slow, not gone; pick the answer up later
            serverGone();
            return false;
        }
    }
    bool call(int cmd, DWORD timeoutMs) {
        return call(cmd, timeoutMs, [] {});
    }

    bool start(const std::wstring& dll, std::string& err) {
        const std::wstring exe = serverExePath();
        std::error_code ec;
        if (!std::filesystem::exists(exe, ec)) {
            err = "pt4-pluginserver32.exe is missing next to the program";
            return false;
        }
        static std::atomic<int> counter{0};
        const std::wstring tag = std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(counter++);
        map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, DWORD(sizeof(pt4bridge::Block)),
                                 (L"Local\\pt4b_" + tag + L"_m").c_str());
        req = CreateEventW(nullptr, FALSE, FALSE, (L"Local\\pt4b_" + tag + L"_req").c_str());
        ack = CreateEventW(nullptr, FALSE, FALSE, (L"Local\\pt4b_" + tag + L"_ack").c_str());
        if (!map || !req || !ack) {
            err = "bridge setup failed";
            return false;
        }
        blk = static_cast<pt4bridge::Block*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(pt4bridge::Block)));
        if (!blk) {
            err = "bridge memory failed";
            return false;
        }
        blk->rate = int(g_rate);
        blk->seq = 0;
        blk->ackSeq = -1;
        std::wstring cmd = L"\"" + exe + L"\" \"" + dll + L"\" " + tag + L" " + std::to_wstring(GetCurrentProcessId()) + L" " +
                           std::to_wstring(pt4bridge::kProtocolVersion);
        // same working folder as the host program: some plugins (reFX Nexus)
        // resolve their library paths against it
        STARTUPINFOW si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            err = "could not start pt4-pluginserver32.exe";
            return false;
        }
        CloseHandle(pi.hThread);
        proc = pi.hProcess;
        HANDLE waits[2] = {ack, proc};
        const DWORD r = WaitForMultipleObjects(2, waits, FALSE, 60000);
        if (r != WAIT_OBJECT_0 || blk->result != 1) {
            err = (r == WAIT_OBJECT_0 && blk->text[0]) ? std::string("32-bit plugin: ") + blk->text : "32-bit plugin failed to load";
            dead = true;
            if (r != WAIT_OBJECT_0 + 1) TerminateProcess(proc, 1);
            return false;
        }
        blk->text[sizeof blk->text - 1] = 0;
        pluginName = blk->text;
        isSynth = blk->isSynth != 0;
        progIdx = blk->curProgram;
        rate = int(g_rate);
        return true;
    }

    int paramCount() const override { return blk ? std::max(0, blk->numParams) : 0; }
    std::string paramName(int i) const override {
        auto* self = const_cast<BridgedVst2*>(this);
        std::lock_guard<std::mutex> lk(mu);
        if (self->call(pt4bridge::kParamName, 2000, [&] { blk->a = i; }) && blk->text[0]) {
            blk->text[sizeof blk->text - 1] = 0;
            return blk->text;
        }
        return "P" + std::to_string(i);
    }
    float getParam(int i) const override {
        auto* self = const_cast<BridgedVst2*>(this);
        std::lock_guard<std::mutex> lk(mu);
        return self->call(pt4bridge::kGetParam, 2000, [&] { blk->a = i; }) ? blk->f : 0.f;
    }
    void setParam(int i, float v) override {
        std::lock_guard<std::mutex> lk(mu);
        call(pt4bridge::kSetParam, 2000, [&] {
            blk->a = i;
            blk->f = std::clamp(v, 0.f, 1.f);
        });
    }
    void note(const NoteEv& e) override { notes.push_back(e); }
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, int sampleRate) override {
        if (n <= 0) return;
        std::lock_guard<std::mutex> lk(mu);
        size_t used = 0;
        for (int at = 0; at < n;) {
            const int len = std::min(n - at, pt4bridge::kMaxFrames);
            bool ok = call(pt4bridge::kProcess, 400, [&] {
                // notes that fall into this slice go along with it
                int count = 0;
                while (used < notes.size() && count < pt4bridge::kMaxNotes && notes[used].offset < at + len) {
                    const NoteEv& e = notes[used++];
                    auto& d = blk->notes[count++];
                    d.offset = std::clamp(e.offset - at, 0, len - 1);
                    if (e.isRaw()) {
                        d.midi = e.raw[0] | (e.raw[1] << 8) | (e.raw[2] << 16);
                        d.on = 2;
                    } else {
                        d.midi = e.midi;
                        d.on = e.on ? 1 : 0;
                    }
                    d.vel = e.vel;
                }
                blk->nNotes = count;
                blk->frames = len;
                blk->rate = sampleRate;
                if (inL) std::memcpy(blk->in[0], inL + at, sizeof(float) * static_cast<size_t>(len));
                else std::fill_n(blk->in[0], len, 0.f);
                if (inR) std::memcpy(blk->in[1], inR + at, sizeof(float) * static_cast<size_t>(len));
                else std::fill_n(blk->in[1], len, 0.f);
            });
            if (ok && blk->result == 1) {
                std::memcpy(outL + at, blk->out[0], sizeof(float) * static_cast<size_t>(len));
                std::memcpy(outR + at, blk->out[1], sizeof(float) * static_cast<size_t>(len));
            } else {
                std::fill_n(outL + at, len, 0.f);
                std::fill_n(outR + at, len, 0.f);
            }
            at += len;
        }
        // note-offs must never get lost, or notes hang; keep what did not reach the server
        if (used >= notes.size()) notes.clear();
        else {
            notes.erase(notes.begin(), notes.begin() + static_cast<std::ptrdiff_t>(used));
            for (auto& e : notes) e.offset = 0;
        }
        rate = sampleRate;
    }
    std::vector<uint8_t> chunk() const override {
        std::vector<uint8_t> out;
        auto* self = const_cast<BridgedVst2*>(this);
        std::lock_guard<std::mutex> lk(mu);
        if (self->call(pt4bridge::kGetChunk, 10000) && blk->chunkSize > 0 && blk->chunkSize <= pt4bridge::kChunkMax)
            out.assign(blk->chunk, blk->chunk + blk->chunkSize);
        return out;
    }
    void setChunk(const uint8_t* data, int n) override {
        if (!data || n <= 0 || n > pt4bridge::kChunkMax) return;
        std::lock_guard<std::mutex> lk(mu);
        // large instruments (samplers) may need a while to load their state
        call(pt4bridge::kSetChunk, 30000, [&] {
            std::memcpy(blk->chunk, data, static_cast<size_t>(n));
            blk->chunkSize = n;
        });
    }
    int programCount() const override { return blk ? std::max(0, blk->numPrograms) : 0; }
    int program() const override { return progIdx; }
    std::string programName(int i) const override {
        auto* self = const_cast<BridgedVst2*>(this);
        std::lock_guard<std::mutex> lk(mu);
        if (self->call(pt4bridge::kProgramName, 2000, [&] { blk->a = i; }) && blk->text[0]) {
            blk->text[sizeof blk->text - 1] = 0;
            return blk->text;
        }
        return "Preset " + std::to_string(i + 1);
    }
    std::string currentProgramName() const override {
        auto* self = const_cast<BridgedVst2*>(this);
        std::lock_guard<std::mutex> lk(mu);
        // index -1: the server answers with effGetProgramName (the preset loaded right now)
        if (self->call(pt4bridge::kProgramName, 500, [&] { blk->a = -1; }) && blk->text[0]) {
            blk->text[sizeof blk->text - 1] = 0;
            return blk->text;
        }
        return {};
    }
    void setProgram(int i) override {
        std::lock_guard<std::mutex> lk(mu);
        if (call(pt4bridge::kSetProgram, 3000, [&] { blk->a = i; })) progIdx = i;
    }
    std::string openEditor() override {
        std::lock_guard<std::mutex> lk(mu);
        if (dead || !blk || serverGone()) return "the 32-bit plugin server stopped";
        if (call(pt4bridge::kOpenEditor, 20000) && blk->result == 1) {
            editOpen = true;
            editHwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(blk->editorHwnd));
            return {};
        }
        return "this plugin has no window";
    }
    void closeEditor() override {
        std::lock_guard<std::mutex> lk(mu);
        if (!editOpen) return;
        editOpen = false;
        editHwnd = nullptr;
        call(pt4bridge::kCloseEditor, 3000);
    }
    // The editor is a window of the server process; the user may close it there.
    void* editorWindow() const override {
        if (editHwnd && !IsWindow(editHwnd)) editHwnd = nullptr;
        return editHwnd;
    }
};

struct MemStream {
    virtual int32_t __stdcall qi(const char* iid, void** obj) {
        if (!iid || !obj) return kNoInterface;
        if (uidIs(iid, 0, 0, 0, 0) || uidIs(iid, 0, 0, 0xC0000000, 0x00000046) || uidIs(iid, 0xC3BF6EA2, 0x30994752, 0x9B6BF990, 0x1EE33E9B)) {
            *obj = this;
            ++refs;
            return kOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    virtual uint32_t __stdcall addRef() { return ++refs; }
    virtual uint32_t __stdcall release() { return --refs; }
    virtual int32_t __stdcall read(void* b, int32_t n, int32_t* nr) {
        if (!b || n < 0) return kFalse;
        const int64_t have = std::max<int64_t>(0, int64_t(data.size()) - at);
        const int32_t got = int32_t(std::min<int64_t>(have, n));
        if (got) std::memcpy(b, data.data() + at, size_t(got));
        at += got;
        if (nr) *nr = got;
        return kOk;
    }
    virtual int32_t __stdcall write(void* b, int32_t n, int32_t* nw) {
        if (!b || n < 0) return kFalse;
        if (at + n > int64_t(data.size())) data.resize(size_t(at + n));
        std::memcpy(data.data() + at, b, size_t(n));
        at += n;
        if (nw) *nw = n;
        return kOk;
    }
    virtual int32_t __stdcall seek(int64_t pos, int32_t mode, int64_t* result) {
        int64_t next = pos;
        if (mode == 1) next = at + pos;
        else if (mode == 2) next = int64_t(data.size()) + pos;
        if (next < 0) next = 0;
        at = next;
        if (result) *result = at;
        return kOk;
    }
    virtual int32_t __stdcall tell(int64_t* pos) {
        if (pos) *pos = at;
        return kOk;
    }
    std::vector<uint8_t> data;
    int64_t at = 0;
    uint32_t refs = 1;
};

struct HostApp {
    virtual int32_t __stdcall qi(const char* iid, void** obj) {
        if (!iid || !obj) return kNoInterface;
        if (uidIs(iid, 0, 0, 0, 0) || uidIs(iid, 0, 0, 0xC0000000, 0x00000046) || uidIs(iid, 0x58E595CC, 0xDB2D4969, 0x8B6AAF8C, 0x3A8C5C3C)) {
            *obj = this;
            return kOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    virtual uint32_t __stdcall addRef() { return 1; }
    virtual uint32_t __stdcall release() { return 1; }
    virtual int32_t __stdcall getName(char16_t* name) {
        if (!name) return kFalse;
        const char* s = "Protracker 4.1";
        int i = 0;
        for (; s[i] && i < 127; ++i) name[i] = char16_t(s[i]);
        name[i] = 0;
        return kOk;
    }
    virtual int32_t __stdcall createInstance(void*, void*, void** obj) {
        if (obj) *obj = nullptr;
        return kNoInterface;
    }
};

struct Vst3;

struct Handler {
    Vst3* owner = nullptr;
    virtual int32_t __stdcall qi(const char* iid, void** obj) {
        if (!iid || !obj) return kNoInterface;
        if (uidIs(iid, 0, 0, 0, 0) || uidIs(iid, 0, 0, 0xC0000000, 0x00000046) || uidIs(iid, 0x93A0BEA3, 0x0BD045DB, 0x8E890B0C, 0xC1E46AC6)) {
            *obj = this;
            return kOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    virtual uint32_t __stdcall addRef() { return 1; }
    virtual uint32_t __stdcall release() { return 1; }
    virtual int32_t __stdcall beginEdit(uint32_t) { return kOk; }
    virtual int32_t __stdcall performEdit(uint32_t id, double value);
    virtual int32_t __stdcall endEdit(uint32_t) { return kOk; }
    virtual int32_t __stdcall restartComponent(int32_t flags);
};

struct EventList {
    virtual int32_t __stdcall qi(const char* iid, void** obj) {
        if (!iid || !obj) return kNoInterface;
        if (uidIs(iid, 0, 0, 0, 0) || uidIs(iid, 0, 0, 0xC0000000, 0x00000046) || uidIs(iid, 0x3A2C4214, 0x346349FE, 0xB2C4F397, 0xB9695A44)) {
            *obj = this;
            ++refs;
            return kOk;
        }
        *obj = nullptr;
        return kNoInterface;
    }
    virtual uint32_t __stdcall addRef() { return ++refs; }
    virtual uint32_t __stdcall release() { return --refs; }
    virtual int32_t __stdcall getEventCount() { return int32_t(events.size()); }
    virtual int32_t __stdcall getEvent(int32_t index, void* e) {
        if (!e || index < 0 || index >= int32_t(events.size())) return kFalse;
        std::memcpy(e, events[static_cast<size_t>(index)].data(), 48);
        return kOk;
    }
    virtual int32_t __stdcall addEvent(void*) { return kFalse; }
    std::vector<std::array<uint8_t, 48>> events;
    uint32_t refs = 1;
};

void writeNote(std::array<uint8_t, 48>& raw, const NoteEv& n) {
    std::memset(raw.data(), 0, raw.size());
    int32_t offset = std::max(0, n.offset);
    std::memcpy(raw.data() + 4, &offset, 4);
    uint16_t flags = 1; // kIsLive
    std::memcpy(raw.data() + 16, &flags, 2);
    uint16_t type = n.on ? 0 : 1;
    std::memcpy(raw.data() + 18, &type, 2);
    int16_t channel = 0;
    int16_t pitch = int16_t(std::clamp(n.midi, 0, 127));
    float vel = n.on ? std::clamp(n.vel, 0.f, 1.f) : 0.f;
    int32_t noteId = -1;
    std::memcpy(raw.data() + 24, &channel, 2);
    std::memcpy(raw.data() + 26, &pitch, 2);
    if (n.on) {
        float tuning = 0;
        std::memcpy(raw.data() + 28, &tuning, 4);
        std::memcpy(raw.data() + 32, &vel, 4);
        int32_t length = 0;
        std::memcpy(raw.data() + 36, &length, 4);
        std::memcpy(raw.data() + 40, &noteId, 4);
    } else {
        std::memcpy(raw.data() + 28, &vel, 4);
        std::memcpy(raw.data() + 32, &noteId, 4);
    }
}

struct Vst3 : Instance {
    HMODULE lib = nullptr;
    void* factory = nullptr;
    void* component = nullptr;
    void* processor = nullptr;
    void* editor = nullptr;
    HostApp host;
    Handler handler;
    std::vector<uint32_t> ids;
    uint32_t progParamId = 0xFFFFFFFFu;
    std::vector<std::string> progNames;
    int progIndex = 0;
    std::mutex paramMu;
    std::vector<std::pair<uint32_t, double>> pendingParams;
    // MIDI CC (0..127), aftertouch (128) and pitch bend (129) -> parameter id, via IMidiMapping
    std::array<uint32_t, 130> midiMap{};
    bool midiMapped = false;
    uint32_t midiParam(int ctrl) {
        if (!midiMapped) {
            midiMap.fill(0xFFFFFFFFu);
            midiMapped = true;
            if (void* mm = query(editor, 0xDF0FF9F7, 0x49B74669, 0xB63AB732, 0x7ADBF5E5)) {
                using FnAssign = int32_t(__stdcall*)(void*, int32_t, int16_t, int16_t, uint32_t*);
                for (int c = 0; c < 130; ++c) {
                    uint32_t id = 0;
                    if (vt<FnAssign>(mm, 3)(mm, 0, 0, int16_t(c), &id) == kOk) midiMap[static_cast<size_t>(c)] = id;
                }
                release(mm);
            }
        }
        return (ctrl >= 0 && ctrl < 130) ? midiMap[static_cast<size_t>(ctrl)] : 0xFFFFFFFFu;
    }
    bool active = false;
    bool inited = false;
    int32_t busIn = 0;
    int32_t busOut = 0;
    void* view = nullptr;
    HWND hwnd = nullptr;
    bool viewReady = false;
    struct Frame {
        void* vt;
        long refs;
        HWND hwnd;
    } frame{};

    using FnInit = int32_t(__stdcall*)(void*, void*);
    using FnCount = int32_t(__stdcall*)(void*);
    using FnBusCount = int32_t(__stdcall*)(void*, int32_t, int32_t);
    using FnActivateBus = int32_t(__stdcall*)(void*, int32_t, int32_t, int32_t, int32_t);
    using FnSetActive = int32_t(__stdcall*)(void*, int32_t);
    using FnArr = int32_t(__stdcall*)(void*, uint64_t*, int32_t, uint64_t*, int32_t);
    using FnSetup = int32_t(__stdcall*)(void*, void*);
    using FnProcess = int32_t(__stdcall*)(void*, void*);
    using FnState = int32_t(__stdcall*)(void*, void*);
    using FnParamCount = int32_t(__stdcall*)(void*);
    using FnParamInfo = int32_t(__stdcall*)(void*, int32_t, void*);
    using FnGetParam = double(__stdcall*)(void*, uint32_t);
    using FnSetParam = int32_t(__stdcall*)(void*, uint32_t, double);
    using FnSetHandler = int32_t(__stdcall*)(void*, void*);

    ~Vst3() override {
        closeEditor();
        if (processor && active) vt<FnSetActive>(processor, 8)(processor, 0);
        if (component && active) vt<FnSetActive>(component, 11)(component, 0);
        if (inited && component) vt<FnI32>(component, 4)(component);
        release(editor);
        release(processor);
        release(component);
        release(factory);
        if (lib) {
            auto exit = reinterpret_cast<bool(__stdcall*)()>(GetProcAddress(lib, "ExitDll"));
            if (exit) exit();
            FreeLibrary(lib);
        }
    }
    void collectIds() {
        ids.clear();
        progParamId = 0xFFFFFFFFu;
        progNames.clear();
        if (!editor) return;
        const int n = std::clamp(vt<FnParamCount>(editor, 8)(editor), 0, 512);
        for (int i = 0; i < n; ++i) {
            alignas(8) char info[1024] = {};
            if (vt<FnParamInfo>(editor, 9)(editor, i, info) != kOk) continue;
            uint32_t id = 0;
            int32_t flags = 0;
            std::memcpy(&id, info, 4);
            std::memcpy(&flags, info + 788, 4);
            if ((flags & (1 << 15)) != 0 && progParamId == 0xFFFFFFFFu) progParamId = id;
            ids.push_back(id);
        }
        void* unit = query(editor, 0x3D4BD6B5, 0x913A4FD2, 0xA886E768, 0xA5EB92C1);
        if (unit) {
            using FnUnitCount = int32_t(__stdcall*)(void*);
            using FnProgInfo = int32_t(__stdcall*)(void*, int32_t, void*);
            using FnProgName = int32_t(__stdcall*)(void*, int32_t, int32_t, char16_t*);
            const int plCount = vt<FnUnitCount>(unit, 5)(unit); // IUnitInfo: 5 getProgramListCount, 6 getProgramListInfo, 7 getProgramName
            if (plCount > 0) {
                alignas(8) char plInfo[512] = {};
                if (vt<FnProgInfo>(unit, 6)(unit, 0, plInfo) /* getProgramListInfo */ == kOk) {
                    int32_t listId = 0, cnt = 0;
                    std::memcpy(&listId, plInfo, 4);
                    std::memcpy(&cnt, plInfo + 260, 4);
                    cnt = std::clamp(cnt, 0, 256);
                    for (int p = 0; p < cnt; ++p) {
                        char16_t u16[128] = {};
                        std::string nm;
                        if (vt<FnProgName>(unit, 7)(unit, listId, p, u16) /* getProgramName */ == kOk) {
                            for (int c = 0; c < 127 && u16[c]; ++c)
                                nm.push_back(u16[c] < 128 ? char(u16[c]) : '?');
                        }
                        progNames.push_back(nm.empty() ? ("Preset " + std::to_string(p + 1)) : nm);
                    }
                }
            }
            release(unit);
        }
    }
    int programCount() const override { return int(progNames.size()); }
    int program() const override {
        // follow a preset picked in the plugin window: read the program parameter
        if (editor && progParamId != 0xFFFFFFFFu && progNames.size() > 1) {
            const double norm = vt<FnGetParam>(editor, 14)(editor, progParamId);
            const int i = int(std::lround(norm * double(progNames.size() - 1)));
            if (i >= 0 && i < int(progNames.size())) return i;
        }
        return progIndex;
    }
    std::string programName(int i) const override {
        return (i >= 0 && i < int(progNames.size())) ? progNames[static_cast<size_t>(i)] : std::string{};
    }
    void setProgram(int i) override {
        if (i < 0 || i >= int(progNames.size())) return;
        progIndex = i;
        if (editor && progParamId != 0xFFFFFFFFu) {
            const double norm = progNames.size() > 1 ? double(i) / double(progNames.size() - 1) : 0.0;
            vt<FnSetParam>(editor, 15)(editor, progParamId, norm);
            std::lock_guard<std::mutex> lk(paramMu);
            pendingParams.emplace_back(progParamId, norm);
        }
    }
    int paramCount() const override { return int(ids.size()); }
    std::string paramName(int i) const override {
        if (!editor || i < 0 || i >= int(ids.size())) return {};
        alignas(8) char info[1024] = {};
        if (vt<FnParamInfo>(editor, 9)(editor, i, info) != kOk) return "P" + std::to_string(i);
        std::string name;
        for (int c = 0; c < 64; ++c) {
            char16_t ch = 0;
            std::memcpy(&ch, info + 4 + c * 2, 2);
            if (!ch) break;
            name.push_back(ch < 128 ? char(ch) : '?');
        }
        return name.empty() ? "P" + std::to_string(i) : name;
    }
    float getParam(int i) const override {
        if (!editor || i < 0 || i >= int(ids.size())) return 0;
        return float(vt<FnGetParam>(editor, 14)(editor, ids[static_cast<size_t>(i)]));
    }
    void setParam(int i, float v) override {
        if (!editor || i < 0 || i >= int(ids.size())) return;
        const double dv = std::clamp(double(v), 0.0, 1.0);
        vt<FnSetParam>(editor, 15)(editor, ids[static_cast<size_t>(i)], dv);
        std::lock_guard<std::mutex> lk(paramMu);
        pendingParams.emplace_back(ids[static_cast<size_t>(i)], dv);
    }
    void note(const NoteEv& e) override { notes.push_back(e); }
    void process(const float* inL, const float* inR, float* outL, float* outR, int n, int rate) override {
        if (!processor || n <= 0) return;
        if (this->rate != rate) {
            struct Setup {
                int32_t mode;
                int32_t size;
                int32_t maxSamples;
                double rate;
            } setup{0, 0, 2048, double(rate)};
            vt<FnSetup>(processor, 7)(processor, &setup);
            this->rate = rate;
        }
        EventList list;
        std::vector<std::pair<uint32_t, double>> midiParams; // CC / pitch bend mapped by the plugin
        for (const NoteEv& e : notes) {
            if (e.isRaw()) {
                const int type = e.raw[0] & 0xF0;
                int ctrl = -1;
                double val = 0.0;
                if (type == 0xB0) {
                    ctrl = e.raw[1] & 127;
                    val = (e.raw[2] & 127) / 127.0;
                } else if (type == 0xE0) {
                    ctrl = 129; // Steinberg::Vst::kPitchBend
                    val = (((e.raw[2] & 127) << 7) | (e.raw[1] & 127)) / 16383.0;
                }
                const uint32_t pid = ctrl >= 0 ? midiParam(ctrl) : 0xFFFFFFFFu;
                if (pid != 0xFFFFFFFFu) {
                    bool merged = false;
                    for (auto& mp : midiParams)
                        if (mp.first == pid) { mp.second = val; merged = true; }
                    if (!merged) midiParams.emplace_back(pid, val);
                }
                continue;
            }
            std::array<uint8_t, 48> raw{};
            writeNote(raw, e);
            list.events.push_back(raw);
        }
        notes.clear();
        float* inCh[2] = {const_cast<float*>(inL), const_cast<float*>(inR)};
        float* outCh[2] = {outL, outR};
        struct Bus {
            int32_t num;
            uint32_t pad;
            uint64_t silence;
            float** ch;
        } inBus{2, 0, 0, inCh}, outBus{2, 0, 0, outCh};
        struct ParamQueue {
            uint32_t id = 0;
            double val = 0.0;
            virtual int32_t __stdcall qi(const char* iid, void** obj) {
                if (!iid || !obj) return kNoInterface;
                if (uidIs(iid, 0, 0, 0, 0) || uidIs(iid, 0, 0, 0xC0000000, 0x00000046) ||
                    uidIs(iid, 0x01263A18, 0xED074F6F, 0x98C9D356, 0x4686F9FD)) {
                    *obj = this;
                    return kOk;
                }
                *obj = nullptr;
                return kNoInterface;
            }
            virtual uint32_t __stdcall addRef() { return 1; }
            virtual uint32_t __stdcall release() { return 1; }
            virtual uint32_t __stdcall getParameterId() { return id; }
            virtual int32_t __stdcall getPointCount() { return 1; }
            virtual int32_t __stdcall getPoint(int32_t index, int32_t& offset, double& v) {
                if (index != 0) return kFalse;
                offset = 0;
                v = val;
                return kOk;
            }
            virtual int32_t __stdcall addPoint(int32_t, double, int32_t&) { return kFalse; }
        };
        struct ParamChanges {
            std::vector<ParamQueue> queues;
            virtual int32_t __stdcall qi(const char* iid, void** obj) {
                if (!iid || !obj) return kNoInterface;
                if (uidIs(iid, 0, 0, 0, 0) || uidIs(iid, 0, 0, 0xC0000000, 0x00000046) ||
                    uidIs(iid, 0xA4779663, 0x0BB64A56, 0xB44384A8, 0x466FEB9D)) {
                    *obj = this;
                    return kOk;
                }
                *obj = nullptr;
                return kNoInterface;
            }
            virtual uint32_t __stdcall addRef() { return 1; }
            virtual uint32_t __stdcall release() { return 1; }
            virtual int32_t __stdcall getParameterCount() { return int32_t(queues.size()); }
            virtual void* __stdcall getParameterData(int32_t i) {
                return (i >= 0 && i < int32_t(queues.size())) ? &queues[static_cast<size_t>(i)] : nullptr;
            }
            virtual void* __stdcall addParameterData(const uint32_t&, int32_t&) { return nullptr; }
        } inParam, outParam;
        {
            std::lock_guard<std::mutex> lk(paramMu);
            for (const auto& pv : pendingParams) {
                ParamQueue q;
                q.id = pv.first;
                q.val = pv.second;
                inParam.queues.push_back(q);
            }
            pendingParams.clear();
            for (const auto& mp : midiParams) {
                bool merged = false;
                for (auto& q : inParam.queues)
                    if (q.id == mp.first) { q.val = mp.second; merged = true; }
                if (merged) continue;
                ParamQueue q;
                q.id = mp.first;
                q.val = mp.second;
                inParam.queues.push_back(q);
            }
        }
        EventList outList;
        struct Context {
            uint32_t state;
            double sampleRate;
            int64_t projectTimeSamples;
            int64_t systemTime;
            int64_t continousTimeSamples;
            double projectTimeMusic;
            double barPositionMusic;
            double cycleStartMusic;
            double cycleEndMusic;
            double tempo;
            int32_t timeSigNumerator;
            int32_t timeSigDenominator;
            int32_t chord;
            int32_t presentationLatencySamples;
            int32_t frameRate[2];
            int32_t smpteOffsetSubframes;
            int32_t smpteOffsetSamples;
            int32_t samplesToNextClock;
        } ctx{};
        ctx.state = (1u << 10) | (1u << 11); // kTempoValid | kTimeSigValid
        ctx.sampleRate = double(rate);
        ctx.tempo = double(g_tempo);
        ctx.timeSigNumerator = 4;
        ctx.timeSigDenominator = 4;
        struct Data {
            int32_t mode;
            int32_t size;
            int32_t samples;
            int32_t nIn;
            int32_t nOut;
            int32_t pad;
            Bus* inputs;
            Bus* outputs;
            void* inParam;
            void* outParam;
            void* inEv;
            void* outEv;
            void* ctx;
        } data{};
        data.samples = n;
        data.nIn = (busIn > 0 && inL) ? 1 : 0;
        data.nOut = busOut > 0 ? 1 : 0;
        data.inputs = data.nIn ? &inBus : nullptr;
        data.outputs = data.nOut ? &outBus : nullptr;
        data.inParam = &inParam;
        data.outParam = &outParam;
        data.inEv = &list;
        data.outEv = &outList;
        data.ctx = &ctx;
        vt<FnProcess>(processor, 9)(processor, &data);
    }
    std::vector<uint8_t> chunk() const override {
        std::vector<uint8_t> out;
        if (!component) return out;
        MemStream stream;
        if (vt<FnState>(component, 13)(component, &stream) == kOk) out = stream.data;
        return out;
    }
    void setChunk(const uint8_t* data, int n) override {
        if (!component || !data || n <= 0) return;
        MemStream stream;
        stream.data.assign(data, data + n);
        vt<FnState>(component, 12)(component, &stream);
        if (editor) {
            stream.at = 0;
            vt<FnState>(editor, 5)(editor, &stream);
        }
    }
    static int32_t __stdcall frameQi(void* self, const char* iid, void** out) {
        if (!out) return kNoInterface;
        *out = nullptr;
        if (uidIs(iid, 0x367FAF01, 0xAFA94693, 0x8D4DA2A0, 0xED0882A1) || uidIs(iid, 0, 0, 0xC0000000, 0x00000046)) {
            auto* f = static_cast<Frame*>(self);
            ++f->refs;
            *out = self;
            return kOk;
        }
        return kNoInterface;
    }
    static uint32_t __stdcall frameAdd(void* self) { return uint32_t(++static_cast<Frame*>(self)->refs); }
    static uint32_t __stdcall frameRel(void* self) {
        auto* f = static_cast<Frame*>(self);
        if (--f->refs < 1) f->refs = 1;
        return uint32_t(f->refs);
    }
    static int32_t __stdcall frameResize(void* self, void*, void* rect) {
        if (!rect) return kFalse;
        auto* f = static_cast<Frame*>(self);
        int32_t sides[4] = {};
        std::memcpy(sides, rect, sizeof sides);
        const int w = std::max(120, int(sides[2] - sides[0]));
        const int barH = (f->hwnd && GetDlgItem(f->hwnd, kComboId)) ? kPresetBarH : 0;
        const int h = std::max(80, int(sides[3] - sides[1])) + barH;
        RECT outer{0, 0, w, h};
        AdjustWindowRect(&outer, WS_OVERLAPPEDWINDOW, FALSE);
        if (f->hwnd) SetWindowPos(f->hwnd, nullptr, 0, 0, outer.right - outer.left, outer.bottom - outer.top, SWP_NOMOVE | SWP_NOZORDER);
        return kOk;
    }
    std::string openEditor() override {
        if (!editor) return "this plugin has no window";
        closeEditor();
        using CreateView = void*(__stdcall*)(void*, const char*);
        view = vt<CreateView>(editor, 17)(editor, "editor");
        if (!view) return "this plugin has no window";
        using Plat = int32_t(__stdcall*)(void*, const char*);
        vt<Plat>(view, 3)(view, "HWND");
        int32_t sides[4] = {0, 0, 640, 400};
        using RectFn = int32_t(__stdcall*)(void*, void*);
        vt<RectFn>(view, 9)(view, sides);
        int w = std::max(120, int(sides[2] - sides[0]));
        int h = std::max(80, int(sides[3] - sides[1]));
        static void* frameVt[] = {reinterpret_cast<void*>(&frameQi), reinterpret_cast<void*>(&frameAdd), reinterpret_cast<void*>(&frameRel),
                                  reinterpret_cast<void*>(&frameResize)};
        frame.vt = frameVt;
        frame.refs = 1;
        hwnd = makePluginWindow(L"VSTi", w, h, this);
        frame.hwnd = hwnd;
        if (!hwnd) {
            release(view);
            view = nullptr;
            return "could not open the window";
        }
        HWND pane = GetDlgItem(hwnd, kHostPaneId);
        HWND target = pane ? pane : hwnd;
        using SetFrame = int32_t(__stdcall*)(void*, void*);
        vt<SetFrame>(view, 12)(view, &frame);
        using Attach = int32_t(__stdcall*)(void*, void*, const char*);
        if (vt<Attach>(view, 4)(view, target, "HWND") != kOk) {
            release(view);
            view = nullptr;
            DestroyWindow(hwnd);
            hwnd = nullptr;
            frame.hwnd = nullptr;
            return "this plugin has no window";
        }
        viewReady = true;
        RECT rc{};
        GetClientRect(target, &rc);
        editorResized(int(rc.right), int(rc.bottom));
        return {};
    }
    void closeEditor() override {
        viewReady = false;
        if (view) {
            vt<FnI32>(view, 5)(view);
            release(view);
            view = nullptr;
        }
        frame.hwnd = nullptr;
        if (hwnd) {
            HWND w = hwnd;
            hwnd = nullptr;
            DestroyWindow(w);
        }
    }
    void editorResized(int w, int h) override {
        if (!viewReady || !view || w < 1 || h < 1) return;
        int32_t sides[4] = {0, 0, w, h};
        using RectFn = int32_t(__stdcall*)(void*, void*);
        vt<RectFn>(view, 10)(view, sides);
    }
    void* editorWindow() const override { return hwnd; }
};

int32_t __stdcall Handler::performEdit(uint32_t id, double value) {
    if (owner) {
        std::lock_guard<std::mutex> lk(owner->paramMu);
        owner->pendingParams.emplace_back(id, value);
    }
    return kOk;
}

int32_t __stdcall Handler::restartComponent(int32_t flags) {
    if (owner && owner->editor && (flags & ((1 << 3) | (1 << 0)))) {
        std::lock_guard<std::mutex> lk(owner->paramMu);
        for (int i = 0; i < int(owner->ids.size()); ++i) {
            const uint32_t pid = owner->ids[static_cast<size_t>(i)];
            const double val = vt<Vst3::FnGetParam>(owner->editor, 14)(owner->editor, pid);
            owner->pendingParams.emplace_back(pid, val);
        }
    }
    return kOk;
}

std::wstring vst3Binary(const std::filesystem::path& p) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(p, ec)) return p.wstring();
    const auto dir = p / "Contents" / "x86_64-win";
    for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() == ".vst3") return it->path().wstring();
    }
    return {};
}

std::unique_ptr<Vst3> openVst3(const std::wstring& binary, const uint8_t* cid, bool scanOnly, std::string& err) {
    auto plug = std::make_unique<Vst3>();
    bool(__stdcall* init)() = nullptr;
    plug->lib = LoadLibraryExW(binary.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!plug->lib) {
        err = "could not load VST3";
        return nullptr;
    }
    init = reinterpret_cast<bool(__stdcall*)()>(GetProcAddress(plug->lib, "InitDll"));
    if (init) init();
    using FactoryFn = void*(__stdcall*)();
    auto get = reinterpret_cast<FactoryFn>(GetProcAddress(plug->lib, "GetPluginFactory"));
    if (!get) {
        err = "no VST3 factory";
        return nullptr;
    }
    plug->factory = get();
    if (!plug->factory) return nullptr;
    if (scanOnly) return plug;
    uint8_t compId[16];
    uidBytes(compId, 0xE831FF31, 0xF2D54301, 0x928EBBEE, 0x25697802);
    using Create = int32_t(__stdcall*)(void*, const char*, const char*, void**);
    void* component = nullptr;
    if (vt<Create>(plug->factory, 6)(plug->factory, reinterpret_cast<const char*>(cid), reinterpret_cast<const char*>(compId), &component) != kOk ||
        !component) {
        err = "VST3 create failed";
        return nullptr;
    }
    plug->component = component;
    using Init = int32_t(__stdcall*)(void*, void*);
    if (vt<Init>(component, 3)(component, &plug->host) != kOk) {
        err = "VST3 init failed";
        return nullptr;
    }
    plug->inited = true;
    uint8_t procId[16];
    uidBytes(procId, 0x42043F99, 0xB7DA453C, 0xA569E79D, 0x9AAEC33D);
    plug->processor = query(component, 0x42043F99, 0xB7DA453C, 0xA569E79D, 0x9AAEC33D);
    if (!plug->processor) {
        err = "no audio processor";
        return nullptr;
    }
    uint8_t editId[16];
    uidBytes(editId, 0xDCD7BBE3, 0x7742448D, 0xA874AACC, 0x979C759E);
    plug->editor = query(component, 0xDCD7BBE3, 0x7742448D, 0xA874AACC, 0x979C759E);
    if (!plug->editor) {
        uint8_t ccid[16] = {};
        using GetC = int32_t(__stdcall*)(void*, void*);
        if (vt<GetC>(component, 5)(component, ccid) == kOk) {
            if (vt<Create>(plug->factory, 6)(plug->factory, reinterpret_cast<const char*>(ccid), reinterpret_cast<const char*>(editId), &plug->editor) == kOk &&
                plug->editor) {
                vt<Init>(plug->editor, 3)(plug->editor, &plug->host);
            }
        }
    }
    if (plug->editor) {
        plug->handler.owner = plug.get();
        vt<Vst3::FnSetHandler>(plug->editor, 16)(plug->editor, &plug->handler);
    }
    using BusCount = int32_t(__stdcall*)(void*, int32_t, int32_t);
    const int32_t nIn = vt<BusCount>(component, 7)(component, 0, 0);
    const int32_t nOut = vt<BusCount>(component, 7)(component, 0, 1);
    plug->busIn = nIn;
    plug->busOut = nOut;
    if (plug->editor && plug->editor != component) {
        void* cpComp = query(component, 0x70A4156F, 0x6E6E4026, 0x989148BF, 0xAA60D8D1);
        void* cpEdit = query(plug->editor, 0x70A4156F, 0x6E6E4026, 0x989148BF, 0xAA60D8D1);
        if (cpComp && cpEdit) {
            using ConnFn = int32_t(__stdcall*)(void*, void*);
            vt<ConnFn>(cpComp, 3)(cpComp, cpEdit);
            vt<ConnFn>(cpEdit, 3)(cpEdit, cpComp);
        }
        release(cpEdit);
        release(cpComp);
        MemStream st;
        if (vt<Vst3::FnState>(component, 13)(component, &st) == kOk) {
            st.at = 0;
            vt<Vst3::FnState>(plug->editor, 5)(plug->editor, &st);
        }
    }
    uint64_t stereo = 3;
    using Arr = int32_t(__stdcall*)(void*, uint64_t*, int32_t, uint64_t*, int32_t);
    vt<Arr>(plug->processor, 3)(plug->processor, nIn > 0 ? &stereo : nullptr, nIn > 0 ? 1 : 0, nOut > 0 ? &stereo : nullptr, nOut > 0 ? 1 : 0);
    using ActBus = int32_t(__stdcall*)(void*, int32_t, int32_t, int32_t, int32_t);
    if (nIn > 0) vt<ActBus>(component, 10)(component, 0, 0, 0, 1);
    if (nOut > 0) vt<ActBus>(component, 10)(component, 0, 1, 0, 1);
    const int32_t nEv = vt<BusCount>(component, 7)(component, 1, 0);
    if (nEv > 0) vt<ActBus>(component, 10)(component, 1, 0, 0, 1);
    struct Setup {
        int32_t mode;
        int32_t size;
        int32_t maxSamples;
        double rate;
    } setup{0, 0, 2048, g_rate};
    using SetupFn = int32_t(__stdcall*)(void*, void*);
    vt<SetupFn>(plug->processor, 7)(plug->processor, &setup);
    using On = int32_t(__stdcall*)(void*, int32_t);
    vt<On>(component, 11)(component, 1);
    vt<On>(plug->processor, 8)(plug->processor, 1);
    plug->active = true;
    plug->rate = int(g_rate);
    plug->collectIds();
    (void)procId;
    return plug;
}

bool looksInstrument(const std::string& sub, const std::string& name) {
    std::string s = sub + " " + name;
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s.find("instrument") != std::string::npos || s.find("synth") != std::string::npos ||
           s.find("generator") != std::string::npos || s.find("drum") != std::string::npos;
}

// ---- scanning ------------------------------------------------------------------------------
bool parseLine(std::string line, ScanItem& info) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::vector<std::string> f;
    std::string cur;
    for (char c : line) {
        if (c == '\t') { f.push_back(cur); cur.clear(); }
        else cur.push_back(c);
    }
    f.push_back(cur);
    if (f.size() < 5) return false;
    info.kind = std::atoi(f[0].c_str());
    info.synth = f[1] == "1";
    parseCid(f[2], info.cid);
    info.name = f[3];
    info.path = f[4];
    return info.kind == 1 || info.kind == 2;
}

std::string lineOf(const ScanItem& p) {
    std::string name = p.name;
    for (char& c : name)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return std::to_string(p.kind) + '\t' + (p.synth ? '1' : '0') + '\t' + hexCid(p.cid) + '\t' + name + '\t' + p.path;
}

void scanFile(const std::filesystem::path& file, int kind, std::vector<ScanItem>& plugs) {
    std::string name;
    bool synth = false;
    std::wstring bin = file.wstring();
    std::string saved = file.string();
    if (kind == 2) {
        bin = vst3Binary(file);
        if (bin.empty()) return;
        saved = file.string();
        auto opened = openVst3(bin, nullptr, true, name);
        if (!opened || !opened->factory) return;
        using Count = int32_t(__stdcall*)(void*);
        using Info2 = int32_t(__stdcall*)(void*, int32_t, void*);
        void* factory2 = query(opened->factory, 0x0007B650, 0xF24B4C0B, 0xA464EDB9, 0xF00B2ABB);
        void* factory = factory2 ? factory2 : opened->factory;
        const int n = vt<Count>(factory, 4)(factory);
        const bool second = factory2 != nullptr;
        for (int i = 0; i < n && i < 64; ++i) {
            alignas(8) char info[2048] = {};
            if (second) {
                if (vt<Info2>(factory, 7)(factory, i, info) != kOk) continue;
            } else if (vt<Info2>(factory, 5)(factory, i, info) != kOk) {
                continue;
            }
            std::string cat(info + 20, info + 52);
            std::string nm(info + 52, info + 116);
            cat.resize(std::strlen(info + 20));
            nm.resize(std::strlen(info + 52));
            if (cat.find("Audio Module") == std::string::npos) continue;
            std::string sub = second ? std::string(info + 120, info + 248) : "";
            sub.resize(std::min(sub.size(), std::strlen(info + 120)));
            ScanItem item;
            item.kind = 2;
            item.path = saved;
            item.name = nm.empty() ? file.stem().string() : nm;
            item.synth = looksInstrument(sub, nm);
            std::memcpy(item.cid, info, 16);
            plugs.push_back(std::move(item));
        }
        if (g_scanChild) {
            (void)opened.release(); // leak on purpose, see g_scanChild
            return;
        }
        release(factory2);
        return;
    }
    if (isPe32(bin)) {
        std::string n32;
        bool s32 = false;
        if (!bridgeScan(bin, n32, s32)) return;
        ScanItem item32;
        item32.kind = 1;
        item32.path = saved;
        item32.name = n32 + " (32-bit)";
        item32.synth = s32;
        plugs.push_back(std::move(item32));
        return;
    }
    auto opened = openVst2(bin, name, synth, true);
    if (!opened) return;
    ScanItem item;
    item.kind = 1;
    item.path = saved;
    item.name = name.empty() ? file.stem().string() : name;
    item.synth = synth;
    plugs.push_back(std::move(item));
}

std::string scanFileIsolatedImpl(const std::filesystem::path& file, int kind, std::ofstream& log, std::vector<ScanItem>& out) {
    wchar_t self[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH * 2);
    static std::atomic<int> counter{0};
    wchar_t tmpDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tmpDir);
    const std::wstring outFile = std::wstring(tmpDir) + L"pt4scan64_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
                                 std::to_wstring(counter++) + L".txt";
    std::error_code ec;
    std::filesystem::remove(outFile, ec);
    std::wstring cmd = L"\"" + std::wstring(self) + L"\" --pt4scan " + std::to_wstring(kind) + L" \"" + file.wstring() + L"\" \"" +
                       outFile + L"\"";
    const std::string shown = file.string();
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    const std::wstring dir = file.parent_path().wstring();
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.empty() ? nullptr : dir.c_str(),
                        &si, &pi)) {
        log << "ERROR could not start scanner\t" << shown << "\n";
        return "error: scanner did not start";
    }
    CloseHandle(pi.hThread);
    const DWORD wr = WaitForSingleObject(pi.hProcess, 30000);
    DWORD code = 0;
    if (wr != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
    else GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    std::vector<ScanItem> found;
    bool done = false;
    {
        std::ifstream in{std::filesystem::path(outFile)};
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("#done", 0) == 0) {
                done = true;
                continue;
            }
            ScanItem info;
            if (parseLine(line, info)) found.push_back(std::move(info));
        }
    }
    std::filesystem::remove(outFile, ec);
    if (!done) {
        char hex[16];
        std::snprintf(hex, sizeof hex, "0x%08lX", static_cast<unsigned long>(code));
        log << (wr != WAIT_OBJECT_0 ? std::string("TIMEOUT (30 s)") : std::string("CRASH ") + hex) << "\t" << shown << "\n";
        log.flush();
        return wr != WAIT_OBJECT_0 ? "timeout" : "crashed (skipped)";
    }
    if (found.empty()) log << "SKIP (not a plugin / failed to load)\t" << shown << "\n";
    std::string res = found.empty() ? "not a plugin" : std::string();
    for (auto& f : found) {
        log << "OK " << (f.synth ? "inst" : "fx  ") << "\t" << f.name << "\t" << shown << "\n";
        if (!res.empty()) res += ", ";
        res += (f.kind == 1 ? "VST2 " : "VST3 ") + std::string(f.synth ? "inst " : "fx ") + f.name;
        out.push_back(std::move(f));
    }
    log.flush();
    return res;
}

} // namespace

// Roland Cloud instruments give no preset name to the host (one program, empty name), but their
// saved state holds the tone name as a run of 8-byte records: 32-bit address (big-endian, +4 each)
// and a value whose low two bytes are two characters ("SY", " A", "nt", ... -> "SY Anthrax").
// (from FT3)
static std::string nameInChunk(const std::vector<uint8_t>& c) {
    auto printable = [](uint8_t b) { return b >= 32 && b < 127; };
    for (size_t i = 0; i + 8 <= c.size(); ++i) {
        size_t j = i;
        uint32_t prev = 0;
        int n = 0, letters = 0;
        std::string s;
        while (j + 8 <= c.size()) {
            const uint32_t a = (uint32_t(c[j]) << 24) | (uint32_t(c[j + 1]) << 16) | (uint32_t(c[j + 2]) << 8) | c[j + 3];
            const uint8_t* v = &c[j + 4];
            if (v[0] || v[1] || !printable(v[2]) || !printable(v[3])) break;
            if (n && a != prev + 4) break;
            s.push_back(char(v[2]));
            s.push_back(char(v[3]));
            letters += (std::isalpha(v[2]) ? 1 : 0) + (std::isalpha(v[3]) ? 1 : 0);
            prev = a;
            ++n;
            j += 8;
        }
        if (n >= 4 && letters >= 2) {
            while (!s.empty() && s.back() == ' ') s.pop_back();
            while (!s.empty() && s.front() == ' ') s.erase(s.begin());
            return s;
        }
    }
    return {};
}

struct ChunkName {
    std::string name;
    DWORD seenInput = 0;
    DWORD readAt = 0;
    bool init = false;
};
static std::map<const Instance*, ChunkName> g_chunkNames;

void forgetPresetState(const Instance* p) { g_chunkNames.erase(p); }

std::string presetNameOf(Instance& p) {
    std::string n = p.currentProgramName();
    while (!n.empty() && (n.back() == ' ' || n.back() == '\0')) n.pop_back();
    if (n.empty() && p.programCount() <= 1) {
        // no name from the plugin: look in its saved state (see nameInChunk). Read once at the
        // start and then only after the user did something in one of the plugin's windows.
        ChunkName& st = g_chunkNames[&p];
        LASTINPUTINFO li{};
        li.cbSize = sizeof li;
        GetLastInputInfo(&li);
        bool want = !st.init;
        // while its window is open: after any input has settled (a pick in the plugin's own list
        // can come from a pop-up or the keyboard), and every 2 s as a fallback
        HWND top = static_cast<HWND>(p.editorWindow());
        if (!want && top && IsWindow(top) && IsWindowVisible(top)) {
            const DWORD now = GetTickCount();
            if (li.dwTime != st.seenInput && now - li.dwTime > 350) want = true;
            if (now - st.readAt > 2000) want = true;
        }
        if (want) {
            st.init = true;
            st.seenInput = li.dwTime;
            st.readAt = GetTickCount();
            st.name = nameInChunk(p.chunk());
        }
        n = st.name;
    }
    return n;
}

void setHostTiming(double rate, int tempo) {
    if (rate >= 8000.0) g_rate = rate;
    if (tempo >= 32) g_tempo = tempo;
}
void setEditorOwner(void* hwnd) { g_owner = static_cast<HWND>(hwnd); }
void setEditorClosedCallback(void (*fn)()) { g_editorClosed = fn; }
const char* vst3Folder() { return "C:\\Program Files\\Common Files\\VST3"; }
bool isPe32File(const std::string& path) { return isPe32(std::filesystem::path(path).wstring()); }

std::unique_ptr<Instance> open(int kind, const std::string& path, const uint8_t* cid, std::string& err) {
    const std::filesystem::path fp(path);
    if (kind == 1) {
        if (isPe32(fp.wstring())) {
            auto bridged = std::make_unique<BridgedVst2>();
            if (!bridged->start(fp.wstring(), err)) return nullptr;
            return bridged;
        }
        std::string name;
        bool synth = false;
        auto p = openVst2(fp.wstring(), name, synth, false);
        if (!p || !p->fx) {
            err = "could not open VST2 " + path;
            return nullptr;
        }
        return p;
    }
    const auto bin = vst3Binary(fp);
    if (bin.empty()) {
        err = "VST3 binary missing in " + path;
        return nullptr;
    }
    uint8_t zero[16] = {};
    return openVst3(bin, cid ? cid : zero, false, err);
}

std::string scanFileIsolated(const std::string& file, int kind, std::ofstream& log, std::vector<ScanItem>& out) {
    return scanFileIsolatedImpl(std::filesystem::path(file), kind, log, out);
}

int scanChild() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv || argc < 5 || std::wstring(argv[1]) != L"--pt4scan") return -1;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g_scanChild = true;
    const int kind = _wtoi(argv[2]);
    const std::filesystem::path file(argv[3]);
    const std::wstring outFile = argv[4];
    auto* plugs = new std::vector<ScanItem>; // never freed: the process ends with TerminateProcess below
    scanFile(file, kind, *plugs);
    if (FILE* f = _wfopen(outFile.c_str(), L"wb")) {
        for (const ScanItem& p : *plugs) std::fprintf(f, "%s\n", lineOf(p).c_str());
        std::fprintf(f, "#done\n");
        std::fclose(f);
    }
    // skip DLL unload and static destructors: plugins often crash there
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

} // namespace pt4ph

