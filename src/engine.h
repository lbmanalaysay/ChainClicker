/* ChainClicker - Copyright (C) 2026 ChainClicker contributors. GPL-3.0-or-later, see LICENSE. */
/* Platform-independent macro engine: profiles, chains, key combinations,
   timing, chat pause and control-panel state. */
#ifndef ENGINE_H
#define ENGINE_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

#define MAX_PROFILES 16
#define MAX_CHAINS 128
#define MAX_STEPS 128
#define MAX_COMBO 4
#define NCODES 0x102
#define CODE_WHEEL_UP 0x100   /* codes below 0x100 are Windows virtual keys */
#define CODE_WHEEL_DOWN 0x101
#define CODE_MOVE 0x200       /* output only: move the cursor to Out.x, Out.y */
#define MAX_RADIUS 32         /* pixel search: at most 65 x 65 around the point */
#define QMAX 40000
#define MAX_MS 600000
#define CHAT_RESUME_MS 150    /* lets the game close its chat box first */

/* Windows virtual key codes the engine needs to know about. */
#define KC_LBUTTON 0x01
#define KC_RBUTTON 0x02
#define KC_RETURN 0x0D
#define KC_SHIFT 0x10
#define KC_CTRL 0x11
#define KC_ALT 0x12
#define KC_ESCAPE 0x1B
#define KC_F8 0x77
#define KC_TILDE 0xC0

enum { ACT_TAP, ACT_DOWN, ACT_UP, ACT_WAIT,
       ACT_MOVE,          /* move the cursor to x, y (or to the last pixel found) */
       ACT_PIXEL,         /* wait until a colour shows up (hold_ms = poll interval) */
       ACT_IF, ACT_ELSE, ACT_WHILE, ACT_REPEAT /* x = times */, ACT_END,
       ACT_TOTAL };
enum { MODE_HOLD, MODE_TOGGLE, MODE_COUNT, MODE_TOTAL };
enum { T_NONE, T_PIXEL, T_KEY, T_CHAIN, T_PASS, T_TOTAL };
enum { TO_STOP, TO_SKIP, TO_FOREVER };
enum { OP_AND, OP_OR };

/* One test. T_PIXEL: colour 0xRRGGBB within tol per channel, around x,y (radius 0 = that
   point only). T_KEY: key or button physically held. T_CHAIN: chain id is running.
   T_PASS: the chain has finished at least `key` passes. neg inverts the result. */
typedef struct { unsigned char type, neg, tol, radius; int key, x, y, color; } Term;

/* units: how the UI shows each time; the engine always uses milliseconds. */
#define UNIT_HOLD_S 1
#define UNIT_DELAY_S 2
#define UNIT_TIMEOUT_S 4
typedef struct {
    int action, key, hold_ms, delay_ms, units;
    int x, y;                 /* MOVE target; REPEAT count in x */
    int timeout_ms, on_timeout;
    int op;                   /* IF / WHILE: how term[0] and term[1] combine */
    int flag;                 /* MOVE: go to the last pixel found instead of x, y */
    Term term[2];
} Step;

/* key[n-1] is the key that fires; the ones before it must already be held. */
typedef struct { int n, key[MAX_COMBO]; } Combo;

typedef struct {
    unsigned id;
    char name[64];            /* UTF-8 */
    int enabled, mode, repeat, block, nsteps;
    Combo trigger;
    Combo stop;               /* toggle mode: optional extra "off" key */
    Step steps[MAX_STEPS];
} Chain;

typedef struct {
    unsigned id;
    char name[64];
    char target[260];         /* exe names separated by ';' */
    int chat_on;
    Combo chat;               /* opens the game's chat box */
    int nchains;
    Chain chains[MAX_CHAINS];
} Profile;

