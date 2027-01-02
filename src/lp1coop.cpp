// LP1 Colonies campaign co-op mod (dinput8 proxy) — two-copy network input sync
// Each PC runs its own campaign copy; local player (slot 0) input is sent over UDP to the peer and
// fed into the peer's player slot 1 (driven by our hooks), so both worlds run both characters.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <share.h>
#include <intrin.h>
#include <string.h>
#include <math.h>
#include "MinHook.h"
#include "hot_api.h"
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif

static uintptr_t g_base = 0;
#define A(va) ((uintptr_t)((va) - 0x400000u + g_base))

struct AddrSet {
    uint32_t clearDeadRefs, ctrlUpdate, ctrlPre, readPad, isLocalPlayer, getPlayerA, getPlayerB;
    uint32_t createUnits, resetLoadout, createCharacter, setTarget, setThink;
    uint32_t areaMgrGlobal, padGlobal, hwndGlobal;
    uint32_t poolGlobal, camCtor, camInit, regGlobal, regFunc;
    uint32_t damageCore, actContinuePoint, ctrlPost, addLife, registryGlobal;
    uint32_t realEventUpdate, puppetDemoUpdate, mainGlobal, unitMgrVtable;
};
static bool g_isDx9 = false;
static AddrSet GA = {
    0xa01550, 0x6cc240, 0x6cbe80, 0xa00a70, 0x68a210, 0xa001a0, 0xa00140,
    0xa003f0, 0x9ffb60, 0x6ca710, 0x6c9600, 0x6cb500,
    0xd547bc, 0xdd1af8, 0xdc40dc,
    0xd53ed8, 0x6c9f60, 0x6b9ea0, 0xdc451c, 0x48b5b0,
    0x723f00, 0x66a9b0, 0x6cbf10, 0x70dee0, 0xdc45c8,
    0x6b2360, 0x9f2ef0, 0xdc40d4, 0xbb5308
};
static const AddrSet GA_DX9 = {
    0x95e0e0, 0x628d30, 0x628970, 0x95d600, 0x5e6f00, 0x95cd30, 0x95ccd0,
    0x95cf80, 0x95c6f0, 0x627200, 0x6260f0, 0x627ff0,
    0xcab51c, 0xd2883c, 0,
    0xcaadd0, 0x626a50, 0x616980, 0xd28318, 0x41fe70,
    0x6809a0, 0x5c76c0, 0x628a00, 0x66aa80, 0xd1bea8,
    0x60eea0, 0x94fab0, 0xd2831c, 0xb101fc
};
static FILE* g_log = nullptr;
static CRITICAL_SECTION g_cs;
static CRITICAL_SECTION g_netCs;
static CRITICAL_SECTION g_cmdCs;
static int g_inited = 0;

// Live-tunable settings (changeable through lp1cmd.txt without restarting).
static volatile int g_cfgEnemySync = 1;
static volatile int g_cfgStateSync = 1;
static volatile int g_cfgCutSync = 1;
static volatile int g_cfgP2Invuln = 1;
static volatile int g_leashDist = 0; // horizontal follower pull disabled by default (user request 2026-12-29)
static volatile int g_cfgVoidProt = 1;
static float g_obsApex = 0.0f; // highest jump apex observed (learned live, used as recall drop-in height)
static const int VG_GOOD_FRAMES = 12; // consecutive vertically-still frames before a spot counts as solid ground
#define POS_SEQ_GROUNDED 0x80000000u // bit 31 of PosMsg.seq: host P1 is confirmed standing on real ground
static volatile LONG g_p1GroundedMs = 0; // client: last GetTickCount() when a PosMsg said host P1 is grounded
static volatile LONG g_hostP1Grounded = 0; // host: P1 guard confirms solid ground this tick (sent in PosMsg.seq bit31)
static char g_exeDir[MAX_PATH] = {0};
static int g_instIndex = -1; // Nucleus instance dir: 0 = Player 1 / host, 1 = Player 2 / follower
static int g_roleOverride = 0; // [net] Role in lp1coop.ini: 0=auto, 1=host/P1, 2=client/P2 (for LAN/Tailscale play)
static int g_testMode = 0; // [net] TestMode=1: disable co-op hooks/hot/net (keep window focus lock only) for Online Battle research
static volatile int g_splitScreen = 0; // [net] Split=1: single-process local split-screen (P2 = physical gamepad 2), network disabled
static uint32_t g_cam1 = 0;            // split-screen: live P2 camera (p1+0x164)
static int g_splitPadLogs = 0;
static uint32_t g_splitPadLogLast = 0;
static int g_splitVpLogs = 0;
static uint32_t g_splitVpLogLast = 0;
static int g_splitGuardLogs = 0;
static uint32_t g_splitGuardLogLast = 0;
static int g_splitEnvLogs = 0;
static bool g_splitP2Creating = false;   // true only while our split activation calls createUnits(p1,1)
static uint32_t g_splitCamCfgDone = 0;   // split: cam1 pointer that already received camera preset config

// ---- Options menu (F8): runtime-tunable co-op options saved in lp1coop.ini [options] ----
// Defaults kept close to the original game values (player speed 1.0, VS speed 1.0, anchor range 1200,
// engine camera FOV 50, vanilla HUD always visible, normal ammo/T-ENG/health).
static volatile float g_optPlayerSpeed = 1.0f;    // on-foot human movement speed multiplier
static volatile float g_optVSSpeed = 1.0f;        // Vital Suit movement speed multiplier
static volatile float g_optAnchorRange = 1200.0f; // anchor (grapple) max range
static volatile float g_optFov = 50.0f;           // split-screen camera FOV (degrees)
static volatile float g_optHudHideSec = 0.0f;     // hide HUD after N seconds without firing (0 = never, vanilla)
static volatile float g_optAirPullStep = 30.0f;   // air anchor pull step per frame
static volatile float g_optShotPower = 1.0f;      // player shots damage multiplier (>=1)
static volatile int g_optTwoScreens = 0;          // 0 = single monitor (default), 1 = span both monitors
static volatile int g_optSwapScreens = 0;         // 0 = P1 left / P2 right, 1 = P1 right / P2 left
static volatile int g_optSplitHorizontal = 0;     // 0 = vertical split (left/right), 1 = horizontal (top/bottom)
static volatile int g_optInfiniteAmmo = 0;        // keep mags/total ammo topped up (0 = normal ammo)
static volatile int g_optInfiniteTeng = 0;        // keep P1 T-ENG full (0 = normal drain)
static volatile int g_optP2Invuln = 0;            // P2 cannot be damaged (0 = normal health)
static volatile int g_optFriendlyFire = 0;        // 0 = P1/P2 shots block on each other, 1 = allow FF
static volatile int g_optP1InfiniteHP = 0;        // P1 infinite health: never loses life, still hit-reacted
static volatile int g_optP1Unaffected = 0;        // P1 unaffected: ignores damage and all hit reactions/effects
static volatile int g_optPullP2AfterCut = 1;      // pull P2 next to P1 after every cutscene
static volatile int g_optLbPullP2 = 1;            // P1 LB button pulls P2 next to P1 (optional)
static volatile float g_optBrightness = 100.0f;   // display brightness percent (30..150, applied via gamma ramp)
static volatile float g_optGamma = 1.0f;          // display gamma (>1 = darker midtones, 0.60..3.00)
static volatile float g_optHighlight = 100.0f;    // highlight limiter percent (40..100; compresses over-bright areas)
static volatile float g_optWhiteBalance = 6500.0f; // display white balance in Kelvin (lower = warmer/less blue, 3500..9500)
static volatile int g_optHdrMode = 0;             // engine HDR mode: 0 = Low, 1 = Medium, 2 = High
static volatile int g_menuOpen = 0;
static volatile int g_menuSel = 0;
static volatile int g_menuDirty = 0;
#define OPT_COUNT 24
static const wchar_t* kMenuNames[OPT_COUNT] = {
    L"Player Speed (x)", L"VS Speed (x)", L"Anchor Length",
    L"FOV (deg)", L"HUD Hide (sec)", L"Air Pull Speed", L"Shot Power (x)", L"Screen Layout",
    L"Swap Screens", L"Infinite Ammo", L"Infinite T-ENG", L"P2 Invulnerable", L"Friendly Fire",
    L"P1 Infinite HP", L"P1 Unaffected", L"Pull P2 After Cutscene",
    L"Brightness (%)", L"Gamma (darken)", L"Highlight Limit (%)", L"White Balance (K)",
    L"LB Pull Partner (P1/P2)", L"HDR (game)", L"Windows HDR", L"Split Orientation"
};
// F8 menu pages: page 0 = main gameplay/co-op options, page 1 = LIGHTING / DISPLAY options in their
// own panel. Switch pages with Tab or F9 while the menu is open.
static volatile int g_menuPage = 0;
#define MENU_MAIN_COUNT 18
#define MENU_DISPLAY_COUNT 6
static const int kMainPageMap[MENU_MAIN_COUNT] = { 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,20,23 };
static const int kDisplayPageMap[MENU_DISPLAY_COUNT] = { 16,17,18,19,21,22 };
static inline int menuPageCount() { return g_menuPage ? MENU_DISPLAY_COUNT : MENU_MAIN_COUNT; }
static inline int menuOptIndex(int sel) {
    if (g_menuPage) return kDisplayPageMap[sel % MENU_DISPLAY_COUNT];
    return kMainPageMap[sel % MENU_MAIN_COUNT];
}
static inline int splitVpForSlot(int slot) { return g_optSwapScreens ? (1 - slot) : slot; }

// Allow multiple copies of the game on one PC: rename the sPlanetMain single-instance mutex per process.
typedef HANDLE (WINAPI *fn_CreateMutexA)(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR);
static fn_CreateMutexA orig_CreateMutexA = nullptr;
static HANDLE WINAPI hk_CreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL owner, LPCSTR name) {
    if (name && strcmp(name, "sPlanetMain") == 0) {
        char buf[64]; snprintf(buf, sizeof(buf), "sPlanetMain_%u", GetCurrentProcessId());
        return orig_CreateMutexA(sa, owner, buf);
    }
    return orig_CreateMutexA(sa, owner, name);
}

// Second controller support: redirect the game's XInput slot 0 reads to the configured slot (Pad=N).
typedef DWORD (WINAPI *fn_XInputGetState)(DWORD dwUserIndex, void* pState);
static fn_XInputGetState orig_XInputGetState = nullptr;
static volatile DWORD g_localPad = 0;
static DWORD WINAPI hk_XInputGetState(DWORD idx, void* pState) {
    if (g_localPad) {
        if (idx == 0) idx = g_localPad;
        else if (idx == g_localPad) return ERROR_DEVICE_NOT_CONNECTED; // hide the real slot so the game sees only one pad
    }
    return orig_XInputGetState(idx, pState);
}

// ---------------- crash diagnostics: last-128-events ring buffer + minidump on unhandled exception ----------------
#define RING_MAX 128
static char g_ring[RING_MAX][240];
static volatile LONG g_ringSeq = 0;
static void ringAdd(const char* s) {
    LONG i = InterlockedIncrement(&g_ringSeq) - 1;
    char* dst = g_ring[i % RING_MAX];
    DWORD tid = GetCurrentThreadId();
    _snprintf_s(dst, 240, _TRUNCATE, "[%8lu t%04lx] %s", (unsigned long)GetTickCount(), (unsigned long)tid, s);
}
static void resetScreenGamma();
static LONG WINAPI lp1CrashFilter(EXCEPTION_POINTERS* ep) {
    resetScreenGamma(); // never leave the desktop with a custom brightness/gamma ramp after a crash
    DWORD pid = GetCurrentProcessId();
    char path[MAX_PATH];
    // 1) ring buffer + exception info
    snprintf(path, sizeof(path), "%s\\lp1ring_%lu.log", g_exeDir, (unsigned long)pid);
    FILE* f = nullptr;
    if (fopen_s(&f, path, "w") == 0 && f) {
        fprintf(f, "crash pid=%lu tick=%lu\n", (unsigned long)pid, (unsigned long)GetTickCount());
        if (ep && ep->ExceptionRecord) {
            fprintf(f, "exception code=%08lx addr=%p\n", (unsigned long)ep->ExceptionRecord->ExceptionCode, ep->ExceptionRecord->ExceptionAddress);
        }
        LONG n = g_ringSeq;
        LONG start = n > RING_MAX ? n - RING_MAX : 0;
        for (LONG i = start; i < n; i++) fprintf(f, "%s\n", g_ring[i % RING_MAX]);
        fclose(f);
    }
    // 2) minidump (dbghelp delay-loaded so game startup never depends on it)
    HMODULE dbg = LoadLibraryA("dbghelp.dll");
    if (dbg) {
        typedef BOOL (WINAPI *fnMiniDumpWriteDump)(HANDLE, DWORD, HANDLE, int, void*, void*, void*);
        fnMiniDumpWriteDump md = (fnMiniDumpWriteDump)GetProcAddress(dbg, "MiniDumpWriteDump");
        if (md) {
            snprintf(path, sizeof(path), "%s\\lp1crash_%lu.dmp", g_exeDir, (unsigned long)pid);
            HANDLE hf = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (hf != INVALID_HANDLE_VALUE) {
                struct MyMDEI { DWORD ThreadId; EXCEPTION_POINTERS* ExceptionPointers; BOOL ClientPointers; };
                MyMDEI mei;
                mei.ThreadId = GetCurrentThreadId();
                mei.ExceptionPointers = ep;
                mei.ClientPointers = FALSE;
                md(GetCurrentProcess(), pid, hf, 0 /*MiniDumpNormal*/, ep ? &mei : nullptr, nullptr, nullptr);
                CloseHandle(hf);
            }
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
static volatile LONG g_vehCrashDone = 0;
static LONG CALLBACK lp1VehFilter(EXCEPTION_POINTERS* ep) {
    // Ignore debug-print / thread-name pseudo exceptions (OutputDebugString raises 0x40010006 constantly).
    if (ep && ep->ExceptionRecord) {
        DWORD c = ep->ExceptionRecord->ExceptionCode;
        if (c == 0x40010006u || c == 0x4001000Au || c == 0x40010008u || c == 0x406D1388u || c == 0x80000003u) return EXCEPTION_CONTINUE_SEARCH;
    }
    // Vectored handler runs even if the game later installs its own SEH filter. Log once, then let
    // normal handling continue (WER dump still generated).
    if (InterlockedCompareExchange(&g_vehCrashDone, 1, 0) == 0) {
        ringAdd("VEH: unhandled exception captured");
        lp1CrashFilter(ep);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static void logf(const char* fmt, ...) {
    char line[512];
    va_list ap; va_start(ap, fmt);
    _vsnprintf_s(line, sizeof(line), _TRUNCATE, fmt, ap);
    va_end(ap);
    ringAdd(line);
    if (!g_log) return;
    EnterCriticalSection(&g_cs);
    fprintf(g_log, "%s\n", line);
    fflush(g_log);
    LeaveCriticalSection(&g_cs);
}

// ---------------- on-screen toast overlay (topmost click-through layered window) ----------------
static CRITICAL_SECTION g_uiCs;
static wchar_t g_toastText[160] = {0};
static volatile DWORD g_toastUntil = 0;
static void toast(const char* txt, DWORD ms) {
    EnterCriticalSection(&g_uiCs);
    MultiByteToWideChar(CP_UTF8, 0, txt, -1, g_toastText, 160);
    g_toastUntil = GetTickCount() + ms;
    LeaveCriticalSection(&g_uiCs);
}
static LRESULT CALLBACK overlayProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc; GetClientRect(h, &rc);
        HBRUSH br = CreateSolidBrush(RGB(0, 0, 0));
        FillRect(dc, &rc, br);
        DeleteObject(br);
        wchar_t text[160];
        EnterCriticalSection(&g_uiCs);
        wcscpy_s(text, g_toastText);
        LeaveCriticalSection(&g_uiCs);
        SetBkMode(dc, TRANSPARENT);
        HFONT font = CreateFontW(-28, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HFONT old = (HFONT)SelectObject(dc, font);
        RECT rs = rc; OffsetRect(&rs, 2, 2);
        SetTextColor(dc, RGB(0, 0, 0));
        DrawTextW(dc, text, -1, &rs, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SetTextColor(dc, RGB(90, 255, 140));
        DrawTextW(dc, text, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, old);
        DeleteObject(font);
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
struct FindWinCtx { DWORD pid; HWND best; LONG area; };
static BOOL CALLBACK findGameWinProc(HWND h, LPARAM lp) {
    FindWinCtx* c = (FindWinCtx*)lp;
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid != c->pid || !IsWindowVisible(h)) return TRUE;
    wchar_t title[8]; if (GetWindowTextW(h, title, 8) <= 0) return TRUE;
    RECT rc; if (!GetClientRect(h, &rc)) return TRUE;
    LONG area = (rc.right - rc.left) * (rc.bottom - rc.top);
    if (area > c->area) { c->area = area; c->best = h; }
    return TRUE;
}
static DWORD WINAPI overlayThread(LPVOID) {
    WNDCLASSW wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = overlayProc; wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = L"LP1CoopToast"; wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wc);
    const int W = 680, H = 60;
    HWND h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
        L"LP1CoopToast", L"", WS_POPUP, 0, 0, W, H, NULL, NULL, wc.hInstance, NULL);
    if (!h) return 0;
    SetLayeredWindowAttributes(h, RGB(0, 0, 0), 255, LWA_COLORKEY);
    bool shown = false;
    while (true) {
        DWORD now = GetTickCount();
        bool want = now < g_toastUntil;
        if (want) {
            FindWinCtx fc = { GetCurrentProcessId(), NULL, 0 };
            EnumWindows(findGameWinProc, (LPARAM)&fc);
            if (fc.best) {
                RECT cr; GetClientRect(fc.best, &cr);
                POINT tl = { 0, 0 }; ClientToScreen(fc.best, &tl);
                int x = tl.x + ((cr.right - cr.left) - W) / 2;
                int y = tl.y + 40;
                SetWindowPos(h, HWND_TOPMOST, x, y, W, H, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            }
            if (!shown) { ShowWindow(h, SW_SHOWNOACTIVATE); shown = true; }
            InvalidateRect(h, nullptr, FALSE);
            UpdateWindow(h);
        } else if (shown) {
            ShowWindow(h, SW_HIDE);
            shown = false;
        }
        Sleep(50);
    }
    return 0;
}

static void loadOptionsIni(const char* ini) {
    char b[32];
    #define LD_OPT(key, var) do { b[0]=0; GetPrivateProfileStringA("options", key, "", b, sizeof(b), ini); if (b[0]) var=(float)atof(b); } while(0)
    LD_OPT("PlayerSpeed", g_optPlayerSpeed);
    LD_OPT("VSSpeed", g_optVSSpeed);
    LD_OPT("AnchorLength", g_optAnchorRange);
    LD_OPT("Fov", g_optFov);
    LD_OPT("HudHideSec", g_optHudHideSec);
    LD_OPT("AirPullSpeed", g_optAirPullStep);
    LD_OPT("ShotPower", g_optShotPower);
    LD_OPT("Brightness", g_optBrightness);
    LD_OPT("Gamma", g_optGamma);
    LD_OPT("Highlight", g_optHighlight);
    LD_OPT("WhiteBalance", g_optWhiteBalance);
    #undef LD_OPT
    {
        char sb[16]; sb[0]=0;
        GetPrivateProfileStringA("options", "Screens", "", sb, sizeof(sb), ini);
        if (sb[0]) g_optTwoScreens = (atoi(sb) == 1) ? 0 : 1;
        sb[0]=0; GetPrivateProfileStringA("options", "SwapScreens", "", sb, sizeof(sb), ini);
        if (sb[0]) g_optSwapScreens = (atoi(sb) != 0) ? 1 : 0;
        sb[0]=0; GetPrivateProfileStringA("options", "SplitHorizontal", "", sb, sizeof(sb), ini);
        if (sb[0]) g_optSplitHorizontal = (atoi(sb) != 0) ? 1 : 0;
        sb[0]=0; GetPrivateProfileStringA("options", "InfiniteAmmo", "", sb, sizeof(sb), ini);
        if (sb[0]) g_optInfiniteAmmo = (atoi(sb) != 0) ? 1 : 0;
        sb[0]=0; GetPrivateProfileStringA("options", "InfiniteTeng", "", sb, sizeof(sb), ini);
        if (sb[0]) g_optInfiniteTeng = (atoi(sb) != 0) ? 1 : 0;
        sb[0]=0; GetPrivateProfileStringA("options", "P2Invuln", "", sb, sizeof(sb), ini);
        if (sb[0]) g_optP2Invuln = (atoi(sb) != 0) ? 1 : 0;
        sb[0]=0; GetPrivateProfileStringA("options", "FriendlyFire", "", sb, sizeof(sb), ini);
        if (sb[0]) g_optFriendlyFire = (atoi(sb) != 0) ? 1 : 0;
        sb[0]=0; GetPrivateProfileStringA("options", "P1InfiniteHP", "", sb, sizeof(sb), ini);
        if (sb[0]) g_optP1InfiniteHP = (atoi(sb) != 0) ? 1 : 0;
        sb[0]=0; GetPrivateProfileStringA("options", "P1Unaffected", "", sb, sizeof(sb), ini);
        if (sb[0]) g_optP1Unaffected = (atoi(sb) != 0) ? 1 : 0;
        sb[0]=0; GetPrivateProfileStringA("options", "PullP2Cutscene", "", sb, sizeof(sb), ini);
        if (sb[0]) g_optPullP2AfterCut = (atoi(sb) != 0) ? 1 : 0;
        sb[0]=0; GetPrivateProfileStringA("options", "LbPullP2", "", sb, sizeof(sb), ini);
        if (sb[0]) g_optLbPullP2 = (atoi(sb) != 0) ? 1 : 0;
        sb[0]=0; GetPrivateProfileStringA("options", "Hdr", "", sb, sizeof(sb), ini);
        if (sb[0]) { int hv = atoi(sb); if (hv >= 0 && hv <= 2) g_optHdrMode = hv; }
    }
    // backward compat: old builds stored [net] Fov=; only use it when [options] Fov is absent
    b[0]=0; GetPrivateProfileStringA("options", "Fov", "", b, sizeof(b), ini);
    if (!b[0]) {
        b[0]=0; GetPrivateProfileStringA("net", "Fov", "", b, sizeof(b), ini);
        if (b[0]) { float v=(float)atof(b); if (v>10.0f && v<150.0f) g_optFov=v; }
    }
    if (g_optPlayerSpeed < 0.5f || g_optPlayerSpeed > 4.0f) g_optPlayerSpeed = 1.0f;
    if (g_optVSSpeed < 0.5f || g_optVSSpeed > 4.0f) g_optVSSpeed = 1.0f;
    if (g_optAnchorRange < 1000.0f || g_optAnchorRange > 8000.0f) g_optAnchorRange = 1200.0f;
    if (g_optFov < 30.0f || g_optFov > 140.0f) g_optFov = 50.0f;
    if (g_optHudHideSec < 0.0f || g_optHudHideSec > 10.0f) g_optHudHideSec = 0.0f;
    if (g_optAirPullStep < 10.0f || g_optAirPullStep > 200.0f) g_optAirPullStep = 30.0f;
    if (g_optShotPower < 1.0f || g_optShotPower > 10.0f) g_optShotPower = 1.0f;
    if (g_optBrightness < 20.0f || g_optBrightness > 160.0f) g_optBrightness = 100.0f;
    if (g_optGamma < 0.50f || g_optGamma > 3.0f) g_optGamma = 1.0f;
    if (g_optHighlight < 30.0f || g_optHighlight > 100.0f) g_optHighlight = 100.0f;
    if (g_optWhiteBalance < 3000.0f || g_optWhiteBalance > 10000.0f) g_optWhiteBalance = 6500.0f;
}
static void saveOptionsIni() {
    if (!g_exeDir[0]) return;
    char p[MAX_PATH], v[32];
    snprintf(p, sizeof(p), "%s\\lp1coop.ini", g_exeDir);
    snprintf(v, sizeof(v), "%.2f", (double)g_optPlayerSpeed); WritePrivateProfileStringA("options", "PlayerSpeed", v, p);
    snprintf(v, sizeof(v), "%.2f", (double)g_optVSSpeed); WritePrivateProfileStringA("options", "VSSpeed", v, p);
    snprintf(v, sizeof(v), "%.0f", (double)g_optAnchorRange); WritePrivateProfileStringA("options", "AnchorLength", v, p);
    snprintf(v, sizeof(v), "%.1f", (double)g_optFov); WritePrivateProfileStringA("options", "Fov", v, p);
    snprintf(v, sizeof(v), "%.1f", (double)g_optHudHideSec); WritePrivateProfileStringA("options", "HudHideSec", v, p);
    snprintf(v, sizeof(v), "%.0f", (double)g_optAirPullStep); WritePrivateProfileStringA("options", "AirPullSpeed", v, p);
    snprintf(v, sizeof(v), "%.2f", (double)g_optShotPower); WritePrivateProfileStringA("options", "ShotPower", v, p);
    WritePrivateProfileStringA("options", "Screens", g_optTwoScreens ? "2" : "1", p);
    WritePrivateProfileStringA("options", "SwapScreens", g_optSwapScreens ? "1" : "0", p);
    WritePrivateProfileStringA("options", "SplitHorizontal", g_optSplitHorizontal ? "1" : "0", p);
    WritePrivateProfileStringA("options", "InfiniteAmmo", g_optInfiniteAmmo ? "1" : "0", p);
    WritePrivateProfileStringA("options", "InfiniteTeng", g_optInfiniteTeng ? "1" : "0", p);
    WritePrivateProfileStringA("options", "P2Invuln", g_optP2Invuln ? "1" : "0", p);
    WritePrivateProfileStringA("options", "FriendlyFire", g_optFriendlyFire ? "1" : "0", p);
    WritePrivateProfileStringA("options", "P1InfiniteHP", g_optP1InfiniteHP ? "1" : "0", p);
    WritePrivateProfileStringA("options", "P1Unaffected", g_optP1Unaffected ? "1" : "0", p);
    WritePrivateProfileStringA("options", "PullP2Cutscene", g_optPullP2AfterCut ? "1" : "0", p);
    WritePrivateProfileStringA("options", "LbPullP2", g_optLbPullP2 ? "1" : "0", p);
    WritePrivateProfileStringA("options", "Hdr", g_optHdrMode == 0 ? "0" : (g_optHdrMode == 1 ? "1" : "2"), p);
    snprintf(v, sizeof(v), "%.0f", (double)g_optBrightness); WritePrivateProfileStringA("options", "Brightness", v, p);
    snprintf(v, sizeof(v), "%.2f", (double)g_optGamma); WritePrivateProfileStringA("options", "Gamma", v, p);
    snprintf(v, sizeof(v), "%.0f", (double)g_optHighlight); WritePrivateProfileStringA("options", "Highlight", v, p);
    snprintf(v, sizeof(v), "%.0f", (double)g_optWhiteBalance); WritePrivateProfileStringA("options", "WhiteBalance", v, p);
}
// ---- display brightness / gamma (F8) via per-monitor GDI gamma ramps ----
// Game runs windowed borderless; D3D9 gamma is ignored in windowed mode, so adjust the display LUT of
// every monitor directly. Brightness multiplies the ramp, gamma>1 darkens midtones. Identity ramp
// (brightness=100, gamma=1) and WM_DESTROY/crash restore the desktop to normal.
static int g_gammaActive = 0;
static int g_gammaLogs = 0;
static BOOL CALLBACK gammaMonProc(HMONITOR hm, HDC, LPRECT, LPARAM lp) {
    MONITORINFOEXW mi; memset(&mi, 0, sizeof(mi)); mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hm, (MONITORINFO*)&mi)) return TRUE;
    HDC dc = CreateDCW(L"DISPLAY", mi.szDevice, nullptr, nullptr);
    if (dc) {
        BOOL ok = SetDeviceGammaRamp(dc, (LPVOID)lp);
        if (g_gammaLogs < 8) {
            g_gammaLogs++;
            logf("gamma ramp: monitor %ws %s", mi.szDevice, ok ? "ok" : "failed");
        }
        DeleteDC(dc);
    }
    return TRUE;
}
static void pushGammaRamp(float brightnessPct, float gamma, float highlightPct, float wbKelvin, const char* why) {
    WORD ramp[3][256];
    float br = brightnessPct / 100.0f;
    if (gamma < 0.3f) gamma = 0.3f;
    if (gamma > 4.0f) gamma = 4.0f;
    float hl = highlightPct / 100.0f;
    if (hl < 0.30f) hl = 0.30f;
    if (hl > 1.0f) hl = 1.0f;
    // White balance: relative channel gains around 6500 K (lower K = warmer / less blue, higher = cooler).
    float t = (wbKelvin - 6500.0f) / 2500.0f;
    if (t < -1.2f) t = -1.2f;
    if (t > 1.2f) t = 1.2f;
    float rGain = 1.0f - 0.12f * t;
    float gGain = 1.0f; // keep green neutral
    float bGain = 1.0f + 0.16f * t;
    for (int i = 0; i < 256; i++) {
        float v = (float)i / 255.0f;
        if (gamma != 1.0f) v = powf(v, gamma);
        v *= br;
        // Highlight limiter: above the knee, compress linearly toward the requested white ceiling
        // instead of hard-clipping, so blown-out areas get dimmer without crushing the midtones.
        if (hl < 0.999f) {
            const float knee = 0.55f;
            if (v > knee) v = knee + (v - knee) * ((hl - knee) / (1.0f - knee));
        }
        float ch[3] = { v * rGain, v * gGain, v * bGain };
        for (int c = 0; c < 3; c++) {
            float x = ch[c];
            if (x < 0.0f) x = 0.0f;
            if (x > 1.0f) x = 1.0f;
            ramp[c][i] = (WORD)(x * 65535.0f + 0.9f);
        }
    }
    g_gammaActive = (brightnessPct != 100.0f || gamma != 1.0f || hl != 1.0f || wbKelvin != 6500.0f);
    g_gammaLogs = 0;
    logf("gamma: apply brightness=%.0f%% gamma=%.2f highlight=%.0f%% wb=%.0fK (%s)", (double)brightnessPct, (double)gamma, (double)highlightPct, (double)wbKelvin, why);
    EnumDisplayMonitors(nullptr, nullptr, gammaMonProc, (LPARAM)&ramp[0][0]);
}
static void applyScreenGamma() {
    pushGammaRamp((float)g_optBrightness, (float)g_optGamma, (float)g_optHighlight, (float)g_optWhiteBalance, "options");
}
static void resetScreenGamma() {
    if (!g_gammaActive) return;
    pushGammaRamp(100.0f, 1.0f, 100.0f, 6500.0f, "restore");
}
static void maybeReapplyGamma(const char* why) {
    if ((float)g_optBrightness != 100.0f || (float)g_optGamma != 1.0f || (float)g_optHighlight != 100.0f || (float)g_optWhiteBalance != 6500.0f)
        pushGammaRamp((float)g_optBrightness, (float)g_optGamma, (float)g_optHighlight, (float)g_optWhiteBalance, why);
}
// ---- Windows HDR (Advanced Color) detection + toggle (F8 -> LIGHTING/DISPLAY -> Windows HDR) ----
// Toggling Windows HDR switches the desktop composition/color pipeline and resets the GDI gamma LUT,
// which is what made the game's lighting look broken until HDR was toggled again. Expose the Windows
// HDR switch directly in the F8 display page and re-apply our gamma ramp when HDR turns off.
static volatile int g_winHdrState = -1; // -1 = unsupported/unknown, 0 = off, 1 = on
static int g_winHdrLogs = 0;
static int winHdrQuery() {
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS) return -1;
    if (np == 0 || np > 32) return -1;
    DISPLAYCONFIG_PATH_INFO paths[32];
    DISPLAYCONFIG_MODE_INFO modes[32];
    if (nm > 32) nm = 32;
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths, &nm, modes, nullptr) != ERROR_SUCCESS) return -1;
    int supported = 0, enabled = 0;
    for (UINT32 i = 0; i < np; i++) {
        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO info;
        memset(&info, 0, sizeof(info));
        info.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
        info.header.size = sizeof(info);
        info.header.adapterId = paths[i].targetInfo.adapterId;
        info.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&info.header) == ERROR_SUCCESS && info.advancedColorSupported) {
            supported++;
            if (info.advancedColorEnabled) enabled++;
        }
    }
    return supported > 0 ? (enabled > 0 ? 1 : 0) : -1;
}
static void winHdrSetAll(int enable) {
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS) return;
    if (np == 0 || np > 32) return;
    DISPLAYCONFIG_PATH_INFO paths[32];
    DISPLAYCONFIG_MODE_INFO modes[32];
    if (nm > 32) nm = 32;
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths, &nm, modes, nullptr) != ERROR_SUCCESS) return;
    for (UINT32 i = 0; i < np; i++) {
        DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO info;
        memset(&info, 0, sizeof(info));
        info.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
        info.header.size = sizeof(info);
        info.header.adapterId = paths[i].targetInfo.adapterId;
        info.header.id = paths[i].targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&info.header) != ERROR_SUCCESS || !info.advancedColorSupported) continue;
        if ((int)info.advancedColorEnabled == enable) continue;
        DISPLAYCONFIG_SET_ADVANCED_COLOR_STATE st;
        memset(&st, 0, sizeof(st));
        st.header.type = DISPLAYCONFIG_DEVICE_INFO_SET_ADVANCED_COLOR_STATE;
        st.header.size = sizeof(st);
        st.header.adapterId = paths[i].targetInfo.adapterId;
        st.header.id = paths[i].targetInfo.id;
        st.enableAdvancedColor = enable ? 1 : 0;
        LONG r = DisplayConfigSetDeviceInfo(&st.header);
        if (g_winHdrLogs < 40) {
            g_winHdrLogs++;
            logf("winhdr: target adapter=%x id=%u enable=%d -> %ld", (unsigned)paths[i].targetInfo.adapterId.LowPart,
                 (unsigned)paths[i].targetInfo.id, enable, (long)r);
        }
    }
}
static void winHdrToggle() {
    int cur = winHdrQuery();
    if (cur < 0) {
        logf("winhdr: no HDR-capable active display found");
        return;
    }
    int want = cur ? 0 : 1;
    logf("winhdr: toggle %d -> %d", cur, want);
    winHdrSetAll(want);
    g_winHdrState = want;
    Sleep(350); // let DWM/display pipeline settle before touching the gamma LUT
    if (want) resetScreenGamma(); else maybeReapplyGamma("win hdr off");
}
// Called from wndThread every ~500 ms: if Windows HDR changed (e.g. toggled from Windows settings or
// our F8 toggle), re-apply our display LUT or restore identity so the game lighting doesn't stay off.
static void winHdrPoll() {
    int st = winHdrQuery();
    if (g_winHdrState == -2) { g_winHdrState = st; return; } // first sample
    if (st == g_winHdrState) return;
    int old = g_winHdrState;
    g_winHdrState = st;
    if (g_winHdrLogs < 40) {
        g_winHdrLogs++;
        logf("winhdr: state changed %d -> %d", old, st);
    }
    if (st == 1) resetScreenGamma();
    else if (st == 0) maybeReapplyGamma("win hdr off");
}
static void clampOpt(int i, int dir) {
    float d = (float)dir;
    switch (i) {
        case 0: { float v = g_optPlayerSpeed + d * 0.1f; if (v < 0.5f) v = 0.5f; if (v > 4.0f) v = 4.0f; g_optPlayerSpeed = v; break; }
        case 1: { float v = g_optVSSpeed + d * 0.1f; if (v < 0.5f) v = 0.5f; if (v > 4.0f) v = 4.0f; g_optVSSpeed = v; break; }
        case 2: { float v = g_optAnchorRange + d * 100.0f; if (v < 1200.0f) v = 1200.0f; if (v > 8000.0f) v = 8000.0f; g_optAnchorRange = v; break; }
        case 3: { float v = g_optFov + d * 1.0f; if (v < 50.0f) v = 50.0f; if (v > 120.0f) v = 120.0f; g_optFov = v; break; }
        case 4: { float v = g_optHudHideSec + d * 0.5f; if (v < 0.0f) v = 0.0f; if (v > 10.0f) v = 10.0f; g_optHudHideSec = v; break; }
        case 5: { float v = g_optAirPullStep + d * 5.0f; if (v < 20.0f) v = 20.0f; if (v > 150.0f) v = 150.0f; g_optAirPullStep = v; break; }
        case 6: { float v = g_optShotPower + d * 0.25f; if (v < 1.0f) v = 1.0f; if (v > 10.0f) v = 10.0f; g_optShotPower = v; break; }
        case 7: g_optTwoScreens = g_optTwoScreens ? 0 : 1; break;
        case 8: g_optSwapScreens = g_optSwapScreens ? 0 : 1; break;
        case 9: g_optInfiniteAmmo = g_optInfiniteAmmo ? 0 : 1; break;
        case 10: g_optInfiniteTeng = g_optInfiniteTeng ? 0 : 1; break;
        case 11: g_optP2Invuln = g_optP2Invuln ? 0 : 1; break;
        case 12: g_optFriendlyFire = g_optFriendlyFire ? 0 : 1; break;
        case 13: g_optP1InfiniteHP = g_optP1InfiniteHP ? 0 : 1; break;
        case 14: g_optP1Unaffected = g_optP1Unaffected ? 0 : 1; break;
        case 15: g_optPullP2AfterCut = g_optPullP2AfterCut ? 0 : 1; break;
        case 16: { float v = g_optBrightness + d * 5.0f; if (v < 30.0f) v = 30.0f; if (v > 150.0f) v = 150.0f; g_optBrightness = v; break; }
        case 17: { float v = g_optGamma + d * 0.05f; if (v < 0.60f) v = 0.60f; if (v > 3.00f) v = 3.00f; g_optGamma = v; break; }
        case 18: { float v = g_optHighlight + d * 5.0f; if (v < 40.0f) v = 40.0f; if (v > 100.0f) v = 100.0f; g_optHighlight = v; break; }
        case 19: { float v = g_optWhiteBalance + d * 250.0f; if (v < 3500.0f) v = 3500.0f; if (v > 9500.0f) v = 9500.0f; g_optWhiteBalance = v; break; }
        case 20: g_optLbPullP2 = g_optLbPullP2 ? 0 : 1; break;
        case 21: g_optHdrMode = (g_optHdrMode + 1) % 3; break;
        case 22: winHdrToggle(); break;
        case 23: g_optSplitHorizontal = g_optSplitHorizontal ? 0 : 1; break;
    }
    if (i >= 16 && i != 22) applyScreenGamma();
    g_menuDirty = 1;
    saveOptionsIni();
}
static void optValueText(int i, wchar_t* out, int n) {
    switch (i) {
        case 0: swprintf_s(out, n, L"%.1f x", (double)g_optPlayerSpeed); break;
        case 1: swprintf_s(out, n, L"%.1f x", (double)g_optVSSpeed); break;
        case 2: swprintf_s(out, n, L"%.0f", (double)g_optAnchorRange); break;
        case 3: swprintf_s(out, n, L"%.0f", (double)g_optFov); break;
        case 4: swprintf_s(out, n, (g_optHudHideSec <= 0.01f) ? L"off" : L"%.1f s", (double)g_optHudHideSec); break;
        case 5: swprintf_s(out, n, L"%.0f", (double)g_optAirPullStep); break;
        case 6: swprintf_s(out, n, L"%.2f x", (double)g_optShotPower); break;
        case 7: swprintf_s(out, n, g_optTwoScreens ? L"2 screens" : L"1 screen"); break;
        case 8: swprintf_s(out, n, g_optSwapScreens ? L"P1 right / P2 left" : L"P1 left / P2 right"); break;
        case 9: swprintf_s(out, n, g_optInfiniteAmmo ? L"on" : L"off"); break;
        case 10: swprintf_s(out, n, g_optInfiniteTeng ? L"on" : L"off"); break;
        case 11: swprintf_s(out, n, g_optP2Invuln ? L"on" : L"off"); break;
        case 12: swprintf_s(out, n, g_optFriendlyFire ? L"on" : L"off"); break;
        case 13: swprintf_s(out, n, g_optP1InfiniteHP ? L"on" : L"off"); break;
        case 14: swprintf_s(out, n, g_optP1Unaffected ? L"on" : L"off"); break;
        case 15: swprintf_s(out, n, g_optPullP2AfterCut ? L"on" : L"off"); break;
        case 16: swprintf_s(out, n, L"%.0f%%", (double)g_optBrightness); break;
        case 17: swprintf_s(out, n, L"%.2f", (double)g_optGamma); break;
        case 18: swprintf_s(out, n, L"%.0f%%", (double)g_optHighlight); break;
        case 19: swprintf_s(out, n, L"%.0f K", (double)g_optWhiteBalance); break;
        case 20: swprintf_s(out, n, g_optLbPullP2 ? L"on" : L"off"); break;
        case 21: swprintf_s(out, n, g_optHdrMode == 2 ? L"High" : (g_optHdrMode == 1 ? L"Medium" : L"Low")); break;
        case 22: swprintf_s(out, n, g_winHdrState == 1 ? L"On" : (g_winHdrState == 0 ? L"Off" : L"n/a")); break;
        case 23: swprintf_s(out, n, g_optSplitHorizontal ? L"Top/Bottom" : L"Left/Right"); break;
        default: out[0] = 0;
    }
}
static LRESULT CALLBACK menuProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT rc; GetClientRect(h, &rc);
        HBRUSH br = CreateSolidBrush(RGB(12, 16, 24));
        FillRect(dc, &rc, br); DeleteObject(br);
        SetBkMode(dc, TRANSPARENT);
        HFONT font = CreateFontW(-24, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HFONT old = (HFONT)SelectObject(dc, font);
        RECT rt = { 24, 18, rc.right - 24, 60 };
        SetTextColor(dc, g_menuPage ? RGB(255, 215, 94) : RGB(120, 230, 255));
        DrawTextW(dc, g_menuPage ? L"LP1 CO-OP OPTIONS — LIGHTING / DISPLAY  (F8: close)"
                                : L"LP1 CO-OP OPTIONS — MAIN  (F8: close)", -1, &rt, DT_LEFT | DT_SINGLELINE);
        int pc = menuPageCount();
        for (int i = 0; i < pc; i++) {
            int oi = menuOptIndex(i);
            wchar_t line[128], val[32];
            optValueText(oi, val, 32);
            swprintf_s(line, 128, L"%s%-18s   %s", (i == g_menuSel) ? L"> " : L"  ", kMenuNames[oi], val);
            RECT r = { 24, 56 + i * 34, rc.right - 24, 90 + i * 34 };
            SetTextColor(dc, (i == g_menuSel) ? RGB(255, 230, 90) : RGB(235, 240, 245));
            DrawTextW(dc, line, -1, &r, DT_LEFT | DT_SINGLELINE);
        }
        RECT rf = { 24, rc.bottom - 40, rc.right - 24, rc.bottom - 10 };
        SetTextColor(dc, RGB(150, 170, 185));
        DrawTextW(dc, g_menuPage ? L"Up/Down: select   Left/Right: change   Tab/F9: Main options"
                                 : L"Up/Down: select   Left/Right: change   Tab/F9: Lighting options", -1, &rf, DT_LEFT | DT_SINGLELINE);
        SelectObject(dc, old); DeleteObject(font);
        EndPaint(h, &ps);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static void getSecondaryMonitorRect(RECT* out);
static DWORD WINAPI menuThread(LPVOID) {
    WNDCLASSW wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = menuProc; wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = L"LP1CoopMenu"; wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wc);
    const int W = 680;
    HWND hm[2] = { nullptr, nullptr };
    int nmon = GetSystemMetrics(SM_CMONITORS);
    int nm = (nmon >= 2) ? 2 : 1;
    for (int i = 0; i < nm; i++) {
        hm[i] = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
            L"LP1CoopMenu", L"", WS_POPUP, 0, 0, W, 100, NULL, NULL, wc.hInstance, NULL);
        if (hm[i]) SetLayeredWindowAttributes(hm[i], 0, 240, LWA_ALPHA);
    }
    if (!hm[0]) return 0;
    if ((float)g_optBrightness != 100.0f || (float)g_optGamma != 1.0f || (float)g_optHighlight != 100.0f || (float)g_optWhiteBalance != 6500.0f) applyScreenGamma();
    RECT mr = { 0, 0, 0, 0 };
    if (nm > 1) getSecondaryMonitorRect(&mr);
    bool shown = false, prevF8 = false, prevUp = false, prevDown = false, prevLeft = false, prevRight = false, prevTab = false, prevF9 = false;
    int shownPage = -1;
    while (true) {
        auto downKey = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        bool f8 = downKey(VK_F8);
        if (f8 && !prevF8) { g_menuOpen = g_menuOpen ? 0 : 1; g_menuDirty = 1; if (g_menuOpen) g_winHdrState = winHdrQuery(); }
        prevF8 = f8;
        if (g_menuOpen) {
            bool tab = downKey(VK_TAB), f9 = downKey(VK_F9);
            if ((tab && !prevTab) || (f9 && !prevF9)) {
                g_menuPage = g_menuPage ? 0 : 1;
                g_menuSel = 0;
                g_menuDirty = 1;
            }
            prevTab = tab; prevF9 = f9;
            int pc = menuPageCount();
            if (g_menuSel >= pc) g_menuSel = 0;
            bool up = downKey(VK_UP), dn = downKey(VK_DOWN), lf = downKey(VK_LEFT), rt = downKey(VK_RIGHT);
            if (up && !prevUp) { g_menuSel = (g_menuSel + pc - 1) % pc; g_menuDirty = 1; }
            if (dn && !prevDown) { g_menuSel = (g_menuSel + 1) % pc; g_menuDirty = 1; }
            if (lf && !prevLeft) clampOpt(menuOptIndex(g_menuSel), -1);
            if (rt && !prevRight) clampOpt(menuOptIndex(g_menuSel), +1);
            prevUp = up; prevDown = dn; prevLeft = lf; prevRight = rt;
            int H = 56 + pc * 34 + 70;
            if (!shown || shownPage != g_menuPage) {
                int x = (GetSystemMetrics(SM_CXSCREEN) - W) / 2;
                int y = (GetSystemMetrics(SM_CYSCREEN) - H) / 2 - 80;
                SetWindowPos(hm[0], HWND_TOPMOST, x, y, W, H, SWP_NOACTIVATE | SWP_SHOWWINDOW);
                ShowWindow(hm[0], SW_SHOWNOACTIVATE);
                if (nm > 1 && hm[1]) {
                    int sw = mr.right - mr.left, sh = mr.bottom - mr.top;
                    SetWindowPos(hm[1], HWND_TOPMOST, mr.left + (sw - W) / 2, mr.top + (sh - H) / 2, W, H, SWP_NOACTIVATE | SWP_SHOWWINDOW);
                    ShowWindow(hm[1], SW_SHOWNOACTIVATE);
                }
                shown = true; shownPage = g_menuPage; g_menuDirty = 1;
            }
            if (g_menuDirty) {
                g_menuDirty = 0;
                for (int i = 0; i < nm; i++) if (hm[i]) { InvalidateRect(hm[i], nullptr, FALSE); UpdateWindow(hm[i]); }
            }
        } else {
            prevUp = prevDown = prevLeft = prevRight = prevTab = prevF9 = false;
            if (shown) {
                for (int i = 0; i < nm; i++) if (hm[i]) ShowWindow(hm[i], SW_HIDE);
                shown = false; shownPage = -1;
            }
        }
        Sleep(25);
    }
    return 0;
}

typedef void (__thiscall *fn_createUnits)(void* self, int idx);
typedef void (__thiscall *fn_resetLoadout)(void* plinfo, void* ctrl);
typedef void (__thiscall *fn_createCharacter)(void* ctrl, int a, int b, int c);
typedef void (__thiscall *fn_clearDeadRefs)(void* self);
typedef void (__thiscall *fn_setTarget)(void* cam, void* unit, int a, float b);
typedef void (__thiscall *fn_vfunc)(void* self);
typedef void (__fastcall *fn_ctrlUpdate)(void* self, void* edx);

static fn_clearDeadRefs orig_clearDeadRefs = nullptr;
static fn_ctrlUpdate orig_ctrlUpdate = nullptr;
static int g_updCalls0 = 0, g_updCalls1 = 0;
static uint32_t g_updCaller = 0;
static int g_activated = 0;
static int g_frame = 0;
static uint32_t g_char1 = 0, g_ctrl1 = 0, g_cam0 = 0, g_char0 = 0, g_ctrl0 = 0;

// ---------------- down / spectate / checkpoint respawn ----------------
static volatile int g_localDown = 0;       // our local player (char0) is downed and spectating
static volatile int g_remoteDown = 0;      // peer's player (our char1 puppet) is downed (from peer packet)
static volatile uint32_t g_reviveSeq = 0;  // bumped locally when we respawn the pair
static volatile uint32_t g_peerReviveSeq = 0;
static volatile int g_ckptPending = 0;     // actContinuePoint fired
static volatile int g_peerRevivePending = 0;
static int g_bothDownTimer = 0;
static int g_spectating = 0;
static int g_downLogs = 0;
static uint32_t g_lastChapter = 0, g_lastP0 = 0;
static int g_camRepairLogs = 0;
// Cutscene-skip / stage-reload transitions swap player pointers several times in a row
// (skip recompute -> temporary P1/P2 objects -> revert to originals). Wait for stability
// before adopting/creating P2 so the mod never races the game's own teardown.
static DWORD g_settleUntil = 0;
static int g_settleLogs = 0;
#define STAGE_SETTLE_MS 1200

static bool isPlayerChar(uint32_t p) { return p != 0 && (p == g_char0 || p == g_char1); }

// Readability check without raising an AV (resolveAttackerOwner probes attacker-owned objects that may be
// garbage shell/effect pointers; an AV there is caught by SEH but our VEH logger would dump a bogus crash).
static bool ptrReadableRange(uint32_t va, uint32_t len) {
    if (va < 0x10000u || va >= 0x7ff00000u || len == 0) return false;
    uintptr_t cur = (uintptr_t)va, end = cur + (uintptr_t)len;
    if (end < cur) return false;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((LPCVOID)cur, &mbi, sizeof(mbi))) return false;
        if (mbi.State != MEM_COMMIT) return false;
        if (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)) return false;
        if (!(mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return false;
        uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        if (next <= cur) return false;
        cur = next;
    }
    return true;
}
static bool ptrReadable4(uint32_t va) { return ptrReadableRange(va, 4); }
// In-engine cutscene/demo flag (sPlanetMain+0x103B0 bit 0x8000000). During a cutscene the engine
// owns the viewport/camera setup (cinematic camera, letterbox); forcing the split viewports/cameras
// or the split FOV over it prevents the cutscene from showing. Leave the engine's setup alone then.
static volatile int g_cutSeen = 0; // set whenever the cutscene flag is observed (used to detect its end)
static bool splitCutsceneActive() {
    if (!g_splitScreen) return false;
    uint32_t sm = *(uint32_t*)(A(GA.mainGlobal));
    if (sm < 0x10000u || !ptrReadableRange(sm + 0x103b0, 4)) return false;
    bool cut = (*(uint32_t*)(uintptr_t)(sm + 0x103b0) & 0x8000000u) != 0;
    if (cut) g_cutSeen = 1;
    return cut;
}
// Full-screen engine menus/overlays (pause menu, mission failed / result / intermission screens, hint
// page): these draw one native 1920x1080 frame, not the split gameplay view. sPlanetMain+0x103B4 bit
// 0x400000 is set by uIdPause00::setGamePaused (along with 0x200000 which also freezes the radio under
// hints/demos); +0x103B0 bit 0x80000 marks the exposition hint screen. Normally gameplay has b4=0x8000
// and b0=0x10, so any of these bits means "not split gameplay".
static bool splitMenuActive() {
    if (!g_splitScreen) return false;
    uint32_t sm = *(uint32_t*)(A(GA.mainGlobal));
    if (sm < 0x10000u || !ptrReadableRange(sm + 0x103b0, 8)) return false;
    uint32_t b0 = *(uint32_t*)(uintptr_t)(sm + 0x103b0);
    uint32_t b4 = *(uint32_t*)(uintptr_t)(sm + 0x103b4);
    return (b4 & 0x00400000u) != 0 || (b4 & 0x00200000u) != 0 || (b0 & 0x00080000u) != 0;
}
static bool charPtrOk(uint32_t ch);
// True only while a real split-screen campaign session is live. tick() stops running in the front-end,
// so after returning to the main menu g_activated stays stale (=1) and the flags above are not always
// set (the title screen only sets the demo bit while its attract movie plays). Require the live P1
// controller + valid player character in the active area manager slot instead.
static bool splitGameplayLive() {
    if (!g_activated || !g_splitScreen) return false;
    uint32_t am = *(uint32_t*)(A(GA.areaMgrGlobal));
    if (am < 0x10000u || !ptrReadableRange(am + 0x30, 8)) return false;
    uint32_t p0 = *(uint32_t*)(uintptr_t)(am + 0x30);
    if (p0 < 0x10000u || !ptrReadableRange(p0 + 0x160, 8)) return false;
    uint32_t ctrl0 = *(uint32_t*)(uintptr_t)(p0 + 0x160);
    if (ctrl0 < 0x10000u || !ptrReadable4(ctrl0 + 0x30)) return false;
    uint32_t ch0 = *(uint32_t*)(uintptr_t)(ctrl0 + 0x30);
    return ch0 != 0 && charPtrOk(ch0);
}
// Valid live game character: readable object, embedded unit vtable (0x00b0xxxx), not the results placeholder.
static bool charPtrOk(uint32_t ch) {
    if (!ptrReadableRange(ch, 0x1230)) return false;
    uint32_t vt = 0;
    __try { vt = *(uint32_t*)(uintptr_t)ch; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if ((vt & 0xfff00000u) != 0x00b00000u) return false;
    if ((vt & 0x00ffffffu) == 0x00c1bbccu) return false;
    return true;
}
static int charCategorySafe(uint32_t ch) {
    if (!ch || !charPtrOk(ch) || !ptrReadableRange(ch + 0xb85, 1)) return -1;
    return (int)*(uint8_t*)(uintptr_t)(ch + 0xb85);
}
// Mounting/dismounting a Vital Suit swaps ctrl0+0x30 between the on-foot human (category 1) and
// the VS actor (category 2) while the controller/stage stay the same. That is NOT a stage reset.
static bool isVsMountSwap(uint32_t oldCh, uint32_t newCh) {
    int a = charCategorySafe(oldCh), b = charCategorySafe(newCh);
    return (a == 1 && b == 2) || (a == 2 && b == 1);
}
static uint32_t readU32Safe(uint32_t va) {
    if (!ptrReadable4(va)) return 0;
    __try { return *(uint32_t*)(uintptr_t)va; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// Block the optional LB pull while the engine is in a transition/death state. Pulling a player who
// just fell/died interrupts the engine's checkpoint/character rebuild (STAGE RESET storms) and can
// leave the HUD detached. Wait until both players are alive and the stage is settled.
static void testP2LoadoutRestore(); // defined after P2 loadout snapshot/restore helpers
static bool splitPullBlocked(uint32_t ch0, uint32_t ch1) {
    if (!g_splitScreen) return false;
    if ((int32_t)(GetTickCount() - g_settleUntil) < 0) return true;
    if (splitCutsceneActive() || splitMenuActive()) return true;
    if (!ch0 || !ch1 || !charPtrOk(ch0) || !charPtrOk(ch1)) return true;
    uint32_t d0 = readU32Safe(ch0 + 0xd90), d1 = readU32Safe(ch1 + 0xd90);
    if ((d0 & 0x8004u) || (d1 & 0x8004u)) return true;
    float l0 = 0.0f, l1 = 0.0f;
    __try {
        l0 = *(float*)(uintptr_t)(ch0 + 0x1218);
        l1 = *(float*)(uintptr_t)(ch1 + 0x1218);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return true; }
    return !(l0 > 0.0f) || !(l1 > 0.0f);
}
// Extra validity for a character we are about to mirror transforms into: the aim sub-object
// at char+0x161c (when present) must be aligned and readable (a freed char block holds 0x25 fill
// -> 0x25252526 here, which the hot module used to fault on).
static bool charSubPtrsOk(uint32_t ch) {
    if (!charPtrOk(ch)) return false;
    uint32_t n = readU32Safe(ch + 0x161c);
    if (n && ((n & 3) || !ptrReadableRange(n + 0x120, 0x80))) return false;
    return true;
}

// Attacker passed to damageCore/hit can be a shell effect (uShellEffect owner +0x100), a shell model
// (uShellModel owner +0xec8) or the unit itself. Engine resolution (damageCore 0x680be9..0x680c78) uses
// type checks 0x413d00(a3, 0xcb3678) -> [a3+0xec8], 0x413d00(a3, 0xcb39f8) -> [a3+0x100]; otherwise the
// raw attacker itself. Follow the same rule (then a few extra hops for nested effects) up to the owning
// player character. Previously we blindly tried +0x100 before +0xec8 on unclassified shell/effect
// objects; when +0x100 held an unrelated intermediate pointer the resolution failed (owner=0) and
// P2's grenades damaged P1.
typedef uint8_t (__fastcall *fn_typeCheck)(uint32_t self, void* edx, uint32_t typeDesc);
// A real engine object pointer: readable header, vtable pointer inside the game image, and a text
// function in vtable slot +0x10 (what 0x413d00 calls). Garbage attacker values that happen to point
// into a large committed heap region pass a plain readability check but crash 0x413d00's vtable call.
static bool isGameObjectPtr(uint32_t p) {
    if (!ptrReadableRange(p, 0x20)) return false;
    uint32_t vt = readU32Safe(p);
    if (vt < 0x00400000u || vt >= 0x00d60000u) return false;
    if (!ptrReadableRange(vt, 0x20)) return false;
    uint32_t fn = readU32Safe(vt + 0x10);
    if (fn < 0x00401000u || fn >= 0x00a90000u) return false;
    return true;
}
static uint32_t resolveAttackerOwner(uint32_t att) {
    fn_typeCheck isType = (fn_typeCheck)A(0x413d00);
    uint32_t cur = att;
    for (int hop = 0; hop < 6 && cur; hop++) {
        if (isPlayerChar(cur)) return cur;
        if (!isGameObjectPtr(cur)) break;
        uint32_t next = 0;
        bool typd = false;
        __try {
            if (isType(cur, nullptr, 0xcb3678u)) { next = readU32Safe(cur + 0xec8); typd = true; }
            else if (isType(cur, nullptr, 0xcb39f8u)) { next = readU32Safe(cur + 0x100); typd = true; }
        } __except (EXCEPTION_EXECUTE_HANDLER) { next = 0; typd = false; }
        if (typd) {
            if (!next || next == cur || !ptrReadable4(next)) break;
            cur = next;
            continue;
        }
        uint32_t a = readU32Safe(cur + 0xec8);
        uint32_t b = readU32Safe(cur + 0x100);
        if (a == g_char0 || a == g_char1) { cur = a; continue; }
        if (b == g_char0 || b == g_char1) { cur = b; continue; }
        // follow a readable non-player owner candidate only if it looks like a unit (vt 0xb0xxxx)
        uint32_t cand = 0;
        if (a >= 0x10000u && a < 0x7fff0000u && a != cur && ptrReadable4(a)) cand = a;
        else if (b >= 0x10000u && b < 0x7fff0000u && b != cur && ptrReadable4(b)) cand = b;
        if (cand) {
            uint32_t cvt = readU32Safe(cand);
            if ((cvt & 0xfff00000u) == 0x00b00000u) { cur = cand; continue; }
        }
        break;
    }
    return isPlayerChar(cur) ? cur : 0;
}
// Shell/effect-like raw attacker (category 5 or engine shell classes).
static bool isShellOrEffect(uint32_t att) {
    if (!att || !isGameObjectPtr(att)) return false;
    __try {
        fn_typeCheck isType = (fn_typeCheck)A(0x413d00);
        if (isType(att, nullptr, 0xcb3678u) || isType(att, nullptr, 0xcb39f8u)) return true;
        if (ptrReadableRange(att + 0xb85, 1) && *(uint8_t*)(uintptr_t)(att + 0xb85) == 5) return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
// Scan a shell/effect object for a direct pointer to either player character (owner or the player it
// was spawned by/homing on) when the engine owner chain yielded nothing.
static bool objectRefsPlayerChar(uint32_t obj, uint32_t* outHit) {
    if (!obj || !ptrReadableRange(obj, 0x1230)) return false;
    __try {
        const uint32_t* p = (const uint32_t*)(uintptr_t)obj;
        for (int i = 0; i < 0x1230 / 4; i++) {
            uint32_t v = p[i];
            if (v && (v == g_char0 || v == g_char1)) { if (outHit) *outHit = v; return true; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
// Resolve the player that caused a hit. Straight attacker chain first (melee/VS/direct unit), then
// fall back to scanning shell/effect objects for a direct reference to P1/P2 (bullets/grenades pass
// a shell object whose owner chain the generic walker can miss). Used by friendly-fire, shot power
// and hit logging so normal gunfire is attributed to the right player in every case.
static uint32_t resolvePlayerAttacker(uint32_t raw) {
    uint32_t own = resolveAttackerOwner(raw);
    if (own) return own;
    if (raw && isShellOrEffect(raw)) {
        uint32_t hit = 0;
        if (objectRefsPlayerChar(raw, &hit)) return hit;
    }
    if (raw) {
        uint32_t a = readU32Safe(raw + 0x1a14);
        if (isPlayerChar(a)) return a;
        uint32_t b = readU32Safe(raw + 0x18);
        if (isPlayerChar(b)) return b;
    }
    return 0;
}
static int g_splitFfLogs = 0, g_splitFfUnresLogs = 0;
// Split-screen friendly-fire gate shared by the hit wrapper 0x681740 and damageCore 0x6809a0.
// Blocks damage AND hit reactions/knockback from the other player's bullets/grenades/explosions.
static bool splitIsFriendlyHit(uint32_t victim, uint32_t raw, const char* where) {
    if (!g_splitScreen || !g_activated || !isPlayerChar(victim)) return false;
    if (g_optFriendlyFire) return false; // F8 option: allow P1/P2 shots and explosions to hit each other
    uint32_t owner = resolveAttackerOwner(raw);
    if (owner && owner != victim && isPlayerChar(owner)) {
        if (g_splitFfLogs < 40) {
            g_splitFfLogs++;
            logf("split FF blocked (%s): victim=%08x raw=%08x owner=%08x rawb85=%u rawd86=%u rawvt=%08x n=%d",
                 where, victim, raw, owner, readU32Safe(raw + 0xb85) & 0xff, readU32Safe(raw + 0xd86) & 0xff, readU32Safe(raw), g_splitFfLogs);
        }
        return true;
    }
    if (owner == victim) return false; // own self-damage keeps engine behavior
    if (raw && isShellOrEffect(raw)) {
        uint32_t hit = 0;
        if (objectRefsPlayerChar(raw, &hit)) {
            if (g_splitFfUnresLogs < 40) {
                g_splitFfUnresLogs++;
                logf("split FF blocked shell (%s): victim=%08x raw=%08x ref=%08x vt=%08x f100=%08x fec8=%08x fdac=%08x fb85=%u fd86=%u n=%d",
                     where, victim, raw, hit, readU32Safe(raw), readU32Safe(raw + 0x100), readU32Safe(raw + 0xec8),
                     readU32Safe(raw + 0xdac), readU32Safe(raw + 0xb85) & 0xff, readU32Safe(raw + 0xd86) & 0xff, g_splitFfUnresLogs);
            }
            return true;
        }
        if (g_splitFfUnresLogs < 60) {
            g_splitFfUnresLogs++;
            logf("split FF shell unresolved (%s): victim=%08x raw=%08x vt=%08x f100=%08x fec8=%08x fdac=%08x fd86=%u",
                 where, victim, raw, readU32Safe(raw), readU32Safe(raw + 0x100), readU32Safe(raw + 0xec8),
                 readU32Safe(raw + 0xdac), readU32Safe(raw + 0xd86) & 0xff);
        }
    }
    return false;
}

static void clearDeathFlags(uint32_t ch) {
    if (!ch || !charPtrOk(ch)) return;
    *(uint32_t*)(uintptr_t)(ch + 0x114c) &= ~0x1000u;
    // 0xd90 bit 0x8000 is the engine's lethal/dead flag (set with bit 2 by 0x67cbe0). The camera's
    // setTarget (0x6260f0) checks bit 0x8000 and switches the camera controller into its death
    // camera state 10 (0x621660). Clearing only bit 2 left the camera permanently locked to the
    // death spot after a mod revive. Also clear +0xbec bit 1 set by 0x67cbe0.
    *(uint32_t*)(uintptr_t)(ch + 0xd90) &= ~(4u | 0x8000u);
    if (ptrReadable4(ch + 0xbec)) *(uint32_t*)(uintptr_t)(ch + 0xbec) &= ~2u;
}

// Keep a player character from reaching life 0 (no Mission Failed, no unit deletion).
static void clampPlayerLife(uint32_t ch) {
    if (!ch || !charPtrOk(ch)) return;
    float mx = *(float*)(uintptr_t)(ch + 0x1214);
    if (!(mx > 0.0f) || mx > 1.0e7f) mx = 1000.0f;
    *(float*)(uintptr_t)(ch + 0x1218) = 1.0f; // alive but nearly dead; mod treats the player as downed
    clearDeathFlags(ch);
}

static void restorePlayerChar(uint32_t ch) {
    if (!ch || !charPtrOk(ch)) return;
    __try {
        float mx = *(float*)(uintptr_t)(ch + 0x1214);
        if (!(mx > 0.0f) || mx > 1.0e7f) mx = 1000.0f;
        *(float*)(uintptr_t)(ch + 0x1218) = mx;
        float tengMax = *(float*)(uintptr_t)(ch + 0x1220);
        if (tengMax > 0.0f && tengMax < 1.0e7f) *(float*)(uintptr_t)(ch + 0x1224) = tengMax;
        *(uint32_t*)(uintptr_t)(ch + 0xd90) &= ~(4u | 0x8000u);
        if (ptrReadable4(ch + 0xbec)) *(uint32_t*)(uintptr_t)(ch + 0xbec) &= ~2u;
        *(uint32_t*)(uintptr_t)(ch + 0x114c) &= ~0x1000u;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// Copy survivor's transform block (uCoord at +0x30) and offset slightly so they don't overlap.
static void teleportNextTo(uint32_t dst, uint32_t src, float dx) {
    if (!dst || !src || dst == src) return;
    if (!charPtrOk(dst) || !charPtrOk(src)) return;
    __try {
        memcpy((void*)(uintptr_t)(dst + 0x30), (void*)(uintptr_t)(src + 0x30), 0x100);
        float* p = (float*)(uintptr_t)(dst + 0x30);
        p[0] += dx;
        p[1] += 150.0f; // slight drop-in instead of spawning inside/under the other player
        p[2] += 40.0f;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// Safe-position ring buffer: last ~4 s (16 samples, one per 30 frames) of grounded leader positions,
// so a respawn never lands inside geometry or over a pit the leader was just falling through.
#define SAFE_MAX 16
static float g_safePos[SAFE_MAX][3];
static int g_safeHead = 0, g_safeN = 0;
static void resetSafePos() { g_safeHead = 0; g_safeN = 0; }
static bool getSafePos(float out[3]) {
    if (g_safeN <= 0) return false;
    const float* s = g_safePos[(g_safeHead + SAFE_MAX - 1) % SAFE_MAX];
    out[0] = s[0]; out[1] = s[1] + 150.0f; out[2] = s[2];
    return true;
}
static void sampleSafePos(uint32_t lead) {
    if (!lead) return;
    __try {
        const float* p = (const float*)(uintptr_t)(lead + 0x30);
        if (!(p[0] > -1.0e6f && p[0] < 1.0e6f && p[1] > -1.0e6f && p[1] < 1.0e6f && p[2] > -1.0e6f && p[2] < 1.0e6f)) return;
        if (g_safeN > 0) {
            const float* last = g_safePos[(g_safeHead + SAFE_MAX - 1) % SAFE_MAX];
            float dy = p[1] - last[1];
            if (dy > 300.0f || dy < -600.0f) return; // falling or teleported: keep the previous grounded spot
        }
        float* d = g_safePos[g_safeHead];
        d[0] = p[0]; d[1] = p[1]; d[2] = p[2];
        g_safeHead = (g_safeHead + 1) % SAFE_MAX;
        if (g_safeN < SAFE_MAX) g_safeN++;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
// Put dst at the latest safe leader spot (offset by dx) using src's transform block as orientation base.
static void teleportToSafe(uint32_t dst, uint32_t src, float dx) {
    if (!dst || !charPtrOk(dst)) return;
    if (src && dst != src && charPtrOk(src)) {
        float sp[3];
        if (getSafePos(sp)) {
            __try {
                memcpy((void*)(uintptr_t)(dst + 0x30), (void*)(uintptr_t)(src + 0x30), 0x100);
                float* p = (float*)(uintptr_t)(dst + 0x30);
                p[0] = sp[0] + dx; p[1] = sp[1]; p[2] = sp[2];
                return;
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        teleportNextTo(dst, src, dx);
    }
}

static void setCamTarget(uint32_t cam, uint32_t ch) {
    if (cam && ch) ((fn_setTarget)A(GA.setTarget))((void*)(uintptr_t)cam, (void*)(uintptr_t)ch, 0xff, 0.0f);
}

// Camera death-state watchdog: setTarget (0x6260f0) switches a camera controller to its death
// camera state 10 (0x621660) when the target character's +0xd90 has bit 0x8000 set. Mod revives
// used to clear only bit 2, leaving cam1 stuck in state 10 at the place P2 fell/died (camera
// thousands of units from the character, right screen empty). If a player is alive, not downed,
// and the camera is still in state 10 far from the character, clear the stale dead flag and
// retarget the camera (setTarget resets state 10 -> normal state 1).
static int g_deadCamFixLogs = 0;
static void recoverStuckDeathCamera(uint32_t ch, uint32_t cam, const char* who) {
    if (!ch || !cam || !charPtrOk(ch)) return;
    if (!ptrReadableRange(cam, 0x3c8)) return;
    if (readU32Safe(cam + 0x3c0) != 0xau) return;
    uint32_t core = readU32Safe(cam + 0x40);
    if (!core || !ptrReadableRange(core, 0x58)) return;
    float px = 0, py = 0, pz = 0, cx = 0, cy = 0, cz = 0, life = 0;
    __try {
        px = *(float*)(uintptr_t)(ch + 0x30); py = *(float*)(uintptr_t)(ch + 0x34); pz = *(float*)(uintptr_t)(ch + 0x38);
        cx = *(float*)(uintptr_t)(core + 0x30); cy = *(float*)(uintptr_t)(core + 0x34); cz = *(float*)(uintptr_t)(core + 0x38);
        life = *(float*)(uintptr_t)(ch + 0x1218);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    float dx = cx - px, dy = cy - py, dz = cz - pz;
    float d2 = dx * dx + dy * dy + dz * dz;
    if (!(life > 0.0f) || g_localDown || g_remoteDown) return; // real death/downed state: leave it alone
    if (d2 < 1500.0f * 1500.0f) return;
    uint32_t d90 = readU32Safe(ch + 0xd90);
    __try {
        if (d90 & 0x8000u) *(uint32_t*)(uintptr_t)(ch + 0xd90) = d90 & ~0x8000u;
        if (ptrReadable4(ch + 0xbec)) *(uint32_t*)(uintptr_t)(ch + 0xbec) &= ~2u;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    setCamTarget(cam, ch);
    if (g_deadCamFixLogs < 20) {
        g_deadCamFixLogs++;
        logf("camera watchdog (%s): cam=%08x stuck in state 10 %.0f units from ch=%08x (life=%.0f d90=%08x) -> cleared dead flag + retarget", who, cam, sqrtf(d2), ch, life, d90);
    }
}

static void doRespawn(bool bumpSeq) {
    uint32_t ch0 = g_char0, ch1 = g_char1;
    if (ch0 && ch1) {
        if (g_localDown && g_remoteDown) {
            restorePlayerChar(ch0); restorePlayerChar(ch1);
            logf("respawn: BOTH players restored (ch0=%08x ch1=%08x)", ch0, ch1);
        } else if (g_localDown) {
            teleportToSafe(ch0, ch1, 500.0f); restorePlayerChar(ch0);
            logf("respawn: LOCAL player revived at last safe spot next to teammate (ch0=%08x ch1=%08x safeN=%d)", ch0, ch1, g_safeN);
        } else if (g_remoteDown) {
            teleportToSafe(ch1, ch0, 500.0f); restorePlayerChar(ch1);
            logf("respawn: REMOTE player revived at last safe spot next to local survivor (ch0=%08x ch1=%08x safeN=%d)", ch0, ch1, g_safeN);
        }
    }
    g_localDown = 0; g_remoteDown = 0; g_bothDownTimer = 0;
    if (bumpSeq) g_reviveSeq++;
    setCamTarget(g_cam0, ch0);
    g_spectating = 0;
    toast("RESPAWNED", 1800);
}

static void markLocalDown(const char* why) {
    if (!g_localDown) {
        g_localDown = 1;
        g_bothDownTimer = 0;
        logf("DOWN: local player downed (%s) -> will spectate teammate until checkpoint", why);
        toast("PLAYER 1 DOWN - SPECTATING TEAMMATE", 3000);
    }
}

// ---------------- network sync ----------------
#define PKT_MAGIC 0x4331504Cu // 'LP1C'
#pragma pack(push, 1)
struct Pkt {
    uint32_t magic;
    uint32_t seq;
    uint32_t sender;
    int32_t  lx, ly, rx, ry;   // raw PlPad sticks (PlPad+0x1c..+0x28)
    uint32_t m[5];             // PlPad button masks (+0x08..+0x18)
    uint32_t flags;            // bit0: sender's local player is downed (spectating)
    uint32_t reviveSeq;        // bumped when sender respawns the pair at a checkpoint
    uint32_t ckptSeq;          // bumped when sender reaches a checkpoint (continue point)
};

// ---- enemy / NPC sync (host-authoritative) ----
#define ENEMY_MAGIC 0x4531504Cu // 'LP1E'
#define DMG_MAGIC   0x4431504Cu // 'LP1D'
#define MAX_ENEMIES 512
#define MAX_SYNC_ENTRIES 64
struct EnemyEntry {
    uint32_t typeId;
    uint16_t seq;
    uint16_t flags;            // bit0 alive, bit1 dead
    float life;
    float pos[3];              // unit+0x30
    float quat[4];             // unit+0x40
    uint32_t netId;            // host-minted stable identity (0 = not assigned yet)
    uint32_t gen;              // generation/reuse counter
};
struct EnemySnap {
    uint32_t magic;
    uint32_t sender;
    uint32_t seq;
    uint16_t count;
    uint16_t reserved;
    EnemyEntry e[MAX_SYNC_ENTRIES];
};
struct DmgMsg {
    uint32_t magic;
    uint32_t sender;
    uint32_t typeId;
    uint16_t seq;
    uint16_t reserved;
    int32_t dmg;
};
// Host -> client "lethal hit" replay: the host's real uCharacter::damageCore call that killed a team3/team5
// unit, reduced to the engine-independent inputs (hit position, damage value + flags from the hit-info
// struct, and a4). The client re-runs its own orig_damageCore with a synthetic hit-info so the native
// death/break FSM (part effects, debris spawning) executes locally — needed for husks (cat3) and gives
// props (cat6/team5) real debris instead of a flag-only kill.
#define LETHAL_MAGIC 0x4C31504Cu // 'LP1L'
struct LethalMsg {
    uint32_t magic;
    uint32_t sender;
    uint32_t typeId;
    uint32_t netId;
    uint32_t seq;
    float pos[3];      // a1 hit position
    int32_t a4;        // damageCore a4
    int32_t f30;       // hit-node +0x30 (base damage)
    int32_t f48;       // hit-node +0x48 (flags)
    int32_t f4c;       // hit-node +0x4c (flags)
    int32_t f50;       // hit-node +0x50 (hit type/id)
    int32_t w42;       // hit-node +0x42 (word crit chance)
    int32_t hit94;     // hit-info +0x94 (0 or 2)
    int32_t attKind;   // 0 no attacker, 1 host char0, 2 host char1
};
struct EnemyRec {
    uint32_t unit;             // local unit pointer (kept while corpse still in registry)
    uint32_t typeId;
    uint16_t seq;
    uint16_t state;            // bit0 alive, bit1 dead, bit4 seen-this-tick
    uint32_t deadSend;         // snapshot countdown after death
    float lastPos[3];          // last known world position (used to match dead entries when seq diverges)
    uint32_t netId;            // host-minted stable id
    uint32_t gen;
    uint32_t lastSeen;         // g_frame when last matched in a host snapshot
    uint32_t lastLive;         // g_frame when host last reported this identity ALIVE
    uint32_t createdFrame;     // g_frame when this local entry was first tracked
};

// ---- cutscene / real-time event sync ----
#define CUT_MAGIC 0x5331504Cu // 'LP1S'
struct CutChar {
    float pos[3];              // unit+0x30
    float quat[4];             // unit+0x40
};
struct CutMsg {
    uint32_t magic;
    uint32_t sender;
    uint32_t seq;              // cutscene generation
    uint32_t active;           // 1 = cutscene running, 0 = ended
    CutChar c[2];              // c[0] = sender's local char0, c[1] = sender's puppet char1
    uint32_t pad[5];           // leader's local button masks (forwarded to follower to mirror skip)
};
#define POS_MAGIC 0x5031504Cu  // 'LP1P' host -> client player transform
struct PosMsg {
    uint32_t magic;
    uint32_t sender;
    uint32_t seq;
    CutChar c0;                // host's local char0 pos/quat
};
// P2 void-fall protection: a rescued P2 transform block (char+0x30, 0x100 bytes = position + quat +
// orientation/velocity state) synced both ways so the client's real P2 and the host's P2 puppet always
// end up at the same safe spot. kind=0 carries a block to apply, kind=1 asks the client to rescue/sync.
#define RESCUE_MAGIC 0x5231504Cu // 'LP1R'
#define RESCUE_BLOCK 0x100
struct RescueMsg {
    uint32_t magic;
    uint32_t sender;
    uint32_t seq;
    uint32_t kind;
    float pos[3];
    unsigned char block[RESCUE_BLOCK];
};
// Host-authoritative campaign state (sPlanetMain flag bitfields + current stage id).
#define STATE_MAGIC 0x5431504Cu // 'LP1T'
#define STATE_WORDS 50
struct StateMsg {
    uint32_t magic;
    uint32_t sender;
    uint32_t seq;
    uint32_t stageId;          // [0xcac7d8]
    uint32_t reserved;
    uint32_t data[STATE_WORDS]; // global[8] | mission[16] | enemySet[8] | area/hit[18]
};
// Host-authoritative OSF ObjSet activation (new enemy wave): replay sAreaSet::actObjSet on the client.
#define OBJSET_MAGIC 0x4F31504Cu // 'LP1O'
struct ObjSetMsg {
    uint32_t magic;
    uint32_t sender;
    uint32_t seq;
    uint32_t stageId;
    int32_t  groups[4];        // record +0xc4..+0xca (int16 each, -1 = empty)
    uint32_t ctrl;             // record +0xcc (0 = spawn once, 1 = kill, 2 = kill+respawn)
    uint32_t reqCount;         // number of full cObjSetControl requests captured on host (0..4)
    uint8_t  reqs[4][0x204];   // full 0x204-byte requests passed to 0x950480 on host (POD snapshot)
};
// Host stage-transition flow calls (0x5b3830 set-stage-id, 0x5bcb10 load-area) replayed on client.
#define FLOW_MAGIC 0x4631504Cu // 'LP1F'
struct FlowMsg {
    uint32_t magic;
    uint32_t sender;
    uint32_t seq;
    uint32_t stageId;
    uint32_t kind;             // 0 = 0x5b3830(self=*[0xcab744], arg1), 1 = 0x5bcb10(self=*[0xcab9f4], a1, a2)
    int32_t  a1;
    int32_t  a2;
};
// Host continue-point event (checkpoint -> mission script advances area/stage); replayed on client.
#define CONT_MAGIC 0x4B31504Cu // 'LP1K'
struct ContMsg {
    uint32_t magic;
    uint32_t sender;
    uint32_t seq;
    uint32_t stageId;
    uint32_t obj;              // host's continue-point event object pointer (same deterministic heap layout)
};
// VS rocket orientation sync: client's real P2 rocket (vt 0x00be33f8) orientation/velocity block -> host
// applies it to its own P2-puppet rocket spawned the same frame (same origin, wrong aim direction).
#define ROCKET_MAGIC 0x5232504Cu // 'LP2R'
struct RocketOrientMsg {
    uint32_t magic;
    uint32_t sender;
    uint32_t seq;
    float pos[3];
    uint8_t data[0x50];        // rocket+0x40..0x8f (velocity + 3x4 orientation basis)
};
// Area/checkpoint snapshot: host's sInfoManager+0x1720 block (0xd00, includes stage at +0x40, pos at +0x20)
// and +0x1d0 block (0x1a0). Client stores them in its sInfoManager and writes both save files so a client
// restart/Continue loads the host's exact stage/checkpoint (worked live; now automated).
#define AREASYNC_MAGIC 0x4132504Cu // 'LP2A' live snapshot (host in mission: save + sim + pause if stage differs)
#define AREAFILE_MAGIC 0x4632504Cu // 'LP2F' host on-disk save file snapshot (mirror host file -> client file only)
struct AreaSyncMsg {
    uint32_t magic;
    uint32_t sender;
    uint32_t seq;
    uint32_t stageId;
    uint8_t  b1720[0xd00];
    uint8_t  b1d0[0x1a0];
};
#pragma pack(pop)

static SOCKET g_sock = INVALID_SOCKET;
static int g_port = 47777;
static int g_testLoopback = 0;
static sockaddr_in g_peers[8];
static int g_npeers = 0;
static volatile uint32_t g_senderId = 0;
static volatile uint32_t g_txSeq = 0;
static Pkt g_localPkt;
static volatile LONG g_haveLocal = 0;
static Pkt g_remotePkt;
static volatile LONG g_haveRemote = 0;
static volatile uint32_t g_remoteSeq = 0;
static volatile uint32_t g_rxCount = 0;
static volatile uint32_t g_lastPeer = 0;
static volatile DWORD g_lastRxTick = 0;
static volatile int g_lastSendRet = -999, g_lastSendErr = 0;

// enemy sync state
static EnemyRec g_en[MAX_ENEMIES];
static int g_enN = 0;
static volatile LONG g_haveSnap = 0;
static EnemySnap g_inSnap;
static DmgMsg g_dmgQ[32];
static int g_dmgHead = 0, g_dmgTail = 0;
static LethalMsg g_lethalQ[32];
static int g_lethalHead = 0, g_lethalTail = 0;
static int g_lethalLogs = 0;
static uint32_t g_snapSeq = 0;
static uint32_t g_nextNetId = 1;
static int g_enemyLogs = 0, g_enemyDmgLogs = 0, g_dmgSendLogs = 0;
static volatile int g_snapApplyCount = 0;
static uint32_t g_unitMgr = 0;
static volatile uint32_t g_peerCutPad[5] = {0,0,0,0,0};

// cutscene sync state
static volatile int g_cutLastTick = -100000;
static volatile uint32_t g_cutLeaderId = 0;
static volatile uint32_t g_cutSeq = 0;
static volatile int g_cutWasLocal = 0;
static volatile int g_cutNeutralRemote = 0;
static volatile LONG g_haveCut = 0;
static CutMsg g_inCut;
static volatile uint32_t g_peerCutTick = 0;
static uint32_t g_cutCooldownUntil = 0;
static int g_cutLogs = 0;
static volatile int g_cutLocalActive = 0;
static uint32_t g_ckptCounter = 0, g_peerCkptSeq = 0;
static volatile LONG g_havePos = 0;
static PosMsg g_inPos;
static volatile LONG g_haveState = 0;
static StateMsg g_inState;
static int g_stateLogs = 0;
static uint32_t g_stateTxSeq = 0;
static volatile LONG g_haveObjSet = 0;
static ObjSetMsg g_inObjSet;
static uint32_t g_objSetTxSeq = 0;
static int g_objSetLogs = 0;
static RocketOrientMsg g_rocketQ[8];
static DWORD g_rocketQt[8];
static int g_rocketQn = 0;
static uint32_t g_rocketSeenCli[16];
static int g_rocketSeenCliN = 0;
static uint32_t g_rocketFixedHost[16];
static int g_rocketFixedHostN = 0;
static uint32_t g_rocketTxSeq = 0;
static int g_rocketLogs = 0;
static volatile LONG g_haveAreaSync = 0;
static AreaSyncMsg g_inAreaSync;
static uint32_t g_areaSyncTxSeq = 0;
static uint32_t g_areaSyncLastSent = 0;
static int g_areaSyncLogs = 0;
static volatile int g_syncPauseLoad = 0;
// Latest host snapshot received by the client; kept so the client's own save file can be re-mirrored
// continuously (the client game still writes its local save at checkpoints with stale P2 progress).
static volatile LONG g_hostSnapValid = 0;
static AreaSyncMsg g_hostSnap;
static int g_clientSaveLogs = 0;
static FlowMsg g_flowQ[64];
static int g_flowHead = 0, g_flowTail = 0;
static uint32_t g_flowTxSeq = 0;
static int g_flowLogs = 0;
static ContMsg g_contQ[16];
static int g_contHead = 0, g_contTail = 0;
static uint32_t g_contTxSeq = 0;
static int g_contLogs = 0;
static volatile int g_linkShown = 0;
static int g_posSendSeq = 0, g_leashLogs = 0;
static RescueMsg g_rescueQ[8];
static int g_rescueHead = 0, g_rescueTail = 0;
static uint32_t g_rescueTxSeq = 0, g_rescueLastRxSeq = 0;

// ---------------- reliable ordered TCP event channel (critical events; UDP stays for streams) ----------------
// TCP port = UDP port + 1. Host listens; client learns the host IP from incoming UDP packets and connects
// with TCP_NODELAY. Critical events (damage intents, campaign state, wave/flow calls) use TCP when the
// channel is up and fall back to UDP otherwise, so nothing breaks if the TCP connect fails (e.g. firewall).
static SOCKET g_tcpListen = INVALID_SOCKET;
static SOCKET g_tcp = INVALID_SOCKET;
static volatile LONG g_tcpUp = 0;
static CRITICAL_SECTION g_tcpCs;
static volatile uint32_t g_tcpRxMsgs = 0, g_tcpTxMsgs = 0;
static volatile uint32_t g_peerAddrIp = 0;
static void handleDatagram(char* buf, int n, const sockaddr_in* from);

static bool tcpSendAll(SOCKET s, const char* p, int len) {
    int sent = 0;
    while (sent < len) {
        int r = send(s, p + sent, len - sent, 0);
        if (r <= 0) return false;
        sent += r;
    }
    return true;
}
static bool sendReliableToPeer(const void* data, int len) {
    if (g_npeers == 1) {
        EnterCriticalSection(&g_tcpCs);
        SOCKET s = g_tcp;
        if (s != INVALID_SOCKET) {
            uint32_t hdr = (uint32_t)len;
            bool ok = tcpSendAll(s, (const char*)&hdr, 4) && tcpSendAll(s, (const char*)data, len);
            if (ok) { g_tcpTxMsgs++; LeaveCriticalSection(&g_tcpCs); return true; }
            closesocket(s); g_tcp = INVALID_SOCKET; InterlockedExchange(&g_tcpUp, 0);
            logf("tcp: send failed err=%d -> closing channel, UDP fallback + reconnect", WSAGetLastError());
        }
        LeaveCriticalSection(&g_tcpCs);
    }
    if (g_sock == INVALID_SOCKET) return false;
    for (int i = 0; i < g_npeers; i++)
        sendto(g_sock, (const char*)data, len, 0, (sockaddr*)&g_peers[i], sizeof(sockaddr_in));
    return true;
}

static DWORD WINAPI tcpReaderThread(LPVOID p) {
    SOCKET s = (SOCKET)(uintptr_t)p;
    char* buf = (char*)malloc(65536);
    int have = 0;
    if (buf) {
        while (true) {
            int n = recv(s, buf + have, 65536 - have, 0);
            if (n <= 0) break;
            have += n;
            int off = 0;
            while (have - off >= 4) {
                uint32_t len = *(uint32_t*)(buf + off);
                if (len == 0 || len > 8192) { off = have; break; }
                if (have - off < 4 + (int)len) break;
                handleDatagram(buf + off + 4, (int)len, nullptr);
                g_tcpRxMsgs++;
                off += 4 + (int)len;
            }
            if (off > 0) { memmove(buf, buf + off, have - off); have -= off; }
            if (have >= 65536) have = 0;
        }
        free(buf);
    }
    EnterCriticalSection(&g_tcpCs);
    if (g_tcp == s) { closesocket(g_tcp); g_tcp = INVALID_SOCKET; InterlockedExchange(&g_tcpUp, 0); }
    LeaveCriticalSection(&g_tcpCs);
    logf("tcp: reader disconnected (rxMsgs=%u txMsgs=%u)", g_tcpRxMsgs, g_tcpTxMsgs);
    return 0;
}
static DWORD WINAPI tcpServerThread(LPVOID) {
    while (true) {
        fd_set rs; FD_ZERO(&rs); FD_SET(g_tcpListen, &rs);
        timeval tv = { 0, 200000 };
        int r = select(0, &rs, nullptr, nullptr, &tv);
        if (r <= 0) continue;
        sockaddr_in a; int al = sizeof(a);
        SOCKET c = accept(g_tcpListen, (sockaddr*)&a, &al);
        if (c == INVALID_SOCKET) { Sleep(100); continue; }
        int one = 1; setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (char*)&one, sizeof(one));
        DWORD sto = 200; setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, (char*)&sto, sizeof(sto));
        EnterCriticalSection(&g_tcpCs);
        if (g_tcp != INVALID_SOCKET) closesocket(g_tcp);
        g_tcp = c; InterlockedExchange(&g_tcpUp, 1);
        logf("tcp: host accepted client %08x:%u (nodelay)", ntohl(a.sin_addr.s_addr), ntohs(a.sin_port));
        CreateThread(nullptr, 0, tcpReaderThread, (LPVOID)(uintptr_t)c, 0, nullptr);
        LeaveCriticalSection(&g_tcpCs);
    }
}
static DWORD WINAPI tcpClientThread(LPVOID) {
    while (true) {
        if (g_tcp == INVALID_SOCKET) {
            uint32_t ip = g_peerAddrIp;
            if (!ip) { Sleep(100); continue; }
            SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (s == INVALID_SOCKET) { Sleep(1500); continue; }
            int one = 1; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char*)&one, sizeof(one));
            DWORD sto = 200; setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (char*)&sto, sizeof(sto));
            u_long nb = 1; ioctlsocket(s, FIONBIO, &nb);
            sockaddr_in a; memset(&a, 0, sizeof(a));
            a.sin_family = AF_INET; a.sin_port = htons((u_short)(g_port + 1)); a.sin_addr.s_addr = ip;
            int r = connect(s, (sockaddr*)&a, sizeof(a));
            bool ok = (r == 0);
            if (r != 0 && WSAGetLastError() == WSAEWOULDBLOCK) {
                fd_set ws, es; FD_ZERO(&ws); FD_ZERO(&es); FD_SET(s, &ws); FD_SET(s, &es);
                timeval tv = { 1, 0 };
                int sr = select(0, nullptr, &ws, &es, &tv);
                if (sr > 0 && FD_ISSET(s, &ws)) {
                    int soerr = 0, sl = sizeof(soerr);
                    getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soerr, &sl);
                    ok = (soerr == 0);
                }
            }
            bool adopted = false;
            if (ok) {
                nb = 0; ioctlsocket(s, FIONBIO, &nb);
                EnterCriticalSection(&g_tcpCs);
                if (g_tcp == INVALID_SOCKET) {
                    g_tcp = s; InterlockedExchange(&g_tcpUp, 1); adopted = true;
                    logf("tcp: client connected to %08x:%d (nodelay)", ntohl(ip), g_port + 1);
                    CreateThread(nullptr, 0, tcpReaderThread, (LPVOID)(uintptr_t)s, 0, nullptr);
                }
                LeaveCriticalSection(&g_tcpCs);
            }
            if (!adopted) closesocket(s);
        }
        Sleep(g_tcp == INVALID_SOCKET ? 1500 : 200);
    }
}
static void initTcp() {
    bool hostRole = (g_instIndex == 0) || (g_instIndex < 0 && g_roleOverride == 1);
    bool clientRole = (g_instIndex >= 1) || (g_instIndex < 0 && g_roleOverride == 2);
    if (!hostRole && !clientRole) return;
    if (hostRole) {
        SOCKET l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (l != INVALID_SOCKET) {
            int one = 1; setsockopt(l, SOL_SOCKET, SO_REUSEADDR, (char*)&one, sizeof(one));
            sockaddr_in a; memset(&a, 0, sizeof(a));
            a.sin_family = AF_INET; a.sin_port = htons((u_short)(g_port + 1)); a.sin_addr.s_addr = INADDR_ANY;
            if (bind(l, (sockaddr*)&a, sizeof(a)) == 0 && listen(l, 4) == 0) {
                g_tcpListen = l;
                CreateThread(nullptr, 0, tcpServerThread, nullptr, 0, nullptr);
                logf("tcp: listening on port %d", g_port + 1);
            } else {
                logf("tcp: listen bind/listen failed on port %d err=%d (UDP fallback)", g_port + 1, WSAGetLastError());
                closesocket(l);
            }
        }
    } else {
        CreateThread(nullptr, 0, tcpClientThread, nullptr, 0, nullptr);
        logf("tcp: client thread started (target port %d)", g_port + 1);
    }
}

static DWORD WINAPI netThread(LPVOID) {
    char buf[4096];
    while (true) {
        // Full drain: keep pulling datagrams until the socket is empty (up to 64 per wake) so
        // bursts of snapshots/damage messages are never dropped by the 50 ms timeout loop.
        fd_set rs; FD_ZERO(&rs); FD_SET(g_sock, &rs);
        timeval tv = { 0, 2000 };
        if (select(0, &rs, nullptr, nullptr, &tv) <= 0) continue;
        for (int drain = 0; drain < 64; drain++) {
            sockaddr_in from; int fl = sizeof(from);
            int n = recvfrom(g_sock, buf, sizeof(buf), 0, (sockaddr*)&from, &fl);
            if (n < 0) break;
            handleDatagram(buf, n, &from);
            fd_set rs2; FD_ZERO(&rs2); FD_SET(g_sock, &rs2);
            timeval tv0 = { 0, 0 };
            if (select(0, &rs2, nullptr, nullptr, &tv0) <= 0) break;
        }
    }
    return 0;
}

static void handleDatagram(char* buf, int n, const sockaddr_in* from) {
    if (n < 8) return;
    uint32_t magic = *(uint32_t*)buf;
    {
        bool validMagic = (magic == PKT_MAGIC || magic == ENEMY_MAGIC || magic == DMG_MAGIC || magic == CUT_MAGIC ||
                           magic == POS_MAGIC || magic == STATE_MAGIC || magic == OBJSET_MAGIC || magic == FLOW_MAGIC ||
                           magic == CONT_MAGIC || magic == LETHAL_MAGIC || magic == RESCUE_MAGIC ||
                           magic == ROCKET_MAGIC || magic == AREASYNC_MAGIC || magic == AREAFILE_MAGIC);
        if (validMagic && from && from->sin_addr.s_addr && from->sin_addr.s_addr != htonl(INADDR_LOOPBACK)) g_peerAddrIp = from->sin_addr.s_addr;
        else if (validMagic && from && !g_peerAddrIp) g_peerAddrIp = from->sin_addr.s_addr;
    }
        if (magic == PKT_MAGIC && n == (int)sizeof(Pkt)) {
            Pkt* p = (Pkt*)buf;
            if (p->sender != g_senderId) {
                EnterCriticalSection(&g_netCs);
                g_remotePkt = *p;
                g_remoteSeq = p->seq;
                g_lastPeer = p->sender;
                g_lastRxTick = GetTickCount();
                InterlockedExchange(&g_haveRemote, 1);
                g_rxCount++;
                LeaveCriticalSection(&g_netCs);
            }
        } else if (magic == ENEMY_MAGIC && n >= 16) {
            EnemySnap* s = (EnemySnap*)buf;
            if (s->sender != g_senderId && s->count <= MAX_SYNC_ENTRIES &&
                n >= 16 + (int)s->count * (int)sizeof(EnemyEntry)) {
                EnterCriticalSection(&g_netCs);
                memcpy(&g_inSnap, buf, 16 + (size_t)s->count * sizeof(EnemyEntry));
                g_inSnap.magic = ENEMY_MAGIC;
                g_lastPeer = s->sender;
                InterlockedExchange(&g_haveSnap, 1);
                LeaveCriticalSection(&g_netCs);
            }
        } else if (magic == DMG_MAGIC && n == (int)sizeof(DmgMsg)) {
            DmgMsg* d = (DmgMsg*)buf;
            if (d->sender != g_senderId) {
                EnterCriticalSection(&g_netCs);
                int nt = (g_dmgTail + 1) % 32;
                if (nt != g_dmgHead) { g_dmgQ[g_dmgTail] = *d; g_dmgTail = nt; }
                g_lastPeer = d->sender;
                LeaveCriticalSection(&g_netCs);
            }
        } else if (magic == CUT_MAGIC && n == (int)sizeof(CutMsg)) {
            CutMsg* c = (CutMsg*)buf;
            if (c->sender != g_senderId) {
                EnterCriticalSection(&g_netCs);
                g_inCut = *c;
                g_peerCutTick = GetTickCount();
                g_lastPeer = c->sender;
                InterlockedExchange(&g_haveCut, 1);
                LeaveCriticalSection(&g_netCs);
            }
        } else if (magic == POS_MAGIC && n == (int)sizeof(PosMsg)) {
            PosMsg* p = (PosMsg*)buf;
            if (p->sender != g_senderId) {
                EnterCriticalSection(&g_netCs);
                g_inPos = *p;
                g_lastPeer = p->sender;
                InterlockedExchange(&g_havePos, 1);
                LeaveCriticalSection(&g_netCs);
            }
        } else if (magic == STATE_MAGIC && n == (int)sizeof(StateMsg)) {
            StateMsg* s = (StateMsg*)buf;
            if (s->sender != g_senderId) {
                EnterCriticalSection(&g_netCs);
                g_inState = *s;
                g_lastPeer = s->sender;
                InterlockedExchange(&g_haveState, 1);
                LeaveCriticalSection(&g_netCs);
            }
        } else if (magic == OBJSET_MAGIC && n == (int)sizeof(ObjSetMsg)) {
            ObjSetMsg* o = (ObjSetMsg*)buf;
            if (o->sender != g_senderId) {
                EnterCriticalSection(&g_netCs);
                g_inObjSet = *o;
                g_lastPeer = o->sender;
                InterlockedExchange(&g_haveObjSet, 1);
                LeaveCriticalSection(&g_netCs);
            }
        } else if (magic == ROCKET_MAGIC && n == (int)sizeof(RocketOrientMsg)) {
            RocketOrientMsg* r = (RocketOrientMsg*)buf;
            if (r->sender != g_senderId) {
                EnterCriticalSection(&g_netCs);
                if (g_rocketQn < 8) { g_rocketQ[g_rocketQn] = *r; g_rocketQt[g_rocketQn] = GetTickCount(); g_rocketQn++; }
                g_lastPeer = r->sender;
                LeaveCriticalSection(&g_netCs);
            }
        } else if ((magic == AREASYNC_MAGIC || magic == AREAFILE_MAGIC) && n == (int)sizeof(AreaSyncMsg)) {
            AreaSyncMsg* a = (AreaSyncMsg*)buf;
            if (a->sender != g_senderId) {
                EnterCriticalSection(&g_netCs);
                g_inAreaSync = *a;
                g_lastPeer = a->sender;
                InterlockedExchange(&g_haveAreaSync, 1);
                LeaveCriticalSection(&g_netCs);
            }
        } else if (magic == FLOW_MAGIC && n == (int)sizeof(FlowMsg)) {
            FlowMsg* fm = (FlowMsg*)buf;
            if (fm->sender != g_senderId) {
                EnterCriticalSection(&g_netCs);
                int nt = (g_flowTail + 1) % 64;
                if (nt != g_flowHead) { g_flowQ[g_flowTail] = *fm; g_flowTail = nt; }
                g_lastPeer = fm->sender;
                LeaveCriticalSection(&g_netCs);
            }
        } else if (magic == CONT_MAGIC && n == (int)sizeof(ContMsg)) {
            ContMsg* cm = (ContMsg*)buf;
            if (cm->sender != g_senderId) {
                EnterCriticalSection(&g_netCs);
                int nt = (g_contTail + 1) % 16;
                if (nt != g_contHead) { g_contQ[g_contTail] = *cm; g_contTail = nt; }
                g_lastPeer = cm->sender;
                LeaveCriticalSection(&g_netCs);
            }
        } else if (magic == LETHAL_MAGIC && n == (int)sizeof(LethalMsg)) {
            LethalMsg* lm = (LethalMsg*)buf;
            if (lm->sender != g_senderId) {
                EnterCriticalSection(&g_netCs);
                int nt = (g_lethalTail + 1) % 32;
                if (nt != g_lethalHead) { g_lethalQ[g_lethalTail] = *lm; g_lethalTail = nt; }
                g_lastPeer = lm->sender;
                LeaveCriticalSection(&g_netCs);
            }
        } else if (magic == RESCUE_MAGIC && n == (int)sizeof(RescueMsg)) {
            RescueMsg* rm = (RescueMsg*)buf;
            if (rm->sender != g_senderId) {
                EnterCriticalSection(&g_netCs);
                int nt = (g_rescueTail + 1) % 8;
                if (nt != g_rescueHead) { g_rescueQ[g_rescueTail] = *rm; g_rescueTail = nt; }
                g_lastPeer = rm->sender;
                LeaveCriticalSection(&g_netCs);
            }
        }
}

static void initNet() {
    if (g_splitScreen) {
        // Single-process split-screen: no network/peer at all. Both players live in this process
        // (slot 0 = P1 from gamepad 0, slot 1 = P2 from gamepad 1 via hkReadPad).
        g_sock = INVALID_SOCKET;
        g_localPad = 0;
        g_lastPeer = 0;
        g_senderId = 1;
        g_testLoopback = 0;
        logf("net: SPLIT-SCREEN mode (Split=1) - network disabled, P2 fed from local gamepad 2");
        return;
    }
    WSADATA w;
    if (WSAStartup(0x0202, &w) != 0) { logf("net: WSAStartup failed"); return; }
    g_senderId = (uint32_t)(GetTickCount() ^ (GetCurrentProcessId() * 2654435761u) ^ 0x9E3779B9u);
    if (!g_senderId) g_senderId = 1;

    char exePath[MAX_PATH]; GetModuleFileNameA(NULL, exePath, MAX_PATH);
    char* slash = strrchr(exePath, '\\'); if (slash) *slash = 0;
    char iniPath[MAX_PATH]; snprintf(iniPath, sizeof(iniPath), "%s\\lp1coop.ini", exePath);

    g_port = GetPrivateProfileIntA("net", "Port", 47777, iniPath);
    g_testLoopback = GetPrivateProfileIntA("net", "TestLoopback", 0, iniPath);
    g_localPad = (DWORD)GetPrivateProfileIntA("net", "Pad", 0, iniPath);
    char role[32] = {0};
    GetPrivateProfileStringA("net", "Role", "", role, sizeof(role), iniPath);
    if (!_stricmp(role, "host") || !_stricmp(role, "p1") || !_stricmp(role, "server")) g_roleOverride = 1;
    else if (!_stricmp(role, "client") || !_stricmp(role, "p2") || !_stricmp(role, "follower")) g_roleOverride = 2;
    else g_roleOverride = 0;
    char peers[512] = {0};
    GetPrivateProfileStringA("net", "Peer", "", peers, sizeof(peers), iniPath);

    g_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (g_sock == INVALID_SOCKET) { logf("net: socket failed %d", WSAGetLastError()); return; }
    int one = 1;
    setsockopt(g_sock, SOL_SOCKET, SO_REUSEADDR, (char*)&one, sizeof(one));
    setsockopt(g_sock, SOL_SOCKET, SO_BROADCAST, (char*)&one, sizeof(one));
    BOOL bNewBehavior = FALSE; DWORD dwBytesReturned = 0;
    WSAIoctl(g_sock, SIO_UDP_CONNRESET, &bNewBehavior, sizeof(bNewBehavior), nullptr, 0, &dwBytesReturned, nullptr, nullptr);
    DWORD tmo = 50;
    setsockopt(g_sock, SOL_SOCKET, SO_RCVTIMEO, (char*)&tmo, sizeof(tmo));
    sockaddr_in a; memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET; a.sin_port = htons((u_short)g_port); a.sin_addr.s_addr = INADDR_ANY;
    int br = bind(g_sock, (sockaddr*)&a, sizeof(a));
    if (br != 0) logf("net: bind port %d failed err=%d", g_port, WSAGetLastError());

    g_npeers = 0;
    char* ctx = nullptr;
    for (char* tok = strtok_s(peers, ",; ", &ctx); tok && g_npeers < 8; tok = strtok_s(nullptr, ",; ", &ctx)) {
        sockaddr_in pa; memset(&pa, 0, sizeof(pa));
        pa.sin_family = AF_INET;
        unsigned short pport = (unsigned short)g_port;
        char host[64]; strncpy_s(host, tok, _TRUNCATE);
        char* colon = strchr(host, ':');
        if (colon) { *colon = 0; int v = atoi(colon + 1); if (v > 0 && v < 65536) pport = (unsigned short)v; }
        pa.sin_port = htons(pport);
        unsigned long ip = inet_addr(host);
        if (ip != INADDR_NONE) { pa.sin_addr.s_addr = ip; g_peers[g_npeers++] = pa; }
    }
    if (g_npeers == 0) {
        sockaddr_in pa; memset(&pa, 0, sizeof(pa));
        pa.sin_family = AF_INET; pa.sin_port = htons((u_short)g_port); pa.sin_addr.s_addr = INADDR_BROADCAST;
        g_peers[g_npeers++] = pa;
    }
    logf("net: sender=%08x port=%d loopback=%d pad=%u peers='%s' npeers=%d bind=%d ini=%s", g_senderId, g_port, g_testLoopback, g_localPad, peers, g_npeers, br, iniPath);
    initTcp();
    CreateThread(nullptr, 0, netThread, nullptr, 0, nullptr);
}

// ---------------- enemy / NPC sync (host = lower senderId) ----------------
static bool isHostRole() {
    if (g_splitScreen) return true; // single process owns both players (host authority)
    // Under Nucleus the instance folder decides the player number: Instance0 = Player 1 (host/authority),
    // Instance1 = Player 2 (follower / invulnerable extra gun). Never decide by random senderId when the
    // instance index is known (that swapped P1 and P2 between copies).
    if (g_instIndex == 0) return true;
    if (g_instIndex >= 1) return false;
    // LAN/Tailscale play (no Nucleus instance folder): lp1coop.ini [net] Role=host|client decides.
    if (g_roleOverride == 1) return true;
    if (g_roleOverride == 2) return false;
    uint32_t peer = g_lastPeer;
    if (!peer) return true;
    return g_senderId < peer;
}

// Find the sPlanetUnit singleton by scanning committed private memory for its vtable pointer.
// sPlanetUnit (sUnit) holds 32 unit lines: line L at mgr+0x20+L*0x18; flags at +0x28+..,
// head at +0x2C+.., units linked via unit+8; unit vtable at +0, state flags at +4 (low 3 bits 2 = live).
static bool looksLikeUnitMgr(uint32_t cand, uint32_t vt) {
    if (cand < 0x10000u) return false;
    uint32_t v4 = 0, v8 = 0;
    __try {
        if (*(uint32_t*)(uintptr_t)cand != vt) return false;
        v4 = *(uint32_t*)(uintptr_t)(cand + 4);
        v8 = *(uint32_t*)(uintptr_t)(cand + 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if (v4 != 0xffffffffu || v8 != 0xffffffffu) return false;
    // at least one unit line must hold a plausible live unit
    int good = 0;
    __try {
        for (int line = 0; line < 32 && good < 2; line++) {
            uint32_t head = *(uint32_t*)(uintptr_t)(cand + 0x2c + line * 0x18);
            if (head < 0x10000u) continue;
            uint32_t uvt = *(uint32_t*)(uintptr_t)head;
            uint32_t ufl = *(uint32_t*)(uintptr_t)(head + 4);
            if (uvt >= 0x400000u && uvt < 0x00f00000u && (ufl & 7) >= 1 && (ufl & 7) <= 4) good++;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return good >= 1;
}

static uint32_t findUnitMgrByVtable(uint32_t vt) {
    if (!vt) return 0;
    uintptr_t addr = 0x10000;
    DWORD t0 = GetTickCount();
    while (addr < 0x7ff00000u) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((LPCVOID)addr, &mbi, sizeof(mbi))) break;
        uintptr_t base = (uintptr_t)mbi.BaseAddress;
        uintptr_t end = base + mbi.RegionSize;
        if (end <= base) break;
        DWORD prot = mbi.Protect & 0xff;
        bool readable = (mbi.State == MEM_COMMIT) && !(mbi.Protect & PAGE_GUARD) &&
            (prot == PAGE_READONLY || prot == PAGE_READWRITE || prot == PAGE_WRITECOPY ||
             prot == PAGE_EXECUTE_READ || prot == PAGE_EXECUTE_READWRITE || prot == PAGE_EXECUTE_WRITECOPY);
        if (readable) {
            const size_t CHUNK = 0x100000; // 1 MB chunks
            for (uintptr_t cb = base; cb < end; cb += CHUNK) {
                size_t sz = (size_t)((end - cb < CHUNK) ? (end - cb) : CHUNK);
                __try {
                    const uint32_t* p = (const uint32_t*)cb;
                    size_t n = sz / 4;
                    for (size_t i = 0; i < n; i++) {
                        if (p[i] == vt) {
                            uint32_t cand = (uint32_t)(cb + i * 4);
                            if (looksLikeUnitMgr(cand, vt)) {
                                logf("unitMgr found: vtable=%08x obj=%08x (scan %lums)", vt, cand, (unsigned long)(GetTickCount() - t0));
                                return cand;
                            }
                        }
                    }
                } __except (EXCEPTION_EXECUTE_HANDLER) {}
            }
        }
        addr = end;
    }
    logf("unitMgr NOT found (vtable=%08x) scan %lums", vt, (unsigned long)(GetTickCount() - t0));
    return 0;
}

static int collectEnemyUnits(uint32_t* out, int max) {
    int n = 0;
    if (!g_unitMgr) return 0;
    uint8_t* mgr = (uint8_t*)(uintptr_t)g_unitMgr;
    // Only scan the sPlanetUnit lines that actually hold actors on DX9:
    //   line 7  = human players/NPCs, line 12 = Akrid (team 3), line 13 = VS vehicles + world props.
    // Other lines (2/11/18/21/29/30...) contain unrelated pools whose stale linked-list pointers produce
    // thousands of bogus "units" (e.g. vt=00bd9868) that used to pollute g_en and starve snapshots.
    static const int kLines[] = { 7, 12, 13 };
    __try {
        for (int li = 0; li < 3 && n < max; li++) {
            int line = kLines[li];
            uint32_t head = *(uint32_t*)(uintptr_t)(mgr + 0x2c + line * 0x18);
            uint32_t u = head;
            int guard = 0;
            while (u && n < max && guard++ < 128) {
                if (u < 0x10000u) break;
                uint32_t flags = *(uint32_t*)(uintptr_t)(u + 4);
                uint32_t next = *(uint32_t*)(uintptr_t)(u + 8);
                if ((flags & 7) == 2 && u != g_char0 && u != g_char1) {
                    uint32_t vt = *(uint32_t*)(uintptr_t)u;
                    uint8_t cat = *(uint8_t*)(uintptr_t)(u + 0xb85);
                    uint8_t team = *(uint8_t*)(uintptr_t)(u + 0xd86);
                    float lmax = *(float*)(uintptr_t)(u + 0x1214);
                    float life = *(float*)(uintptr_t)(u + 0x1218);
                    float px = *(float*)(uintptr_t)(u + 0x30);
                    float py = *(float*)(uintptr_t)(u + 0x34);
                    float pz = *(float*)(uintptr_t)(u + 0x38);
                    bool saneVt = (vt >= 0x400000u && vt < 0x00f00000u);
                    bool saneF = (lmax == lmax) && (life == life) && (px == px) && (py == py) && (pz == pz);
                    // uHuman / uVs / uAkrid (cat 1..3) plus destructible world props (cat 6, team 5)
                    bool prop = (cat == 6 && team == 5);
                    if (saneVt && saneF &&
                        ((cat >= 1 && cat <= 3 && team <= 3) || prop) &&
                        lmax > 0.01f && lmax < 1.0e6f &&
                        life > -1.0e5f && life < 1.0e6f &&
                        px > -1.0e6f && px < 1.0e6f && py > -1.0e6f && py < 1.0e6f && pz > -1.0e6f && pz < 1.0e6f) {
                        out[n++] = u;
                    }
                }
                if (next == u || next == head) break;
                u = next;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return n;
}

static EnemyRec* findEnemyByUnit(uint32_t u) {
    if (!u) return nullptr;
    for (int i = 0; i < g_enN; i++) if (g_en[i].unit == u) return &g_en[i];
    return nullptr;
}
static EnemyRec* findEnemyByKey(uint32_t typeId, uint16_t seq) {
    for (int i = 0; i < g_enN; i++)
        if (g_en[i].typeId == typeId && g_en[i].seq == seq) return &g_en[i];
    return nullptr;
}
static EnemyRec* findEnemyByNetId(uint32_t netId, uint32_t typeId) {
    if (!netId) return nullptr;
    for (int i = 0; i < g_enN; i++)
        if (g_en[i].netId == netId && g_en[i].typeId == typeId) return &g_en[i];
    return nullptr;
}
static int nextSeqForType(uint32_t typeId) {
    int m = -1;
    for (int i = 0; i < g_enN; i++) if (g_en[i].typeId == typeId && (int)g_en[i].seq > m) m = g_en[i].seq;
    return m + 1;
}
static bool markEnemyDeadByUnit(uint32_t u) {
    EnemyRec* e = findEnemyByUnit(u);
    if (e && (e->state & 1)) { e->state = (e->state & ~1) | 2; e->deadSend = 0; return true; }
    return false;
}
static void resetEnemyTable() {
    g_enN = 0; memset(g_en, 0, sizeof(g_en));
    EnterCriticalSection(&g_netCs);
    g_dmgHead = g_dmgTail = 0;
    g_lethalHead = g_lethalTail = 0;
    InterlockedExchange(&g_haveSnap, 0);
    LeaveCriticalSection(&g_netCs);
    logf("enemy table reset");
}
struct PendUnit { uint32_t unit; uint32_t typeId; uint32_t seenTick; uint8_t hits; };
static PendUnit g_pend[256];
static int g_pendN = 0;
static uint32_t g_pendTick = 0;
static void updateEnemyTable() {
    uint32_t live[256];
    int n = collectEnemyUnits(live, 256);
    g_pendTick++;
    for (int i = 0; i < g_enN; i++) g_en[i].state &= ~0x10;
    for (int k = 0; k < n; k++) {
        uint32_t u = live[k];
        EnemyRec* e = findEnemyByUnit(u);
        if (!e) {
            if (g_enN >= MAX_ENEMIES) continue;
            uint32_t type = 0;
            __try { type = *(uint32_t*)(uintptr_t)(u + 0); } __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
            // Require two consecutive ticks of sane cat/team/life before adding: non-unit objects on the
            // sPlanetUnit lines can transiently look like cat=6/team=5 and must never be "killed".
            int pi = -1;
            for (int q = 0; q < g_pendN; q++) if (g_pend[q].unit == u) { pi = q; break; }
            if (pi < 0) {
                if (g_pendN >= 256) continue;
                pi = g_pendN++;
                g_pend[pi].unit = u; g_pend[pi].typeId = type; g_pend[pi].hits = 1; g_pend[pi].seenTick = g_pendTick;
                continue;
            }
            if (g_pend[pi].typeId != type) { g_pend[pi].hits = 0; g_pend[pi].seenTick = g_pendTick; continue; }
            g_pend[pi].seenTick = g_pendTick;
            if (g_pend[pi].hits < 2) { g_pend[pi].hits++; continue; }
            g_pend[pi].hits = 0; // confirmed, remove from pending
            e = &g_en[g_enN++];
            e->unit = u; e->typeId = type; e->seq = (uint16_t)nextSeqForType(type);
            e->state = 1; e->deadSend = 0;
            // Only the host mints netIds. Client-local entries stay unbound (netId==0) until a host
            // snapshot binds them; minting local ids on the client made them collide with host ids
            // (e.g. a dead local entry squatting on the live monster's host netId) so the real local
            // monster could never match and got despawned by reconciliation.
            e->netId = isHostRole() ? ++g_nextNetId : 0; e->gen = 1; e->lastSeen = (uint32_t)g_frame;
            e->lastLive = 0; e->createdFrame = (uint32_t)g_frame;
            memset(e->lastPos, 0, sizeof(e->lastPos));
            if (g_enemyLogs < 14) { g_enemyLogs++; logf("enemy add: vt=%08x seq=%u unit=%08x (n=%d)", type, e->seq, u, g_enN); }
        }
        e->state |= 0x10;
        __try {
            const float* p = (const float*)(uintptr_t)(u + 0x30);
            if (p[0] > -1.0e6f && p[0] < 1.0e6f && p[1] > -1.0e6f && p[1] < 1.0e6f && p[2] > -1.0e6f && p[2] < 1.0e6f) {
                e->lastPos[0] = p[0]; e->lastPos[1] = p[1]; e->lastPos[2] = p[2];
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    for (int i = 0; i < g_enN; i++) {
        EnemyRec* e = &g_en[i];
        if (e->unit && !(e->state & 0x10)) {
            if (e->state & 1) {
                e->state = (e->state & ~1) | 2; e->deadSend = 0; e->unit = 0;
                if (g_enemyLogs < 40) { g_enemyLogs++; logf("enemy vanished -> dead: type=%08x seq=%u", e->typeId, e->seq); }
            } else if (e->state & 2) {
                e->unit = 0;
            }
        }
    }
    int wn = 0;
    for (int q = 0; q < g_pendN; q++) {
        if (g_pend[q].seenTick == g_pendTick || g_pend[q].hits) g_pend[wn++] = g_pend[q];
    }
    g_pendN = wn;
}

typedef int (__fastcall *fn_damageCore)(void* self, void* edx, int a1, int a2, int a3, int a4);
static fn_damageCore orig_damageCore = nullptr;
static int g_killDbg = 0;

// Kill a real enemy through the engine's own fatal damage path (bypasses our hkDamageCore clamp, just
// like replayLethal does for host LethalMsg). Synthetic hit-info/node: base damage 100000, flags 0x23,
// hit type 4, hit position = unit pos, attacker 0. addLife() alone does NOT run the death FSM for Akrid,
// so the old killEnemyLocal left stale/extra team3 units alive forever (life 0/1 zombie).
static bool synthLethalLocal(uint32_t u) {
    if (!u || !orig_damageCore) return false;
    static uint32_t lastU[8] = { 0 };
    static DWORD lastT[8] = { 0 };
    DWORD now = GetTickCount();
    int slot = -1;
    for (int i = 0; i < 8; i++) {
        if (lastU[i] == u) { slot = i; break; }
        if (!lastU[i]) { slot = i; break; }
    }
    if (slot < 0) slot = (int)(now & 7);
    if (lastU[slot] == u && (now - lastT[slot]) < 500) return false; // 500ms retry cooldown per unit
    lastU[slot] = u; lastT[slot] = now;
    uint8_t info[0xa0]; memset(info, 0, sizeof(info));
    uint8_t node[0x60]; memset(node, 0, sizeof(node));
    float pos[3] = { 0, 0, 0 };
    __try {
        memcpy(pos, (void*)(uintptr_t)(u + 0x30), 12);
        *(int32_t*)(node + 0x30) = 100000; // f30 base damage
        *(int32_t*)(node + 0x48) = 0x23;   // f48 flags (matches host lethal logs)
        *(int32_t*)(node + 0x4c) = 0;
        *(int32_t*)(node + 0x50) = 4;      // f50 hit type
        *(uint32_t*)(info + 0x90) = (uint32_t)(uintptr_t)node;
        *(int32_t*)(info + 0x94) = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    __try {
        orig_damageCore((void*)(uintptr_t)u, nullptr, (int)(uintptr_t)pos, (int)(uintptr_t)info, 0, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if (g_killDbg < 20) {
        g_killDbg++;
        uint32_t fl = 0, vt = 0, d90 = 0; float lf = -1;
        __try { fl = *(uint32_t*)(uintptr_t)(u + 4); vt = *(uint32_t*)(uintptr_t)u; d90 = *(uint32_t*)(uintptr_t)(u + 0xd90); lf = *(float*)(uintptr_t)(u + 0x1218); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        logf("killEnemyLocal lethal: u=%08x vt=%08x flags=%08x life=%.1f d90=%08x", u, vt, fl, lf, d90);
    }
    return true;
}

static void killEnemyLocal(uint32_t u) {
    if (!u) return;
    // Already dead / recycled slot: nothing to kill (do not touch base/corpse objects).
    __try { if ((*(uint32_t*)(uintptr_t)(u + 4) & 7) != 2) return; } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    uint8_t cat = 0, team = 0;
    __try {
        cat = *(uint8_t*)(uintptr_t)(u + 0xb85);
        team = *(uint8_t*)(uintptr_t)(u + 0xd86);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (cat == 6 && team == 5) {
        // Destructible world props: engine breaks them only when the dead bits are set.
        __try {
            *(float*)(uintptr_t)(u + 0x1218) = 0.0f;
            *(uint32_t*)(uintptr_t)(u + 0xd90) |= 4u;
            *(uint32_t*)(uintptr_t)(u + 0x114c) |= 0x2000u;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        return;
    }
    if (cat == 1 && team == 3) {
        // Real Akrid: must go through damageCore so the death FSM/cleanup runs.
        if (synthLethalLocal(u)) return;
    }
    // Fallback (other units / damageCore unavailable / cooldown): old addLife path.
    __try {
        typedef int (__thiscall *fn_addLife2)(void*, float);
        fn_addLife2 addLife = (fn_addLife2)A(GA.addLife);
        addLife((void*)(uintptr_t)u, -1000000.0f);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    __try {
        if (*(float*)(uintptr_t)(u + 0x1218) > 0.0f) {
            *(float*)(uintptr_t)(u + 0x1218) = 0.0f;
            *(uint32_t*)(uintptr_t)(u + 0xd90) |= 4u;
            *(uint32_t*)(uintptr_t)(u + 0x114c) |= 0x1000u;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// True while the local unit is still alive in the engine (live flag set and dead bit clear).
static bool unitIsLiveNow(uint32_t u) {
    if (!u) return false;
    __try {
        uint32_t fl = *(uint32_t*)(uintptr_t)(u + 4);
        uint32_t d90 = *(uint32_t*)(uintptr_t)(u + 0xd90);
        if ((fl & 7) != 2) return false;
        if (d90 & 4u) return false;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Client-only sweep: host is the single source of truth for which enemies are alive. The client's own
// local game logic can keep/spawn team3 units the host never has (or revive ones the host killed), and the
// per-snapshot kill path only fires when the host still has a dead entry to send (it stops after 600
// snapshots, and a failed/cooldown kill used to be marked dead anyway). This sweeps the real unit manager
// on the client and re-kills any live enemy that is not bound to a host identity reported alive recently,
// retrying until the engine really marks it dead.
static void clientEnemySweep() {
    if (isHostRole() || !g_unitMgr || !g_activated) return;
    uint32_t live[256];
    int n = collectEnemyUnits(live, 256);
    uint32_t now = (uint32_t)g_frame;
    static int sweepKillLogs = 0, sweepSumLogs = 0;
    int killed = 0;
    for (int k = 0; k < n; k++) {
        uint32_t u = live[k];
        if (u == g_char0 || u == g_char1) continue;
        EnemyRec* e = findEnemyByUnit(u);
        if (!e) continue; // freshly seen: updateEnemyTable adds it after 2 confirmation ticks
        bool boundLive = (e->netId != 0) && e->lastLive != 0 && (now - e->lastLive) <= 180u;
        if (boundLive) continue; // host reports this identity alive
        // Grace: unbound local spawns get 5 s to be matched/bound by a host snapshot; a bound identity
        // whose host stopped reporting it alive gets a short grace too.
        uint32_t ref = (e->netId != 0 && e->lastLive != 0) ? e->lastLive : e->createdFrame;
        uint32_t grace = (e->netId != 0 && e->lastLive != 0) ? 180u : 300u;
        if ((now - ref) <= grace) continue;
        float px = 0, py = 0, pz = 0;
        __try { px = *(float*)(uintptr_t)(u + 0x30); py = *(float*)(uintptr_t)(u + 0x34); pz = *(float*)(uintptr_t)(u + 0x38); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        killEnemyLocal(u);
        if (!unitIsLiveNow(u)) {
            if (e->state & 1) { e->state = (uint16_t)((e->state & ~1) | 2); e->deadSend = 0; }
            killed++;
            if (sweepKillLogs < 30) { sweepKillLogs++; logf("client sweep: killed client-only enemy type=%08x seq=%u netId=%u unit=%08x pos=(%.0f,%.0f,%.0f)", e->typeId, e->seq, e->netId, u, px, py, pz); }
        }
    }
    if (killed > 0 && sweepSumLogs < 12) { sweepSumLogs++; logf("client sweep: removed %d client-only enemies this pass", killed); }
}

static void sendEnemySnapshot() {
    if (g_sock == INVALID_SOCKET || g_npeers <= 0) return;
    static EnemySnap s;
    static int cursor = 0;
    memset(&s, 0, 16);
    s.magic = ENEMY_MAGIC; s.sender = g_senderId; s.seq = ++g_snapSeq;
    int cnt = 0;
    int total = g_enN;
    if (total > 0) {
        if (cursor >= total) cursor = 0;
        // Round-robin the 64-entry window so stages with >64 live units do not starve later entries.
        for (int n = 0; n < total && cnt < MAX_SYNC_ENTRIES; n++) {
            int i = (cursor + n) % total;
            EnemyRec* e = &g_en[i];
            bool alive = (e->state & 1) && e->unit;
            if (!alive) {
                if (e->deadSend >= 600) continue;
                e->deadSend++;
            }
            EnemyEntry* en = &s.e[cnt++];
            en->typeId = e->typeId; en->seq = e->seq;
            en->netId = e->netId; en->gen = e->gen;
            en->flags = alive ? 1 : 2;
            en->life = 0.0f;
            if (!alive) {
                en->pos[0] = e->lastPos[0]; en->pos[1] = e->lastPos[1]; en->pos[2] = e->lastPos[2];
                en->quat[0] = en->quat[1] = en->quat[2] = 0.0f; en->quat[3] = 1.0f;
            }
            if (alive) {
                uint32_t u = e->unit;
                __try {
                    en->life = *(float*)(uintptr_t)(u + 0x1218);
                    const float* p = (const float*)(uintptr_t)(u + 0x30);
                    en->pos[0] = p[0]; en->pos[1] = p[1]; en->pos[2] = p[2];
                    const float* q = (const float*)(uintptr_t)(u + 0x40);
                    en->quat[0] = q[0]; en->quat[1] = q[1]; en->quat[2] = q[2]; en->quat[3] = q[3];
                } __except (EXCEPTION_EXECUTE_HANDLER) { en->flags = 2; }
            }
        }
        cursor = (cursor + MAX_SYNC_ENTRIES) % total;
    }
    s.count = (uint16_t)cnt;
    if (cnt <= 0) return;
    int len = 16 + cnt * (int)sizeof(EnemyEntry);
    for (int i = 0; i < g_npeers; i++)
        sendto(g_sock, (char*)&s, len, 0, (sockaddr*)&g_peers[i], sizeof(sockaddr_in));
}

static void sendDmgMsg(uint32_t typeId, uint16_t seq, int dmg) {
    if (g_sock == INVALID_SOCKET || g_npeers <= 0 || dmg <= 0) return;
    DmgMsg d;
    d.magic = DMG_MAGIC; d.sender = g_senderId; d.typeId = typeId; d.seq = seq; d.reserved = 0; d.dmg = dmg;
    sendReliableToPeer(&d, (int)sizeof(d));
    if (g_dmgSendLogs < 15) { g_dmgSendLogs++; logf("client sent enemy dmg: type=%08x seq=%u dmg=%d", typeId, seq, dmg); }
}

typedef int (__thiscall *fn_addLife)(void* self, float delta);
static int g_lethalSent = 0, g_lethalApplied = 0, g_lethalSkips = 0;

// Host side: called right after orig_damageCore killed a tracked enemy/prop on the host. Captures the
// engine-independent inputs of that call so the client can replay its own native damage path.
static void sendLethalMsg(uint32_t victim, int a1, int a2, int a3, int a4) {
    EnemyRec* e = findEnemyByUnit(victim);
    if (!e) return;
    if (g_sock == INVALID_SOCKET && g_tcp == INVALID_SOCKET) return;
    if (g_npeers <= 0 && g_tcp == INVALID_SOCKET) return;
    LethalMsg m;
    memset(&m, 0, sizeof(m));
    m.magic = LETHAL_MAGIC; m.sender = g_senderId; m.typeId = e->typeId; m.netId = e->netId; m.seq = e->seq;
    __try {
        if (a1) memcpy(m.pos, (const void*)(uintptr_t)a1, 12);
        if (a2) {
            uint32_t node = *(uint32_t*)(uintptr_t)(a2 + 0x90);
            m.hit94 = *(int32_t*)(uintptr_t)(a2 + 0x94);
            if (node) {
                m.f30 = *(int32_t*)(uintptr_t)(node + 0x30);
                m.w42 = *(int16_t*)(uintptr_t)(node + 0x42);
                m.f48 = *(int32_t*)(uintptr_t)(node + 0x48);
                m.f4c = *(int32_t*)(uintptr_t)(node + 0x4c);
                m.f50 = *(int32_t*)(uintptr_t)(node + 0x50);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    m.a4 = a4;
    uint32_t att = (uint32_t)a3;
    m.attKind = (att && att == g_char0) ? 1 : ((att && att == g_char1) ? 2 : ((att && resolveAttackerOwner(att) == g_char0) ? 1 : ((att && resolveAttackerOwner(att) == g_char1) ? 2 : 0)));
    sendReliableToPeer(&m, (int)sizeof(m));
    if (g_lethalSent < 30) { g_lethalSent++; logf("host sent lethal: type=%08x seq=%u netId=%u a4=%d f30=%d w42=%d f48=%08x f4c=%08x f50=%#x hit94=%d att=%d pos=(%.0f,%.0f,%.0f)", m.typeId, m.seq, m.netId, m.a4, m.f30, m.w42, (uint32_t)m.f48, (uint32_t)m.f4c, (uint32_t)m.f50, m.hit94, m.attKind, m.pos[0], m.pos[1], m.pos[2]); }
}

// Client side: replay the host's lethal hit through the local copy's own damageCore so the native death /
// break FSM runs (e.g. husk cat3 -> destroyed state + debris unit). The local copy is first put back into a
// full-life live state because the client damage hook clamps enemy life to >=1 and never lets it reach 0.
static void replayLethal(const LethalMsg& m) {
    EnemyRec* e = findEnemyByNetId(m.netId, m.typeId);
    if (!e) {
        // Only fall back to seq for an UNBOUND local entry: a bound entry with another netId is a
        // different identity and killing it on a seq collision leaves the real target alive.
        EnemyRec* k = findEnemyByKey(m.typeId, (uint16_t)m.seq);
        if (k && k->netId == 0) e = k;
    }
    if (!e || !e->unit) { if (g_lethalSkips < 20) { g_lethalSkips++; logf("client lethal: no local unit for type=%08x seq=%u netId=%u", m.typeId, m.seq, m.netId); } return; }
    uint32_t u = e->unit;
    __try {
        if ((*(uint32_t*)(uintptr_t)(u + 4) & 7) != 2) { if (g_lethalSkips < 20) { g_lethalSkips++; logf("client lethal: unit %08x not live (flags=%08x) type=%08x", u, *(uint32_t*)(uintptr_t)(u + 4), m.typeId); } return; }
        uint8_t cat = *(uint8_t*)(uintptr_t)(u + 0xb85);
        uint8_t team = *(uint8_t*)(uintptr_t)(u + 0xd86);
        if (team != 3 && team != 5) return;
        if (m.f30 == 0) { if (g_lethalSkips < 20) { g_lethalSkips++; logf("client lethal: zero damage for type=%08x seq=%u (cat=%u team=%u)", m.typeId, m.seq, cat, team); } return; }
        // Replay with the local copy's current state untouched (husks live with life 0 just like on the
        // host; forcing life/flags here changes the damageCore branch and prevents the native break).
        float lmax = *(float*)(uintptr_t)(u + 0x1214);
        float before = *(float*)(uintptr_t)(u + 0x1218);
        uint32_t vtBefore = *(uint32_t*)(uintptr_t)u, flBefore = *(uint32_t*)(uintptr_t)(u + 4);
        uint8_t info[0xa0]; memset(info, 0, sizeof(info));
        uint8_t node[0x60]; memset(node, 0, sizeof(node));
        *(int32_t*)(node + 0x30) = m.f30;
        *(int16_t*)(node + 0x42) = (int16_t)m.w42;
        *(int32_t*)(node + 0x48) = m.f48;
        *(int32_t*)(node + 0x4c) = m.f4c;
        *(int32_t*)(node + 0x50) = m.f50;
        *(uint32_t*)(info + 0x90) = (uint32_t)(uintptr_t)node;
        *(int32_t*)(info + 0x94) = m.hit94;
        float pos[3] = { m.pos[0], m.pos[1], m.pos[2] };
        uint32_t att = m.attKind == 1 ? g_char0 : (m.attKind == 2 ? g_char1 : 0);
        int r = orig_damageCore((void*)(uintptr_t)u, nullptr, (int)(uintptr_t)pos, (int)(uintptr_t)info, (int)att, m.a4);
        float after = *(float*)(uintptr_t)(u + 0x1218);
        uint32_t d90 = *(uint32_t*)(uintptr_t)(u + 0xd90);
        uint32_t vtAfter = *(uint32_t*)(uintptr_t)u, flAfter = *(uint32_t*)(uintptr_t)(u + 4);
        logf("client lethal replay: type=%08x seq=%u cat=%u team=%u r=%d life %.1f->%.1f lmax=%.0f vt %08x->%08x flags %08x->%08x d90=%08x", m.typeId, m.seq, cat, team, r, before, after, lmax, vtBefore, vtAfter, flBefore, flAfter, d90);
        bool destroyed = (flAfter & 7) != 2 || vtAfter != vtBefore || (cat != 3 && (after <= 0.0f || (d90 & 4)));
        if (destroyed) {
            e->state = (uint16_t)((e->state & ~1) | 2); e->deadSend = 0;
            g_lethalApplied++;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("client lethal replay exception %08x type=%08x seq=%u", GetExceptionCode(), m.typeId, m.seq); }
}

static void applyEnemySnapshot(const EnemySnap& s) {
    int applied = 0, killed = 0;
    for (int i = 0; i < s.count; i++) {
        const EnemyEntry* en = &s.e[i];
        const bool dead = (en->flags & 2) != 0;
        const float px = en->pos[0], py = en->pos[1], pz = en->pos[2];
        // 1) Stable identity first: host-minted netId (+ type check). Never depends on spawn order/seq.
        EnemyRec* e = findEnemyByNetId(en->netId, en->typeId);
        int matchHow = e ? 2 : 0;
        if (e && !dead && (!(e->state & 1) || !e->unit)) {
            // Host still reports this identity alive, but the local copy bound to it is gone (the client
            // engine despawned/destroyed it). Re-bind the host identity to the nearest freshly spawned
            // unbound local copy of the same type so the monster does not stay invisible on the client.
            float best = 1.0e12f; EnemyRec* nb = nullptr;
            for (int k = 0; k < g_enN; k++) {
                EnemyRec* c = &g_en[k];
                if (!(c->state & 1) || !c->unit || c->netId != 0 || c->typeId != en->typeId) continue;
                float dx = c->lastPos[0] - px, dy = c->lastPos[1] - py, dz = c->lastPos[2] - pz;
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 < best) { best = d2; nb = c; }
            }
            if (nb && best <= 8000.0f * 8000.0f) {
                if (g_enemyLogs < 120) { g_enemyLogs++; logf("client re-bound live type=%08x hostNetId=%u seq=%u to new local unit %08x (dist=%.0f, old=%08x)", en->typeId, en->netId, en->seq, nb->unit, (double)(best > 0 ? best : 0), e->unit); }
                e->netId = 0; e->gen = 0;
                e = nb; matchHow = 3;
            }
        }
        bool isTeam3Type = (en->typeId == 0xb363d0 || en->typeId == 0xb50560 || en->typeId == 0xb52530 || en->typeId == 0xb476b8);
        if (!e && dead && !isTeam3Type) {
            // Dead host entry with no local bound identity: only trust an unbound live local copy with
            // the same type+seq at a close position (spawn order of static units matches in both processes).
            for (int k = 0; k < g_enN; k++) {
                EnemyRec* c = &g_en[k];
                if (!(c->state & 1) || !c->unit || c->netId != 0 || c->typeId != en->typeId) continue;
                if (c->seq != en->seq) continue;
                float dx = c->lastPos[0] - px, dy = c->lastPos[1] - py, dz = c->lastPos[2] - pz;
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 <= 3000.0f * 3000.0f) { e = c; matchHow = 1; break; }
            }
        }
        if (!e && !dead) {
            // 2) First snapshot for a client-spawned local unit (not yet bound to a host identity):
            //    seq match trusted only when positions are close and the entry is still unbound.
            float best = 1.0e12f; EnemyRec* bestE = nullptr;
            for (int k = 0; k < g_enN; k++) {
                EnemyRec* c = &g_en[k];
                if (!(c->state & 1) || !c->unit || c->netId != 0 || c->typeId != en->typeId) continue;
                if (c->seq != en->seq) continue;
                float dx = c->lastPos[0] - px, dy = c->lastPos[1] - py, dz = c->lastPos[2] - pz;
                float d2 = dx * dx + dy * dy + dz * dz;
                if (d2 <= 3000.0f * 3000.0f) { best = d2; bestE = c; break; }
            }
            if (bestE) { e = bestE; matchHow = 1; }
            else {
                // 3) Spawn order can diverge between host and client, so seq numbers for the same type may
                //    swap (or the client re-spawns the wave after a despawn). Match the nearest live
                //    same-type unbound unit to the host position and adopt the host's seq/netId.
                for (int k = 0; k < g_enN; k++) {
                    EnemyRec* c = &g_en[k];
                    if (!(c->state & 1) || !c->unit || c->netId != 0 || c->typeId != en->typeId) continue;
                    float dx = c->lastPos[0] - px, dy = c->lastPos[1] - py, dz = c->lastPos[2] - pz;
                    float d2 = dx * dx + dy * dy + dz * dz;
                    if (d2 < best) { best = d2; bestE = c; }
                }
                if (bestE && best <= 3000.0f * 3000.0f) { e = bestE; matchHow = 3; }
            }
        }
        bool isTeam3 = false;
        if (e && e->unit) {
            __try { isTeam3 = (*(uint8_t*)(uintptr_t)(e->unit + 0xd86) == 3); } __except (EXCEPTION_EXECUTE_HANDLER) { isTeam3 = false; }
        }
        if (en->typeId == 0xb363d0 || en->typeId == 0xb50560 || en->typeId == 0xb52530 || en->typeId == 0xb476b8) isTeam3 = true;
        if (!e) {
            if (!dead && g_enemyLogs < 100) { g_enemyLogs++; logf("client host-only alive unit (not spawned locally): type=%08x hostSeq=%u netId=%u pos=(%.0f,%.0f,%.0f)", en->typeId, en->seq, en->netId, px, py, pz); }
            continue;
        }
        // Bind the host identity once (netId + gen + authoritative host seq) and mark the entry seen.
        uint16_t localSeqWas = e->seq;
        if (en->netId && e->netId != en->netId) {
            e->netId = en->netId; e->gen = en->gen;
            if (g_enemyLogs < 120) { g_enemyLogs++; logf("client bound netId=%u gen=%u how=%d: type=%08x hostSeq=%u localSeq=%u", en->netId, en->gen, matchHow, en->typeId, en->seq, localSeqWas); }
        }
        if (e->seq != en->seq) e->seq = en->seq; // host seq is what DmgMsg lookups on the host use
        e->lastSeen = (uint32_t)g_frame;
        if (en->flags & 2) {
            if (isTeam3 && en->netId == 0) continue; // never kill client-local wave Akrid from an unbound dead host entry
            if ((e->state & 1) && e->unit) {
                // Align the local unit with the host's last position/orientation BEFORE the native kill so
                // destruction debris/chunks spawn at the same world spot on both screens (instead of each
                // process spawning its own debris where its local copy happened to be).
                __try {
                    float* p = (float*)(uintptr_t)(e->unit + 0x30);
                    p[0] = en->pos[0]; p[1] = en->pos[1]; p[2] = en->pos[2];
                    memcpy((void*)(uintptr_t)(e->unit + 0x40), en->quat, 16);
                    e->lastPos[0] = en->pos[0]; e->lastPos[1] = en->pos[1]; e->lastPos[2] = en->pos[2];
                } __except (EXCEPTION_EXECUTE_HANDLER) {}
                killEnemyLocal(e->unit); killed++;
            }
            // Only mark the entry dead when the local unit is really dead; if the kill was skipped
            // (cooldown / hook unavailable) keep it alive so the next snapshot or the client sweep retries.
            if (!e->unit || !unitIsLiveNow(e->unit)) {
                if (!(e->state & 2)) {
                    e->state = (e->state & ~1) | 2; e->deadSend = 0;
                    if (g_enemyLogs < 50) { g_enemyLogs++; logf("client enemy killed by host: type=%08x seq=%u", en->typeId, en->seq); }
                }
            }
        } else if (en->flags & 1) {
            if ((e->state & 2) || !e->unit) continue;
            uint32_t u = e->unit;
            e->lastLive = (uint32_t)g_frame;
            // Only mirror life when the host reports a real value: some units (husks cat3/team3) live with
            // life==0 and must keep 0 locally so damageCore replays behave the same as on the host.
            float life = en->life;
            bool haveLife = life > 0.0f && life <= 1.0e7f;
            __try {
                if (haveLife) *(float*)(uintptr_t)(u + 0x1218) = life;
                *(uint32_t*)(uintptr_t)(u + 0xd90) &= ~4u;
                *(uint32_t*)(uintptr_t)(u + 0x114c) &= ~0x1000u;
                float* p = (float*)(uintptr_t)(u + 0x30);
                p[0] = en->pos[0]; p[1] = en->pos[1]; p[2] = en->pos[2];
                float* q = (float*)(uintptr_t)(u + 0x40);
                q[0] = en->quat[0]; q[1] = en->quat[1]; q[2] = en->quat[2]; q[3] = en->quat[3];
                e->lastPos[0] = en->pos[0]; e->lastPos[1] = en->pos[1]; e->lastPos[2] = en->pos[2];
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
            applied++;
        }
    }
    if (applied > 0 && g_snapApplyCount < 4) { g_snapApplyCount++; logf("client applied host snapshot: count=%d applied=%d killed=%d", (int)s.count, applied, killed); }
    // Reconciliation: any live client enemy the host has not listed for ~4 s (240 frames) is an extra
    // (local duplication / leftover from a stale sync) -> remove it with the native death path.
    static int reconLogs = 0;
    int stale = 0;
    uint32_t nowF = (uint32_t)g_frame;
    for (int k = 0; k < g_enN; k++) {
        EnemyRec* c = &g_en[k];
        if (!(c->state & 1) || !c->unit) continue;
        // Staleness is based on the last time the HOST reported this identity alive (not merely matched):
        // host dead entries keep refreshing lastSeen, which used to hide live client zombies forever.
        if (c->lastLive != 0 && (nowF - c->lastLive) <= 240u) continue;
        uint32_t u = c->unit;
        bool cTeam3 = (c->typeId == 0xb363d0 || c->typeId == 0xb50560 || c->typeId == 0xb52530 || c->typeId == 0xb476b8);
        if (!cTeam3) { __try { cTeam3 = (*(uint8_t*)(uintptr_t)(u + 0xd86) == 3); } __except (EXCEPTION_EXECUTE_HANDLER) { cTeam3 = false; } }
        if (c->lastLive == 0 && (nowF - c->createdFrame) <= 600u) continue; // never matched yet: 10 s grace
        if (cTeam3 && c->lastLive != 0 && (nowF - c->lastLive) <= 600u) continue;
        killEnemyLocal(u);
        if (!unitIsLiveNow(u)) {
            c->state = (uint16_t)((c->state & ~1) | 2); c->deadSend = 0; c->unit = 0;
            stale++;
            if (reconLogs < 30) { reconLogs++; logf("reconcile: client despawned stale enemy type=%08x seq=%u netId=%u age=%d", c->typeId, c->seq, c->netId, c->lastLive ? (int)(nowF - c->lastLive) : (int)(nowF - c->createdFrame)); }
        }
    }
    if (stale && g_enemyLogs < 110) { g_enemyLogs++; logf("reconcile: removed %d stale client enemies (live left ~%d)", stale, g_enN); }
}

static void processEnemyNet() {
    bool host = isHostRole();
    if (host) {
        for (;;) {
            DmgMsg d; bool have = false;
            EnterCriticalSection(&g_netCs);
            if (g_dmgHead != g_dmgTail) { d = g_dmgQ[g_dmgHead]; g_dmgHead = (g_dmgHead + 1) % 32; have = true; }
            LeaveCriticalSection(&g_netCs);
            if (!have) break;
            EnemyRec* e = findEnemyByKey(d.typeId, d.seq);
            if (!e) continue;
            if (!(e->state & 1) || !e->unit) {
                // Host already marked this enemy dead but the client still has a clamped zombie:
                // re-arm the dead snapshot so the client gets the kill notification again.
                if (e->state & 2) e->deadSend = 0;
                continue;
            }
            uint8_t eteam = 0;
            __try { eteam = *(uint8_t*)(uintptr_t)(e->unit + 0xd86); } __except (EXCEPTION_EXECUTE_HANDLER) { eteam = 0; }
            if (eteam != 3 && eteam != 5) continue; // enemies (team 3) and destructible props (team 5) take forwarded client damage
            int dmg = d.dmg; if (dmg <= 0) continue; if (dmg > 100000) dmg = 100000;
            float before = *(float*)(uintptr_t)(e->unit + 0x1218);
            fn_addLife addLife = (fn_addLife)A(GA.addLife);
            int res = addLife((void*)(uintptr_t)e->unit, -(float)dmg);
            float after = *(float*)(uintptr_t)(e->unit + 0x1218);
            if (g_enemyDmgLogs < 20) { g_enemyDmgLogs++; logf("host applied peer dmg: type=%08x seq=%u dmg=%d life %.1f->%.1f res=%d", d.typeId, d.seq, dmg, before, after, res); }
            if (res == 0 || after <= 0.0f) {
                *(uint32_t*)(uintptr_t)(e->unit + 0xd90) |= 4u;
                *(uint32_t*)(uintptr_t)(e->unit + 0x114c) |= 0x1000u;
                markEnemyDeadByUnit(e->unit);
            }
        }
        for (int i = 0; i < g_enN; i++) {
            EnemyRec* e = &g_en[i];
            if ((e->state & 1) && e->unit) {
                // Do NOT treat life<=0 as death for team3/cat3 husks: they live with life==0 and are
                // destroyed by the damageCore hit itself (detected in hkDamageCore / vanished-from-list).
                uint8_t cat = 0, team = 0; float l = 0.0f;
                __try {
                    cat = *(uint8_t*)(uintptr_t)(e->unit + 0xb85);
                    team = *(uint8_t*)(uintptr_t)(e->unit + 0xd86);
                    l = *(float*)(uintptr_t)(e->unit + 0x1218);
                } __except (EXCEPTION_EXECUTE_HANDLER) { l = 1.0f; }
                if (!(cat == 3 && team == 3) && l <= 0.0f) markEnemyDeadByUnit(e->unit);
            }
        }
        if (g_lastPeer) sendEnemySnapshot();
    } else {
        EnterCriticalSection(&g_netCs);
        g_dmgHead = g_dmgTail; // client applies host-forwarded lethal hits below, not raw DmgMsg
        LeaveCriticalSection(&g_netCs);
        for (;;) {
            LethalMsg lm; bool have = false;
            EnterCriticalSection(&g_netCs);
            if (g_lethalHead != g_lethalTail) { lm = g_lethalQ[g_lethalHead]; g_lethalHead = (g_lethalHead + 1) % 32; have = true; }
            LeaveCriticalSection(&g_netCs);
            if (!have) break;
            replayLethal(lm);
        }
        if (g_haveSnap) {
            static EnemySnap snapCopy;
            EnterCriticalSection(&g_netCs);
            memcpy(&snapCopy, &g_inSnap, sizeof(EnemySnap));
            InterlockedExchange(&g_haveSnap, 0);
            LeaveCriticalSection(&g_netCs);
            if (snapCopy.magic == ENEMY_MAGIC) applyEnemySnapshot(snapCopy);
        }
    }
}

// ---------------- cutscene / real-time event sync ----------------
static void applyCharTransform(uint32_t ch, const CutChar& cc) {
    if (!ch) return;
    __try {
        float* p = (float*)(uintptr_t)(ch + 0x30);
        p[0] = cc.pos[0]; p[1] = cc.pos[1]; p[2] = cc.pos[2];
        float* q = (float*)(uintptr_t)(ch + 0x40);
        q[0] = cc.quat[0]; q[1] = cc.quat[1]; q[2] = cc.quat[2]; q[3] = cc.quat[3];
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void fillCharTransform(uint32_t ch, CutChar& cc) {
    memset(&cc, 0, sizeof(cc));
    if (!ch) return;
    __try {
        const float* p = (const float*)(uintptr_t)(ch + 0x30);
        cc.pos[0] = p[0]; cc.pos[1] = p[1]; cc.pos[2] = p[2];
        const float* q = (const float*)(uintptr_t)(ch + 0x40);
        cc.quat[0] = q[0]; cc.quat[1] = q[1]; cc.quat[2] = q[2]; cc.quat[3] = q[3];
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void sendCutMsg(uint32_t active) {
    if (g_sock == INVALID_SOCKET || g_npeers <= 0) return;
    CutMsg m;
    memset(&m, 0, sizeof(m));
    m.magic = CUT_MAGIC; m.sender = g_senderId; m.seq = g_cutSeq; m.active = active;
    fillCharTransform(g_char0, m.c[0]);
    fillCharTransform(g_char1, m.c[1]);
    EnterCriticalSection(&g_netCs);
    for (int i = 0; i < 5; i++) m.pad[i] = g_localPkt.m[i];
    LeaveCriticalSection(&g_netCs);
    sendReliableToPeer(&m, (int)sizeof(m));
}
static volatile int g_cutFlagState = -1;
static void sendPosMsg() {
    if (g_sock == INVALID_SOCKET || g_npeers <= 0 || !g_char0) return;
    PosMsg m;
    memset(&m, 0, sizeof(m));
    m.magic = POS_MAGIC; m.sender = g_senderId;
    // bit31 = host P1 is confirmed standing on solid ground: the client's void guard only uses the
    // P1 mirror as a rescue target while this is set (never a mid-air jump apex).
    m.seq = ((uint32_t)++g_posSendSeq) | (g_hostP1Grounded ? POS_SEQ_GROUNDED : 0u);
    fillCharTransform(g_char0, m.c0);
    sendReliableToPeer(&m, (int)sizeof(m));
}

// ---------------- campaign state sync (host -> client) ----------------
// Colonies DX9 sPlanetMain (global [0xd2831c]) bitfield layout:
//   +0x103f0 global flags [8 dwords]
//   +0x10414 mission words [16 dwords]  (drives doors, waves, squad/objective scripts)
//   +0x10454 enemy/object set flags [8 dwords] (OSF groups 0..255)
//   +0x10474 area-hit / area-set fired flags [18 dwords]
static const uint32_t kStateOff[4] = { 0x103f0u, 0x10414u, 0x10454u, 0x10474u };
static const int kStateLen[4] = { 8, 16, 8, 18 };
static uint32_t stateStageId() {
    return (g_isDx9) ? *(uint32_t*)(A(0xcac7d8)) : 0;
}
static void sendStateMsg() {
    if (!g_isDx9 || g_sock == INVALID_SOCKET || g_npeers <= 0) return;
    uint32_t sm = *(uint32_t*)(A(GA.mainGlobal));
    if (!sm) return;
    static uint32_t lastStage = 0, lastData[STATE_WORDS] = {0};
    static int changeLogs = 0;
    StateMsg m;
    memset(&m, 0, sizeof(m));
    m.magic = STATE_MAGIC; m.sender = g_senderId; m.seq = ++g_stateTxSeq;
    m.stageId = stateStageId();
    __try {
        int k = 0;
        for (int a = 0; a < 4; a++) {
            const uint32_t* p = (const uint32_t*)(uintptr_t)(sm + kStateOff[a]);
            for (int i = 0; i < kStateLen[a] && k < STATE_WORDS; i++) m.data[k++] = p[i];
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (m.stageId != lastStage || memcmp(m.data, lastData, sizeof(lastData)) != 0) {
        lastStage = m.stageId; memcpy(lastData, m.data, sizeof(lastData));
        if (changeLogs < 25) {
            changeLogs++;
            logf("state: host flags/stage changed (stage=%08x g=%08x/%08x m0=%08x m5=%08x m6=%08x en0=%08x ah0=%08x)",
                 m.stageId, m.data[0], m.data[1], m.data[8], m.data[13], m.data[14], m.data[24], m.data[32]);
        }
    }
    sendReliableToPeer(&m, (int)sizeof(m));
}
static void processStateNet() {
    if (!g_isDx9) return;
    if (isHostRole()) {
        if (g_lastPeer && (g_frame & 1) == 0) sendStateMsg();
        return;
    }
    if (!g_haveState) return;
    StateMsg s;
    EnterCriticalSection(&g_netCs);
    s = g_inState;
    InterlockedExchange(&g_haveState, 0);
    LeaveCriticalSection(&g_netCs);
    if (s.magic != STATE_MAGIC) return;
    uint32_t localStage = stateStageId();
    if (s.stageId != localStage) {
        if (g_stateLogs < 12) { g_stateLogs++; logf("state: STAGE MISMATCH host=%08x local=%08x (flags not applied)", s.stageId, localStage); }
        return;
    }
    uint32_t sm = *(uint32_t*)(A(GA.mainGlobal));
    if (!sm) return;
    int changed = 0;
    __try {
        int k = 0;
        for (int a = 0; a < 4; a++) {
            uint32_t* p = (uint32_t*)(uintptr_t)(sm + kStateOff[a]);
            for (int i = 0; i < kStateLen[a] && k < STATE_WORDS; i++) {
                uint32_t v = s.data[k++];
                if (p[i] != v) { p[i] = v; changed++; }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (changed && g_stateLogs < 20) {
        g_stateLogs++;
        logf("state: applied host campaign flags (changed %d words) stage=%08x", changed, s.stageId);
    }
}

static bool memReadable(uint32_t va, size_t len) {
    if (va < 0x10000u) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery((LPCVOID)(uintptr_t)va, &mbi, sizeof(mbi))) return false;
    if (mbi.State != MEM_COMMIT || (mbi.Protect & PAGE_GUARD)) return false;
    DWORD p = mbi.Protect & 0xff;
    if (!(p == PAGE_READONLY || p == PAGE_READWRITE || p == PAGE_WRITECOPY ||
          p == PAGE_EXECUTE_READ || p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY)) return false;
    uintptr_t end = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
    return (uintptr_t)va + len <= end;
}
// Full cObjSetControl request capture: hook cObjSetControl queue func 0x950480 (cdecl void fn(void* req)).
// Host actObjSet builds a 0x204-byte request and queues it; copy the exact request so the client replays
// the identical spawn request (positions/groups) instead of rebuilding a partial template.
typedef void (__cdecl *fn_queueObjSetReq)(void* req);
static fn_queueObjSetReq orig_queueObjSetReq = nullptr;
static uint8_t g_capReq[4][0x204];
static volatile int g_capReqN = 0;
static void __cdecl hkQueueObjSetReq(void* req) {
    if (g_activated && isHostRole() && req && g_capReqN < 4) {
        __try { memcpy(g_capReq[g_capReqN], req, 0x204); g_capReqN++; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (orig_queueObjSetReq) orig_queueObjSetReq(req);
}
static void sendObjSetMsg(const int32_t* groups, uint32_t ctrl) {
    if (!g_isDx9 || g_sock == INVALID_SOCKET || g_npeers <= 0) return;
    ObjSetMsg m;
    memset(&m, 0, sizeof(m));
    m.magic = OBJSET_MAGIC; m.sender = g_senderId; m.seq = ++g_objSetTxSeq;
    m.stageId = stateStageId(); m.ctrl = ctrl;
    for (int i = 0; i < 4; i++) m.groups[i] = groups[i];
    int rn = g_capReqN; if (rn > 4) rn = 4; if (rn < 0) rn = 0;
    m.reqCount = (uint32_t)rn;
    for (int i = 0; i < rn; i++) memcpy(m.reqs[i], g_capReq[i], 0x204);
    sendReliableToPeer(&m, (int)sizeof(m));
    if (g_objSetLogs < 30) { g_objSetLogs++; logf("objset: host wave ctrl=%u groups=(%d,%d,%d,%d) seq=%u reqs=%d", ctrl, groups[0], groups[1], groups[2], groups[3], m.seq, rn); }
}
static void processObjSetNet() {
    if (!g_isDx9 || isHostRole() || !g_haveObjSet) return;
    ObjSetMsg m;
    EnterCriticalSection(&g_netCs);
    m = g_inObjSet;
    InterlockedExchange(&g_haveObjSet, 0);
    LeaveCriticalSection(&g_netCs);
    if (m.magic != OBJSET_MAGIC) return;
    if (m.stageId != stateStageId()) {
        if (g_objSetLogs < 20) { g_objSetLogs++; logf("objset: stage mismatch host=%08x local=%08x (ignored)", m.stageId, stateStageId()); }
        return;
    }
    if (m.ctrl != 0) return; // kill/respawn handled by EnemySnap
    // Dedupe: host re-enters actObjSet for the same record on several consecutive frames.
    static uint32_t lastKey = 0, lastTick = 0;
    uint32_t key = (uint32_t)m.groups[0] * 131u + (uint32_t)m.groups[1] * 137u + (uint32_t)m.groups[2] * 139u + (uint32_t)m.groups[3] * 149u;
    if (key == lastKey && (GetTickCount() - lastTick) < 500) return;
    lastKey = key; lastTick = GetTickCount();
    // Prefer replaying the exact 0x204-byte request(s) captured on the host at 0x950480.
    if (m.reqCount > 0) {
        int rn = (int)m.reqCount; if (rn > 4) rn = 4;
        for (int i = 0; i < rn; i++) {
            int g = *(int32_t*)(m.reqs[i] + 0x104);
            if (g_objSetLogs < 40) { g_objSetLogs++; logf("objset: client replay full req %d/%d group=%d seq=%u", i + 1, rn, g, m.seq); }
            __try {
                ((fn_queueObjSetReq)A(0x950480))(m.reqs[i]);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                logf("objset: full req exception %08x group=%d", GetExceptionCode(), g);
            }
        }
        return;
    }
    // Fallback (old builds): queue a partial group-spawn request built from the static template.
    for (int i = 0; i < 4; i++) {
        int g = m.groups[i];
        if (g < 0 || g >= 128) continue;
        uint8_t req[0x204];
        memset(req, 0, sizeof(req));
        __try {
            memcpy(req + 4, (void*)A(0xb00b98), 8);
            memcpy(req + 0xc, (void*)A(0xb00ba0), 8);
            req[0x14] = *(uint8_t*)A(0xb00ba8);
        } __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
        *(uint32_t*)(req + 0x104) = (uint32_t)g;
        if (g_objSetLogs < 30) { g_objSetLogs++; logf("objset: client queued spawn request group=%d seq=%u", g, m.seq); }
        __try {
            ((fn_queueObjSetReq)A(0x950480))(req);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            logf("objset: queue exception %08x group=%d", GetExceptionCode(), g);
        }
    }
}

typedef void (__fastcall *fn_flowSetStage)(void* self, void* edx, int arg);
typedef void (__fastcall *fn_flowLoadArea)(void* self, void* edx, int a1, int a2);
static fn_flowSetStage orig_flowSetStage = nullptr;
static fn_flowLoadArea orig_flowLoadArea = nullptr;
static void sendFlowMsg(uint32_t kind, int32_t a1, int32_t a2) {
    if (!g_isDx9 || g_sock == INVALID_SOCKET || g_npeers <= 0) return;
    FlowMsg m; memset(&m, 0, sizeof(m));
    m.magic = FLOW_MAGIC; m.sender = g_senderId; m.seq = ++g_flowTxSeq;
    m.stageId = stateStageId(); m.kind = kind; m.a1 = a1; m.a2 = a2;
    sendReliableToPeer(&m, (int)sizeof(m));
    if (g_flowLogs < 30) { g_flowLogs++; logf("flow: host sent kind=%u a1=%d a2=%d stage=%08x", kind, a1, a2, m.stageId); }
}
static void processFlowNet() {
    if (!g_isDx9 || isHostRole()) return;
    for (;;) {
        FlowMsg m; bool have = false;
        EnterCriticalSection(&g_netCs);
        if (g_flowHead != g_flowTail) { m = g_flowQ[g_flowHead]; g_flowHead = (g_flowHead + 1) % 64; have = true; }
        LeaveCriticalSection(&g_netCs);
        if (!have) break;
        if (m.magic != FLOW_MAGIC) continue;
        if (g_flowLogs < 40) { g_flowLogs++; logf("flow: client replay kind=%u a1=%d a2=%d hostStage=%08x localStage=%08x", m.kind, m.a1, m.a2, m.stageId, stateStageId()); }
        __try {
            if (m.kind == 0) {
                uint32_t self = *(uint32_t*)A(0xcab744);
                if (self) ((void (__fastcall*)(void*, void*, int))orig_flowSetStage)((void*)(uintptr_t)self, nullptr, m.a1);
            } else if (m.kind == 1) {
                uint32_t self = *(uint32_t*)A(0xcab9f4);
                if (self) ((void (__fastcall*)(void*, void*, int, int))orig_flowLoadArea)((void*)(uintptr_t)self, nullptr, m.a1, m.a2);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { logf("flow: replay exception %08x kind=%u", GetExceptionCode(), m.kind); }
    }
}
typedef void (__fastcall *fn_actContinuePoint)(void* self, void* edx);
// Stage-change diagnostics: capture which game function actually mutates [0xcac7d8] on the host.
typedef void (__fastcall *fn_stageRecompute)(void* self, void* edx);
typedef void (__fastcall *fn_stageSet)(void* self, void* edx, uint32_t newStage);
static fn_stageRecompute orig_stageRecompute = nullptr;
static fn_stageSet orig_stageSet = nullptr;
static int g_stageDbgLogs = 0;
static void __fastcall hkStageRecompute(void* self, void* edx) {
    uint32_t before = g_isDx9 ? *(uint32_t*)A(0xcac7d8) : 0;
    orig_stageRecompute(self, edx);
    uint32_t after = g_isDx9 ? *(uint32_t*)A(0xcac7d8) : 0;
    if (after != before && g_stageDbgLogs < 80) {
        g_stageDbgLogs++;
        logf("stageDbg: 0x601e40 recompute %08x -> %08x caller=%08x ecx=%08x", before, after, (uint32_t)_ReturnAddress(), (uint32_t)(uintptr_t)self);
    }
}
static void __fastcall hkStageSet(void* self, void* edx, uint32_t newStage) {
    uint32_t before = g_isDx9 ? *(uint32_t*)A(0xcac7d8) : 0;
    if (newStage != before && g_stageDbgLogs < 80) {
        g_stageDbgLogs++;
        logf("stageDbg: 0x601d70 setStage %08x -> %08x caller=%08x this=%08x", before, newStage, (uint32_t)_ReturnAddress(), (uint32_t)(uintptr_t)self);
    }
    orig_stageSet(self, edx, newStage);
}
static void sendContMsg(uint32_t obj) {
    if (!g_isDx9 || g_sock == INVALID_SOCKET || g_npeers <= 0) return;
    ContMsg m; memset(&m, 0, sizeof(m));
    m.magic = CONT_MAGIC; m.sender = g_senderId; m.seq = ++g_contTxSeq;
    m.stageId = stateStageId(); m.obj = obj;
    sendReliableToPeer(&m, (int)sizeof(m));
    if (g_contLogs < 30) { g_contLogs++; logf("cont: host sent continue-point obj=%08x stage=%08x seq=%u", obj, m.stageId, m.seq); }
}
static fn_actContinuePoint g_origContinuePoint = nullptr; // set once the hook is installed
static void processContNet() {
    if (!g_isDx9 || isHostRole()) return;
    for (;;) {
        ContMsg m; bool have = false;
        EnterCriticalSection(&g_netCs);
        if (g_contHead != g_contTail) { m = g_contQ[g_contHead]; g_contHead = (g_contHead + 1) % 16; have = true; }
        LeaveCriticalSection(&g_netCs);
        if (!have) break;
        if (m.magic != CONT_MAGIC || !m.obj) continue;
        if (!g_origContinuePoint) { logf("cont: client has no continue-point trampoline yet (ignored)"); continue; }
        if (!memReadable(m.obj, 0x400)) {
            if (g_contLogs < 30) { g_contLogs++; logf("cont: client obj=%08x not readable (hostStage=%08x localStage=%08x) - skipped", m.obj, m.stageId, stateStageId()); }
            continue;
        }
        if (g_contLogs < 30) { g_contLogs++; logf("cont: client replay continue-point obj=%08x hostStage=%08x localStage=%08x", m.obj, m.stageId, stateStageId()); }
        DWORD t0 = GetTickCount();
        __try {
            g_origContinuePoint((void*)(uintptr_t)m.obj, nullptr);
        } __except (EXCEPTION_EXECUTE_HANDLER) { logf("cont: replay exception %08x obj=%08x", GetExceptionCode(), m.obj); }
        if (g_contLogs < 30) logf("cont: replay done in %lums localStage=%08x", (unsigned long)(GetTickCount() - t0), stateStageId());
    }
}

static volatile int g_injectPadFrames = 0;
static volatile int g_cutSuppressLocal = 0;
static void handleCutscene() {
    if (!g_cfgCutSync || g_splitScreen) {
        g_cutNeutralRemote = 0; g_cutLocalActive = 0; g_cutLeaderId = 0; g_cutWasLocal = 0;
        g_cutFlagState = -1; g_injectPadFrames = 0;
        return;
    }
    DWORD now = GetTickCount();
    // Cutscene / cinematic flag: sPlanetMain+0x103B0 bit 0x8000000 ("HUD hidden / demo" flag, set by
    // puppet demos and in-engine cutscenes). Do NOT use +0x103B4 bits: those include pause/hint and
    // persistent chapter progress flags (0x1F000000) and caused false positives / glued characters.
    uint32_t sm = *(uint32_t*)(A(GA.mainGlobal));
    uint32_t fb0 = sm ? *(uint32_t*)(uintptr_t)(sm + 0x103b0) : 0;
    bool localActive = (fb0 & 0x8000000u) != 0;
    int fl = localActive ? 1 : 0;
    if (fl != g_cutFlagState) {
        g_cutFlagState = fl;
        logf("cutscene state: %s (b0=%08x)", localActive ? "ACTIVE" : "inactive", fb0);
    }
    if (!localActive) g_cutSuppressLocal = 0;
    g_cutLocalActive = fl;
    bool host = isHostRole();
    uint32_t myId = g_senderId;

    CutMsg m; bool got = false;
    if (g_haveCut) {
        EnterCriticalSection(&g_netCs);
        m = g_inCut;
        InterlockedExchange(&g_haveCut, 0);
        LeaveCriticalSection(&g_netCs);
        got = true;
    }
    if (got && m.sender != myId) {
        if (m.active) {
            bool accept = false;
            if (!host) accept = true; // client always follows host
            else {
                // host: accept the other side's cutscene only while we have none and are not leading
                if (g_cutLeaderId == m.sender) accept = true;
                else if (g_cutLeaderId == 0 && !localActive && now >= g_cutCooldownUntil) accept = true;
            }
            if (accept) {
                if (g_cutLeaderId != m.sender && g_cutLogs < 20) { g_cutLogs++; logf("cutscene: following leader %08x seq=%u", m.sender, m.seq); }
                if (g_cutLeaderId != m.sender) toast("CUTSCENE SYNC", 1500);
                g_cutLeaderId = m.sender;
                g_cutNeutralRemote = 1;
                g_peerCutTick = now;
                for (int i = 0; i < 5; i++) g_peerCutPad[i] = m.pad[i];
                if (g_char0 && g_char1) {
                    // peer's char1 = our local char0; peer's char0 = our remote puppet char1
                    applyCharTransform(g_char0, m.c[1]);
                    applyCharTransform(g_char1, m.c[0]);
                }
            }
        } else if (g_cutLeaderId == m.sender) {
            if (g_cutLogs < 20) { g_cutLogs++; logf("cutscene: leader %08x ended cutscene (skip pad=%08x/%08x/%08x)", m.sender, m.pad[0], m.pad[1], m.pad[2]); }
            g_cutLeaderId = 0;
            g_cutCooldownUntil = now + 400;
            for (int i = 0; i < 5; i++) g_peerCutPad[i] = m.pad[i];
            if (localActive) { g_cutSuppressLocal = 1; g_injectPadFrames = 3; }
        }
    }
    if (g_cutLeaderId != 0 && g_cutLeaderId != myId) {
        if (now - g_peerCutTick > 1500) {
            logf("cutscene: peer leader timeout -> releasing");
            g_cutLeaderId = 0; g_cutCooldownUntil = now + 300;
            for (int i = 0; i < 5; i++) g_peerCutPad[i] = 0;
        }
    }
    if (host) {
        if (localActive) {
            if (g_cutLeaderId != myId) {
                g_cutLeaderId = myId; g_cutSeq++; g_cutWasLocal = 1;
                logf("cutscene: HOST cutscene -> leader seq=%u", g_cutSeq);
                toast("CUTSCENE SYNC (HOST)", 1500);
            }
        } else if (g_cutLeaderId == myId) {
            if (g_cutWasLocal) logf("cutscene: HOST cutscene ended -> broadcasting end");
            if (g_lastPeer && g_cutWasLocal) { for (int k = 0; k < 3; k++) sendCutMsg(0); }
            g_cutWasLocal = 0; g_cutLeaderId = 0; g_cutCooldownUntil = now + 400;
        }
    } else {
        // non-host: only lead its own cutscene if host hasn't started one (host takes over once active)
        if (localActive && g_cutLeaderId == 0 && now >= g_cutCooldownUntil && !g_cutSuppressLocal) {
            g_cutLeaderId = myId; g_cutSeq++; g_cutWasLocal = 1;
            logf("cutscene: LOCAL trigger -> leader seq=%u", g_cutSeq);
        }
        if (g_cutLeaderId == myId && !localActive) {
            if (g_cutWasLocal) logf("cutscene: local cutscene ended -> broadcasting end");
            if (g_lastPeer && g_cutWasLocal) { for (int k = 0; k < 3; k++) sendCutMsg(0); }
            g_cutWasLocal = 0; g_cutLeaderId = 0; g_cutCooldownUntil = now + 400;
        }
    }
    if (g_cutLeaderId == myId && localActive) {
        g_cutWasLocal = 1;
        // bring the second character next to the cutscene actor so both are together
        if (g_char0 && g_char1) teleportNextTo(g_char1, g_char0, 500.0f);
        if (g_lastPeer && (g_frame & 1) == 0) sendCutMsg(1);
    }
    g_cutNeutralRemote = (g_cutLeaderId != 0 || localActive) ? 1 : 0;
    if (g_injectPadFrames > 0 && g_cutLeaderId != myId) g_injectPadFrames--;
}

// ---------------- live control (lp1cmd.txt) + hot module loader (lp1hot.bin) ----------------
#define CMDQ_MAX 32
static char g_cmdQ[CMDQ_MAX][192];
static int g_cmdHead = 0, g_cmdTail = 0;
static uint32_t g_hotTargets[64];
static int g_hotTargetN = 0;
static HMODULE g_hotMod = nullptr;
static volatile int g_hotReloadReq = 0;
static uint32_t g_hotCounter = 0;

static uint32_t hot_Resolve(uint32_t va) { return (uint32_t)A(va); }
static void hot_Log(const char* s) { if (s) logf("hot: %s", s); }
static void hot_Toast(const char* s, DWORD ms) { if (s) toast(s, ms); }
static int hot_InstallHook(uint32_t va, void* detour, void** orig) {
    if (g_hotTargetN >= 64) return -1;
    LPVOID t = (LPVOID)A(va);
    MH_STATUS st = MH_CreateHook(t, detour, orig);
    if (st != MH_OK && st != MH_ERROR_ALREADY_CREATED) return (int)st;
    st = MH_EnableHook(t);
    if (st != MH_OK && st != MH_ERROR_ENABLED) return (int)st;
    g_hotTargets[g_hotTargetN++] = (uint32_t)(uintptr_t)t;
    return 0;
}
static void hot_PatchBytes(uint32_t va, const void* bytes, uint32_t len) {
    if (!bytes || !len) return;
    void* p = (void*)A(va);
    DWORD old = 0;
    if (VirtualProtect(p, len, PAGE_EXECUTE_READWRITE, &old)) {
        memcpy(p, bytes, len);
        VirtualProtect(p, len, old, &old);
        FlushInstructionCache(GetCurrentProcess(), p, len);
    }
}
static uint32_t hot_GetChar0() { return g_char0; }
static uint32_t hot_GetChar1() { return g_char1; }
static uint32_t hot_GetCtrl1() { return g_ctrl1; }
static uint32_t hot_GetCam0() { return g_cam0; }
static uint32_t hot_GetAreaMgr() { return *(uint32_t*)(A(GA.areaMgrGlobal)); }
static uint32_t hot_GetUnitMgr() { return g_unitMgr; }
static int hot_IsHost() { return isHostRole() ? 1 : 0; }
static void hot_ForceRevive() { if (g_activated) doRespawn(true); }

static HotApi g_hotApi = {
    1, 0,
    hot_Resolve, hot_Log, hot_Toast, hot_InstallHook, hot_PatchBytes,
    hot_GetChar0, hot_GetChar1, hot_GetCtrl1, hot_GetCam0, hot_GetAreaMgr, hot_GetUnitMgr,
    hot_IsHost, hot_ForceRevive
};

static void removeHotHooks() {
    for (int i = 0; i < g_hotTargetN; i++) {
        LPVOID t = (LPVOID)(uintptr_t)g_hotTargets[i];
        MH_DisableHook(t);
        MH_RemoveHook(t);
    }
    g_hotTargetN = 0;
}

static void loadHotModule() {
    if (g_splitScreen) { logf("hot: skipped (split-screen mode)"); return; }
    char src[MAX_PATH], dst[MAX_PATH];
    snprintf(src, sizeof(src), "%s\\lp1hot.bin", g_exeDir);
    if (GetFileAttributesA(src) == INVALID_FILE_ATTRIBUTES) return; // note: symlinked file reports size 0 via GetFileAttributesEx, so only check existence
    if (g_hotMod) {
        typedef void (*ShutFn)(void);
        ShutFn sh = (ShutFn)GetProcAddress(g_hotMod, "HotShutdown");
        if (sh) { __try { sh(); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
        removeHotHooks();
    }
    snprintf(dst, sizeof(dst), "%s\\lp1hot_live_%u.dll", g_exeDir, ++g_hotCounter);
    if (!CopyFileA(src, dst, FALSE)) { logf("hot: copy failed err=%lu", GetLastError()); return; }
    HMODULE hm = LoadLibraryA(dst);
    if (!hm) { logf("hot: LoadLibrary failed err=%lu", GetLastError()); return; }
    typedef int (*InitFn)(HotApi*);
    InitFn init = (InitFn)GetProcAddress(hm, "HotInit");
    if (!init) { logf("hot: HotInit export missing"); return; }
    g_hotApi.gameBase = (uint32_t)g_base;
    int r = 0;
    __try { r = init(&g_hotApi); } __except (EXCEPTION_EXECUTE_HANDLER) { r = -999; }
    logf("hot: loaded %s -> %d", dst, r);
    g_hotMod = hm;
}

// Permanently disable controller rumble in this process: patch XInputSetState to return 0 in every
// currently loaded xinput module (xinput1_3 / xinput / xinput9_1_0). No MinHook needed, no SEH risk.
static bool g_rumblePatched = false;
static void patchXInputRumble() {
    static const char* mods[3] = { "xinput1_3.dll", "xinput.dll", "xinput9_1_0.dll" };
    bool any = false;
    for (int i = 0; i < 3; i++) {
        HMODULE m = GetModuleHandleA(mods[i]);
        if (!m) continue;
        any = true;
        FARPROC p = GetProcAddress(m, "XInputSetState");
        if (!p) continue;
        uint8_t* b = (uint8_t*)(uintptr_t)p;
        if (b[0] == 0x33 && b[1] == 0xC0 && b[2] == 0xC2) continue; // already patched
        DWORD old = 0;
        if (VirtualProtect(b, 5, PAGE_EXECUTE_READWRITE, &old)) {
            b[0] = 0x33; b[1] = 0xC0; b[2] = 0xC2; b[3] = 0x08; b[4] = 0x00; // xor eax,eax; ret 8
            FlushInstructionCache(GetCurrentProcess(), b, 5);
            VirtualProtect(b, 5, old, &old);
            logf("rumble: patched XInputSetState in %s at %p", mods[i], p);
        }
    }
    if (any) g_rumblePatched = true;
}

static DWORD WINAPI monitorThread(LPVOID) {
    char cmdPath[MAX_PATH];
    snprintf(cmdPath, sizeof(cmdPath), "%s\\lp1cmd.txt", g_exeDir);
    FILETIME lastCmd = {0, 0}, lastHot = {0, 0};
    DWORD lastCmdSize = 0, lastHotSize = 0;
    // Load a symlinked lp1hot.bin once after D3D9/game startup settles (GetFileAttributesEx reports size 0 for symlinks).
    if (!g_testMode) {
        for (int i = 0; i < 40; i++) {
            if (GetModuleHandleA("d3d9.dll")) break;
            Sleep(250);
        }
        Sleep(2500);
        char hp0[MAX_PATH];
        snprintf(hp0, sizeof(hp0), "%s\\lp1hot.bin", g_exeDir);
        if (GetFileAttributesA(hp0) != INVALID_FILE_ATTRIBUTES) {
            loadHotModule();
            WIN32_FILE_ATTRIBUTE_DATA fad0;
            if (GetFileAttributesExA(hp0, GetFileExInfoStandard, &fad0)) { lastHot = fad0.ftLastWriteTime; lastHotSize = fad0.nFileSizeLow; }
        }
    }
    while (true) {
        Sleep(200);
        if (!g_rumblePatched || (GetTickCount() & 0x3FF) == 0) patchXInputRumble();
        {
            char hp[MAX_PATH];
            snprintf(hp, sizeof(hp), "%s\\lp1hot.bin", g_exeDir);
            WIN32_FILE_ATTRIBUTE_DATA fad;
            if (!g_testMode && GetFileAttributesA(hp) != INVALID_FILE_ATTRIBUTES && GetFileAttributesExA(hp, GetFileExInfoStandard, &fad) && fad.nFileSizeLow > 0) {
                if (CompareFileTime(&fad.ftLastWriteTime, &lastHot) != 0 || fad.nFileSizeLow != lastHotSize) {
                    lastHot = fad.ftLastWriteTime; lastHotSize = fad.nFileSizeLow;
                    loadHotModule();
                }
            }
        }
        {
            WIN32_FILE_ATTRIBUTE_DATA fad;
            if (GetFileAttributesExA(cmdPath, GetFileExInfoStandard, &fad)) {
                if (CompareFileTime(&fad.ftLastWriteTime, &lastCmd) != 0 || fad.nFileSizeLow != lastCmdSize) {
                    lastCmd = fad.ftLastWriteTime; lastCmdSize = fad.nFileSizeLow;
                    FILE* f = nullptr;
                    if (fopen_s(&f, cmdPath, "r") == 0 && f) {
                        char line[192];
                        while (fgets(line, sizeof(line), f)) {
                            size_t L = strlen(line);
                            while (L && (line[L - 1] == '\n' || line[L - 1] == '\r' || line[L - 1] == ' ')) line[--L] = 0;
                            if (!L) continue;
                            EnterCriticalSection(&g_cmdCs);
                            int nt = (g_cmdTail + 1) % CMDQ_MAX;
                            if (nt != g_cmdHead) { strcpy_s(g_cmdQ[g_cmdTail], line); g_cmdTail = nt; }
                            LeaveCriticalSection(&g_cmdCs);
                        }
                        fclose(f);
                    }
                }
            }
        }
        if (g_hotReloadReq) { g_hotReloadReq = 0; if (!g_testMode) loadHotModule(); }
    }
    return 0;
}

static float rescueLift();
static bool rescueCharLocal(uint32_t ch, uint32_t teamCh, bool preferTeam, const char* reason, unsigned char outBlock[RESCUE_BLOCK], float outPos[3]);
static void sendRescueMsg(uint32_t kind, const unsigned char* block, const float* pos);
static void resetStageCoopState();
static void processLiveCommands() {
    char line[192];
    for (;;) {
        EnterCriticalSection(&g_cmdCs);
        if (g_cmdHead == g_cmdTail) { LeaveCriticalSection(&g_cmdCs); break; }
        strcpy_s(line, g_cmdQ[g_cmdHead]);
        g_cmdHead = (g_cmdHead + 1) % CMDQ_MAX;
        LeaveCriticalSection(&g_cmdCs);
        logf("cmd: %s", line);
        if (strncmp(line, "toast ", 6) == 0) {
            toast(line + 6, 3000);
        } else if (strcmp(line, "status") == 0) {
            logf("status-live: activated=%d host=%d ch0=%08x ch1=%08x cam0=%08x down=%d/%d cutLeader=%08x cutFlags=%d en=%d unitMgr=%08x enSync=%d stateSync=%d cutSync=%d p2inv=%d leash=%d voidProt=%d hot=%d",
                g_activated, isHostRole() ? 1 : 0, g_char0, g_char1, g_cam0, g_localDown, g_remoteDown,
                g_cutLeaderId, g_cutFlagState, g_enN, g_unitMgr, g_cfgEnemySync, g_cfgStateSync, g_cfgCutSync, g_cfgP2Invuln, g_leashDist, g_cfgVoidProt, g_hotMod ? 1 : 0);
        } else if (strcmp(line, "flags") == 0) {
            if (g_isDx9) {
                uint32_t sm = *(uint32_t*)(A(GA.mainGlobal));
                logf("flags: stage=%08x sm=%08x", stateStageId(), sm);
                if (sm) {
                    char b[512]; int p = 0;
                    p += snprintf(b + p, sizeof(b) - p, "global:");
                    for (int i = 0; i < 8; i++) p += snprintf(b + p, sizeof(b) - p, " %08x", *(uint32_t*)(uintptr_t)(sm + 0x103f0 + i * 4));
                    logf("%s", b); p = 0;
                    p += snprintf(b + p, sizeof(b) - p, "mission:");
                    for (int i = 0; i < 16; i++) p += snprintf(b + p, sizeof(b) - p, " %08x", *(uint32_t*)(uintptr_t)(sm + 0x10414 + i * 4));
                    logf("%s", b); p = 0;
                    p += snprintf(b + p, sizeof(b) - p, "enemySet:");
                    for (int i = 0; i < 8; i++) p += snprintf(b + p, sizeof(b) - p, " %08x", *(uint32_t*)(uintptr_t)(sm + 0x10454 + i * 4));
                    logf("%s", b); p = 0;
                    p += snprintf(b + p, sizeof(b) - p, "areaHit:");
                    for (int i = 0; i < 18; i++) p += snprintf(b + p, sizeof(b) - p, " %08x", *(uint32_t*)(uintptr_t)(sm + 0x10474 + i * 4));
                    logf("%s", b);
                }
            } else logf("flags: DX9 only");
        } else if (strncmp(line, "weapons", 7) == 0) {
            logf("weapons: ch0=%08x ch1=%08x", g_char0, g_char1);
            uint32_t am = *(uint32_t*)(A(GA.areaMgrGlobal));
            uint32_t p0 = am ? *(uint32_t*)(uintptr_t)(am + 0x30) : 0;
            uint32_t ctrl = p0 ? *(uint32_t*)(uintptr_t)(p0 + 0x160) : 0;
            if (p0) {
                char b[256] = {0}; int p = 0;
                p += snprintf(b + p, sizeof(b) - p, "loadout IDs:");
                for (int i = 0; i < 8; i++) p += snprintf(b + p, sizeof(b) - p, " %08x", *(uint32_t*)(uintptr_t)(p0 + 0x10 + i * 4));
                logf("%s", b);
            }
            if (ctrl) {
                uint32_t th = *(uint32_t*)(uintptr_t)(ctrl + 0x2c);
                logf("weapons: ctrl=%08x ctrl+98=%u think=%08x think+98=%u", ctrl, *(uint32_t*)(uintptr_t)(ctrl + 0x98), th, th ? *(uint32_t*)(uintptr_t)(th + 0x98) : 0);
            }
            if (g_char0) {
                for (int s = 0; s < 8; s++) {
                    uint32_t wp = *(uint32_t*)(uintptr_t)(g_char0 + 0xdb0 + s * 4);
                    if (!wp) continue;
                    uint32_t vt = 0, ammo = 0, stock = 0, par = 0;
                    __try {
                        vt = *(uint32_t*)(uintptr_t)wp;
                        stock = *(uint16_t*)(uintptr_t)(wp + 0x1982);
                        ammo = *(uint16_t*)(uintptr_t)(wp + 0x1984);
                        par = *(uint32_t*)(uintptr_t)(wp + 0x1a04);
                    } __except (EXCEPTION_EXECUTE_HANDLER) {}
                    logf("weapons: slot%d wp=%08x vt=%08x ammo=%u stock=%u param=%08x", s, wp, vt, ammo, stock, par);
                }
            }
        } else if (strncmp(line, "pickup ", 7) == 0) {
            if (g_isDx9 && g_char0) {
                // syntax: pickup <hexId> [dx dy dz]
                char* endp = nullptr;
                uint32_t id = (uint32_t)strtoul(line + 7, &endp, 0);
                float dx = 0.0f, dy = 0.0f, dz = 0.0f;
                if (endp && *endp) sscanf_s(endp, "%f %f %f", &dx, &dy, &dz);
                float pos[4] = {0, 0, 0, 0};
                __try {
                    memcpy(pos, (void*)(uintptr_t)(g_char0 + 0x30), 12);
                    pos[0] += dx; pos[1] += dy; pos[2] += dz;
                } __except (EXCEPTION_EXECUTE_HANDLER) {}
                // Run on the game thread (processLiveCommands is called from tick inside hkClearDeadRefs).
                typedef void (__stdcall *fn_spawnPickup)(uint32_t, float*);
                ((fn_spawnPickup)A(0x5b4b00))(id, pos);
                logf("cmd: spawned weapon pickup id=%08x at (%.0f,%.0f,%.0f) off=(%.0f,%.0f,%.0f)", id, pos[0], pos[1], pos[2], dx, dy, dz);
            } else logf("cmd: pickup requires DX9 + active char0");
        } else if (strcmp(line, "revive") == 0) {
            if (g_activated) doRespawn(true);
        } else if (strcmp(line, "testp2") == 0) {
            testP2LoadoutRestore();
        } else if (strcmp(line, "recall2") == 0) {
            if (g_activated && g_char0 && g_char1) {
                if (isHostRole()) {
                    // Ask the client (P2 authority) to recall its real P2 next to P1's last grounded spot.
                    sendRescueMsg(2, nullptr, nullptr);
                    logf("cmd: recall2 -> asked client to recall P2 (lift=%.0f apex=%.0f)", rescueLift(), g_obsApex);
                } else {
                    unsigned char block[RESCUE_BLOCK];
                    bool ok = rescueCharLocal(g_char0, g_char1, true, "cmd-recall", block, nullptr);
                    if (ok) sendRescueMsg(0, block, nullptr);
                    logf("cmd: recall2 -> local P2 recall ok=%d (lift=%.0f apex=%.0f)", ok ? 1 : 0, rescueLift(), g_obsApex);
                }
            }
        } else if (strcmp(line, "tp2to1") == 0) {
            if (g_char0 && g_char1) { teleportNextTo(g_char1, g_char0, 500.0f); restorePlayerChar(g_char1); logf("cmd: char1 teleported next to char0"); }
        } else if (strcmp(line, "tp1to2") == 0) {
            if (g_char0 && g_char1) { teleportNextTo(g_char0, g_char1, 500.0f); restorePlayerChar(g_char0); logf("cmd: char0 teleported next to char1"); }
        } else if (strcmp(line, "simstage") == 0) {
            // Test aid: shove P2 far away, then reset co-op state like a stage transition so tick takes
            // the existing-slot adopt path and the scheduled stage pull must bring P2 back next to P1.
            if (g_splitScreen && g_activated && g_char0 && g_char1) {
                __try {
                    float* p1pos = (float*)(uintptr_t)(g_char1 + 0x30);
                    p1pos[0] += 5000.0f;
                } __except (EXCEPTION_EXECUTE_HANDLER) {}
                resetStageCoopState();
                logf("cmd: simstage -> moved P2 +5000x, reset state (adopt path)");
            }
        } else if (strncmp(line, "set ", 4) == 0) {
            char key[64] = {0}; int val = 0;
            if (sscanf_s(line + 4, "%63s %d", key, (unsigned)sizeof(key), &val) >= 1) {
                if (strcmp(key, "enemySync") == 0) g_cfgEnemySync = val ? 1 : 0;
                else if (strcmp(key, "stateSync") == 0) g_cfgStateSync = val ? 1 : 0;
                else if (strcmp(key, "cutSync") == 0) g_cfgCutSync = val ? 1 : 0;
                else if (strcmp(key, "p2invuln") == 0) g_cfgP2Invuln = val ? 1 : 0;
                else if (strcmp(key, "leash") == 0) g_leashDist = val;
                else if (strcmp(key, "voidprot") == 0) g_cfgVoidProt = val ? 1 : 0;
                logf("cmd: set %s = %d (enSync=%d stateSync=%d cutSync=%d p2inv=%d leash=%d voidprot=%d)", key, val, g_cfgEnemySync, g_cfgStateSync, g_cfgCutSync, g_cfgP2Invuln, g_leashDist, g_cfgVoidProt);
            }
        } else if (strcmp(line, "reloadhot") == 0) {
            g_hotReloadReq = 1;
        } else if (strcmp(line, "help") == 0) {
            logf("cmd help: status | flags | weapons | pickup <hexId> [dx dy dz] | toast <text> | revive | testp2 | recall2 | tp2to1 | tp1to2 | simstage | set enemySync|stateSync|cutSync|p2invuln|leash|voidprot <n> | reloadhot | help");
        } else {
            logf("cmd: unknown '%s'", line);
        }
    }
}

// ---------------- hooks ----------------
typedef bool (__fastcall *fn_isLocalPlayer)(void* self, void* edx, int slot);
static fn_isLocalPlayer orig_isLocalPlayer = nullptr;
static bool g_allowP2Local = false;
static bool __fastcall hkIsLocalPlayer(void* self, void* edx, int slot) {
    // Split-screen: P2 is a real local player on the same PC. Letting the engine see slot 1 as local
    // unlocks its own local-player paths for P2: createUnits builds P2's cockpit/HUD/reticle objects,
    // camera init/update loads the per-camera presets (0x616d30), and ctrl1's local branches
    // (aim/interact/camera state handlers 0x6132xx/0x6135xx/0x6141xx) run. The engine's camera
    // retarget helpers resolve the local player via 0x95cd30 (always P0), so hkSetTarget below
    // reroutes any setTarget by target character to the owning player's camera.
    if (g_splitScreen && slot == 1 && (g_activated || g_splitP2Creating)) return true;
    return orig_isLocalPlayer(self, nullptr, slot);
}

// Split-screen setTarget routing: redirect mis-resolved cameras (0x95cd30 always returns P0) to the
// camera of the player that owns the target character.
static fn_setTarget orig_setTarget = nullptr;
static void __fastcall hkSetTarget(void* cam, void* edx, void* unit, int a, float b) {
    (void)edx;
    if (g_splitScreen && g_activated && unit) {
        __try {
            uint32_t am = *(uint32_t*)(A(GA.areaMgrGlobal));
            uint32_t p0 = am ? *(uint32_t*)(am + 0x30) : 0;
            uint32_t p1 = am ? *(uint32_t*)(am + 0x34) : 0;
            uint32_t c0 = (p0 && ptrReadable4(p0 + 0x160)) ? *(uint32_t*)(p0 + 0x160) : 0;
            uint32_t c1 = (p1 && ptrReadable4(p1 + 0x160)) ? *(uint32_t*)(p1 + 0x160) : 0;
            uint32_t ch0 = (c0 && ptrReadable4(c0 + 0x30)) ? *(uint32_t*)(c0 + 0x30) : 0;
            uint32_t ch1 = (c1 && ptrReadable4(c1 + 0x30)) ? *(uint32_t*)(c1 + 0x30) : 0;
            uint32_t cam0 = (p0 && ptrReadable4(p0 + 0x164)) ? *(uint32_t*)(p0 + 0x164) : 0;
            uint32_t cam1 = (p1 && ptrReadable4(p1 + 0x164)) ? *(uint32_t*)(p1 + 0x164) : 0;
            uint32_t u = (uint32_t)(uintptr_t)unit;
            uint32_t cur = (uint32_t)(uintptr_t)cam;
            if (u && cam0 && cam1) {
                if (u == ch1 && cur != cam1) {
                    cam = (void*)(uintptr_t)cam1;
                    static int s_n = 0;
                    if (s_n < 20) { s_n++; logf("split setTarget remap: char1=%08x cam %08x -> %08x", u, cur, cam1); }
                } else if (u == ch0 && cur != cam0) {
                    cam = (void*)(uintptr_t)cam0;
                    static int s_n2 = 0;
                    if (s_n2 < 20) { s_n2++; logf("split setTarget remap: char0=%08x cam %08x -> %08x", u, cur, cam0); }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    orig_setTarget(cam, unit, a, b);
}

// Split-screen dismount camera fix: when P2 dismounts a VS, the parked VS entity (uVsE7, char category 6)
// keeps a live camera-event component (0xcb4e8c) in the world. The engine's camera-event pairing routine
// 0x9643d0(cameraOwnerObj, otherObj, arg3) merges that other event's camera position as a candidate into
// the player camera's anchor (sets anchor+0x3cd=0, fills entry0 + anchor+0x3b4). For P2 this leaves cam1
// locked to the parked VS position (anchor+0x20 = VS pos, cam1+0x394 = VS object, cam1+0x3c8 != 1), so P2's
// right-half camera stops following P2 and aiming breaks after mount->dismount. Healthy on-foot cam0 has
// anchor entry count 0. Skip pairing merges into cam1's anchor while P2's current actor is on foot.
typedef uint32_t (__fastcall *fn_getComponent)(uint32_t self, void* edx, uint32_t type);
typedef uint32_t (__thiscall *fn_evtListGet)(void* self, int idx);
typedef void (__stdcall *fn_camEvtMerge)(uint32_t a, uint32_t b, uint32_t c);
static fn_camEvtMerge orig_camEvtMerge = nullptr;
static int g_splitCamMergeSkips = 0;
static void __stdcall hkCamEvtMerge(uint32_t a, uint32_t b, uint32_t c) {
    if (g_splitScreen && g_activated && g_cam1) {
        bool skip = false;
        uint32_t evt1 = 0, cur1Logged = 0, otherTracked = 0, otherCat = 0;
        __try {
            evt1 = ((fn_evtListGet)A(0x963010))((void*)(uintptr_t)(g_cam1 + 0x3dc), 0);
            fn_getComponent getComp = (fn_getComponent)A(0x4e1730);
            uint32_t compA = evt1 ? getComp(a, nullptr, 0xcb4e8cu) : 0;
            if (evt1 && compA == evt1) {
                uint32_t am = *(uint32_t*)(A(GA.areaMgrGlobal));
                uint32_t p1 = (am && ptrReadable4(am + 0x34)) ? *(uint32_t*)(uintptr_t)(am + 0x34) : 0;
                uint32_t ctrl1 = (p1 && ptrReadable4(p1 + 0x160)) ? *(uint32_t*)(uintptr_t)(p1 + 0x160) : 0;
                uint32_t cur1 = (ctrl1 && ptrReadable4(ctrl1 + 0x30)) ? *(uint32_t*)(uintptr_t)(ctrl1 + 0x30) : 0;
                if (cur1 && ptrReadableRange(cur1, 0x1000) && *(uint8_t*)(uintptr_t)(cur1 + 0xb85) == 1) {
                    skip = true;
                    cur1Logged = cur1;
                    uint32_t compB = getComp(b, nullptr, 0xcb4e8cu);
                    if (compB && ptrReadableRange(compB + 0x68, 0x90)) {
                        otherTracked = *(uint32_t*)(uintptr_t)(compB + 0x68);
                        if (otherTracked && ptrReadableRange(otherTracked + 0xb85, 1))
                            otherCat = *(uint8_t*)(uintptr_t)(otherTracked + 0xb85);
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { skip = false; }
        if (skip) {
            if (g_splitCamMergeSkips < 20) {
                g_splitCamMergeSkips++;
                logf("split cam1 event merge skipped (P2 on foot): a=%08x b=%08x c=%08x otherTracked=%08x otherCat=%u cur1=%08x evt1=%08x",
                     a, b, c, otherTracked, otherCat, cur1Logged, evt1);
            }
            return;
        }
    }
    orig_camEvtMerge(a, b, c);
}

// Split-screen HUD isolation: the engine draws HUD objects from registry bucket 0x1a once per rendered
// viewport (render viewport loop at 0x432250..0x4323a8 -> 0x431dd0 per viewport -> slot 9 0x947dd0 on
// each uId HUD object). Both P1's and P2's cockpit/HUD objects are in that bucket, and each projects
// itself with its own parent player's camera (p+0x164 -> cam+0x2a0), so every viewport drew BOTH
// players' full HUD (radar, LIFE/T-ENG, weapons, grenades) on top of each other. Gate 0x947dd0 so a
// HUD object whose parent is p0 (viewport 0 / left half) only draws during viewport 0, and whose parent
// is p1 (viewport 1 / right half) only draws during viewport 1.
static volatile uint32_t g_curVpIdx = 0xffffffffu;
// HUD auto-hide: if a player has not fired for >1 second, skip drawing that player's HUD objects
// (the first frame after activation starts the 1s grace timer). Any real weapon shot refreshes it.
static volatile DWORD g_lastShotMs[2] = { 0, 0 };
static void markShotFromWeapon(void* wpv) {
    if (!g_splitScreen || !g_activated || !wpv) return;
    __try {
        uint32_t wp = (uint32_t)(uintptr_t)wpv;
        uint32_t owner = 0;
        if (ptrReadable4(wp + 0x1a14)) owner = *(uint32_t*)(uintptr_t)(wp + 0x1a14);
        if (!owner && ptrReadable4(wp + 0x18)) owner = *(uint32_t*)(uintptr_t)(wp + 0x18);
        if (!owner) return;
        uint32_t am = *(uint32_t*)(A(GA.areaMgrGlobal));
        uint32_t p0 = (am && ptrReadable4(am + 0x30)) ? *(uint32_t*)(uintptr_t)(am + 0x30) : 0;
        uint32_t p1 = (am && ptrReadable4(am + 0x34)) ? *(uint32_t*)(uintptr_t)(am + 0x34) : 0;
        uint32_t c0 = (p0 && ptrReadable4(p0 + 0x160)) ? *(uint32_t*)(uintptr_t)(p0 + 0x160) : 0;
        uint32_t c1 = (p1 && ptrReadable4(p1 + 0x160)) ? *(uint32_t*)(uintptr_t)(p1 + 0x160) : 0;
        uint32_t ch0 = (c0 && ptrReadable4(c0 + 0x30)) ? *(uint32_t*)(uintptr_t)(c0 + 0x30) : 0;
        uint32_t ch1 = (c1 && ptrReadable4(c1 + 0x30)) ? *(uint32_t*)(uintptr_t)(c1 + 0x30) : 0;
        DWORD now = GetTickCount();
        if (owner == ch0) g_lastShotMs[0] = now;
        else if (owner == ch1) g_lastShotMs[1] = now;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
// Mid-function redirect at 0x432256 (replaces `mov eax,ecx; imul eax,eax,0x560`; 0x432250 already
// loaded edx=sCamera): record ecx = current viewport index, compute eax=vp*0x560, continue at 0x43225e.
// The 8-byte patch jumps to a tiny code cave built at init with runtime addresses.
typedef void (__fastcall *fn_hudDraw)(void* self, void* edx, void* ctx);
static fn_hudDraw orig_hudDraw = nullptr;
static int g_hudGateLogs = 0;
static int g_hudState[2] = { -1, -1 };
static int g_hudStateLogs = 0;
static volatile int g_hudRepairPending = 0; // set on STAGE RESET: rebuild/re-register HUD objects for both players after settle
static void __fastcall hkHudDraw(void* self, void* edx, void* ctx) {
    (void)edx;
    if (g_splitScreen && splitCutsceneActive()) return;
    if (g_splitScreen && g_activated && g_curVpIdx != 0xffffffffu) {
        bool skip = false;
        __try {
            uint32_t hud = (uint32_t)(uintptr_t)self;
            uint32_t parent = *(uint32_t*)(uintptr_t)(hud + 0x28);
            if (parent) {
                uint32_t am = *(uint32_t*)(A(GA.areaMgrGlobal));
                uint32_t p0 = (am && ptrReadable4(am + 0x30)) ? *(uint32_t*)(uintptr_t)(am + 0x30) : 0;
                uint32_t p1 = (am && ptrReadable4(am + 0x34)) ? *(uint32_t*)(uintptr_t)(am + 0x34) : 0;
                if (parent == p0 || parent == p1) {
                    // Each player's HUD follows its assigned viewport index (p+0xb8), which tick()
                    // sets from splitVpForSlot() so the F8 Swap Screens option keeps HUD with its view.
                    int pi = (parent == p1) ? 1 : 0;
                    uint32_t wantVp = *(uint8_t*)(uintptr_t)(parent + 0xb8);
                    if (g_curVpIdx != wantVp) {
                        skip = true;
                        if (g_hudGateLogs < 12) {
                            g_hudGateLogs++;
                            logf("split hud gate: skip hud=%08x parent=%08x during vp=%u want=%u", hud, parent, g_curVpIdx, wantVp);
                        }
                    } else {
                        DWORD now = GetTickCount();
                        if (g_lastShotMs[pi] == 0) g_lastShotMs[pi] = now;
                        float hs = g_optHudHideSec;
                        if (hs > 0.01f && (DWORD)(now - g_lastShotMs[pi]) > (DWORD)(hs * 1000.0f + 0.5f)) skip = true;
                        int st = skip ? 0 : 1;
                        if (g_hudState[pi] != st && g_hudStateLogs < 40) {
                            g_hudStateLogs++;
                            g_hudState[pi] = st;
                            logf("hud p%d: %s (age=%lu ms hs=%.1f)", pi, skip ? "hide" : "show",
                                 (unsigned long)(now - g_lastShotMs[pi]), (double)hs);
                        }
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { skip = false; }
        if (skip) return;
    }
    orig_hudDraw(self, nullptr, ctx);
}

// Split-screen: create the 4 cockpit/HUD objects for P2 exactly as cPlayer::createUnits' local-player
// branch (0x95cfd4..0x95d100) does: uIdCockpit00 (0xd760, ctor 0x8de540 -> p+0x16c), uIdCockpit01
// (0x68, ctor 0x8df820 -> p+0x170), PDA/message (0x19d0, ctor 0x92ae50 -> p+0x174), uIdMessage00
// (0xa8, ctor 0x8eb0b0 -> p+0x178), all registered in global registry bucket 0x1a. They read the
// owning cPlayer (+0xb8 viewport index) to draw the reticle and HUD. Normally createUnits makes them
// for P2 now that hkIsLocalPlayer reports slot 1 local; this helper covers adopted/repaired slots.
static void ensureSplitHud(uint32_t p1) {
    if (!g_splitScreen || !p1 || !ptrReadableRange(p1, 0x180)) return;
    uint32_t gm = readU32Safe(A(GA.regGlobal));
    typedef void (__thiscall *fn_reg)(void*, int, void*);
    fn_reg reg = (fn_reg)A(GA.regFunc);
    struct HudUnit { uint32_t off, size, ctor; int hasParent; const char* name; };
    static const HudUnit units[4] = {
        { 0x16c, 0xd760, 0x8de540, 1, "uIdCockpit00" },
        { 0x170, 0x68,   0x8df820, 1, "uIdCockpit01" },
        { 0x174, 0x19d0, 0x92ae50, 1, "uIdPdaMsg" },
        { 0x178, 0xa8,   0x8eb0b0, 0, "uIdMessage00" },
    };
    for (int i = 0; i < 4; i++) {
        uint32_t existing = readU32Safe(p1 + units[i].off);
        if (existing && ptrReadableRange(existing, 4)) {
            uint32_t evt = readU32Safe(existing);
            if (evt >= 0x400000u && evt < 0x00c00000u) continue; // live object with an exe vtable
        }
        if (existing) {
            // Stale/freed HUD pointer left by a stage/character reset: drop it and recreate the object.
            logf("ensureSplitHud: stale hud ptr p=%08x off=%03x -> %08x, recreating", p1, units[i].off, existing);
            __try { *(uint32_t*)(uintptr_t)(p1 + units[i].off) = 0; } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        __try {
            uint32_t pool = *(uint32_t*)(A(GA.poolGlobal));
            if (!pool || !ptrReadable4(pool)) return;
            void** vt = *(void***)(uintptr_t)pool;
            typedef void* (__thiscall *fn_alloc)(void*, uint32_t, uint32_t);
            void* mem = ((fn_alloc)vt[5])((void*)(uintptr_t)pool, units[i].size, 0x10);
            if (!mem) { logf("ensureSplitHud: alloc failed %s size=%x", units[i].name, units[i].size); continue; }
            if (units[i].hasParent) {
                typedef void (__thiscall *fn_hudCtor)(void*, void*);
                ((fn_hudCtor)A(units[i].ctor))(mem, (void*)(uintptr_t)p1);
            } else {
                ((fn_vfunc)A(units[i].ctor))(mem);
            }
            *(uint32_t*)(uintptr_t)(p1 + units[i].off) = (uint32_t)(uintptr_t)mem;
            if (gm) reg((void*)(uintptr_t)gm, 0x1a, mem);
            logf("ensureSplitHud: created %s obj=%p (p1+%03x)", units[i].name, mem, units[i].off);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            logf("ensureSplitHud: exception creating %s", units[i].name);
        }
    }
}

// HUD repair after stage resets: both player slots must have live, registered HUD objects (uIdCockpit00
// et al.). Stage resets swap/recreate player controllers and characters; the old HUD objects can be
// freed or stay detached from the new slot, leaving both screens without HUD until a full restart.
static void repairSplitHud(uint32_t p0, uint32_t p1, const char* why) {
    if (!g_splitScreen) return;
    ensureSplitHud(p0);
    ensureSplitHud(p1);
    if (g_hudRepairPending) {
        g_hudRepairPending = 0;
        g_hudState[0] = g_hudState[1] = -1;
        logf("hud repair (%s): p0=%08x hud=%08x/%08x/%08x/%08x p1=%08x hud=%08x/%08x/%08x/%08x",
             why, p0, readU32Safe(p0 + 0x16c), readU32Safe(p0 + 0x170), readU32Safe(p0 + 0x174), readU32Safe(p0 + 0x178),
             p1, readU32Safe(p1 + 0x16c), readU32Safe(p1 + 0x170), readU32Safe(p1 + 0x174), readU32Safe(p1 + 0x178));
    }
}

// Create only the camera for player slot 1 (same as sPlayerMgr::createUnits local branch, minus HUD objects).
static void createCameraForP2(void* p1, int idx) {
    void* pool = *(void**)(A(GA.poolGlobal));
    if (!pool) return;
    void** vt = *(void***)pool;
    typedef void* (__thiscall *fn_alloc)(void*, uint32_t, uint32_t);
    void* mem = ((fn_alloc)vt[5])(pool, 0xa70, 0x10);
    if (!mem) { logf("createCameraForP2: alloc failed"); return; }
    typedef void* (__thiscall *fn_camCtor)(void*, int);
    void* cam = ((fn_camCtor)A(GA.camCtor))(mem, idx);
    if (!cam) { logf("createCameraForP2: ctor failed"); return; }
    *(uint32_t*)((uint8_t*)p1 + 0x164) = (uint32_t)cam;
    // The camera controller init (0x616980) reads the player's viewport index at p+0xb8 to bind the
    // render camera it creates (cam+0x40) to a viewport, so set it before init in split-screen mode.
    if (g_splitScreen) {
        __try { *(uint8_t*)((uint8_t*)p1 + 0xb8) = (uint8_t)splitVpForSlot(idx); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    ((fn_vfunc)A(GA.camInit))(cam);
    *(uint32_t*)((uint8_t*)cam + 0x3c0) = 1;
    void* gm = *(void**)(A(GA.regGlobal));
    typedef void (__thiscall *fn_reg)(void*, int, void*);
    ((fn_reg)A(GA.regFunc))(gm, 8, cam);
    logf("createCameraForP2: cam=%p", cam);
}

typedef void* (__cdecl *fn_getPlayer)(int idx);
static fn_getPlayer orig_getPlayerA = nullptr;
static fn_getPlayer orig_getPlayerB = nullptr;
static void* getP2orOrig(fn_getPlayer orig, int idx) {
    if (g_activated && idx == 1) {
        uint32_t am = *(uint32_t*)(A(GA.areaMgrGlobal));
        if (am) {
            uint32_t p1 = *(uint32_t*)(am + 0x34);
            if (p1 && (*(uint16_t*)(p1 + 8) & 1)) return (void*)p1;
        }
    }
    return orig(idx);
}
// Weapon shot origin/aim helper 0x7bd5e0 computes the shot start point and transforms it with the
// LOCAL player's camera via a hardcoded `push 0; call 0x95cd30` (player 0). For P2's weapon (owner ==
// P2 char) that used P1's camera/aim, so P2's bullets left in the wrong place/direction and never hit
// what P2 aimed at (P2 appeared not to affect the world). hkShotOrigin records the weapon passed to
// 0x7bd5e0; hkGetPlayerA swaps slot 0 -> slot 1 only for that specific call site (return address
// 0x7bd69b) when the weapon's owner (+0x1a14) is P2's current character.
static uint32_t g_shotOriginWeapon = 0;
typedef void (__fastcall *fn_shotOrigin)(void* self, void* edx, void* outVec);
static fn_shotOrigin orig_shotOrigin = nullptr;
static void __fastcall hkShotOrigin(void* self, void* edx, void* outVec) {
    (void)edx;
    g_shotOriginWeapon = (uint32_t)(uintptr_t)self;
    markShotFromWeapon(self);
    orig_shotOrigin(self, nullptr, outVec);
}
static int g_shotCamSwapLogs = 0;
// NOTE: the return address must be read in the hooked function itself (hkGetPlayerA/B); calling
// _ReturnAddress() inside this helper would return hkGetPlayerA's own call site instead of the
// original caller (0x7bd69b), which silently disabled the redirect and left P2 shooting with P1's camera.
static bool shotOriginCallForP2(void* retAddr) {
    if (!g_splitScreen || !g_activated) return false;
    if ((uint32_t)(uintptr_t)retAddr != (uint32_t)A(0x7bd69b)) return false;
    uint32_t wp = g_shotOriginWeapon;
    if (!wp || !ptrReadable4(wp + 0x1a14)) return false;
    uint32_t owner = readU32Safe(wp + 0x1a14);
    if (!owner) return false;
    uint32_t cur1 = 0;
    __try {
        uint32_t am = *(uint32_t*)(A(GA.areaMgrGlobal));
        uint32_t p1 = (am && ptrReadable4(am + 0x34)) ? *(uint32_t*)(uintptr_t)(am + 0x34) : 0;
        uint32_t ctrl1 = (p1 && ptrReadable4(p1 + 0x160)) ? *(uint32_t*)(uintptr_t)(p1 + 0x160) : 0;
        cur1 = (ctrl1 && ptrReadable4(ctrl1 + 0x30)) ? *(uint32_t*)(uintptr_t)(ctrl1 + 0x30) : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { cur1 = 0; }
    if (owner == g_char1 || (cur1 && owner == cur1)) {
        if (g_shotCamSwapLogs < 10) { g_shotCamSwapLogs++; logf("split shot origin: P2 weapon=%08x owner=%08x -> using P2 player/camera", wp, owner); }
        return true;
    }
    return false;
}
// NOTE: blanket-redirecting every 0x95cd30(0) call during ctrl1's update to P2 (g_activeCtrl
// experiment) mixed P1/P2 state and crashed; keep the lookup hook narrow.
// P2 action inputs: each controller (ctrl0 for P1, ctrl1 for P2) owns an embedded "input command"
// container at ctrl+0x2a8 (vtable 0xbf6ce8, count at +8, 16 command object pointers at +0xc).
// Every command object is updated via vtable slot 0x20 -> 0x958570; its helper methods
// (0x958660 A-press latch, 0x958710, 0x959250, ..., 0x95aa30, 0x9587b0, 0x9588e0, 0x958ed0) all
// hardcode `push 0; call 0x95cd30`, so P2's command objects read P1's pad (P1 A made P2 jump; P2
// A/RB did nothing). We track the command object being updated and redirect only the hardcoded
// lookups inside the command-object code range to P2 when the object belongs to ctrl1's list.
// No button remaps are applied: pad 0 feeds P1 and pad 1 feeds P2 with the native button layout.
static volatile uint32_t g_curCmdObj = 0;
static bool cmdBelongsToP2(uint32_t obj) {
    if (!g_splitScreen || !g_activated || !obj || !g_ctrl1) return false;
    uint32_t cont = readU32Safe(g_ctrl1 + 0x2a8);
    if (!cont || readU32Safe(cont) != 0xbf6ce8u) return false;
    uint32_t cnt = readU32Safe(cont + 8);
    if (cnt > 32) cnt = 32;
    for (uint32_t i = 0; i < cnt; i++) if (readU32Safe(cont + 0xc + i * 4) == obj) return true;
    return false;
}
static bool cmdLookupForP2(void* ra) {
    if (!g_curCmdObj) return false;
    uint32_t r = (uint32_t)(uintptr_t)ra;
    if (r < 0x958400u || r >= 0x95b200u) return false;
    return cmdBelongsToP2(g_curCmdObj);
}
static void* __cdecl hkGetPlayerA(int idx) {
    void* ra = _ReturnAddress();
    if (idx == 0 && shotOriginCallForP2(ra)) return getP2orOrig(orig_getPlayerA, 1);
    if (idx == 0 && cmdLookupForP2(ra)) return getP2orOrig(orig_getPlayerA, 1);
    return getP2orOrig(orig_getPlayerA, idx);
}
static void* __cdecl hkGetPlayerB(int idx) {
    void* ra = _ReturnAddress();
    if (idx == 0 && shotOriginCallForP2(ra)) return getP2orOrig(orig_getPlayerB, 1);
    if (idx == 0 && cmdLookupForP2(ra)) return getP2orOrig(orig_getPlayerB, 1);
    return getP2orOrig(orig_getPlayerB, idx);
}
typedef uint8_t (__fastcall *fn_cmdUpdate)(void* self, void* edx);
static fn_cmdUpdate orig_cmdUpdate = nullptr;
static uint8_t __fastcall hkCmdUpdate(void* self, void* edx) {
    (void)edx;
    uint32_t prev = g_curCmdObj; g_curCmdObj = (uint32_t)(uintptr_t)self;
    uint8_t r = orig_cmdUpdate(self, nullptr);
    g_curCmdObj = prev; return r;
}

static void sendLocalPad(void* plpad) {
    if (g_sock == INVALID_SOCKET) return;
    Pkt p; memset(&p, 0, sizeof(p));
    p.magic = PKT_MAGIC; p.seq = ++g_txSeq; p.sender = g_senderId;
    uint8_t* b = (uint8_t*)plpad;
    p.lx = *(int32_t*)(b + 0x1c); p.ly = *(int32_t*)(b + 0x20);
    p.rx = *(int32_t*)(b + 0x24); p.ry = *(int32_t*)(b + 0x28);
    for (int i = 0; i < 5; i++) p.m[i] = *(uint32_t*)(b + 0x08 + i * 4);
    p.flags = g_localDown ? 1u : 0u;
    p.reviveSeq = g_reviveSeq;
    p.ckptSeq = g_ckptCounter;
    if (g_localDown) { p.lx = p.ly = p.rx = p.ry = 0; memset(p.m, 0, sizeof(p.m)); }
    EnterCriticalSection(&g_netCs);
    g_localPkt = p;
    InterlockedExchange(&g_haveLocal, 1);
    LeaveCriticalSection(&g_netCs);
    for (int i = 0; i < g_npeers; i++) {
        int r = sendto(g_sock, (char*)&p, sizeof(p), 0, (sockaddr*)&g_peers[i], sizeof(sockaddr_in));
        g_lastSendRet = r; g_lastSendErr = (r < 0) ? WSAGetLastError() : 0;
    }
}

typedef void (__fastcall *fn_readPad)(void* self, void* edx);
static fn_readPad orig_readPad = nullptr;
// RB -> evade roll: the game's roll input is LSB held + A pressed (live pad capture: LSB+A frame has
// m0=0x10000022, m1=m3=m4=0x10000002, next frames m0 kept and m1/m3/m4 cleared). RB natively is a
// 90-degree turn, so replace RB with that exact LSB+A combo on each pad separately (pad0 -> P1,
// pad1 -> P2 in split). Nothing else is remapped: all other buttons pass through natively.
static uint32_t g_prevLocalRb = 0;
static uint32_t g_prevLocalRb1 = 0;
static DWORD g_lastPadPollMs[2] = { 0, 0 };
static void splitFillPadEntry(uint32_t pad, int idx) {
    typedef void (__fastcall *fn_copyPad)(void* pad, void* edx, int entryIdx, int devIdx);
    ((fn_copyPad)A(0x5ebe50))((void*)pad, nullptr, idx, idx);
}
static void applyRbSideJump(void* self, uint32_t* prevRb) {
    uint32_t* m = (uint32_t*)((uint8_t*)self + 0x08);
    const uint32_t RB = 0x00010000u;      // m0 RB bit (live probe: A=0x10000002, LSB=0x20, RB=0x10000)
    const uint32_t A_BIT = 0x10000002u;
    const uint32_t LSB_BIT = 0x00000020u;
    uint32_t rb = (m[0] & RB) ? 1u : 0u;
    for (int i = 0; i < 5; i++) m[i] &= ~RB;   // disable native RB (turn 90) everywhere
    if (rb) {
        m[0] |= A_BIT | LSB_BIT;                // hold LSB + A while RB is held
        if (!*prevRb) {
            // press frame: same masks as a real LSB-held + A-pressed frame (m1=m3=m4=0x10000002)
            m[1] |= A_BIT; m[3] |= A_BIT; m[4] |= A_BIT;
        }
    }
    *prevRb = rb;
}
static void applyLocalRbSideJump(void* self) { applyRbSideJump(self, &g_prevLocalRb); }

// Split-screen: fill pad entry 1 (P2) from the engine's own device snapshot for physical device 1.
// 0x5ebe50(pad, edx, entryIdx, devIdx) copies raw 0x2c bytes from pad+0x194+devIdx*0x2c8 into the
// entry and derives the 6 button masks with 0x5e7dd0 - exactly what the engine does for entry 0.
static void splitFillEntry1(uint32_t pad) {
    uint8_t* d0 = (uint8_t*)(uintptr_t)(pad + 0x2c);
    uint8_t* d1 = (uint8_t*)(uintptr_t)(pad + 0x2c + 0x2c8);
    if (g_splitPadLogs < 12) {
        uint32_t now = GetTickCount();
        if (now - g_splitPadLogLast >= 1000) {
            g_splitPadLogLast = now; g_splitPadLogs++;
            uint32_t xi0 = 999, xi1 = 999; uint16_t wb0 = 0, wb1 = 0; int16_t lx0 = 0, ly0 = 0, lx1 = 0, ly1 = 0;
            if (orig_XInputGetState) {
                uint8_t st[16];
                memset(st, 0, 16);
                xi0 = orig_XInputGetState(0, st); wb0 = *(uint16_t*)(st + 4); lx0 = *(int16_t*)(st + 8); ly0 = *(int16_t*)(st + 10);
                memset(st, 0, 16);
                xi1 = orig_XInputGetState(1, st); wb1 = *(uint16_t*)(st + 4); lx1 = *(int16_t*)(st + 8); ly1 = *(int16_t*)(st + 10);
            }
            logf("split pad: dev0[act=%u slot=%u type=%u raw=%08x lx=%d ly=%d] dev1[act=%u slot=%u type=%u raw=%08x lx=%d ly=%d] xi0=%u wb=%04x (%d,%d) xi1=%u wb=%04x (%d,%d)",
                 d0[4], d0[0x10], d0[7], *(uint32_t*)(d0 + 0x168), *(int32_t*)(d0 + 0x188), *(int32_t*)(d0 + 0x18c),
                 d1[4], d1[0x10], d1[7], *(uint32_t*)(d1 + 0x168), *(int32_t*)(d1 + 0x188), *(int32_t*)(d1 + 0x18c),
                 xi0, wb0, lx0, ly0, xi1, wb1, lx1, ly1);
        }
    }
    typedef void (__fastcall *fn_copyPad)(void* pad, void* edx, int entryIdx, int devIdx);
    ((fn_copyPad)A(0x5ebe50))((void*)pad, nullptr, 1, 1);
}

static volatile int g_viewPressP1 = 0, g_viewPressP2 = 0; // View/Select (pad mask bit 0x80000000) edge latched in readPad
static void __fastcall hkReadPadImpl(void* self, void* edx) {
    if (g_activated && g_ctrl1) {
        uint32_t idx = *(uint32_t*)((uint8_t*)self + 4);
        if (idx == 1 && g_splitScreen) {
            uint32_t pad = *(uint32_t*)(A(GA.padGlobal));
            if (pad) splitFillEntry1(pad);
        } else if (idx == 0 && g_splitScreen && (splitCutsceneActive() || splitMenuActive())) {
            // Hint/pause/result screens run outside the normal character update loop; refresh pad
            // entry 0 from device 0 the same way splitFillEntry1 refreshes entry 1 for P2.
            uint32_t pad = *(uint32_t*)(A(GA.padGlobal));
            if (pad) splitFillPadEntry(pad, 0);
        } else if (idx == 1) {
            uint32_t pad = *(uint32_t*)(A(GA.padGlobal));
            if (pad) {
                uint8_t* e = (uint8_t*)(pad + 0x5d8 + 0x48); // pad entry 1
                Pkt src; memset(&src, 0, sizeof(src)); int ok = 0;
                if (g_testLoopback) {
                    EnterCriticalSection(&g_netCs);
                    if (g_haveLocal) { src = g_localPkt; ok = 1; }
                    LeaveCriticalSection(&g_netCs);
                } else {
                    EnterCriticalSection(&g_netCs);
                    if (g_haveRemote && (GetTickCount() - g_lastRxTick) < 1000) { src = g_remotePkt; ok = 1; }
                    LeaveCriticalSection(&g_netCs);
                }
                if (ok && !g_testLoopback) {
                    if (!g_linkShown) {
                        g_linkShown = 1;
                        logf("LINKED OK: peer=%08x", g_lastPeer);
                        toast("LP1 CO-OP: LINKED OK", 4000);
                    }
                    g_remoteDown = (src.flags & 1u) ? 1 : 0;
                    if (src.reviveSeq != g_peerReviveSeq) {
                        g_peerReviveSeq = src.reviveSeq;
                        if (src.reviveSeq != 0) g_peerRevivePending = 1;
                    }
                    if (src.ckptSeq != g_peerCkptSeq) {
                        if (src.ckptSeq > g_peerCkptSeq) g_ckptPending++;
                        g_peerCkptSeq = src.ckptSeq;
                    }
                }
                int neutral = !ok || g_remoteDown || (ok && (src.flags & 1u)) || g_cutNeutralRemote;
                // raw sticks -> readPad computes normalised vectors
                *(int32_t*)(e + 0x20) = neutral ? 0 : src.lx;
                *(int32_t*)(e + 0x24) = neutral ? 0 : src.ly;
                *(int32_t*)(e + 0x18) = neutral ? 0 : src.rx;
                *(int32_t*)(e + 0x1c) = neutral ? 0 : src.ry;
                // derived game button masks -> PlPad+0x08,0x0c,0x10,0x14,0x18
                *(uint32_t*)(e + 0x2c) = neutral ? 0 : src.m[0];
                *(uint32_t*)(e + 0x34) = neutral ? 0 : src.m[1];
                *(uint32_t*)(e + 0x38) = neutral ? 0 : src.m[2];
                *(uint32_t*)(e + 0x40) = neutral ? 0 : src.m[3];
                *(uint32_t*)(e + 0x3c) = neutral ? 0 : src.m[4];
            }
        }
    }
    orig_readPad(self, nullptr);
    if (g_activated) {
        uint32_t idx = *(uint32_t*)((uint8_t*)self + 4);
        // During cutscenes and full-screen menus/hints/result screens the engine UI often polls only
        // one player's pad and the normal per-character input loop is paused. Make sure both pads are
        // polled and merge both controllers' button masks into both players so either gamepad can
        // advance/dismiss the screen (A on P1 or P2). Mask array in PlPad = self+0x08..+0x18
        // (cPlayer+0xc8..+0xd8); the old cutscene list skipped +0xcc and touched +0xdc instead.
        if (g_splitScreen && (splitCutsceneActive() || splitMenuActive())) {
            uint32_t am2 = readU32Safe(A(GA.areaMgrGlobal));
            uint32_t q0 = am2 ? readU32Safe(am2 + 0x30) : 0;
            uint32_t q1 = am2 ? readU32Safe(am2 + 0x34) : 0;
            uint32_t pg = readU32Safe(A(GA.padGlobal));
            DWORD now = GetTickCount();
            if (idx <= 1) g_lastPadPollMs[idx] = now;
            uint32_t pl[2] = { q0, q1 };
            for (int s = 0; s < 2; s++) {
                if (!pl[s] || !pg) continue;
                void* other = (void*)(uintptr_t)(pl[s] + 0xc0);
                if (other == self) continue;
                if ((DWORD)(now - g_lastPadPollMs[s]) <= 8u) continue;
                splitFillPadEntry(pg, s);
                orig_readPad(other, nullptr);
                g_lastPadPollMs[s] = now;
            }
            if (q0 && q1) {
                static const uint32_t kMaskOff[5] = { 0xc8, 0xcc, 0xd0, 0xd4, 0xd8 };
                for (int i = 0; i < 5; i++) {
                    uint32_t a = readU32Safe(q0 + kMaskOff[i]);
                    uint32_t b = readU32Safe(q1 + kMaskOff[i]);
                    uint32_t u = a | b;
                    if (u != a) { __try { *(uint32_t*)(uintptr_t)(q0 + kMaskOff[i]) = u; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
                    if (u != b) { __try { *(uint32_t*)(uintptr_t)(q1 + kMaskOff[i]) = u; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
                }
            }
            // The hint/help screen (uIdHint) reads padGlobal entry1 button fields directly:
            // 0x8e3384 `test [padGlobal+0x628], 0x4000` (0x628 = entry1(0x620)+0x08, A bit 0x4000).
            // Entry0 is filled from physical pad 0 by splitFillPadEntry, entry1 from pad 1 by
            // splitFillEntry1. Union both entries' raw button dwords (+0x00..+0x14) and derived masks
            // (+0x2c..+0x40) so either controller's buttons appear in both slots.
            if (pg) {
                static const uint32_t kEntryBtnOff[12] = { 0x00, 0x04, 0x08, 0x0c, 0x10, 0x14, 0x2c, 0x30, 0x34, 0x38, 0x3c, 0x40 };
                for (int i = 0; i < 12; i++) {
                    uint32_t off = kEntryBtnOff[i];
                    uint32_t a = readU32Safe(pg + 0x5d8 + off);
                    uint32_t b = readU32Safe(pg + 0x620 + off);
                    uint32_t u = a | b;
                    if (u != a) { __try { *(uint32_t*)(uintptr_t)(pg + 0x5d8 + off) = u; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
                    if (u != b) { __try { *(uint32_t*)(uintptr_t)(pg + 0x620 + off) = u; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
                }
            }
        }
        // View/Select button = bit 0x80000000 in masks 0/1/3/4 (verified with live pad trace:
        // XInput Back 0x20 -> masks m0=m1=m3=m4=0x80000000). In split mode repurpose it: consume
        // the bit so the engine never opens the PDA (old clearDeadRefs branch at 0x95e1da), and
        // latch a flag for tick() to copy P1's weapon loadout to P2.
        if (g_splitScreen && idx <= 1) {
            uint32_t* m = (uint32_t*)((uint8_t*)self + 0x08);
            if (m[0] & 0x80000000u) {
                if (idx == 0) g_viewPressP1 = 1; else g_viewPressP2 = 1;
                for (int i = 0; i < 5; i++) m[i] &= ~0x80000000u;
            }
        }
        if (idx == 0) {
            uint8_t* b = (uint8_t*)self;
            if (!g_localDown) applyLocalRbSideJump(self); else g_prevLocalRb = 0;
            if (g_injectPadFrames > 0 && g_cutLeaderId != g_senderId) {
                // mirror the leader's pressed buttons during cutscene so skip propagates to us
                for (int i = 0; i < 5; i++) *(uint32_t*)(b + 0x08 + i * 4) |= g_peerCutPad[i];
            }
            if (g_localDown) {
                // downed local player: stop controlling our character while spectating
                memset(b + 0x08, 0, 0x14); // button masks
                memset(b + 0x1c, 0, 0x10); // raw sticks
                memset(b + 0x30, 0, 0x20); // normalised stick vectors
            }
            if (g_ctrl1 && !g_splitScreen) sendLocalPad(self); // send post-remap local pad to peer
        } else if (idx == 1 && g_splitScreen) {
            applyRbSideJump(self, &g_prevLocalRb1); // local P2: same RB -> roll remap
        }
    } else {
        g_prevLocalRb = 0;
        g_prevLocalRb1 = 0;
    }
}

// Naked hook wrapper: the engine's caller (clearDeadRefs 0x95e0e0) expects ecx == self (the PlPad
// pointer) when readPad returns; the original 0x95d600 leaves ecx=self. The C++ impl's stack-cookie
// epilogue clobbers ecx after any inline-asm restore, so restore ecx here after the call with no
// compiler-generated code after it. Without this, opening the PDA/message object crashed at 0x95e1da.
extern "C" void (__fastcall *g_readPadImplPtr)(void*, void*) = hkReadPadImpl;
extern "C" __declspec(naked) void __fastcall hkReadPad(void* self, void* edx) {
    __asm {
        push ecx
        push edx
        call dword ptr [g_readPadImplPtr]
        pop edx
        pop ecx
        ret
    }
}

// ---------------- P2 void-fall protection (last-grounded rescue + host/client sync) ----------------
// "Void" = falling through the stage / endless drop / NaN transform. Each character keeps a "last
// known grounded position"; when it drops far below that and keeps falling, it is moved back to a
// real grounded spot (never to a blind +offset next to the teammate like the old leash, which could
// itself land in geometry or off the map). The client's P2 is authoritative for P2's position: every
// rescue on the client sends the resulting transform block to the host so the P2 puppet matches, and
// a host puppet that falls into the void asks the client to rescue/sync the real P2.
static volatile int g_voidLogs = 0;
struct VoidGuard {
    uint32_t ch;
    bool hasPrev, hasGood;
    float prev[3], good[3];
    int fallFrames;
    int stableFrames;
    uint32_t lastRescueMs;
    float apexCur;             // highest height above `good` during the current airborne phase
    bool skipApex;             // drop from a rescue teleport must not be measured as a jump
    // Rescue validation: after a rescue teleport the character is dropped from above `rescueTarget`.
    // It is only accepted as a real rescue once it lands; if it falls below the target first, the
    // ground source it came from is bogus and gets dropped.
    bool rescueArmed;
    float rescueTarget[3];
    int rescueSourceIdx;       // 0/1 = guard whose `good` was used, -1 = none
};
static VoidGuard g_vg[2];
static bool g_p2ReqPending = false;
static uint32_t g_p2ReqFirstMs = 0, g_p2ReqLastMs = 0;
// Highest jump apex observed above grounded level (learned from real jumps on either character).
// Used as the drop-in height when P2 is recalled/teleported: spawn above the ground target and let
// gravity land him on the surface instead of placing the capsule inside the floor/world geometry.
static int g_apexLogs = 0;
static float rescueLift() {
    float lift = g_obsApex;
    if (lift < 150.0f) lift = 150.0f;
    if (lift > 700.0f) lift = 700.0f;
    return lift + 40.0f;
}

static bool finitePos3(const float* p) {
    return p[0] == p[0] && p[1] == p[1] && p[2] == p[2] &&
           p[0] > -1.0e7f && p[0] < 1.0e7f && p[1] > -1.0e7f && p[1] < 1.0e7f && p[2] > -1.0e7f && p[2] < 1.0e7f;
}
static bool readCharPos(uint32_t ch, float out[3]) {
    if (!ch) return false;
    __try {
        const float* p = (const float*)(uintptr_t)(ch + 0x30);
        out[0] = p[0]; out[1] = p[1]; out[2] = p[2];
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void vgForget(VoidGuard& g, uint32_t ch) {
    memset(&g, 0, sizeof(g));
    g.ch = ch;
    g.lastRescueMs = 0;
    g_p2ReqPending = false;
}
static void vgSnap(VoidGuard& g, uint32_t ch, const float p[3]) {
    if (g.ch != ch) vgForget(g, ch);
    g.hasPrev = true; g.prev[0] = p[0]; g.prev[1] = p[1]; g.prev[2] = p[2];
    g.stableFrames = 0; g.fallFrames = 0; g.apexCur = 0.0f; g.skipApex = false;
    g.rescueArmed = false; g.rescueSourceIdx = -1;
    // Cinematic/scripted placements are never trusted as ground; ground is re-learned after landing.
    g.hasGood = false;
}
static void resetVoidGuards() {
    memset(g_vg, 0, sizeof(g_vg));
    g_p2ReqPending = false;
}
// Update per-character fall tracking; returns true when the character is judged to be in the void.
// `allowGood` = the position stream is locally simulated, so vertical stillness proves ground. For the
// client's host-P1 mirror it is only true while the host PosMsg reports P1 grounded on solid ground.
static bool updateVoidGuard(VoidGuard& g, uint32_t ch, const float* teamPos, bool teamGrounded, bool aggressive, bool allowGood, const char** why) {
    if (g.ch != ch) vgForget(g, ch);
    float p[3];
    if (!readCharPos(ch, p)) return false;
    if (!finitePos3(p)) { if (why) *why = "non-finite"; return true; }
    if (!g.hasPrev) { g.hasPrev = true; g.prev[0] = p[0]; g.prev[1] = p[1]; g.prev[2] = p[2]; return false; }
    float dx = p[0] - g.prev[0], dy = p[1] - g.prev[1], dz = p[2] - g.prev[2];
    bool teleportJump = (dx * dx + dz * dz) > (150.0f * 150.0f) || dy > 200.0f || dy < -1200.0f;
    if (teleportJump) {
        // Teleports (rescues, PosMsg wraps, stage changes) and huge drops are never ground samples nor
        // falls: resync to the new spot, forget the old ground so nothing stale is trusted as a target.
        g.prev[0] = p[0]; g.prev[1] = p[1]; g.prev[2] = p[2];
        g.hasGood = false;
        g.stableFrames = 0; g.fallFrames = 0; g.apexCur = 0.0f; g.skipApex = false;
        g.rescueArmed = false; g.rescueSourceIdx = -1;
        return false;
    }
    // Rescue landing validation: falling below the target means the target ground does not exist.
    if (g.rescueArmed && p[1] < g.rescueTarget[1] - 250.0f) {
        int si = g.rescueSourceIdx;
        if (si >= 0 && si < 2) {
            VoidGuard& src = g_vg[si];
            float gy = src.good[1] - g.rescueTarget[1];
            if (src.hasGood && gy > -2.0f && gy < 2.0f) {
                src.hasGood = false;
                if (g_voidLogs < 80) {
                    g_voidLogs++;
                    logf("void rescue failed: ch=%08x fell below target (%.0f,%.0f,%.0f) -> dropped bad ground of guard %d", ch, g.rescueTarget[0], g.rescueTarget[1], g.rescueTarget[2], si);
                }
            }
        }
        g.rescueArmed = false; g.rescueSourceIdx = -1;
    }
    // Learn the jump apex: highest y reached above the last grounded y while airborne (not teleports,
    // not the forced drop after a rescue).
    float hAbove = g.hasGood ? (p[1] - g.good[1]) : 0.0f;
    if (g.hasGood && !g.skipApex && hAbove > g.apexCur && hAbove < 1500.0f) g.apexCur = hAbove;
    // Grounded sample: ~no vertical movement for 12 consecutive frames (was 3, which accepted mid-air
    // jump apexes during hitches as "ground" and poisoned the rescue target). Only the locally
    // simulated character (allowGood) may establish ground.
    if (allowGood && dy > -1.5f && dy < 1.5f) {
        g.stableFrames++;
        if (g.stableFrames >= VG_GOOD_FRAMES) {
            if (g.stableFrames == VG_GOOD_FRAMES) {
                if (!g.skipApex && g.apexCur > 40.0f && g.apexCur > g_obsApex) {
                    float old = g_obsApex;
                    g_obsApex = g.apexCur;
                    if (g_obsApex > old + 10.0f && g_apexLogs < 30) {
                        g_apexLogs++;
                        logf("jump apex observed: %.0f above ground (max=%.0f, role=%s)", g.apexCur, g_obsApex, isHostRole() ? "host" : "client");
                    }
                }
                g.apexCur = 0.0f;
                g.skipApex = false;
                g.rescueArmed = false; g.rescueSourceIdx = -1; // rescue landed
            }
            g.hasGood = true; g.good[0] = p[0]; g.good[1] = p[1]; g.good[2] = p[2];
        }
    } else {
        g.stableFrames = 0;
    }
    // Consecutive falling frames: y strictly decreasing; any rising/landing resets.
    if (dy < -1.5f) g.fallFrames++;
    else if (dy >= -0.5f) g.fallFrames = 0;
    bool inVoid = false;
    const char* w = nullptr;
    float belowGood = g.hasGood ? (g.good[1] - p[1]) : 0.0f;
    // LP1 levels have deep legitimate drops between rooms (e.g. Mission area around x=21000,z=1100
    // drops ~4700 units from y=3909 to y=-777 in ~2 s). The old thresholds (60 frames / 1100 units
    // for P2, 90 frames / 2500 for P1) yanked both players back to the previous room right as they
    // fell into the next area. Only treat a fall as void when it is far deeper and long enough that
    // no normal room transition can match it.
    float minFall = aggressive ? 300.0f : 360.0f;     // 5-6 s of continuous falling
    float minDrop = aggressive ? 8000.0f : 12000.0f;  // units below last solid ground
    float deepDrop = aggressive ? 18000.0f : 24000.0f;
    float teamDrop = aggressive ? 10000.0f : 12000.0f;
    float minTeamFall = aggressive ? 240.0f : 300.0f;
    if (g.hasGood && belowGood > deepDrop) { inVoid = true; w = "deep-below-ground"; }
    else if (g.hasGood && belowGood > minDrop && (float)g.fallFrames >= minFall) { inVoid = true; w = "sustained-fall-below-ground"; }
    else if (!g.hasGood && !g.rescueArmed && g.fallFrames >= 360) { inVoid = true; w = "no-ground-falling"; }
    if (!inVoid && teamPos && teamGrounded && finitePos3(teamPos)) {
        float dt = teamPos[1] - p[1];
        if (dt > teamDrop && (float)g.fallFrames >= minTeamFall) { inVoid = true; w = "falling-below-teammate"; }
    }
    g.prev[0] = p[0]; g.prev[1] = p[1]; g.prev[2] = p[2];
    if (inVoid && why) *why = w;
    return inVoid;
}
static void sendRescueMsg(uint32_t kind, const unsigned char* block, const float* pos) {
    if (g_sock == INVALID_SOCKET || g_npeers <= 0) return;
    RescueMsg m;
    memset(&m, 0, sizeof(m));
    m.magic = RESCUE_MAGIC; m.sender = g_senderId; m.seq = ++g_rescueTxSeq; m.kind = kind;
    if (pos) { m.pos[0] = pos[0]; m.pos[1] = pos[1]; m.pos[2] = pos[2]; }
    if (block) memcpy(m.block, block, RESCUE_BLOCK);
    sendReliableToPeer(&m, (int)sizeof(m));
}
// Teleport ch to a safe grounded spot (prefer own last grounded pos unless preferTeam, then teammate's
// last grounded pos) using the grounded teammate's transform block as the orientation/velocity base.
// Returns the written block so it can be mirrored to the other process's P2 copy.
static bool rescueCharLocal(uint32_t ch, uint32_t teamCh, bool preferTeam, const char* reason,
                            unsigned char outBlock[RESCUE_BLOCK], float outPos[3]) {
    if (!ch) return false;
    int selfIdx = (g_vg[0].ch == ch) ? 0 : 1;
    VoidGuard& gs = g_vg[selfIdx];
    VoidGuard& gt = g_vg[1 - selfIdx];
    float tp[3] = {0, 0, 0}; bool haveTp = false;
    if (teamCh) { float q[3]; if (readCharPos(teamCh, q) && finitePos3(q)) { tp[0] = q[0]; tp[1] = q[1]; tp[2] = q[2]; haveTp = true; } }
    bool ownGood = gs.hasGood && finitePos3(gs.good) && gs.ch == ch;
    // Team ground is only usable when the teammate is verified standing on solid ground. On the client,
    // the teammate is the host-P1 mirror: trust it only while the host PosMsg says P1 is grounded.
    bool teamGood = (teamCh && gt.ch == teamCh && gt.hasGood && finitePos3(gt.good) && gt.stableFrames >= VG_GOOD_FRAMES);
    if (teamGood && !isHostRole() && (1 - selfIdx) == 1) {
        uint32_t now = GetTickCount();
        if (g_p1GroundedMs == 0 || (now - (uint32_t)g_p1GroundedMs) > 500) teamGood = false;
    }
    float target[3] = {0, 0, 0}; bool ok = false; const char* src = "?"; int srcIdx = -1;
    // Only real ground points are candidates: never the teammate's live mid-air position (team-pos).
    if (preferTeam) {
        if (teamGood) { target[0] = gt.good[0] + 30.0f; target[1] = gt.good[1]; target[2] = gt.good[2]; ok = true; src = "team-good"; srcIdx = 1 - selfIdx; }
        else if (ownGood) { target[0] = gs.good[0]; target[1] = gs.good[1]; target[2] = gs.good[2]; ok = true; src = "own-good"; srcIdx = selfIdx; }
    } else {
        if (ownGood) { target[0] = gs.good[0]; target[1] = gs.good[1]; target[2] = gs.good[2]; ok = true; src = "own-good"; srcIdx = selfIdx; }
        else if (teamGood) { target[0] = gt.good[0] + 30.0f; target[1] = gt.good[1]; target[2] = gt.good[2]; ok = true; src = "team-good"; srcIdx = 1 - selfIdx; }
    }
    if (!ok) return false;
    // Drop in from the observed jump apex height so the character lands on the surface via normal
    // downward collision instead of being placed at floor level (which can clip through the world).
    float lift = rescueLift();
    float spawn[3] = { target[0], target[1] + lift, target[2] };
    unsigned char block[RESCUE_BLOCK];
    __try {
        uint32_t base = (haveTp && teamCh && teamCh != ch) ? teamCh : ch;
        memcpy(block, (void*)(uintptr_t)(base + 0x30), RESCUE_BLOCK);
        float* bp = (float*)block; // block mirrors char+0x30: position is the first 3 floats
        bp[0] = spawn[0]; bp[1] = spawn[1]; bp[2] = spawn[2];
        memcpy((void*)(uintptr_t)(ch + 0x30), block, RESCUE_BLOCK);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    vgForget(gs, ch);
    gs.hasPrev = true; gs.prev[0] = spawn[0]; gs.prev[1] = spawn[1]; gs.prev[2] = spawn[2];
    // Do NOT mark the target as good here: the rescue is only trusted after the character actually
    // lands (12 stable frames) and fails if it falls below the target first.
    gs.hasGood = false;
    gs.rescueArmed = true;
    gs.rescueTarget[0] = target[0]; gs.rescueTarget[1] = target[1]; gs.rescueTarget[2] = target[2];
    gs.rescueSourceIdx = srcIdx;
    gs.skipApex = true;
    gs.lastRescueMs = GetTickCount();
    if (outBlock) memcpy(outBlock, block, RESCUE_BLOCK);
    if (outPos) { outPos[0] = target[0]; outPos[1] = target[1]; outPos[2] = target[2]; }
    if (g_voidLogs < 80) {
        g_voidLogs++;
        logf("void rescue: %s ch=%08x role=%s ground=(%.0f,%.0f,%.0f) spawn=(%.0f,%.0f,%.0f) lift=%.0f src=%s", reason, ch, isHostRole() ? "host" : "client", target[0], target[1], target[2], spawn[0], spawn[1], spawn[2], lift, src);
    }
    return true;
}
static void applyRescueBlockTo(uint32_t ch, const unsigned char* block) {
    if (!ch || !block || !charPtrOk(ch)) return;
    __try { memcpy((void*)(uintptr_t)(ch + 0x30), block, RESCUE_BLOCK); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
// Re-sync a guard right after its transform was overwritten from a peer block: the new spot is not
// trusted as ground (the landing after the drop-in establishes it).
static void vgResyncAfterBlock(VoidGuard& g, uint32_t ch) {
    vgForget(g, ch);
    g.hasPrev = true;
    __try {
        float* p = (float*)(uintptr_t)(ch + 0x30);
        g.prev[0] = p[0]; g.prev[1] = p[1]; g.prev[2] = p[2];
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    g.skipApex = true;
}
// Called every tick (activated) for both roles. ch0 = local player (host P1 / client P2), ch1 = puppet
// (host P2 puppet / client host-P1 mirror).
static void voidGuardTick(bool hostRole, uint32_t ch0, uint32_t ch1) {
    uint32_t now = GetTickCount();
    // 1) Drain rescue messages from the peer.
    for (;;) {
        RescueMsg m; bool have = false;
        EnterCriticalSection(&g_netCs);
        if (g_rescueHead != g_rescueTail) { m = g_rescueQ[g_rescueHead]; g_rescueHead = (g_rescueHead + 1) % 8; have = true; }
        LeaveCriticalSection(&g_netCs);
        if (!have) break;
        if (m.magic != RESCUE_MAGIC) continue;
        if (m.kind == 1 && !hostRole) {
            // Host's P2 puppet fell into the void: rescue our real P2 if needed, then reply with its block.
            float q[3] = {0, 0, 0};
            bool okPos = readCharPos(ch0, q) && finitePos3(q);
            bool inVoid = !okPos;
            const char* why = okPos ? nullptr : "non-finite";
            if (okPos) {
                bool teamGrounded = g_vg[1].ch == ch1 && g_vg[1].stableFrames >= VG_GOOD_FRAMES;
                inVoid = updateVoidGuard(g_vg[0], ch0, nullptr, teamGrounded, true, true, &why);
            }
            unsigned char block[RESCUE_BLOCK]; bool haveBlock = false;
            if (inVoid && (now - g_vg[0].lastRescueMs) > 350) {
                haveBlock = rescueCharLocal(ch0, ch1, false, why ? why : "host-request", block, nullptr);
            }
            if (!inVoid || !haveBlock) {
                __try { memcpy(block, (void*)(uintptr_t)(ch0 + 0x30), RESCUE_BLOCK); haveBlock = true; } __except (EXCEPTION_EXECUTE_HANDLER) { haveBlock = false; }
                if (g_voidLogs < 80) {
                    g_voidLogs++;
                    logf("void sync: host requested P2 rescue -> local P2 is fine, sent current pos=(%.0f,%.0f,%.0f)", q[0], q[1], q[2]);
                }
            }
            if (haveBlock) sendRescueMsg(0, block, nullptr);
        } else if (m.kind == 2 && !hostRole) {
            // Host asked for an explicit recall of P2 (live command): bring the real P2 to P1's last
            // grounded spot from above and reply with its block so the host puppet follows.
            unsigned char block[RESCUE_BLOCK]; bool haveBlock = rescueCharLocal(ch0, ch1, true, "host-recall", block, nullptr);
            if (!haveBlock) {
                __try { memcpy(block, (void*)(uintptr_t)(ch0 + 0x30), RESCUE_BLOCK); haveBlock = true; } __except (EXCEPTION_EXECUTE_HANDLER) { haveBlock = false; }
            }
            if (haveBlock) sendRescueMsg(0, block, nullptr);
        } else if (m.kind == 0) {
            if (m.seq <= g_rescueLastRxSeq) continue;
            g_rescueLastRxSeq = m.seq;
            if (hostRole) {
                // Client rescued/realigned its real P2: mirror the block onto the host's P2 puppet.
                // The drop-in spot is not trusted as ground until it lands (vgResyncAfterBlock).
                applyRescueBlockTo(ch1, m.block);
                vgResyncAfterBlock(g_vg[1], ch1);
                g_p2ReqPending = false;
                if (g_voidLogs < 80) {
                    g_voidLogs++;
                    float* p = (float*)(uintptr_t)(ch1 + 0x30);
                    logf("void sync: host applied client P2 block -> puppet at (%.0f,%.0f,%.0f)", p[0], p[1], p[2]);
                }
            } else {
                // Host fallback rescue (client did not answer in time): apply to our local P2.
                applyRescueBlockTo(ch0, m.block);
                vgResyncAfterBlock(g_vg[0], ch0);
                if (g_voidLogs < 80) {
                    g_voidLogs++;
                    float* p = (float*)(uintptr_t)(ch0 + 0x30);
                    logf("void sync: client applied host fallback P2 block -> local P2 at (%.0f,%.0f,%.0f)", p[0], p[1], p[2]);
                }
            }
        }
    }
    if (!g_cfgVoidProt || !ch0 || !ch1) { g_hostP1Grounded = 0; return; }
    float p0[3] = {0, 0, 0}, p1[3] = {0, 0, 0};
    bool have0 = readCharPos(ch0, p0), have1 = readCharPos(ch1, p1);
    bool cutActive = (g_cutLocalActive || g_cutLeaderId != 0);
    if (cutActive) {
        // Scripted/cinematic placement is not a fall: resync both trackers to current transforms.
        if (have0 && finitePos3(p0)) vgSnap(g_vg[0], ch0, p0);
        if (have1 && finitePos3(p1)) vgSnap(g_vg[1], ch1, p1);
        g_p2ReqPending = false;
        g_hostP1Grounded = 0;
        return;
    }
    const char* w0 = nullptr; const char* w1 = nullptr;
    // Client: P1 mirror ground is only believable while the host PosMsg says host P1 is grounded.
    bool p1Verified = hostRole ? true : (g_p1GroundedMs != 0 && (now - (uint32_t)g_p1GroundedMs) < 500);
    bool team1Grounded = g_vg[1].ch == ch1 && g_vg[1].hasGood && g_vg[1].stableFrames >= VG_GOOD_FRAMES && (hostRole || p1Verified);
    bool team0Grounded = g_vg[0].ch == ch0 && g_vg[0].hasGood && g_vg[0].stableFrames >= VG_GOOD_FRAMES;
    // Client ch0 = P2 (aggressive guard); host ch0 = P1 (conservative guard).
    bool void0 = updateVoidGuard(g_vg[0], ch0, have1 ? p1 : nullptr, team1Grounded, !hostRole, true, &w0);
    // ch1 (host P2 puppet / client P1 mirror) never establishes ground on the client mirror.
    bool void1 = updateVoidGuard(g_vg[1], ch1, have0 ? p0 : nullptr, team0Grounded, true, hostRole, &w1);
    g_hostP1Grounded = (hostRole && g_vg[0].ch == ch0 && g_vg[0].hasGood && g_vg[0].stableFrames >= VG_GOOD_FRAMES) ? 1 : 0;
    // 2) Act on the local player (ch0).
    if (void0 && (now - g_vg[0].lastRescueMs) > 350) {
        unsigned char block[RESCUE_BLOCK]; bool ok = false;
        if (!hostRole) {
            ok = rescueCharLocal(ch0, ch1, false, w0 ? w0 : "void", block, nullptr);
            if (ok) sendRescueMsg(0, block, nullptr); // P2 authority = client: host puppet follows
        } else {
            ok = rescueCharLocal(ch0, ch1, false, w0 ? w0 : "void", block, nullptr); // P1: PosMsg mirrors it to client
        }
        (void)ok;
    }
    // 3) Host's P2 puppet (ch1 on host) is not simulated on the client screen: ask the client to rescue /
    //    resync the real P2; fall back to a local rescue if the client does not answer.
    //    Split-screen: P2 (ch1) is local and authoritative, rescue directly (no peer to ask).
    if (g_splitScreen && void1) {
        if ((now - g_vg[1].lastRescueMs) > 350) {
            unsigned char block[RESCUE_BLOCK];
            rescueCharLocal(ch1, ch0, false, w1 ? w1 : "void", block, nullptr);
        }
    } else if (hostRole && void1) {
        if (!g_p2ReqPending) { g_p2ReqPending = true; g_p2ReqFirstMs = now; g_p2ReqLastMs = 0; }
        if (now - g_p2ReqLastMs > 120) {
            g_p2ReqLastMs = now;
            sendRescueMsg(1, nullptr, nullptr);
            if (g_voidLogs < 80) { g_voidLogs++; logf("void: host P2 puppet in void (%s) -> requested rescue from client", w1 ? w1 : "void"); }
        }
        if (g_p2ReqPending && (now - g_p2ReqFirstMs) > 700 && (now - g_vg[1].lastRescueMs) > 700) {
            unsigned char block[RESCUE_BLOCK]; bool ok = rescueCharLocal(ch1, ch0, false, w1 ? w1 : "client-timeout", block, nullptr);
            g_p2ReqPending = false;
            if (ok) sendRescueMsg(0, block, nullptr);
        }
    }
    // 4) Follower distance leash on the client: if P2 drifts too far from host P1, pull him to P1's last
    //    grounded spot (safe ground) and sync the puppet on the host.
    //    Vertical-only leash was removed (it fired on normal jumps/falls); falls are handled by the guard.
    if (!hostRole && g_leashDist > 0 && (now - g_vg[0].lastRescueMs) > 800 && team1Grounded) {
        float dx = p0[0] - p1[0], dz = p0[2] - p1[2];
        float lim = (float)g_leashDist;
        bool tooFar = (dx * dx + dz * dz > lim * lim);
        if (tooFar && have0 && have1 && finitePos3(p0) && finitePos3(p1)) {
            unsigned char block[RESCUE_BLOCK];
            if (rescueCharLocal(ch0, ch1, true, "leash-distance", block, nullptr)) sendRescueMsg(0, block, nullptr);
        }
    }
}

// ---------------- VS rocket orientation sync + area/checkpoint snapshot sync ----------------
static int collectRockets(uint32_t* out, int max) {
    int n = 0;
    if (!g_unitMgr) return 0;
    uint32_t mgr = g_unitMgr;
    __try {
        uint32_t head = *(uint32_t*)(uintptr_t)(mgr + 0x2c + 17 * 0x18); // rocket line (observed L17)
        uint32_t u = head; int guard = 0;
        while (u && n < max && guard++ < 128) {
            if (u < 0x10000u) break;
            uint32_t flags = *(uint32_t*)(uintptr_t)(u + 4);
            uint32_t next = *(uint32_t*)(uintptr_t)(u + 8);
            if ((flags & 7) == 2 && *(uint32_t*)(uintptr_t)u == 0x00be33f8u) out[n++] = u;
            if (next == u || next == head) break;
            u = next;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return n;
}
static void clientRocketSendTick() {
    static uint32_t cur[8]; static int curN = 0; // reused
    uint32_t rs[8]; int rn = collectRockets(rs, 8);
    if (rn <= 0) { g_rocketSeenCliN = 0; return; }
    for (int i = 0; i < rn; i++) {
        uint32_t u = rs[i]; bool seen = false;
        for (int k = 0; k < g_rocketSeenCliN; k++) if (g_rocketSeenCli[k] == u) { seen = true; break; }
        if (!seen) {
            if (g_rocketSeenCliN < 16) g_rocketSeenCli[g_rocketSeenCliN++] = u;
            RocketOrientMsg m; memset(&m, 0, sizeof(m));
            m.magic = ROCKET_MAGIC; m.sender = g_senderId; m.seq = ++g_rocketTxSeq;
            __try {
                memcpy(m.pos, (void*)(uintptr_t)(u + 0x30), 12);
                memcpy(m.data, (void*)(uintptr_t)(u + 0x40), 0x50);
            } __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
            sendReliableToPeer(&m, (int)sizeof(m));
            if (g_rocketLogs < 20) { g_rocketLogs++; logf("rocket: client sent orient u=%08x pos=(%.0f,%.0f,%.0f) seq=%u", u, m.pos[0], m.pos[1], m.pos[2], m.seq); }
        }
    }
    // prune seen list to currently alive rockets so recycled pointers can be re-reported
    int wn = 0;
    for (int k = 0; k < g_rocketSeenCliN; k++) {
        bool alive = false;
        for (int i = 0; i < rn; i++) if (rs[i] == g_rocketSeenCli[k]) { alive = true; break; }
        if (alive) g_rocketSeenCli[wn++] = g_rocketSeenCli[k];
    }
    g_rocketSeenCliN = wn;
}
static void hostRocketProcessTick() {
    DWORD now = GetTickCount();
    // prune old fixed-list entries
    uint32_t hr[8]; int hn = collectRockets(hr, 8);
    int fwn = 0;
    for (int k = 0; k < g_rocketFixedHostN; k++) {
        bool alive = false;
        for (int i = 0; i < hn; i++) if (hr[i] == g_rocketFixedHost[k]) { alive = true; break; }
        if (alive) g_rocketFixedHost[fwn++] = g_rocketFixedHost[k];
    }
    g_rocketFixedHostN = fwn;
    // drain queue under lock into local copy
    RocketOrientMsg q[8]; DWORD qt[8]; int qn = 0;
    EnterCriticalSection(&g_netCs);
    qn = g_rocketQn; for (int i = 0; i < qn; i++) { q[i] = g_rocketQ[i]; qt[i] = g_rocketQt[i]; }
    g_rocketQn = 0;
    LeaveCriticalSection(&g_netCs);
    for (int k = 0; k < qn; k++) {
        bool done = false;
        for (int i = 0; i < hn && !done; i++) {
            uint32_t u = hr[i]; bool fixed = false;
            for (int f = 0; f < g_rocketFixedHostN; f++) if (g_rocketFixedHost[f] == u) { fixed = true; break; }
            if (fixed) continue;
            __try {
                float* p = (float*)(uintptr_t)(u + 0x30);
                float dx = p[0] - q[k].pos[0], dy = p[1] - q[k].pos[1], dz = p[2] - q[k].pos[2];
                if (dx * dx + dy * dy + dz * dz < 3000.0f * 3000.0f) {
                    memcpy((void*)(uintptr_t)(u + 0x40), q[k].data, 0x50);
                    if (g_rocketFixedHostN < 16) g_rocketFixedHost[g_rocketFixedHostN++] = u;
                    if (g_rocketLogs < 20) { g_rocketLogs++; logf("rocket: host applied client orient to u=%08x pos=(%.0f,%.0f,%.0f) seq=%u", u, p[0], p[1], p[2], q[k].seq); }
                    done = true;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        // retry a few frames if host rocket not spawned yet (keep in queue while fresh)
        if (!done && now - qt[k] < 300) {
            EnterCriticalSection(&g_netCs);
            if (g_rocketQn < 8) { g_rocketQ[g_rocketQn] = q[k]; g_rocketQt[g_rocketQn] = qt[k]; g_rocketQn++; }
            LeaveCriticalSection(&g_netCs);
        }
    }
}
static uint32_t fnv1aBytes(const void* p, size_t n) {
    const uint8_t* b = (const uint8_t*)p; uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}
// Which local profile's save file should mirror the host's progress? For LAN/2-PC play the client's
// profile xuid is different from ours, so: [save] Profile=<xuid> in lp1coop.ini wins; otherwise pick
// the most recently modified save under %LOCALAPPDATA%\capcom\lostplanetcolonies (single-profile PC).
static char g_saveXuid[64] = {0};
static bool resolveClientProfileXuid(char* out, size_t outsz) {
    if (!out || outsz < 2) return false;
    out[0] = 0;
    if (g_saveXuid[0]) { strncpy_s(out, outsz, g_saveXuid, _TRUNCATE); return true; }
    char base[512] = {0};
    if (!GetEnvironmentVariableA("LOCALAPPDATA", base, sizeof(base))) return false;
    char root[600]; snprintf(root, sizeof(root), "%s\\capcom\\lostplanetcolonies", base);
    char exePath[MAX_PATH]; GetModuleFileNameA(NULL, exePath, MAX_PATH);
    char* slash = strrchr(exePath, '\\'); if (slash) *slash = 0;
    char iniPath[MAX_PATH]; snprintf(iniPath, sizeof(iniPath), "%s\\lp1coop.ini", exePath);
    char prof[64] = {0};
    if (GetFileAttributesA(iniPath) != INVALID_FILE_ATTRIBUTES)
        GetPrivateProfileStringA("save", "Profile", "", prof, sizeof(prof), iniPath);
    if (prof[0] && prof[0] != '.') {
        char test[1024]; snprintf(test, sizeof(test), "%s\\%s\\LPColonies.LPColoniesSave-capcom", root, prof);
        if (GetFileAttributesA(test) != INVALID_FILE_ATTRIBUTES) {
            strncpy_s(g_saveXuid, prof, _TRUNCATE);
            strncpy_s(out, outsz, g_saveXuid, _TRUNCATE);
            logf("save sync: using ini profile '%s'", g_saveXuid);
            return true;
        }
    }
    // auto-detect: newest LPColoniesSave-capcom among profile folders
    char best[64] = {0}; uint64_t bestTime = 0;
    char pat[700]; snprintf(pat, sizeof(pat), "%s\\*", root);
    WIN32_FIND_DATAA fd;
    HANDLE hf = FindFirstFileA(pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return false;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (fd.cFileName[0] == '.') continue;
        char sv[1024]; snprintf(sv, sizeof(sv), "%s\\%s\\LPColonies.LPColoniesSave-capcom", root, fd.cFileName);
        WIN32_FILE_ATTRIBUTE_DATA fad;
        if (!GetFileAttributesExA(sv, GetFileExInfoStandard, &fad)) continue;
        uint64_t t = ((uint64_t)fad.ftLastWriteTime.dwHighDateTime << 32) | fad.ftLastWriteTime.dwLowDateTime;
        if (t >= bestTime) { bestTime = t; strncpy_s(best, fd.cFileName, _TRUNCATE); }
    } while (FindNextFileA(hf, &fd));
    FindClose(hf);
    if (!best[0]) { logf("save sync: no local profile save found under %s", root); return false; }
    strncpy_s(g_saveXuid, best, _TRUNCATE);
    strncpy_s(out, outsz, g_saveXuid, _TRUNCATE);
    logf("save sync: auto-detected local profile '%s'", g_saveXuid);
    return true;
}
// Mirror the host's saved progress blocks into one profile's save file (blocks + checksum). Skips the write
// when the file already matches. Keeps the original file once as <save>.lp1bak.
static bool syncOneSaveFile(const char* xuid, const uint8_t* b1720, const uint8_t* b1d0, bool* changed) {
    if (changed) *changed = false;
    char base[512] = {0};
    if (!GetEnvironmentVariableA("LOCALAPPDATA", base, sizeof(base))) return false;
    char path[1024]; snprintf(path, sizeof(path), "%s\\capcom\\lostplanetcolonies\\%s\\LPColonies.LPColoniesSave-capcom", base, xuid);
    HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const DWORD SZ = 0x22ee8; const DWORD BLK = 0x22048;
    unsigned char* buf = (unsigned char*)malloc(SZ);
    DWORD got = 0; bool ok = false;
    if (buf && ReadFile(h, buf, SZ, &got, nullptr) && got == SZ) {
        if (memcmp(buf + BLK, b1720, 0xd00) == 0 && memcmp(buf + BLK + 0xd00, b1d0, 0x1a0) == 0) {
            ok = true; // already in sync: no write, no backup
        } else {
            char bakp[1100]; snprintf(bakp, sizeof(bakp), "%s.lp1bak", path);
            if (GetFileAttributesA(bakp) == INVALID_FILE_ATTRIBUTES) {
                HANDLE hb = CreateFileA(bakp, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (hb != INVALID_HANDLE_VALUE) { DWORD w = 0; WriteFile(hb, buf, SZ, &w, nullptr); CloseHandle(hb); }
            }
            memcpy(buf + BLK, b1720, 0xd00);
            memcpy(buf + BLK + 0xd00, b1d0, 0x1a0);
            uint32_t sum = 0;
            const uint32_t* wd = (const uint32_t*)(buf + BLK);
            for (DWORD i = 0; i < 0xea0 / 4; i++) sum += wd[i];
            *(uint32_t*)(buf + 0x2202c) = sum;
            SetFilePointer(h, 0, nullptr, FILE_BEGIN);
            DWORD wr = 0; ok = (WriteFile(h, buf, SZ, &wr, nullptr) && wr == SZ);
            if (ok && changed) *changed = true;
        }
    }
    if (buf) free(buf);
    CloseHandle(h);
    return ok;
}
// Host's own profile xuid: [save] Profile=<xuid> in this instance's lp1coop.ini (restart-local.ps1
// writes e000000071215a86 for Instance0). Kept separate from the client resolver so host and client
// profiles stay independent.
static char g_hostSaveXuid[64] = {0};
static bool resolveHostProfileXuid(char* out, size_t outsz) {
    if (!out || outsz < 2) return false;
    out[0] = 0;
    if (g_hostSaveXuid[0]) { strncpy_s(out, outsz, g_hostSaveXuid, _TRUNCATE); return true; }
    char base[512] = {0};
    if (!GetEnvironmentVariableA("LOCALAPPDATA", base, sizeof(base))) return false;
    char root[600]; snprintf(root, sizeof(root), "%s\\capcom\\lostplanetcolonies", base);
    char exePath[MAX_PATH]; GetModuleFileNameA(NULL, exePath, MAX_PATH);
    char* slash = strrchr(exePath, '\\'); if (slash) *slash = 0;
    char iniPath[MAX_PATH]; snprintf(iniPath, sizeof(iniPath), "%s\\lp1coop.ini", exePath);
    char prof[64] = {0};
    if (GetFileAttributesA(iniPath) != INVALID_FILE_ATTRIBUTES)
        GetPrivateProfileStringA("save", "Profile", "", prof, sizeof(prof), iniPath);
    if (!prof[0] || prof[0] == '.') { logf("save sync: host profile not configured in %s", iniPath); return false; }
    char test[1024]; snprintf(test, sizeof(test), "%s\\%s\\LPColonies.LPColoniesSave-capcom", root, prof);
    if (GetFileAttributesA(test) == INVALID_FILE_ATTRIBUTES) { logf("save sync: host profile '%s' save missing", prof); return false; }
    strncpy_s(g_hostSaveXuid, prof, _TRUNCATE);
    strncpy_s(out, outsz, g_hostSaveXuid, _TRUNCATE);
    logf("save sync: host profile '%s'", g_hostSaveXuid);
    return true;
}
// Read the two progress blocks from one profile's save file.
static bool readOneSaveFile(const char* xuid, uint8_t* b1720, uint8_t* b1d0, uint32_t* stageOut) {
    char base[512] = {0};
    if (!GetEnvironmentVariableA("LOCALAPPDATA", base, sizeof(base))) return false;
    char path[1024]; snprintf(path, sizeof(path), "%s\\capcom\\lostplanetcolonies\\%s\\LPColonies.LPColoniesSave-capcom", base, xuid);
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const DWORD SZ = 0x22ee8; const DWORD BLK = 0x22048;
    unsigned char* buf = (unsigned char*)malloc(SZ);
    DWORD got = 0; bool ok = false;
    if (buf && ReadFile(h, buf, SZ, &got, nullptr) && got == SZ) {
        memcpy(b1720, buf + BLK, 0xd00);
        memcpy(b1d0, buf + BLK + 0xd00, 0x1a0);
        if (stageOut) *stageOut = *(uint32_t*)(buf + BLK + 0x40);
        ok = true;
    }
    if (buf) free(buf);
    CloseHandle(h);
    return ok;
}
static DWORD g_lastHostLiveSnapTick = 0;
static void hostAreaSyncTick() {
    static uint32_t lastStage = 0, stableSince = 0, lastSentAt = 0, lastSentStage = 0;
    static uint32_t lastHash = 0, hashSent = 0, hashStableSince = 0, lastHashPoll = 0;
    static int hostSaveLogs = 0;
    uint32_t st = stateStageId();
    if (!st) return;
    uint32_t sim = *(uint32_t*)A(0xcaba5c);
    uint32_t simStage = sim ? *(uint32_t*)(uintptr_t)(sim + 0x1760) : 0;
    DWORD now = GetTickCount();
    if (st != lastStage) { lastStage = st; stableSince = now; }
    if (!g_lastPeer || !sim) return;
    // Watch the live progress blocks (same bytes the host writes to its save at checkpoints): when they
    // change mid-area (checkpoint, flags), send a fresh snapshot so the client's save mirrors it.
    if (now - lastHashPoll >= 200) {
        lastHashPoll = now;
        uint32_t h = 0;
        __try {
            uint32_t h1 = fnv1aBytes((void*)(uintptr_t)(sim + 0x1720), 0xd00);
            uint32_t h2 = fnv1aBytes((void*)(uintptr_t)(sim + 0x1d0), 0x1a0);
            h = h1 ^ (h2 * 16777619u);
        } __except (EXCEPTION_EXECUTE_HANDLER) { h = 0; }
        if (h && h != lastHash) { lastHash = h; hashStableSince = now; }
    }
    bool stageChanged = (st != lastSentStage);
    bool progressChanged = (lastHash && lastHash != hashSent && now - hashStableSince >= 300);
    bool periodic = (now - lastSentAt > 10000);
    if (!stageChanged && !progressChanged && !periodic) return;
    if (st != simStage) return;
    if (now - stableSince < 400) return;
    AreaSyncMsg* m = (AreaSyncMsg*)malloc(sizeof(AreaSyncMsg));
    if (!m) return;
    memset(m, 0, sizeof(*m));
    m->magic = AREASYNC_MAGIC; m->sender = g_senderId; m->seq = ++g_areaSyncTxSeq; m->stageId = st;
    __try {
        memcpy(m->b1720, (void*)(uintptr_t)(sim + 0x1720), 0xd00);
        memcpy(m->b1d0, (void*)(uintptr_t)(sim + 0x1d0), 0x1a0);
    } __except (EXCEPTION_EXECUTE_HANDLER) { free(m); return; }
    sendReliableToPeer(m, (int)sizeof(AreaSyncMsg));
    // Keep the host's OWN save file equal to the same authoritative live blocks we send to the client,
    // so both profiles load the exact same stage/checkpoint after a restart.
    char hx[64] = {0};
    if (resolveHostProfileXuid(hx, sizeof(hx))) {
        bool hch = false;
        bool hok = syncOneSaveFile(hx, m->b1720, m->b1d0, &hch);
        if (hch && hostSaveLogs < 20) { hostSaveLogs++; logf("area sync: host save mirrored to profile %s stage=%08x ok=%d", hx, st, hok ? 1 : 0); }
    }
    free(m);
    lastSentAt = now; lastSentStage = st; hashSent = lastHash; g_lastHostLiveSnapTick = now;
    if (g_areaSyncLogs < 20) { g_areaSyncLogs++; logf("area sync: host sent snapshot stage=%08x seq=%u", st, g_areaSyncTxSeq); }
}
// Host file mirror: when the host is NOT streaming live mission snapshots (menu / loading / after the
// game itself rewrote its save on exit), broadcast the host's own save-file blocks so the client's
// profile save stays byte-identical. This guarantees both Continue presses load the same state.
static void hostFileMirrorTick() {
    if (!g_lastPeer) return;
    DWORD now = GetTickCount();
    if (now - g_lastHostLiveSnapTick < 3000) return; // live mission snapshots are already keeping both in sync
    static DWORD lastPoll = 0; static uint32_t lastHash = 0; static DWORD lastSent = 0; static int logs = 0;
    if (now - lastPoll < 500) return;
    lastPoll = now;
    char hx[64] = {0};
    if (!resolveHostProfileXuid(hx, sizeof(hx))) return;
    AreaSyncMsg* m = (AreaSyncMsg*)malloc(sizeof(AreaSyncMsg));
    if (!m) return;
    memset(m, 0, sizeof(*m));
    uint32_t fstage = 0;
    if (!readOneSaveFile(hx, m->b1720, m->b1d0, &fstage) || !fstage) { free(m); return; }
    uint32_t h = fnv1aBytes(m->b1720, 0xd00) ^ (fnv1aBytes(m->b1d0, 0x1a0) * 16777619u);
    bool changed = (h != lastHash);
    if (!changed && now - lastSent < 5000) { free(m); return; }
    lastHash = h; lastSent = now;
    m->magic = AREAFILE_MAGIC; m->sender = g_senderId; m->seq = ++g_areaSyncTxSeq; m->stageId = fstage;
    sendReliableToPeer(m, (int)sizeof(AreaSyncMsg));
    if (logs < 15) { logs++; logf("area sync: host file snapshot stage=%08x seq=%u", fstage, m->seq); }
    free(m);
}
static uint32_t g_areaSyncTarget = 0;
static DWORD g_lastClientSaveSync = 0;
static void clientAreaSyncTick() {
    if (g_haveAreaSync) {
        AreaSyncMsg a;
        EnterCriticalSection(&g_netCs);
        a = g_inAreaSync;
        InterlockedExchange(&g_haveAreaSync, 0);
        g_hostSnap = a;
        InterlockedExchange(&g_hostSnapValid, 1);
        LeaveCriticalSection(&g_netCs);
        uint32_t local = stateStageId();
        if (a.magic == AREAFILE_MAGIC && a.stageId) {
            // Host's own save file (menu/loading state): mirror it to our profile file only; never touch
            // the live sim or freeze P2 based on a menu snapshot.
            char xuid[64] = {0};
            bool ch = false;
            bool ok = (resolveClientProfileXuid(xuid, sizeof(xuid)) && syncOneSaveFile(xuid, a.b1720, a.b1d0, &ch));
            static int fileLogs = 0;
            if (ch && fileLogs < 20) { fileLogs++; logf("area sync: client save mirrored from host file stage=%08x seq=%u ok=%d", a.stageId, a.seq, ok ? 1 : 0); }
        } else if (a.magic == AREASYNC_MAGIC && a.stageId && a.stageId != local) {
            uint32_t sim = *(uint32_t*)A(0xcaba5c);
            bool okSim = false;
            if (sim) {
                __try {
                    memcpy((void*)(uintptr_t)(sim + 0x1720), a.b1720, 0xd00);
                    memcpy((void*)(uintptr_t)(sim + 0x1d0), a.b1d0, 0x1a0);
                    memcpy((void*)(uintptr_t)(sim + 0x30), a.b1d0, 0x1a0);
                    memcpy((void*)(uintptr_t)(sim + 0xa20), a.b1720, 0xd00);
                    memcpy((void*)(uintptr_t)(sim + 0xa20 + 0xd00), a.b1d0, 0x1a0);
                    okSim = true;
                } __except (EXCEPTION_EXECUTE_HANDLER) { okSim = false; }
            }
            bool ch = false;
            char xuid[64] = {0};
            bool sc = (resolveClientProfileXuid(xuid, sizeof(xuid)) && syncOneSaveFile(xuid, a.b1720, a.b1d0, &ch));
            g_syncPauseLoad = 1; g_areaSyncTarget = a.stageId;
            g_lastClientSaveSync = 0;
            logf("area sync: client stored host snapshot stage=%08x (local=%08x) sim=%d save=%d/%d -> reload needed (P2 frozen)", a.stageId, local, okSim ? 1 : 0, sc ? 1 : 0, ch ? 1 : 0);
        }
    }
    // Continuous mirror: keep the client profile's save identical to the last host snapshot. Re-checks the
    // file so if the client game itself saves stale local progress, it gets rewritten within ~1s.
    if (g_hostSnapValid) {
        DWORD now = GetTickCount();
        if ((DWORD)(now - g_lastClientSaveSync) >= 1000) {
            g_lastClientSaveSync = now;
            AreaSyncMsg a;
            EnterCriticalSection(&g_netCs);
            a = g_hostSnap;
            LeaveCriticalSection(&g_netCs);
            if ((a.magic == AREASYNC_MAGIC || a.magic == AREAFILE_MAGIC) && a.stageId) {
                char xuid[64] = {0};
                if (resolveClientProfileXuid(xuid, sizeof(xuid))) {
                    bool ch = false;
                    bool ok = syncOneSaveFile(xuid, a.b1720, a.b1d0, &ch);
                    if (ch && g_clientSaveLogs < 20) { g_clientSaveLogs++; logf("area sync: client save re-mirrored from host snapshot stage=%08x seq=%u ok=%d", a.stageId, a.seq, ok ? 1 : 0); }
                }
            }
        }
    }
    if (g_syncPauseLoad && g_areaSyncTarget && stateStageId() == g_areaSyncTarget) {
        g_syncPauseLoad = 0; g_areaSyncTarget = 0;
        logf("area sync: client stage now matches host (%08x) -> resuming sync", stateStageId());
    }
}

// Air anchor pull assist. Native anchor logic only starts the reel-in once the owner is grounded
// (state 0x1108 == 1); firing the anchor in the air attaches the rope (anchor state 3) but the
// character keeps falling until landing. When the attached anchor belongs to an airborne on-foot
// player, move the character toward the anchor point a little each frame (similar speed to the
// native pull), with a per-character latch so it completes once and then lets the player drop.
static int g_airPullLogs = 0;
struct AirPullLatch { uint32_t ch; uint8_t active, done; };
static AirPullLatch g_airPull[2] = { {0,0,0}, {0,0,0} };
static void releaseAttachedAnchor(uint32_t ch, uint32_t wp, const char* why) {
    if (ptrReadableRange(wp + 0x16, 4)) { *(uint8_t*)(uintptr_t)(wp + 0x16) = 0; *(uint8_t*)(uintptr_t)(wp + 0x17) = 0; }
    if (ptrReadableRange(wp + 0xbec, 4)) *(uint32_t*)(uintptr_t)(wp + 0xbec) &= ~0x00400000u;
    if (ptrReadableRange(ch + 0xbec, 4)) *(uint32_t*)(uintptr_t)(ch + 0xbec) &= ~0x00c00000u;
    if (g_airPullLogs < 12) { g_airPullLogs++; logf("anchor release (%s): ch=%08x wp=%08x", why, ch, wp); }
}
static void airAnchorPullAssist(uint32_t ch, int idx) {
    if (idx < 0 || idx > 1) return;
    AirPullLatch& L = g_airPull[idx];
    if (!g_splitScreen || !g_activated || !ch || !charPtrOk(ch)) { L.ch = 0; L.active = 0; L.done = 0; return; }
    __try {
        if (L.ch != ch) { L.ch = ch; L.active = 0; L.done = 0; }
        if (*(uint32_t*)(uintptr_t)ch != 0x00b660e0u) return; // on-foot human only
        uint32_t wp = *(uint32_t*)(uintptr_t)(ch + 0xdc8);
        if (wp < 0x10000u || !ptrReadableRange(wp + 0x30, 0x2a00)) return;
        if (*(uint32_t*)(uintptr_t)wp != 0x00b78978u) return; // anchor weapon
        uint8_t ast = *(uint8_t*)(uintptr_t)(wp + 0x16);
        if (ast != 3) { L.active = 0; L.done = 0; return; } // reset latch when anchor not attached
        // Old anchor behavior: pressing A (jump press edge on this player's pad) releases the rope.
        {
            uint32_t am = *(uint32_t*)(A(GA.areaMgrGlobal));
            uint32_t pp = 0;
            if (am && ptrReadable4(am + 0x30 + idx * 4)) pp = *(uint32_t*)(uintptr_t)(am + 0x30 + idx * 4);
            uint32_t edge = (pp && ptrReadable4(pp + 0xcc)) ? *(uint32_t*)(uintptr_t)(pp + 0xcc) : 0;
            if (edge & 2u) {
                L.active = 0; L.done = 1;
                releaseAttachedAnchor(ch, wp, "A");
                return;
            }
        }
        uint32_t st = *(uint32_t*)(uintptr_t)(ch + 0x1108);
        if (st == 1) { L.active = 0; L.done = 0; return; } // grounded: native pull handles it
        if (st < 2 || st > 5) return;
        if (L.done) return;
        float* cp = (float*)(uintptr_t)(ch + 0x30);
        float* ap = (float*)(uintptr_t)(wp + 0x30);
        float dx = ap[0] - cp[0], dy = ap[1] - cp[1], dz = ap[2] - cp[2];
        if (!finitePos3(cp) || !finitePos3(ap)) return;
        float d = sqrtf(dx * dx + dy * dy + dz * dz);
        if (!(d > 1.0f) || d > 2600.0f) return;
        if (!L.active) {
            L.active = 1;
            if (g_airPullLogs < 8) { g_airPullLogs++; logf("air anchor assist: start ch=%08x wp=%08x charState=%u dist=%.0f char=(%.0f,%.0f,%.0f) anchor=(%.0f,%.0f,%.0f)", ch, wp, st, d, cp[0], cp[1], cp[2], ap[0], ap[1], ap[2]); }
        }
        if (d <= 70.0f) {
            L.done = 1; L.active = 0;
            // Release the attached anchor just like the native pull completion: idle anchor state,
            // clear the anchor-busy bits on the character (0xbec bits 22/23) and on the anchor
            // object, so the player drops normally and can fire the anchor again (no stuck rope).
            releaseAttachedAnchor(ch, wp, "reached");
            return;
        }
        float step = g_optAirPullStep; // per-frame toward anchor (default 45 = ~2700 units/s at 60 Hz)
        float maxStep = d - 55.0f;
        if (step > maxStep) step = maxStep;
        if (step < 2.0f) return;
        float k = step / d;
        cp[0] += dx * k; cp[1] += dy * k; cp[2] += dz * k;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// Permanent per-character tuning (replaces the old hot-module-only patches that were lost on stage
// resets/restarts): +50%? no: x2 run speed on on-foot human characters and x2 anchor range on slot6/7.
static void applyCharTuning(uint32_t ch) {
    if (!ch || !charPtrOk(ch)) return;
    __try {
        if (*(uint32_t*)(uintptr_t)ch == 0x00b660e0u) { // on-foot human (not VS 0x00b5e878)
            float* sp = (float*)(uintptr_t)(ch + 0xc08);
            if (*sp > 0.05f && *sp < 100.0f) *sp = g_optPlayerSpeed;
            for (int slot = 6; slot <= 7; slot++) {
                uint32_t wp = *(uint32_t*)(uintptr_t)(ch + 0xdb0 + slot * 4);
                if (wp < 0x10000u) continue;
                if (!ptrReadable4(wp)) continue;
                if (*(uint32_t*)(uintptr_t)wp == 0x00b78978u && ptrReadableRange(wp + 0x1a98, 4)) {
                    float* r = (float*)(uintptr_t)(wp + 0x1a98);
                    if (*r != g_optAnchorRange) *r = g_optAnchorRange;
                }
            }
        }
        // Vital Suit (VS, category b85==2): same movement speed boost as the on-foot human.
        if (ptrReadableRange(ch + 0xb85, 2) && *(uint8_t*)(uintptr_t)(ch + 0xb85) == 2) {
            float* sp = (float*)(uintptr_t)(ch + 0xc08);
            if (*sp > 0.05f && *sp < 100.0f) *sp = g_optVSSpeed;
            // New VS class (uVs53, vtable 0xb4cf58 / size 0x1e50): internal Cannon ammo is u16 at
            // ch+0x1cb8 (max 30 = 0x1e, reset in 0x75a9b3/0x75cb0f/0x75ccf8, decremented on fire at
            // 0x75b594); ch+0x1cba == 10 identifies this cannon state. Older VS types keep their
            // weapons in normal weapon slots and are already covered by the weapon loop below.
            if (g_optInfiniteAmmo && ptrReadableRange(ch + 0x1cb8, 4)) {
                uint16_t* ca = (uint16_t*)(uintptr_t)(ch + 0x1cb8);
                if (*(uint16_t*)(uintptr_t)(ch + 0x1cba) == 10 && *ca < 30) *ca = 30;
            }
        }
        // Keep the global anchor range constant in sync with the options menu.
        {
            float* rc = (float*)A(0xc2e87c);
            if (fabsf(*rc - g_optAnchorRange) > 0.5f) { float nv = g_optAnchorRange; hot_PatchBytes(0xc2e87c, &nv, 4); }
        }
        // Weapon pass: (1) detect a real shot for the HUD auto-hide timer from ammo/clip dropping below
        // max (works for every weapon and both players, independent of the shot-function hooks), and
        // (2) Infinite ammo: keep total ammo (wp+0x1984) and clip (wp+0x1982) topped up.
        int myPidx = (ch == g_char0) ? 0 : ((ch == g_char1) ? 1 : -1);
        for (int slot = 0; slot < 8; slot++) {
            uint32_t wp = *(uint32_t*)(uintptr_t)(ch + 0xdb0 + slot * 4);
            if (wp < 0x10000u) continue;
            // Validate the slot before dereferencing: during Results/Continue transitions a slot
            // can briefly hold garbage (e.g. float 1.0 = 0x3f800000) and faulted the tick loop.
            if (!ptrReadableRange(wp + 0x1980, 0x88)) continue;
            uint32_t wvt = *(uint32_t*)(uintptr_t)wp;
            if ((wvt & 0xfff00000u) != 0x00b00000u) continue; // real weapon vtable
            uint32_t par = *(uint32_t*)(uintptr_t)(wp + 0x1a04);
            if (par < 0x10000u || !ptrReadableRange(par + 0x30, 12)) continue;
            int16_t cap = *(int16_t*)(uintptr_t)(par + 0x34);
            if (cap <= 0 || cap > 60000) continue; // negative cap = infinite weapon (anchor)
            uint16_t cur = *(uint16_t*)(uintptr_t)(wp + 0x1984);
            uint16_t clipCap = *(uint16_t*)(uintptr_t)(par + 0x32);
            bool clipValid = (clipCap > 0 && clipCap < 60000);
            uint16_t clip = clipValid ? *(uint16_t*)(uintptr_t)(wp + 0x1982) : clipCap;
            if (myPidx >= 0 && ((int)cur < (int)cap || (clipValid && clip < clipCap))) {
                g_lastShotMs[myPidx] = GetTickCount();
            }
            if (g_optInfiniteAmmo) {
                if ((int)cur < (int)cap) *(uint16_t*)(uintptr_t)(wp + 0x1984) = (uint16_t)cap;
                if (clipValid && clip < clipCap) *(uint16_t*)(uintptr_t)(wp + 0x1982) = clipCap;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// ---------------- split-screen viewports (DX9 sCamera update 0x4455d0) ----------------
// The engine renders every visible viewport each frame (render loop 0x432250) and the sCamera
// update (vtable slot 6, 0x4455d0) recomputes each viewport's region from its mode + camera.
// We hook that update and re-assert the split state right before it runs (the game resets
// viewport 0 to fullscreen + clears vp flags/render targets on stage transitions).
typedef void (__fastcall *fn_camUpdate)(void* self, void* edx);
static fn_camUpdate orig_camUpdate = nullptr;

static bool splitCameraCoreValid(uint32_t core) {
    // uPlanetCamera render camera (0xe0 bytes): vtable 0xb19ca8, slot +0x34 = 0x60f9e0 (fills view matrix).
    // A controller's +0x40 sub-object is freed by the engine during mission-failed/retry/teardown, after
    // which the memory may be reused for anything (observed: garbage vtable -> crash at 0x445897).
    if (!core || !ptrReadableRange(core, 0xe0)) return false;
    uint32_t vt = *(uint32_t*)(uintptr_t)core;
    if (vt != 0x00b19ca8u) return false;
    if (!ptrReadableRange(vt, 0x3c)) return false;
    if (*(uint32_t*)(uintptr_t)(vt + 0x34) != 0x0060f9e0u) return false;
    if (*(uint32_t*)(uintptr_t)(vt + 0x38) != 0x0050ec60u) return false;
    return true;
}

static void splitClearStaleVpCam(uint8_t* vp) {
    // Only clear a camera that is dead/garbage; leave engine-owned valid cameras (menus etc.) alone.
    uint32_t cur = *(uint32_t*)(vp + 0x04);
    if (!cur) return;
    if (ptrReadableRange(cur, 0xe0)) {
        uint32_t vt = *(uint32_t*)(uintptr_t)cur;
        if (vt == 0x00b19ca8u) return; // still a valid render camera (maybe freed but not reused yet)
    }
    *(uint32_t*)(vp + 0x04) = 0;
}

// Lighting/fog parity between the two halves: the engine's script/weather helpers (0x4a1b50 etc.)
// only update viewport 0's environment block (sCamera+0x30); viewport 1 keeps its constructor
// defaults (bg ff404040, fog 1000/30000, ambient tint 1/1/1/1 instead of the area's tint/fog), so
// the right half looked brighter/washed-out. Mirror the live environment fields from vp0 to vp1.
// Only proven env fields are copied (no camera matrices/regions/flags).
static int g_vpEnvCopyLogs = 0;
static int g_splitFovLogs = 0;
// The engine writes the camera's desired FOV (base 50, or a zoomed value while aiming/scoping) into
// core+0x24 during camUpdate; we must not overwrite it with a fixed number or aiming/scope zoom breaks.
// Track each camera's engine FOV and scale it by (g_optFov / 50): with default FOV 50 the scale is 1
// and engine zoom/scope FOV passes through untouched; custom FOV preserves relative zoom.
struct FovSlot { uint32_t core; float base; float written; };
static FovSlot g_fovSlots[8] = {};
static void splitApplyFovCore(uint32_t core) {
    if (!g_optFov || g_optFov < 10.0f || g_optFov > 150.0f) return;
    if (!splitCameraCoreValid(core)) return;
    float* f = (float*)(uintptr_t)(core + 0x24);
    float cur = *f;
    if (!(cur > 1.0f) || cur > 179.0f) return;
    FovSlot* s = nullptr;
    for (int i = 0; i < 8; i++) if (g_fovSlots[i].core == core) { s = &g_fovSlots[i]; break; }
    if (!s) {
        for (int i = 0; i < 8; i++) if (!g_fovSlots[i].core) { s = &g_fovSlots[i]; break; }
        if (!s) s = &g_fovSlots[0];
        s->core = core; s->base = cur; s->written = cur; g_splitFovLogs = 0;
    } else if (fabsf(cur - s->written) > 0.001f) {
        s->base = cur; // engine changed FOV itself (base change or aiming/scope zoom)
    }
    float scale = (float)g_optFov / 50.0f;
    float target = s->base * scale;
    if (target < 5.0f) target = 5.0f;
    if (target > 170.0f) target = 170.0f;
    if (fabsf(cur - target) > 0.001f) {
        if (g_splitFovLogs < 6) { g_splitFovLogs++; logf("split fov: core=%08x engine fov %.2f -> %.2f deg (base %.2f scale %.2f)", core, cur, target, s->base, scale); }
        *f = target;
    }
    s->written = target;
}
static void splitApplyFov(uint32_t sc) {
    if (!g_optFov || !g_splitScreen || !g_activated) return;
    if (sc < 0x10000u || !ptrReadableRange(sc, 0x2b50)) return;
    uint32_t am = *(uint32_t*)(A(GA.areaMgrGlobal));
    uint32_t p0 = (am && ptrReadable4(am + 0x30)) ? *(uint32_t*)(uintptr_t)(am + 0x30) : 0;
    uint32_t p1 = (am && ptrReadable4(am + 0x34)) ? *(uint32_t*)(uintptr_t)(am + 0x34) : 0;
    uint32_t cam0 = (p0 && ptrReadable4(p0 + 0x164)) ? *(uint32_t*)(uintptr_t)(p0 + 0x164) : 0;
    uint32_t cam1 = (p1 && ptrReadable4(p1 + 0x164)) ? *(uint32_t*)(uintptr_t)(p1 + 0x164) : 0;
    uint32_t core0 = (cam0 && ptrReadableRange(cam0, 0x48)) ? *(uint32_t*)(uintptr_t)(cam0 + 0x40) : 0;
    uint32_t core1 = (cam1 && ptrReadableRange(cam1, 0x48)) ? *(uint32_t*)(uintptr_t)(cam1 + 0x40) : 0;
    splitApplyFovCore(core0);
    splitApplyFovCore(core1);
}
static void d3d9StatsTick(DWORD nowMs);

static void splitCopyVpEnv(uint32_t sc) {
    if (!g_splitScreen || !g_activated) return;
    if (sc < 0x10000u || !ptrReadableRange(sc, 0x2b50)) return;
    uint8_t* vp0 = (uint8_t*)(uintptr_t)(sc + 0x30);
    uint8_t* vp1 = (uint8_t*)(uintptr_t)(sc + 0x30 + 0x560);
    static const struct { uint16_t off, len; } blk[] = {
        { 0x90, 8 },     // background/clear colour (+0x90) + scale (+0x94)
        { 0x1b0, 8 },    // fog/light range pair
        { 0x1d0, 16 },   // ambient/light tint
        { 0x1e0, 12 },   // fog params A
        { 0x1f0, 12 },   // fog params B
        { 0x220, 32 },   // tint copies (ambient/directional)
    };
    for (int i = 0; i < (int)(sizeof(blk) / sizeof(blk[0])); i++) {
        if (memcmp(vp1 + blk[i].off, vp0 + blk[i].off, blk[i].len) != 0) {
            memcpy(vp1 + blk[i].off, vp0 + blk[i].off, blk[i].len);
            if (g_vpEnvCopyLogs < 4) {
                g_vpEnvCopyLogs++;
                logf("split env copy: vp0->vp1 block +%02x len %u (vp1 +90=%08x 1b0=%08x 1d0=%08x)",
                     blk[i].off, blk[i].len, *(uint32_t*)(vp1 + 0x90), *(uint32_t*)(vp1 + 0x1b0), *(uint32_t*)(vp1 + 0x1d0));
            }
        }
    }
}

static int g_actualBackbufferW = 0, g_actualBackbufferH = 0;
static volatile int g_sceneTargetsReady = 0;
// Renderer update/rebuild (DX9 0x42ce40, __fastcall(this=sRender, bool)) creates the scene render
// targets from sRender+0x50/+0x54. Force those to the real 3840x1080 backbuffer BEFORE it runs so the
// scene RTs and all composite/UV math are built at 3840 from the start (avoids the seam/mismatch).
typedef void (__fastcall *fn_renderUpdate)(void* self, void* edx, bool arg);
static fn_renderUpdate orig_renderUpdate = nullptr;
static void __fastcall hkRenderUpdate(void* self, void* edx, bool arg) {
    if (self && g_splitScreen && g_optTwoScreens && g_actualBackbufferW >= 2560) {
        __try {
            // Two-monitor mode: gameplay split renders at the full 3840x1080 backbuffer, but native
            // menus / pause / videos / cutscenes / title render at 1920x1080 (shown on the primary
            // monitor 1:1 and mirrored to the second monitor by DWM). Otherwise native content is
            // laid out for 3840 and squeezed into a 1920 view -> squished menus/videos.
            // Scene render targets must be created at the full 3840x1080 backbuffer size; per-frame
            // native/gameplay size switching is done in tick() on the screen manager object.
            uint32_t tw = (uint32_t)g_actualBackbufferW;
            uint32_t th = (uint32_t)g_actualBackbufferH;
            uint32_t* p = (uint32_t*)((uint8_t*)self + 0x44);
            if (p[0] != tw || p[1] != th || p[3] != tw || p[4] != th) {
                static int s_logs = 0;
                if (s_logs < 12) { s_logs++; logf("render update: forcing sRender size %ux%u/%ux%u -> %ux%u (scene RT 3840)", p[0], p[1], p[3], p[4], tw, th); }
                p[0] = tw; p[1] = th;
                p[3] = tw; p[4] = th;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    if (orig_renderUpdate) orig_renderUpdate(self, edx, arg);
}

static void applyRenderModeSize() {
    if (!g_splitScreen || !g_optTwoScreens || g_actualBackbufferW < 2560) return;
    uint32_t sm = readU32Safe(0xd28330);
    if (sm < 0x10000u || !ptrReadableRange(sm + 0x44, 0x14)) return;
    bool liveSplit = g_activated && splitGameplayLive() && !splitCutsceneActive() && !splitMenuActive();
    uint32_t* p = (uint32_t*)(uintptr_t)(sm + 0x44);
    // +0x44/+0x48: render resolution (actual backbuffer/render target size); +0x50/+0x54: canvas
    // size read by viewport helper 0x4450c0 for mode regions and aspect. Native frames render onto
    // a 1920x1080 canvas inside the 3840x1080 backbuffer (left half = monitor 1, mirrored to
    // monitor 2 by DWM); gameplay uses the full 3840x1080 canvas (split modes 4/5 or 2/3).
    uint32_t bw = (uint32_t)g_actualBackbufferW, bh = (uint32_t)g_actualBackbufferH;
    uint32_t cw = liveSplit ? bw : 1920u;
    uint32_t ch = liveSplit ? bh : 1080u;
    if (p[0] != bw || p[1] != bh || p[3] != cw || p[4] != ch) {
        static int s_modeLogs = 0;
        if (s_modeLogs < 16) { s_modeLogs++; logf("mode size: screen manager %ux%u/%ux%u -> %ux%u/%ux%u (%s)", p[0], p[1], p[3], p[4], bw, bh, cw, ch, liveSplit ? "gameplay 3840" : "native 1920"); }
        p[0] = bw; p[1] = bh; p[3] = cw; p[4] = ch;
    }
}

static void enforceScreenManagerSize();

// Title, pause, results, hints and cutscenes must be one native frame, not the split gameplay
// viewports. Opening / new-game cutscenes run while g_activated is still 0, so this must not
// require an active co-op session. Two-monitor title/video is included: the span is 32:9 until a
// live split session exists.
static bool splitNativeFrame() {
    if (!g_splitScreen) return false;
    if (splitCutsceneActive() || splitMenuActive()) return true;
    if (g_optTwoScreens && !splitGameplayLive()) return true;
    return false;
}
// 0x4450c0 builds the fullscreen rect from screen manager +0x50/+0x54. On a 3840x1080 span that
// rect is 32:9, so mode 0 stretches a 16:9 cinematic across both monitors. Report a 16:9 width
// only for the duration of sCamera::update, then put the composite size back.
struct NativeSpanSave { uint32_t w, h; int changed; };
static NativeSpanSave narrowSpanForNative() {
    NativeSpanSave s = { 0, 0, 0 };
    if (!g_optTwoScreens) return s;
    uint32_t sm = readU32Safe(0xd28330);
    if (sm < 0x10000u || !ptrReadableRange(sm + 0x50, 8)) return s;
    uint32_t* wh = (uint32_t*)(uintptr_t)(sm + 0x50);
    if (wh[1] < 64 || wh[0] * 9u <= wh[1] * 20u) return s;
    s.w = wh[0]; s.h = wh[1]; s.changed = 1;
    uint32_t nw = wh[1] * 16u / 9u;
    if (nw < 64) nw = wh[0] / 2u;
    wh[0] = nw;
    static int s_logs = 0;
    if (s_logs < 8) { s_logs++; logf("native span: screen %ux%u -> %ux%u for this camera update", s.w, s.h, nw, s.h); }
    return s;
}
static void restoreSpanAfterNative(NativeSpanSave s) {
    if (!s.changed) return;
    uint32_t sm = readU32Safe(0xd28330);
    if (sm < 0x10000u || !ptrReadableRange(sm + 0x50, 8)) return;
    uint32_t* wh = (uint32_t*)(uintptr_t)(sm + 0x50);
    wh[0] = s.w;
    wh[1] = s.h;
}
// Mode 0 + hide vp1, before sCamera::update reads the mode. Safe with g_activated==0.
static void splitForceNativeModes(uint32_t sc) {
    if (sc < 0x10000u || !ptrReadableRange(sc + 0x30, 0x580)) return;
    uint8_t* vp0 = (uint8_t*)(uintptr_t)(sc + 0x30);
    uint8_t* vp1 = (uint8_t*)(uintptr_t)(sc + 0x30 + 0x560);
    *(uint32_t*)(vp0 + 0x0c) |= 0x497u;
    *(uint8_t*)(vp0 + 0x10) = 1;
    *(uint8_t*)(vp0 + 0x13) = 0;
    *(uint8_t*)(vp1 + 0x10) = 0;
}

static void splitApplyViewports(uint32_t sc, const char* where) {
    if (!g_splitScreen || !g_activated) return;
    // Stale g_activated after returning to the title must not re-apply split modes. Menus and
    // cutscenes are handled below as a single native viewport.
    if (!splitGameplayLive() && !splitCutsceneActive() && !splitMenuActive()) return;
    if (sc < 0x10000u || !ptrReadableRange(sc, 0x2b50)) return;
    // Resolve the LIVE camera cores from the area/player slots every frame. Cached g_cam0/g_cam1 go stale
    // as soon as the engine tears down a stage, so they must never be fed back into a viewport.
    uint32_t am = *(uint32_t*)(A(GA.areaMgrGlobal));
    uint32_t p0 = (am && ptrReadable4(am + 0x30)) ? *(uint32_t*)(uintptr_t)(am + 0x30) : 0;
    uint32_t p1 = (am && ptrReadable4(am + 0x34)) ? *(uint32_t*)(uintptr_t)(am + 0x34) : 0;
    uint8_t* vp0 = (uint8_t*)(uintptr_t)(sc + 0x30);
    uint8_t* vp1 = (uint8_t*)(uintptr_t)(sc + 0x30 + 0x560);
    uint32_t cam0 = (p0 && ptrReadable4(p0 + 0x164)) ? *(uint32_t*)(uintptr_t)(p0 + 0x164) : 0;
    uint32_t cam1 = (p1 && ptrReadable4(p1 + 0x164)) ? *(uint32_t*)(uintptr_t)(p1 + 0x164) : 0;
    uint32_t core0 = (cam0 && ptrReadableRange(cam0, 0x48)) ? *(uint32_t*)(uintptr_t)(cam0 + 0x40) : 0;
    uint32_t core1 = (cam1 && ptrReadableRange(cam1, 0x48)) ? *(uint32_t*)(uintptr_t)(cam1 + 0x40) : 0;
    bool ok0 = splitCameraCoreValid(core0);
    bool ok1 = splitCameraCoreValid(core1);
    {
        static int p1chk = 0;
        if (p1chk < 3 && ok1 && p1) {
            p1chk++;
            uint32_t ctrl1 = ptrReadable4(p1 + 0x160) ? *(uint32_t*)(uintptr_t)(p1 + 0x160) : 0;
            uint32_t ch1 = (ctrl1 && ptrReadable4(ctrl1 + 0x30)) ? *(uint32_t*)(uintptr_t)(ctrl1 + 0x30) : 0;
            logf("split p1 check (%s): p1=%08x flags1=%04x ctrl1=%08x ch1=%08x cam1=%08x core1=%08x ok1=%d",
                 where, p1, ptrReadableRange(p1 + 8, 2) ? *(uint16_t*)(uintptr_t)(p1 + 8) : 0, ctrl1, ch1, cam1, core1, (int)ok1);
        }
    }
    // Cutscene or pause/menu: one native viewport. Leaving the split modes in place (the old
    // early-return) made the pause overlay draw twice, side by side, because orig_camUpdate rebuilt
    // left/right regions from modes 4/5. Bind P1's camera only for a cutscene; menus keep the
    // engine's own camera. The 32:9 span clamp happens around orig_camUpdate, not here.
    if (splitCutsceneActive() || splitMenuActive()) {
        uint32_t vpFlagsCut = *(uint32_t*)(vp0 + 0x0c) | 0x497u;
        if (splitCutsceneActive() && ok0) *(uint32_t*)(vp0 + 0x04) = core0;
        *(uint32_t*)(vp0 + 0x0c) = vpFlagsCut;
        *(uint8_t*)(vp0 + 0x10) = 1;
        *(uint8_t*)(vp0 + 0x13) = 0;
        *(uint8_t*)(vp1 + 0x10) = 0;
        static int nativeVpLogs = 0;
        if (nativeVpLogs < 12) {
            nativeVpLogs++;
            logf("split native vp (%s): cut=%d menu=%d ok0=%d cam0=%08x core0=%08x vp1 hidden",
                 where, (int)splitCutsceneActive(), (int)splitMenuActive(), (int)ok0, cam0, core0);
        }
        return;
    }
    // F8 "Swap Screens": show P2's camera on the left monitor (vp0) and P1's on the right (vp1).
    if (g_optSwapScreens) { uint32_t tc = core0; core0 = core1; core1 = tc; bool tk = ok0; ok0 = ok1; ok1 = tk; }
    if (g_splitVpLogs < 12) {
        uint32_t now = GetTickCount();
        if (now - g_splitVpLogLast >= 700) {
            g_splitVpLogLast = now; g_splitVpLogs++;
            logf("split vp (%s): sc=%08x cam0=%08x core0=%08x ok0=%d cam1=%08x core1=%08x ok1=%d vp0[flags=%02x vis=%u mode=%u cam=%08x reg=%d,%d,%d,%d] vp1[flags=%02x vis=%u mode=%u cam=%08x reg=%d,%d,%d,%d]",
                 where, sc, cam0, core0, ok0, cam1, core1, ok1,
                 vp0[0xc], vp0[0x10], vp0[0x13], *(uint32_t*)(vp0 + 0x04), *(int*)(vp0 + 0x14), *(int*)(vp0 + 0x18), *(int*)(vp0 + 0x1c), *(int*)(vp0 + 0x20),
                 vp1[0xc], vp1[0x10], vp1[0x13], *(uint32_t*)(vp1 + 0x04), *(int*)(vp1 + 0x14), *(int*)(vp1 + 0x18), *(int*)(vp1 + 0x1c), *(int*)(vp1 + 0x20));
        }
    }
    // Viewport flags (vp+0xc dword): the engine's native vp0 default is 0x497 (sCamera ctor 0x44542d): bit0
    // renderer cameras, bit1/bit2 lighting passes in 0x4403a0 ([esp+0x100]), bit4 aspect from region,
    // bit7, bit10 depth/render state. The engine leaves vp1 at its default 0x11 (no pass bits) because vp1
    // is not a native viewport; 0x4403a0 then skips the lighting passes ([esp+0x100]==0) and the right half
    // renders as black/white silhouettes + noise. Mirror vp0's flags onto vp1 (live test 18:20: vp1 flags
    // 0x97/0x497 -> right half renders correctly).
    uint32_t vpFlags = *(uint32_t*)(vp0 + 0x0c) | 0x497u;
    // Engine region modes in 0x4450c0: 4/5 = left/right, 2/3 = top/bottom. Setting the native
    // top/bottom modes BEFORE sCamera::update makes it compute the region from the live screen
    // size (+0x50/+0x54) AND write core+0x20 aspect from that region. The old post-update rewrite
    // used vp1+0x1c (stale 3840 after a two-monitor span) and left the tall left/right aspect in
    // place, so the radar became a tall oval and the HUD sat on the wrong aspect.
    uint8_t mode0 = g_optSplitHorizontal ? 2 : 4;
    uint8_t mode1 = g_optSplitHorizontal ? 3 : 5;
    if (ok0) {
        *(uint32_t*)(vp0 + 0x04) = core0;
        *(uint32_t*)(vp0 + 0x0c) = vpFlags;
        *(uint8_t*)(vp0 + 0x10) = 1;
        *(uint8_t*)(vp0 + 0x13) = mode0;
    } else {
        splitClearStaleVpCam(vp0);
    }
    if (ok1) {
        *(uint32_t*)(vp1 + 0x04) = core1;
        *(uint32_t*)(vp1 + 0x0c) = vpFlags;
        *(uint8_t*)(vp1 + 0x10) = 1;
        *(uint8_t*)(vp1 + 0x13) = mode1;
    } else {
        splitClearStaleVpCam(vp1);
    }
    if (g_optSplitHorizontal && ok0 && ok1) {
        static int horizLogs = 0;
        if (horizLogs < 4) {
            horizLogs++;
            uint32_t sm = readU32Safe(0xd28330);
            logf("split horizontal: modes %u/%u screen=%ux%u", mode0, mode1,
                 sm ? readU32Safe(sm + 0x50) : 0, sm ? readU32Safe(sm + 0x54) : 0);
        }
    }
    if (ok0 && ok1) {
        splitCopyVpEnv(sc);
        splitApplyFovCore(core0);
        splitApplyFovCore(core1);
    }
    if (ok0 != ok1 && g_splitGuardLogs < 20) {
        uint32_t now = GetTickCount();
        if (now - g_splitGuardLogLast >= 400) {
            g_splitGuardLogLast = now; g_splitGuardLogs++;
            logf("split guard (%s): camera invalid ok0=%d ok1=%d (p0=%08x cam0=%08x core0=%08x p1=%08x cam1=%08x core1=%08x) - not binding stale camera",
                 where, ok0, ok1, p0, cam0, core0, p1, cam1, core1);
        }
    }
}

static void __fastcall hkCamUpdate(void* self, void* edx) {
    (void)edx;
    NativeSpanSave saved = { 0, 0, 0 };
    bool native = false;
    if (g_splitScreen) {
        __try {
            native = splitNativeFrame();
            if (native) {
                // Runs even when g_activated==0 (opening / new-game cutscene). Mode 0 must be set
                // before orig so 0x4450c0 does not rebuild a leftover split. The span width is
                // narrowed first so the engine's own aspect (core+0x20) and projection match 16:9.
                saved = narrowSpanForNative();
                splitForceNativeModes((uint32_t)(uintptr_t)self);
                if (g_activated && splitCutsceneActive())
                    splitApplyViewports((uint32_t)(uintptr_t)self, "camUpd");
            } else if (g_activated && splitGameplayLive()) {
                splitApplyViewports((uint32_t)(uintptr_t)self, "camUpd");
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    orig_camUpdate(self, nullptr);
    if (saved.changed) restoreSpanAfterNative(saved);
    if (g_splitScreen && !native && g_activated && splitGameplayLive()) {
        __try { splitCopyVpEnv((uint32_t)(uintptr_t)self); splitApplyFov((uint32_t)(uintptr_t)self); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
}

// uIdCockpit00::addRadarMark (DX9 0x8d0bd0, thiscall, ret 0x14). Every unit's drawOnRadar
// (0x673d62) does getPlayer(0) and writes the mark only into that cockpit (p0+0x16c). Live check:
// P1 mark count 15, P2 count 0, while P2's cockpit+0x30 is already its own character. Mirror the
// mark onto P2's cockpit so addRadarMark recomputes the offset from P2. Do not redirect getPlayer(0).
typedef void (__fastcall *fn_addRadarMark)(void* self, void* edx, int a1, int a2, int a3, void* pos, int a5);
static fn_addRadarMark orig_addRadarMark = nullptr;
static int g_radarMirrorLogs = 0;
static void __fastcall hkAddRadarMark(void* self, void* edx, int a1, int a2, int a3, void* pos, int a5) {
    orig_addRadarMark(self, edx, a1, a2, a3, pos, a5);
    if (!g_splitScreen || !g_activated || !self) return;
    __try {
        uint32_t am = readU32Safe(A(GA.areaMgrGlobal));
        if (!am) return;
        uint32_t p0 = readU32Safe(am + 0x30);
        uint32_t p1 = readU32Safe(am + 0x34);
        uint32_t ck0 = p0 ? readU32Safe(p0 + 0x16c) : 0;
        uint32_t ck1 = p1 ? readU32Safe(p1 + 0x16c) : 0;
        if ((uint32_t)(uintptr_t)self != ck0 || !ck1 || ck1 == ck0) return;
        if (!ptrReadableRange(ck1, 0x40) || !readU32Safe(ck1 + 0x28) || !readU32Safe(ck1 + 0x30)) return;
        orig_addRadarMark((void*)(uintptr_t)ck1, edx, a1, a2, a3, pos, a5);
        if (g_radarMirrorLogs < 8) {
            g_radarMirrorLogs++;
            uint32_t buf = readU32Safe(ck1 + 0x711d) & 0xff;
            uint32_t cnt = 0;
            if (ptrReadableRange(ck1 + 0x70c0 + buf * 2, 2)) cnt = *(uint16_t*)(uintptr_t)(ck1 + 0x70c0 + buf * 2);
            logf("radar mirror: mark -> p2 cockpit %08x count=%u (p1 ck %08x)", ck1, cnt, ck0);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// Top/Bottom split-screen HUD size: each viewport is 1920x540, but uIdCockpit00 layout elements are
// authored for 1280x720. Element draw 0x8cd150 scales x by viewportW/1280 (1.5 on 1920x540) and y by
// viewportH/720 (0.75), so in native Top/Bottom every HUD element is stretched 2x horizontally. Elements
// with flag 0x4000 are aspect-corrected afterwards (y/h * ratio, ratio=2 here), which cancels the y
// squash (uniform 1.5). 0x8cd150 accepts an optional 4-float transform (tx,ty,sx,sy) from stack arg 6.
// In Top/Bottom live gameplay we pass:
//   - normal elements: sx=0.5, sy=1.0 -> 1.5*0.5 = 0.75*1.0 = uniform 0.75 design scale (matches a
//     540p-tall version of the 1280x720 layout; fixes the horizontal stretch), right-side elements
//     shifted by tx=1280*(1-sx)=640 so right edge pins to the viewport right.
//   - 0x4000 (non-0x8000) elements: engine scales both axes by 1.5*s, so sx=sy=0.5 for uniform 0.75;
//     vertical virtual range is 360 (aspect-doubled), bottom anchor ty=360*(1-0.5)=180.
//   - 0x8000 elements: x/y are screen-space, not multiplied by viewport scale; keep x,y and shrink
//     size to 0.75 by sx=0.5, sy=1.0 with tx=x*(1-sx), ty=0.
//   - radar cluster: extra shrink s=0.55 anchored to the top-right corner (tx=1280*(1-s), ty=0) on every
//     radar element (panels + mark slots) so blips stay aligned with the circle.
// Left/Right and native frames are untouched.
struct HudXform150 { float tx, ty, sx, sy; };
typedef void (__stdcall *fn_elemDraw150)(void* a1, void* a2, void* a3, void* elem, uint32_t lang, void* xform, float alpha);
static fn_elemDraw150 orig_elemDraw150 = nullptr;
static int g_tbHudScaleLogs = 0;
static int g_tbRadarScaleLogs = 0;
// Per-frame cache for the Top/Bottom HUD hook. The hook is called ~730 times per frame (every HUD
// element/glyph of both cockpits) from multiple MT Framework worker threads; probing core/player/
// cockpit pointers with VirtualQuery on each call cost ~87 ms/frame (11 fps). Refresh once per game
// frame (or every 250 ms) under a tiny spin lock; the first thread builds a complete snapshot, others
// reuse it. The old unsynchronized cache cleared `enabled` before probing, so concurrent draw threads
// saw enabled=false and skipped the transform -> P1's HUD flickered between scaled and native size.
struct TbHudCache {
    uint32_t frame;
    DWORD lastMs;
    bool enabled;
    uint32_t panelA[2];   // cockpit+0x7378 (radar frame element)
    uint32_t panelB[2];   // cockpit+0x737c (radar centre element)
    uint32_t markBase[2]; // cockpit+0x68 (first radar mark slot element, stride 0x90, 200 slots)
};
static TbHudCache g_tbCache = {};
static volatile LONG g_tbCacheSpin = 0;
static inline void tbCacheLock() {
    while (InterlockedCompareExchange(&g_tbCacheSpin, 1, 0) != 0) YieldProcessor();
}
static inline void tbCacheUnlock() { InterlockedExchange(&g_tbCacheSpin, 0); }
static void refreshTbHudCache() {
    tbCacheLock();
    uint32_t gf = (uint32_t)g_frame;
    DWORD now = GetTickCount();
    if (g_tbCache.frame == gf && (DWORD)(now - g_tbCache.lastMs) <= 250u) { tbCacheUnlock(); return; }
    bool en = false;
    uint32_t pa[2] = {0, 0}, pb[2] = {0, 0}, mb[2] = {0, 0};
    if (g_splitScreen && g_activated && g_optSplitHorizontal) {
        __try {
            if (splitGameplayLive() && !splitCutsceneActive() && !splitMenuActive()) en = true;
        } __except (EXCEPTION_EXECUTE_HANDLER) { en = false; }
        if (en) {
            uint32_t am = readU32Safe(A(GA.areaMgrGlobal));
            if (am >= 0x10000u) {
                for (int s = 0; s < 2; s++) {
                    uint32_t p = readU32Safe(am + (s ? 0x34u : 0x30u));
                    uint32_t ck = p ? readU32Safe(p + 0x16c) : 0;
                    if (ck < 0x10000u) continue;
                    pa[s] = readU32Safe(ck + 0x7378);
                    pb[s] = readU32Safe(ck + 0x737c);
                    mb[s] = ck + 0x68u;
                }
            }
        }
    }
    for (int i = 0; i < 2; i++) { g_tbCache.panelA[i] = pa[i]; g_tbCache.panelB[i] = pb[i]; g_tbCache.markBase[i] = mb[i]; }
    g_tbCache.enabled = en;
    g_tbCache.lastMs = GetTickCount();
    g_tbCache.frame = gf;
    tbCacheUnlock();
}
static inline bool tbElemIsRadar(const TbHudCache& c, uint32_t e, uint32_t fl, int x, int y, int w, int h) {
    if ((fl & 0x4000u) && w == 256 && h == 256 && x > 900 && y < 200) return true;
    for (int s = 0; s < 2; s++) {
        if (e == c.panelA[s] || e == c.panelB[s]) return true;
        uint32_t base = c.markBase[s];
        if (base && e >= base && e < base + 200u * 0x90u && ((e - base) % 0x90u) == 0) return true;
    }
    return false;
}
static void __stdcall hkElemDraw150(void* a1, void* a2, void* a3, void* elem, uint32_t lang, void* xform, float alpha) {
    HudXform150 xf;
    if (!xform && lang == 0 && elem && g_splitScreen && g_activated && g_optSplitHorizontal) {
        DWORD now = GetTickCount();
        if (g_tbCache.frame != (uint32_t)g_frame || (DWORD)(now - g_tbCache.lastMs) > 250u) refreshTbHudCache();
        TbHudCache snap;
        tbCacheLock();
        snap = g_tbCache;
        tbCacheUnlock();
        if (snap.enabled) {
            __try {
                uint32_t e = (uint32_t)(uintptr_t)elem;
                int x = *(int*)(uintptr_t)(e + 0x28), y = *(int*)(uintptr_t)(e + 0x2c);
                int w = *(int*)(uintptr_t)(e + 0x38), h = *(int*)(uintptr_t)(e + 0x3c);
                uint32_t fl = *(uint32_t*)(uintptr_t)(e + 0x10);
                if (w > 0 && h > 0 && w < 2048 && h < 2048) {
                    // 0x8cd150 maps virtual 1280x720 to the viewport: x by width/1280 (1.5), y by
                    // height/720 (0.75). Elements with 0x4000 are aspect-corrected afterwards
                    // (y,h * 2 on 1920x540) unless 0xa000 is also set. 0x8000 keeps x,y in screen space.
                    float sx = 0.5f, sy = 1.0f, tx = 0.0f, ty = 0.0f;
                    bool right = x > 640;
                    bool radar = tbElemIsRadar(snap, e, fl, x, y, w, h);
                    if (radar) {
                        // Extra radar shrink, all cluster elements sharing the top-right corner anchor
                        // (never the per-element bottom heuristic: lower-half blips would shift).
                        const float s = 0.55f;
                        sx = sy = s;
                        tx = 1280.0f * (1.0f - s);
                        ty = 0.0f;
                        if (g_tbRadarScaleLogs < 4) {
                            g_tbRadarScaleLogs++;
                            logf("hud tb radar: elem=%08x x=%d y=%d w=%d h=%d fl=%08x t=(%.0f,%.0f) s=%.2f",
                                 e, x, y, w, h, fl, (double)tx, (double)ty, (double)s);
                        }
                    } else if (fl & 0x8000u) {
                        // Screen-space positioned overlay: keep x,y and shrink size uniformly to 75%.
                        sx = 0.5f; sy = 1.0f;
                        tx = (float)x * (1.0f - sx);
                        ty = (float)y * (1.0f - sy);
                        if (g_tbHudScaleLogs < 6) {
                            g_tbHudScaleLogs++;
                            logf("hud tb scale: elem=%08x x=%d y=%d w=%d h=%d fl=%08x clip t=(%.0f,%.0f) sx=%.2f sy=%.2f",
                                 e, x, y, w, h, fl, (double)tx, (double)ty, (double)sx, (double)sy);
                        }
                    } else if ((fl & 0x4000u) && !(fl & 0xa000u)) {
                        // Aspect-corrected: both axes end up scaled by 1.5*s.
                        sx = 0.5f; sy = 0.5f;
                        tx = right ? 1280.0f * (1.0f - sx) : 0.0f;
                        bool bottom = y > 180;
                        ty = bottom ? 360.0f * (1.0f - sy) : 0.0f;
                        if (g_tbHudScaleLogs < 6) {
                            g_tbHudScaleLogs++;
                            logf("hud tb scale: elem=%08x x=%d y=%d w=%d h=%d fl=%08x aspect anchor=%s/%s t=(%.0f,%.0f) sx=%.2f sy=%.2f",
                                 e, x, y, w, h, fl, right ? "R" : "L", bottom ? "B" : "T", (double)tx, (double)ty, (double)sx, (double)sy);
                        }
                    } else {
                        // Normal element: final scale x=1.5*sx=0.75, y=0.75*sy=0.75 -> uniform design scale.
                        sx = 0.5f; sy = 1.0f;
                        tx = right ? 1280.0f * (1.0f - sx) : 0.0f;
                        ty = 0.0f;
                        if (g_tbHudScaleLogs < 6) {
                            g_tbHudScaleLogs++;
                            logf("hud tb scale: elem=%08x x=%d y=%d w=%d h=%d fl=%08x anchor=%s t=(%.0f,%.0f) sx=%.2f sy=%.2f",
                                 e, x, y, w, h, fl, right ? "R" : "L", (double)tx, (double)ty, (double)sx, (double)sy);
                        }
                    }
                    // Per-call stack xform: MT Framework draw calls can run concurrently on worker threads.
                    xf.tx = tx;
                    xf.ty = ty;
                    xf.sx = sx;
                    xf.sy = sy;
                    xform = &xf;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    orig_elemDraw150(a1, a2, a3, elem, lang, xform, alpha);
}

static DWORD g_pullP2At = 0; // after a cutscene ends, when to pull P2 next to P1 (0 = none)
static DWORD g_stagePullAt = 0; // after a stage reset / Mission Select load / P2 (re)adopt: pull P2 next to P1 once
static float g_lastP1Teng = -1.0f; // last P1 T-ENG sample, used to mirror drain/pickups onto P2
static int g_hdrApplied = -1;
// Apply engine HDR level live: sRender->setHDR (0x4320d0) takes 0=Low, 1=Medium, 3=High and requires the
// matching capability bit in sRender+0x1b1d0 (bit0 Low, bit2 Medium, bit1 High). Doing it through the
// engine's own setter sets the pending 0x40 flag at +0x1b1d4 so the renderer switches cleanly.
static void applyHdrMode(int uiMode) {
    uint32_t sr = readU32Safe(0xd2830c);
    if (sr < 0x10000u || !ptrReadableRange(sr + 0x1b1d0, 0x10)) { logf("hdr: sRender not readable sr=%08x", sr); return; }
    int gv = (uiMode == 2) ? 3 : (uiMode == 1 ? 1 : 0);
    uint32_t need = (uiMode == 2) ? 2u : (uiMode == 1 ? 4u : 1u);
    uint32_t caps = *(uint32_t*)(uintptr_t)(sr + 0x1b1d0);
    if (!(caps & need)) { caps |= need; *(uint32_t*)(uintptr_t)(sr + 0x1b1d0) = caps; }
    uint32_t before = *(uint32_t*)(uintptr_t)(sr + 0x1b1d8);
    typedef void (__thiscall *fn_setHdr)(void*, int);
    ((fn_setHdr)A(0x4320d0))((void*)(uintptr_t)sr, gv);
    uint32_t after = *(uint32_t*)(uintptr_t)(sr + 0x1b1d8);
    logf("hdr: mode=%d game=%d caps=%x hdr %u -> %u (sr=%08x)", uiMode, gv, caps, before, after, sr);
}
// ---- P2 loadout persistence across checkpoint / stage resets ----
// On checkpoint, retry and area transitions the engine destroys P2's character and (re)creates it
// with the default loadout (or our createUnits path calls resetLoadout). Snapshot P2's weapon slots
// (type id, clip, total ammo) while playing and recreate/restore them once the new char1 exists.
struct P2WeaponSnap { uint32_t typeId; uint16_t clip; uint16_t total; uint8_t valid; };
static P2WeaponSnap g_p2Loadout[8] = {};
static int g_p2LoadoutHas = 0;
static uint32_t g_p2LoadoutForChar = 0; // char1 this loadout has been applied to
static int g_p2LoadoutSettle = 0;       // ticks to wait before re-snapshotting after a restore
// P2 loadout persistence is for the on-foot human actor only (category b85==1). When P2 mounts a
// Vital Suit, ctrl1+0x30 becomes the VS actor (b85==2) with its own VS weapon slots: snapshotting
// or restoring P2's personal weapons onto the VS would replace the mech's cannons/missiles with
// the player's hand weapons.
static bool isOnFootHumanChar(uint32_t ch) {
    if (!ch || !charPtrOk(ch)) return false;
    if (!ptrReadableRange(ch + 0xb85, 1)) return false;
    return *(uint8_t*)(uintptr_t)(ch + 0xb85) == 1;
}
typedef void (__fastcall *fn_attachWeapon)(void* self, void* edx, uint32_t weapon, uint32_t slot);
static fn_attachWeapon orig_attachWeapon = nullptr;
static bool weaponObjInfo(uint32_t wp, uint32_t* outType) {
    if (wp < 0x10000u || !ptrReadableRange(wp + 0x1980, 0x90)) return false;
    if (!ptrReadableRange(wp + 0xb85, 4)) return false;
    uint32_t vt = *(uint32_t*)(uintptr_t)wp;
    if ((vt & 0xfff00000u) != 0x00b00000u) return false;
    uint8_t* p = (uint8_t*)(uintptr_t)(wp + 0xb85);
    uint32_t tid = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
    if ((tid >> 24) != 0x04u) return false; // uWpXX type ids are 0x04xx0000
    if (outType) *outType = tid;
    return true;
}
static void snapshotP2Loadout(uint32_t ch) {
    if (!isOnFootHumanChar(ch) || !ptrReadableRange(ch + 0xdb0, 32)) return;
    P2WeaponSnap tmp[8] = {};
    int n = 0;
    // Only normal weapon slots 0..5; slots 6/7 are special (anchor/grenade) and are recreated by
    // the engine at every checkpoint. Skipping them avoids cross-class slot mismatches.
    for (int s = 0; s < 6; s++) {
        uint32_t wp = *(uint32_t*)(uintptr_t)(ch + 0xdb0 + s * 4);
        uint32_t tid = 0;
        if (!weaponObjInfo(wp, &tid)) continue;
        tmp[s].typeId = tid;
        tmp[s].clip = *(uint16_t*)(uintptr_t)(wp + 0x1982);
        tmp[s].total = *(uint16_t*)(uintptr_t)(wp + 0x1984);
        tmp[s].valid = 1;
        n++;
    }
    if (n > 0) { memcpy(g_p2Loadout, tmp, sizeof(tmp)); g_p2LoadoutHas = 1; }
}
typedef uint32_t (__cdecl *fn_newWeaponByType)(uint32_t typeId);
static void restoreP2Loadout(uint32_t ch) {
    if (!isOnFootHumanChar(ch)) return; // never replace a Vital Suit's weapon slots with P2's loadout
    if (!g_p2LoadoutHas) { g_p2LoadoutForChar = ch; g_p2LoadoutSettle = 45; return; }
    int restored = 0, created = 0, failed = 0;
    // Mirror the engine's own loadout construction (createCharacter 0x6273bf): factory 0x66e1f0,
    // active/equipped flags (+0xbec bit31, +0xd86=1, +0x1154), ammo, then attachWeaponToSlot 0x67ef30.
    // Older restore omitted the flags and crashed at 0x7c05ad; slots >=6 are left to the engine.
    for (int s = 0; s < 6; s++) {
        if (!g_p2Loadout[s].valid) continue;
        uint32_t wantTid = g_p2Loadout[s].typeId;
        uint32_t cur = readU32Safe(ch + 0xdb0 + s * 4);
        uint32_t curTid = 0;
        bool same = weaponObjInfo(cur, &curTid) && curTid == wantTid;
        uint32_t wp = cur;
        __try {
            if (!same) {
                wp = ((fn_newWeaponByType)A(0x66e1f0))(wantTid);
                if (!wp || !weaponObjInfo(wp, nullptr)) {
                    failed++;
                    logf("P2 loadout restore: slot=%d create failed tid=%08x wp=%08x", s, wantTid, wp);
                    continue;
                }
                *(uint32_t*)(uintptr_t)(wp + 0xbec) |= 0x80000000u;
                *(uint8_t*)(uintptr_t)(wp + 0xd86) = 1;
                *(uint8_t*)(uintptr_t)(wp + 0x1154) = *(uint8_t*)(uintptr_t)(ch + 0x19);
                if (orig_attachWeapon) orig_attachWeapon((void*)(uintptr_t)ch, nullptr, wp, (uint32_t)s);
                created++;
            }
            if (ptrReadableRange(wp + 0x1982, 4)) {
                *(uint16_t*)(uintptr_t)(wp + 0x1982) = g_p2Loadout[s].clip;
                *(uint16_t*)(uintptr_t)(wp + 0x1984) = g_p2Loadout[s].total;
            }
            restored++;
        } __except (EXCEPTION_EXECUTE_HANDLER) { failed++; }
    }
    g_p2LoadoutForChar = ch;
    g_p2LoadoutSettle = 60;
    logf("P2 loadout restored: char=%08x slots=%d created=%d failed=%d", ch, restored, created, failed);
}

// Diagnostic self-test: clear P2's normal weapon slots 0..5 and let restoreP2Loadout recreate them
// from the live snapshot on the next tick (same path used after a checkpoint recreates char1).
static void testP2LoadoutRestore() {
    if (!g_activated || !g_char1 || !g_p2LoadoutHas || !orig_attachWeapon) {
        logf("cmd: testp2 needs active P2 + snapshot");
        return;
    }
    __try {
        for (int s = 0; s < 6; s++) *(uint32_t*)(uintptr_t)(g_char1 + 0xdb0 + s * 4) = 0;
        g_p2LoadoutForChar = 0;
        logf("cmd: testp2 -> cleared P2 slots 0..5, restore queued");
    } __except (EXCEPTION_EXECUTE_HANDLER) { logf("cmd: testp2 exception"); }
}

// Copy P1's current weapon loadout (slot -> weapon type + clip/total ammo) to P2. Triggered by the
// repurposed View/Select button in split mode. Mirrors the engine's own loadout construction
// (createCharacter 0x6273bf): factory 0x66e1f0(typeId), set active/equipped flags (+0xbec bit31,
// +0xd86=1, +0x1154), set ammo, then attachWeaponToSlot 0x67ef30.
static int g_viewCopyLogs = 0;
static void copyP1LoadoutToP2(uint32_t ch0, uint32_t ch1) {
    if (!ch0 || !ch1 || ch0 == ch1 || !isOnFootHumanChar(ch0) || !isOnFootHumanChar(ch1)) return;
    if (!ptrReadableRange(ch0 + 0xdb0, 32) || !ptrReadableRange(ch1 + 0xdb0, 32)) return;
    int copied = 0, created = 0, failed = 0;
    for (int s = 0; s < 8; s++) {
        uint32_t w0 = readU32Safe(ch0 + 0xdb0 + s * 4);
        uint32_t tid0 = 0;
        if (!weaponObjInfo(w0, &tid0)) continue;
        uint16_t clip0 = 0, total0 = 0;
        __try {
            clip0 = *(uint16_t*)(uintptr_t)(w0 + 0x1982);
            total0 = *(uint16_t*)(uintptr_t)(w0 + 0x1984);
        } __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
        uint32_t w1 = readU32Safe(ch1 + 0xdb0 + s * 4);
        uint32_t tid1 = 0;
        if (weaponObjInfo(w1, &tid1) && tid1 == tid0) {
            __try {
                if (ptrReadableRange(w1 + 0x1982, 4)) {
                    *(uint16_t*)(uintptr_t)(w1 + 0x1982) = clip0;
                    *(uint16_t*)(uintptr_t)(w1 + 0x1984) = total0;
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
            copied++;
            continue;
        }
        __try {
            uint32_t wp = ((fn_newWeaponByType)A(0x66e1f0))(tid0);
            if (!wp || !weaponObjInfo(wp, nullptr)) { failed++; continue; }
            *(uint32_t*)(uintptr_t)(wp + 0xbec) |= 0x80000000u;
            *(uint8_t*)(uintptr_t)(wp + 0xd86) = 1;
            *(uint8_t*)(uintptr_t)(wp + 0x1154) = *(uint8_t*)(uintptr_t)(ch0 + 0x19);
            if (ptrReadableRange(wp + 0x1982, 4)) {
                *(uint16_t*)(uintptr_t)(wp + 0x1982) = clip0;
                *(uint16_t*)(uintptr_t)(wp + 0x1984) = total0;
            }
            if (orig_attachWeapon) orig_attachWeapon((void*)(uintptr_t)ch1, nullptr, wp, (uint32_t)s);
            created++; copied++;
        } __except (EXCEPTION_EXECUTE_HANDLER) { failed++; }
    }
    if (g_viewCopyLogs < 30) {
        g_viewCopyLogs++;
        logf("view-copy: P1 loadout -> P2 ch0=%08x ch1=%08x copied=%d created=%d failed=%d", ch0, ch1, copied, created, failed);
    }
}

static void resetStageCoopState() {
    g_activated = 0; g_ctrl1 = 0; g_char1 = 0; g_char0 = 0; g_ctrl0 = 0; g_cam0 = 0; g_cam1 = 0;
    g_splitP2Creating = false; g_splitCamCfgDone = 0;
    g_hudRepairPending = 1;
    g_pullP2At = 0; g_stagePullAt = 0; g_cutSeen = 0;
    // Keep P2's captured loadout; it will be re-applied to the recreated char1.
    g_p2LoadoutForChar = 0; g_p2LoadoutSettle = 0;
    g_localDown = 0; g_remoteDown = 0; g_spectating = 0; g_bothDownTimer = 0;
    g_ckptPending = 0; g_peerRevivePending = 0; g_peerReviveSeq = 0;
    g_cutLeaderId = 0; g_cutWasLocal = 0; g_cutNeutralRemote = 0; g_cutCooldownUntil = 0;
    g_cutLastTick = -100000; g_cutSuppressLocal = 0; g_injectPadFrames = 0; g_cutFlagState = -1;
    for (int i = 0; i < 5; i++) g_peerCutPad[i] = 0;
    EnterCriticalSection(&g_netCs); InterlockedExchange(&g_haveCut, 0); LeaveCriticalSection(&g_netCs);
    resetEnemyTable();
    resetSafePos();
    resetVoidGuards();
}

static void tick() {
    processLiveCommands();
    uint32_t am = *(uint32_t*)(A(GA.areaMgrGlobal));
    if (!am) return;
    uint32_t scene = *(uint32_t*)(am + 0x24);
    uint32_t chapter = scene ? *(uint32_t*)(scene + 0x2c) : 0;
    uint32_t vt = chapter ? *(uint32_t*)chapter : 0;
    if (!scene || !chapter || !vt) {
        if (g_activated) { logf("stage transition: scene/chapter gone - resetting co-op state"); resetStageCoopState(); }
        return;
    }
    if (*(uint8_t*)(am + 0x78) == 0) {   // players created flag
        if (g_activated) { logf("stage transition: players gone (am+0x78=0) - resetting co-op state"); resetStageCoopState(); }
        return;
    }
    uint32_t p0 = *(uint32_t*)(am + 0x30);
    uint32_t p1 = *(uint32_t*)(am + 0x34);
    if (!p0 || !p1) {
        if (g_activated) { logf("stage transition: player slots gone (p0=%08x p1=%08x) - resetting co-op state", p0, p1); resetStageCoopState(); }
        return;
    }
    uint32_t ctrl0 = *(uint32_t*)(p0 + 0x160);
    uint32_t ch0 = (ctrl0 && ptrReadable4(ctrl0 + 0x30)) ? *(uint32_t*)(ctrl0 + 0x30) : 0;
    DWORD nowMs = GetTickCount();
    // Cutscene end detection: g_cutSeen is set whenever splitCutsceneActive() observed the flag (tick
    // or wndThread). When it clears, schedule pulling P2 next to P1 so cutscene repositioning of P1
    // doesn't leave P2 behind far away.
    if (g_optHdrMode != g_hdrApplied) {
        applyHdrMode(g_optHdrMode);
        g_hdrApplied = g_optHdrMode;
    }
    bool cutNow = splitCutsceneActive();
    if (g_cutSeen && !cutNow) {
        g_cutSeen = 0;
        if (g_optPullP2AfterCut) {
            g_pullP2At = nowMs + 500;
            logf("cutscene ended: P2 pull scheduled (+500 ms)");
        }
    }
    bool moved = false;
    // Stage reload / Retry / cutscene-skip stage recompute: the game swaps chapter/cPlayer/char
    // pointers (and may swap them back a moment later while tearing its temporary objects down).
    // Reset co-op state once, then hold off adopting/creating P2 until pointers stay stable.
    if (g_lastChapter != chapter || g_lastP0 != p0) {
        if (g_activated) logf("STAGE RESET detected (chapter %08x -> %08x, p0 %08x -> %08x): resetting co-op state", g_lastChapter, chapter, g_lastP0, p0);
        else if (g_lastChapter || g_lastP0) logf("stage transition: chapter/p0 moved (%08x/%08x -> %08x/%08x)", g_lastChapter, g_lastP0, chapter, p0);
        g_lastChapter = chapter; g_lastP0 = p0;
        if (g_activated) resetStageCoopState();
        moved = true;
    }
    if (!g_lastChapter) g_lastChapter = chapter;
    if (!g_lastP0) g_lastP0 = p0;
    uint16_t f0 = *(uint16_t*)(p0 + 8);
    if (!(f0 & 1) || !ctrl0 || !ch0 || !charPtrOk(ch0)) {
        if (g_activated) { logf("stage transition: P1 not ready (flags0=%04x ctrl0=%08x ch0=%08x) - holding", f0, ctrl0, ch0); resetStageCoopState(); g_settleUntil = nowMs + 300; }
        return;
    }
    // In-game Restart from the pause menu / skip recompute recreates the local controller+character
    // (maybe with the same chapter/p0). Treat any P1 pointer change as a transition too - except a
    // Vital Suit mount/dismount, where the same controller just swaps its controlled actor between
    // the on-foot human and the VS actor. Resetting co-op state there scheduled a stage P2 pull and
    // teleported P2 to P1 every time P1 entered/left a VS.
    if (g_char0 != ch0 || g_ctrl0 != ctrl0) {
        if (g_activated && ctrl0 == g_ctrl0 && g_char0 && ch0 && isVsMountSwap(g_char0, ch0)) {
            static int s_vsSwapLogs = 0;
            if (s_vsSwapLogs < 12) {
                s_vsSwapLogs++;
                logf("P1 VS mount/dismount: actor %08x -> %08x (cat %d -> %d, ctrl %08x unchanged) - not a stage reset",
                     g_char0, ch0, charCategorySafe(g_char0), charCategorySafe(ch0), ctrl0);
            }
        } else {
            if (g_activated) {
                logf("STAGE RESET detected (char0 %08x -> %08x ctrl0 %08x -> %08x): resetting co-op state", g_char0, ch0, g_ctrl0, ctrl0);
                resetStageCoopState();
                moved = true;
            } else if (g_char0 || g_ctrl0) {
                if (g_settleLogs < 40) { g_settleLogs++; logf("stage transition: P1 pointers moved (char0 %08x -> %08x ctrl0 %08x -> %08x)", g_char0, ch0, g_ctrl0, ctrl0); }
                moved = true;
            }
        }
        g_char0 = ch0; g_ctrl0 = ctrl0; g_cam0 = *(uint32_t*)(p0 + 0x164);
    }
    if (moved) g_settleUntil = nowMs + STAGE_SETTLE_MS;
    if ((int32_t)(nowMs - g_settleUntil) < 0) {
        // Game-side transition in progress: do not adopt/create P2 or run sync against half-built objects.
        g_cam0 = *(uint32_t*)(p0 + 0x164);
        return;
    }
    applyRenderModeSize();
    g_char0 = ch0; g_cam0 = *(uint32_t*)(p0 + 0x164); g_ctrl0 = ctrl0;

    // P1 debug: keep host T-ENG topped up so it never runs out (F8 option Infinite T-ENG).
    if (isHostRole() && g_optInfiniteTeng) {
        __try {
            float tmax = *(float*)(uintptr_t)(ch0 + 0x1220);
            if (tmax > 0.01f && tmax < 1.0e7f) *(float*)(uintptr_t)(ch0 + 0x1224) = tmax;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    // P2 T-ENG sync: the engine only drains/updates local slot 0's T-ENG; mirror P1's per-tick
    // delta onto P2 (drain and pickups) when Infinite T-ENG is off.
    if (g_splitScreen && !g_optInfiniteTeng && g_char1 && !splitCutsceneActive()) {
        __try {
            float t0 = *(float*)(uintptr_t)(ch0 + 0x1224);
            float t1 = *(float*)(uintptr_t)(g_char1 + 0x1224);
            if (g_lastP1Teng >= 0.0f && t0 == t0 && t1 == t1) {
                float d = t0 - g_lastP1Teng;
                if (d > -500.0f && d < 500.0f && fabsf(d) > 0.0001f) {
                    float nt = t1 - d;
                    if (nt < 0.0f) nt = 0.0f;
                    float mx = *(float*)(uintptr_t)(g_char1 + 0x1220);
                    if (mx > 0.0f && mx < 1.0e7f && nt > mx) nt = mx;
                    *(float*)(uintptr_t)(g_char1 + 0x1224) = nt;
                }
            }
            g_lastP1Teng = t0;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    } else {
        g_lastP1Teng = -1.0f;
    }
    // F8 P1 Infinite HP / P1 Unaffected: pin P1 life at max and clear death/down flags every tick so
    // scripted or non-damageCore life loss can never down him either.
    if (g_optP1InfiniteHP || g_optP1Unaffected) {
        __try {
            float lmax = *(float*)(uintptr_t)(ch0 + 0x1214);
            if (lmax > 0.01f && lmax < 1.0e7f) *(float*)(uintptr_t)(ch0 + 0x1218) = lmax;
            clearDeathFlags(ch0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    if (!g_activated) {
        uint16_t f1 = *(uint16_t*)(p1 + 8);
        if (f1 & 1) {
            // The game already recreated/kept the P2 slot (e.g. after cutscene skip / Restart): adopt it.
            uint32_t ctrl1 = *(uint32_t*)(p1 + 0x160);
            uint32_t ch1 = (ctrl1 && ptrReadable4(ctrl1 + 0x30)) ? *(uint32_t*)(ctrl1 + 0x30) : 0;
            if (ctrl1 && ch1 && charSubPtrsOk(ch1)) {
                g_ctrl1 = ctrl1; g_char1 = ch1;
                resetVoidGuards();
                logf("adopt existing P2 slot: ctrl1=%08x ch1=%08x", ctrl1, ch1);
                if (!*(uint32_t*)(p1 + 0x164)) {
                    createCameraForP2((void*)p1, 1);
                    if (g_camRepairLogs < 10) { g_camRepairLogs++; logf("camera repair: recreated P2 camera p1=%08x", p1); }
                    uint32_t c = *(uint32_t*)(p1 + 0x164);
                    if (c) setCamTarget(c, ch1);
                }
                g_cam1 = *(uint32_t*)(p1 + 0x164);
                if (g_p2LoadoutHas && g_p2LoadoutForChar != ch1) restoreP2Loadout(ch1);
                if (g_splitScreen) {
                    __try {
                        // p+0xb8 is the player's viewport index (read by camInit 0x616980 -> 0x43f700 and reset by 0x989857).
                        *(uint8_t*)(uintptr_t)(p0 + 0xb8) = (uint8_t)splitVpForSlot(0);
                        *(uint8_t*)(uintptr_t)(p1 + 0xb8) = (uint8_t)splitVpForSlot(1);
                    } __except (EXCEPTION_EXECUTE_HANDLER) {}
                    repairSplitHud(p0, p1, "adopt");
                }
                // Adopted P2 may still carry the old mission position (Mission Select / stage change):
                // schedule a one-time pull next to P1 once things settle.
                if (g_optPullP2AfterCut) g_stagePullAt = nowMs + 700;
                g_activated = 1; return;
            }
            if (g_settleLogs < 40) { g_settleLogs++; logf("P2 slot incomplete (flags1=%04x ctrl1=%08x ch1=%08x) - holding", f1, ctrl1, ch1); }
            g_settleUntil = nowMs + 300;
            return;
        }
        logf("tick: campaign stage detected, activating player 1 (p0=%08x p1=%08x ch0=%08x)", p0, p1, ch0);
        *(uint16_t*)(p1 + 8) = (uint16_t)(f1 | 1);
        for (int off = 0x54; off <= 0x68; off += 4) *(uint32_t*)(p1 + off) = *(uint32_t*)(p0 + off);
        if (g_splitScreen) {
            // p+0xb8 = viewport index: must be set before createUnits so camInit binds P2's render
            // camera core to viewport 1 and P2's cockpit/HUD draws into the right half.
            __try {
                *(uint8_t*)(uintptr_t)(p0 + 0xb8) = (uint8_t)splitVpForSlot(0);
                *(uint8_t*)(uintptr_t)(p1 + 0xb8) = (uint8_t)splitVpForSlot(1);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
            g_splitP2Creating = true;
        }
        ((fn_createUnits)(A(GA.createUnits)))((void*)p1, 1);
        g_splitP2Creating = false;
        uint32_t ctrl1 = *(uint32_t*)(p1 + 0x160);
        logf("createUnits -> ctrl1=%08x cam1=%08x hud1=%08x/%08x/%08x/%08x flags1=%04x", ctrl1, *(uint32_t*)(p1 + 0x164),
             *(uint32_t*)(p1 + 0x16c), *(uint32_t*)(p1 + 0x170), *(uint32_t*)(p1 + 0x174), *(uint32_t*)(p1 + 0x178), *(uint16_t*)(p1 + 8));
        if (!*(uint32_t*)(p1 + 0x164)) createCameraForP2((void*)p1, 1);
        if (g_splitScreen) repairSplitHud(p0, p1, "create");
        if (ctrl1) {
            ((fn_resetLoadout)(A(GA.resetLoadout)))((void*)(p1 + 4), (void*)ctrl1);
            ((fn_createCharacter)(A(GA.createCharacter)))((void*)ctrl1, 0, 0, 0);
            uint32_t ch1 = *(uint32_t*)(ctrl1 + 0x30);
            logf("createCharacter -> char1=%08x", ch1);
            ((fn_vfunc)(A(GA.setThink)))((void*)ctrl1); // uCtrlPlayer::vfunc13 (set think class)
            g_ctrl1 = ctrl1; g_char1 = ch1;
            if (ch1) {
                // exact copy of P1's uCoord transform block (both worlds start identical)
                memcpy((void*)(ch1 + 0x30), (void*)(ch0 + 0x30), 0x100);
                if (g_p2LoadoutHas) restoreP2Loadout(ch1);
            }
            uint32_t cam1 = *(uint32_t*)(p1 + 0x164);
            if (cam1 && ch1) {
                ((fn_setTarget)(A(GA.setTarget)))((void*)cam1, (void*)ch1, 0xff, 0.0f);
            }
        }
        g_cam1 = *(uint32_t*)(p1 + 0x164);
        if (g_splitScreen) {
            __try {
                *(uint8_t*)(uintptr_t)(p0 + 0xb8) = (uint8_t)splitVpForSlot(0);
                *(uint8_t*)(uintptr_t)(p1 + 0xb8) = (uint8_t)splitVpForSlot(1);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        // Newly created P2 copied P1's transform at creation time, but P1 may be repositioned by the
        // mission start script just after; pull P2 next to P1 once things settle.
        if (g_optPullP2AfterCut) g_stagePullAt = nowMs + 700;
        g_activated = 1;
    } else {
        // Stage/area transitions make the game recreate P2's controller+camera in the p1 slot while
        // p0/chapter stay the same, leaving g_ctrl1 pointing at freed memory. Re-adopt the new slot.
        uint32_t curCtrl1 = *(uint32_t*)(p1 + 0x160);
        if (curCtrl1 && curCtrl1 != g_ctrl1 && ptrReadable4(curCtrl1 + 0x30)) {
            uint32_t newCh1 = *(uint32_t*)(curCtrl1 + 0x30);
            if (newCh1 && charSubPtrsOk(newCh1)) {
                logf("P2 controller changed: ctrl1 %08x -> %08x (ch1 %08x -> %08x)", g_ctrl1, curCtrl1, g_char1, newCh1);
                g_ctrl1 = curCtrl1; g_char1 = newCh1;
                resetVoidGuards();
                if (g_p2LoadoutHas && g_p2LoadoutForChar != newCh1) restoreP2Loadout(newCh1);
            }
        }
        uint32_t ch1 = (g_ctrl1 && ptrReadable4(g_ctrl1 + 0x30)) ? *(uint32_t*)(g_ctrl1 + 0x30) : 0;
        if (!g_ctrl1 || !ch1 || !charSubPtrsOk(ch1)) {
            logf("P2 char no longer valid (ctrl1=%08x ch1=%08x) - releasing and waiting for transition", g_ctrl1, ch1);
            g_activated = 0; g_ctrl1 = 0; g_char1 = 0;
            g_settleUntil = nowMs + 600;
            return;
        }
        if (g_char1 != ch1) {
            g_char1 = ch1;
            if (g_p2LoadoutHas && g_p2LoadoutForChar != ch1) restoreP2Loadout(ch1);
        }
        // View/Select button (repurposed in split mode): copy P1's weapon loadout to P2.
        if (g_viewPressP1 || g_viewPressP2) {
            int who = g_viewPressP1 ? 1 : 2;
            g_viewPressP1 = 0; g_viewPressP2 = 0;
            if ((int32_t)(nowMs - g_settleUntil) >= 0 && !splitCutsceneActive() && !splitMenuActive()) {
                copyP1LoadoutToP2(ch0, ch1);
                logf("view button (P%d): P1 loadout copied to P2", who);
            } else {
                logf("view button (P%d): ignored during transition/cutscene", who);
            }
        }
        // Optional LB pull (both directions): LB on P1's pad pulls P2 next to P1; LB on P2's pad pulls
        // P1 next to P2. PlPad is embedded at cPlayer+0xc0; its held button mask 0 is at p+0xc8.
        if (g_splitScreen) {
            static uint32_t s_lbPrevP1 = 0, s_lbPrevP2 = 0;
            static uint32_t s_lbLastM0 = 0, s_lbLastM1 = 0;
            static int s_lbDbg = 0;
            if (g_optLbPullP2) {
                if (ptrReadableRange(p0 + 0xc8, 4)) {
                    uint32_t m0 = *(uint32_t*)(uintptr_t)(p0 + 0xc8);
                    uint32_t lb = (m0 & 0x00020000u) ? 1u : 0u;
                    if (lb && !s_lbPrevP1) {
                        if (splitPullBlocked(ch0, ch1)) {
                            static int s_lbSkipLogs1 = 0;
                            if (s_lbSkipLogs1++ < 10) logf("LB pull skipped (P1 pad): transition/dead state ch0=%08x ch1=%08x", ch0, ch1);
                        } else {
                            teleportNextTo(ch1, ch0, 200.0f);
                            restorePlayerChar(ch1);
                            logf("LB pull: P2 pulled next to P1 (m0=%08x)", m0);
                        }
                    }
                    if (m0 != s_lbLastM0 && m0 != 0 && s_lbDbg < 40) {
                        s_lbDbg++;
                        logf("pad P1 m0=%08x", m0);
                    }
                    s_lbLastM0 = m0;
                    s_lbPrevP1 = lb;
                } else {
                    s_lbPrevP1 = 0;
                }
                if (ptrReadableRange(p1 + 0xc8, 4)) {
                    uint32_t m1 = *(uint32_t*)(uintptr_t)(p1 + 0xc8);
                    uint32_t lb = (m1 & 0x00020000u) ? 1u : 0u;
                    if (lb && !s_lbPrevP2) {
                        if (splitPullBlocked(ch0, ch1)) {
                            static int s_lbSkipLogs2 = 0;
                            if (s_lbSkipLogs2++ < 10) logf("LB pull skipped (P2 pad): transition/dead state ch0=%08x ch1=%08x", ch0, ch1);
                        } else {
                            teleportNextTo(ch0, ch1, -200.0f);
                            restorePlayerChar(ch0);
                            resetVoidGuards();
                            logf("LB pull: P1 pulled next to P2 (pad2 m0=%08x)", m1);
                        }
                    }
                    if (m1 != s_lbLastM1 && m1 != 0 && s_lbDbg < 40) {
                        s_lbDbg++;
                        logf("pad P2 m0=%08x", m1);
                    }
                    s_lbLastM1 = m1;
                    s_lbPrevP2 = lb;
                } else {
                    s_lbPrevP2 = 0;
                }
            } else {
                s_lbPrevP1 = 0;
                s_lbPrevP2 = 0;
            }
        }
        // After a cutscene: pull P2 (ch1) to P1's current position/orientation (offset slightly right).
        if (g_pullP2At && (int32_t)(nowMs - g_pullP2At) >= 0) {
            if (charPtrOk(ch0) && charPtrOk(ch1)) {
                teleportNextTo(ch1, ch0, 200.0f);
                restorePlayerChar(ch1);
                resetVoidGuards();
                g_pullP2At = 0;
                logf("cutscene end: P2 pulled next to P1 (ch1=%08x -> ch0=%08x)", ch1, ch0);
            } else if ((int32_t)(nowMs - g_pullP2At) > 4000) {
                g_pullP2At = 0;
            }
        }
        // After a stage reset / Mission Select stage change / P2 (re)adopt: P2 can be left at the old
        // mission position (or miss later scripted repositioning of P1). Pull P2 next to P1 once.
        if (g_stagePullAt) {
            if (!g_optPullP2AfterCut || !g_splitScreen) {
                g_stagePullAt = 0;
            } else if ((int32_t)(nowMs - g_stagePullAt) >= 0) {
                if (splitPullBlocked(ch0, ch1) || !charPtrOk(ch0) || !charPtrOk(ch1)) {
                    if ((int32_t)(nowMs - g_stagePullAt) > 15000) {
                        logf("stage pull: timed out (blocked/invalid) ch0=%08x ch1=%08x", ch0, ch1);
                        g_stagePullAt = 0;
                    }
                } else {
                    teleportNextTo(ch1, ch0, 200.0f);
                    restorePlayerChar(ch1);
                    resetVoidGuards();
                    g_stagePullAt = 0;
                    logf("stage reset: P2 pulled next to P1 (ch1=%08x -> ch0=%08x)", ch1, ch0);
                }
            }
        }
        if (*(uint32_t*)(p1 + 0xc4) != 1) *(uint32_t*)(p1 + 0xc4) = 1;
        *(uint8_t*)(g_ctrl1 + 0x29d) = 1;
        if (g_splitScreen) {
            // P1 -> viewport 0 (left half), P2 -> viewport 1 (right half); p+0xb8 is the viewport index.
            __try {
                *(uint8_t*)(uintptr_t)(p0 + 0xb8) = (uint8_t)splitVpForSlot(0);
                *(uint8_t*)(uintptr_t)(p1 + 0xb8) = (uint8_t)splitVpForSlot(1);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }

        // Repair missing cameras (game dereferences cPlayer->camera without a null check in ctrlPost).
        if (!*(uint32_t*)(p0 + 0x164)) {
            createCameraForP2((void*)p0, 0);
            if (g_camRepairLogs < 10) { g_camRepairLogs++; logf("camera repair: recreated P1 camera p0=%08x", p0); }
            uint32_t c = *(uint32_t*)(p0 + 0x164);
            if (c) { g_cam0 = c; g_spectating = 0; setCamTarget(c, ch0); }
        } else {
            g_cam0 = *(uint32_t*)(p0 + 0x164);
        }
        if (!*(uint32_t*)(p1 + 0x164)) {
            createCameraForP2((void*)p1, 1);
            if (g_camRepairLogs < 10) { g_camRepairLogs++; logf("camera repair: recreated P2 camera p1=%08x", p1); }
            uint32_t c = *(uint32_t*)(p1 + 0x164);
            if (c) setCamTarget(c, ch1);
        }
        g_cam1 = *(uint32_t*)(p1 + 0x164);
        if (g_splitScreen) {
            recoverStuckDeathCamera(ch0, g_cam0, "P1");
            recoverStuckDeathCamera(ch1, g_cam1, "P2");
            repairSplitHud(p0, p1, "tick");
            // Ensure P2's camera gets the per-player camera preset table (0x616d30 is gated on
            // isLocalPlayer, which is now true for slot 1 in split mode). Log once per camera ptr.
            if (g_cam1 && g_cam1 != g_splitCamCfgDone) {
                typedef void (__thiscall *fn_camCfg)(void*, int);
                __try { ((fn_camCfg)A(0x616d30))((void*)(uintptr_t)g_cam1, 0); } __except (EXCEPTION_EXECUTE_HANDLER) {}
                g_splitCamCfgDone = g_cam1;
                logf("split cam1 config: cam1=%08x 994=%08x 9a4=%08x 9a8=%08x 9ac=%08x 9b4=%08x 9c8=%08x 9e0=%08x",
                     g_cam1, readU32Safe(g_cam1 + 0x994), readU32Safe(g_cam1 + 0x9a4), readU32Safe(g_cam1 + 0x9a8),
                     readU32Safe(g_cam1 + 0x9ac), readU32Safe(g_cam1 + 0x9b4), readU32Safe(g_cam1 + 0x9c8), readU32Safe(g_cam1 + 0x9e0));
            }
        }
        if (g_splitScreen && g_cam1 && g_ctrl1) {
            // The engine retargets the camera to the controlled actor when a player mounts/dismounts a
            // VS (handler 0x612ed0: ctrl+0x30 swaps between on-foot char and VS actor), but its camera
            // retarget path (0x6130b0..0x61312a) is gated on isLocalPlayer(ctrl slot) and resolves the
            // camera through 0x95cd30 (first active player = P0). So P1's camera follows him into a VS
            // while P2's cam1+0x390 stays on the retired on-foot char (now parked at 0,0,0) -> right
            // half renders empty fog and camera turning has no visible effect. Mirror the retarget.
            __try {
                if (ptrReadableRange(g_cam1, 0x3a0) && ptrReadable4(g_ctrl1 + 0x30)) {
                    uint32_t cur1 = *(uint32_t*)(uintptr_t)(g_ctrl1 + 0x30);
                    uint32_t tgt1 = *(uint32_t*)(uintptr_t)(g_cam1 + 0x390);
                    if (cur1 && cur1 != tgt1 && charPtrOk(cur1)) {
                        setCamTarget(g_cam1, cur1);
                        static int s_vsTgtLogs = 0;
                        if (s_vsTgtLogs < 20) { s_vsTgtLogs++; logf("split cam1 retarget: %08x -> %08x (cam1=%08x ctrl1=%08x)", tgt1, cur1, g_cam1, g_ctrl1); }
                    }
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
        if (g_splitScreen) {
            uint32_t sc = readU32Safe(0xd28334);
            if (sc) { __try { splitApplyViewports(sc, "tick"); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
        }

        // Enemy / NPC sync (host authority, client mirrors).
        if (g_cfgEnemySync && !g_splitScreen) {
            if (!g_unitMgr) g_unitMgr = findUnitMgrByVtable(GA.unitMgrVtable);
            updateEnemyTable();
            processEnemyNet();
            if (!isHostRole() && (g_frame % 6) == 0) clientEnemySweep();
        }
        // Campaign flag/stage state sync (host -> client; doors, waves, area-hit zones, scripts).
        if (g_cfgStateSync && !g_splitScreen) { processStateNet(); processObjSetNet(); processFlowNet(); processContNet(); }
        // Cutscene / real-time event sync (host is the leader, brings both characters together).
        handleCutscene();

        // Player 2 is the invulnerable "extra gun": keep protected character(s) topped up.
        bool hostRole = isHostRole();
        if (hostRole) {
            if (g_cfgP2Invuln && g_optP2Invuln) restorePlayerChar(ch1);   // host copy: P2 puppet never dies
        } else {
            if (g_cfgP2Invuln && g_optP2Invuln) {
                restorePlayerChar(ch0);        // client copy: local P2 never dies
                restorePlayerChar(ch1);        // client copy: host P1 puppet (real P1 damage is host-side)
            }
            // Host P1 transform is authoritative: mirror it onto our char1 every frame.
            if (g_havePos) {
                PosMsg pm;
                EnterCriticalSection(&g_netCs);
                pm = g_inPos;
                InterlockedExchange(&g_havePos, 0);
                LeaveCriticalSection(&g_netCs);
                if (pm.magic == POS_MAGIC) {
                    if (charPtrOk(ch1)) {
                        applyCharTransform(ch1, pm.c0);
                        *(uint32_t*)(uintptr_t)(ch1 + 0xd90) &= ~4u;
                        *(uint32_t*)(uintptr_t)(ch1 + 0x114c) &= ~0x1000u;
                    }
                    g_p1GroundedMs = (pm.seq & POS_SEQ_GROUNDED) ? (LONG)GetTickCount() : 0;
                }
            }
        }
        applyCharTuning(ch0);
        applyCharTuning(ch1);
        d3d9StatsTick(nowMs);
        // P2 loadout persistence: keep a live snapshot of P2's weapons/ammo once things settled; when a
        // new char1 appears (checkpoint/area reset), apply the snapshot to it. Skip while P2 is piloting
        // a Vital Suit (ctrl1+0x30 = VS actor, b85==2) so its VS weapon slots are left untouched.
        if (isOnFootHumanChar(ch1)) {
            if (g_p2LoadoutForChar != ch1) {
                if (g_p2LoadoutHas) restoreP2Loadout(ch1);
                else { g_p2LoadoutForChar = ch1; g_p2LoadoutSettle = 20; }
            }
            if (g_p2LoadoutForChar == ch1) {
                if (g_p2LoadoutSettle > 0) g_p2LoadoutSettle--;
                else snapshotP2Loadout(ch1);
            }
        }
        airAnchorPullAssist(ch0, 0);
        airAnchorPullAssist(ch1, 1);
        if (g_splitScreen) { /* single-process split-screen: no peer sync */ }
        else if (hostRole) { hostAreaSyncTick(); hostFileMirrorTick(); hostRocketProcessTick(); }
        else { clientRocketSendTick(); clientAreaSyncTick(); }
        // Void-fall protection + follower leash + P2 rescue sync (replaces the old blind teleportNextTo leash).
        // Frozen while the client is waiting to reload a new host stage snapshot (otherwise P2 gets dragged
        // into the host's new-area coordinates in the old client world and falls forever).
        if (!(g_syncPauseLoad && !hostRole)) voidGuardTick(hostRole, ch0, ch1);
        // Safe-position ring buffer: grounded leader positions, used for respawn placement.
        if ((g_frame % 30) == 0 && !g_localDown && !g_cutLocalActive && g_cutLeaderId == 0) sampleSafePos(hostRole ? ch0 : ch1);
        if (hostRole && g_lastPeer) sendPosMsg();

        // Any non-damageCore way to reach 0 life (fall, T-ENG drain): clamp too (host P1 only; P2 is protected).
        if (*(float*)(uintptr_t)(ch0 + 0x1218) <= 0.0f) {
            if (hostRole) { clampPlayerLife(ch0); markLocalDown("tick-life0"); }
        }

        // Checkpoint reached in either copy: host decides and respawns downed P1 (client gets reviveSeq).
        if (g_ckptPending) {
            int n = g_ckptPending; g_ckptPending = 0;
            logf("tick: checkpoint handled (n=%d localDown=%d remoteDown=%d host=%d)", n, g_localDown, g_remoteDown, hostRole ? 1 : 0);
            if (hostRole && (g_localDown || g_remoteDown)) {
                logf("checkpoint: respawning downed host player");
                doRespawn(true);
            }
        }
        // Peer told us it respawned at a checkpoint.
        if (g_peerRevivePending) {
            g_peerRevivePending = 0;
            if (g_localDown || g_remoteDown) {
                logf("peer revive signal: respawning locally (localDown=%d remoteDown=%d)", g_localDown, g_remoteDown);
                doRespawn(false);
            } else if (ch0 && ch1) {
                // keep the remote puppet aligned with the survivor and healthy
                teleportToSafe(ch1, ch0, 500.0f); restorePlayerChar(ch1);
                logf("peer revive signal: remote puppet realigned at last safe spot next to local survivor");
            }
        }
        // Both down: nobody can reach a checkpoint, auto-revive after ~4 s.
        if (g_localDown && g_remoteDown) {
            if (++g_bothDownTimer > 240) { logf("both players down: auto-reviving pair"); doRespawn(true); }
        } else {
            g_bothDownTimer = 0;
        }
        // Spectate: when our local player is down, point our camera at the surviving teammate.
        if (g_localDown && !g_spectating && g_cam0 && ch1) {
            setCamTarget(g_cam0, ch1);
            g_spectating = 1;
            logf("SPECTATE: local player down -> camera follows teammate ch1=%08x (cam0=%08x)", ch1, g_cam0);
        }
        if ((g_frame % 120) == 0) {
            float* a0 = (float*)(ch0 + 0x30);
            float* a1 = (float*)(ch1 + 0x30);
            uint8_t* pp1 = (uint8_t*)(p1 + 0xc0);
            logf("status: f=%d rx=%u peer=%08x rseq=%u tx=%u send=%d/%d p0=(%.0f,%.0f,%.0f) p1=(%.0f,%.0f,%.0f) pad1=(lx=%d ly=%d m0=%08x) upd=%d/%d",
                 g_frame, g_rxCount, g_lastPeer, g_remoteSeq, g_txSeq, g_lastSendRet, g_lastSendErr,
                 a0[0], a0[1], a0[2], a1[0], a1[1], a1[2],
                 *(int32_t*)(pp1 + 0x1c), *(int32_t*)(pp1 + 0x20), *(uint32_t*)(pp1 + 8), g_updCalls0, g_updCalls1);
        }
    }
}

static void __fastcall hkCtrlUpdate(void* self, void* edx) {
    (void)edx;
    uint32_t ret = (uint32_t)_ReturnAddress();
    if (self == (void*)(uintptr_t)g_ctrl1) g_updCalls1++;
    else if (self == (void*)(uintptr_t)g_ctrl0) { g_updCalls0++; g_updCaller = ret; }
    orig_ctrlUpdate(self, nullptr);
}

typedef void (__fastcall *fn_ctrlPre)(void* self, void* edx);
static fn_ctrlPre orig_ctrlPre = nullptr;
static void __fastcall hkCtrlPre(void* self, void* edx) {
    (void)edx;
    orig_ctrlPre(self, nullptr);
    if (self == (void*)(uintptr_t)g_ctrl1) *(uint8_t*)((uint8_t*)self + 0x29d) = 1;
}

// Game bug: this update (DX10 0x6cbf10 / DX9 0x628a00) dereferences cPlayer->camera (+0x164) at
// camera+0x3d9/+0x3da without a null check. After Mission Failed / Retry / unit deletion the camera
// can be gone while the control unit still ticks -> 0xc0000005 crash on Retry. Skip the update when
// the owning cPlayer has no camera; the camera is recreated in tick().
typedef void (__fastcall *fn_ctrlPost)(void* self, void* edx);
static fn_ctrlPost orig_ctrlPost = nullptr;
static int g_ctrlPostSkips = 0;
static void __fastcall hkCtrlPost(void* self, void* edx) {
    uint32_t am = *(uint32_t*)(A(GA.areaMgrGlobal));
    if (am) {
        uint32_t idx = *(uint8_t*)((uint8_t*)self + 0x2a0);
        if (idx < 16) {
            uint32_t p = *(uint32_t*)(am + 0x30 + idx * 4);
            if (!p || *(uint32_t*)(p + 0x164) == 0) {
                if (g_ctrlPostSkips < 20) { g_ctrlPostSkips++; logf("ctrlPost skip: player idx=%u p=%08x has no camera (would crash at +0x3da)", idx, p); }
                return;
            }
        }
    }
    orig_ctrlPost(self, edx);
}

static void __fastcall hkClearDeadRefs(void* self, void* edx) {
    (void)edx;
    orig_clearDeadRefs(self);
    g_frame++;
    __try { tick(); } __except (EXCEPTION_EXECUTE_HANDLER) { logf("tick exception %08x", GetExceptionCode()); }
}

// uCharacter hit wrapper (vtable slot in every uCharacter subclass, 0x681740; this=victim, 3 stack args
// a1=hit-info, a2=hit-info2, a3=attacker unit, ret 0xc). It calls damageCore 0x6809a0 AND then two more
// vtable methods ([vt+0x244] hit reaction, [vt+0x2d4] hit effect) unconditionally, so returning 0 from
// damageCore alone still let P2's bullets/grenades stagger/flash P1. Block the whole wrapper for friendly hits.
typedef void (__fastcall *fn_charHit)(void* self, void* edx, int a1, int a2, int a3);
static fn_charHit orig_charHit = nullptr;
static int g_splitHitBlocks = 0;
static int g_splitNonPlayerHitLogs = 0;
static void __fastcall hkCharHit(void* self, void* edx, int a1, int a2, int a3) {
    (void)edx;
    uint32_t victim = (uint32_t)(uintptr_t)self;
    // F8 P1 Unaffected: ignore the entire hit wrapper (no damage, no stagger/knockback, no hit flash).
    if (g_activated && victim == g_char0 && g_optP1Unaffected) return;
    if (splitIsFriendlyHit(victim, (uint32_t)a3, "hit")) {
        g_splitHitBlocks++;
        return;
    }
    if (g_splitScreen && g_activated && !isPlayerChar(victim) && g_splitNonPlayerHitLogs < 60) {
        uint32_t own = resolvePlayerAttacker((uint32_t)a3);
        if (own && isPlayerChar(own)) {
            g_splitNonPlayerHitLogs++;
            float life = 0.0f, lmax = 0.0f;
            __try {
                life = *(float*)(uintptr_t)(victim + 0x1218);
                lmax = *(float*)(uintptr_t)(victim + 0x1214);
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
            logf("split player hit on world unit: victim=%08x vt=%08x b85=%u d86=%u raw=%08x owner=%08x life=%.1f/%.1f n=%d",
                 victim, readU32Safe(victim), readU32Safe(victim + 0xb85) & 0xff, readU32Safe(victim + 0xd86) & 0xff,
                 (uint32_t)a3, own, life, lmax, g_splitNonPlayerHitLogs);
        }
    }
    orig_charHit(self, nullptr, a1, a2, a3);
}

// Life delta application: uCharacter::applyLifeDelta(this, float delta) at 0x66aa80 (thiscall, ret 4).
// damageCore converts computed damage to a negative float and calls this helper to subtract it from
// life at +0x1218 (clamped 0..lifeMax at +0x1214). We hook it so the "Shot Power" option scales damage
// inflicted by player-owned shots/weapons on non-player world units, using the engine's own death path.
typedef unsigned char (__fastcall *fn_lifeDelta)(void* self, void* edx, float delta);
static fn_lifeDelta orig_lifeDelta = nullptr;
static float g_curShotMult = 1.0f; // active multiplier while inside player-owned damageCore call
static int g_shotPowerLogs = 0;
static unsigned char __fastcall hkLifeDelta(void* self, void* edx, float delta) {
    (void)edx;
    if (g_activated && g_curShotMult > 1.0001f && delta < 0.0f && !isPlayerChar((uint32_t)(uintptr_t)self)) {
        float before = 0.0f;
        __try { before = *(float*)((uint8_t*)self + 0x1218); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        float scaled = delta * g_curShotMult;
        unsigned char r = orig_lifeDelta(self, nullptr, scaled);
        if (g_shotPowerLogs < 20) {
            g_shotPowerLogs++;
            float after = 0.0f;
            __try { after = *(float*)((uint8_t*)self + 0x1218); } __except (EXCEPTION_EXECUTE_HANDLER) {}
            logf("shot power x%.2f: victim=%08x life %.1f -> %.1f (delta %.1f -> %.1f)", (double)g_curShotMult,
                 (uint32_t)(uintptr_t)self, (double)before, (double)after, (double)delta, (double)scaled);
        }
        return r;
    }
    return orig_lifeDelta(self, edx, delta);
}

// Block friendly fire between the two co-op players.
// uCharacter::damageCore(this=victim, a1=hit pos ptr, a2=hit-info ptr, a3=attacker unit, a4) -> int (thiscall, ret 0x10).
static int g_ffSkips = 0, g_ffDiag = 0, g_huskDbg = 0;
static int __fastcall hkDamageCore(void* self, void* edx, int a1, int a2, int a3, int a4) {
    uint32_t victim = (uint32_t)(uintptr_t)self;
    uint32_t attacker = (uint32_t)a3;
    if (g_activated && isPlayerChar(victim)) {
        // F8 P1 options: Infinite HP keeps P1 alive (no life loss) while hit reactions still play;
        // Unaffected also blocks hit reactions in hkCharHit.
        if (victim == g_char0 && (g_optP1InfiniteHP || g_optP1Unaffected)) return 0;
        // Player 2 is only "extra guns": invulnerable. In the host copy char1 (P2 puppet) is protected;
        // in the client copy both characters are protected (host P1's real damage lives in the host copy).
        bool hostRole = isHostRole();
        bool protectedChar = hostRole ? (victim == g_char1) : true;
        if (g_cfgP2Invuln && g_optP2Invuln && protectedChar) return 0;
        uint32_t owner = resolveAttackerOwner(attacker);
        if (g_splitScreen) {
            if (splitIsFriendlyHit(victim, attacker, "dmg")) return 0;
        } else if (owner && owner != victim && isPlayerChar(owner)) {
            g_ffSkips++;
            if (g_ffSkips <= 25) logf("friendly-fire skipped: victim=%08x raw=%08x owner=%08x a1=%08x a2=%08x n=%d", victim, attacker, owner, (uint32_t)a1, (uint32_t)a2, g_ffSkips);
            return 0;
        }
        if (g_ffDiag < 25) {
            g_ffDiag++;
            logf("damageCore on player: victim=%08x raw=%08x owner=%08x a1=%08x a2=%08x a4=%d", victim, attacker, owner, (uint32_t)a1, (uint32_t)a2, a4);
        }
        int r = orig_damageCore(self, edx, a1, a2, a3, a4);
        float life = *(float*)(uintptr_t)(victim + 0x1218);
        if (life <= 0.0f) {
            clampPlayerLife(victim);
            if (g_downLogs < 40) {
                g_downLogs++;
                logf("lethal hit clamped: victim=%08x raw=%08x owner=%08x (was <=0, kept alive at 1)", victim, attacker, owner);
            }
            if (victim == g_char0) markLocalDown("damageCore");
        }
        return r;
    }
    if (g_activated && g_cfgEnemySync && !g_splitScreen) {
        EnemyRec* er = findEnemyByUnit(victim);
        if (er) {
            if (!isHostRole()) {
                uint8_t vteam = 0;
                __try { vteam = *(uint8_t*)(uintptr_t)(victim + 0xd86); } __except (EXCEPTION_EXECUTE_HANDLER) { vteam = 0; }
                if (vteam != 3 && vteam != 5) {
                    // friendly squad NPC / story unit: client copy never damages or kills it (host snapshot drives it)
                    return 0;
                }
                // Client enemies never die locally: run the native damage with a temporary huge life buffer so
                // the engine never enters its death FSM/ragdoll/drop cleanup on the client. Compute the damage
                // from the buffered delta, restore a non-lethal local life, and let the host decide the kill.
                float before = 0.0f, oldMax = 0.0f;
                __try {
                    before = *(float*)(uintptr_t)(victim + 0x1218);
                    oldMax = *(float*)(uintptr_t)(victim + 0x1214);
                } __except (EXCEPTION_EXECUTE_HANDLER) {}
                if (!(oldMax > 0.0f) || oldMax > 1.0e7f) oldMax = before > 0.0f ? before : 1000.0f;
                if (before < 1.0f) before = 1.0f;
                const float boost = 1000000.0f;
                __try {
                    *(float*)(uintptr_t)(victim + 0x1214) = oldMax + boost;
                    *(float*)(uintptr_t)(victim + 0x1218) = before + boost;
                } __except (EXCEPTION_EXECUTE_HANDLER) {}
                int r = orig_damageCore(self, edx, a1, a2, a3, a4);
                float lost = 0.0f;
                __try {
                    float afterB = *(float*)(uintptr_t)(victim + 0x1218);
                    lost = (before + boost) - afterB;
                    if (lost < 0.0f) lost = 0.0f;
                    if (lost > 100000.0f) lost = 100000.0f;
                    float nl = before - lost;
                    if (nl < 1.0f) nl = 1.0f;
                    *(float*)(uintptr_t)(victim + 0x1214) = oldMax;
                    *(float*)(uintptr_t)(victim + 0x1218) = nl;
                    *(uint32_t*)(uintptr_t)(victim + 0xd90) &= ~4u;
                    *(uint32_t*)(uintptr_t)(victim + 0x114c) &= ~0x1000u;
                } __except (EXCEPTION_EXECUTE_HANDLER) {}
                if (lost > 0.01f && !(er->state & 2)) {
                    int dmg = (int)(lost + 0.5f); if (dmg < 1) dmg = 1;
                    sendDmgMsg(er->typeId, er->seq, dmg);
                }
                return r;
            } else {
                uint32_t prevVt = 0, prevFlags = 0; float before = 0.0f;
                __try {
                    prevVt = *(uint32_t*)(uintptr_t)victim;
                    prevFlags = *(uint32_t*)(uintptr_t)(victim + 4);
                    before = *(float*)(uintptr_t)(victim + 0x1218);
                } __except (EXCEPTION_EXECUTE_HANDLER) {}
                int r = orig_damageCore(self, edx, a1, a2, a3, a4);
                uint32_t vtNow = 0, flagsNow = 0; float after = 0.0f; uint8_t vcat = 0, vteam = 0;
                __try {
                    vtNow = *(uint32_t*)(uintptr_t)victim;
                    flagsNow = *(uint32_t*)(uintptr_t)(victim + 4);
                    after = *(float*)(uintptr_t)(victim + 0x1218);
                    vcat = *(uint8_t*)(uintptr_t)(victim + 0xb85);
                    vteam = *(uint8_t*)(uintptr_t)(victim + 0xd86);
                } __except (EXCEPTION_EXECUTE_HANDLER) {}
                float lmax = 0.0f;
                __try { lmax = *(float*)(uintptr_t)(victim + 0x1214); } __except (EXCEPTION_EXECUTE_HANDLER) {}
                // A "husk" is a static destructible Akrid body: life is always 0 / lifeMax 0 and the break
                // is driven by the damageCore call itself. A living wave Akrid (00b363d0, life 7500) is
                // team3 too, but only its killing hit is a lethal; non-lethal damage reaches the client
                // through the snapshot life value.
                bool isHusk = (vcat == 3 && vteam == 3) && (before <= 0.0f || lmax <= 0.0f);
                bool deadNow = ((flagsNow & 7) != 2) || (vtNow != prevVt) || (!isHusk && after <= 0.0f);
                if (isHusk) {
                    // Husk: life is always 0; every hit is forwarded so the client replays the same
                    // damageCore call on its live copy (the hit that breaks it on the host breaks it there too).
                    sendLethalMsg(victim, a1, a2, a3, a4);
                    if (deadNow) markEnemyDeadByUnit(victim);
                } else if (deadNow) {
                    if (markEnemyDeadByUnit(victim)) sendLethalMsg(victim, a1, a2, a3, a4);
                }
                if (isHusk && g_huskDbg < 40) {
                    g_huskDbg++;
                    logf("husk dmgCore: victim=%08x r=%d life %.1f->%.1f vt %08x->%08x flags %08x->%08x deadNow=%d state=%d", victim, r, before, after, prevVt, vtNow, prevFlags, flagsNow, (int)deadNow, (int)er->state);
                }
                return r;
            }
        }
    }
    bool scaleShot = false;
    if (g_splitScreen && g_activated && g_optShotPower > 1.0001f && !isPlayerChar(victim)) {
        uint32_t own = resolvePlayerAttacker(attacker);
        if (own && isPlayerChar(own)) {
            scaleShot = true;
            if (g_shotPowerLogs < 6) {
                g_shotPowerLogs++;
                logf("shot power armed: victim=%08x raw=%08x rawvt=%08x own=%08x mult=%.2f", victim, attacker, readU32Safe(attacker), own, (double)g_optShotPower);
            }
        } else if (g_shotPowerLogs < 12 && g_splitNonPlayerHitLogs > 0 && g_splitNonPlayerHitLogs < 5) {
            g_shotPowerLogs++;
            logf("shot power unresolved: victim=%08x raw=%08x rawvt=%08x", victim, attacker, readU32Safe(attacker));
        }
    }
    if (scaleShot) g_curShotMult = g_optShotPower;
    int r = orig_damageCore(self, edx, a1, a2, a3, a4);
    if (scaleShot) g_curShotMult = 1.0f;
    return r;
}

typedef void (__fastcall *fn_actContinuePoint)(void* self, void* edx);
static fn_actContinuePoint orig_actContinuePoint = nullptr;
static void __fastcall hkActContinuePoint(void* self, void* edx) {
    orig_actContinuePoint(self, edx);
    g_ckptPending++;
    logf("checkpoint: actContinuePoint reached (pending=%d) self=%08x", g_ckptPending, (uint32_t)(uintptr_t)self);
    if (g_activated && isHostRole()) sendContMsg((uint32_t)(uintptr_t)self);
}

// uCharacter::attachWeaponToSlot(this=char, weapon, slot) - DX9 0x67ef30, ret 8.
// Writes char+0xdb0[slot] and is used for pickup swaps, holster swaps and resets.
static void __fastcall hkAttachWeapon(void* self, void* edx, uint32_t weapon, uint32_t slot) {
    uint32_t ch = (uint32_t)(uintptr_t)self;
    uint32_t old = 0, wvt = 0;
    if (ch == g_char0 || ch == g_char1) {
        if (slot < 8) old = *(uint32_t*)(uintptr_t)(ch + 0xdb0 + slot * 4);
        if (weapon) wvt = *(uint32_t*)(uintptr_t)weapon;
    }
    orig_attachWeapon(self, edx, weapon, slot);
    if (ch == g_char0 || ch == g_char1) {
        logf("attachWeaponToSlot: ch=%08x slot=%u old=%08x new=%08x newvt=%08x", ch, slot, old, weapon, wvt);
    }
}

// Weapon shot virtuals (DX9 vtable slot 334? resolved from weapon vtables at runtime: MG 0x7c55f0,
// Shotgun 0x7c78f0, Grenade throw 0x7c9230, generic W 0x7cd5b0). Suppress local projectile creation
// for the remote puppet character (g_char1): the authoritative copy of that player runs in the other
// process. This removes ghost bullets/grenades spawned from the wrong camera/player position.
typedef void (__fastcall *fn_shotVirtual)(void* self, void* edx);
static fn_shotVirtual orig_shot_mg = nullptr, orig_shot_sg = nullptr, orig_shot_gr = nullptr, orig_shot_w = nullptr;
static int g_shotSuppressLogs = 0;
static bool weaponIsPuppetGun(uint32_t wp) {
    if (g_splitScreen) return false; // split-screen: P2 is a real local player in this process, never a puppet
    if (!wp || !g_char1) return false;
    for (int s = 0; s < 8; s++) {
        if (s == 6) continue; // anchor
        uint32_t p = 0;
        __try { p = *(uint32_t*)(uintptr_t)(g_char1 + 0xdb0 + s * 4); } __except (EXCEPTION_EXECUTE_HANDLER) { p = 0; }
        if (p == wp) return true;
    }
    return false;
}
static bool suppressPuppetShot(void* self) {
    if (g_splitScreen) return false; // split-screen: P2's shots must create real projectiles and hit the world
    uint32_t wp = (uint32_t)(uintptr_t)self;
    if (!g_activated || !weaponIsPuppetGun(wp)) return false;
    if (g_shotSuppressLogs < 30) {
        g_shotSuppressLogs++;
        uint32_t vt = 0; __try { vt = *(uint32_t*)(uintptr_t)wp; } __except (EXCEPTION_EXECUTE_HANDLER) {}
        logf("suppressed puppet shot: wp=%08x vt=%08x host=%d", wp, vt, isHostRole() ? 1 : 0);
    }
    return true;
}
static void __fastcall hkShotMG(void* self, void* edx) { markShotFromWeapon(self); if (suppressPuppetShot(self)) return; orig_shot_mg(self, edx); }
static void __fastcall hkShotSG(void* self, void* edx) { markShotFromWeapon(self); if (suppressPuppetShot(self)) return; orig_shot_sg(self, edx); }
static void __fastcall hkShotGR(void* self, void* edx) { markShotFromWeapon(self); if (suppressPuppetShot(self)) return; orig_shot_gr(self, edx); }
static void __fastcall hkShotW(void* self, void* edx)  { markShotFromWeapon(self); if (suppressPuppetShot(self)) return; orig_shot_w(self, edx); }

static void __fastcall hkFlowSetStage(void* self, void* edx, int arg) {
    orig_flowSetStage(self, edx, arg);
    if (g_activated && isHostRole() && arg != -1) {
        static int lastArg = -999; static DWORD lastTick = 0;
        if (arg != lastArg || GetTickCount() - lastTick > 500) { lastArg = arg; lastTick = GetTickCount(); sendFlowMsg(0, arg, 0); }
    }
}
static void __fastcall hkFlowLoadArea(void* self, void* edx, int a1, int a2) {
    orig_flowLoadArea(self, edx, a1, a2);
    if (g_activated && isHostRole()) sendFlowMsg(1, a1, a2);
}

// sAreaSet / cObjSetControl ObjSet activation (DX9 0x5b9550, thiscall(this, record), ret 4).
typedef void (__fastcall *fn_actObjSet)(void* self, void* edx, void* rec);
static fn_actObjSet orig_actObjSet = nullptr;
static void __fastcall hkActObjSet(void* self, void* edx, void* rec) {
    if (g_activated && !isHostRole()) {
        // Client's own wave triggers (records with real enemy group ids) must not spawn enemy waves:
        // the host is authoritative and sends the full spawn-group requests via ObjSetMsg -> 0x950480.
        // Non-wave activations (no valid group id: parked VS vehicles, stage objects, static props) are
        // allowed to run natively so the client world gets the same vehicles/props as the host.
        int16_t g[4] = { -1, -1, -1, -1 };
        uint16_t ctrl = 0; bool ok = false;
        if (rec) {
            __try {
                memcpy(g, (uint8_t*)rec + 0xc4, 8);
                ctrl = *(uint16_t *)((uint8_t *)rec + 0xcc);
                ok = true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
        }
        bool hasGroup = false;
        if (ok) for (int i = 0; i < 4; i++) if (g[i] >= 0 && g[i] < 128) hasGroup = true;
        if (!ok || !hasGroup) {
            static int sAllowLogs = 0;
            if (sAllowLogs < 20) { sAllowLogs++; logf("actObjSet: client allowed static spawn ctrl=%u groups=(%d,%d,%d,%d)", ctrl, g[0], g[1], g[2], g[3]); }
            orig_actObjSet(self, edx, rec);
            return;
        }
        static int sSkipLogs = 0;
        if (sSkipLogs < 20) { sSkipLogs++; logf("actObjSet: suppressed local client wave spawn ctrl=%u groups=(%d,%d,%d,%d)", ctrl, g[0], g[1], g[2], g[3]); }
        return;
    }
    uint32_t sm = *(uint32_t*)(A(GA.mainGlobal));
    int32_t groups[4] = {-1, -1, -1, -1};
    uint32_t ctrl = 0, before[4] = {0,0,0,0};
    bool have = false;
    if (g_activated && isHostRole() && rec && sm) {
        __try {
            int16_t g[4];
            memcpy(g, (void*)((uint8_t*)rec + 0xc4), 8);
            for (int i = 0; i < 4; i++) groups[i] = g[i];
            ctrl = *(uint16_t*)((uint8_t*)rec + 0xcc);
            for (int i = 0; i < 4; i++) {
                int grp = groups[i];
                before[i] = (grp >= 0 && grp < 128) ? *(uint32_t*)(uintptr_t)(sm + 0x10454 + (grp >> 5) * 4) : 0;
            }
            have = true;
        } __except (EXCEPTION_EXECUTE_HANDLER) { have = false; }
    }
    if (g_activated && isHostRole()) g_capReqN = 0;
    orig_actObjSet(self, edx, rec);
    if (have && ctrl == 0) {
        // Send only the groups whose enemySet bit actually flipped 0 -> 1 in this call (real new spawn).
        int32_t newly[4] = {-1, -1, -1, -1};
        bool any = false;
        __try {
            for (int i = 0; i < 4; i++) {
                int grp = groups[i];
                if (grp < 0 || grp >= 128) continue;
                uint32_t mask = 0x80000000u >> (grp & 31);
                uint32_t after = *(uint32_t*)(uintptr_t)(sm + 0x10454 + (grp >> 5) * 4);
                if ((before[i] & mask) == 0 && (after & mask) != 0) { newly[i] = grp; any = true; }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { any = false; }
        if (any) sendObjSetMsg(newly, 0);
    }
}

// Cutscene detectors: uRealEventCtrl::update (DX10 0x6b2360 / DX9 0x60eea0) and
// cEventExecPuppetDemo::update (DX10 0x9f2ef0 / DX9 0x94fab0) are called every frame while a
// scripted event / cutscene is running.
typedef void (__fastcall *fn_cutUpdate)(void* self, void* edx);
static fn_cutUpdate orig_realEventUpdate = nullptr;
static fn_cutUpdate orig_puppetDemoUpdate = nullptr;
static void __fastcall hkRealEventUpdate(void* self, void* edx) {
    // NOTE: this slot (uRealEventCtrl vfunc 6) is only ref-cleanup, called every frame even in normal
    // gameplay; do NOT use it as a cutscene signal (it glued the players together at mission start).
    orig_realEventUpdate(self, edx);
}
static void __fastcall hkPuppetDemoUpdate(void* self, void* edx) {
    g_cutLastTick = g_frame;
    orig_puppetDemoUpdate(self, edx);
}

// Keep running while another window has focus (local multi-instance test / alt-tab).
static WNDPROC g_origWndProc = nullptr;
static int g_wmsgLog = 0;
static LRESULT CALLBACK hkWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == 0x0002) resetScreenGamma(); // WM_DESTROY: restore display gamma/brightness on game exit
    // Local multi-instance focus lock: make every instance believe its window is always active,
    // so both controllers keep working without clicking each monitor (replaces Nucleus ProtoInput).
    if (m == 0x0006 || m == 0x0007 || m == 0x0008 || m == 0x001C || m == 0x0086) {
        if (g_wmsgLog < 300) { g_wmsgLog++; logf("wmsg %04x w=%04x l=%08x", m, (uint32_t)w, (uint32_t)l); }
        if (m == 0x0006) { // WM_ACTIVATE: never deactivate
            if (LOWORD(w) == 0) w = 1;
            return CallWindowProcW(g_origWndProc, h, m, w, l);
        }
        if (m == 0x001C) return CallWindowProcW(g_origWndProc, h, m, 1, l); // WM_ACTIVATEAPP -> TRUE
        if (m == 0x0086) return CallWindowProcW(g_origWndProc, h, m, 1, l); // WM_NCACTIVATE -> TRUE
        if (m == 0x0008) return 0;          // WM_KILLFOCUS: swallow
        if (m == 0x0007) return 0;          // WM_SETFOCUS: swallow
    }
    return CallWindowProcW(g_origWndProc, h, m, w, l);
}
static HWND g_gameHwnd = nullptr;
static BOOL CALLBACK findGameWndProc(HWND h, LPARAM) {
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    if (pid != GetCurrentProcessId()) return TRUE;
    if (!IsWindowVisible(h)) return TRUE;
    char title[256] = {0}; GetWindowTextA(h, title, sizeof(title));
    if (strstr(title, "Lost Planet") || strstr(title, "LOST PLANET")) { g_gameHwnd = h; return FALSE; }
    return TRUE;
}
// ---- D3D9 double-wide backbuffer for the two-monitor layout ----
// The game clamps config resolution to the primary monitor (1920x1080) and rewrites config.ini, so a
// 3840x1080 borderless window alone only stretched the 1920x1080 backbuffer. Hook Direct3DCreate9
// (via the exe IAT, 0xafc3c4) to wrap IDirect3D9::CreateDevice and IDirect3DDevice9::Reset and force
// the presentation backbuffer to the full virtual desktop (3840x1080 windowed) when two monitors are
// side by side. The engine's viewport helper 0x4450c0 reads its screen size from the renderer object
// [0xd28330]+0x44/+0x48/+0x50/+0x54; those fields are kept in sync with the same size so mode 4/5
// viewports become full 1920x1080 each (P1 monitor 1, P2 monitor 2) with correct 16:9 aspect.
typedef void* (WINAPI *fn_D3DCreate9)(UINT);
typedef HRESULT (WINAPI *fn_CreateDevice9)(void* self, UINT adapter, int devtype, HWND hFocus, DWORD flags, void* pp, void** ppDev);
typedef HRESULT (WINAPI *fn_Reset9)(void* self, void* pp);
typedef HRESULT (WINAPI *fn_SetViewport9)(void* self, const void* vp);
typedef HRESULT (WINAPI *fn_GetViewport9)(void* self, void* vp);
typedef HRESULT (WINAPI *fn_Clear9)(void* self, DWORD count, const void* rects, DWORD flags, DWORD color, float z, DWORD stencil);
typedef HRESULT (WINAPI *fn_SetTransform9)(void* self, int state, const void* matrix);
typedef HRESULT (WINAPI *fn_SetScissorRect9)(void* self, const void* rect);
struct D3DVIEWPORT9L { uint32_t X, Y, Width, Height; float MinZ, MaxZ; };
static fn_D3DCreate9 orig_d3dCreate9 = nullptr;
static fn_CreateDevice9 orig_d3dCreateDevice = nullptr;
static fn_Reset9 orig_d3dReset = nullptr;
static fn_SetViewport9 orig_d3dSetViewport = nullptr;
static fn_GetViewport9 orig_d3dGetViewport = nullptr;
static fn_Clear9 orig_d3dClear = nullptr;
static fn_SetTransform9 orig_d3dSetTransform = nullptr;
static fn_SetScissorRect9 orig_d3dSetScissorRect = nullptr;
static int g_d3d9VtPatched = 0;
static int g_d3d9DevVtPatched = 0;
static int g_d3d9SetVpLogs = 0;
static int g_d3d9ClearLogs = 0;
static int g_d3d9ScissorLogs = 0;
static int g_d3d9ProjLogs = 0;
static int g_d3d9SetVpHooked = 0;
static int g_d3d9ClearHooked = 0;
static volatile LONG g_vpSetL = 0, g_vpSetR = 0, g_vpSetO = 0;
static volatile LONG g_clrL = 0, g_clrR = 0, g_clrO = 0;
static volatile LONG g_scissorX = -1, g_scissorW = -1;
static volatile LONG g_vpForceLogs = 0;
static volatile LONG g_effVpX = 0, g_effVpY = 0, g_effVpW = 0, g_effVpH = 0;
static volatile LONG g_drawVpL = 0, g_drawVpR = 0, g_drawVpFull = 0, g_drawVpO = 0;
static volatile LONG g_drawScL = 0, g_drawScR = 0, g_drawScFull = 0, g_drawScO = 0;
typedef HRESULT (WINAPI *fn_DrawPrim9)(void* self, int ptype, unsigned startVertex, unsigned primCount);
typedef HRESULT (WINAPI *fn_DrawIdxPrim9)(void* self, int ptype, int baseVertex, unsigned minIndex, unsigned numVerts, unsigned startIndex, unsigned primCount);
typedef HRESULT (WINAPI *fn_SetVSCF9)(void* self, UINT startReg, const float* data, UINT count);
static fn_DrawPrim9 orig_d3dDrawPrim = nullptr;
static fn_DrawIdxPrim9 orig_d3dDrawIdx = nullptr;
static fn_SetVSCF9 orig_d3dSetVSCF = nullptr;
typedef HRESULT (WINAPI *fn_CreateTexture9)(void* self, UINT w, UINT h, UINT levels, DWORD usage, int fmt, int pool, void** ppTex, void** pShared);
typedef HRESULT (WINAPI *fn_CreateRenderTarget9)(void* self, UINT w, UINT h, int fmt, int ms, DWORD msq, BOOL lockable, void** ppSurf, void** pShared);
typedef HRESULT (WINAPI *fn_CreateDepthStencil9)(void* self, UINT w, UINT h, int fmt, int ms, DWORD msq, BOOL discard, void** ppSurf, void** pShared);
static fn_CreateTexture9 orig_d3dCreateTexture = nullptr;
static fn_CreateRenderTarget9 orig_d3dCreateRT = nullptr;
static fn_CreateDepthStencil9 orig_d3dCreateDS = nullptr;
static int g_rtSizeLogs = 0;
static int g_vscfLogs = 0;
static INT_PTR g_drawSampleCounter = 0;
static int g_d3d9SpanLogs = 0;
// Actual backbuffer size reported by a successful CreateDevice/Reset under our hook. The renderer /
// screen-manager sync and the span window must follow this, not a hardcoded 3840, so a failed force
// falls back cleanly instead of rendering size-mismatched/stretched.
// Replace one entry in a real COM vtable in place (d3d9.dll vtable pages are read-only; flip page
// protection for the write and restore it). This keeps every other vtable slot intact - copying the
// IDirect3D9 vtable into a private fake table broke internal d3d9 calls that use extra slots beyond
// the public 17 methods (crashed at EIP 0 inside d3d9 GetAdapterDisplayMode).
static bool patchVtableSlot(void** vtable, int slot, void* newFn, void** oldFn) {
    if (!vtable || slot < 0 || slot > 255) return false;
    void** entry = &vtable[slot];
    DWORD op = 0;
    if (!VirtualProtect(entry, 4, PAGE_READWRITE, &op)) return false;
    if (oldFn) *oldFn = *entry;
    *entry = newFn;
    VirtualProtect(entry, 4, op, &op);
    return true;
}
static bool splitSpanActive(int* outW, int* outH) {
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    int mon = GetSystemMetrics(SM_CMONITORS);
    if (mon < 2 || vw < 2560 || vh < 700) return false;
    if (outW) *outW = vw;
    if (outH) *outH = vh;
    return true;
}
static bool patchPresentParams(void* ppv, const char* where, int* outW, int* outH) {
    if (outW) *outW = 0;
    if (outH) *outH = 0;
    if (!g_splitScreen || !g_optTwoScreens || !ppv) return false;
    int vw = 0, vh = 0;
    if (!splitSpanActive(&vw, &vh)) {
        if (g_d3d9SpanLogs < 12) { g_d3d9SpanLogs++; logf("d3d9 %s: span inactive, leaving PresentParameters untouched", where); }
        return false;
    }
    uint32_t* pp = (uint32_t*)ppv;
    if (g_d3d9SpanLogs < 12) {
        g_d3d9SpanLogs++;
        logf("d3d9 %s BEFORE: backbuffer %ux%u fmt=%08x count=%u windowed=%u hwnd=%08x -> forcing %dx%d windowed",
             where, pp[0], pp[1], pp[2], pp[3], pp[8], pp[7], vw, vh);
    }
    pp[0] = (uint32_t)vw; pp[1] = (uint32_t)vh;
    pp[8] = 1;      // Windowed = TRUE
    pp[12] = 0;     // FullScreen_RefreshRateInHz = 0 for windowed
    if (outW) *outW = vw;
    if (outH) *outH = vh;
    return true;
}
// Diagnostic hooks: count SetViewport / Clear per half (left X=0 vs right X=backbuffer/2).
// No forcing yet - this is the P2 isolation test requested.
static void classifyVpRect(const D3DVIEWPORT9L* vp, volatile LONG* left, volatile LONG* right, volatile LONG* other) {
    if (!vp) { InterlockedIncrement(other); return; }
    if (vp->X == 0 && vp->Width == (uint32_t)(g_actualBackbufferW / 2) && g_actualBackbufferW >= 1280) InterlockedIncrement(left);
    else if ((int)vp->X == g_actualBackbufferW / 2 && vp->Width == (uint32_t)(g_actualBackbufferW / 2) && g_actualBackbufferW >= 1280) InterlockedIncrement(right);
    else InterlockedIncrement(other);
}
static void d3d9StatsTick(DWORD nowMs) {
    if (!(g_d3d9SetVpHooked || g_d3d9ClearHooked)) return;
    static DWORD s_statsLast = 0;
    if (!s_statsLast) s_statsLast = nowMs;
    if ((DWORD)(nowMs - s_statsLast) >= 2000) {
        s_statsLast = nowMs;
        logf("d3d9 stats/2s: SetViewport L=%ld R=%ld O=%ld | Clear L=%ld R=%ld O=%ld",
             (long)InterlockedExchange(&g_vpSetL, 0), (long)InterlockedExchange(&g_vpSetR, 0), (long)InterlockedExchange(&g_vpSetO, 0),
             (long)InterlockedExchange(&g_clrL, 0), (long)InterlockedExchange(&g_clrR, 0), (long)InterlockedExchange(&g_clrO, 0));
        logf("d3d9 draw sample/2s: effVp L=%ld R=%ld Full=%ld O=%ld | scissor Full=%ld L=%ld R=%ld O=%ld",
             (long)InterlockedExchange(&g_drawVpL, 0), (long)InterlockedExchange(&g_drawVpR, 0), (long)InterlockedExchange(&g_drawVpFull, 0), (long)InterlockedExchange(&g_drawVpO, 0),
             (long)InterlockedExchange(&g_drawScFull, 0), (long)InterlockedExchange(&g_drawScL, 0), (long)InterlockedExchange(&g_drawScR, 0), (long)InterlockedExchange(&g_drawScO, 0));
    }
}
static void sampleDrawState() {
    if (!g_activated) return;
    if ((++g_drawSampleCounter & 0x3F) != 0) return;
    int x = (int)g_effVpX, w = (int)g_effVpW, bw = g_actualBackbufferW;
    if (bw < 1280 || w <= 0) return;
    if (x == 0 && w == bw) InterlockedIncrement(&g_drawVpFull);
    else if (x == 0 && w == bw / 2) InterlockedIncrement(&g_drawVpL);
    else if (x == bw / 2 && w == bw / 2) InterlockedIncrement(&g_drawVpR);
    else InterlockedIncrement(&g_drawVpO);
    int sx = (int)g_scissorX, sw = (int)g_scissorW;
    if (sx == 0 && sw >= bw) InterlockedIncrement(&g_drawScFull);
    else if (sx == 0 && sw > bw / 2) InterlockedIncrement(&g_drawScL);
    else if (sx == 0 && sw == bw / 2) InterlockedIncrement(&g_drawScL);
    else if (sx >= bw / 2) InterlockedIncrement(&g_drawScR);
    else InterlockedIncrement(&g_drawScO);
}
static HRESULT WINAPI hkDrawPrim9(void* self, int ptype, unsigned startVertex, unsigned primCount) {
    sampleDrawState();
    return orig_d3dDrawPrim ? orig_d3dDrawPrim(self, ptype, startVertex, primCount) : E_FAIL;
}
static HRESULT WINAPI hkDrawIdxPrim9(void* self, int ptype, int baseVertex, unsigned minIndex, unsigned numVerts, unsigned startIndex, unsigned primCount) {
    sampleDrawState();
    return orig_d3dDrawIdx ? orig_d3dDrawIdx(self, ptype, baseVertex, minIndex, numVerts, startIndex, primCount) : E_FAIL;
}
static HRESULT WINAPI hkSetVSCF9(void* self, UINT startReg, const float* data, UINT count) {
    return orig_d3dSetVSCF ? orig_d3dSetVSCF(self, startReg, data, count) : E_FAIL;
}
// Scene render-target resize: the engine creates its scene color/depth targets from the 1920x1080
// config size even when the presentation backbuffer is forced to 3840x1080; composite then maps the
// two halves to UV 0..0.5 / 0.5..1.0 of a 1920 target, putting every centered camera at the seam.
// Force render-target textures / surfaces created at 1920x1080 to the actual backbuffer size.
static HRESULT WINAPI hkCreateTexture9(void* self, UINT w, UINT h, UINT levels, DWORD usage, int fmt, int pool, void** ppTex, void** pShared) {
    void* ra = _ReturnAddress();
    if (g_actualBackbufferW >= 2560 && w == 1920 && h == 1080 && (usage & 0x1u)) {
        if (g_rtSizeLogs < 30) { g_rtSizeLogs++; logf("d3d9 CreateTexture RT 1920x1080 usage=%08x fmt=%d levels=%u caller=%08x", usage, fmt, levels, (uint32_t)(uintptr_t)ra); }
    }
    return orig_d3dCreateTexture ? orig_d3dCreateTexture(self, w, h, levels, usage, fmt, pool, ppTex, pShared) : E_FAIL;
}
static HRESULT WINAPI hkCreateRenderTarget9(void* self, UINT w, UINT h, int fmt, int ms, DWORD msq, BOOL lockable, void** ppSurf, void** pShared) {
    void* ra = _ReturnAddress();
    if (g_actualBackbufferW >= 2560 && w == 1920 && h == 1080) {
        if (g_rtSizeLogs < 30) { g_rtSizeLogs++; logf("d3d9 CreateRenderTarget 1920x1080 fmt=%d ms=%d lock=%d caller=%08x", fmt, ms, (int)lockable, (uint32_t)(uintptr_t)ra); }
    }
    HRESULT hr = orig_d3dCreateRT ? orig_d3dCreateRT(self, w, h, fmt, ms, msq, lockable, ppSurf, pShared) : E_FAIL;
    if (SUCCEEDED(hr) && w >= 2560 && h >= 1000) g_sceneTargetsReady = 1;
    return hr;
}
static HRESULT WINAPI hkCreateDepthStencil9(void* self, UINT w, UINT h, int fmt, int ms, DWORD msq, BOOL discard, void** ppSurf, void** pShared) {
    void* ra = _ReturnAddress();
    if (g_actualBackbufferW >= 2560 && w == 1920 && h == 1080) {
        if (g_rtSizeLogs < 30) { g_rtSizeLogs++; logf("d3d9 CreateDepthStencil 1920x1080 fmt=%d ms=%d caller=%08x", fmt, ms, (uint32_t)(uintptr_t)ra); }
    }
    return orig_d3dCreateDS ? orig_d3dCreateDS(self, w, h, fmt, ms, msq, discard, ppSurf, pShared) : E_FAIL;
}
static HRESULT WINAPI hkSetViewport9(void* self, const void* vpv) {
    if (!orig_d3dSetViewport) return E_FAIL;
    const D3DVIEWPORT9L* vp = (const D3DVIEWPORT9L*)vpv;
    if (vp) {
        classifyVpRect(vp, &g_vpSetL, &g_vpSetR, &g_vpSetO);
        static int g_vpChgLogs = 0;
        static uint32_t g_lastVpX = 0xffffffffu, g_lastVpY = 0, g_lastVpW = 0, g_lastVpH = 0;
        if (g_activated && vp->Width >= 900 && (vp->X != g_lastVpX || vp->Y != g_lastVpY || vp->Width != g_lastVpW || vp->Height != g_lastVpH)) {
            g_lastVpX = vp->X; g_lastVpY = vp->Y; g_lastVpW = vp->Width; g_lastVpH = vp->Height;
            if (g_vpChgLogs < 120) {
                g_vpChgLogs++;
                logf("d3d9 SetViewport CHG: rect=%u,%u %ux%u idx=%u backbuffer=%dx%d scissor=%d,%d",
                     vp->X, vp->Y, vp->Width, vp->Height, g_curVpIdx, g_actualBackbufferW, g_actualBackbufferH, (int)g_scissorX, (int)g_scissorW);
            }
        }
        // Test: if engine asks for the full double-wide backbuffer viewport while a half-screen
        // scissor is active during live split gameplay, restrict the D3D viewport to that half.
        int bw = g_actualBackbufferW, bh = g_actualBackbufferH;
        if (g_activated && g_splitScreen && g_optTwoScreens && bw >= 1280 && bh >= 480 &&
            false && // experimental scissor-based SetViewport forcing disabled (was unreliable)
            vp->X == 0 && vp->Y == 0 && vp->Width == (uint32_t)bw && vp->Height == (uint32_t)bh &&
            !splitCutsceneActive() && !splitMenuActive() && splitGameplayLive()) {
            int sx = (int)g_scissorX, sw = (int)g_scissorW;
            if (sx == 0 && sw >= 640 && sw <= bw / 2) {
                D3DVIEWPORT9L nv = *vp; nv.X = 0; nv.Width = (uint32_t)sw;
                if (InterlockedIncrement(&g_vpForceLogs) <= 8)
                    logf("d3d9 SetViewport FORCED left: %u,%u %ux%u (scissor=%d,%d)", nv.X, nv.Y, nv.Width, nv.Height, sx, sw);
                g_effVpX = (LONG)nv.X; g_effVpY = (LONG)nv.Y; g_effVpW = (LONG)nv.Width; g_effVpH = (LONG)nv.Height;
                return orig_d3dSetViewport(self, &nv);
            }
            if (sx > 0 && sx < bw && sw >= 640 && sw <= bw / 2) {
                D3DVIEWPORT9L nv = *vp; nv.X = (uint32_t)sx; nv.Width = (uint32_t)sw;
                if (InterlockedIncrement(&g_vpForceLogs) <= 8)
                    logf("d3d9 SetViewport FORCED right: %u,%u %ux%u (scissor=%d,%d)", nv.X, nv.Y, nv.Width, nv.Height, sx, sw);
                g_effVpX = (LONG)nv.X; g_effVpY = (LONG)nv.Y; g_effVpW = (LONG)nv.Width; g_effVpH = (LONG)nv.Height;
                return orig_d3dSetViewport(self, &nv);
            }
        }
        if (g_d3d9SetVpLogs < 16) {
            g_d3d9SetVpLogs++;
            logf("d3d9 SetViewport: idx=%u rect=%u,%u %ux%u -> backbuffer=%dx%d",
                 g_curVpIdx, vp->X, vp->Y, vp->Width, vp->Height, g_actualBackbufferW, g_actualBackbufferH);
        }
        g_effVpX = (LONG)vp->X; g_effVpY = (LONG)vp->Y; g_effVpW = (LONG)vp->Width; g_effVpH = (LONG)vp->Height;
    }
    return orig_d3dSetViewport(self, vpv);
}
static HRESULT WINAPI hkClear9(void* self, DWORD count, const void* rects, DWORD flags, DWORD color, float z, DWORD stencil) {
    D3DVIEWPORT9L vp = {0};
    if (orig_d3dGetViewport) orig_d3dGetViewport(self, &vp);
    classifyVpRect(&vp, &g_clrL, &g_clrR, &g_clrO);
    if (g_activated && g_d3d9ClearLogs < 30) {
        g_d3d9ClearLogs++;
        const int32_t* r = (const int32_t*)rects;
        logf("d3d9 Clear detail: flags=%08x count=%u rects=%p firstRect=%d,%d,%d,%d vp=%u,%u %ux%u idx=%u",
             flags, count, rects, r ? r[0] : -1, r ? r[1] : -1, r ? r[2] : -1, r ? r[3] : -1,
             vp.X, vp.Y, vp.Width, vp.Height, g_curVpIdx);
    }
    return orig_d3dClear ? orig_d3dClear(self, count, rects, flags, color, z, stencil) : E_FAIL;
}
static HRESULT WINAPI hkSetScissorRect9(void* self, const void* rect) {
    const int32_t* r = (const int32_t*)rect;
    if (r) { g_scissorX = r[0]; g_scissorW = r[2] - r[0]; }
    if (g_activated && g_d3d9ScissorLogs < 24) {
        g_d3d9ScissorLogs++;
        D3DVIEWPORT9L vp = {0};
        if (orig_d3dGetViewport) orig_d3dGetViewport(self, &vp);
        logf("d3d9 SetScissorRect: rect=%d,%d,%d,%d vp=%u,%u %ux%u idx=%u",
             r ? r[0] : -1, r ? r[1] : -1, r ? r[2] : -1, r ? r[3] : -1,
             vp.X, vp.Y, vp.Width, vp.Height, g_curVpIdx);
    }
    return orig_d3dSetScissorRect ? orig_d3dSetScissorRect(self, rect) : E_FAIL;
}
static HRESULT WINAPI hkSetTransform9(void* self, int state, const void* matrix) {
    if (state == 2 && g_activated && matrix && g_d3d9ProjLogs < 12) {
        g_d3d9ProjLogs++;
        const float* m = (const float*)matrix;
        D3DVIEWPORT9L vp = {0};
        if (orig_d3dGetViewport) orig_d3dGetViewport(self, &vp);
        logf("d3d9 SetTransform PROJ: idx=%u vp=%u,%u %ux%u m00=%.5f m11=%.5f m20=%.5f m21=%.5f m30=%.5f m31=%.5f m32=%.5f",
             g_curVpIdx, vp.X, vp.Y, vp.Width, vp.Height, m[0], m[5], m[8], m[9], m[12], m[13], m[14]);
    }
    return orig_d3dSetTransform ? orig_d3dSetTransform(self, state, matrix) : E_FAIL;
}
static HRESULT WINAPI hkReset9(void* self, void* ppv) {
    int fw = 0, fh = 0;
    bool patched = patchPresentParams(ppv, "Reset", &fw, &fh);
    uint32_t* pp = (uint32_t*)ppv;
    HRESULT hr = orig_d3dReset ? orig_d3dReset(self, ppv) : E_FAIL;
    if (SUCCEEDED(hr) && patched) {
        // Keep the real size that the swapchain accepted; pp[] is our requested size here.
        g_actualBackbufferW = fw; g_actualBackbufferH = fh;
    }
    if (g_d3d9SpanLogs < 20) {
        g_d3d9SpanLogs++;
        if (pp) logf("d3d9 Reset AFTER: patched=%d req=%dx%d pp=%ux%u windowed=%u hr=%08x actualDevice=%dx%d",
                     (int)patched, fw, fh, pp[0], pp[1], pp[8], (unsigned)hr, g_actualBackbufferW, g_actualBackbufferH);
        else logf("d3d9 Reset AFTER: patched=%d req=%dx%d pp=null hr=%08x actualDevice=%dx%d",
                  (int)patched, fw, fh, (unsigned)hr, g_actualBackbufferW, g_actualBackbufferH);
        uint32_t sc = readU32Safe(0xd28334);
        if (sc && ptrReadableRange(sc, 0x2c00)) {
            uint8_t* vp1 = (uint8_t*)(uintptr_t)(sc + 0x30 + 0x560);
            logf("d3d9 Reset AFTER: vp1 env +90=%08x +1b0=%08x +1d0=%08x +1e0=%08x",
                 *(uint32_t*)(vp1 + 0x90), *(uint32_t*)(vp1 + 0x1b0), *(uint32_t*)(vp1 + 0x1d0), *(uint32_t*)(vp1 + 0x1e0));
        }
    }
    return hr;
}
static HRESULT WINAPI hkCreateDevice9(void* self, UINT adapter, int devtype, HWND hFocus, DWORD flags, void* ppv, void** ppDev) {
    int fw = 0, fh = 0;
    bool patched = patchPresentParams(ppv, "CreateDevice", &fw, &fh);
    uint32_t* pp = (uint32_t*)ppv;
    HRESULT hr = orig_d3dCreateDevice ? orig_d3dCreateDevice(self, adapter, devtype, hFocus, flags, ppv, ppDev) : E_FAIL;
    if (SUCCEEDED(hr) && patched) {
        g_actualBackbufferW = fw; g_actualBackbufferH = fh;
    }
    if (g_d3d9SpanLogs < 20) {
        g_d3d9SpanLogs++;
        if (pp) logf("d3d9 CreateDevice AFTER: patched=%d req=%dx%d pp=%ux%u windowed=%u hr=%08x dev=%p actualDevice=%dx%d",
                     (int)patched, fw, fh, pp[0], pp[1], pp[8], (unsigned)hr,
                     (ppDev && SUCCEEDED(hr)) ? *ppDev : nullptr, g_actualBackbufferW, g_actualBackbufferH);
        else logf("d3d9 CreateDevice AFTER: patched=%d req=%dx%d pp=null hr=%08x actualDevice=%dx%d",
                  (int)patched, fw, fh, (unsigned)hr, g_actualBackbufferW, g_actualBackbufferH);
    }
    if (SUCCEEDED(hr) && ppDev && *ppDev && !g_d3d9DevVtPatched) {
        void** dv = *(void***)(*ppDev);
        void* oldFn = nullptr;
        if (dv && dv[16] && patchVtableSlot(dv, 16, (void*)&hkReset9, &oldFn)) {
            orig_d3dReset = (fn_Reset9)oldFn;
            g_d3d9DevVtPatched = 1;
            logf("d3d9: device=%p vtable=%p Reset hooked (slot16 orig=%p)", *ppDev, dv, oldFn);
        } else {
            logf("d3d9: Reset hook failed (device=%p)", *ppDev);
        }
        if (false && dv && dv[47] && patchVtableSlot(dv, 47, (void*)&hkSetViewport9, &oldFn)) {
            orig_d3dSetViewport = (fn_SetViewport9)oldFn;
            g_d3d9SetVpHooked = 1;
            logf("d3d9: device=%p vtable=%p SetViewport hooked (slot47 orig=%p)", *ppDev, dv, oldFn);
        } else {
            logf("d3d9: SetViewport hook failed (device=%p)", *ppDev);
        }
        if (dv && dv[48]) orig_d3dGetViewport = (fn_GetViewport9)dv[48];
        if (false && dv && dv[43] && patchVtableSlot(dv, 43, (void*)&hkClear9, &oldFn)) {
            orig_d3dClear = (fn_Clear9)oldFn;
            g_d3d9ClearHooked = 1;
            logf("d3d9: device=%p vtable=%p Clear hooked (slot43 orig=%p)", *ppDev, dv, oldFn);
        } else {
            logf("d3d9: Clear hook failed (device=%p)", *ppDev);
        }
        if (false && dv && dv[44] && patchVtableSlot(dv, 44, (void*)&hkSetTransform9, &oldFn)) {
            orig_d3dSetTransform = (fn_SetTransform9)oldFn;
            logf("d3d9: device=%p vtable=%p SetTransform hooked (slot44 orig=%p)", *ppDev, dv, oldFn);
        }
        if (false && dv && dv[75] && patchVtableSlot(dv, 75, (void*)&hkSetScissorRect9, &oldFn)) {
            orig_d3dSetScissorRect = (fn_SetScissorRect9)oldFn;
            logf("d3d9: device=%p vtable=%p SetScissorRect hooked (slot75 orig=%p)", *ppDev, dv, oldFn);
        }
        if (false && dv && dv[81] && patchVtableSlot(dv, 81, (void*)&hkDrawPrim9, &oldFn)) {
            orig_d3dDrawPrim = (fn_DrawPrim9)oldFn;
            logf("d3d9: device=%p vtable=%p DrawPrimitive hooked (slot81 orig=%p)", *ppDev, dv, oldFn);
        }
        if (false && dv && dv[82] && patchVtableSlot(dv, 82, (void*)&hkDrawIdxPrim9, &oldFn)) {
            orig_d3dDrawIdx = (fn_DrawIdxPrim9)oldFn;
            logf("d3d9: device=%p vtable=%p DrawIndexedPrimitive hooked (slot82 orig=%p)", *ppDev, dv, oldFn);
        }
        if (false && dv && dv[94] && patchVtableSlot(dv, 94, (void*)&hkSetVSCF9, &oldFn)) {
            orig_d3dSetVSCF = (fn_SetVSCF9)oldFn;
            logf("d3d9: device=%p vtable=%p SetVertexShaderConstantF hooked (slot94 orig=%p)", *ppDev, dv, oldFn);
        }
        if (false && dv && dv[23] && patchVtableSlot(dv, 23, (void*)&hkCreateTexture9, &oldFn)) {
            orig_d3dCreateTexture = (fn_CreateTexture9)oldFn;
            logf("d3d9: device=%p vtable=%p CreateTexture hooked (slot23 orig=%p)", *ppDev, dv, oldFn);
        }
        if (false && dv && dv[28] && patchVtableSlot(dv, 28, (void*)&hkCreateRenderTarget9, &oldFn)) {
            orig_d3dCreateRT = (fn_CreateRenderTarget9)oldFn;
            logf("d3d9: device=%p vtable=%p CreateRenderTarget hooked (slot28 orig=%p)", *ppDev, dv, oldFn);
        }
        if (false && dv && dv[29] && patchVtableSlot(dv, 29, (void*)&hkCreateDepthStencil9, &oldFn)) {
            orig_d3dCreateDS = (fn_CreateDepthStencil9)oldFn;
            logf("d3d9: device=%p vtable=%p CreateDepthStencilSurface hooked (slot29 orig=%p)", *ppDev, dv, oldFn);
        }
    }
    return hr;
}
static void* WINAPI hkDirect3DCreate9(UINT sdk) {
    logf("d3d9: Direct3DCreate9(sdk=%u) intercepted by hook", sdk);
    void* obj = orig_d3dCreate9 ? orig_d3dCreate9(sdk) : nullptr;
    if (obj && g_splitScreen && !g_d3d9VtPatched) {
        if (!g_optTwoScreens) {
            logf("d3d9: Screens=1 -> CreateDevice/Reset not wrapped (Split=1 single-monitor mode)");
        } else {
            int vw = 0, vh = 0;
            if (splitSpanActive(&vw, &vh)) {
                void** ov = *(void***)obj;
                void* oldFn = nullptr;
                if (ov && ov[16] && patchVtableSlot(ov, 16, (void*)&hkCreateDevice9, &oldFn)) {
                    orig_d3dCreateDevice = (fn_CreateDevice9)oldFn;
                    g_d3d9VtPatched = 1;
                    logf("d3d9: IDirect3D9=%p vtable=%p CreateDevice slot16 hooked (orig=%p)", obj, ov, oldFn);
                } else {
                    logf("d3d9: CreateDevice vtable hook failed (obj=%p ov=%p)", obj, ov);
                }
            } else {
                logf("d3d9: splitSpanActive=false at Direct3DCreate9 (monitors=%d virtual=%dx%d)",
                     GetSystemMetrics(SM_CMONITORS), GetSystemMetrics(SM_CXVIRTUALSCREEN), GetSystemMetrics(SM_CYVIRTUALSCREEN));
            }
        }
    }
    logf("d3d9: Direct3DCreate9 -> obj=%p", obj);
    return obj;
}
static void installD3D9Hooks() {
    if (!g_splitScreen) return;
    static int installed = 0;
    if (installed) return;
    // Hook the d3d9.dll export itself with MinHook. The exe IAT slot (0xAFC3C8) can be called before
    // an IAT patch lands or bypassed by wrapper code; hooking the export catches every caller.
    HMODULE hd = GetModuleHandleA("d3d9.dll");
    if (!hd) hd = LoadLibraryA("d3d9.dll");
    if (!hd) { logf("d3d9: failed to load d3d9.dll"); return; }
    void* proc = (void*)GetProcAddress(hd, "Direct3DCreate9");
    if (!proc) { logf("d3d9: Direct3DCreate9 export not found in %p", hd); return; }
    MH_STATUS st = MH_CreateHook(proc, (LPVOID)&hkDirect3DCreate9, (LPVOID*)&orig_d3dCreate9);
    if (st == MH_OK) st = MH_EnableHook(proc);
    if (st == MH_OK) {
        installed = 1;
        logf("d3d9: export Direct3DCreate9=%p in d3d9=%p hooked via MinHook (orig=%p)", proc, hd, orig_d3dCreate9);
    } else {
        logf("d3d9: MinHook Direct3DCreate9 failed st=%d proc=%p", (int)st, proc);
    }
}
// Renderer/screen manager object [0xd28330] keeps two width/height pairs (+0x44/+0x48 and +0x50/+0x54).
// Viewport helper 0x4450c0 reads +0x50/+0x54 for half-screen math. Follow the backbuffer size that
// CreateDevice/Reset actually accepted; if it is not the double-wide size, leave the renderer alone.
static void enforceScreenManagerSize() {
    if (!g_splitScreen || !g_optTwoScreens) return;
    int vw = g_actualBackbufferW, vh = g_actualBackbufferH;
    if (vw < 640 || vh < 480) return;
    uint32_t sm = *(uint32_t*)(A(0xd28330));
    if (sm < 0x10000u || !ptrReadableRange(sm, 0x80)) return;
    uint32_t* w1 = (uint32_t*)(uintptr_t)(sm + 0x44);
    uint32_t* h1 = (uint32_t*)(uintptr_t)(sm + 0x48);
    uint32_t* w2 = (uint32_t*)(uintptr_t)(sm + 0x50);
    uint32_t* h2 = (uint32_t*)(uintptr_t)(sm + 0x54);
    if (*w1 != (uint32_t)vw || *h1 != (uint32_t)vh || *w2 != (uint32_t)vw || *h2 != (uint32_t)vh) {
        static int logs = 0;
        if (logs < 8) { logs++; logf("split screen: renderer %08x size %ux%u/%ux%u -> %dx%d", sm, *w1, *h1, *w2, *h2, vw, vh); }
        *w1 = (uint32_t)vw; *h1 = (uint32_t)vh; *w2 = (uint32_t)vw; *h2 = (uint32_t)vh;
    }
}

// Split-screen two-monitor layout: if the Windows desktop is one wide virtual screen made of two (or
// more) monitors side by side, make the game window borderless and span the whole virtual desktop.
// With the game's render resolution set to the full virtual size (3840x1080 in config.ini), the
// engine's left-half viewport (P1) lands on monitor 1 and right-half viewport (P2) on monitor 2,
// each at full 1920x1080 with no title bar/border. Re-asserted periodically because the game
// re-applies its own window rect/style after D3D init and on some stage transitions.
static void enforceSplitSpanWindow(HWND hwnd) {
    if (!g_splitScreen || !hwnd || !IsWindow(hwnd)) return;
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    int mon = GetSystemMetrics(SM_CMONITORS);
    if (mon < 2 || vw < 2560 || vh < 700) return;
    LONG_PTR popupStyle = (LONG_PTR)(WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    bool changed = false;
    if (style != popupStyle) {
        SetWindowLongPtrW(hwnd, GWL_STYLE, popupStyle);
        changed = true;
    }
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    LONG_PTR exEdge = (LONG_PTR)(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME);
    if (ex & exEdge) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~exEdge);
        changed = true;
    }
    RECT r; GetWindowRect(hwnd, &r);
    if (r.left != vx || r.top != vy || (r.right - r.left) != vw || (r.bottom - r.top) != vh) {
        SetWindowPos(hwnd, HWND_TOP, vx, vy, vw, vh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        changed = true;
    }
    if (changed) {
        static int logs = 0;
        if (logs < 8) { logs++; logf("split window: borderless span hwnd=%08x %d,%d %dx%d monitors=%d", (uint32_t)(uintptr_t)hwnd, vx, vy, vw, vh, mon); }
    }
}
// Single-monitor split-screen (old configuration): keep the game window borderless at the primary
// monitor's full size (1920x1080), no spanning and no backbuffer changes. The engine renders the
// usual 1920x1080 frame with P1 left half and P2 right half; only the title bar/border is removed.
static void enforceBorderlessPrimary(HWND hwnd) {
    if (!g_splitScreen || !hwnd || !IsWindow(hwnd)) return;
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    if (sw < 640 || sh < 480) return;
    LONG_PTR popup = (LONG_PTR)(WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN | WS_CLIPSIBLINGS);
    bool changed = false;
    if (GetWindowLongPtrW(hwnd, GWL_STYLE) != popup) {
        SetWindowLongPtrW(hwnd, GWL_STYLE, popup);
        changed = true;
    }
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    LONG_PTR edge = (LONG_PTR)(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME);
    if (ex & edge) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~edge);
        changed = true;
    }
    RECT r; GetWindowRect(hwnd, &r);
    if (r.left != 0 || r.top != 0 || (r.right - r.left) != sw || (r.bottom - r.top) != sh) {
        SetWindowPos(hwnd, HWND_TOP, 0, 0, sw, sh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        changed = true;
    }
    if (changed) {
        static int logs = 0;
        if (logs < 6) { logs++; logf("split window: borderless primary 0,0 %dx%d", sw, sh); }
    }
}
// ---- DWM mirror window for cutscenes on two monitors ----
// In two-monitor mode gameplay uses one 3840x1080 stretched window (P1 half on monitor 1, P2 half
// on monitor 2). A cutscene is rendered by the engine as one 1920x1080 full-frame image; stretching
// it over both monitors would distort it. During a cutscene we shrink the game window to 1920x1080
// on the primary monitor (native 16:9) and mirror its client area onto the second monitor with a
// DWM thumbnail window, so the same cutscene is shown on both screens without stretching.
typedef HRESULT (WINAPI *fn_DwmRegThumb)(HWND, HWND, HANDLE*);
typedef HRESULT (WINAPI *fn_DwmUpdThumb)(HANDLE, const void*);
typedef HRESULT (WINAPI *fn_DwmUnregThumb)(HANDLE);
struct DwmThumbProps {
    DWORD dwFlags;
    RECT rcDestination;
    RECT rcSource;
    BYTE opacity;
    BOOL fVisible;
    BOOL fSourceClientAreaOnly;
};
static HWND g_mirrorHwnd = nullptr;
static HANDLE g_dwmThumb = nullptr;
static fn_DwmRegThumb g_dwmReg = nullptr;
static fn_DwmUpdThumb g_dwmUpd = nullptr;
static fn_DwmUnregThumb g_dwmUnreg = nullptr;
static bool g_mirrorShown = false;
static LRESULT CALLBACK mirrorProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_PAINT) {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps);
        RECT rc; GetClientRect(h, &rc);
        HBRUSH br = CreateSolidBrush(RGB(0, 0, 0)); FillRect(dc, &rc, br); DeleteObject(br);
        EndPaint(h, &ps); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static BOOL CALLBACK getSecondaryMonProc(HMONITOR hm, HDC, LPRECT, LPARAM lp) {
    MONITORINFO mi; mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hm, &mi)) return TRUE;
    if (mi.dwFlags & MONITORINFOF_PRIMARY) return TRUE;
    *(RECT*)lp = mi.rcMonitor;
    return FALSE;
}
static void getSecondaryMonitorRect(RECT* out) {
    out->left = 0; out->top = 0; out->right = 0; out->bottom = 0;
    EnumDisplayMonitors(nullptr, nullptr, getSecondaryMonProc, (LPARAM)out);
    if (out->right <= out->left || out->bottom <= out->top) {
        int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
        out->left = sw; out->top = 0; out->right = sw * 2; out->bottom = sh;
    }
}
static void ensureMirrorWindow() {
    if (g_mirrorHwnd && IsWindow(g_mirrorHwnd)) return;
    WNDCLASSW wc; memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = mirrorProc; wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = L"LP1CoopMirror"; wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassW(&wc);
    g_mirrorHwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT,
        L"LP1CoopMirror", L"", WS_POPUP, 0, 0, 16, 16, NULL, NULL, wc.hInstance, NULL);
    if (!g_dwmReg) {
        HMODULE dm = LoadLibraryA("dwmapi.dll");
        if (dm) {
            g_dwmReg = (fn_DwmRegThumb)GetProcAddress(dm, "DwmRegisterThumbnail");
            g_dwmUpd = (fn_DwmUpdThumb)GetProcAddress(dm, "DwmUpdateThumbnailProperties");
            g_dwmUnreg = (fn_DwmUnregThumb)GetProcAddress(dm, "DwmUnregisterThumbnail");
        }
    }
    if (!g_mirrorHwnd) logf("mirror: failed to create mirror window");
}
static void showMirrorWindow(HWND src) {
    ensureMirrorWindow();
    if (!g_mirrorHwnd || !src) return;
    if (!g_dwmThumb && g_dwmReg) {
        HRESULT hr = g_dwmReg(g_mirrorHwnd, src, &g_dwmThumb);
        if (FAILED(hr)) { logf("mirror: DwmRegisterThumbnail failed hr=%08x", (unsigned)hr); g_dwmThumb = nullptr; }
        else logf("mirror: registered DWM thumbnail for cutscene");
    }
    RECT mr; getSecondaryMonitorRect(&mr);
    int mw = mr.right - mr.left, mh = mr.bottom - mr.top;
    RECT cr; GetClientRect(src, &cr);
    if (g_dwmThumb && g_dwmUpd) {
        DwmThumbProps p; memset(&p, 0, sizeof(p));
        p.dwFlags = 0x1 | 0x2 | 0x8 | 0x10; // RECTDESTINATION | RECTSOURCE | VISIBLE | SOURCECLIENTAREAONLY
        p.rcDestination.left = 0; p.rcDestination.top = 0; p.rcDestination.right = mw; p.rcDestination.bottom = mh;
        if ((cr.right - cr.left) >= 3840 && (cr.bottom - cr.top) >= 1080) {
            p.rcSource.left = 0; p.rcSource.top = 0; p.rcSource.right = 1920; p.rcSource.bottom = 1080;
        } else {
            p.rcSource = cr;
        }
        p.opacity = 255; p.fVisible = TRUE; p.fSourceClientAreaOnly = TRUE;
        g_dwmUpd(g_dwmThumb, &p);
    }
    SetWindowPos(g_mirrorHwnd, HWND_TOPMOST, mr.left, mr.top, mw, mh, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (!g_mirrorShown) {
        g_mirrorShown = true;
        static int mlogs = 0;
        if (mlogs < 4) { mlogs++; logf("mirror: cutscene duplicated to secondary monitor %d,%d %dx%d", mr.left, mr.top, mw, mh); }
    }
}
static void hideMirrorWindow() {
    if (g_mirrorShown && g_mirrorHwnd && IsWindow(g_mirrorHwnd)) ShowWindow(g_mirrorHwnd, SW_HIDE);
    g_mirrorShown = false;
}

static DWORD WINAPI wndThread(LPVOID) {
    HWND hwnd = nullptr;
    for (int i = 0; i < 900 && !g_origWndProc; i++) {
        Sleep(100);
        hwnd = nullptr;
        if (GA.hwndGlobal) {
            hwnd = (HWND)(uintptr_t)*(uint32_t*)(A(GA.hwndGlobal));
        } else {
            g_gameHwnd = nullptr; EnumWindows(findGameWndProc, 0); hwnd = g_gameHwnd;
        }
        if (hwnd && IsWindow(hwnd)) {
            WNDPROC cur = (WNDPROC)GetWindowLongPtrW(hwnd, GWLP_WNDPROC);
            if (cur && cur != hkWndProc) {
                g_origWndProc = cur;
                SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)hkWndProc);
                logf("wndproc subclassed hwnd=%08x orig=%08x", (uint32_t)(uintptr_t)hwnd, (uint32_t)cur);
                // tell the game it is active now (subsequent inactive messages are normalized above)
                PostMessageW(hwnd, 0x0006, 1, 0); // WM_ACTIVATE WA_ACTIVE
                PostMessageW(hwnd, 0x001C, 1, 0); // WM_ACTIVATEAPP TRUE
                PostMessageW(hwnd, 0x0086, 1, 0); // WM_NCACTIVATE TRUE
                break;
            }
        }
    }
    if (!g_origWndProc || !hwnd) return 0;
    int lastDir = -1;
    int dirLogs = 0;
    g_winHdrState = -2; // first poll initializes silently
    DWORD lastHdrPoll = 0;
    while (IsWindow(hwnd)) {
        DWORD hdrNow = GetTickCount();
        if (hdrNow - lastHdrPoll >= 500) { lastHdrPoll = hdrNow; winHdrPoll(); }
        applyRenderModeSize();
        int vw = 0, vh = 0;
        bool spanDesktop = splitSpanActive(&vw, &vh);
        // Only span the window across both monitors once CreateDevice/Reset actually produced the
        // double-wide backbuffer; if the force failed, stay on the primary monitor (no stretch).
        bool canSpan = spanDesktop && g_actualBackbufferW == vw && g_actualBackbufferH == vh;
        if (g_splitScreen && g_optTwoScreens && canSpan) {
            // Window stays borderless span 3840x1080 in all modes. During native mode (title/menus/
            // cutscenes/videos) the engine renders 1920x1080 into the left half of the backbuffer; it
            // shows 1:1 on monitor 1 and is mirrored (left 1920 crop) to monitor 2 via DWM.
            bool cut = splitCutsceneActive();
            bool menu = splitMenuActive();
            bool live = splitGameplayLive();
            bool native = !live || cut || menu;
            int dir = native ? (cut ? 1 : (menu ? 2 : 0)) : 3;
            if (dir != lastDir) {
                lastDir = dir;
                if (dirLogs < 30) {
                    dirLogs++;
                    logf("display mode: %s (live=%d cut=%d menu=%d g_act=%d)", dir == 3 ? "span split gameplay (3840x1080)"
                        : (dir == 1 ? "native 1920x1080 + mirror (cutscene)" : (dir == 2 ? "native 1920x1080 + mirror (menu/pause)" : "native 1920x1080 + mirror (title/transition)")),
                        (int)live, (int)cut, (int)menu, (int)g_activated);
                }
                maybeReapplyGamma("display mode change");
            }
            enforceSplitSpanWindow(hwnd);
            if (native) showMirrorWindow(hwnd);
            else hideMirrorWindow();
        } else {
            hideMirrorWindow();
            enforceBorderlessPrimary(hwnd);
        }
        Sleep(120);
    }
    resetScreenGamma();
    return 0;
}

static DWORD WINAPI initThread(LPVOID) {
    g_base = (uintptr_t)GetModuleHandleA(NULL);
    logf("init: base=%08x", (uint32_t)g_base);
    uint8_t* p10 = (uint8_t*)(A(0xa01550));
    uint8_t* p9  = (uint8_t*)(A(0x95e0e0));
    int waited = 0; int which = 0;
    while (waited < 60000) {
        bool ok10 = p10[0] == 0x51 && p10[1] == 0x53 && p10[2] == 0x56 && p10[3] == 0x57;
        bool ok9  = p9[0]  == 0x51 && p9[1]  == 0x53 && p9[2]  == 0x56 && p9[3]  == 0x57;
        if (ok10) { which = 10; break; }
        if (ok9)  { which = 9; break; }
        Sleep(200); waited += 200;
    }
    logf("unpack wait %dms -> %s", waited, which == 10 ? "DX10" : (which == 9 ? "DX9" : "none"));
    if (which == 0) { logf("unexpected bytes, abort hook"); return 0; }
    g_isDx9 = (which == 9);
    if (g_isDx9) GA = GA_DX9;
    if (g_testMode) {
        logf("TEST MODE: co-op hooks/net/hot disabled; only window focus lock active");
        CreateThread(nullptr, 0, wndThread, nullptr, 0, nullptr);
        g_inited = 1;
        return 0;
    }
    initNet();
    MH_STATUS mhst = MH_Initialize();
    if (mhst != MH_OK && mhst != MH_ERROR_ALREADY_INITIALIZED) { logf("MH_Initialize failed %d", mhst); return 0; }
    if (MH_CreateHook((LPVOID)(A(GA.clearDeadRefs)), (LPVOID)&hkClearDeadRefs, (LPVOID*)&orig_clearDeadRefs) != MH_OK) { logf("MH_CreateHook clearDeadRefs failed"); return 0; }
    if (MH_EnableHook((LPVOID)(A(GA.clearDeadRefs))) != MH_OK) { logf("MH_EnableHook clearDeadRefs failed"); return 0; }
    if (MH_CreateHook((LPVOID)(A(GA.ctrlUpdate)), (LPVOID)&hkCtrlUpdate, (LPVOID*)&orig_ctrlUpdate) != MH_OK) { logf("MH_CreateHook ctrlUpdate failed"); return 0; }
    if (MH_EnableHook((LPVOID)(A(GA.ctrlUpdate))) != MH_OK) { logf("MH_EnableHook ctrlUpdate failed"); return 0; }
    if (MH_CreateHook((LPVOID)(A(GA.ctrlPre)), (LPVOID)&hkCtrlPre, (LPVOID*)&orig_ctrlPre) != MH_OK) { logf("MH_CreateHook ctrlPre failed"); return 0; }
    if (MH_EnableHook((LPVOID)(A(GA.ctrlPre))) != MH_OK) { logf("MH_EnableHook ctrlPre failed"); return 0; }
    if (MH_CreateHook((LPVOID)(A(GA.readPad)), (LPVOID)&hkReadPad, (LPVOID*)&orig_readPad) != MH_OK) { logf("MH_CreateHook readPad failed"); return 0; }
    if (MH_EnableHook((LPVOID)(A(GA.readPad))) != MH_OK) { logf("MH_EnableHook readPad failed"); return 0; }
    if (MH_CreateHook((LPVOID)(A(GA.isLocalPlayer)), (LPVOID)&hkIsLocalPlayer, (LPVOID*)&orig_isLocalPlayer) != MH_OK) { logf("MH_CreateHook isLocalPlayer failed"); return 0; }
    if (MH_EnableHook((LPVOID)(A(GA.isLocalPlayer))) != MH_OK) { logf("MH_EnableHook isLocalPlayer failed"); return 0; }
    if (MH_CreateHook((LPVOID)(A(GA.getPlayerA)), (LPVOID)&hkGetPlayerA, (LPVOID*)&orig_getPlayerA) != MH_OK) { logf("MH_CreateHook getPlayerA failed"); return 0; }
    if (MH_EnableHook((LPVOID)(A(GA.getPlayerA))) != MH_OK) { logf("MH_EnableHook getPlayerA failed"); return 0; }
    if (MH_CreateHook((LPVOID)(A(GA.getPlayerB)), (LPVOID)&hkGetPlayerB, (LPVOID*)&orig_getPlayerB) != MH_OK) { logf("MH_CreateHook getPlayerB failed"); return 0; }
    if (MH_EnableHook((LPVOID)(A(GA.getPlayerB))) != MH_OK) { logf("MH_EnableHook getPlayerB failed"); return 0; }
    if (MH_CreateHook((LPVOID)(A(GA.damageCore)), (LPVOID)&hkDamageCore, (LPVOID*)&orig_damageCore) != MH_OK) { logf("MH_CreateHook damageCore failed"); return 0; }
    if (MH_EnableHook((LPVOID)(A(GA.damageCore))) != MH_OK) { logf("MH_EnableHook damageCore failed"); return 0; }
    if (MH_CreateHook((LPVOID)A(0x66aa80), (LPVOID)&hkLifeDelta, (LPVOID*)&orig_lifeDelta) != MH_OK) { logf("MH_CreateHook lifeDelta failed"); return 0; }
    if (MH_EnableHook((LPVOID)A(0x66aa80)) != MH_OK) { logf("MH_EnableHook lifeDelta failed"); return 0; }
    logf("hook installed: lifeDelta 0x66aa80 (shot power scaling)");
    if (MH_CreateHook((LPVOID)(A(GA.actContinuePoint)), (LPVOID)&hkActContinuePoint, (LPVOID*)&orig_actContinuePoint) != MH_OK) { logf("MH_CreateHook actContinuePoint failed"); return 0; }
    if (MH_EnableHook((LPVOID)(A(GA.actContinuePoint))) != MH_OK) { logf("MH_EnableHook actContinuePoint failed"); return 0; }
    g_origContinuePoint = orig_actContinuePoint;
    if (MH_CreateHook((LPVOID)(A(GA.ctrlPost)), (LPVOID)&hkCtrlPost, (LPVOID*)&orig_ctrlPost) != MH_OK) { logf("MH_CreateHook ctrlPost failed"); return 0; }
    if (MH_EnableHook((LPVOID)(A(GA.ctrlPost))) != MH_OK) { logf("MH_EnableHook ctrlPost failed"); return 0; }
    if (MH_CreateHook((LPVOID)(A(GA.realEventUpdate)), (LPVOID)&hkRealEventUpdate, (LPVOID*)&orig_realEventUpdate) != MH_OK) { logf("MH_CreateHook realEventUpdate failed"); return 0; }
    if (MH_EnableHook((LPVOID)(A(GA.realEventUpdate))) != MH_OK) { logf("MH_EnableHook realEventUpdate failed"); return 0; }
    if (MH_CreateHook((LPVOID)(A(GA.puppetDemoUpdate)), (LPVOID)&hkPuppetDemoUpdate, (LPVOID*)&orig_puppetDemoUpdate) != MH_OK) { logf("MH_CreateHook puppetDemoUpdate failed"); return 0; }
    if (MH_EnableHook((LPVOID)(A(GA.puppetDemoUpdate))) != MH_OK) { logf("MH_EnableHook puppetDemoUpdate failed"); return 0; }
    if (g_isDx9) {
        if (MH_CreateHook((LPVOID)(A(0x67ef30)), (LPVOID)&hkAttachWeapon, (LPVOID*)&orig_attachWeapon) == MH_OK &&
            MH_EnableHook((LPVOID)(A(0x67ef30))) == MH_OK) {
            logf("hook installed: attachWeaponToSlot 0x67ef30");
        } else {
            logf("attachWeaponToSlot hook failed (non-fatal)");
        }
        struct ShotHook { uint32_t va; void* det; void** orig; const char* name; };
        ShotHook shs[4] = {
            { 0x7c55f0, (void*)&hkShotMG, (void**)&orig_shot_mg, "MG/Weapon shot" },
            { 0x7c78f0, (void*)&hkShotSG, (void**)&orig_shot_sg, "Shotgun shot" },
            { 0x7c9230, (void*)&hkShotGR, (void**)&orig_shot_gr, "Grenade throw" },
            { 0x7cd5b0, (void*)&hkShotW,  (void**)&orig_shot_w,  "Weapon-W shot" },
        };
        for (int i = 0; i < 4; i++) {
            if (MH_CreateHook((LPVOID)A(shs[i].va), shs[i].det, shs[i].orig) == MH_OK &&
                MH_EnableHook((LPVOID)A(shs[i].va)) == MH_OK) {
                logf("hook installed: %s %08x", shs[i].name, shs[i].va);
            } else {
                logf("hook failed (non-fatal): %s %08x", shs[i].name, shs[i].va);
            }
        }
        if (MH_CreateHook((LPVOID)A(0x5b9550), (LPVOID)&hkActObjSet, (LPVOID*)&orig_actObjSet) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x5b9550)) == MH_OK) {
            logf("hook installed: actObjSet 0x5b9550");
        } else {
            logf("actObjSet hook failed (non-fatal)");
        }
        if (MH_CreateHook((LPVOID)A(0x950480), (LPVOID)&hkQueueObjSetReq, (LPVOID*)&orig_queueObjSetReq) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x950480)) == MH_OK) {
            logf("hook installed: queueObjSetReq 0x950480");
        } else {
            logf("queueObjSetReq hook failed (non-fatal)");
        }
        if (MH_CreateHook((LPVOID)A(0x5b3830), (LPVOID)&hkFlowSetStage, (LPVOID*)&orig_flowSetStage) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x5b3830)) == MH_OK) logf("hook installed: flowSetStage 0x5b3830");
        else logf("flowSetStage hook failed (non-fatal)");
        if (MH_CreateHook((LPVOID)A(0x5bcb10), (LPVOID)&hkFlowLoadArea, (LPVOID*)&orig_flowLoadArea) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x5bcb10)) == MH_OK) logf("hook installed: flowLoadArea 0x5bcb10");
        else logf("flowLoadArea hook failed (non-fatal)");
        if (MH_CreateHook((LPVOID)A(0x601e40), (LPVOID)&hkStageRecompute, (LPVOID*)&orig_stageRecompute) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x601e40)) == MH_OK) logf("hook installed: stageRecompute 0x601e40");
        else logf("stageRecompute hook failed (non-fatal)");
        if (MH_CreateHook((LPVOID)A(0x601d70), (LPVOID)&hkStageSet, (LPVOID*)&orig_stageSet) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x601d70)) == MH_OK) logf("hook installed: stageSet 0x601d70");
        else logf("stageSet hook failed (non-fatal)");
        if (MH_CreateHook((LPVOID)A(0x4455d0), (LPVOID)&hkCamUpdate, (LPVOID*)&orig_camUpdate) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x4455d0)) == MH_OK) logf("hook installed: camUpdate 0x4455d0 (split-screen viewports)");
        else logf("camUpdate hook failed (non-fatal)");
        if (MH_CreateHook((LPVOID)A(GA.setTarget), (LPVOID)&hkSetTarget, (LPVOID*)&orig_setTarget) == MH_OK &&
            MH_EnableHook((LPVOID)A(GA.setTarget)) == MH_OK) logf("hook installed: setTarget %08x (split camera routing)", GA.setTarget);
        else logf("setTarget hook failed (non-fatal)");
        if (MH_CreateHook((LPVOID)A(0x9643d0), (LPVOID)&hkCamEvtMerge, (LPVOID*)&orig_camEvtMerge) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x9643d0)) == MH_OK) logf("hook installed: camEvtMerge 0x9643d0 (split P2 on-foot camera)");
        else logf("camEvtMerge hook failed (non-fatal)");
        if (MH_CreateHook((LPVOID)A(0x681740), (LPVOID)&hkCharHit, (LPVOID*)&orig_charHit) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x681740)) == MH_OK) logf("hook installed: charHit 0x681740 (split friendly-fire hit wrapper)");
        else logf("charHit hook failed (non-fatal)");
        if (MH_CreateHook((LPVOID)A(0x7bd5e0), (LPVOID)&hkShotOrigin, (LPVOID*)&orig_shotOrigin) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x7bd5e0)) == MH_OK) logf("hook installed: shotOrigin 0x7bd5e0 (split P2 shot camera)");
        else logf("shotOrigin hook failed (non-fatal)");
        if (MH_CreateHook((LPVOID)A(0x947dd0), (LPVOID)&hkHudDraw, (LPVOID*)&orig_hudDraw) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x947dd0)) == MH_OK) logf("hook installed: hudDraw 0x947dd0 (split HUD isolation)");
        else logf("hudDraw hook failed (non-fatal)");
        if (MH_CreateHook((LPVOID)A(0x8d0bd0), (LPVOID)&hkAddRadarMark, (LPVOID*)&orig_addRadarMark) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x8d0bd0)) == MH_OK) logf("hook installed: addRadarMark 0x8d0bd0 (P2 radar contacts)");
        else logf("addRadarMark hook failed (non-fatal)");
        if (MH_CreateHook((LPVOID)A(0x8cd150), (LPVOID)&hkElemDraw150, (LPVOID*)&orig_elemDraw150) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x8cd150)) == MH_OK) logf("hook installed: elemDraw 0x8cd150 (top/bottom HUD scale)");
        else logf("elemDraw150 hook failed (non-fatal)");
        if (MH_CreateHook((LPVOID)A(0x958570), (LPVOID)&hkCmdUpdate, (LPVOID*)&orig_cmdUpdate) == MH_OK &&
            MH_EnableHook((LPVOID)A(0x958570)) == MH_OK) logf("hook installed: cmdUpdate 0x958570 (P2 command objects read P2 pad)");
        else logf("cmdUpdate 0x958570 hook failed (non-fatal)");
        {
            // Patch viewport render loop 0x432256: mov [g_curVpIdx],ecx; mov eax,ecx; imul eax,eax,0x560;
            // push A(0x43225e); ret  (replaces `mov eax,ecx; imul eax,eax,0x560`, 8 bytes -> jmp cave + nops)
            unsigned char* dst = (unsigned char*)A(0x432256);
            if (dst[0] == 0x8b && dst[1] == 0xc1 && dst[2] == 0x69 && dst[3] == 0xc0 &&
                dst[4] == 0x60 && dst[5] == 0x05 && dst[6] == 0x00 && dst[7] == 0x00) {
                unsigned char* cave = (unsigned char*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
                if (cave) {
                    unsigned char* c = cave;
                    uint32_t gAddr = (uint32_t)(uintptr_t)&g_curVpIdx;
                    uint32_t resume = (uint32_t)A(0x43225e);
                    *c++ = 0x89; *c++ = 0x0D; memcpy(c, &gAddr, 4); c += 4;          // mov [g_curVpIdx], ecx
                    *c++ = 0x8B; *c++ = 0xC1;                                        // mov eax, ecx
                    *c++ = 0x69; *c++ = 0xC0; *c++ = 0x60; *c++ = 0x05; *c++ = 0x00; *c++ = 0x00; // imul eax,eax,0x560
                    *c++ = 0x68; memcpy(c, &resume, 4); c += 4;                      // push resume
                    *c++ = 0xC3;                                                     // ret
                    FlushInstructionCache(GetCurrentProcess(), cave, (SIZE_T)(c - cave));
                    unsigned char patch[8]; patch[0] = 0xE9;
                    uint32_t rel = (uint32_t)((uint32_t)(uintptr_t)cave - ((uint32_t)(uintptr_t)dst + 5));
                    memcpy(patch + 1, &rel, 4); patch[5] = 0x90; patch[6] = 0x90; patch[7] = 0x90;
                    DWORD oldp = 0;
                    if (VirtualProtect(dst, 8, PAGE_EXECUTE_READWRITE, &oldp)) {
                        memcpy(dst, patch, 8);
                        VirtualProtect(dst, 8, oldp, &oldp);
                        FlushInstructionCache(GetCurrentProcess(), dst, 8);
                        logf("patch installed: viewport index redirect 0x432256 (cave=%p)", cave);
                    } else {
                        logf("vp redirect: VirtualProtect failed");
                    }
                } else {
                    logf("vp redirect: VirtualAlloc failed");
                }
            } else {
                logf("vp redirect: unexpected bytes at 0x432256 (%02x %02x %02x %02x)", dst[0], dst[1], dst[2], dst[3]);
            }
        }
    }
    logf("hook installed (damageCore=%08x actContinuePoint=%08x ctrlPost=%08x cut=%08x/%08x)", (uint32_t)A(GA.damageCore), (uint32_t)A(GA.actContinuePoint), (uint32_t)A(GA.ctrlPost), (uint32_t)A(GA.realEventUpdate), (uint32_t)A(GA.puppetDemoUpdate));
    if (g_isDx9) installD3D9Hooks();
    // Permanent air-grapple gates / anchor range patches (previously hot-module only).
    {
        unsigned char* p1 = (unsigned char*)A(0x641fef);
        if (p1[0] == 0x74 && p1[1] == 0x61) { unsigned char n[2] = { 0x90, 0x90 }; hot_PatchBytes(0x641fef, n, 2); logf("perm: air gate 1108==2 NOP"); }
        unsigned char* p2 = (unsigned char*)A(0x641ffd);
        if (p2[0] == 0x74 && p2[1] == 0x53) { unsigned char n[2] = { 0x90, 0x90 }; hot_PatchBytes(0x641ffd, n, 2); logf("perm: air gate 1108==3 NOP"); }
        float* rc = (float*)A(0xc2e87c);
        if (fabsf(*rc - g_optAnchorRange) > 0.5f) { float nr = g_optAnchorRange; hot_PatchBytes(0xc2e87c, &nr, 4); logf("perm: anchor range const %.0f -> %.0f", (double)*rc, (double)nr); }
    }
    CreateThread(nullptr, 0, wndThread, nullptr, 0, nullptr);
    g_inited = 1;
    return 0;
}

// ---- dinput8 proxy ----
static HMODULE g_real = nullptr;
static void loadReal() {
    if (g_real) return;
    wchar_t path[MAX_PATH]; GetSystemDirectoryW(path, MAX_PATH);
    wcscat_s(path, L"\\dinput8.dll");
    g_real = LoadLibraryW(path);
}
extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE hinst, DWORD dwVersion, REFIID riidltf, LPVOID* ppvOut, LPUNKNOWN punkOuter) {
    loadReal();
    typedef HRESULT (WINAPI *F)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
    F f = g_real ? (F)GetProcAddress(g_real, "DirectInput8Create") : nullptr;
    return f ? f(hinst, dwVersion, riidltf, ppvOut, punkOuter) : E_FAIL;
}
extern "C" HRESULT WINAPI DllCanUnloadNow(void) { loadReal(); typedef HRESULT (WINAPI *F)(void); F f = g_real ? (F)GetProcAddress(g_real, "DllCanUnloadNow") : nullptr; return f ? f() : S_FALSE; }
extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID* ppv) { loadReal(); typedef HRESULT (WINAPI *F)(REFCLSID, REFIID, LPVOID*); F f = g_real ? (F)GetProcAddress(g_real, "DllGetClassObject") : nullptr; return f ? f(rclsid, riid, ppv) : CLASS_E_CLASSNOTAVAILABLE; }
extern "C" HRESULT WINAPI DllRegisterServer(void) { loadReal(); typedef HRESULT (WINAPI *F)(void); F f = g_real ? (F)GetProcAddress(g_real, "DllRegisterServer") : nullptr; return f ? f() : E_FAIL; }
extern "C" HRESULT WINAPI DllUnregisterServer(void) { loadReal(); typedef HRESULT (WINAPI *F)(void); F f = g_real ? (F)GetProcAddress(g_real, "DllUnregisterServer") : nullptr; return f ? f() : E_FAIL; }
extern "C" HRESULT WINAPI DllInstall(BOOL bInstall, LPCWSTR cmdline) { loadReal(); typedef HRESULT (WINAPI *F)(BOOL, LPCWSTR); F f = g_real ? (F)GetProcAddress(g_real, "DllInstall") : nullptr; return f ? f(bInstall, cmdline) : E_FAIL; }
extern "C" const void* WINAPI GetdfDIJoystick(void) { loadReal(); typedef const void* (WINAPI *F)(void); F f = g_real ? (F)GetProcAddress(g_real, "GetdfDIJoystick") : nullptr; return f ? f() : nullptr; }

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        InitializeCriticalSection(&g_cs);
        InitializeCriticalSection(&g_netCs);
        InitializeCriticalSection(&g_uiCs);
        InitializeCriticalSection(&g_cmdCs);
        InitializeCriticalSection(&g_tcpCs);
        CreateThread(nullptr, 0, overlayThread, nullptr, 0, nullptr);
        SetUnhandledExceptionFilter(lp1CrashFilter);
        AddVectoredExceptionHandler(1, lp1VehFilter);
        char exePath[MAX_PATH]; GetModuleFileNameA(NULL, exePath, MAX_PATH);
        char* slash = strrchr(exePath, '\\'); if (slash) *slash = 0;
        strncpy_s(g_exeDir, exePath, _TRUNCATE);
        if (strstr(exePath, "Instance0") || strstr(exePath, "instance0")) g_instIndex = 0;
        else if (strstr(exePath, "Instance1") || strstr(exePath, "instance1")) g_instIndex = 1;
        else g_instIndex = -1;
        {
            char iniPath0[MAX_PATH]; snprintf(iniPath0, sizeof(iniPath0), "%s\\lp1coop.ini", exePath);
            g_testMode = GetPrivateProfileIntA("net", "TestMode", 0, iniPath0) ? 1 : 0;
            g_splitScreen = GetPrivateProfileIntA("net", "Split", 0, iniPath0) ? 1 : 0;
            loadOptionsIni(iniPath0);
        }
        char logPath[MAX_PATH]; snprintf(logPath, sizeof(logPath), "%s\\lp1coop.log", exePath);
        g_log = _fsopen(logPath, "a", _SH_DENYNO);
        if (!g_log) {
            char tmpPath[MAX_PATH]; DWORD tn = GetTempPathA(MAX_PATH, tmpPath);
            if (tn > 0 && tn < MAX_PATH - 20) { strcat_s(tmpPath, "lp1coop.log"); g_log = _fsopen(tmpPath, "a", _SH_DENYNO); }
        }
        logf("=== dinput8 proxy loaded (lp1coop live-debug build) instIndex=%d role=%s split=%d ===", g_instIndex,
            g_instIndex == 0 ? "HOST/P1" : (g_instIndex == 1 ? "CLIENT/P2" : "STANDALONE?"), g_splitScreen);
        CreateThread(nullptr, 0, monitorThread, nullptr, 0, nullptr);
        CreateThread(nullptr, 0, menuThread, nullptr, 0, nullptr);
        // hook CreateMutexA immediately so a second copy can start alongside the first
        MH_STATUS dst = MH_Initialize();
        logf("dllmain: MH_Initialize=%d", (int)dst);
        if (dst == MH_OK) {
            if (MH_CreateHook((LPVOID)&CreateMutexA, (LPVOID)&hk_CreateMutexA, (LPVOID*)&orig_CreateMutexA) == MH_OK)
                MH_EnableHook((LPVOID)&CreateMutexA);
            // Hook XInputGetState early (the game dynamically loads XINPUT1_3.dll at mission start)
            HMODULE xi = LoadLibraryA("XINPUT1_3.dll");
            if (!xi) xi = LoadLibraryA("XINPUT1_4.dll");
            if (xi) {
                FARPROC p = GetProcAddress(xi, "XInputGetState");
                if (p && MH_CreateHook((LPVOID)p, (LPVOID)&hk_XInputGetState, (LPVOID*)&orig_XInputGetState) == MH_OK)
                    MH_EnableHook((LPVOID)p);
                // NOTE: do NOT hook XInputSetState here (MinHook on it crashed launches); P1 rumble is
                // disabled live via a memory patch of XInputSetState's entry instead.
            }
        }
        // Hook the d3d9.dll export synchronously before the exe entry point can create the device
        // (outside the MH_OK branch so an already-initialized MinHook still gets the export hook).
        // Note: exePath has already been stripped to the directory above, so do not test it for "DX9".
        if (g_splitScreen) {
            installD3D9Hooks();
            void* renderUpdateVa = (void*)((uintptr_t)GetModuleHandleA(NULL) + 0x2ce40u);
            if (MH_CreateHook(renderUpdateVa, (LPVOID)&hkRenderUpdate, (LPVOID*)&orig_renderUpdate) == MH_OK &&
                MH_EnableHook(renderUpdateVa) == MH_OK)
                logf("hook installed: renderUpdate %p (early, force scene RT size before rebuild)", renderUpdateVa);
            else
                logf("renderUpdate early hook failed (non-fatal) at %p", renderUpdateVa);
        }
        HANDLE h = CreateThread(nullptr, 0, initThread, nullptr, 0, nullptr);
        if (h) CloseHandle(h);
    }
    return TRUE;
}

