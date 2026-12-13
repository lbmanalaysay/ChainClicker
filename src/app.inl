/* ---------- windows, rendering and the control panel ---------- */
#define WIDEN2(x) L##x
#define WIDEN(x) WIDEN2(x)
static ID3D11Device *dev;
static ID3D11DeviceContext *ctx;

/* One of these per ImGui window: the main window and the control panel. */
struct View {
    HWND hwnd;
    IDXGISwapChain *swap;
    ID3D11RenderTargetView *rtv;
    ImGuiContext *gui;
    UINT new_w, new_h;
    ImFont *title;
};
static View main_view, panel_view;
static int device_lost = 0;
static int panel_shown = 0, panel_had_focus = 0;
static HWND panel_return;                 /* the window that had focus before the panel */

static void make_target(View *v) {
    ID3D11Texture2D *b = NULL;
    if (SUCCEEDED(v->swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&b))) { dev->CreateRenderTargetView(b, NULL, &v->rtv); b->Release(); }
}
static void drop_target(View *v) { if (v->rtv) { v->rtv->Release(); v->rtv = NULL; } }
static bool make_swap(View *v) {
    IDXGIDevice *gd = NULL; IDXGIAdapter *ad = NULL; IDXGIFactory *fa = NULL;
    bool ok = false;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice), (void **)&gd)) && SUCCEEDED(gd->GetAdapter(&ad)) &&
        SUCCEEDED(ad->GetParent(__uuidof(IDXGIFactory), (void **)&fa))) {
        DXGI_SWAP_CHAIN_DESC d; ZeroMemory(&d, sizeof d);
        d.BufferCount = 2; d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.OutputWindow = v->hwnd; d.SampleDesc.Count = 1; d.Windowed = TRUE; d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        ok = SUCCEEDED(fa->CreateSwapChain(dev, &d, &v->swap));
        fa->MakeWindowAssociation(v->hwnd, DXGI_MWA_NO_ALT_ENTER);
    }
    if (fa) fa->Release();
    if (ad) ad->Release();
    if (gd) gd->Release();
    if (ok) make_target(v);
    return ok;
}
static bool make_device(void) {
    const D3D_FEATURE_LEVEL want[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL got;
    D3D_DRIVER_TYPE types[] = { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP };
    for (int i = 0; i < 2; i++)
        if (SUCCEEDED(D3D11CreateDevice(NULL, types[i], NULL, 0, want, 2, D3D11_SDK_VERSION, &dev, &got, &ctx))) return true;
    return false;
}

static ImFont *load_font(const char *file, float size) {
    char path[MAX_PATH + 40]; char dir[MAX_PATH];
    GetWindowsDirectoryA(dir, MAX_PATH);
    snprintf(path, sizeof path, "%s\\Fonts\\%s", dir, file);
    ImGuiIO &io = ImGui::GetIO();
    static const ImWchar ranges[] = { 0x20, 0xFF, 0x0400, 0x052F, 0x2010, 0x2027, 0 };  /* Latin, Cyrillic, punctuation */
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return io.Fonts->AddFontFromFileTTF(path, size, NULL, ranges);
    /* Fallback: the font embedded at build time. */
    ImFontConfig cfg; cfg.FontDataOwnedByAtlas = false;
    extern const unsigned char font_start[] asm("font_start"), font_end[] asm("font_end");
    return io.Fonts->AddFontFromMemoryTTF((void *)font_start, (int)(font_end - font_start), size, &cfg, ranges);
}
static void init_gui(View *v) {
    v->gui = ImGui::CreateContext();
    ImGui::SetCurrentContext(v->gui);
    ImGui::GetIO().IniFilename = NULL;
    apply_style();
    load_font("segoeui.ttf", 17 * S);
    v->title = load_font("segoeuib.ttf", 23 * S);
    ImGui_ImplWin32_Init(v->hwnd);
    ImGui_ImplDX11_Init(dev, ctx);
}

/* After a graphics driver reset everything drawn with it must be rebuilt. */
static bool recover_device(void) {
    View *views[] = { &main_view, &panel_view };
    for (View *v : views) {
        ImGui::SetCurrentContext(v->gui); ImGui_ImplDX11_Shutdown();
        drop_target(v); if (v->swap) { v->swap->Release(); v->swap = NULL; }
    }
    ctx->Release(); dev->Release(); ctx = NULL; dev = NULL;
    for (int tries = 0; tries < 20; tries++, Sleep(500)) {
        if (!make_device()) continue;
        if (make_swap(&main_view) && make_swap(&panel_view)) {
            for (View *v : views) { ImGui::SetCurrentContext(v->gui); ImGui_ImplDX11_Init(dev, ctx); }
            device_lost = 0;
            return true;
        }
        return false;
    }
    return false;
}

/* ---------- control panel ---------- */
/* Windows only lets a background program take focus under some conditions. */
static void force_foreground(HWND h) {
    if (SetForegroundWindow(h) && GetForegroundWindow() == h) return;
    DWORD other = GetWindowThreadProcessId(GetForegroundWindow(), NULL), me = GetCurrentThreadId();
    if (other && other != me && AttachThreadInput(me, other, TRUE)) {
        BringWindowToTop(h);
        SetForegroundWindow(h);
        AttachThreadInput(me, other, FALSE);
    }
    if (GetForegroundWindow() == h) return;
    INPUT in; ZeroMemory(&in, sizeof in);             /* an empty mouse move of our own */
    in.type = INPUT_MOUSE; in.mi.dwFlags = MOUSEEVENTF_MOVE; in.mi.dwExtraInfo = OUR_TAG;
    SendInput(1, &in, sizeof in);
    SetForegroundWindow(h);
}
static void panel_show(void) {
    HWND fg = GetForegroundWindow();
    DWORD pid = 0; if (fg) GetWindowThreadProcessId(fg, &pid);
    panel_return = pid != GetCurrentProcessId() ? fg : NULL;
    MONITORINFO mi; mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromWindow(fg ? fg : win, MONITOR_DEFAULTTOPRIMARY), &mi);
    int p = snap.panel_profile, n = p >= 0 && p < ui.nprofiles ? ui.profiles[p].nchains : 0;
    int w = (int)(480 * S), h = (int)((140 + 40 * (n < 1 ? 1 : n)) * S);
    int max_h = (mi.rcMonitor.bottom - mi.rcMonitor.top) * 8 / 10;
    if (h > max_h) h = max_h;
    int x = (mi.rcMonitor.left + mi.rcMonitor.right - w) / 2, y = (mi.rcMonitor.top + mi.rcMonitor.bottom - h) / 2;
    Sleep(25);                      /* let the released keys reach the game first */
    SetWindowPos(panel_view.hwnd, HWND_TOPMOST, x, y, w, h, SWP_SHOWWINDOW);
    force_foreground(panel_view.hwnd);
    ClipCursor(NULL);               /* games often lock the cursor to a crosshair */
    SetCursorPos(x + w / 2, y + h / 2);
    SetCursor(LoadCursor(NULL, IDC_ARROW));
    panel_shown = 1; panel_had_focus = 0;
}
static void panel_hide(void) {
    HWND fg = GetForegroundWindow();
    if ((fg == panel_view.hwnd || !fg) && panel_return && IsWindow(panel_return)) SetForegroundWindow(panel_return);
    ShowWindow(panel_view.hwnd, SW_HIDE);
    panel_shown = 0; panel_return = NULL;
}
static void panel_request_close(void) {
    EnterCriticalSection(&lock); engine_panel_close(&E, now_ms()); LeaveCriticalSection(&lock);
    PostMessageW(win, WM_WAKE, 0, 0);
}

