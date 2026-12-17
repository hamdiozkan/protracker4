// pt4-pluginserver32: 32-bit helper process that hosts 32-bit VST2 plugins for the
// 64-bit ProTracker41_Native.exe (taken from FastTracker 3). Audio / MIDI travel through shared memory (see pt4_plugbridge.h);
// the plugin editor opens as a window of this process.
//
// Threads: a worker thread answers the host (audio, MIDI, parameters) so that the
// audio never waits on the GUI. Editor, preset and chunk calls are handed to the
// GUI thread with SendMessage, which is also served inside modal loops (window
// drag / resize, menus, file dialogs), so those no longer stall the bridge.
//
// Usage:
//   pt4-pluginserver32.exe <plugin.dll> <tag> <parentPid> [protocol]   (hosting mode)
//   pt4-pluginserver32.exe --scan <plugin.dll> <outfile>    (writes "name\nsynth\n")

#include "pt4_plugbridge.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cwctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <string>
#include <vector>

using namespace pt4bridge;

namespace {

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

using Dispatch = intptr_t(__cdecl*)(AEffect*, int32_t, int32_t, intptr_t, void*, float);
using SetParamFn = void(__cdecl*)(AEffect*, int32_t, float);
using GetParamFn = float(__cdecl*)(AEffect*, int32_t);
using ProcessFn = void(__cdecl*)(AEffect*, float**, float**, int32_t);
using MainFn = AEffect*(__cdecl*)(intptr_t(__cdecl*)(AEffect*, int32_t, int32_t, intptr_t, void*, float));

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

constexpr int kBarH = 26;
constexpr int kComboId = 1001;
constexpr int kPaneId = 1002;

// Which name to show for the current preset (from FT3): the "current program" name (Serum renames
// it when a preset is loaded) or the bank list at the current index (Roland Cloud loads tones into
// the list). The one that changed last wins.
struct NamePick {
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
} g_namePick;

AEffect* g_fx = nullptr;
Dispatch g_disp = nullptr;
HMODULE g_lib = nullptr;
HWND g_win = nullptr;
bool g_editOpen = false;
Block* g_blk = nullptr;
std::atomic<int> g_rate{44100};
HWND g_ctl = nullptr; // hidden message window on the GUI thread
HANDLE g_req = nullptr;
HANDLE g_ack = nullptr;
HANDLE g_parent = nullptr;
std::atomic<DWORD> g_audioTid{0}; // thread that calls processReplacing
bool g_single = false;             // audio and GUI on one thread

// Plugins listed (part of the file name, one per line) in pt4-pluginserver32-single.txt
// next to this exe run single-threaded. Built in: reFX Nexus.
bool singleThreadFor(const std::wstring& dll) {
    std::wstring name = dll.substr(dll.find_last_of(L"\\/") == std::wstring::npos ? 0 : dll.find_last_of(L"\\/") + 1);
    for (auto& c : name) c = wchar_t(towlower(c));
    std::vector<std::wstring> keys{L"nexus"};
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring listPath = exe;
    const size_t slash = listPath.find_last_of(L"\\/");
    listPath = (slash == std::wstring::npos ? L"" : listPath.substr(0, slash + 1)) + L"pt4-pluginserver32-single.txt";
    if (FILE* f = _wfopen(listPath.c_str(), L"r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            std::wstring k;
            for (const char* p = line; *p; ++p)
                if (*p != '\r' && *p != '\n' && *p != ' ' && *p != '\t') k.push_back(wchar_t(std::tolower(static_cast<unsigned char>(*p))));
            if (k == L"-nexus") keys.erase(std::remove(keys.begin(), keys.end(), L"nexus"), keys.end());
            else if (!k.empty() && k[0] != L'#') keys.push_back(k);
        }
        std::fclose(f);
    }
    for (const auto& k : keys)
        if (k == L"*" || name.find(k) != std::wstring::npos) return true;
    return false;
}
// Diagnostics: pt4-pluginserver32.log next to the exe (host calls of the plugin,
// mouse clicks in the editor). Capped so it never grows big.
FILE* g_log = nullptr;
int g_logLines = 0;
void dlog(const char* fmt, ...) {
    if (!g_log || g_logLines > 4000) return;
    ++g_logLines;
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(g_log, "%02d:%02d:%02d.%03d [%s] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
                 GetCurrentThreadId() == g_audioTid.load() ? "audio" : "gui");
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(g_log, fmt, ap);
    va_end(ap);
    std::fputc('\n', g_log);
    std::fflush(g_log);
}
void openLog() {
    wchar_t exe[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring path = exe;
    const size_t slash = path.find_last_of(L"\\/");
    const std::wstring dir = slash == std::wstring::npos ? L"" : path.substr(0, slash + 1);
    // off unless pt4-pluginserver32-debug.txt sits next to the exe
    if (GetFileAttributesW((dir + L"pt4-pluginserver32-debug.txt").c_str()) == INVALID_FILE_ATTRIBUTES) return;
    g_log = _wfopen((dir + L"pt4-pluginserver32.log").c_str(), L"w");
}
HHOOK g_mouseHook = nullptr;
LRESULT CALLBACK mouseHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && lp) {
        const MOUSEHOOKSTRUCT* m = reinterpret_cast<const MOUSEHOOKSTRUCT*>(lp);
        const char* what = nullptr;
        switch (wp) {
        case WM_LBUTTONDOWN: what = "LBUTTONDOWN"; break;
        case WM_LBUTTONUP: what = "LBUTTONUP"; break;
        case WM_LBUTTONDBLCLK: what = "LBUTTONDBLCLK"; break;
        case WM_NCLBUTTONDOWN: what = "NCLBUTTONDOWN"; break;
        case WM_NCLBUTTONDBLCLK: what = "NCLBUTTONDBLCLK"; break;
        case WM_RBUTTONDOWN: what = "RBUTTONDOWN"; break;
        default: break;
        }
        if (what) {
            char cls[64] = {};
            GetClassNameA(m->hwnd, cls, sizeof cls);
            const LONG_PTR style = GetClassLongPtrA(m->hwnd, GCL_STYLE);
            dlog("mouse %s hwnd %p class '%s' dblclks %d at %ld,%ld fg %p", what, static_cast<void*>(m->hwnd), cls,
                 (style & CS_DBLCLKS) ? 1 : 0, m->pt.x, m->pt.y, static_cast<void*>(GetForegroundWindow()));
        }
    }
    return CallNextHookEx(g_mouseHook, code, wp, lp);
}
struct Stats {
    int process = 0, frames = 0, notes = 0, raw = 0, setParam = 0, getParam = 0, idle = 0, rateChange = 0;
    int lastRate = 0;
    DWORD since = 0;
} g_st;
void statTick() {
    const DWORD now = GetTickCount();
    if (!g_st.since) g_st.since = now;
    if (now - g_st.since < 1000) return;
    dlog("1s: process %d (frames %d, rate %d) notes %d raw %d setParam %d getParam %d editIdle %d rateChanges %d",
         g_st.process, g_st.frames, g_st.lastRate, g_st.notes, g_st.raw, g_st.setParam, g_st.getParam, g_st.idle, g_st.rateChange);
    // what Nexus-like plugins show after a preset load: program number/name and memory in use
    static int lastProg = -2;
    static std::string lastName;
    if (g_fx && g_disp) {
        const int prog = int(g_disp(g_fx, 3, 0, 0, nullptr, 0.f));
        char nm[256] = {};
        g_disp(g_fx, 5, 0, 0, nm, 0.f);
        if (prog != lastProg || lastName != nm) {
            MEMORYSTATUSEX ms{};
            ms.dwLength = sizeof ms;
            GlobalMemoryStatusEx(&ms);
            dlog("program %d '%s'  (32-bit address space used %llu MB of %llu MB)", prog, nm,
                 (ms.ullTotalVirtual - ms.ullAvailVirtual) >> 20, ms.ullTotalVirtual >> 20);
            lastProg = prog;
            lastName = nm;
        }
    }
    const int keep = g_st.lastRate;
    g_st = Stats{};
    g_st.lastRate = keep;
    g_st.since = now;
}
// Windows only makes double clicks for window classes with CS_DBLCLKS. reFX Nexus' class has
// none, so the second click of a pair also goes out as WM_LBUTTONDBLCLK, as other hosts' do.
HWND g_lastDownWnd = nullptr;
DWORD g_lastDownTime = 0;
POINT g_lastDownPt{};
void dispatchWithDblClk(MSG& msg) {
    const bool down = msg.message == WM_LBUTTONDOWN;
    bool synth = false;
    if (down && !(GetClassLongPtrW(msg.hwnd, GCL_STYLE) & CS_DBLCLKS)) {
        const POINT pt{short(LOWORD(msg.lParam)), short(HIWORD(msg.lParam))};
        if (msg.hwnd == g_lastDownWnd && msg.time - g_lastDownTime <= GetDoubleClickTime() &&
            std::abs(pt.x - g_lastDownPt.x) <= GetSystemMetrics(SM_CXDOUBLECLK) / 2 &&
            std::abs(pt.y - g_lastDownPt.y) <= GetSystemMetrics(SM_CYDOUBLECLK) / 2) {
            synth = true;
            g_lastDownWnd = nullptr;
        } else {
            g_lastDownWnd = msg.hwnd;
            g_lastDownTime = msg.time;
            g_lastDownPt = pt;
        }
    }
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
    if (synth) dlog("double click pair (no CS_DBLCLKS) on hwnd %p", static_cast<void*>(msg.hwnd)); // logged only
}
constexpr UINT kMsgHandle = WM_APP + 1;
constexpr UINT kMsgQuit = WM_APP + 2;

