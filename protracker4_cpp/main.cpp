#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <iostream>
#include "pt4_graphics.h"
#include "pt4_tracker.h"
#include "pt4_audio.h"
#include "pt4_ui.h"
#include "pt4_vst.h"
#include "pt4_formats.h"
#include "pt4_xmixer.h"
#include <algorithm>
#include <vector>

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "comdlg32.lib")

static const char* g_szClassName = "ProTracker41NativeWindowClass";

struct AppContext {
    PT4Graphics graphics;
    PT4Tracker  tracker;
    PT4Audio    audio;
    PT4UI*      ui;

    AppContext() : ui(nullptr) {}
};

static AppContext* g_app = nullptr;

struct PT4WindowState {
    uint32_t magic;
    int32_t isFullscreen;
    int32_t x, y, w, h;
    int32_t miniMode;
    int32_t miniX, miniY;
    int32_t miniEqOpen, miniPlOpen;
};

static PT4WindowState g_winState = { 0x50545743U, 1, 100, 100, 1280, 720, 0, -1, -1, 0, 0 };
static const int PT4_MINI_BASE_W = 420;
static const int PT4_MINI_EQ_W = 200;
static const int PT4_MINI_PL_W = 240;
static const int PT4_MINI_H = 230;
static bool g_miniPlayerMode = false;
static bool g_miniEqOpen = false;
static bool g_miniPlOpen = false;
static RECT g_savedPreMiniRect = { 100, 100, 1380, 820 };
static int g_savedPreMiniFs = 0;
static int activeMiniW() { return PT4_MINI_BASE_W + (g_miniEqOpen ? PT4_MINI_EQ_W : 0) + (g_miniPlOpen ? PT4_MINI_PL_W : 0); }
static int activeLogicalW() { return g_miniPlayerMode ? activeMiniW() : PT4_SCREEN_WIDTH; }
static int activeLogicalH() { return g_miniPlayerMode ? PT4_MINI_H : PT4_SCREEN_HEIGHT; }

static void loadWindowState() {
    FILE* fp = fopen("pt4_window.cfg", "rb");
    if (!fp) return;
    PT4WindowState tmp = g_winState;
    size_t got = fread(&tmp, 1, sizeof(tmp), fp);
    fclose(fp);
    if (got >= 24 && tmp.magic == 0x50545743U && tmp.w >= 320 && tmp.h >= 180) {
        g_winState = tmp;
    }
}

