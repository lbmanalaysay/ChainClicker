/* ---------- on-screen chain list ----------
   A layered window painted with GDI+, so each row has its own transparency.
   Locked (the normal state) it is click-through and never takes focus. */
static HWND list_win;
static Gdiplus::PrivateFontCollection *embedded_fonts;
static Gdiplus::FontFamily *list_family;
static char list_state[512];           /* what is currently painted */
static RECT lock_button, grip_rect;
static long long list_raised = 0;


static void to_wide(const char *s, wchar_t *w, int cap) {
    if (!MultiByteToWideChar(CP_UTF8, 0, s, -1, w, cap)) w[0] = 0;
}
static Gdiplus::Color shade(int r, int g, int b, float a) { return Gdiplus::Color((BYTE)(a * 255), (BYTE)r, (BYTE)g, (BYTE)b); }
static void round_rect(Gdiplus::Graphics &g, const Gdiplus::Brush &brush, float x, float y, float w, float h, float r) {
    Gdiplus::GraphicsPath p;
    p.AddArc(x, y, 2 * r, 2 * r, 180, 90);
    p.AddArc(x + w - 2 * r, y, 2 * r, 2 * r, 270, 90);
    p.AddArc(x + w - 2 * r, y + h - 2 * r, 2 * r, 2 * r, 0, 90);
    p.AddArc(x, y + h - 2 * r, 2 * r, 2 * r, 90, 90);
    p.CloseFigure();
    g.FillPath(&brush, &p);
}
static float text_width(Gdiplus::Graphics &g, const Gdiplus::Font &f, const wchar_t *s) {
    Gdiplus::RectF box;
    g.MeasureString(s, -1, &f, Gdiplus::PointF(0, 0), Gdiplus::StringFormat::GenericTypographic(), &box);
    return box.Width;
}

struct Row { wchar_t name[64], key[160], num[16]; int running; };
static Row rows[MAX_CHAINS];

static void default_position(int *x, int *y) {
    RECT work; SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    *x = work.left + (int)(12 * S);
    *y = work.top + (work.bottom - work.top) * 3 / 10;
}