static void draw_panel(void) {
    const ImGuiViewport *v = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(v->WorkPos); ImGui::SetNextWindowSize(v->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 2 * S);
    ImGui::PushStyleColor(ImGuiCol_Border, ACCENT);
    ImGui::Begin("panel", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    int p = snap.panel_profile;
    if (p >= 0 && p < ui.nprofiles) {
        Profile *f = &ui.profiles[p];
        ImGui::PushFont(panel_view.title); ImGui::TextColored(ACCENT, "%s", f->name); ImGui::PopFont();
        ImGui::SameLine(ImGui::GetContentRegionMax().x - toggle_width() - 70 * S);
        label("Macros");
        int en = snap.enabled;
        if (toggle("##master", &en)) set_master(en);
        if (snap.chat[p]) {
            if (accent_button("Chat pause is on - resume", ImVec2(-1, 0))) {
                EnterCriticalSection(&lock); engine_chat_resume(&E, p, now_ms()); LeaveCriticalSection(&lock);
                PostMessageW(win, WM_WAKE, 0, 0);
            }
        }
        ImGui::Separator();
        static int numeral[MAX_CHAINS];
        chain_numerals(f, numeral);
        ImGui::BeginChild("chains", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() - 6 * S));
        if (!f->nchains) ImGui::TextColored(MUTED, "This profile has no chains.");
        if (ImGui::BeginTable("t", 3, ImGuiTableFlags_RowBg)) {
            ImGui::TableSetupColumn("on", ImGuiTableColumnFlags_WidthFixed, toggle_width());
            ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 1.2f);
            ImGui::TableSetupColumn("key", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            for (int i = 0; i < f->nchains; i++) {
                Chain *c = &f->chains[i];
                ImGui::PushID((int)c->id);
                ImGui::TableNextRow(0, 34 * S);
                ImGui::TableNextColumn();
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 3 * S);
                if (toggle("##on", &c->enabled, numeral[i])) changed();
                ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding();
                ImGui::TextColored(snap.run[p][i] ? GREEN : c->enabled ? ImVec4(0.93f, 0.94f, 0.96f, 1) : MUTED, "%s", c->name);
                ImGui::TableNextColumn(); ImGui::AlignTextToFramePadding();
                char key[256]; combo_name(&c->trigger, "no key", key, sizeof key);
                ImGui::TextColored(MUTED, "%s | %s", key, mode_word(c->mode));
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();
    }
    char key[256], hint[320];
    combo_name(&ui.app.panel, "the panel key", key, sizeof key);
    if (ui.app.panel_toggle) snprintf(hint, sizeof hint, "Press %s or Esc to close", key);
    else snprintf(hint, sizeof hint, "Release %s to close", key);
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(MUTED, "%s", hint);
    ImGui::SameLine(ImGui::GetContentRegionMax().x - 150 * S);
    if (ImGui::Button(ui.app.panel_toggle ? "Mode: press" : "Mode: hold", ImVec2(150 * S, 0))) { ui.app.panel_toggle = !ui.app.panel_toggle; changed(); }
    ImGui::End();
    ImGui::PopStyleColor(); ImGui::PopStyleVar();
}

static void render(View *v, void (*draw)(void)) {
    ImGui::SetCurrentContext(v->gui);
    if (v->new_w && v->new_h) {
        drop_target(v); v->swap->ResizeBuffers(0, v->new_w, v->new_h, DXGI_FORMAT_UNKNOWN, 0);
        v->new_w = v->new_h = 0; make_target(v);
    }
    if (!v->rtv) return;
    ImGui_ImplDX11_NewFrame(); ImGui_ImplWin32_NewFrame(); ImGui::NewFrame();
    f_title = v->title;
    draw();
    ImGui::Render();
    const float bg[4] = { 0.065f, 0.070f, 0.090f, 1 };
    ctx->OMSetRenderTargets(1, &v->rtv, NULL);
    ctx->ClearRenderTargetView(v->rtv, bg);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    HRESULT hr = v->swap->Present(v == &main_view ? 1 : 0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) device_lost = 1;
}

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);
static LRESULT gui_message(View *v, HWND h, UINT m, WPARAM w, LPARAM l) {
    if (!v->gui) return 0;
    ImGuiContext *old = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(v->gui);
    LRESULT r = ImGui_ImplWin32_WndProcHandler(h, m, w, l);
    ImGui::SetCurrentContext(old);
    return r;
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_CAPTURED) { if (w == CAP_NONE) cancel_capture(); else finish_capture((int)w); return 0; }
    if (gui_message(&main_view, h, m, w, l)) return 1;
    switch (m) {
    case WM_SIZE: if (w != SIZE_MINIMIZED) { main_view.new_w = LOWORD(l); main_view.new_h = HIWORD(l); } return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *i = (MINMAXINFO *)l;
        int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
        i->ptMinTrackSize.x = (LONG)(980 * S) < sw ? (LONG)(980 * S) : sw;
        i->ptMinTrackSize.y = (LONG)(620 * S) < sh - 80 ? (LONG)(620 * S) : sh - 80;
        return 0;
    }
    /* Do not swallow keys meant for another program once ours loses focus. */
    case WM_ACTIVATEAPP: if (!w) cancel_capture(); break;
    case WM_SYSCOMMAND: if ((w & 0xFFF0) == SC_KEYMENU) return 0; break;
    case WM_ENDSESSION: if (w && dirty) save(); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static LRESULT CALLBACK panel_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (gui_message(&panel_view, h, m, w, l)) return 1;
    switch (m) {
    case WM_SIZE: if (w != SIZE_MINIMIZED) { panel_view.new_w = LOWORD(l); panel_view.new_h = HIWORD(l); } return 0;
    case WM_ACTIVATE:                       /* clicking elsewhere or Alt+Tab closes it */
        if (LOWORD(w) != WA_INACTIVE) panel_had_focus = 1;
        else if (panel_shown && panel_had_focus) { panel_return = NULL; panel_request_close(); }
        break;
    case WM_CLOSE: panel_request_close(); return 0;
    case WM_SYSCOMMAND: if ((w & 0xFFF0) == SC_KEYMENU) return 0; break;
    }
    return DefWindowProcW(h, m, w, l);
}