intptr_t __cdecl audioMaster(AEffect* fx, int32_t opcode, int32_t index, intptr_t value, void* ptr, float opt) {
    if (opcode != 7 && opcode != 0 && opcode != 23 && opcode != 6) {
        if (opcode == 37 && ptr) dlog("host call %d canDo '%s'", opcode, static_cast<const char*>(ptr));
        else dlog("host call %d index %d value %ld opt %g", opcode, index, long(value), double(opt));
    }
    switch (opcode) {
    case 1: return 2400;
    case 6: return 1;
    case 7: {
        struct VstTimeInfo {
            double samplePos, sampleRate, nanoSeconds, ppqPos, tempo, barStartPos, cycleStartPos, cycleEndPos;
            int32_t timeSigNumerator, timeSigDenominator, smpteOffset, smpteFrameRate, samplesToNextClock, flags;
        };
        static VstTimeInfo ti{};
        ti.sampleRate = g_rate.load();
        ti.tempo = 125.0;
        ti.timeSigNumerator = 4;
        ti.timeSigDenominator = 4;
        ti.flags = (1 << 10) | (1 << 13);
        return reinterpret_cast<intptr_t>(&ti);
    }
    case 3: // audioMasterIdle: the plugin asks for editor idle (single-threaded: answered as before)
        if (g_single) return 0;
        if (g_editOpen && g_disp && GetCurrentThreadId() != g_audioTid.load()) g_disp(g_fx, 19, 0, 0, nullptr, 0.f);
        return 1;
    case 13: return g_single ? 0 : 1; // audioMasterNeedIdle
    case 14: return 1;
    case 23: // audioMasterGetCurrentProcessLevel: 1 = GUI thread, 2 = audio thread
        if (g_single) return 0; // unknown, as single-threaded hosts answer
        return GetCurrentThreadId() == g_audioTid.load() ? 2 : 1;
    case 15:
        if (g_win && index > 0 && value > 0) {
            const int barH = GetDlgItem(g_win, kComboId) ? kBarH : 0;
            RECT outer{0, 0, index, int(value) + barH};
            AdjustWindowRect(&outer, WS_OVERLAPPEDWINDOW, FALSE);
            SetWindowPos(g_win, nullptr, 0, 0, outer.right - outer.left, outer.bottom - outer.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            return 1;
        }
        return 0;
    case 16: return g_rate.load();
    case 17: return 512;
    case 32:
        if (ptr) std::snprintf(static_cast<char*>(ptr), 64, "Protracker 4.1");
        return ptr ? 1 : 0;
    case 33:
        if (ptr) std::snprintf(static_cast<char*>(ptr), 64, "PT4 VST Host");
        return ptr ? 1 : 0;
    case 34: return 1;
    case 37: return ptr ? 1 : 0;
    case 42: return 1;
    default: return 0;
    }
    (void)fx;
}

// Old 32-bit plugins keep Windows' millisecond counter in a signed 32-bit int. After 24.8 days
// of uptime it turns negative and their own double-click test fails (reFX Nexus 2). The
// plugin's imports of the counters are pointed at versions that count from server start.
DWORD g_tickBase = 0;
DWORD WINAPI pt4GetTickCount() { return GetTickCount() - g_tickBase; }
LONG WINAPI pt4GetMessageTime() { return LONG(DWORD(GetMessageTime()) - g_tickBase); }
DWORD WINAPI pt4TimeGetTime() {
    using Fn = DWORD(WINAPI*)();
    static Fn real = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(LoadLibraryW(L"winmm.dll"), "timeGetTime")));
    return (real ? real() : GetTickCount()) - g_tickBase;
}
void patchImports(HMODULE mod) {
    auto* base = reinterpret_cast<uint8_t*>(mod);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return;
    int patched = 0;
    for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (!imp->OriginalFirstThunk || !imp->FirstThunk) continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->OriginalFirstThunk);
        auto* funcs = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++funcs) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            const char* fn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name;
            void* repl = nullptr;
            if (!std::strcmp(fn, "GetTickCount")) repl = reinterpret_cast<void*>(&pt4GetTickCount);
            else if (!std::strcmp(fn, "GetMessageTime")) repl = reinterpret_cast<void*>(&pt4GetMessageTime);
            else if (!std::strcmp(fn, "timeGetTime")) repl = reinterpret_cast<void*>(&pt4TimeGetTime);
            if (!repl) continue;
            DWORD old = 0;
            if (VirtualProtect(&funcs->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) {
                funcs->u1.Function = reinterpret_cast<uintptr_t>(repl);
                VirtualProtect(&funcs->u1.Function, sizeof(void*), old, &old);
                ++patched;
            }
        }
    }
    dlog("time imports redirected: %d (uptime %lu ms)", patched, static_cast<unsigned long>(GetTickCount()));
}

