/* ChainClicker - Copyright (C) 2026 ChainClicker contributors. GPL-3.0-or-later, see LICENSE. */
#include "engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* ---------- key combinations ---------- */
int generic_modifier(int code) {
    if (code == 0xA0 || code == 0xA1) return KC_SHIFT;
    if (code == 0xA2 || code == 0xA3) return KC_CTRL;
    if (code == 0xA4 || code == 0xA5) return KC_ALT;
    return code;
}
/* Does a real key satisfy a bound key? "Shift" accepts either side. */
static int key_matches(int want, int code) {
    return want == code || (want >= KC_SHIFT && want <= KC_ALT && generic_modifier(code) == want);
}
static int key_held(const Engine *e, int want) {
    if (want <= 0 || want >= NCODES) return 0;
    if (e->phys[want]) return 1;
    if (want >= KC_SHIFT && want <= KC_ALT) {
        int left = 0xA0 + (want - KC_SHIFT) * 2;
        return e->phys[left] || e->phys[left + 1];
    }
    return 0;
}
int combo_uses(const Combo *c, int code) {
    for (int i = 0; i < c->n; i++) if (key_matches(c->key[i], code)) return 1;
    return 0;
}
/* Number of keys if this press completes the combination, else 0. */
static int combo_hit(const Engine *e, const Combo *c, int code) {
    if (c->n <= 0 || !key_matches(c->key[c->n - 1], code)) return 0;
    for (int i = 0; i < c->n - 1; i++) if (!key_held(e, c->key[i])) return 0;
    return c->n;
}
static int combo_satisfied(const Engine *e, const Combo *c) {
    for (int i = 0; i < c->n; i++) if (!key_held(e, c->key[i])) return 0;
    return c->n > 0;
}
int combo_equal(const Combo *a, const Combo *b) {
    if (a->n != b->n || a->n <= 0 || a->key[a->n - 1] != b->key[b->n - 1]) return 0;
    for (int i = 0; i < a->n - 1; i++) {
        int found = 0;
        for (int j = 0; j < b->n - 1; j++) found |= a->key[i] == b->key[j];
        if (!found) return 0;
    }
    return 1;
}

/* ---------- output ---------- */
static void emit(Engine *e, int code, int down) {
    if (e->qn < QMAX) { Out *o = &e->q[e->qn++]; o->code = code; o->down = down; o->x = o->y = 0; }
}
static void emit_move(Engine *e, int x, int y) {
    if (e->qn < QMAX) { Out *o = &e->q[e->qn++]; o->code = CODE_MOVE; o->down = 0; o->x = x; o->y = y; }
}
/* Reference counted so two chains sharing a key do not release each other. */
static void press(Engine *e, Run *r, int code) {
    if (code <= 0 || code >= NCODES) return;
    if (code >= CODE_WHEEL_UP) { emit(e, code, 1); return; }
    if (r->held[code]) return;
    r->held[code] = 1;
    if (e->refs[code]++ == 0) emit(e, code, 1);
}
static void release(Engine *e, Run *r, int code) {
    if (code <= 0 || code >= CODE_WHEEL_UP || !r->held[code]) return;
    r->held[code] = 0;
    if (--e->refs[code] == 0) emit(e, code, 0);
}
/* Used when a chain stops or pauses: never lift a key the user is really
   holding and the game can see (e.g. W pressed to cancel an auto-walk). */
static void lift(Engine *e, int code) {
    if (--e->refs[code] == 0 && !(e->phys[code] && !e->swallowed[code])) emit(e, code, 0);
}

static void stop(Engine *e, int p, int i) {
    Run *r = &e->run[p][i];
    if (!r->running) return;
    /* Paused chains have their keys up already; only forget them. */
    if (p == e->live)
        for (int k = 1; k < CODE_WHEEL_UP; k++) if (r->held[k]) lift(e, k);
    memset(r, 0, sizeof *r);
}
void engine_stop_all(Engine *e) {
    for (int p = 0; p < MAX_PROFILES; p++)
        for (int i = 0; i < MAX_CHAINS; i++) stop(e, p, i);
}

/* Pause whatever may no longer run and resume whatever now may. */
static void update_live(Engine *e, long long now) {
    int want = -1;
    if (e->enabled && !e->panel && !e->suspended && e->fg >= 0 && e->fg < e->cfg.nprofiles && !e->chat[e->fg].open)
        want = e->fg;
    if (want == e->live) return;
    if (e->live >= 0)
        for (int i = 0; i < MAX_CHAINS; i++) {
            Run *r = &e->run[e->live][i];
            if (!r->running) continue;
            r->remain = r->due > now ? r->due - now : 0;
            if (r->waiting) r->pix_el = now - r->pix_start;    /* paused time does not count */
            for (int k = 1; k < CODE_WHEEL_UP; k++) if (r->held[k]) lift(e, k);
        }
    e->live = want;
    if (want >= 0)
        for (int i = 0; i < MAX_CHAINS; i++) {
            Run *r = &e->run[want][i];
            if (!r->running) continue;
            for (int k = 1; k < CODE_WHEEL_UP; k++) if (r->held[k] && e->refs[k]++ == 0) emit(e, k, 1);
            r->due = now + r->remain;
            if (r->waiting) r->pix_start = now - r->pix_el;
        }
}

