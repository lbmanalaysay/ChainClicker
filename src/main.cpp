/* ChainClicker - Copyright (C) 2026 ChainClicker contributors. GPL-3.0-or-later, see LICENSE. */
/* ChainClicker: Windows input and focus layer. The interface is in ui.inl,
   the on-screen overlays in overlay.inl and the window code in app.inl. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include <mmsystem.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "engine.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

#ifndef APP_VERSION
#define APP_VERSION "v1.0.0"
#endif
#define OUR_TAG ((ULONG_PTR)0x43484E43)  /* marks our own input so it never retriggers */
#define WM_CAPTURED (WM_APP + 1)
#define WM_WAKE (WM_APP + 2)             /* engine state changed: redraw */

enum { CAP_NONE, CAP_MASTER, CAP_PANEL, CAP_CHAT, CAP_TRIGGER, CAP_STOP, CAP_KEY, CAP_TKEY, CAP_PICK };

static Engine E;
static CRITICAL_SECTION lock;
static HWND win;
static volatile LONG capturing = CAP_NONE, quitting = 0, hooks_ok = 1;
static Combo cap_combo;                  /* keys collected so far, guarded by lock */
static unsigned char cap_swallow[NCODES];
static long long down_at[NCODES];
static volatile LONG pick_x, pick_y, pick_color, pick_eat_up;   /* result of the click picker */

static long long now_ms(void) {
    static LARGE_INTEGER f; LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return t.QuadPart * 1000 / f.QuadPart;
}

/* ---------- input out ---------- */
static void send_code(int code, int down) {
    INPUT in; ZeroMemory(&in, sizeof in);
    if (code == VK_LBUTTON || code == VK_RBUTTON || code == VK_MBUTTON ||
        code == VK_XBUTTON1 || code == VK_XBUTTON2 || code >= CODE_WHEEL_UP) {
        in.type = INPUT_MOUSE;
        in.mi.dwExtraInfo = OUR_TAG;
        /* SendInput takes logical buttons; the system applies any left/right swap. */
        if (code == VK_LBUTTON) in.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
        else if (code == VK_RBUTTON) in.mi.dwFlags = down ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
        else if (code == VK_MBUTTON) in.mi.dwFlags = down ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
        else if (code >= CODE_WHEEL_UP) {
            if (!down) return;
            in.mi.dwFlags = MOUSEEVENTF_WHEEL;
            in.mi.mouseData = (DWORD)(code == CODE_WHEEL_UP ? WHEEL_DELTA : -WHEEL_DELTA);
        } else {
            in.mi.dwFlags = down ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
            in.mi.mouseData = code == VK_XBUTTON1 ? XBUTTON1 : XBUTTON2;
        }
    } else {
        UINT sc = MapVirtualKeyW(code, 4 /* MAPVK_VK_TO_VSC_EX */);
        in.type = INPUT_KEYBOARD;
        in.ki.dwExtraInfo = OUR_TAG;
        in.ki.dwFlags = down ? 0 : KEYEVENTF_KEYUP;
        switch (code) {  /* keys that need the extended flag */
            case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT: case VK_INSERT: case VK_DELETE:
            case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT: case VK_RCONTROL: case VK_RMENU:
            case VK_DIVIDE: case VK_NUMLOCK: case VK_LWIN: case VK_RWIN:
                in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY; break;
        }
        if ((sc & 0xFF00) == 0xE000) in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        in.ki.wVk = (WORD)code;   /* ignored by Windows when a scan code is given */
        if (sc & 0xFF) { in.ki.wScan = sc & 0xFF; in.ki.dwFlags |= KEYEVENTF_SCANCODE; }
    }
    SendInput(1, &in, sizeof in);
}

/* Absolute move over the whole virtual desktop (all monitors). */
static void send_move(int x, int y) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw < 2 || vh < 2) return;
    long long nx = ((long long)(x - vx) * 65535 + (vw - 1) / 2) / (vw - 1);
    long long ny = ((long long)(y - vy) * 65535 + (vh - 1) / 2) / (vh - 1);
    INPUT in; ZeroMemory(&in, sizeof in);
    in.type = INPUT_MOUSE;
    in.mi.dx = (LONG)(nx < 0 ? 0 : nx > 65535 ? 65535 : nx);
    in.mi.dy = (LONG)(ny < 0 ? 0 : ny > 65535 ? 65535 : ny);
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    in.mi.dwExtraInfo = OUR_TAG;
    SendInput(1, &in, sizeof in);
}
static void send_out(const Out *o) {
    if (o->code == CODE_MOVE) send_move(o->x, o->y);
    else send_code(o->code, o->down);
}