/* Full height of the screen's work area, normal width, centred. */
static void place_main_window(void) {
    RECT work; SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int w = (int)(1060 * S), ww = work.right - work.left;
    if (w > ww) w = ww;
    int x = work.left + (ww - w) / 2;
    SetWindowPos(win, NULL, x, work.top, w, work.bottom - work.top, SWP_NOZORDER);
    /* Windows 10/11 add an invisible resize border; stretch so the visible edge reaches the taskbar. */
    RECT outer, seen;
    ShowWindow(win, SW_SHOWNA);
    if (GetWindowRect(win, &outer) && SUCCEEDED(DwmGetWindowAttribute(win, 9 /* extended frame bounds */, &seen, sizeof seen))) {
        int extra = outer.bottom - seen.bottom;
        if (extra > 0 && extra < 40)
            SetWindowPos(win, NULL, x, work.top, w, work.bottom - work.top + extra, SWP_NOZORDER);
    }
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    CreateMutexW(NULL, FALSE, L"ChainClickerSingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(NULL, L"ChainClicker is already running. Close it first (including older versions).", L"ChainClicker", MB_ICONINFORMATION);
        return 0;
    }
    ImGui_ImplWin32_EnableDpiAwareness();
    HDC dc = GetDC(NULL); S = GetDeviceCaps(dc, LOGPIXELSY) / 96.0f; ReleaseDC(NULL, dc);

    DWORD n = GetModuleFileNameW(NULL, cfg_path, MAX_PATH);
    wchar_t *slash = n ? wcsrchr(cfg_path, L'\\') : NULL;
    size_t base = slash ? (size_t)(slash + 1 - cfg_path) : 0;
    wcscpy(old_path, cfg_path);
    wcscpy(cfg_path + base, L"profiles.txt");
    wcscpy(old_path + base, L"macros.txt");
    InitializeCriticalSection(&lock);
    engine_init(&E);
    E.sample = sample_pixel; E.sample_ctx = &engine_smp;
    load();
    engine_apply(&E, &ui, now_ms());
    view = ui.nprofiles > 1 && config_default_index(&ui) == 0 ? 1 : config_default_index(&ui);

    WNDCLASSW wc; ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = L"ChainClickerWnd";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    RegisterClassW(&wc);
    win = CreateWindowExW(0, wc.lpszClassName, L"ChainClicker " WIDEN(APP_VERSION), WS_OVERLAPPEDWINDOW, 0, 0,
                          (int)(1060 * S), (int)(700 * S), NULL, NULL, inst, NULL);
    wc.lpfnWndProc = panel_proc; wc.lpszClassName = L"ChainClickerPanel";
    RegisterClassW(&wc);
    main_view.hwnd = win;
    panel_view.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"ChainClicker panel", WS_POPUP,
                                      0, 0, (int)(480 * S), (int)(300 * S), NULL, NULL, inst, NULL);
    if (!make_device() || !make_swap(&main_view) || !make_swap(&panel_view)) {
        MessageBoxW(NULL, L"Could not start DirectX 11.", L"ChainClicker", MB_ICONERROR); return 1;
    }
    init_gui(&main_view);
    init_gui(&panel_view);
    list_create(inst);
    place_main_window();
    ShowWindow(win, show);

    timeBeginPeriod(1);
    HANDLE ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    DWORD hook_id = 0;
    HANDLE ht = CreateThread(NULL, 0, hook_thread, ready, 0, &hook_id);
    WaitForSingleObject(ready, 3000);
    HANDLE et = CreateThread(NULL, 0, engine_thread, NULL, 0, NULL);

    bool done = false;
    long long drawn = 0;
    while (!done) {
        /* Redraw on input or state changes, otherwise slowly, to leave the CPU and GPU to the game. */
        HWND fg = GetForegroundWindow();
        DWORD idle = panel_shown ? 16 : fg == win ? 40 : 200;
        MsgWaitForMultipleObjects(0, NULL, FALSE, idle, QS_ALLINPUT);
        MSG m;
        int woke = 0, input = 0;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) done = true;
            if (m.message == WM_WAKE) woke = 1; else input = 1;
            TranslateMessage(&m); DispatchMessageW(&m);
        }
        if (done || (device_lost && !recover_device())) break;
        if (dirty && now_ms() - dirty_at > 400) save();
        take_snapshot();
        if (snap.panel && !panel_shown) panel_show();
        else if (!snap.panel && panel_shown) panel_hide();
        list_update();
        if (panel_shown) { render(&panel_view, draw_panel); Sleep(10); }
        /* The main window only needs frequent frames while you are using it. */
        long long t = now_ms();
        if (!IsIconic(win) && !panel_shown && (woke || input || GetForegroundWindow() == win || t - drawn >= 200)) {
            render(&main_view, draw_ui);
            drawn = t;
        }
    }

    /* Shut down: stop the engine, then lift anything still held. */
    InterlockedExchange(&quitting, 1);
    WaitForSingleObject(et, 2000);
    PostThreadMessageW(hook_id, WM_QUIT, 0, 0);
    WaitForSingleObject(ht, 2000);
    engine_stop_all(&E);
    for (int i = 0; i < E.qn; i++) send_out(&E.q[i]);
    timeEndPeriod(1);
    save();
    list_destroy();
    View *views[] = { &panel_view, &main_view };
    for (View *v : views) {
        ImGui::SetCurrentContext(v->gui);
        ImGui_ImplDX11_Shutdown(); ImGui_ImplWin32_Shutdown(); ImGui::DestroyContext(v->gui);
        drop_target(v); if (v->swap) v->swap->Release();
    }
    return 0;
}