bool loadPlugin(const std::wstring& path, std::string& err) {
    g_lib = LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!g_lib) {
        err = "could not load";
        return false;
    }
    // keep the counter well below 2^31 for as long as the server runs
    g_tickBase = GetTickCount() - 1000;
    patchImports(g_lib);
    auto entry = reinterpret_cast<MainFn>(reinterpret_cast<void*>(GetProcAddress(g_lib, "VSTPluginMain")));
    if (!entry) entry = reinterpret_cast<MainFn>(reinterpret_cast<void*>(GetProcAddress(g_lib, "main")));
    if (!entry) {
        err = "no entry point";
        return false;
    }
    g_fx = entry(audioMaster);
    if (!g_fx || g_fx->magic != 0x56737450) {
        err = "not a VST2 plugin";
        return false;
    }
    g_disp = reinterpret_cast<Dispatch>(g_fx->dispatcher);
    if (!g_disp) {
        err = "no dispatcher";
        return false;
    }
    g_disp(g_fx, 0, 0, 0, nullptr, 0.f);
    return true;
}

void startProcessing() {
    g_disp(g_fx, 10, 0, 0, nullptr, float(g_rate.load()));
    g_disp(g_fx, 11, 0, 512, nullptr, 0.f);
    g_disp(g_fx, 12, 0, 1, nullptr, 0.f);
    g_disp(g_fx, 71, 0, 0, nullptr, 0.f);
}