static void list_update(void) {
    int moving = overlay_moving;
    int p = moving ? view : snap.fg;
    int n = 0;
    const char *header = NULL;
    char head[160] = "";
    if (p >= 0 && p < ui.nprofiles) {
        static int numeral[MAX_CHAINS];
        const Profile *f = &ui.profiles[p];
        chain_numerals(f, numeral);
        for (int i = 0; i < f->nchains; i++) {
            const Chain *c = &f->chains[i];
            if (!c->enabled) continue;
            Row *r = &rows[n++];
            memset(r, 0, sizeof *r);
            char key[256], num[16] = "";
            combo_name(&c->trigger, "no key", key, sizeof key);
            if (numeral[i]) roman(numeral[i], num, sizeof num);
            to_wide(c->name, r->name, 64); r->name[63] = 0;
            to_wide(key, r->key, 160); r->key[159] = 0;
            to_wide(num, r->num, 16);
            r->running = snap.run[p][i] && snap.enabled && !snap.chat[p];
        }
        if (!snap.enabled) header = "MACROS OFF";
        else if (snap.chat[p]) header = "CHAT PAUSE  -  Enter or Esc";
        if (header) snprintf(head, sizeof head, "%s", header);
    }
    if (moving) snprintf(head, sizeof head, "Drag to move, corner to resize");
    int visible = moving || (ui.app.show_list && p >= 0 && !snap.panel && n > 0);
    if (!visible) {
        if (list_state[0]) { ShowWindow(list_win, SW_HIDE); list_state[0] = 0; }
        return;
    }
    /* Repaint only when something visible changed. */
    char state[sizeof list_state];
    int len = snprintf(state, sizeof state, "%d|%s|%d|%d|%d|%d|%d|%d|", moving, head, ui.app.list_placed, ui.app.list_x, ui.app.list_y, ui.app.list_idle, ui.app.list_scale, n);
    /* A hash of the rows (names may be in any alphabet). */
    unsigned long long hash = 1469598103934665603ULL;
    for (int i = 0; i < n; i++) {
        const unsigned char *b = (const unsigned char *)&rows[i];
        for (size_t k = 0; k < sizeof(Row); k++) hash = (hash ^ b[k]) * 1099511628211ULL;
    }
    snprintf(state + len, sizeof state - len, "%llu", hash);
    long long t = now_ms();
    if (!strcmp(state, list_state)) {
        if (t - list_raised > 1000) {     /* stay above games that raise themselves */
            SetWindowPos(list_win, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            list_raised = t;
        }
        return;
    }
    memcpy(list_state, state, sizeof state);

    int x, y;
    if (ui.app.list_placed) { x = ui.app.list_x; y = ui.app.list_y; } else default_position(&x, &y);
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN), vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN), vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (x < vx || x > vx + vw - 60) x = vx + (int)(12 * S);   /* monitor removed */
    if (y < vy || y > vy + vh - 60) y = vy + vh / 4;
    POINT origin = { x, y };
    MONITORINFO mi; mi.cbSize = sizeof mi;
    GetMonitorInfoW(MonitorFromPoint(origin, MONITOR_DEFAULTTONEAREST), &mi);

    const float Z = S * ui.app.list_scale / 100.0f;      /* the list has its own size */
    float rh = 28 * Z, gap = 4 * Z, pad = 10 * Z;
    int fit = (int)((mi.rcMonitor.bottom - y - 3 * rh) / (rh + gap));
    if (fit < 3) fit = 3;
    int hidden = 0;
    if (n > fit) {                         /* too many: running chains first */
        static Row sorted[MAX_CHAINS];
        int m = 0;
        for (int pass = 1; pass >= 0; pass--)
            for (int i = 0; i < n; i++) if (rows[i].running == pass) sorted[m++] = rows[i];
        memcpy(rows, sorted, m * sizeof(Row));
        hidden = n - fit; n = fit;
    }

    HDC screen = GetDC(NULL), mem = CreateCompatibleDC(screen);
    Gdiplus::Bitmap probe(1, 1, PixelFormat32bppPARGB);
    Gdiplus::Graphics measure(&probe);
    Gdiplus::Font font(list_family, 13 * Z, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font small(list_family, 12 * Z, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

    float name_w = 60 * Z, key_w = 30 * Z, num_w = 0;
    for (int i = 0; i < n; i++) {
        float a = text_width(measure, font, rows[i].name), b = text_width(measure, small, rows[i].key);
        float c = rows[i].num[0] ? text_width(measure, font, rows[i].num) + 14 * Z : 0;
        if (a > name_w) name_w = a;
        if (b > key_w) key_w = b;
        if (c > num_w) num_w = c;
    }
    if (name_w > 190 * Z) name_w = 190 * Z;
    if (key_w > 190 * Z) key_w = 190 * Z;
    wchar_t whead[160]; to_wide(head, whead, 160);
    float width = pad + 6 * Z + (num_w > 0 ? num_w + 6 * Z : 0) + name_w + 14 * Z + key_w + 12 * Z + pad;
    float button_w = moving ? 56 * Z : 0;
    if (head[0]) { float need = text_width(measure, font, whead) + 3 * pad + button_w; if (need > width) width = need; }
    int rows_total = n + (head[0] ? 1 : 0) + (hidden ? 1 : 0);
    int W = (int)(width + 1), H = (int)(rows_total * (rh + gap) - gap + 1);
    if (H < (int)rh) H = (int)rh;

    BITMAPINFO bi; ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (dib) {
        HGDIOBJ old = SelectObject(mem, dib);
        memset(bits, 0, (size_t)W * H * 4);
        {
            Gdiplus::Bitmap canvas(W, H, W * 4, PixelFormat32bppPARGB, (BYTE *)bits);
            Gdiplus::Graphics g(&canvas);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
            Gdiplus::StringFormat fmt(Gdiplus::StringFormat::GenericTypographic());
            fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
            fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
            float yy = 0;
            SetRectEmpty(&lock_button);
            SetRectEmpty(&grip_rect);
            if (head[0]) {
                Gdiplus::SolidBrush bg(shade(20, 22, 30, 0.92f)), text(shade(237, 158, 51, 1));
                round_rect(g, bg, 0, yy, (float)W - 1, rh, 7 * Z);
                g.DrawString(whead, -1, &font, Gdiplus::RectF(pad, yy, W - 2 * pad - button_w, rh), &fmt, &text);
                if (moving) {
                    float bx = W - button_w - 5 * Z;
                    Gdiplus::SolidBrush btn(shade(237, 158, 51, 1)), ink(shade(25, 17, 5, 1));
                    round_rect(g, btn, bx, yy + 4 * Z, button_w, rh - 8 * Z, 5 * Z);
                    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
                    g.DrawString(L"Lock", -1, &font, Gdiplus::RectF(bx, yy, button_w, rh), &fmt, &ink);
                    fmt.SetAlignment(Gdiplus::StringAlignmentNear);
                    SetRect(&lock_button, (int)bx, (int)yy, W, (int)(yy + rh));
                }
                yy += rh + gap;
            }
            for (int i = 0; i < n; i++, yy += rh + gap) {
                float idle = ui.app.list_idle / 100.0f;
                float a = rows[i].running ? 1.0f : idle;
                Gdiplus::SolidBrush bg(rows[i].running ? shade(38, 44, 60, 0.94f) : shade(14, 16, 22, idle * 0.85f));
                round_rect(g, bg, 0, yy, (float)W - 1, rh, 7 * Z);
                if (rows[i].running) {
                    Gdiplus::SolidBrush bar(shade(90, 210, 133, 1));
                    round_rect(g, bar, 0, yy, 5 * Z, rh, 2 * Z);
                }
                float xx = pad + 4 * Z;
                Gdiplus::SolidBrush white(shade(240, 242, 248, a)), amber(shade(247, 178, 80, a)), ink(shade(25, 17, 5, a));
                if (num_w > 0) {
                    if (rows[i].num[0]) {
                        Gdiplus::SolidBrush badge(shade(237, 158, 51, a));
                        round_rect(g, badge, xx, yy + 5 * Z, num_w, rh - 10 * Z, (rh - 10 * Z) * 0.5f);
                        fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
                        g.DrawString(rows[i].num, -1, &font, Gdiplus::RectF(xx, yy, num_w, rh), &fmt, &ink);
                        fmt.SetAlignment(Gdiplus::StringAlignmentNear);
                    }
                    xx += num_w + 6 * Z;
                }
                g.DrawString(rows[i].name, -1, &font, Gdiplus::RectF(xx, yy, name_w + 2 * Z, rh), &fmt, &white);
                fmt.SetAlignment(Gdiplus::StringAlignmentFar);
                g.DrawString(rows[i].key, -1, &small, Gdiplus::RectF(W - pad - key_w - 2 * Z, yy, key_w + 2 * Z, rh), &fmt, &amber);
                fmt.SetAlignment(Gdiplus::StringAlignmentNear);
            }
            if (moving) {                                    /* resize grip in the bottom-right corner */
                float gs = 16 * Z;
                SetRect(&grip_rect, (int)(W - gs - 2), (int)(H - gs - 2), W, H);
                Gdiplus::Pen pen(shade(237, 158, 51, 1), 2 * Z);
                pen.SetStartCap(Gdiplus::LineCapRound); pen.SetEndCap(Gdiplus::LineCapRound);
                for (int k = 0; k < 3; k++) {
                    float o = (4 + k * 5) * Z;
                    g.DrawLine(&pen, (float)W - 3 * Z, (float)H - o - 1 * Z, (float)W - o - 1 * Z, (float)H - 3 * Z);
                }
            }
            if (hidden) {
                wchar_t more[32]; _snwprintf(more, 31, L"+%d more", hidden); more[31] = 0;
                Gdiplus::SolidBrush text(shade(200, 204, 214, 0.7f));
                g.DrawString(more, -1, &small, Gdiplus::RectF(pad, yy, W - 2 * pad, rh), &fmt, &text);
            }
        }
        SIZE size = { W, H }; POINT zero = { 0, 0 };
        BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UpdateLayeredWindow(list_win, screen, &origin, &size, mem, &zero, 0, &blend, ULW_ALPHA);
        ShowWindow(list_win, SW_SHOWNOACTIVATE);
        SetWindowPos(list_win, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        list_raised = t;
        SelectObject(mem, old);
        DeleteObject(dib);
    }
    DeleteDC(mem);
    ReleaseDC(NULL, screen);
}

static void overlay_set_moving(int on) {
    overlay_moving = on;
    LONG_PTR ex = GetWindowLongPtrW(list_win, GWL_EXSTYLE);
    SetWindowLongPtrW(list_win, GWL_EXSTYLE, on ? ex & ~WS_EX_TRANSPARENT : ex | WS_EX_TRANSPARENT);
    /* Dragging must not also fire macros. */
    EnterCriticalSection(&lock); engine_set_suspended(&E, on, now_ms()); LeaveCriticalSection(&lock);
    list_state[0] = 0;
    if (!on) ShowWindow(list_win, SW_HIDE);
    PostMessageW(win, WM_WAKE, 0, 0);
}

static int resizing = 0, rs_scale = 100;
static POINT rs_start; static SIZE rs_size;
static LRESULT CALLBACK list_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_NCHITTEST: {
        if (!overlay_moving) return HTTRANSPARENT;
        POINT p = { (short)LOWORD(l), (short)HIWORD(l) }; ScreenToClient(h, &p);
        return PtInRect(&lock_button, p) || PtInRect(&grip_rect, p) ? HTCLIENT : HTCAPTION;
    }
    case WM_SETCURSOR:
        if (overlay_moving && LOWORD(l) == HTCLIENT) {
            POINT p; GetCursorPos(&p); ScreenToClient(h, &p);
            if (PtInRect(&grip_rect, p)) { SetCursor(LoadCursor(NULL, IDC_SIZENWSE)); return TRUE; }
            SetCursor(LoadCursor(NULL, IDC_ARROW)); return TRUE;
        }
        break;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_LBUTTONDOWN: {
        POINT p = { (short)LOWORD(l), (short)HIWORD(l) };
        if (overlay_moving && PtInRect(&grip_rect, p)) {
            RECT r; GetWindowRect(h, &r);
            rs_size.cx = r.right - r.left; rs_size.cy = r.bottom - r.top;
            GetCursorPos(&rs_start);
            rs_scale = ui.app.list_scale;
            resizing = 1;
            SetCapture(h);
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (resizing) {
            POINT p; GetCursorPos(&p);
            float rw = (rs_size.cx + (p.x - rs_start.x)) / (float)rs_size.cx;
            float rh = (rs_size.cy + (p.y - rs_start.y)) / (float)rs_size.cy;
            int v = (int)(rs_scale * (rw + rh) * 0.5f + 0.5f);
            v = v < 50 ? 50 : v > 250 ? 250 : v;
            if (v != ui.app.list_scale) { ui.app.list_scale = v; list_state[0] = 0; list_update(); }
        }
        return 0;
    case WM_CAPTURECHANGED:
    case WM_LBUTTONUP:
        if (resizing) {
            resizing = 0;
            if (GetCapture() == h) ReleaseCapture();
            changed();                    /* save the new size */
            return 0;
        }
        if (m == WM_LBUTTONUP && overlay_moving) overlay_set_moving(0);
        return 0;
    case WM_EXITSIZEMOVE:
        if (overlay_moving && IsWindowVisible(h)) {
            RECT r; GetWindowRect(h, &r);
            if (!ui.app.list_placed || r.left != ui.app.list_x || r.top != ui.app.list_y) {
                ui.app.list_placed = 1; ui.app.list_x = r.left; ui.app.list_y = r.top;
                changed();
            }
        }
        break;
    }
    return DefWindowProcW(h, m, w, l);
}

static ULONG_PTR gdiplus_token;
static void list_create(HINSTANCE inst) {
    Gdiplus::GdiplusStartupInput in;
    Gdiplus::GdiplusStartup(&gdiplus_token, &in, NULL);
    list_family = new Gdiplus::FontFamily(L"Segoe UI");
    if (!list_family->IsAvailable()) {
        extern const unsigned char font_start[] asm("font_start"), font_end[] asm("font_end");
        delete list_family;
        embedded_fonts = new Gdiplus::PrivateFontCollection();
        embedded_fonts->AddMemoryFont(font_start, (int)(font_end - font_start));
        list_family = new Gdiplus::FontFamily(L"Roboto", embedded_fonts);
        if (!list_family->IsAvailable()) { delete list_family; list_family = Gdiplus::FontFamily::GenericSansSerif()->Clone(); }
    }
    WNDCLASSW wc; ZeroMemory(&wc, sizeof wc);
    wc.lpfnWndProc = list_proc; wc.hInstance = inst; wc.lpszClassName = L"ChainClickerList";
    wc.hCursor = LoadCursor(NULL, IDC_SIZEALL);
    RegisterClassW(&wc);
    list_win = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                               wc.lpszClassName, L"ChainClicker list", WS_POPUP, 0, 0, 10, 10, NULL, NULL, inst, NULL);
}
static void list_destroy(void) {
    DestroyWindow(list_win);
    delete list_family;
    delete embedded_fonts;
    Gdiplus::GdiplusShutdown(gdiplus_token);
}