/* ---------- reading pixels from the screen ---------- */
/* Copies only the small square that is asked for, so one test costs well under a millisecond. */
struct Sampler { HDC scr, mem; HBITMAP bmp, old; unsigned *bits; };
#define SAMPLE_SIDE (2 * MAX_RADIUS + 1)
static void sampler_close(Sampler *s) {
    if (s->mem && s->old) SelectObject(s->mem, s->old);
    if (s->bmp) DeleteObject(s->bmp);
    if (s->mem) DeleteDC(s->mem);
    if (s->scr) ReleaseDC(NULL, s->scr);
    memset(s, 0, sizeof *s);
}
static int sampler_open(Sampler *s) {
    if (s->mem) return 1;
    s->scr = GetDC(NULL);
    if (!s->scr) return 0;
    s->mem = CreateCompatibleDC(s->scr);
    BITMAPINFO bi; ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = SAMPLE_SIDE; bi.bmiHeader.biHeight = -SAMPLE_SIDE;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    if (s->mem) s->bmp = CreateDIBSection(s->scr, &bi, DIB_RGB_COLORS, (void **)&s->bits, NULL, 0);
    if (!s->bmp) { sampler_close(s); return 0; }
    s->old = (HBITMAP)SelectObject(s->mem, s->bmp);
    return 1;
}
static int grab(Sampler *s, int x0, int y0, int n) {
    if (!sampler_open(s)) return 0;
    if (!BitBlt(s->mem, 0, 0, n, n, s->scr, x0, y0, SRCCOPY)) { sampler_close(s); return 0; }  /* e.g. display change */
    GdiFlush();
    return 1;
}
/* Engine callback: is there a pixel of the wanted colour around the point? */
static int sample_pixel(void *ctx, const Term *t, int *fx, int *fy) {
    Sampler *s = (Sampler *)ctx;
    int r = t->radius > MAX_RADIUS ? MAX_RADIUS : t->radius, n = 2 * r + 1;
    int x0 = t->x - r, y0 = t->y - r;
    if (!grab(s, x0, y0, n)) return 0;
    int cr = (t->color >> 16) & 255, cg = (t->color >> 8) & 255, cb = t->color & 255, tol = t->tol;
    int best = -1, bx = 0, by = 0;
    for (int dy = 0; dy < n; dy++)
        for (int dx = 0; dx < n; dx++) {
            unsigned p = s->bits[dy * SAMPLE_SIDE + dx];
            if (abs((int)((p >> 16) & 255) - cr) > tol || abs((int)((p >> 8) & 255) - cg) > tol || abs((int)(p & 255) - cb) > tol) continue;
            int d = (dx - r) * (dx - r) + (dy - r) * (dy - r);      /* prefer the one nearest the point */
            if (best < 0 || d < best) { best = d; bx = dx; by = dy; }
        }
    if (best < 0) return 0;
    *fx = x0 + bx; *fy = y0 + by;
    return 1;
}
static int colour_at(Sampler *s, int x, int y) {
    if (!grab(s, x, y, 1)) return 0;
    return (int)(s->bits[0] & 0xFFFFFF);
}
static Sampler engine_smp, hook_smp, ui_smp;   /* one per thread that reads the screen */

/* ---------- focus detection ---------- */
static void exe_of_pid(DWORD pid, char *out, int cap) {
    wchar_t path[1024]; DWORD n = 1024; out[0] = 0;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (p) {
        if (QueryFullProcessImageNameW(p, 0, path, &n)) {
            wchar_t *b = wcsrchr(path, L'\\');
            WideCharToMultiByte(CP_UTF8, 0, b ? b + 1 : path, -1, out, cap, NULL, NULL);
        }
        CloseHandle(p);
    }
    if (out[0]) return;
    /* Fallback that needs no handle to the process. */
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe; pe.dwSize = sizeof pe;
    if (Process32FirstW(s, &pe)) do {
        if (pe.th32ProcessID == pid) { WideCharToMultiByte(CP_UTF8, 0, pe.szExeFile, -1, out, cap, NULL, NULL); break; }
    } while (Process32NextW(s, &pe));
    CloseHandle(s);
}