std::string pluginName() {
    char buf[64] = {};
    g_disp(g_fx, 45, 0, 0, buf, 0.f);
    return buf[0] ? buf : "VST2";
}

bool pluginIsSynth() {
    const intptr_t cat = g_disp(g_fx, 35, 0, 0, nullptr, 0.f);
    return (g_fx->flags & (1 << 8)) != 0 || cat == 2 || cat == 11;
}

void closeEditorWindow() {
    if (g_editOpen) g_disp(g_fx, 15, 0, 0, nullptr, 0.f);
    g_editOpen = false;
    g_fx->user = nullptr;
    if (g_win) {
        HWND w = g_win;
        g_win = nullptr;
        DestroyWindow(w);
    }
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CLOSE:
        closeEditorWindow();
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == kComboId && HIWORD(wp) == CBN_SELCHANGE) {
            const int sel = int(SendMessageW(reinterpret_cast<HWND>(lp), CB_GETCURSEL, 0, 0));
            if (sel >= 0 && g_disp) g_disp(g_fx, 2, 0, sel, nullptr, 0.f);
            return 0;
        }
        break;
    case WM_SIZE: {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HWND cb = GetDlgItem(hwnd, kComboId);
        HWND pane = GetDlgItem(hwnd, kPaneId);
        const int barH = cb ? kBarH : 0;
        if (cb) SetWindowPos(cb, nullptr, 4, 2, std::max(80, int(rc.right) - 8), 240, SWP_NOZORDER);
        if (pane) SetWindowPos(pane, nullptr, 0, barH, rc.right, std::max(1, int(rc.bottom) - barH), SWP_NOZORDER);
        return 0;
    }
    case WM_TIMER:
        if (g_editOpen && g_disp) g_disp(g_fx, 19, 0, 0, nullptr, 0.f);
        ++g_st.idle;
        if (g_log) statTick();
        return 0;
    default: break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