void engine_init(Engine *e) {
    memset(e, 0, sizeof *e);
    e->enabled = 1;
    e->fg = e->live = e->panel_profile = -1;
}
void engine_set_profile(Engine *e, int profile, long long now) {
    e->fg = profile >= 0 && profile < e->cfg.nprofiles ? profile : -1;
    update_live(e, now);
}
void engine_set_enabled(Engine *e, int enabled, long long now) {
    if (!enabled) engine_stop_all(e);
    memset(e->chat, 0, sizeof e->chat);     /* the on/off switch is a clean start */
    e->enabled = enabled != 0;
    update_live(e, now);
}
void engine_set_suspended(Engine *e, int suspended, long long now) {
    e->suspended = suspended != 0;
    update_live(e, now);
}
static void panel_open(Engine *e, long long now) {
    e->panel = 1;
    e->panel_profile = e->fg;
    update_live(e, now);
}
void engine_panel_close(Engine *e, long long now) {
    if (!e->panel) return;
    e->panel = 0;
    e->panel_profile = -1;
    update_live(e, now);
}
void engine_chat_resume(Engine *e, int profile, long long now) {
    if (profile < 0 || profile >= MAX_PROFILES) return;
    memset(&e->chat[profile], 0, sizeof e->chat[profile]);
    update_live(e, now);
}
int engine_running(const Engine *e, int p) {
    int n = 0;
    if (p >= 0 && p < e->cfg.nprofiles)
        for (int i = 0; i < e->cfg.profiles[p].nchains; i++) n += e->run[p][i].running;
    return n;
}

static int can_trigger(const Chain *c) {
    if (!c->enabled || c->nsteps == 0 || c->trigger.n == 0) return 0;
    /* A wheel notch cannot be held down. */
    return !(c->mode == MODE_HOLD && c->trigger.key[c->trigger.n - 1] >= CODE_WHEEL_UP);
}

static int on_release(Engine *e, int code, long long now) {
    for (int p = 0; p < e->cfg.nprofiles; p++)
        for (int i = 0; i < e->cfg.profiles[p].nchains; i++) {
            const Chain *c = &e->cfg.profiles[p].chains[i];
            if (c->mode == MODE_HOLD && combo_uses(&c->trigger, code) && !combo_satisfied(e, &c->trigger))
                stop(e, p, i);
        }
    if (e->panel && !e->cfg.app.panel_toggle && combo_uses(&e->cfg.app.panel, code) &&
        !combo_satisfied(e, &e->cfg.app.panel))
        engine_panel_close(e, now);
    for (int p = 0; p < e->cfg.nprofiles; p++) {
        Chat *t = &e->chat[p];
        if (t->open && t->closing_key == code) {
            t->closing_key = 0;
            t->resume_at = now + CHAT_RESUME_MS;
        }
    }
    int hidden = e->swallowed[code];
    e->swallowed[code] = 0;
    /* Letting go of a key a running chain is holding must not cancel the chain's hold. */
    if (!hidden && code < CODE_WHEEL_UP && e->refs[code]) emit(e, code, 1);
    return hidden;
}

