/* ---------- main window ---------- */
/* The interface edits its own copy of the settings and hands it to the engine,
   so drawing a frame never holds the engine lock. */
static Config ui;
static int view = 0, cur = 0;            /* profile and chain being edited */
static int cap_chain = -1, cap_step = -1, cap_profile = -1;    /* for term keys and picks: step * 4 + which term */
static int dirty = 0, can_save = 1, save_failed = 0, imported_notice = 0, overlay_moving = 0;
static long long dirty_at = 0;
static wchar_t cfg_path[MAX_PATH + 16], old_path[MAX_PATH + 16];
static float S = 1.0f;                   /* DPI scale */
static ImFont *f_title;

static const char *ACTIONS[] = { "Tap", "Hold down", "Release", "Wait", "Move cursor", "Wait for pixel", "If", "Else", "While", "Repeat", "End" };
static const char *MODES[] = { "Loop while held", "Toggle on / off", "Play N times" };

static const ImVec4 ACCENT(0.93f, 0.62f, 0.20f, 1), GREEN(0.35f, 0.82f, 0.52f, 1),
                    RED(0.90f, 0.36f, 0.36f, 1), MUTED(0.56f, 0.59f, 0.66f, 1);

static void overlay_set_moving(int on);

/* ---------- key names ---------- */
static void key_name(int code, char *out, int cap) {
    const char *s = NULL;
    switch (code) {
        case VK_LBUTTON: s = "Left click"; break;
        case VK_RBUTTON: s = "Right click"; break;
        case VK_MBUTTON: s = "Middle click"; break;
        case VK_XBUTTON1: s = "Mouse 4"; break;
        case VK_XBUTTON2: s = "Mouse 5"; break;
        case CODE_WHEEL_UP: s = "Wheel up"; break;
        case CODE_WHEEL_DOWN: s = "Wheel down"; break;
        case VK_SHIFT: s = "Shift"; break;
        case VK_CONTROL: s = "Ctrl"; break;
        case VK_MENU: s = "Alt"; break;
        case VK_RETURN: s = "Enter"; break;
    }
    if (s) { snprintf(out, cap, "%s", s); return; }
    UINT sc = MapVirtualKeyW(code, 4);
    LONG lp = (sc & 0xFF) << 16;
    if ((sc & 0xFF00) == 0xE000 || (code >= VK_PRIOR && code <= VK_DOWN) || code == VK_INSERT || code == VK_DELETE) lp |= 1 << 24;
    wchar_t w[64] = L"";
    if (!(sc & 0xFF) || !GetKeyNameTextW(lp, w, 64) || !WideCharToMultiByte(CP_UTF8, 0, w, -1, out, cap, NULL, NULL))
        snprintf(out, cap, "Key 0x%02X", code);
}
static void combo_name(const Combo *c, const char *empty, char *out, int cap) {
    if (c->n <= 0) { snprintf(out, cap, "%s", empty); return; }
    int len = 0;
    out[0] = 0;
    for (int i = 0; i < c->n && len < cap - 1; i++) {
        char k[64];
        key_name(c->key[i], k, sizeof k);
        len += snprintf(out + len, cap - len, "%s%s", i ? " + " : "", k);
    }
}

/* ---------- settings file ---------- */
static void save(void) {
    dirty = 0;
    if (!can_save) return;
    size_t n = config_write(&ui, NULL, 0);
    char *text = (char *)malloc(n + 1);
    if (!text) return;
    config_write(&ui, text, n + 1);
    /* Write a temporary file first so a crash cannot truncate the settings. */
    wchar_t tmp[MAX_PATH + 24]; _snwprintf(tmp, MAX_PATH + 23, L"%ls.tmp", cfg_path); tmp[MAX_PATH + 23] = 0;
    FILE *f = _wfopen(tmp, L"wb");
    int ok = f && fwrite(text, 1, n, f) == n;
    if (f) ok = fclose(f) == 0 && ok;
    ok = ok && MoveFileExW(tmp, cfg_path, MOVEFILE_REPLACE_EXISTING);
    save_failed = !ok;
    free(text);
}
/* 1 loaded, 0 no such file, -1 unreadable contents (a copy is kept). */
static int load_file(const wchar_t *path, int *imported) {
    FILE *f = _wfopen(path, L"rb");
    if (!f) {
        if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) return 0;
        can_save = 0;           /* it exists but is locked: do not overwrite it */
        return -1;
    }
    fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
    char *text = size >= 0 && size < 64 * 1024 * 1024 ? (char *)malloc((size_t)size + 1) : NULL;
    int ok = 0;
    if (text) {
        text[fread(text, 1, (size_t)size, f)] = 0;
        ok = config_read(&ui, text, imported);
        free(text);
    }
    fclose(f);
    if (ok) return 1;
    wchar_t bak[MAX_PATH + 24]; _snwprintf(bak, MAX_PATH + 23, L"%ls.bad", path); bak[MAX_PATH + 23] = 0;
    /* Never overwrite a good file we failed to protect. */
    if (!CopyFileW(path, bak, FALSE)) can_save = 0;
    return -1;
}
static void load(void) {
    int imported = 0;
    int r = load_file(cfg_path, &imported);
    /* First run of this version: bring over macros.txt from v0.1 / v0.2, leaving it untouched. */
    if (r == 0) r = load_file(old_path, &imported);
    if (r != 1) config_default(&ui);
    imported_notice = imported;
    dirty = 1; dirty_at = now_ms();
}

/* ---------- handing edits to the engine ---------- */
static void publish(void) {
    EnterCriticalSection(&lock);
    engine_apply(&E, &ui, now_ms());
    LeaveCriticalSection(&lock);
    PostMessageW(win, WM_WAKE, 0, 0);
}
static void changed(void) { publish(); dirty = 1; dirty_at = now_ms(); }
static void set_master(int on) {
    EnterCriticalSection(&lock); engine_set_enabled(&E, on, now_ms()); LeaveCriticalSection(&lock);
    PostMessageW(win, WM_WAKE, 0, 0);
}

/* ---------- key capture ---------- */
static void cancel_capture(void) {
    InterlockedExchange(&capturing, CAP_NONE);
    cap_chain = cap_step = cap_profile = -1;
}
static void start_capture(int what, int chain, int step) {
    cap_chain = chain; cap_step = step; cap_profile = view;
    EnterCriticalSection(&lock);
    memset(&cap_combo, 0, sizeof cap_combo);
    InterlockedExchange(&capturing, what);
    LeaveCriticalSection(&lock);
}
static bool is_click(const Combo *c) { return c->n == 1 && (c->key[0] == VK_LBUTTON || c->key[0] == VK_RBUTTON); }
static void finish_capture(int what) {
    EnterCriticalSection(&lock); Combo k = cap_combo; LeaveCriticalSection(&lock);
    if (what == CAP_PICK) {                  /* a spot on the screen, not a key */
        if (cap_profile >= 0 && cap_profile < ui.nprofiles && cap_chain >= 0 && cap_chain < ui.profiles[cap_profile].nchains) {
            Chain *c = &ui.profiles[cap_profile].chains[cap_chain];
            int st = cap_step >> 2, tm = cap_step & 3;
            if (st >= 0 && st < c->nsteps) {
                Step *s = &c->steps[st];
                if (s->action == ACT_MOVE) { s->x = pick_x; s->y = pick_y; changed(); }
                else if (tm < 2) { s->term[tm].x = pick_x; s->term[tm].y = pick_y; s->term[tm].color = pick_color; changed(); }
            }
        }
        cap_chain = cap_step = cap_profile = -1;
        return;
    }
    if (what == CAP_MASTER && k.n && !is_click(&k)) { ui.app.master = k; changed(); }
    else if (what == CAP_PANEL && k.n && !is_click(&k)) { ui.app.panel = k; changed(); }
    else if (k.n && cap_profile >= 0 && cap_profile < ui.nprofiles) {
        Profile *p = &ui.profiles[cap_profile];
        if (what == CAP_CHAT && !is_click(&k)) { p->chat = k; changed(); }
        else if (cap_chain >= 0 && cap_chain < p->nchains) {
            Chain *c = &p->chains[cap_chain];
            if (what == CAP_TRIGGER) { c->trigger = k; changed(); }
            else if (what == CAP_STOP) { c->stop = k; changed(); }
            else if (what == CAP_KEY && cap_step >= 0 && cap_step < c->nsteps) { c->steps[cap_step].key = k.key[0]; changed(); }
            else if (what == CAP_TKEY && (cap_step >> 2) >= 0 && (cap_step >> 2) < c->nsteps && (cap_step & 3) < 2) {
                c->steps[cap_step >> 2].term[cap_step & 3].key = k.key[0]; changed();
            }
        }
    }
    cap_chain = cap_step = cap_profile = -1;
}
/* A button that shows a binding and waits for a new one when clicked. */
static void key_button(int what, int chain, int step, const Combo *shown, const char *empty, float width) {
    char name[256], label[300];
    bool waiting = capturing == what && cap_chain == chain && cap_step == step;
    if (waiting) {
        EnterCriticalSection(&lock); Combo k = cap_combo; LeaveCriticalSection(&lock);
        combo_name(&k, what == CAP_KEY || what == CAP_TKEY ? "Press a key..." : "Press keys...", name, sizeof name);
    } else combo_name(shown, empty, name, sizeof name);
    snprintf(label, sizeof label, "%s###key%d", name, what);
    if (waiting) ImGui::PushStyleColor(ImGuiCol_Text, ACCENT);
    float need = ImGui::CalcTextSize(name).x + ImGui::GetStyle().FramePadding.x * 2;
    if (ImGui::Button(label, ImVec2(width > 0 && need > width ? need : width, 0))) start_capture(what, chain, step);
    if (!waiting && ImGui::IsItemHovered()) ImGui::SetTooltip(what == CAP_KEY || what == CAP_TKEY ? "Click, then press a key or button" : "%s\nClick, then hold one or more keys and let go", name);
    if (waiting) ImGui::PopStyleColor();
}