static void saveWindowState(HWND hwnd) {
    if (g_miniPlayerMode) {
        g_winState.miniMode = 1;
        g_winState.miniEqOpen = g_miniEqOpen ? 1 : 0;
        g_winState.miniPlOpen = g_miniPlOpen ? 1 : 0;
        if (hwnd) {
            RECT rc;
            if (GetWindowRect(hwnd, &rc)) {
                g_winState.miniX = rc.left;
                g_winState.miniY = rc.top;
            }
        }
        g_winState.isFullscreen = g_savedPreMiniFs;
        g_winState.x = g_savedPreMiniRect.left;
        g_winState.y = g_savedPreMiniRect.top;
        g_winState.w = std::max<int>(640, (int)(g_savedPreMiniRect.right - g_savedPreMiniRect.left));
        g_winState.h = std::max<int>(360, (int)(g_savedPreMiniRect.bottom - g_savedPreMiniRect.top));
    } else {
        g_winState.miniMode = 0;
        g_winState.miniEqOpen = g_miniEqOpen ? 1 : 0;
        g_winState.miniPlOpen = g_miniPlOpen ? 1 : 0;
        if (hwnd && !g_winState.isFullscreen) {
            RECT rc;
            if (GetWindowRect(hwnd, &rc)) {
                g_winState.x = rc.left;
                g_winState.y = rc.top;
                g_winState.w = rc.right - rc.left;
                g_winState.h = rc.bottom - rc.top;
            }
        }
    }
    FILE* fp = fopen("pt4_window.cfg", "wb");
    if (fp) {
        fwrite(&g_winState, sizeof(g_winState), 1, fp);
        fclose(fp);
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            DragAcceptFiles(hwnd, TRUE);
            SetTimer(hwnd, 1, 16, NULL); // ~60 FPS
            return 0;
        }

        case WM_TIMER: {
            if (g_app && g_app->ui) {
                g_app->ui->update();
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            if (g_app && g_app->ui) {
                g_app->ui->render();

                RECT rc;
                GetClientRect(hwnd, &rc);
                int clientW = rc.right - rc.left;
                int clientH = rc.bottom - rc.top;

                if (g_miniPlayerMode) {
                    g_app->graphics.presentRect(hdc, 0, 0, clientW, clientH, activeMiniW(), PT4_MINI_H);
                } else {
                    g_app->graphics.present(hdc, 0, 0, clientW, clientH);
                }
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            SetCapture(hwnd);
            if (g_app && g_app->ui) {
                RECT rc;
                GetClientRect(hwnd, &rc);
                int clientW = rc.right - rc.left;
                int clientH = rc.bottom - rc.top;
                if (clientW > 0 && clientH > 0) {
                    int x = (LOWORD(lParam) * activeLogicalW()) / clientW;
                    int y = (HIWORD(lParam) * activeLogicalH()) / clientH;
                    g_app->ui->onMouseDown(x, y, false);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            ReleaseCapture();
            if (g_app && g_app->ui) {
                RECT rc;
                GetClientRect(hwnd, &rc);
                int clientW = rc.right - rc.left;
                int clientH = rc.bottom - rc.top;
                if (clientW > 0 && clientH > 0) {
                    int x = (LOWORD(lParam) * activeLogicalW()) / clientW;
                    int y = (HIWORD(lParam) * activeLogicalH()) / clientH;
                    g_app->ui->onMouseUp(x, y, false);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            return 0;
        }

        case WM_RBUTTONDOWN: {
            if (g_app && g_app->ui) {
                RECT rc;
                GetClientRect(hwnd, &rc);
                int clientW = rc.right - rc.left;
                int clientH = rc.bottom - rc.top;
                if (clientW > 0 && clientH > 0) {
                    int x = (LOWORD(lParam) * activeLogicalW()) / clientW;
                    int y = (HIWORD(lParam) * activeLogicalH()) / clientH;
                    g_app->ui->onMouseDown(x, y, true);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            if (g_app && g_app->ui) {
                RECT rc;
                GetClientRect(hwnd, &rc);
                int clientW = rc.right - rc.left;
                int clientH = rc.bottom - rc.top;
                if (clientW > 0 && clientH > 0) {
                    int x = (LOWORD(lParam) * activeLogicalW()) / clientW;
                    int y = (HIWORD(lParam) * activeLogicalH()) / clientH;
                    g_app->ui->onMouseUp(x, y, true);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (g_app && g_app->ui) {
                RECT rc;
                GetClientRect(hwnd, &rc);
                int clientW = rc.right - rc.left;
                int clientH = rc.bottom - rc.top;
                if (clientW > 0 && clientH > 0) {
                    int x = (LOWORD(lParam) * activeLogicalW()) / clientW;
                    int y = (HIWORD(lParam) * activeLogicalH()) / clientH;
                    g_app->ui->onMouseMove(x, y);
                    if (wParam & (MK_LBUTTON | MK_RBUTTON)) {
                        InvalidateRect(hwnd, NULL, FALSE);
                    }
                }
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            if (g_app && g_app->ui) {
                int delta = GET_WHEEL_DELTA_WPARAM(wParam);
                POINT pt;
                pt.x = (int)(short)LOWORD(lParam);
                pt.y = (int)(short)HIWORD(lParam);
                ScreenToClient(hwnd, &pt);
                RECT rc;
                GetClientRect(hwnd, &rc);
                int clientW = rc.right - rc.left;
                int clientH = rc.bottom - rc.top;
                int x = (clientW > 0) ? (pt.x * activeLogicalW()) / clientW : -1;
                int y = (clientH > 0) ? (pt.y * activeLogicalH()) / clientH : -1;
                g_app->ui->onMouseWheel(delta, x, y);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_KEYDOWN: {
            if (g_app && g_app->ui) {
                bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
                int scan = (int)((lParam >> 16) & 0xFF);
                if (lParam & (1 << 24)) scan |= 0x100;          // extended key: not part of the note layout
                g_app->ui->setKeyInfo(scan, (lParam & (1 << 30)) != 0);
                g_app->ui->onKeyDown((int)wParam, shift, ctrl, alt);
                g_app->ui->setKeyInfo(0, false);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_APP + 2:    // note keys typed into a plugin editor window (see pt4_vst.cpp)
        case WM_APP + 3: {
            if (g_app && g_app->ui) {
                bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
                bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
                bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                int scan = (int)((lParam >> 16) & 0xFF);
                if (lParam & (1 << 24)) scan |= 0x100;
                if (msg == WM_APP + 3) {
                    g_app->ui->onKeyUp((int)wParam, scan);
                    InvalidateRect(hwnd, NULL, FALSE);
                } else if (!ctrl && !alt && g_app->ui->isLiveKey((int)wParam, scan)) {
                    g_app->ui->setKeyInfo(scan, (lParam & (1 << 30)) != 0);
                    g_app->ui->onKeyDown((int)wParam, shift, false, false);
                    g_app->ui->setKeyInfo(0, false);
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            return 0;
        }

        case WM_KEYUP: {
            if (g_app && g_app->ui) {
                int scan = (int)((lParam >> 16) & 0xFF);
                if (lParam & (1 << 24)) scan |= 0x100;
                g_app->ui->onKeyUp((int)wParam, scan);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_KILLFOCUS: {
            if (g_app && g_app->ui) g_app->ui->releaseAllNotes();
            return DefWindowProc(hwnd, msg, wParam, lParam);
        }

        case WM_CHAR: {
            if (g_app && g_app->ui) {
                g_app->ui->onTextInput((char)wParam);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        }

        case WM_DROPFILES: {
            HDROP hDrop = (HDROP)wParam;
            char filePath[MAX_PATH];
            if (DragQueryFileA(hDrop, 0, filePath, MAX_PATH)) {
                if (g_app && g_app->ui) {
                    if (g_app->tracker.loadModule(filePath)) {
                        g_app->audio.setSong(g_app->tracker.getLibpt4Song());
                        g_app->audio.play();
                        g_app->tracker.playSong();
                        g_app->ui->setStatusMessage(std::string("PLAYING: ") + filePath);
                    } else {
                        g_app->ui->setStatusMessage("FAILED TO LOAD DROPPED FILE!");
                    }
                    InvalidateRect(hwnd, NULL, FALSE);
                }
            }
            DragFinish(hDrop);
            return 0;
        }

        case WM_APP + 1: {
            if (g_miniPlayerMode) return 0;
            g_winState.isFullscreen = g_winState.isFullscreen ? 0 : 1;
            if (g_winState.isFullscreen) {
                RECT rc;
                if (GetWindowRect(hwnd, &rc)) {
                    g_winState.x = rc.left;
                    g_winState.y = rc.top;
                    g_winState.w = rc.right - rc.left;
                    g_winState.h = rc.bottom - rc.top;
                }
                int sw = GetSystemMetrics(SM_CXSCREEN);
                int sh = GetSystemMetrics(SM_CYSCREEN);
                SetWindowLongA(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
                SetWindowPos(hwnd, HWND_TOP, 0, 0, sw, sh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            } else {
                SetWindowLongA(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
                SetWindowPos(hwnd, HWND_NOTOPMOST, g_winState.x, g_winState.y, g_winState.w, g_winState.h, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            }
            saveWindowState(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_APP + 4: { // Toggle/Resize Mini Player Mode (wParam: 1 = enter/update, 0 = exit; lParam: bit0=eq, bit1=pl)
            bool wantMini = (wParam != 0);
            bool wasMini = g_miniPlayerMode;
            if (wantMini) {
                g_miniEqOpen = (lParam & 1) != 0;
                g_miniPlOpen = (lParam & 2) != 0;
                if (!wasMini) {
                    g_savedPreMiniFs = g_winState.isFullscreen;
                    if (!g_winState.isFullscreen) GetWindowRect(hwnd, &g_savedPreMiniRect);
                    g_miniPlayerMode = true;
                }
                DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE;
                RECT adj = { 0, 0, (activeMiniW() * 5) / 4, (PT4_MINI_H * 5) / 4 };
                AdjustWindowRect(&adj, style, FALSE);
                int mw = adj.right - adj.left;
                int mh = adj.bottom - adj.top;
                int sw = GetSystemMetrics(SM_CXSCREEN);
                int sh = GetSystemMetrics(SM_CYSCREEN);
                int px, py;
                if (wasMini) {
                    RECT curRc;
                    GetWindowRect(hwnd, &curRc);
                    px = curRc.left; py = curRc.top;
                } else if (g_winState.miniX >= 0 && g_winState.miniY >= 0 && g_winState.miniX < sw - 80 && g_winState.miniY < sh - 80) {
                    px = g_winState.miniX; py = g_winState.miniY;
                } else {
                    px = std::max(20, sw - mw - 40);
                    py = 40;
                }
                SetWindowLongA(hwnd, GWL_STYLE, style);
                SetWindowPos(hwnd, HWND_TOP, px, py, mw, mh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
            } else {
                if (!wasMini) return 0;
                RECT curRc;
                if (GetWindowRect(hwnd, &curRc)) {
                    g_winState.miniX = curRc.left;
                    g_winState.miniY = curRc.top;
                }
                g_miniPlayerMode = false;
                g_winState.isFullscreen = g_savedPreMiniFs;
                if (g_savedPreMiniFs) {
                    int sw = GetSystemMetrics(SM_CXSCREEN);
                    int sh = GetSystemMetrics(SM_CYSCREEN);
                    SetWindowLongA(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
                    SetWindowPos(hwnd, HWND_TOP, 0, 0, sw, sh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
                } else {
                    SetWindowLongA(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
                    int w = std::max<int>(640, (int)(g_savedPreMiniRect.right - g_savedPreMiniRect.left));
                    int h = std::max<int>(360, (int)(g_savedPreMiniRect.bottom - g_savedPreMiniRect.top));
                    SetWindowPos(hwnd, HWND_NOTOPMOST, g_savedPreMiniRect.left, g_savedPreMiniRect.top, w, h, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
                }
            }
            saveWindowState(hwnd);
            InvalidateRect(hwnd, NULL, FALSE);
            return 0;
        }

        case WM_EXITSIZEMOVE: {
            saveWindowState(hwnd);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1; // Prevent flicker

        case WM_DESTROY: {
            saveWindowState(hwnd);
            KillTimer(hwnd, 1);
            PostQuitMessage(0);
            return 0;
        }

        default:
            return DefWindowProc(hwnd, msg, wParam, lParam);
    }
}

static void saveScreenshotBMP(const char* filepath, const uint32_t* buf) {
    FILE* fp = fopen(filepath, "wb");
    if (!fp) return;
    int outW = PT4_SCREEN_WIDTH;
    int outH = PT4_SCREEN_HEIGHT * 2; // 1280x720 (exact 1x2 Amiga RTG pixel aspect ratio)

    uint16_t bfType = 0x4D42;
    uint32_t bfSize = 54 + outW * outH * 4;
    uint32_t bfReserved = 0;
    uint32_t bfOffBits = 54;
    fwrite(&bfType, 2, 1, fp);
    fwrite(&bfSize, 4, 1, fp);
    fwrite(&bfReserved, 4, 1, fp);
    fwrite(&bfOffBits, 4, 1, fp);

    uint32_t biSize = 40;
    int32_t biWidth = outW;
    int32_t biHeight = -outH;
    uint16_t biPlanes = 1;
    uint16_t biBitCount = 32;
    uint32_t biCompression = 0;
    uint32_t biSizeImage = outW * outH * 4;
    int32_t biXPelsPerMeter = 2835;
    int32_t biYPelsPerMeter = 2835;
    uint32_t biClrUsed = 0;
    uint32_t biClrImportant = 0;
    fwrite(&biSize, 4, 1, fp);
    fwrite(&biWidth, 4, 1, fp);
    fwrite(&biHeight, 4, 1, fp);
    fwrite(&biPlanes, 2, 1, fp);
    fwrite(&biBitCount, 2, 1, fp);
    fwrite(&biCompression, 4, 1, fp);
    fwrite(&biSizeImage, 4, 1, fp);
    fwrite(&biXPelsPerMeter, 4, 1, fp);
    fwrite(&biYPelsPerMeter, 4, 1, fp);
    fwrite(&biClrUsed, 4, 1, fp);
    fwrite(&biClrImportant, 4, 1, fp);

    for (int y = 0; y < PT4_SCREEN_HEIGHT; ++y) {
        const uint32_t* row = &buf[y * PT4_SCREEN_WIDTH];
        fwrite(row, 4, PT4_SCREEN_WIDTH, fp);
        fwrite(row, 4, PT4_SCREEN_WIDTH, fp);
    }
    fclose(fp);
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    // VST scan child ("--pt4scan <kind> <file> <out>"): tries one plugin in a throw-away process,
    // so a plugin that crashes while loading cannot take the program down. Must run before anything else.
    {
        int scanRc = PT4Vst::scanChild();
        if (scanRc >= 0) return scanRc;
    }
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    static AppContext app;
    g_app = &app;

    if (!app.audio.init()) {
        MessageBoxA(NULL, "Failed to initialize Windows WaveOut audio output!", "Protracker 4.1 Windows Edition", MB_ICONERROR);
        return 1;
    }

    PT4UI ui(app.graphics, app.tracker, app.audio);
    app.ui = &ui;

    // Developer test harness:  ProTracker41_Native.exe --script commands.txt
    // Commands: load <file> | mode <n> | click <x> <y> [r] | key <vk> [shift] [ctrl] [alt] | text <string>
    //           update [n] | play | stop | shot <out.bmp>
    {
        const char* cl = GetCommandLineA();
        const char* sp = strstr(cl, "--script ");
        if (sp != nullptr) {
            std::string scriptPath(sp + 9);
            while (!scriptPath.empty() && (scriptPath.back() == ' ' || scriptPath.back() == '"')) scriptPath.pop_back();
            if (!scriptPath.empty() && scriptPath.front() == '"') scriptPath.erase(0, 1);
            FILE* sf = fopen(scriptPath.c_str(), "rb");
            if (sf) {
                char line[1024];
                while (fgets(line, sizeof(line), sf)) {
                    std::string ln(line);
                    while (!ln.empty() && (ln.back() == '\n' || ln.back() == '\r')) ln.pop_back();
                    if (ln.empty() || ln[0] == '#') continue;
                    char cmd[32] = {0};
                    char arg[900] = {0};
                    int n = sscanf(ln.c_str(), "%31s %899[^\n]", cmd, arg);
                    (void)n;
                    std::string c(cmd);
                    if (c == "load") {
                        std::string lp(arg), le, lerr;
                        size_t ld = lp.find_last_of('.');
                        if (ld != std::string::npos) { le = lp.substr(ld); for (auto& ch : le) ch = (char)tolower((unsigned char)ch); }
                        bool lok;
                        if (le == ".xm") lok = pt4_load_xm(lp, app.tracker, lerr);
                        else if (le == ".xmod") lok = pt4_load_xmod(lp, app.tracker, lerr);
                        else if (le == ".s3m") lok = pt4_load_s3m(lp, app.tracker, lerr);
                        else if (le == ".it") lok = pt4_load_it(lp, app.tracker, lerr);
                        else if (le == ".mid") { const char* sf = getenv("PT4_SF2"); lok = pt4_load_midi(lp, app.tracker, sf ? sf : "", lerr); }
                        else lok = app.tracker.loadModule(arg);
                        if (lok) {
                            if (app.tracker.hasExtSong()) app.audio.setExtMixer(app.tracker.getExtMixer());
                            else app.audio.setSong(app.tracker.getLibpt4Song());
                        }
                    } else if (c == "sleep") {
                        Sleep((DWORD)atoi(arg));
                    } else if (c == "sample") {   // select sample slot
                        app.tracker.selectSample(atoi(arg));
                    } else if (c == "channel") {
                        app.tracker.setChannel(atoi(arg));
                    } else if (c == "mode") {
                        ui.setScreenMode((PT4ScreenMode)atoi(arg));
                    } else if (c == "click") {
                        int x = 0, y = 0; char r = 0;
                        sscanf(arg, "%d %d %c", &x, &y, &r);
                        ui.onMouseDown(x, y, r == 'r');
                        ui.onMouseUp(x, y, r == 'r');
                    } else if (c == "key") {
                        int vk = 0; char f1[16] = {0}, f2[16] = {0}, f3[16] = {0};
                        sscanf(arg, "%i %15s %15s %15s", &vk, f1, f2, f3);
                        std::string fl = std::string(f1) + " " + f2 + " " + f3;
                        ui.onKeyDown(vk, fl.find("shift") != std::string::npos, fl.find("ctrl") != std::string::npos, fl.find("alt") != std::string::npos);
                    } else if (c == "livetest") {
                        // live VSTi: load in the background, play a note, log the peak of the live render
                        int smp = atoi(arg); if (smp <= 0) smp = 1;
                        PT4Vst& v = PT4Vst::get();
                        v.ensureLive(smp);
                        bool ready = false;
                        for (int i = 0; i < 100 && !ready; ++i) { Sleep(100); ready = v.liveNote(smp, 69, 100, true); }
                        int peak = 0;
                        std::vector<int16_t> buf(2 * 1024);
                        for (int b = 0; b < 20; ++b) {
                            std::fill(buf.begin(), buf.end(), 0);
                            v.renderLive(buf.data(), 1024, 48000);
                            for (int16_t x : buf) peak = std::max(peak, (int)std::abs((int)x));
                        }
                        v.liveNote(smp, 69, 0, false);
                        FILE* lf = fopen("vstlog.txt", "ab");
                        if (lf) { fprintf(lf, "livetest ready=%d peak=%d\n", ready ? 1 : 0, peak); fclose(lf); }
                    } else if (c == "keyup") {
                        int vk = 0; sscanf(arg, "%i", &vk);
                        ui.onKeyUp(vk, 0);
                    } else if (c == "text") {
                        for (const char* p = arg; *p; ++p) ui.onTextInput(*p);
                    } else if (c == "update") {
                        int k = atoi(arg); if (k <= 0) k = 1;
                        for (int i = 0; i < k; ++i) ui.update();
                    } else if (c == "play") {
                        if (app.tracker.hasExtSong()) {
                            app.audio.setExtMixer(app.tracker.getExtMixer());
                            app.tracker.getExtMixer()->playSong(0, 0);
                        } else {
                            app.audio.setSong(app.tracker.getLibpt4Song());
                        }
                        app.audio.play();
                        app.tracker.playSong();
                    } else if (c == "stop") {
                        app.audio.stop();
                        app.tracker.stop();
                    } else if (c == "vstscan") {
                        PT4Vst::get().setFolder(arg); PT4Vst::get().scan(true);
                        FILE* lf = fopen("vstlog.txt", "ab");
                        if (lf) { for (auto& p : PT4Vst::get().plugins()) fprintf(lf, "plugin %s synth=%d %s\n", p.name.c_str(), p.synth, p.path.c_str()); fclose(lf); }
                    } else if (c == "vsti" || c == "vstfx") {
                        int idx = 0; char pth[800] = {0};
                        sscanf(arg, "%d %799[^\n]", &idx, pth);
                        if (c == "vsti") PT4Vst::get().setInstrument(idx, pth); else PT4Vst::get().setTrackFx(idx, pth);
                        PT4Vst::get().prepare(app.tracker);
                    } else if (c == "peak") {
                        // offline render of the first seconds through the VST host; logs the peak per half second
                        pt4_song* sg = app.tracker.getLibpt4Song();
                        auto extMx = app.tracker.getExtMixer();
                        if (extMx && !extMx->playing()) extMx->playSong(0, 0);
                        std::vector<int16_t> buf(2 * 4096);
                        FILE* lf = fopen("vstlog.txt", "ab");
                        int secs = atoi(arg); if (secs <= 0) secs = 2;
                        bool useV = !extMx && PT4Vst::get().active();
                        if (lf) fprintf(lf, "peak test active=%d err=%s\n", useV, PT4Vst::get().lastError().c_str());
                        int total = 0, nextRep = 0; int pk = 0;
                        while (total < secs * 48000) {
                            size_t got = 0;
                            if (extMx) { extMx->render(buf.data(), 4096, 48000); got = 4096; }
                            else got = useV ? PT4Vst::get().render(sg, buf.data(), 4096, 48000) : pt4_render_s16(sg, buf.data(), 4096, 48000);
                            for (size_t i = 0; i < got * 2; ++i) pk = std::max(pk, (int)abs(buf[i]));
                            total += (int)got;
                            if (got == 0) break;
                            if (total >= nextRep) { if (lf) fprintf(lf, "t=%.2f peak=%d\n", total / 48000.0, pk); pk = 0; nextRep += 24000; }
                        }
                        if (lf) fclose(lf);
                    } else if (c == "scopelog") {   // diag: peak of the 256 sample scope window + level of every channel
                        FILE* lf = fopen(arg, "ab");
                        if (lf) {
                            for (int ch = 0; ch < app.tracker.getNumChannels() && ch < 32; ++ch) {
                                int16_t w[256]; app.audio.getScopeData(ch, w, 256);
                                int pk = 0; for (int i = 0; i < 256; ++i) pk = std::max(pk, (int)std::abs((int)w[i]));
                                fprintf(lf, "ch%02d peak=%5d level=%.2f\n", ch + 1, pk, app.audio.getChannelLevel(ch));
                            }
                            fprintf(lf, "--\n"); fclose(lf);
                        }
                    } else if (c == "shot") {
                        ui.update();
                        ui.render();
                        saveScreenshotBMP(arg, app.graphics.getBuffer());
                    }
                }
                fclose(sf);
            }
            app.audio.shutdown();
            ExitProcess(0);
        }
    }

    // Register Window Class
    WNDCLASSEXA wc;
    std::memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(WNDCLASSEXA);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconA(hInstance, MAKEINTRESOURCEA(101));
    wc.hIconSm = LoadIconA(hInstance, MAKEINTRESOURCEA(101));
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = g_szClassName;

    if (!RegisterClassExA(&wc)) {
        MessageBoxA(NULL, "Window Registration Failed!", "Error", MB_ICONEXCLAMATION | MB_OK);
        return 1;
    }

    // Restore last saved window mode & size (default: Fullscreen Borderless)
    loadWindowState();
    g_savedPreMiniFs = g_winState.isFullscreen;
    g_savedPreMiniRect = { g_winState.x, g_winState.y, g_winState.x + g_winState.w, g_winState.y + g_winState.h };
    int screenW = GetSystemMetrics(SM_CXSCREEN);
    int screenH = GetSystemMetrics(SM_CYSCREEN);
    DWORD winStyle;
    int winX, winY, winW, winH;
    if (g_winState.miniMode) {
        g_miniPlayerMode = true;
        g_miniEqOpen = (g_winState.miniEqOpen != 0);
        g_miniPlOpen = (g_winState.miniPlOpen != 0);
        ui.setMiniPlayerState(true, g_miniEqOpen, g_miniPlOpen);
        winStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE;
        RECT adj = { 0, 0, (activeMiniW() * 5) / 4, (PT4_MINI_H * 5) / 4 };
        AdjustWindowRect(&adj, winStyle, FALSE);
        winW = adj.right - adj.left;
        winH = adj.bottom - adj.top;
        if (g_winState.miniX >= 0 && g_winState.miniY >= 0 && g_winState.miniX < screenW - 80 && g_winState.miniY < screenH - 80) {
            winX = g_winState.miniX; winY = g_winState.miniY;
        } else {
            winX = std::max(20, screenW - winW - 40);
            winY = 40;
        }
    } else {
        winStyle = g_winState.isFullscreen ? (WS_POPUP | WS_VISIBLE) : (WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        winX = g_winState.isFullscreen ? 0 : g_winState.x;
        winY = g_winState.isFullscreen ? 0 : g_winState.y;
        winW = g_winState.isFullscreen ? screenW : g_winState.w;
        winH = g_winState.isFullscreen ? screenH : g_winState.h;
    }

    HWND hwnd = CreateWindowExA(
        WS_EX_APPWINDOW | WS_EX_ACCEPTFILES,
        g_szClassName,
        "Protracker 4.1 Windows Edition",
        winStyle,
        winX, winY,
        winW, winH,
        NULL, NULL, hInstance, NULL
    );

    if (!hwnd) {
        MessageBoxA(NULL, "Window Creation Failed!", "Error", MB_ICONEXCLAMATION | MB_OK);
        return 1;
    }

    // Auto-load module if passed via command line, or load a default sample module if available
    std::string cmd(lpCmdLine);
    if (!cmd.empty()) {
        // Strip quotes if present
        if (cmd.front() == '"' && cmd.back() == '"') {
            cmd = cmd.substr(1, cmd.size() - 2);
        }
        std::string cext, cerr_;
        size_t cdot = cmd.find_last_of('.');
        if (cdot != std::string::npos) { cext = cmd.substr(cdot); for (auto& ch : cext) ch = (char)tolower((unsigned char)ch); }
        bool cok;
        if (cext == ".xm") cok = pt4_load_xm(cmd, app.tracker, cerr_);
        else if (cext == ".xmod") cok = pt4_load_xmod(cmd, app.tracker, cerr_);
        else if (cext == ".s3m") cok = pt4_load_s3m(cmd, app.tracker, cerr_);
        else if (cext == ".it") cok = pt4_load_it(cmd, app.tracker, cerr_);
        else cok = app.tracker.loadModule(cmd);
        if (cok) {
            if (app.tracker.hasExtSong()) {
                app.audio.setExtMixer(app.tracker.getExtMixer());
                app.tracker.getExtMixer()->playSong(0, 0);
            } else {
                app.audio.setSong(app.tracker.getLibpt4Song());
            }
            app.audio.play();
            app.tracker.playSong();
            app.ui->setStatusMessage("LOADED: " + cmd);
        }
    }

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    // Message Loop
    MSG msg;
    while (GetMessage(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }

    app.audio.shutdown();
    g_app = nullptr;

    return (int)msg.wParam;
}