std::wstring widen(const char* s) {
    const int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    std::wstring w(n > 1 ? static_cast<size_t>(n - 1) : 0, L'\0');
    if (n > 1) MultiByteToWideChar(CP_ACP, 0, s, -1, w.data(), n);
    return w;
}

int openEditorWindow() {
    if (g_editOpen && g_win) {
        ShowWindow(g_win, SW_SHOWNORMAL);
        SetForegroundWindow(g_win);
        return 1;
    }
    if (!g_fx || !g_disp) return 0;
    struct ERect {
        int16_t top, left, bottom, right;
    };
    ERect* rect = nullptr;
    g_disp(g_fx, 13, 0, 0, &rect, 0.f);
    int w = 640, h = 400;
    if (rect && rect->right > rect->left && rect->bottom > rect->top) {
        w = rect->right - rect->left;
        h = rect->bottom - rect->top;
    }
    static bool ready = false;
    if (!ready) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = wndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorA(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.lpszClassName = L"PT4PluginServerWnd";
        RegisterClassW(&wc);
        ready = true;
    }
    const int nProg = g_fx->numPrograms;
    const int barH = nProg > 1 ? kBarH : 0;
    RECT rc{0, 0, std::max(120, w), std::max(80, h) + barH};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    char nameA[64] = {};
    g_disp(g_fx, 45, 0, 0, nameA, 0.f);
    const std::wstring title = widen(nameA[0] ? nameA : "VST2");
    g_win = CreateWindowExW(0, L"PT4PluginServerWnd", title.c_str(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                            CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr,
                            GetModuleHandleW(nullptr), nullptr);
    if (!g_win) return 0;
    if (barH > 0) {
        HWND cb = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST, 4, 2,
                                  std::max(80, w - 8), 240, g_win, reinterpret_cast<HMENU>(static_cast<intptr_t>(kComboId)),
                                  GetModuleHandleW(nullptr), nullptr);
        if (cb) {
            SendMessageW(cb, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
            const int cap = std::min(nProg, 256);
            for (int i = 0; i < cap; ++i) {
                char nm[64] = {};
                if (g_disp(g_fx, 29, i, 0, nm, 0.f) == 0 || !nm[0]) std::snprintf(nm, sizeof nm, "Preset %d", i + 1);
                const std::wstring wn = widen(nm);
                SendMessageW(cb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(wn.c_str()));
            }
            const int cur = int(g_disp(g_fx, 3, 0, 0, nullptr, 0.f));
            SendMessageW(cb, CB_SETCURSEL, std::clamp(cur, 0, std::max(0, cap - 1)), 0);
        }
    }
    HWND pane = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, barH,
                                std::max(120, w), std::max(80, h), g_win, reinterpret_cast<HMENU>(static_cast<intptr_t>(kPaneId)),
                                GetModuleHandleW(nullptr), nullptr);
    g_fx->user = g_win;
    ShowWindow(g_win, SW_SHOW);
    UpdateWindow(g_win);
    const bool hasEditor = (g_fx->flags & 1) != 0;
    const intptr_t opened = g_disp(g_fx, 14, 0, 0, pane ? pane : g_win, 0.f);
    if (opened == 0 && !hasEditor) {
        g_fx->user = nullptr;
        DestroyWindow(g_win);
        g_win = nullptr;
        return 0;
    }
    g_editOpen = true;
    SetTimer(g_win, 1, 30, nullptr);
    SetForegroundWindow(g_win);
    g_disp(g_fx, 13, 0, 0, &rect, 0.f);
    if (rect && rect->right > rect->left && rect->bottom > rect->top) {
        RECT outer{0, 0, rect->right - rect->left, (rect->bottom - rect->top) + barH};
        AdjustWindowRect(&outer, WS_OVERLAPPEDWINDOW, FALSE);
        SetWindowPos(g_win, nullptr, 0, 0, outer.right - outer.left, outer.bottom - outer.top, SWP_NOMOVE | SWP_NOZORDER);
    }
    return 1;
}