typedef struct {
    Combo master, panel;
    int panel_toggle;         /* 0: panel shows while held, 1: press to open/close */
    int show_list;            /* on-screen list of chains */
    int list_placed, list_x, list_y;
    int list_idle;            /* opacity of idle rows, percent */
    int list_scale;           /* size of the on-screen list, percent */
    unsigned default_id;      /* profile used by programs that have none */
    unsigned next_id;
} AppSettings;

typedef struct {
    AppSettings app;
    int nprofiles;
    Profile profiles[MAX_PROFILES];   /* must stay last */
} Config;

typedef struct {
    int running, step, tapping, loops, pass;
    int waiting, found, fx, fy;          /* pixel wait in progress; last pixel found */
    long long due, remain, pix_start, pix_el;
    unsigned short cnt[MAX_STEPS];       /* REPEAT counters */
    unsigned char held[NCODES];
} Run;
typedef struct { int code, down, x, y; } Out;
typedef struct { int open, closing_key; long long resume_at; } Chat;

typedef struct {
    Config cfg;
    Run run[MAX_PROFILES][MAX_CHAINS];
    Run spare[MAX_PROFILES][MAX_CHAINS];
    Chat chat[MAX_PROFILES];
    unsigned char phys[NCODES], swallowed[NCODES], refs[NCODES];
    int enabled;
    int fg;                   /* profile of the focused program, or -1 */
    int live;                 /* profile whose chains are running right now, or -1 */
    int panel, panel_profile; /* control panel open, and for which profile */
    int suspended;            /* e.g. while the on-screen list is being moved */
    /* Looks for a T_PIXEL term; fills fx, fy when found. Called with the caller's lock held. */
    int (*sample)(void *ctx, const Term *t, int *fx, int *fy);
    void *sample_ctx;
    Out q[QMAX];
    int qn;
} Engine;

void engine_init(Engine *e);
/* A real key/button event. Returns 1 if it must be hidden from other programs. */
int engine_input(Engine *e, int code, int down, long long now);
void engine_set_profile(Engine *e, int profile, long long now);  /* focus changed */
void engine_set_enabled(Engine *e, int enabled, long long now);
void engine_set_suspended(Engine *e, int suspended, long long now);
void engine_panel_close(Engine *e, long long now);
void engine_chat_resume(Engine *e, int profile, long long now);
void engine_tick(Engine *e, long long now);
void engine_stop_all(Engine *e);
/* Replace the settings. Chains whose behaviour did not change keep running. */
void engine_apply(Engine *e, const Config *c, long long now);
int engine_running(const Engine *e, int profile);

int combo_equal(const Combo *a, const Combo *b);
int combo_uses(const Combo *c, int code);
int generic_modifier(int code);   /* left/right Shift, Ctrl, Alt -> either side */
int target_matches(const char *list, const char *exe);
int config_index(const Config *c, unsigned id);
int config_default_index(const Config *c);
int config_profile_for(const Config *c, const char *exe);
unsigned config_new_id(Config *c);
void profile_init(Config *c, Profile *p, const char *name);
void chain_init(Config *c, Chain *h, const char *name);
void step_init(Step *s, int action);   /* sensible defaults for a new step */
/* Index of the END (or nsteps if missing) for the block opened at pc; *els gets ELSE or -1. */
int step_block_end(const Chain *c, int pc, int *els);
int step_opener(const Chain *c, int pc);   /* block that END/ELSE at pc belongs to, or -1 */
int step_is_opener(int action);
int step_depth(const Chain *c, int pc);    /* nesting depth to indent step pc */
/* out[i] = group number (1, 2, ...) for enabled chains sharing a trigger, else 0. */
void chain_numerals(const Profile *p, int *out);
void roman(int n, char *out, size_t cap);
void config_default(Config *c);
size_t config_write(const Config *c, char *buf, size_t cap);   /* returns size needed */
/* 1 on success. *imported is set when a v0.1/v0.2 file was converted. */
int config_read(Config *c, const char *text, int *imported);
#ifdef __cplusplus
}
#endif
#endif