int engine_input(Engine *e, int code, int down, long long now) {
    if (code <= 0 || code >= NCODES) return 0;
    int repeat = down && e->phys[code];
    e->phys[code] = down != 0;
    if (!down) return on_release(e, code, now);
    if (repeat) return e->swallowed[code];

    const AppSettings *a = &e->cfg.app;
    Profile *p = e->fg >= 0 ? &e->cfg.profiles[e->fg] : NULL;
    Chat *chat = p ? &e->chat[e->fg] : NULL;
    int can_run = p && e->live == e->fg;

    /* The binding with the most keys wins, so Ctrl+Q beats Q. */
    int n_master = combo_hit(e, &a->master, code);
    int n_panel = e->panel || (p && p->nchains > 0 && !e->suspended) ? combo_hit(e, &a->panel, code) : 0;
    int n_chat = 0, n_chain = 0;
    if (p && e->enabled && !e->panel && !e->suspended && p->chat_on && !chat->open) {
        n_chat = combo_hit(e, &p->chat, code);
        /* Alt+Enter toggles full screen in many games; it does not open chat. */
        if (n_chat && key_held(e, KC_ALT) && !combo_uses(&p->chat, KC_ALT) && !combo_uses(&p->chat, 0xA4) && !combo_uses(&p->chat, 0xA5))
            n_chat = 0;
    }
    if (can_run)
        for (int i = 0; i < p->nchains; i++) {
            const Chain *c = &p->chains[i];
            int n = can_trigger(c) ? combo_hit(e, &c->trigger, code) : 0;
            if (n > n_chain) n_chain = n;
        }
    int top = n_chain > n_chat ? n_chain : n_chat;

    if (n_master && n_master >= top && n_master >= n_panel) {
        int hide = p != NULL || e->panel;
        engine_set_enabled(e, !e->enabled, now);
        e->swallowed[code] = hide;
        return hide;
    }
    if (n_panel && n_panel >= top) {
        if (!e->panel) panel_open(e, now);
        else if (a->panel_toggle) engine_panel_close(e, now);
        e->swallowed[code] = 1;
        return 1;
    }
    if (e->panel) {
        if (code != KC_ESCAPE) return 0;
        engine_panel_close(e, now);
        e->swallowed[code] = 1;
        return 1;
    }
    if (!p || !e->enabled || e->suspended) return 0;

    if (chat->open) {              /* typing: everything goes to the game untouched */
        if (chat->resume_at && combo_hit(e, &p->chat, code)) chat->resume_at = 0;   /* reopened */
        else if (code == KC_RETURN || code == KC_ESCAPE) chat->closing_key = code;
        return 0;
    }
    if (n_chat && n_chat >= n_chain) {
        chat->open = 1;
        chat->closing_key = 0;
        chat->resume_at = 0;
        update_live(e, now);
        return 0;
    }
    if (!can_run) return 0;

    /* Extra "off" keys stop a toggled chain and still reach the game. */
    for (int i = 0; i < p->nchains; i++) {
        const Chain *c = &p->chains[i];
        if (c->mode == MODE_TOGGLE && e->run[e->fg][i].running && combo_hit(e, &c->stop, code) &&
            !combo_hit(e, &c->trigger, code))
            stop(e, e->fg, i);
    }
    int block = 0;
    for (int i = 0; i < p->nchains && n_chain; i++) {
        const Chain *c = &p->chains[i];
        Run *r = &e->run[e->fg][i];
        if (!can_trigger(c) || combo_hit(e, &c->trigger, code) != n_chain) continue;
        block |= c->block;
        if (r->running) {
            if (c->mode == MODE_TOGGLE) stop(e, e->fg, i);
        } else {
            memset(r, 0, sizeof *r);
            r->running = 1;
            r->due = now;
        }
    }
    e->swallowed[code] = block;
    return block;
}

/* ---------- structured steps (if / else / while / repeat) ---------- */
int step_is_opener(int a) { return a == ACT_IF || a == ACT_WHILE || a == ACT_REPEAT; }
int step_block_end(const Chain *c, int pc, int *els) {
    int d = 1;
    if (els) *els = -1;
    for (int i = pc + 1; i < c->nsteps; i++) {
        int a = c->steps[i].action;
        if (step_is_opener(a)) d++;
        else if (a == ACT_END) { if (--d == 0) return i; }
        else if (a == ACT_ELSE && d == 1 && els && *els < 0) *els = i;
    }
    return c->nsteps;                  /* unclosed: the block runs to the end of the chain */
}
int step_opener(const Chain *c, int pc) {
    int d = 0;
    for (int i = pc - 1; i >= 0; i--) {
        int a = c->steps[i].action;
        if (a == ACT_END) d++;
        else if (step_is_opener(a)) { if (d == 0) return i; d--; }
    }
    return -1;
}
int step_depth(const Chain *c, int pc) {
    int d = 0;
    for (int i = 0; i < pc; i++) {
        int a = c->steps[i].action;
        if (step_is_opener(a)) d++;
        else if (a == ACT_END && d > 0) d--;
    }
    int a = c->steps[pc].action;
    if ((a == ACT_END || a == ACT_ELSE) && d > 0) d--;
    return d;
}
void step_init(Step *s, int action) {
    memset(s, 0, sizeof *s);
    s->action = action;
    switch (action) {
    case ACT_MOVE: s->delay_ms = 50; break;
    case ACT_PIXEL:
        s->hold_ms = 20; s->timeout_ms = 5000; s->on_timeout = TO_STOP;
        s->term[0].type = T_PIXEL; s->term[0].tol = 10;
        break;
    case ACT_IF: case ACT_WHILE:
        s->term[0].type = T_PIXEL; s->term[0].tol = 10;
        break;
    case ACT_REPEAT: s->x = 2; break;
    default: break;
    }
}