void processBlock(Block& b) {
    const int n = std::clamp(b.frames, 0, kMaxFrames);
    if (!g_fx || !g_fx->processReplacing || n <= 0) {
        b.result = 0;
        return;
    }
    ++g_st.process;
    g_st.frames += n;
    g_st.lastRate = b.rate;
    for (int i = 0; i < std::clamp(b.nNotes, 0, kMaxNotes); ++i) (b.notes[i].on == 2 ? g_st.raw : g_st.notes)++;
    if (b.rate > 0 && b.rate != g_rate.load()) {
        ++g_st.rateChange;
        dlog("sample rate change %d -> %d", g_rate.load(), b.rate);
        g_rate = b.rate;
        // sample rate may only change while suspended
        g_disp(g_fx, 12, 0, 0, nullptr, 0.f);
        g_disp(g_fx, 10, 0, 0, nullptr, float(b.rate));
        g_disp(g_fx, 11, 0, 512, nullptr, 0.f);
        g_disp(g_fx, 12, 0, 1, nullptr, 0.f);
    }
    const int count = std::clamp(b.nNotes, 0, kMaxNotes);
    if (count > 0) {
        VstMidi midi[kMaxNotes];
        struct Ev {
            int32_t num;
            intptr_t reserved;
            void* data[kMaxNotes];
        } ev{};
        for (int i = 0; i < count; ++i) {
            std::memset(&midi[i], 0, sizeof(midi[i]));
            midi[i].type = 1;
            midi[i].byteSize = 32;
            midi[i].delta = std::max(0, b.notes[i].offset);
            midi[i].flags = 1;
            if (b.notes[i].on == 2) { // raw CC / pitch bend
                midi[i].midi[0] = char(b.notes[i].midi & 0xFF);
                midi[i].midi[1] = char((b.notes[i].midi >> 8) & 0x7F);
                midi[i].midi[2] = char((b.notes[i].midi >> 16) & 0x7F);
            } else {
                const int vel = std::clamp(int(b.notes[i].vel * 127.f), 1, 127);
                midi[i].midi[0] = char(b.notes[i].on ? 0x90 : 0x80);
                midi[i].midi[1] = char(std::clamp(b.notes[i].midi, 0, 127));
                midi[i].midi[2] = char(b.notes[i].on ? vel : 0);
            }
            ev.data[i] = &midi[i];
        }
        ev.num = count;
        g_disp(g_fx, 25, 0, 0, &ev, 0.f);
    }
    const int nIn = std::max(2, g_fx->numInputs);
    const int nOut = std::max(2, g_fx->numOutputs);
    static std::vector<float> dummyIn, dummyOut;
    dummyIn.assign(static_cast<size_t>(n), 0.f);
    dummyOut.assign(static_cast<size_t>(n), 0.f);
    std::vector<float*> ins(static_cast<size_t>(nIn), dummyIn.data());
    std::vector<float*> outs(static_cast<size_t>(nOut), dummyOut.data());
    ins[0] = b.in[0];
    ins[1] = b.in[1];
    outs[0] = b.out[0];
    outs[1] = b.out[1];
    reinterpret_cast<ProcessFn>(g_fx->processReplacing)(g_fx, ins.data(), outs.data(), n);
    b.result = 1;
}