/* Forget keys whose release we never saw (for example while an administrator
   window or the lock screen had focus), so they cannot jam a combination. */
static void resync_keys(long long t) {
    for (int k = 1; k < 256; k++) {
        if (!E.phys[k] || E.swallowed[k] || E.refs[k] || t - down_at[k] < 1000) continue;
        if (k <= VK_XBUTTON2 && GetSystemMetrics(SM_SWAPBUTTON)) continue;
        if (!(GetAsyncKeyState(k) & 0x8000)) engine_input(&E, k, 0, t);
    }
}

/* Anything the interface shows; used to wake it only when something changed. */
static unsigned state_signature(void) {
    unsigned h = 2166136261u;
#define MIX(v) h = (h ^ (unsigned)(v)) * 16777619u
    MIX(E.enabled); MIX(E.fg); MIX(E.live); MIX(E.panel);
    int p = E.fg >= 0 ? E.fg : E.panel_profile;
    if (p >= 0) {
        MIX(E.chat[p].open);
        for (int i = 0; i < E.cfg.profiles[p].nchains; i++) MIX(E.run[p][i].running);
    }
#undef MIX
    return h;
}

static DWORD WINAPI engine_thread(LPVOID unused) {
    static Out out[QMAX];
    DWORD last_pid = 0; long long checked = 0; char exe[600] = ""; unsigned sig = 0;
    (void)unused;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    while (!quitting) {
        DWORD pid = 0; HWND fg = GetForegroundWindow();
        if (fg) GetWindowThreadProcessId(fg, &pid);
        long long t = now_ms();
        int moved = pid != last_pid;
        if (moved || t - checked > 1000) {
            if (pid) exe_of_pid(pid, exe, sizeof exe); else exe[0] = 0;
            last_pid = pid; checked = t;
        }
        EnterCriticalSection(&lock);
        if (moved) resync_keys(t);
        /* Programs without their own profile use the default one; we never do. */
        int profile = pid && pid != GetCurrentProcessId() && exe[0] ? config_profile_for(&E.cfg, exe) : -1;
        engine_set_profile(&E, profile, t);
        engine_tick(&E, t);
        int n = E.qn; memcpy(out, E.q, n * sizeof *out); E.qn = 0;
        int busy = engine_running(&E, E.live);
        unsigned s = state_signature();
        LeaveCriticalSection(&lock);
        for (int i = 0; i < n; i++) send_out(&out[i]);  /* outside the lock */
        if (s != sig) { sig = s; PostMessageW(win, WM_WAKE, 0, 0); }
        Sleep(busy ? 1 : 5);
    }
    return 0;
}