static int eval_term(Engine *e, const Profile *p, int pi, Run *r, const Term *t) {
    int v = 0;
    switch (t->type) {
    case T_PIXEL:
        if (e->sample) {
            int fx = 0, fy = 0;
            v = e->sample(e->sample_ctx, t, &fx, &fy) != 0;
            if (v && !t->neg) { r->found = 1; r->fx = fx; r->fy = fy; }
        }
        break;
    case T_KEY: v = key_held(e, t->key); break;
    case T_CHAIN:
        for (int i = 0; i < p->nchains; i++) if (p->chains[i].id == (unsigned)t->key) v = e->run[pi][i].running;
        break;
    case T_PASS: v = r->pass >= t->key; break;
    default: return 0;
    }
    return t->neg ? !v : v;
}
static int test_true(Engine *e, const Profile *p, int pi, Run *r, const Step *s) {
    const Term *a = &s->term[0], *b = &s->term[1];
    int ua = a->type != T_NONE, ub = b->type != T_NONE;
    if (!ua && !ub) return 0;
    if (s->op == OP_OR) return (ua && eval_term(e, p, pi, r, a)) || (ub && eval_term(e, p, pi, r, b));
    return (!ua || eval_term(e, p, pi, r, a)) && (!ub || eval_term(e, p, pi, r, b));
}

/* Go to step pc. Going backwards or past the end costs a tick, so a loop can never spin. */
static void jump(Run *r, const Chain *c, int pc, int *yield) {
    if (pc <= r->step && yield) *yield = 1;
    r->step = pc;
    if (pc >= c->nsteps) {
        r->pass++;
        if (yield) *yield = 1;
        r->step = c->mode == MODE_COUNT && ++r->loops >= c->repeat ? c->nsteps : 0;
    }
}
static int after(const Chain *c, int end) { return end < c->nsteps ? end + 1 : c->nsteps; }

static void run_chain(Engine *e, int pi, int i, long long now) {
    const Profile *p = &e->cfg.profiles[pi];
    const Chain *c = &p->chains[i];
    Run *r = &e->run[pi][i];
    for (;;) {
        if (r->step >= c->nsteps) { stop(e, pi, i); return; }   /* last delay of a finite chain is over */
        const Step *s = &c->steps[r->step];
        int yield = 0, pc = r->step;
        switch (s->action) {
        case ACT_IF:
            if (test_true(e, p, pi, r, s)) pc++;
            else {
                int els, end = step_block_end(c, pc, &els);
                pc = els >= 0 ? els + 1 : after(c, end);
            }
            jump(r, c, pc, &yield);
            break;
        case ACT_WHILE:
            if (test_true(e, p, pi, r, s)) pc++;
            else pc = after(c, step_block_end(c, pc, NULL));
            jump(r, c, pc, &yield);
            break;
        case ACT_REPEAT:
            r->cnt[pc] = (unsigned short)(s->x < 1 ? 1 : s->x > 65535 ? 65535 : s->x);
            jump(r, c, pc + 1, &yield);
            break;
        case ACT_ELSE: {                       /* the "then" part just ended: skip the "else" part */
            int op = step_opener(c, pc);
            if (op >= 0 && c->steps[op].action == ACT_IF) pc = after(c, step_block_end(c, op, NULL));
            else pc++;
            jump(r, c, pc, &yield);
            break;
        }
        case ACT_END: {
            int op = step_opener(c, pc);
            if (op >= 0 && c->steps[op].action == ACT_WHILE) pc = op;
            else if (op >= 0 && c->steps[op].action == ACT_REPEAT && r->cnt[op] > 1) { r->cnt[op]--; pc = op + 1; }
            else pc++;
            jump(r, c, pc, &yield);
            break;
        }
        default: {
            /* everything below takes time */
            int skip_delay = 0;
            if (s->action == ACT_PIXEL) {
                if (!r->waiting) { r->waiting = 1; r->pix_start = now; }
                if (eval_term(e, p, pi, r, &s->term[0])) r->waiting = 0;
                else if (s->on_timeout != TO_FOREVER && now - r->pix_start >= s->timeout_ms) {
                    r->waiting = 0;
                    if (s->on_timeout == TO_STOP) { stop(e, pi, i); return; }
                } else {
                    int poll = s->hold_ms < 5 ? 5 : s->hold_ms;
                    r->due = now + poll;
                    return;
                }
            } else if (r->tapping) {            /* second half of a tap */
                release(e, r, s->key);
                r->tapping = 0;
            } else if (s->action == ACT_TAP) {
                press(e, r, s->key);
                r->tapping = 1;
                r->due = now + (s->hold_ms > 0 ? s->hold_ms : 1);
                return;
            } else if (s->action == ACT_DOWN) press(e, r, s->key);
            else if (s->action == ACT_UP) release(e, r, s->key);
            else if (s->action == ACT_MOVE) {
                if (!s->flag) emit_move(e, s->x, s->y);
                else if (r->found) emit_move(e, r->fx, r->fy);
                else skip_delay = 1;            /* nothing was found yet: nothing to do */
            }
            /* never spin faster than 1 ms */
            r->due = now + (skip_delay ? 1 : s->delay_ms > 0 ? s->delay_ms : 1);
            jump(r, c, r->step + 1, NULL);
            return;
        }
        }
        if (yield) { r->due = now + 1; return; }
    }
}