void handle(Block& b) {
    if (b.cmd != kProcess && b.cmd != kGetParam && b.cmd != kSetParam) dlog("host command %d a %d", b.cmd, b.a);
    switch (b.cmd) {
    case kProcess: processBlock(b); break;
    case kSetParam:
        ++g_st.setParam;
        if (g_fx->setParameter) reinterpret_cast<SetParamFn>(g_fx->setParameter)(g_fx, b.a, std::clamp(b.f, 0.f, 1.f));
        b.result = 1;
        break;
    case kGetParam:
        ++g_st.getParam;
        b.f = g_fx->getParameter ? reinterpret_cast<GetParamFn>(g_fx->getParameter)(g_fx, b.a) : 0.f;
        b.result = 1;
        break;
    case kParamName: {
        char nm[64] = {};
        g_disp(g_fx, 8, b.a, 0, nm, 0.f);
        nm[63] = 0;
        std::snprintf(b.text, sizeof b.text, "%s", nm[0] ? nm : "");
        b.result = 1;
        break;
    }
    case kSetProgram:
        g_disp(g_fx, 2, 0, b.a, nullptr, 0.f);
        b.result = 1;
        break;
    case kProgramName: {
        char nm[256] = {};
        intptr_t ok = 0;
        if (b.a < 0) { // current preset: the name that changed last (see NamePick), and its index
            const int prog = int(g_disp(g_fx, 3, 0, 0, nullptr, 0.f));
            char n5[256] = {}, n29[256] = {};
            g_disp(g_fx, 5, 0, 0, n5, 0.f);
            if (prog >= 0 && prog < g_fx->numPrograms && g_disp(g_fx, 29, prog, 0, n29, 0.f) == 0) n29[0] = 0;
            n5[255] = n29[255] = 0;
            std::snprintf(nm, sizeof nm, "%s", g_namePick.choose(prog, n5, n29).c_str());
            b.b = prog;
            ok = nm[0] != 0;
        } else {
            ok = g_disp(g_fx, 29, b.a, 0, nm, 0.f);
        }
        nm[255] = 0;
        std::snprintf(b.text, sizeof b.text, "%s", (ok && nm[0]) ? nm : "");
        b.result = 1;
        break;
    }
    case kGetChunk: {
        b.chunkSize = 0;
        if (g_fx->flags & (1 << 5)) {
            void* data = nullptr;
            const intptr_t n = g_disp(g_fx, 23, 1, 0, &data, 0.f);
            if (n > 0 && n <= kChunkMax && data) {
                std::memcpy(b.chunk, data, static_cast<size_t>(n));
                b.chunkSize = int32_t(n);
            }
        }
        b.result = 1;
        break;
    }
    case kSetChunk:
        if (b.chunkSize > 0 && b.chunkSize <= kChunkMax) g_disp(g_fx, 24, 1, b.chunkSize, b.chunk, 0.f);
        b.result = 1;
        break;
    case kOpenEditor:
        b.result = openEditorWindow();
        b.editorHwnd = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(g_win));
        break;
    case kCloseEditor:
        closeEditorWindow();
        b.result = 1;
        break;
    default: b.result = 0; break;
    }
}

int scanMode(const std::wstring& dll, const std::wstring& outFile) {
    std::string err;
    if (!loadPlugin(dll, err)) return 2;
    const std::string name = pluginName();
    const bool synth = pluginIsSynth();
    FILE* f = _wfopen(outFile.c_str(), L"wb");
    if (!f) return 3;
    std::fprintf(f, "%s\n%d\n", name.c_str(), synth ? 1 : 0);
    std::fclose(f);
    // no effClose / FreeLibrary: many plugins crash there, and the result is already written
    TerminateProcess(GetCurrentProcess(), 0);
    return 0;
}

// Commands that touch the editor or that plugins expect from the GUI thread.
bool guiCommand(int cmd) {
    switch (cmd) {
    case kProcess:
    case kSetParam:
    case kGetParam:
    case kQuit: return false;
    default: return true;
    }
}

LRESULT CALLBACK ctlProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == kMsgHandle) {
        if (g_blk) handle(*g_blk);
        return 0;
    }
    if (msg == kMsgQuit) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