/* ---------- input in (low level hooks on their own thread) ---------- */
/* Left and right Shift/Ctrl/Alt count as the same key inside a combination. */
static void capture_finish(LONG what) {
    if (cap_combo.n > 1)
        for (int i = 0; i < cap_combo.n; i++) cap_combo.key[i] = generic_modifier(cap_combo.key[i]);
    InterlockedExchange(&capturing, CAP_NONE);
    PostMessageW(win, WM_CAPTURED, what, 0);
}
static int capture_input(int code, int down) {
    LONG what = capturing;
    if (down) {
        if (what == CAP_NONE) return cap_swallow[code];     /* auto-repeat of a captured key */
        if (code == VK_ESCAPE && cap_combo.n == 0) {
            InterlockedExchange(&capturing, CAP_NONE);
            PostMessageW(win, WM_CAPTURED, CAP_NONE, 0);
        } else if (!cap_swallow[code] && cap_combo.n < MAX_COMBO) {
            cap_combo.key[cap_combo.n++] = code;
            if (what == CAP_KEY || what == CAP_TKEY) capture_finish(what);      /* a step takes one key */
            else PostMessageW(win, WM_WAKE, 0, 0);
        }
        cap_swallow[code] = 1;
        return 1;
    }
    if (!cap_swallow[code]) return 0;
    cap_swallow[code] = 0;
    if (what != CAP_NONE && cap_combo.n) capture_finish(what);   /* first release ends it */
    return 1;
}
static int handle_input(int code, int down) {
    if (code <= 0 || code >= NCODES) return 0;
    EnterCriticalSection(&lock);
    long long t = now_ms();
    int r;
    if (capturing == CAP_PICK && down && code == VK_ESCAPE) {      /* Esc cancels picking; other keys pass through */
        InterlockedExchange(&capturing, CAP_NONE);
        PostMessageW(win, WM_CAPTURED, CAP_NONE, 0);
        cap_swallow[code] = 1;
        r = 1;
    } else if (((capturing != CAP_NONE && capturing != CAP_PICK) || cap_swallow[code]) && capture_input(code, down)) r = 1;
    else {
        if (down && !E.phys[code]) down_at[code] = t;
        int panel = E.panel, enabled = E.enabled;
        r = engine_input(&E, code, down, t);
        if (panel != E.panel || enabled != E.enabled) PostMessageW(win, WM_WAKE, 0, 0);
    }
    LeaveCriticalSection(&lock);
    return r;
}
static LRESULT CALLBACK kb_hook(int n, WPARAM w, LPARAM l) {
    KBDLLHOOKSTRUCT *k = (KBDLLHOOKSTRUCT *)l;
    if (n == HC_ACTION && k->dwExtraInfo != OUR_TAG &&
        handle_input((int)k->vkCode, w == WM_KEYDOWN || w == WM_SYSKEYDOWN)) return 1;
    return CallNextHookEx(NULL, n, w, l);
}
static LRESULT CALLBACK ms_hook(int n, WPARAM w, LPARAM l) {
    MSLLHOOKSTRUCT *m = (MSLLHOOKSTRUCT *)l;
    /* Picking a screen position: the click is taken, not passed on to whatever is under it. */
    if (n == HC_ACTION && m->dwExtraInfo != OUR_TAG && (w == WM_LBUTTONDOWN || w == WM_LBUTTONUP)) {
        if (w == WM_LBUTTONDOWN && capturing == CAP_PICK) {
            pick_x = m->pt.x; pick_y = m->pt.y;
            pick_color = colour_at(&hook_smp, m->pt.x, m->pt.y);
            pick_eat_up = 1;
            InterlockedExchange(&capturing, CAP_NONE);
            PostMessageW(win, WM_CAPTURED, CAP_PICK, 0);
            return 1;
        }
        if (w == WM_LBUTTONUP && pick_eat_up) { pick_eat_up = 0; return 1; }
    }
    if (n == HC_ACTION && m->dwExtraInfo != OUR_TAG && w != WM_MOUSEMOVE) {
        int code = 0, down = 0;
        /* Hooks report physical buttons; convert to logical for swapped mice. */
        int sw = GetSystemMetrics(SM_SWAPBUTTON);
        switch (w) {
            case WM_LBUTTONDOWN: down = 1; /* fall through */
            case WM_LBUTTONUP: code = sw ? VK_RBUTTON : VK_LBUTTON; break;
            case WM_RBUTTONDOWN: down = 1; /* fall through */
            case WM_RBUTTONUP: code = sw ? VK_LBUTTON : VK_RBUTTON; break;
            case WM_MBUTTONDOWN: down = 1; /* fall through */
            case WM_MBUTTONUP: code = VK_MBUTTON; break;
            case WM_XBUTTONDOWN: down = 1; /* fall through */
            case WM_XBUTTONUP: code = HIWORD(m->mouseData) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2; break;
            case WM_MOUSEWHEEL: {
                code = (short)HIWORD(m->mouseData) > 0 ? CODE_WHEEL_UP : CODE_WHEEL_DOWN;
                int r = handle_input(code, 1);
                int r2 = handle_input(code, 0);
                if (r || r2) return 1;
                return CallNextHookEx(NULL, n, w, l);
            }
        }
        if (code && handle_input(code, down)) return 1;
    }
    return CallNextHookEx(NULL, n, w, l);
}
static DWORD WINAPI hook_thread(LPVOID ready) {
    MSG m;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    PeekMessageW(&m, NULL, 0, 0, PM_NOREMOVE);
    HHOOK a = SetWindowsHookExW(WH_KEYBOARD_LL, kb_hook, GetModuleHandleW(NULL), 0);
    HHOOK b = SetWindowsHookExW(WH_MOUSE_LL, ms_hook, GetModuleHandleW(NULL), 0);
    if (!a || !b) InterlockedExchange(&hooks_ok, 0);
    SetEvent((HANDLE)ready);
    while (GetMessageW(&m, NULL, 0, 0) > 0) { }
    if (a) UnhookWindowsHookEx(a);
    if (b) UnhookWindowsHookEx(b);
    return 0;
}

#include "ui.inl"
#include "overlay.inl"
#include "app.inl"