void engine_tick(Engine *e, long long now) {
    for (int p = 0; p < e->cfg.nprofiles; p++)
        if (e->chat[p].open && e->chat[p].resume_at && now >= e->chat[p].resume_at)
            memset(&e->chat[p], 0, sizeof e->chat[p]);
    update_live(e, now);
    if (e->live < 0) return;
    const Profile *p = &e->cfg.profiles[e->live];
    for (int i = 0; i < p->nchains; i++) {
        Run *r = &e->run[e->live][i];
        if (r->running && now >= r->due) run_chain(e, e->live, i, now);
    }
}

/* ---------- applying edited settings ---------- */
static int same_term(const Term *a, const Term *b) {
    return a->type == b->type && a->neg == b->neg && a->tol == b->tol && a->radius == b->radius && a->key == b->key &&
           a->x == b->x && a->y == b->y && a->color == b->color;
}
static int same_behaviour(const Chain *a, const Chain *b) {
    if (a->mode != b->mode || a->repeat != b->repeat || a->block != b->block || a->nsteps != b->nsteps ||
        memcmp(&a->trigger, &b->trigger, sizeof a->trigger) || memcmp(&a->stop, &b->stop, sizeof a->stop))
        return 0;
    for (int i = 0; i < a->nsteps; i++) {
        const Step *x = &a->steps[i], *y = &b->steps[i];
        if (x->action != y->action || x->key != y->key || x->hold_ms != y->hold_ms || x->delay_ms != y->delay_ms ||
            x->x != y->x || x->y != y->y || x->timeout_ms != y->timeout_ms || x->on_timeout != y->on_timeout ||
            x->op != y->op || x->flag != y->flag || !same_term(&x->term[0], &y->term[0]) ||
            !same_term(&x->term[1], &y->term[1])) return 0;
    }
    return 1;
}
static int remap(const Config *from, const Config *to, int index) {
    return index >= 0 && index < from->nprofiles ? config_index(to, from->profiles[index].id) : -1;
}

void engine_apply(Engine *e, const Config *c, long long now) {
    Chat chats[MAX_PROFILES];
    memset(chats, 0, sizeof chats);
    memset(e->spare, 0, sizeof e->spare);
    for (int p = 0; p < c->nprofiles; p++) {
        const Profile *np = &c->profiles[p];
        int op = config_index(&e->cfg, np->id);
        if (op < 0) continue;
        if (np->chat_on) chats[p] = e->chat[op];
        for (int i = 0; i < np->nchains; i++) {
            if (!np->chains[i].enabled) continue;
            for (int j = 0; j < e->cfg.profiles[op].nchains; j++) {
                const Chain *old = &e->cfg.profiles[op].chains[j];
                if (old->id != np->chains[i].id) continue;
                if (e->run[op][j].running && same_behaviour(old, &np->chains[i])) {
                    e->spare[p][i] = e->run[op][j];
                    memset(&e->run[op][j], 0, sizeof e->run[op][j]);
                }
                break;
            }
        }
    }
    engine_stop_all(e);                     /* whatever was not carried over */
    int fg = remap(&e->cfg, c, e->fg), live = remap(&e->cfg, c, e->live);
    int panel_profile = remap(&e->cfg, c, e->panel_profile);
    memcpy(&e->cfg, c, offsetof(Config, profiles) + (size_t)c->nprofiles * sizeof(Profile));
    memcpy(e->run, e->spare, sizeof e->run);
    memcpy(e->chat, chats, sizeof e->chat);
    e->fg = fg;
    e->live = live;
    e->panel_profile = panel_profile;
    if (e->panel && panel_profile < 0) e->panel = 0;
    update_live(e, now);
}

/* ---------- settings ---------- */
static int ieq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    return 1;
}
int target_matches(const char *list, const char *exe) {
    size_t len = strlen(exe);
    if (!len) return 0;
    while (*list) {
        while (*list == ' ' || *list == ';') list++;
        const char *end = strchr(list, ';');
        if (!end) end = list + strlen(list);
        const char *t = end;
        while (t > list && t[-1] == ' ') t--;
        if ((size_t)(t - list) == len && ieq(list, exe, len)) return 1;
        list = end;
    }
    return 0;
}
int config_index(const Config *c, unsigned id) {
    for (int i = 0; i < c->nprofiles; i++) if (c->profiles[i].id == id) return i;
    return -1;
}
int config_default_index(const Config *c) {
    int i = config_index(c, c->app.default_id);
    return i >= 0 ? i : c->nprofiles > 0 ? 0 : -1;
}
int config_profile_for(const Config *c, const char *exe) {
    for (int i = 0; i < c->nprofiles; i++) if (target_matches(c->profiles[i].target, exe)) return i;
    return config_default_index(c);
}
unsigned config_new_id(Config *c) { return ++c->app.next_id; }