/* ---------- widgets ---------- */
static bool accent_button(const char *label, ImVec2 size = ImVec2(0, 0)) {
    ImGui::PushStyleColor(ImGuiCol_Button, ACCENT);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 0.72f, 0.32f, 1));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.82f, 0.52f, 0.14f, 1));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.10f, 0.08f, 0.04f, 1));
    bool r = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return r;
}
static float toggle_width(void) { return ImGui::GetFrameHeight() * 0.8f * 2.3f; }
/* On/off switch. A group numeral, if any, sits in the track beside the knob. */
static bool toggle(const char *id, int *v, int numeral = 0) {
    float h = ImGui::GetFrameHeight() * 0.8f, w = toggle_width();
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool hit = ImGui::InvisibleButton(id, ImVec2(w, h));
    if (hit) *v = !*v;
    ImDrawList *d = ImGui::GetWindowDrawList();
    ImVec4 bg = *v ? ACCENT : ImVec4(0.26f, 0.28f, 0.34f, 1);
    if (ImGui::IsItemHovered()) { bg.x *= 1.12f; bg.y *= 1.12f; bg.z *= 1.12f; }
    d->AddRectFilled(p, ImVec2(p.x + w, p.y + h), ImGui::GetColorU32(bg), h * 0.5f);
    d->AddCircleFilled(ImVec2(*v ? p.x + w - h * 0.5f : p.x + h * 0.5f, p.y + h * 0.5f), h * 0.36f, IM_COL32(245, 246, 250, 255));
    if (numeral && *v) {
        char r[16]; roman(numeral, r, sizeof r);
        ImFont *font = ImGui::GetFont();
        float room = w - h - 2 * S, size = h * 0.78f;
        ImVec2 t = font->CalcTextSizeA(size, FLT_MAX, 0, r);
        if (t.x > room) { size *= room / t.x; t = font->CalcTextSizeA(size, FLT_MAX, 0, r); }
        ImVec2 at(p.x + (w - h) * 0.5f - t.x * 0.5f + 2 * S, p.y + (h - t.y) * 0.5f);
        d->AddText(font, size, at, IM_COL32(25, 17, 5, 255), r);
        d->AddText(font, size, ImVec2(at.x + 0.6f * S, at.y), IM_COL32(25, 17, 5, 255), r);   /* heavier */
    }
    return hit;
}
static void begin_card(const char *id, ImVec2 size, ImGuiChildFlags extra = 0) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.105f, 0.115f, 0.145f, 1));
    ImGui::BeginChild(id, size, ImGuiChildFlags_AlwaysUseWindowPadding | extra);
}
static void end_card(void) { ImGui::EndChild(); ImGui::PopStyleColor(); }
static void label(const char *text) { ImGui::AlignTextToFramePadding(); ImGui::TextColored(MUTED, "%s", text); ImGui::SameLine(); }

/* Running programs that own a visible window. */
static char procs[64][2][260];
static int nprocs = 0;
static void list_processes(void) {
    nprocs = 0;
    for (HWND h = GetTopWindow(NULL); h && nprocs < 64; h = GetWindow(h, GW_HWNDNEXT)) {
        DWORD pid = 0; char exe[600]; wchar_t title[80];
        if (!IsWindowVisible(h) || !GetWindowTextW(h, title, 80)) continue;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId()) continue;
        exe_of_pid(pid, exe, sizeof exe);
        int dup = !exe[0];
        for (int i = 0; i < nprocs; i++) if (!_stricmp(procs[i][0], exe)) dup = 1;
        if (dup) continue;
        snprintf(procs[nprocs][0], 260, "%.259s", exe);
        if (!WideCharToMultiByte(CP_UTF8, 0, title, -1, procs[nprocs][1], 260, NULL, NULL)) procs[nprocs][1][0] = 0;
        nprocs++;
    }
}

struct Snapshot { int enabled, fg, live, panel, panel_profile, chat[MAX_PROFILES], run[MAX_PROFILES][MAX_CHAINS]; };
static Snapshot snap;
static void take_snapshot(void) {
    EnterCriticalSection(&lock);
    snap.enabled = E.enabled; snap.fg = E.fg; snap.live = E.live; snap.panel = E.panel; snap.panel_profile = E.panel_profile;
    for (int p = 0; p < MAX_PROFILES; p++) {
        snap.chat[p] = E.chat[p].open;
        for (int i = 0; i < MAX_CHAINS; i++) snap.run[p][i] = E.run[p][i].running;
    }
    LeaveCriticalSection(&lock);
}

/* ---------- profiles ---------- */
static void select_profile(int i) { view = i; cur = 0; cancel_capture(); }
static void add_profile(void) {
    if (ui.nprofiles >= MAX_PROFILES) return;
    char name[64]; snprintf(name, sizeof name, "Profile %d", ui.nprofiles + 1);
    profile_init(&ui, &ui.profiles[ui.nprofiles], name);
    select_profile(ui.nprofiles++);
    changed();
}
static void delete_profile(int i) {
    if (ui.nprofiles <= 1 || i < 0 || i >= ui.nprofiles) return;
    unsigned id = ui.profiles[i].id;
    memmove(&ui.profiles[i], &ui.profiles[i + 1], (ui.nprofiles - i - 1) * sizeof(Profile));
    ui.nprofiles--;
    if (ui.app.default_id == id) ui.app.default_id = ui.profiles[0].id;
    select_profile(i < ui.nprofiles ? i : ui.nprofiles - 1);
    changed();
}