DWORD WINAPI workerMain(void*) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    g_audioTid = GetCurrentThreadId();
    Block& b = *g_blk;
    HANDLE waits[2] = {g_req, g_parent};
    const DWORD nWaits = g_parent ? 2 : 1;
    for (;;) {
        const DWORD r = WaitForMultipleObjects(nWaits, waits, FALSE, INFINITE);
        if (r != WAIT_OBJECT_0) break; // parent gone or wait failed
        const int32_t seq = b.seq;
        bool quit = false;
        if (b.cmd == kQuit) {
            quit = true;
            b.result = 1;
        } else if (guiCommand(b.cmd)) {
            SendMessageW(g_ctl, kMsgHandle, 0, 0);
        } else {
            handle(b);
        }
        b.cmd = kNone;
        b.ackSeq = seq;
        SetEvent(g_ack);
        if (quit) break;
    }
    PostMessageW(g_ctl, kMsgQuit, 0, 0);
    return 0;
}

} // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return 1;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    if (argc >= 4 && std::wstring(argv[1]) == L"--scan") return scanMode(argv[2], argv[3]);
    if (argc < 4) return 1;

    const std::wstring dll = argv[1];
    const std::wstring tag = argv[2];
    const DWORD parentPid = DWORD(_wtoi(argv[3]));

    HANDLE map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, (L"Local\\pt4b_" + tag + L"_m").c_str());
    HANDLE req = OpenEventW(EVENT_ALL_ACCESS, FALSE, (L"Local\\pt4b_" + tag + L"_req").c_str());
    HANDLE ack = OpenEventW(EVENT_ALL_ACCESS, FALSE, (L"Local\\pt4b_" + tag + L"_ack").c_str());
    if (!map || !req || !ack) return 1;
    g_blk = static_cast<Block*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Block)));
    if (!g_blk) return 1;
    Block& b = *g_blk;

    if (argc >= 5 && _wtoi(argv[4]) != kProtocolVersion) {
        std::snprintf(b.text, sizeof b.text, "%s", "pt4-pluginserver32.exe does not match ProTracker41_Native.exe, rebuild both");
        b.result = -1;
        SetEvent(ack);
        return 2;
    }
    openLog();
    {
        wchar_t cwd[MAX_PATH] = {};
        GetCurrentDirectoryW(MAX_PATH, cwd);
        dlog("server start: %ls (single-thread list: %d) cwd %ls", dll.c_str(), singleThreadFor(dll) ? 1 : 0, cwd);
    }
    std::string err;
    if (!loadPlugin(dll, err)) {
        std::snprintf(b.text, sizeof b.text, "%s", err.c_str());
        b.result = -1;
        SetEvent(ack);
        return 2;
    }
    g_rate = b.rate > 0 ? b.rate : 44100;
    startProcessing();
    b.numParams = g_fx->numParams;
    b.numPrograms = g_fx->numPrograms;
    b.numInputs = g_fx->numInputs;
    b.numOutputs = g_fx->numOutputs;
    b.curProgram = int32_t(g_disp(g_fx, 3, 0, 0, nullptr, 0.f));
    b.hasEditor = (g_fx->flags & 1) ? 1 : 0;
    b.isSynth = pluginIsSynth() ? 1 : 0;
    std::snprintf(b.text, sizeof b.text, "%s", pluginName().c_str());

    g_parent = parentPid ? OpenProcess(SYNCHRONIZE, FALSE, parentPid) : nullptr;

    WNDCLASSW cc{};
    cc.lpfnWndProc = ctlProc;
    cc.hInstance = GetModuleHandleW(nullptr);
    cc.lpszClassName = L"PT4PluginServerCtl";
    RegisterClassW(&cc);
    g_ctl = CreateWindowExW(0, L"PT4PluginServerCtl", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!g_ctl) {
        std::snprintf(b.text, sizeof b.text, "%s", "could not create the control window");
        b.result = -1;
        SetEvent(ack);
        return 3;
    }
    g_req = req;
    g_ack = ack;
    b.ackSeq = b.seq;
    b.result = 1;
    if (g_log) g_mouseHook = SetWindowsHookExW(WH_MOUSE, mouseHook, nullptr, GetCurrentThreadId());
    if (singleThreadFor(dll)) {
        // one thread for audio and GUI, as hosts did in the early VST days: some old
        // plugins (reFX Nexus 2) only behave when the editor and processing share it
        g_single = true;
        g_audioTid = GetCurrentThreadId();
        SetEvent(ack);
        HANDLE waits[2] = {req, g_parent};
        const DWORD nWaits = g_parent ? 2 : 1;
        bool quit = false;
        while (!quit) {
            const DWORD r = MsgWaitForMultipleObjects(nWaits, waits, FALSE, INFINITE, QS_ALLINPUT);
            if (r == WAIT_OBJECT_0) {
                const int32_t seq = b.seq;
                if (b.cmd == kQuit) {
                    quit = true;
                    b.result = 1;
                } else {
                    handle(b);
                }
                b.cmd = kNone;
                b.ackSeq = seq;
                SetEvent(ack);
            } else if (r == WAIT_OBJECT_0 + nWaits) {
                MSG msg;
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    if (msg.message == WM_QUIT) quit = true;
                    dispatchWithDblClk(msg);
                }
            } else {
                break; // parent gone
            }
        }
    } else {
        HANDLE worker = CreateThread(nullptr, 0, workerMain, nullptr, 0, nullptr);
        if (!worker) {
            std::snprintf(b.text, sizeof b.text, "%s", "could not start the audio thread");
            b.result = -1;
            SetEvent(ack);
            return 3;
        }
        SetEvent(ack);

        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            dispatchWithDblClk(msg);
        }
        WaitForSingleObject(worker, 2000);
        CloseHandle(worker);
    }
    closeEditorWindow();
    g_disp(g_fx, 12, 0, 0, nullptr, 0.f);
    g_disp(g_fx, 1, 0, 0, nullptr, 0.f);
    return 0;
}