static Combo one_key(int code) {
    Combo c;
    memset(&c, 0, sizeof c);
    if (code > 0) { c.n = 1; c.key[0] = code; }
    return c;
}
void profile_init(Config *c, Profile *p, const char *name) {
    memset(p, 0, sizeof *p);
    p->id = config_new_id(c);
    snprintf(p->name, sizeof p->name, "%s", name);
    p->chat_on = 1;
    p->chat = one_key(KC_RETURN);
}
void chain_init(Config *c, Chain *h, const char *name) {
    memset(h, 0, sizeof *h);
    h->id = config_new_id(c);
    snprintf(h->name, sizeof h->name, "%s", name);
    h->enabled = h->repeat = h->block = 1;
}
static void app_defaults(Config *c) {
    memset(c, 0, sizeof *c);
    c->app.master = one_key(KC_F8);
    c->app.panel = one_key(KC_TILDE);
    c->app.show_list = 1;
    c->app.list_idle = 55;
    c->app.list_scale = 100;
}
static void add_step(Chain *c, int action, int key, int hold, int delay) {
    Step s;
    memset(&s, 0, sizeof s);
    s.action = action; s.key = key; s.hold_ms = hold; s.delay_ms = delay;
    c->steps[c->nsteps++] = s;
}
void config_default(Config *c) {
    app_defaults(c);
    c->nprofiles = 2;
    profile_init(c, &c->profiles[0], "General");
    c->app.default_id = c->profiles[0].id;
    Profile *v = &c->profiles[1];
    profile_init(c, v, "Vermintide 2");
    strcpy(v->target, "vermintide2.exe;vermintide2_dx12.exe");
    v->nchains = 2;
    Chain *a = &v->chains[0];
    chain_init(c, a, "Light attack spam");
    a->trigger = one_key(0x05); a->mode = MODE_HOLD;
    add_step(a, ACT_TAP, KC_LBUTTON, 50, 120);
    Chain *b = &v->chains[1];
    chain_init(c, b, "Push attack");
    b->trigger = one_key(0x06); b->mode = MODE_HOLD;
    add_step(b, ACT_DOWN, KC_RBUTTON, 0, 150);
    add_step(b, ACT_DOWN, KC_LBUTTON, 0, 500);
    add_step(b, ACT_UP, KC_LBUTTON, 0, 30);
    add_step(b, ACT_UP, KC_RBUTTON, 0, 300);
}

void chain_numerals(const Profile *p, int *out) {
    int groups = 0;
    memset(out, 0, MAX_CHAINS * sizeof *out);
    for (int i = 0; i < p->nchains; i++) {
        if (out[i] || !p->chains[i].enabled) continue;
        for (int j = i + 1; j < p->nchains; j++) {
            if (!p->chains[j].enabled || !combo_equal(&p->chains[i].trigger, &p->chains[j].trigger)) continue;
            if (!out[i]) out[i] = ++groups;
            out[j] = out[i];
        }
    }
}
void roman(int n, char *out, size_t cap) {
    static const struct { int v; const char *s; } t[] = {
        {100,"C"},{90,"XC"},{50,"L"},{40,"XL"},{10,"X"},{9,"IX"},{5,"V"},{4,"IV"},{1,"I"} };
    size_t len = 0;
    if (!cap) return;
    out[0] = 0;
    for (size_t i = 0; i < sizeof t / sizeof *t; i++)
        while (n >= t[i].v && len + strlen(t[i].s) < cap) {
            strcpy(out + len, t[i].s);
            len += strlen(t[i].s);
            n -= t[i].v;
        }
}