static void profile_row(void) {
    Profile *p = &ui.profiles[view];
    label("Profile");
    ImGui::SetNextItemWidth(230 * S);
    char shown[100];
    snprintf(shown, sizeof shown, "%s%s", p->name, p->id == ui.app.default_id ? "  (default)" : "");
    if (ImGui::BeginCombo("##profile", shown, ImGuiComboFlags_HeightLarge)) {
        for (int i = 0; i < ui.nprofiles; i++) {
            ImGui::PushID(i);
            char row[100];
            snprintf(row, sizeof row, "%s%s", ui.profiles[i].name, ui.profiles[i].id == ui.app.default_id ? "  (default)" : "");
            if (ImGui::Selectable(row, i == view)) select_profile(i);
            ImGui::PopID();
        }
        ImGui::Separator();
        if (ImGui::Selectable("+ Add profile")) add_profile();
        ImGui::EndCombo();
    }
    p = &ui.profiles[view];
    static char name[64];
    static unsigned renaming = 0;
    bool open_rename = false, open_delete = false;
    ImGui::SameLine(); if (ImGui::Button("+ Add")) { add_profile(); open_rename = true; p = &ui.profiles[view]; }
    ImGui::SameLine(); if (ImGui::Button("Rename")) open_rename = true;
    ImGui::SameLine(); ImGui::BeginDisabled(ui.nprofiles <= 1); if (ImGui::Button("Delete##profile")) open_delete = true; ImGui::EndDisabled();
    if (open_rename) { snprintf(name, sizeof name, "%s", p->name); renaming = p->id; ImGui::OpenPopup("Name this profile"); }
    if (open_delete) { renaming = p->id; ImGui::OpenPopup("Delete profile?"); }
    if (ImGui::BeginPopupModal("Name this profile", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(260 * S);
        bool ok = ImGui::InputText("##pname", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        ok |= accent_button("Save", ImVec2(125 * S, 0));
        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(125 * S, 0)) || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        else if (ok && name[0]) {
            int i = config_index(&ui, renaming);
            if (i >= 0) { snprintf(ui.profiles[i].name, sizeof ui.profiles[i].name, "%s", name); changed(); }
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopupModal("Delete profile?", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        int i = config_index(&ui, renaming);
        if (i >= 0) ImGui::Text("Delete \"%s\" and its %d chain(s)?", ui.profiles[i].name, ui.profiles[i].nchains);
        if (accent_button("Delete", ImVec2(110 * S, 0))) { delete_profile(i); ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Keep", ImVec2(110 * S, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    p = &ui.profiles[view];
    ImGui::SameLine(0, 22 * S);
    bool def = p->id == ui.app.default_id;
    ImGui::BeginDisabled(def);
    if (ImGui::Checkbox("Default profile", &def)) { ui.app.default_id = p->id; changed(); }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("The default profile is used by every program that has no profile of its own,\nincluding your browser and desktop.");
}

static void target_row(void) {
    Profile *p = &ui.profiles[view];
    label("Target exe");
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 190 * S);
    if (ImGui::InputTextWithHint("##target", p->id == ui.app.default_id ? "optional for the default profile" : "game.exe;other.exe", p->target, sizeof p->target)) changed();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##procs", "Pick running app", ImGuiComboFlags_HeightLarge)) {
        if (ImGui::IsWindowAppearing()) list_processes();
        for (int i = 0; i < nprocs; i++) {
            char row[600]; snprintf(row, sizeof row, "%s   -   %s##p%d", procs[i][0], procs[i][1], i);
            if (ImGui::Selectable(row)) { snprintf(p->target, sizeof p->target, "%s", procs[i][0]); changed(); }
        }
        ImGui::EndCombo();
    }
    /* Warn when an earlier profile claims the same program. */
    char list[260]; snprintf(list, sizeof list, "%s", p->target);
    for (char *t = strtok(list, ";"); t; t = strtok(NULL, ";")) {
        while (*t == ' ') t++;
        char *end = t + strlen(t); while (end > t && end[-1] == ' ') *--end = 0;
        for (int i = 0; i < view; i++)
            if (target_matches(ui.profiles[i].target, t)) {
                ImGui::TextColored(RED, "%s is also in profile \"%s\", which is used instead.", t, ui.profiles[i].name);
                return;
            }
    }
    if (!p->target[0] && p->id != ui.app.default_id) ImGui::TextColored(ACCENT, "Add a target exe, or this profile is never used.");
}

static void draw_top(void) {
    begin_card("top", ImVec2(0, 0), ImGuiChildFlags_AutoResizeY);
    ImGui::PushFont(f_title); ImGui::TextColored(ACCENT, "ChainClicker"); ImGui::PopFont();
    ImGui::SameLine(); ImGui::TextColored(MUTED, APP_VERSION);

    char status[160]; ImVec4 col = MUTED;
    int fg = snap.fg;
    const char *name = fg >= 0 && fg < ui.nprofiles ? ui.profiles[fg].name : "";
    int run = fg >= 0 ? 0 : -1;
    for (int i = 0; fg >= 0 && i < MAX_CHAINS; i++) run += snap.run[fg][i];
    if (!hooks_ok) { snprintf(status, sizeof status, "ERROR: input hooks failed"); col = RED; }
    else if (!snap.enabled) { snprintf(status, sizeof status, "OFF"); col = RED; }
    else if (overlay_moving) { snprintf(status, sizeof status, "PAUSED while the overlay is unlocked"); col = ACCENT; }
    else if (fg < 0) snprintf(status, sizeof status, "WAITING - switch to your game");
    else if (snap.chat[fg]) { snprintf(status, sizeof status, "CHAT PAUSE - %.60s", name); col = ACCENT; }
    else { snprintf(status, sizeof status, run ? "RUNNING (%d) - %.60s" : "READY - %.0d%.60s", run, name); col = GREEN; }
    ImGui::SameLine(0, 18 * S);
    ImGui::TextColored(col, "\xE2\x80\xA2 %s", status);

    float right = ImGui::GetContentRegionMax().x - 300 * S;
    ImGui::SameLine(right > ImGui::GetCursorPosX() ? right : 0);
    label("Macros");
    int en = snap.enabled;
    if (toggle("##master", &en)) set_master(en);
    ImGui::SameLine(0, 18 * S); label("Hotkey");
    key_button(CAP_MASTER, -1, -1, &ui.app.master, "None", 100 * S);

    ImGui::Spacing();
    profile_row();
    target_row();

    Profile *p = &ui.profiles[view];
    bool chat = p->chat_on != 0;
    if (ImGui::Checkbox("Pause while typing in chat", &chat)) { p->chat_on = chat; changed(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The chat key pauses this profile's macros.\nEnter or Esc resumes them.");
    ImGui::SameLine(0, 18 * S);
    ImGui::BeginDisabled(!p->chat_on);
    label("Chat key");
    key_button(CAP_CHAT, -1, -1, &p->chat, "None", 100 * S);
    ImGui::EndDisabled();

    ImGui::Separator();
    bool show = ui.app.show_list != 0;
    if (ImGui::Checkbox("On-screen list", &show)) { ui.app.show_list = show; changed(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click-through list of this profile's chains, shown over the game.\nThese overlay settings apply to all profiles.");
    ImGui::SameLine();
    if (overlay_moving ? accent_button("Lock") : ImGui::Button("Move")) overlay_set_moving(!overlay_moving);
    ImGui::SameLine();
    if (ImGui::Button("Reset")) { ui.app.list_placed = 0; ui.app.list_scale = 100; changed(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Put the list back on the left side at its normal size");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(120 * S);
    if (ImGui::SliderInt("##idle", &ui.app.list_idle, 15, 90, "Idle %d%%", ImGuiSliderFlags_AlwaysClamp)) changed();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("How visible chains are while they are not running");
    ImGui::SameLine(0, 22 * S); label("Panel key");
    key_button(CAP_PANEL, -1, -1, &ui.app.panel, "None", 90 * S);
    ImGui::SameLine(); label("Opens");
    if (ImGui::Button(ui.app.panel_toggle ? "On press" : "While held", ImVec2(110 * S, 0))) { ui.app.panel_toggle = !ui.app.panel_toggle; changed(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to switch between holding the key and pressing it to open/close");
    if (imported_notice) ImGui::TextColored(GREEN, "Your chains from the previous version were imported. macros.txt was left unchanged.");
    end_card();
}

/* ---------- chain list ---------- */
static void new_chain(Profile *p, int copy_of) {
    if (p->nchains >= MAX_CHAINS) return;
    Chain *n = &p->chains[p->nchains];
    char name[64];
    if (copy_of >= 0) {
        snprintf(name, sizeof name, "Duplicate");
        for (int k = 2; k <= MAX_CHAINS + 1; k++) {
            int used = 0;
            for (int i = 0; i < p->nchains; i++) used |= !strcmp(p->chains[i].name, name);
            if (!used) break;
            snprintf(name, sizeof name, "Duplicate %d", k);
        }
        *n = p->chains[copy_of];
        n->id = config_new_id(&ui);
        memcpy(n->name, name, sizeof name);
        memset(&n->trigger, 0, sizeof n->trigger);   /* choose its own key */
    } else {
        snprintf(name, sizeof name, "Chain %d", p->nchains + 1);
        chain_init(&ui, n, name);
        Step s = { ACT_TAP, VK_LBUTTON, 50, 100, 0 };
        n->steps[n->nsteps++] = s;
    }
    cur = p->nchains++;
    cancel_capture();
    changed();
}
static const char *mode_word(int mode) { return mode == MODE_HOLD ? "hold" : mode == MODE_TOGGLE ? "toggle" : "N times"; }

static void draw_sidebar(void) {
    Profile *p = &ui.profiles[view];
    static int numeral[MAX_CHAINS];
    chain_numerals(p, numeral);
    begin_card("side", ImVec2(280 * S, 0));
    ImGui::TextColored(MUTED, "CHAINS  %d / %d", p->nchains, MAX_CHAINS);
    ImGui::BeginChild("list", ImVec2(0, -ImGui::GetFrameHeightWithSpacing()));
    int drag_from = -1, drag_to = -1;
    const ImGuiPayload *dragging = ImGui::GetDragDropPayload();
    if (dragging && dragging->IsDataType("CHAIN")) {        /* scroll when dragging near an edge */
        ImRect r = ImGui::GetCurrentWindow()->InnerRect;
        float y = ImGui::GetIO().MousePos.y, speed = 400 * S * ImGui::GetIO().DeltaTime;
        if (y < r.Min.y + 40 * S) ImGui::SetScrollY(ImGui::GetScrollY() - speed);
        if (y > r.Max.y - 40 * S) ImGui::SetScrollY(ImGui::GetScrollY() + speed);
    }
    for (int i = 0; i < p->nchains; i++) {
        Chain *c = &p->chains[i];
        ImGui::PushID((int)c->id);
        float h = ImGui::GetTextLineHeight() * 2 + 18 * S, w = ImGui::GetContentRegionAvail().x;
        float tw = toggle_width();
        ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::SetNextItemAllowOverlap();      /* the on/off switch sits on top of the card */
        if (ImGui::InvisibleButton("chain", ImVec2(w, h))) { cur = i; cancel_capture(); }
        bool hov = ImGui::IsItemHovered();
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoHoldToOpenOthers)) {
            ImGui::SetDragDropPayload("CHAIN", &i, sizeof i);
            ImGui::Text("Move \"%s\"", c->name);
            ImGui::EndDragDropSource();
        }
        ImRect slot(at.x, at.y - 4 * S, at.x + w, at.y + h + 4 * S);
        if (ImGui::BeginDragDropTargetCustom(slot, ImGui::GetID("drop"))) {
            const ImGuiPayload *pl = ImGui::AcceptDragDropPayload("CHAIN", ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
            if (pl) {
                bool below = ImGui::GetIO().MousePos.y > at.y + h * 0.5f;
                float y = below ? at.y + h + 4 * S : at.y - 4 * S;
                ImGui::GetForegroundDrawList()->AddLine(ImVec2(slot.Min.x, y), ImVec2(slot.Max.x, y), ImGui::GetColorU32(ACCENT), 3 * S);
                if (pl->IsDelivery()) { drag_from = *(const int *)pl->Data; drag_to = i + (below ? 1 : 0); }
            }
            ImGui::EndDragDropTarget();
        }
        ImDrawList *d = ImGui::GetWindowDrawList();
        ImU32 bg = i == cur ? IM_COL32(52, 56, 72, 255) : hov ? IM_COL32(40, 44, 56, 255) : IM_COL32(33, 36, 46, 255);
        d->AddRectFilled(at, ImVec2(at.x + w, at.y + h), bg, 8 * S);
        if (i == cur) d->AddRectFilled(at, ImVec2(at.x + 4 * S, at.y + h), ImGui::GetColorU32(ACCENT), 8 * S, ImDrawFlags_RoundCornersLeft);
        if (snap.run[view][i]) d->AddCircleFilled(ImVec2(at.x + w - tw - 22 * S, at.y + h * 0.5f), 5 * S, ImGui::GetColorU32(GREEN));
        char key[256], sub[300];
        combo_name(&c->trigger, "no trigger", key, sizeof key);
        snprintf(sub, sizeof sub, "%s  |  %s", key, mode_word(c->mode));
        d->PushClipRect(at, ImVec2(at.x + w - tw - 32 * S, at.y + h), true);
        d->AddText(ImVec2(at.x + 14 * S, at.y + 7 * S), c->enabled ? IM_COL32(236, 238, 244, 255) : IM_COL32(125, 130, 145, 255), c->name);
        d->AddText(ImVec2(at.x + 14 * S, at.y + 11 * S + ImGui::GetTextLineHeight()), ImGui::GetColorU32(c->enabled ? ACCENT : MUTED), sub);
        d->PopClipRect();
        ImVec2 next = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(at.x + w - tw - 10 * S, at.y + (h - ImGui::GetFrameHeight() * 0.8f) * 0.5f));
        if (toggle("##on", &c->enabled, numeral[i])) changed();
        if (ImGui::IsItemHovered()) {
            if (numeral[i]) { char r[16]; roman(numeral[i], r, sizeof r); ImGui::SetTooltip("Group %s: these chains share a trigger and run together", r); }
            else ImGui::SetTooltip(c->enabled ? "Turn this chain off" : "Turn this chain on");
        }
        ImGui::SetCursorScreenPos(ImVec2(next.x, next.y - ImGui::GetStyle().ItemSpacing.y));
        ImGui::Dummy(ImVec2(0, 0));
        ImGui::PopID();
    }
    ImGui::EndChild();
    if (drag_from >= 0 && drag_from < p->nchains && drag_to != drag_from && drag_to != drag_from + 1) {
        unsigned keep = p->chains[cur < p->nchains ? cur : 0].id;
        static Chain moved;                                    /* too big for the stack */
        moved = p->chains[drag_from];
        int to = drag_to > drag_from ? drag_to - 1 : drag_to;
        if (to < drag_from) memmove(&p->chains[to + 1], &p->chains[to], (drag_from - to) * sizeof(Chain));
        else memmove(&p->chains[drag_from], &p->chains[drag_from + 1], (to - drag_from) * sizeof(Chain));
        p->chains[to] = moved;
        for (int i = 0; i < p->nchains; i++) if (p->chains[i].id == keep) cur = i;   /* stay on the same chain */
        cancel_capture(); changed();
    }
    ImGui::BeginDisabled(p->nchains >= MAX_CHAINS);
    if (accent_button("+ New chain", ImVec2(-1, 0))) new_chain(p, -1);
    ImGui::EndDisabled();
    end_card();
}

/* ---------- chain editor ---------- */
/* A time box with its own ms / s switch. Switching keeps the same duration. */
static void time_field(const char *id, int *ms, int *units, int bit) {
    ImGui::PushID(id);
    bool sec = (*units & bit) != 0;
    float unit_w = 36 * S, gap = 4 * S;
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - unit_w - gap);
    if (sec) {
        double v = *ms / 1000.0;
        if (ImGui::InputDouble("##s", &v, 0, 0, "%g", ImGuiInputTextFlags_AutoSelectAll)) {
            if (!(v >= 0)) v = 0;
            if (v > MAX_MS / 1000.0) v = MAX_MS / 1000.0;
            *ms = (int)(v * 1000.0 + 0.5);
            changed();
        }
    } else if (ImGui::InputInt("##ms", ms, 0, 0, ImGuiInputTextFlags_AutoSelectAll)) {
        *ms = *ms < 0 ? 0 : *ms > MAX_MS ? MAX_MS : *ms;
        changed();
    }
    ImGui::SameLine(0, gap);
    if (ImGui::Button(sec ? "s###unit" : "ms###unit", ImVec2(unit_w, 0))) { *units ^= bit; changed(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Click to switch between milliseconds and seconds");
    ImGui::PopID();
}

/* ---------- step editor: move, pixel and condition steps ---------- */
static const char *TERMS[] = { "(none)", "Pixel colour", "Key or button held", "Another chain running", "Passes finished" };
static int test_state = 0, test_fx, test_fy;      /* result of the last "Test" button */
static unsigned test_for = 0;

static void colour_text(int rgb, char *out, int cap) { snprintf(out, cap, "#%06X", rgb & 0xFFFFFF); }

static void term_summary(const Profile *p, const Term *t, char *out, int cap) {
    char a[200] = "";
    switch (t->type) {
    case T_PIXEL: { char c[16]; colour_text(t->color, c, sizeof c); snprintf(a, sizeof a, "pixel %s at %d,%d", c, t->x, t->y); break; }
    case T_KEY: { char k[64]; key_name(t->key, k, sizeof k); snprintf(a, sizeof a, "%s held", t->key ? k : "(no key)"); break; }
    case T_CHAIN: {
        const char *nm = "(missing chain)";
        for (int i = 0; i < p->nchains; i++) if (p->chains[i].id == (unsigned)t->key) nm = p->chains[i].name;
        snprintf(a, sizeof a, "chain \"%.40s\" running", nm); break;
    }
    case T_PASS: snprintf(a, sizeof a, "passes finished >= %d", t->key); break;
    default: break;
    }
    snprintf(out, cap, "%s%s", t->neg ? "not " : "", a);
}
static void step_summary(const Profile *p, const Step *s, char *out, int cap) {
    switch (s->action) {
    case ACT_MOVE:
        if (s->flag) snprintf(out, cap, "Move to the last pixel found");
        else snprintf(out, cap, "Move to %d, %d", s->x, s->y);
        break;
    case ACT_PIXEL: {
        char c[16]; colour_text(s->term[0].color, c, sizeof c);
        snprintf(out, cap, "%s %s at %d,%d%s", s->term[0].neg ? "Wait until gone:" : "Wait for", c, s->term[0].x, s->term[0].y,
                 s->term[0].radius ? " (area)" : "");
        break;
    }
    case ACT_IF: case ACT_WHILE: {
        char a[200] = "", b[200] = "";
        term_summary(p, &s->term[0], a, sizeof a);
        if (s->term[1].type != T_NONE) term_summary(p, &s->term[1], b, sizeof b);
        if (s->term[0].type == T_NONE) snprintf(a, sizeof a, "(no condition)");
        snprintf(out, cap, "%s %s%s%s", s->action == ACT_IF ? "If" : "While", a, b[0] ? (s->op == OP_OR ? "  OR  " : "  AND  ") : "", b);
        break;
    }
    default: out[0] = 0;
    }
}

static void pixel_fields(Chain *c, int st, int which, Term *t) {
    ImGui::PushID(which);
    int x = t->x, y = t->y;
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(MUTED, "Position"); ImGui::SameLine(108 * S);
    ImGui::SetNextItemWidth(80 * S);
    if (ImGui::InputInt("##x", &x, 0, 0, ImGuiInputTextFlags_AutoSelectAll)) { t->x = x < -100000 ? -100000 : x > 100000 ? 100000 : x; changed(); }
    ImGui::SameLine(0, 4 * S); ImGui::SetNextItemWidth(80 * S);
    if (ImGui::InputInt("##y", &y, 0, 0, ImGuiInputTextFlags_AutoSelectAll)) { t->y = y < -100000 ? -100000 : y > 100000 ? 100000 : y; changed(); }
    ImGui::SameLine();
    bool waiting = capturing == CAP_PICK && cap_chain == cur && cap_step == st * 4 + which;
    if (waiting ? accent_button("Click on the screen...") : ImGui::Button("Pick on screen")) {
        if (waiting) cancel_capture(); else start_capture(CAP_PICK, cur, st * 4 + which);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Then click the spot you want. The click is not passed on.\nCoordinates are measured from the top-left of your main screen.");
    float rgb[3] = { ((t->color >> 16) & 255) / 255.0f, ((t->color >> 8) & 255) / 255.0f, (t->color & 255) / 255.0f };
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(MUTED, "Colour"); ImGui::SameLine(108 * S);
    ImGui::SetNextItemWidth(170 * S);
    if (ImGui::ColorEdit3("##col", rgb, ImGuiColorEditFlags_DisplayHex | ImGuiColorEditFlags_NoAlpha)) {
        t->color = ((int)(rgb[0] * 255 + 0.5f) << 16) | ((int)(rgb[1] * 255 + 0.5f) << 8) | (int)(rgb[2] * 255 + 0.5f);
        changed();
    }
    int tol = t->tol, rad = t->radius;
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(MUTED, "Tolerance"); ImGui::SameLine(108 * S);
    ImGui::SetNextItemWidth(220 * S);
    if (ImGui::SliderInt("##tol", &tol, 0, 100, "%d  per colour channel", ImGuiSliderFlags_AlwaysClamp)) { t->tol = (unsigned char)tol; changed(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("0 = exact match. Raise it a little if the colour flickers\n(glow, anti-aliasing, video compression).");
    ImGui::AlignTextToFramePadding(); ImGui::TextColored(MUTED, "Search area"); ImGui::SameLine(108 * S);
    ImGui::SetNextItemWidth(220 * S);
    char fmt[48];
    if (rad == 0) snprintf(fmt, sizeof fmt, "this point only");
    else snprintf(fmt, sizeof fmt, "+/- %%d px  (%d x %d)", 2 * rad + 1, 2 * rad + 1);
    if (ImGui::SliderInt("##rad", &rad, 0, MAX_RADIUS, fmt, ImGuiSliderFlags_AlwaysClamp)) { t->radius = (unsigned char)rad; changed(); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A single point is the cheapest. A small area also catches a\nmarker that moves a little. The whole screen is never searched.");
    unsigned key = c->id * 4096u + (unsigned)(st * 4 + which);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 108 * S);
    if (ImGui::Button("Test")) {
        int fx = 0, fy = 0;
        test_state = sample_pixel(&ui_smp, t, &fx, &fy) ? 1 : 2; test_fx = fx; test_fy = fy; test_for = key;
    }
    if (test_for == key && test_state) {
        ImGui::SameLine();
        if (test_state == 1) ImGui::TextColored(GREEN, "Found at %d, %d", test_fx, test_fy);
        else ImGui::TextColored(RED, "Not found right now");
    }
    ImGui::PopID();
}

static void term_editor(Chain *c, const Profile *p, int st, int which, Term *t, bool optional) {
    ImGui::PushID(which);
    ImGui::SetNextItemWidth(210 * S);
    if (ImGui::BeginCombo("##type", TERMS[t->type])) {
        for (int k = optional ? 0 : 1; k < T_TOTAL; k++)
            if (ImGui::Selectable(TERMS[k], k == t->type) && k != t->type) {
                memset(t, 0, sizeof *t);
                t->type = (unsigned char)k;
                if (k == T_PIXEL) t->tol = 10;
                changed();
            }
        ImGui::EndCombo();
    }
    if (t->type != T_NONE) {
        bool neg = t->neg != 0;
        ImGui::SameLine();
        if (ImGui::Checkbox("NOT", &neg)) { t->neg = neg; changed(); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Turn the test around: true when it is NOT the case");
    }
    if (t->type == T_PIXEL) pixel_fields(c, st, which, t);
    else if (t->type == T_KEY) {
        Combo one = { t->key ? 1 : 0, { t->key } };
        key_button(CAP_TKEY, cur, st * 4 + which, &one, "Set key", 160 * S);
        ImGui::SameLine(); ImGui::TextColored(MUTED, "Counts only keys you really hold.");
    } else if (t->type == T_CHAIN) {
        const char *nm = "(choose a chain)";
        for (int i = 0; i < p->nchains; i++) if (p->chains[i].id == (unsigned)t->key) nm = p->chains[i].name;
        ImGui::SetNextItemWidth(260 * S);
        if (ImGui::BeginCombo("##chain", nm)) {
            for (int i = 0; i < p->nchains; i++) {
                ImGui::PushID(i);
                if (ImGui::Selectable(p->chains[i].name, p->chains[i].id == (unsigned)t->key)) { t->key = (int)p->chains[i].id; changed(); }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    } else if (t->type == T_PASS) {
        ImGui::AlignTextToFramePadding(); ImGui::TextColored(MUTED, "at least"); ImGui::SameLine();
        ImGui::SetNextItemWidth(90 * S);
        int n = t->key;
        if (ImGui::InputInt("##n", &n, 0, 0, ImGuiInputTextFlags_AutoSelectAll)) { t->key = n < 0 ? 0 : n > 1000000 ? 1000000 : n; changed(); }
        ImGui::SameLine(); ImGui::TextColored(MUTED, "times through the chain");
    }
    ImGui::PopID();
}

static void step_editor(Chain *c, const Profile *p, int i) {
    Step *s = &c->steps[i];
    ImGui::PushStyleColor(ImGuiCol_Text, ACCENT);
    ImGui::TextUnformatted(ACTIONS[s->action]);
    ImGui::PopStyleColor();
    ImGui::Spacing();
    if (s->action == ACT_MOVE) {
        bool found = s->flag != 0;
        if (ImGui::Checkbox("Move to the last pixel found instead", &found)) { s->flag = found; changed(); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Uses the position where the latest \"Wait for pixel\" or\n\"If / While pixel\" test found its colour in this run.");
        ImGui::BeginDisabled(found);
        int x = s->x, y = s->y;
        ImGui::AlignTextToFramePadding(); ImGui::TextColored(MUTED, "Position"); ImGui::SameLine(108 * S);
        ImGui::SetNextItemWidth(80 * S);
        if (ImGui::InputInt("##mx", &x, 0, 0, ImGuiInputTextFlags_AutoSelectAll)) { s->x = x < -100000 ? -100000 : x > 100000 ? 100000 : x; changed(); }
        ImGui::SameLine(0, 4 * S); ImGui::SetNextItemWidth(80 * S);
        if (ImGui::InputInt("##my", &y, 0, 0, ImGuiInputTextFlags_AutoSelectAll)) { s->y = y < -100000 ? -100000 : y > 100000 ? 100000 : y; changed(); }
        ImGui::SameLine();
        bool waiting = capturing == CAP_PICK && cap_chain == cur && cap_step == i * 4;
        if (waiting ? accent_button("Click on the screen...") : ImGui::Button("Pick on screen")) {
            if (waiting) cancel_capture(); else start_capture(CAP_PICK, cur, i * 4);
        }
        ImGui::EndDisabled();
        ImGui::Spacing();
        ImGui::TextColored(MUTED, "Moves the cursor like a mouse would. Games that read raw mouse\nmovement for the camera ignore this; menus and UI work.");
    } else if (s->action == ACT_PIXEL) {
        pixel_fields(c, i, 0, &s->term[0]);
        bool neg = s->term[0].neg != 0;
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 108 * S);
        if (ImGui::Checkbox("Wait until it is gone instead", &neg)) { s->term[0].neg = neg; changed(); }
        ImGui::Separator();
        ImGui::AlignTextToFramePadding(); ImGui::TextColored(MUTED, "Check every"); ImGui::SameLine(108 * S);
        ImGui::SetNextItemWidth(80 * S);
        int poll = s->hold_ms;
        if (ImGui::InputInt("##poll", &poll, 0, 0, ImGuiInputTextFlags_AutoSelectAll)) { s->hold_ms = poll < 5 ? 5 : poll > 60000 ? 60000 : poll; changed(); }
        ImGui::SameLine(); ImGui::TextColored(MUTED, "ms");
        ImGui::AlignTextToFramePadding(); ImGui::TextColored(MUTED, "If it never comes"); ImGui::SameLine(130 * S);
        ImGui::SetNextItemWidth(220 * S);
        static const char *TO[] = { "Stop the chain", "Skip it and continue", "Wait forever" };
        if (ImGui::Combo("##to", &s->on_timeout, TO, 3)) changed();
        if (s->on_timeout != TO_FOREVER) {
            ImGui::AlignTextToFramePadding(); ImGui::TextColored(MUTED, "after"); ImGui::SameLine(108 * S);
            ImGui::SetNextItemWidth(160 * S);
            time_field("timeout", &s->timeout_ms, &s->units, UNIT_TIMEOUT_S);
        }
    } else if (s->action == ACT_IF || s->action == ACT_WHILE) {
        ImGui::TextColored(MUTED, s->action == ACT_IF ? "Runs the steps below when this is true." : "Repeats the steps below while this is true.");
        term_editor(c, p, i, 0, &s->term[0], false);
        ImGui::Separator();
        ImGui::AlignTextToFramePadding(); ImGui::TextColored(MUTED, "And / or"); ImGui::SameLine();
        ImGui::BeginDisabled(s->term[1].type == T_NONE);
        ImGui::SetNextItemWidth(90 * S);
        static const char *OPS[] = { "AND", "OR" };
        if (ImGui::Combo("##op", &s->op, OPS, 2)) changed();
        ImGui::EndDisabled();
        term_editor(c, p, i, 1, &s->term[1], true);
    }
    ImGui::Spacing();
    if (ImGui::Button("Done", ImVec2(100 * S, 0))) ImGui::CloseCurrentPopup();
}

static const char *ACTIONS_ADD[] = { "Key or click", "Move cursor", "Wait for pixel colour", "If  (with End)", "While loop  (with End)", "Repeat N times  (with End)", "Else  (inside an If)" };
static void add_kind(Chain *c, int at, int kind) {
    Step a[2];
    int n = 1;
    memset(a, 0, sizeof a);
    switch (kind) {
    case 0: a[0].action = ACT_TAP; a[0].key = VK_LBUTTON; a[0].hold_ms = 50; a[0].delay_ms = 100; break;
    case 1: step_init(&a[0], ACT_MOVE); break;
    case 2: step_init(&a[0], ACT_PIXEL); break;
    case 3: case 4: case 5:
        step_init(&a[0], kind == 3 ? ACT_IF : kind == 4 ? ACT_WHILE : ACT_REPEAT);
        step_init(&a[1], ACT_END);
        n = 2;
        break;
    default: step_init(&a[0], ACT_ELSE); break;
    }
    if (c->nsteps + n > MAX_STEPS) return;
    if (at < 0 || at > c->nsteps) at = c->nsteps;
    memmove(&c->steps[at + n], &c->steps[at], (c->nsteps - at) * sizeof(Step));
    memcpy(&c->steps[at], a, n * sizeof(Step));
    c->nsteps += n;
    cancel_capture(); changed();
}
/* Changing the action keeps what still makes sense and resets the rest. */
static void set_action(Step *s, int to) {
    int from = s->action, delay = s->delay_ms, units = s->units & UNIT_DELAY_S;
    int old_timed = from <= ACT_PIXEL, new_timed = to <= ACT_PIXEL;
    if (to >= ACT_MOVE || from >= ACT_MOVE) {
        step_init(s, to);
        if (to <= ACT_UP) { s->key = VK_LBUTTON; s->hold_ms = 50; s->delay_ms = 100; }
        if (old_timed && new_timed) { s->delay_ms = delay; s->units = units; }
    } else s->action = to;
}

/* Steps are reordered by dragging their number. */
static void draw_steps(Chain *c, const Profile *p) {
    int drag_from = -1, drag_to = -1, remove = -1, insert_at = -1, insert_kind = -1;
    ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH;
    if (!ImGui::BeginTable("steps", 7, flags, ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 2 - 8 * S))) return;
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 52 * S);
    ImGui::TableSetupColumn("Action", ImGuiTableColumnFlags_WidthStretch, 1.2f);
    ImGui::TableSetupColumn("Details", ImGuiTableColumnFlags_WidthStretch, 1.5f);
    ImGui::TableSetupColumn("Hold", ImGuiTableColumnFlags_WidthStretch, 0.9f);
    ImGui::TableSetupColumn("Delay after", ImGuiTableColumnFlags_WidthStretch, 0.9f);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 34 * S);
    ImGui::TableSetupColumn(" ", ImGuiTableColumnFlags_WidthFixed, 34 * S);
    ImGui::TableHeadersRow();
    const ImGuiPayload *dragging = ImGui::GetDragDropPayload();
    if (dragging && dragging->IsDataType("STEP")) {      /* scroll when dragging near an edge */
        ImRect r = ImGui::GetCurrentWindow()->InnerRect;
        float y = ImGui::GetIO().MousePos.y, speed = 400 * S * ImGui::GetIO().DeltaTime;
        if (y < r.Min.y + 50 * S) ImGui::SetScrollY(ImGui::GetScrollY() - speed);
        if (y > r.Max.y - 30 * S) ImGui::SetScrollY(ImGui::GetScrollY() + speed);
    }
    for (int i = 0; i < c->nsteps; i++) {
        Step *s = &c->steps[i];
        bool control = s->action >= ACT_IF;
        ImGui::PushID(i);
        ImGui::TableNextRow();
        if (control) ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, IM_COL32(70, 90, 150, 38));
        ImGui::TableNextColumn();
        ImVec2 top = ImGui::GetCursorScreenPos();
        char num[24]; snprintf(num, sizeof num, "     %d", i + 1);
        ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0, 0.5f));
        ImGui::Selectable(num, false, 0, ImVec2(0, ImGui::GetFrameHeight()));
        ImGui::PopStyleVar();
        float bottom = ImGui::GetItemRectMax().y;
        if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        ImDrawList *d = ImGui::GetWindowDrawList();
        for (int k = 0; k < 6; k++)                         /* grip dots */
            d->AddCircleFilled(ImVec2(top.x + (5 + (k % 2) * 6) * S, top.y + ImGui::GetFrameHeight() * 0.5f + (k / 2 - 1) * 6 * S), 1.6f * S, ImGui::GetColorU32(MUTED));
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoHoldToOpenOthers)) {
            ImGui::SetDragDropPayload("STEP", &i, sizeof i);
            ImGui::Text("Move step %d", i + 1);
            ImGui::EndDragDropSource();
        }
        float indent = step_depth(c, i) * 16 * S;
        ImGui::TableNextColumn();
        if (indent > 0) ImGui::Indent(indent);
        ImGui::SetNextItemWidth(-1);
        int act = s->action;
        if (ImGui::BeginCombo("##a", ACTIONS[act])) {
            for (int k = 0; k < ACT_TOTAL; k++) {
                if (k == ACT_MOVE) ImGui::Separator();
                if (ImGui::Selectable(ACTIONS[k], k == act) && k != act) { set_action(s, k); cancel_capture(); changed(); }
            }
            ImGui::EndCombo();
        }
        if (indent > 0) ImGui::Unindent(indent);
        ImGui::TableNextColumn();
        if (s->action <= ACT_UP) {
            Combo one = { s->key ? 1 : 0, { s->key } };
            key_button(CAP_KEY, cur, i, &one, "Set key", -1);
        } else if (s->action == ACT_REPEAT) {
            int n = s->x;
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputInt("##n", &n, 0, 0, ImGuiInputTextFlags_AutoSelectAll)) { s->x = n < 1 ? 1 : n > 65535 ? 65535 : n; changed(); }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Repeat the steps up to the matching End this many times");
        } else if (s->action == ACT_ELSE) ImGui::TextColored(MUTED, "otherwise");
        else if (s->action == ACT_END) ImGui::TextColored(MUTED, "end of block");
        else if (s->action == ACT_WAIT) ImGui::TextColored(MUTED, "-");
        else {
            char sum[400]; step_summary(p, s, sum, sizeof sum);
            ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0, 0.5f));
            if (ImGui::Button(sum, ImVec2(-1, 0))) ImGui::OpenPopup("edit");
            ImGui::PopStyleVar();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s\nClick to edit", sum);
            ImGui::SetNextWindowSize(ImVec2(440 * S, 0));
            if (ImGui::BeginPopup("edit")) { step_editor(c, p, i); ImGui::EndPopup(); }
        }
        ImGui::TableNextColumn();
        if (s->action == ACT_TAP) time_field("hold", &s->hold_ms, &s->units, UNIT_HOLD_S);
        else ImGui::TextColored(MUTED, "-");
        ImGui::TableNextColumn();
        if (s->action <= ACT_PIXEL) time_field("delay", &s->delay_ms, &s->units, UNIT_DELAY_S);
        else ImGui::TextColored(MUTED, "-");
        ImGui::TableNextColumn();
        if (ImGui::Button("+", ImVec2(-1, 0))) ImGui::OpenPopup("add");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Add a step below this one");
        if (ImGui::BeginPopup("add")) {
            for (int k = 0; k < 7; k++) if (ImGui::Selectable(ACTIONS_ADD[k])) { insert_at = i + 1; insert_kind = k; }
            ImGui::EndPopup();
        }
        ImGui::TableNextColumn();
        if (ImGui::Button("X", ImVec2(-1, 0))) remove = i;
        /* The whole row accepts a dropped step; a line shows where it will go. */
        if (ImGui::GetItemRectMax().y > bottom) bottom = ImGui::GetItemRectMax().y;
        ImRect row(top.x, top.y - 5 * S, top.x, bottom + 6 * S);
        ImGuiTable *table = ImGui::GetCurrentTable();
        row.Min.x = table->InnerClipRect.Min.x; row.Max.x = table->InnerClipRect.Max.x;
        ImGui::TableSetColumnIndex(0);
        ImGui::PushClipRect(table->InnerClipRect.Min, table->InnerClipRect.Max, false);
        if (ImGui::BeginDragDropTargetCustom(row, ImGui::GetID("drop"))) {
            const ImGuiPayload *pl = ImGui::AcceptDragDropPayload("STEP", ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
            if (pl) {
                int from = *(const int *)pl->Data;
                bool below = ImGui::GetIO().MousePos.y > (row.Min.y + row.Max.y) * 0.5f;
                int to = i + (below ? 1 : 0);
                float y = below ? row.Max.y : row.Min.y;
                ImGui::GetForegroundDrawList()->AddLine(ImVec2(row.Min.x, y), ImVec2(row.Max.x, y), ImGui::GetColorU32(ACCENT), 3 * S);
                if (pl->IsDelivery()) { drag_from = from; drag_to = to; }
            }
            ImGui::EndDragDropTarget();
        }
        ImGui::PopClipRect();
        ImGui::PopID();
    }
    ImGui::EndTable();
    if (drag_from >= 0 && drag_from < c->nsteps && drag_to != drag_from && drag_to != drag_from + 1) {
        Step moved = c->steps[drag_from];
        int to = drag_to > drag_from ? drag_to - 1 : drag_to;
        if (to < drag_from) memmove(&c->steps[to + 1], &c->steps[to], (drag_from - to) * sizeof(Step));
        else memmove(&c->steps[drag_from], &c->steps[drag_from + 1], (to - drag_from) * sizeof(Step));
        c->steps[to] = moved;
        cancel_capture(); changed();
    } else if (remove >= 0) {
        memmove(&c->steps[remove], &c->steps[remove + 1], (c->nsteps - remove - 1) * sizeof(Step));
        c->nsteps--;
        cancel_capture(); changed();
    } else if (insert_kind >= 0) add_kind(c, insert_at, insert_kind);
}

/* Blocks that are not closed, or an End / Else without a block, still run, but probably not as intended. */
static void structure_notes(const Chain *c) {
    for (int i = 0; i < c->nsteps; i++) {
        int a = c->steps[i].action;
        if (step_is_opener(a)) {
            int els;
            if (step_block_end(c, i, &els) >= c->nsteps) {
                ImGui::TextColored(ACCENT, "Step %d has no matching End, so it runs to the end of the chain.", i + 1);
                return;
            }
            if (a != ACT_IF && els >= 0) { ImGui::TextColored(ACCENT, "Step %d: Else only works inside an If.", els + 1); return; }
        } else if ((a == ACT_END || a == ACT_ELSE) && step_opener(c, i) < 0) {
            ImGui::TextColored(ACCENT, "Step %d is not inside an If, While or Repeat and does nothing.", i + 1);
            return;
        }
    }
}

static void trigger_notes(const Profile *p, const Chain *c) {
    const AppSettings *a = &ui.app;
    if (c->mode == MODE_HOLD && c->trigger.n && c->trigger.key[c->trigger.n - 1] >= CODE_WHEEL_UP)
        ImGui::TextColored(RED, "A mouse wheel cannot be held. Choose Toggle or Play N times.");
    else if (combo_equal(&c->trigger, &a->master))
        ImGui::TextColored(RED, "This is the on/off hotkey, so this chain will never start.");
    else if (combo_equal(&c->trigger, &a->panel))
        ImGui::TextColored(RED, "This is the control panel key, so this chain will never start.");
    else if (p->chat_on && combo_equal(&c->trigger, &p->chat))
        ImGui::TextColored(RED, "This is the chat key. Change one of them.");
    else if (c->mode == MODE_TOGGLE && combo_equal(&c->trigger, &c->stop))
        ImGui::TextColored(ACCENT, "The extra off key is the same as the trigger, so it adds nothing.");
    else if (c->trigger.n > 1)
        ImGui::TextColored(MUTED, "Hold the first keys, then press the last. The game still receives the first keys.");
    else
        ImGui::TextColored(MUTED, "Chains that share a trigger run together and show the same numeral.");
}

static void draw_editor(void) {
    Profile *p = &ui.profiles[view];
    begin_card("editor", ImVec2(0, 0));
    if (cur >= p->nchains) cur = p->nchains - 1;
    if (cur < 0) {
        cur = 0;
        ImGui::TextColored(MUTED, "This profile has no chains yet. Click \"+ New chain\".");
        end_card(); return;
    }
    Chain *c = &p->chains[cur];
    ImGui::PushID((int)c->id);

    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 190 * S);
    if (ImGui::InputText("##name", c->name, sizeof c->name)) changed();
    ImGui::SameLine();
    if (ImGui::Button("Duplicate", ImVec2(95 * S, 0))) { new_chain(p, cur); ImGui::PopID(); end_card(); return; }
    ImGui::SameLine();
    if (ImGui::Button("Delete", ImVec2(-1, 0))) ImGui::OpenPopup("Delete chain?");
    bool remove = false;
    if (ImGui::BeginPopupModal("Delete chain?", NULL, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Delete \"%s\"?", c->name);
        if (accent_button("Delete", ImVec2(110 * S, 0))) { remove = true; ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (ImGui::Button("Keep", ImVec2(110 * S, 0))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    ImGui::Spacing();
    label("Trigger");
    key_button(CAP_TRIGGER, cur, -1, &c->trigger, "Set keys", 140 * S);
    ImGui::SameLine(0, 18 * S); label("Mode");
    ImGui::SetNextItemWidth(170 * S);
    if (ImGui::Combo("##mode", &c->mode, MODES, MODE_TOTAL)) changed();
    if (c->mode == MODE_COUNT) {
        ImGui::SameLine(); label("N");
        ImGui::SetNextItemWidth(80 * S);
        if (ImGui::InputInt("##repeat", &c->repeat, 0, 0, ImGuiInputTextFlags_AutoSelectAll)) {
            c->repeat = c->repeat < 1 ? 1 : c->repeat > 1000000 ? 1000000 : c->repeat;
            changed();
        }
    }
    if (c->mode == MODE_TOGGLE) {
        label("Extra off key");
        key_button(CAP_STOP, cur, -1, &c->stop, "None (optional)", 150 * S);
        if (c->stop.n) { ImGui::SameLine(); if (ImGui::Button("Clear")) { memset(&c->stop, 0, sizeof c->stop); changed(); } }
        ImGui::SameLine(); ImGui::TextColored(MUTED, "Also turns this chain off; the game still gets it.");
    }
    bool block = c->block != 0;
    if (ImGui::Checkbox("Hide the trigger key from the game", &block)) { c->block = block; changed(); }
    trigger_notes(p, c);
    ImGui::Spacing(); ImGui::Separator(); ImGui::Spacing();
    ImGui::TextColored(MUTED, "STEPS  (run top to bottom; drag a number to reorder; the + button adds a step below a row)");
    draw_steps(c, p);
    structure_notes(c);

    ImGui::BeginDisabled(c->nsteps >= MAX_STEPS);
    if (accent_button("+ Add step", ImVec2(140 * S, 0))) add_kind(c, c->nsteps, 0);
    ImGui::SameLine();
    if (ImGui::Button("More...", ImVec2(90 * S, 0))) ImGui::OpenPopup("addmore");
    if (ImGui::BeginPopup("addmore")) {
        for (int k = 1; k < 6; k++) if (ImGui::Selectable(ACTIONS_ADD[k])) add_kind(c, c->nsteps, k);
        ImGui::EndPopup();
    }
    ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::TextColored(save_failed || !can_save ? RED : MUTED, "%s",
        !can_save ? "Saving is off: the settings file could not be read or backed up."
        : save_failed ? "Cannot save! Move the app to a folder you can write to." : "Changes save automatically.");
    ImGui::PopID();
    if (remove) {
        memmove(&p->chains[cur], &p->chains[cur + 1], (p->nchains - cur - 1) * sizeof(Chain));
        p->nchains--; if (cur > 0 && cur >= p->nchains) cur--;
        cancel_capture(); changed();
    }
    end_card();
}

static void draw_ui(void) {
    const ImGuiViewport *v = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(v->WorkPos); ImGui::SetNextWindowSize(v->WorkSize);
    ImGui::Begin("main", NULL, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    if (view >= ui.nprofiles) select_profile(ui.nprofiles - 1);
    if (capturing == CAP_PICK) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.30f, 0.20f, 0.06f, 1));
        ImGui::BeginChild("pickbar", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ACCENT, "Click anywhere on the screen to pick that spot and its colour. Esc cancels.");
        ImGui::SameLine(); if (ImGui::Button("Cancel")) cancel_capture();
        ImGui::EndChild(); ImGui::PopStyleColor();
    }
    draw_top();
    draw_sidebar();
    ImGui::SameLine();
    draw_editor();
    ImGui::End();
}

static void apply_style(void) {
    ImGui::StyleColorsDark();
    ImGuiStyle &s = ImGui::GetStyle();
    s.WindowPadding = ImVec2(14, 14); s.FramePadding = ImVec2(10, 6); s.ItemSpacing = ImVec2(10, 9);
    s.CellPadding = ImVec2(6, 5); s.WindowBorderSize = 0; s.ChildRounding = 10; s.FrameRounding = 6;
    s.PopupRounding = 8; s.ScrollbarRounding = 8; s.GrabRounding = 6; s.ScrollbarSize = 12;
    ImVec4 *c = s.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.065f, 0.070f, 0.090f, 1);
    c[ImGuiCol_PopupBg] = ImVec4(0.12f, 0.13f, 0.17f, 1);
    c[ImGuiCol_FrameBg] = ImVec4(0.165f, 0.180f, 0.230f, 1);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.215f, 0.235f, 0.300f, 1);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.250f, 0.270f, 0.345f, 1);
    c[ImGuiCol_Button] = ImVec4(0.200f, 0.218f, 0.280f, 1);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.265f, 0.290f, 0.370f, 1);
    c[ImGuiCol_ButtonActive] = ImVec4(0.310f, 0.335f, 0.425f, 1);
    c[ImGuiCol_Header] = ImVec4(0.23f, 0.25f, 0.32f, 1);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.28f, 0.31f, 0.40f, 1);
    c[ImGuiCol_HeaderActive] = ImVec4(0.32f, 0.35f, 0.45f, 1);
    c[ImGuiCol_CheckMark] = ACCENT;
    c[ImGuiCol_SliderGrab] = ImVec4(0.93f, 0.62f, 0.20f, 0.55f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.93f, 0.62f, 0.20f, 0.80f);
    c[ImGuiCol_TableHeaderBg] = ImVec4(0.14f, 0.155f, 0.20f, 1);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1, 1, 1, 0.025f);
    c[ImGuiCol_TextSelectedBg] = ImVec4(0.93f, 0.62f, 0.20f, 0.35f);
    s.ScaleAllSizes(S);
}