size_t config_write(const Config *c, char *buf, size_t cap) {
    size_t n = 0;
#define ADD(...) do { int w = snprintf(n < cap ? buf + n : NULL, n < cap ? cap - n : 0, __VA_ARGS__); if (w > 0) n += w; } while (0)
#define COMBO(tag, k) ADD(tag "=%d %d %d %d %d\n", (k).n, (k).key[0], (k).key[1], (k).key[2], (k).key[3])
    const AppSettings *a = &c->app;
    ADD("MACRO 2\n");
    COMBO("master", a->master);
    COMBO("panel", a->panel);
    ADD("list_idle=%d\nlist_scale=%d\n", a->list_idle, a->list_scale);
    ADD("panel_toggle=%d\nshow_list=%d\nlist_pos=%d %d %d\ndefault=%u\n",
        a->panel_toggle, a->show_list, a->list_placed, a->list_x, a->list_y, a->default_id);
    for (int p = 0; p < c->nprofiles; p++) {
        const Profile *f = &c->profiles[p];
        ADD("profile=%u %s\ntarget=%s\nchat_on=%d\n", f->id, f->name, f->target, f->chat_on);
        COMBO("chat", f->chat);
        for (int i = 0; i < f->nchains; i++) {
            const Chain *h = &f->chains[i];
            ADD("chain=%u %d %d %d %d %s\n", h->id, h->enabled, h->mode, h->repeat, h->block, h->name);
            COMBO("trigger", h->trigger);
            COMBO("stop", h->stop);
            for (int j = 0; j < h->nsteps; j++) {
                const Step *t = &h->steps[j];
                ADD("step=%d %d %d %d %d %d %d %d %d %d %d", t->action, t->key, t->hold_ms, t->delay_ms, t->units,
                    t->x, t->y, t->timeout_ms, t->on_timeout, t->op, t->flag);
                for (int k = 0; k < 2; k++)
                    ADD(" %d %d %d %d %d %d %d %d", t->term[k].type, t->term[k].neg, t->term[k].tol, t->term[k].radius,
                        t->term[k].key, t->term[k].x, t->term[k].y, t->term[k].color);
                ADD("\n");
            }
        }
    }
#undef ADD
#undef COMBO
    return n;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static Combo read_combo(const char *s) {
    Combo c;
    int n = 0, k[MAX_COMBO] = { 0 };
    memset(&c, 0, sizeof c);
    sscanf(s, "%d %d %d %d %d", &n, &k[0], &k[1], &k[2], &k[3]);
    n = clampi(n, 0, MAX_COMBO);
    for (int i = 0; i < n; i++)
        if (k[i] > 0 && k[i] < NCODES) c.key[c.n++] = k[i];
    return c;
}
static int clampl(long v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : (int)v; }
static void read_term(Term *t, const long *v) {
    t->type = (unsigned char)clampl(v[0], 0, T_TOTAL - 1);
    t->neg = v[1] != 0;
    t->tol = (unsigned char)clampl(v[2], 0, 255);
    t->radius = (unsigned char)clampl(v[3], 0, MAX_RADIUS);
    t->key = t->type == T_KEY ? clampl(v[4], 0, NCODES - 1) : t->type == T_PASS ? clampl(v[4], 0, 1000000) : clampl(v[4], 0, 0x7fffffff);
    t->x = clampl(v[5], -100000, 100000);
    t->y = clampl(v[6], -100000, 100000);
    t->color = clampl(v[7], 0, 0xFFFFFF);
}
/* Older files have fewer numbers on the line; whatever is missing stays 0. */
static void read_step(Chain *h, const char *s) {
    long v[27] = { 0 };
    int n = 0;
    char *end;
    while (n < 27) {
        long x = strtol(s, &end, 10);
        if (end == s) break;
        v[n++] = x;
        s = end;
    }
    if (h->nsteps >= MAX_STEPS || n < 4) return;
    Step t;
    memset(&t, 0, sizeof t);
    t.action = clampl(v[0], 0, ACT_TOTAL - 1);
    t.key = clampl(v[1], 0, NCODES - 1);
    t.hold_ms = clampl(v[2], 0, MAX_MS);
    t.delay_ms = clampl(v[3], 0, MAX_MS);
    t.units = clampl(v[4], 0, 7);
    t.x = t.action == ACT_REPEAT ? clampl(v[5], 1, 65535) : clampl(v[5], -100000, 100000);
    t.y = clampl(v[6], -100000, 100000);
    t.timeout_ms = clampl(v[7], 0, MAX_MS);
    t.on_timeout = clampl(v[8], 0, TO_FOREVER);
    t.op = clampl(v[9], 0, OP_OR);
    t.flag = v[10] != 0;
    read_term(&t.term[0], v + 11);
    read_term(&t.term[1], v + 19);
    h->steps[h->nsteps++] = t;
}
/* Copies one line (without CR/LF) and advances. */
static const char *next_line(const char *text, char *line, size_t cap) {
    size_t len = strcspn(text, "\n"), n = len < cap - 1 ? len : cap - 1;
    memcpy(line, text, n);
    line[n] = 0;
    if (n && line[n - 1] == '\r') line[n - 1] = 0;
    text += len;
    return *text ? text + 1 : text;
}
static const char *after_space(const char *s) { return *s == ' ' ? s + 1 : s; }

/* v0.1 / v0.2: one target and one list of chains. */
static void import_v1(Config *c, const char *text) {
    char line[512];
    app_defaults(c);
    c->nprofiles = 2;
    profile_init(c, &c->profiles[0], "General");
    c->app.default_id = c->profiles[0].id;
    Profile *p = &c->profiles[1];
    profile_init(c, p, "Imported");
    Chain *h = NULL;
    while (*text) {
        text = next_line(text, line, sizeof line);
        if (!strncmp(line, "target=", 7)) snprintf(p->target, sizeof p->target, "%.259s", line + 7);
        else if (!strncmp(line, "master=", 7)) c->app.master = one_key(clampi(atoi(line + 7), 0, NCODES - 1));
        else if (!strncmp(line, "chain=", 6)) {
            h = NULL;
            int en, tr, mo, rp, bl, off = 0;
            if (p->nchains < MAX_CHAINS && sscanf(line + 6, "%d %d %d %d %d%n", &en, &tr, &mo, &rp, &bl, &off) == 5) {
                h = &p->chains[p->nchains++];
                chain_init(c, h, "");
                snprintf(h->name, sizeof h->name, "%.63s", after_space(line + 6 + off));
                h->enabled = en != 0; h->trigger = one_key(clampi(tr, 0, NCODES - 1));
                h->mode = clampi(mo, 0, MODE_TOTAL - 1); h->repeat = clampi(rp, 1, 1000000); h->block = bl != 0;
            }
        } else if (!strncmp(line, "step=", 5) && h) read_step(h, line + 5);
    }
    char low[260];
    size_t i = 0;
    for (; p->target[i] && p->target[i] != ';' && i < sizeof low - 1; i++) low[i] = (char)tolower((unsigned char)p->target[i]);
    low[i] = 0;
    if (strstr(low, "vermintide2")) strcpy(p->name, "Vermintide 2");
    else if (i) {
        int len = (int)i;
        if (len > 4 && !strcmp(low + len - 4, ".exe")) len -= 4;
        snprintf(p->name, sizeof p->name, "%.*s", len > 40 ? 40 : len, p->target);
    }
}

int config_read(Config *c, const char *text, int *imported) {
    char line[512];
    if (imported) *imported = 0;
    if (strncmp(text, "\xEF\xBB\xBF", 3) == 0) text += 3;
    if (!strncmp(text, "MACRO 1", 7)) {
        import_v1(c, text);
        if (imported) *imported = 1;
        return 1;
    }
    if (strncmp(text, "MACRO 2", 7) != 0) return 0;
    app_defaults(c);
    AppSettings *a = &c->app;
    Profile *p = NULL;
    Chain *h = NULL;
    unsigned biggest = 0;
    while (*text) {
        text = next_line(text, line, sizeof line);
        char *v = strchr(line, '=');
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(line, "master")) a->master = read_combo(v);
        else if (!strcmp(line, "panel")) a->panel = read_combo(v);
        else if (!strcmp(line, "panel_toggle")) a->panel_toggle = atoi(v) != 0;
        else if (!strcmp(line, "show_list")) a->show_list = atoi(v) != 0;
        else if (!strcmp(line, "list_idle")) a->list_idle = clampi(atoi(v), 15, 90);
        else if (!strcmp(line, "list_scale")) a->list_scale = clampi(atoi(v), 50, 250);
        else if (!strcmp(line, "list_pos")) {
            if (sscanf(v, "%d %d %d", &a->list_placed, &a->list_x, &a->list_y) != 3) a->list_placed = 0;
        } else if (!strcmp(line, "default")) a->default_id = (unsigned)strtoul(v, NULL, 10);
        else if (!strcmp(line, "profile")) {
            p = NULL; h = NULL;
            if (c->nprofiles >= MAX_PROFILES) continue;
            char *end;
            unsigned id = (unsigned)strtoul(v, &end, 10);
            p = &c->profiles[c->nprofiles];
            profile_init(c, p, "");
            p->id = id;
            snprintf(p->name, sizeof p->name, "%.63s", after_space(end));
            c->nprofiles++;
            if (id > biggest) biggest = id;
        } else if (!strcmp(line, "target") && p) snprintf(p->target, sizeof p->target, "%.259s", v);
        else if (!strcmp(line, "chat_on") && p) p->chat_on = atoi(v) != 0;
        else if (!strcmp(line, "chat") && p) p->chat = read_combo(v);
        else if (!strcmp(line, "chain")) {
            h = NULL;
            unsigned id; int en, mo, rp, bl, off = 0;
            if (p && p->nchains < MAX_CHAINS && sscanf(v, "%u %d %d %d %d%n", &id, &en, &mo, &rp, &bl, &off) == 5) {
                h = &p->chains[p->nchains++];
                chain_init(c, h, "");
                h->id = id;
                h->enabled = en != 0; h->mode = clampi(mo, 0, MODE_TOTAL - 1);
                h->repeat = clampi(rp, 1, 1000000); h->block = bl != 0;
                snprintf(h->name, sizeof h->name, "%.63s", after_space(v + off));
                if (id > biggest) biggest = id;
            }
        } else if (!strcmp(line, "trigger") && h) h->trigger = read_combo(v);
        else if (!strcmp(line, "stop") && h) h->stop = read_combo(v);
        else if (!strcmp(line, "step") && h) read_step(h, v);
    }
    if (!c->nprofiles) return 0;
    /* Ids must be unique; repair hand-edited files. */
    if (a->next_id < biggest) a->next_id = biggest;
    for (int i = 0; i < c->nprofiles; i++) {
        for (int j = 0; j < i; j++)
            if (c->profiles[j].id == c->profiles[i].id) c->profiles[i].id = config_new_id(c);
        Profile *f = &c->profiles[i];
        for (int k = 0; k < f->nchains; k++)
            for (int j = 0; j < k; j++)
                if (f->chains[j].id == f->chains[k].id) f->chains[k].id = config_new_id(c);
    }
    if (config_index(c, a->default_id) < 0) a->default_id = c->profiles[0].id;
    return 1;
}
