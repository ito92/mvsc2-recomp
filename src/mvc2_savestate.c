/*
 * mvc2_savestate.c -- debug savestates with input replay, offline, in a match.
 *
 *   F5  save the state to the slot, and record all four pads from that frame on
 *   F7  load the slot's state; the pads are live again (the recording so far is kept)
 *   F8  replay: load the slot's state and play its recorded pads back, then the pads are live again
 *   F6  next slot (1-4)
 * The launcher menu's DEBUG page has the same (they run when the menu closes). With MVC2_LAB (mvc2_lab.c):
 *   state save|load|replay [slot]
 * A replay compares the six fighters with the recording frame by frame and logs the first frame they differ
 * ("[STATE] replay differs at frame n"): the replay is exact while it logs nothing.
 *
 * The state is the game's memory as a netplay rollback keeps it (mvc2_netplay.c: mvc2_net_state_copy) plus this
 * port's own per-match values (mvc2_teams.c, mvc2_sim.c), taken and put back at the top of the frame loop. The heap
 * (character data, textures) is not in it, so a state belongs to the match it was saved in: it is refused once the
 * fighters are other characters.
 * Each save is also written to data/savestates/slot<n>.state (on Android, under the data folder), and the pads
 * recorded since, when the recording ends, to slot<n>.inputs: for reading offline (another run cannot load them).
 * .state: "MVC2STAT", u32 version 1, u32 game bytes, u32 teams bytes, u32 sim bytes, u32 rng, u32 chars[6], then
 * the bytes. .inputs: "MVC2INP6", u32 frames, then per frame six pad entries (0x34 bytes each: the four raw ones,
 * then players 5 and 6's) and a u64 hash of the six fighters after the frame ("MVC2INPT", before: the four only).
 */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define mkdir_(p) _mkdir(p)
#else
#define mkdir_(p) mkdir(p, 0755)
#endif
#include "mvc2_fighters.h"

extern ptrdiff_t g_xbox_mem_offset;
#define GP(a) ((uint8_t *)g_xbox_mem_offset + (uint32_t)(a))

size_t mvc2_net_state_bytes(void);
void mvc2_net_state_copy(uint8_t *d, uint32_t *rng);
void mvc2_net_state_paste(const uint8_t *s, uint32_t rng);
size_t mvc2_teams_state_bytes(void);
void mvc2_teams_state_copy(uint8_t *d);
void mvc2_teams_state_paste(const uint8_t *s);
size_t mvc2_sim_state_bytes(void);
void mvc2_sim_state_copy(uint8_t *d);
void mvc2_sim_state_paste(const uint8_t *s);
uint32_t mvc2_teams_fight_frames(void);
extern int xbox_FramebufferKeyDown(int vk);
#ifdef _WIN32
static void mvc2_menu_notice(const char *text) { (void)text; }   /* no launcher menu on Windows: stderr only */
#else
void mvc2_menu_notice(const char *text);   /* mvc2_menu_sdl.c */
#endif

#define NSLOT 4
#define RAW_PADS   0x590380u                /* the game's raw pad entries (mvc2_netplay.c RAW_PADS) */
#define RAW_STRIDE 0x34u
#define NPAD 6                              /* the four raw entries, then players 5 and 6 (mvc2_teams_extra_pad) */
#define CHAR_OFF   0x43C                    /* a fighter's character table: which character it is */

typedef struct { uint8_t pad[NPAD][RAW_STRIDE]; uint64_t fighters; } Frame;
uint8_t *mvc2_teams_extra_pad(int i);
static uint8_t *pad_entry(int i) { return i < 4 ? GP(RAW_PADS + RAW_STRIDE * (uint32_t)i) : mvc2_teams_extra_pad(i - 4); }
typedef struct {
    uint8_t *mem;                          /* game memory, then teams, then sim */
    uint32_t rng, chars[6];
    int used;
    Frame *in;                             /* the pads recorded from the save on, and the fighters' hash after each */
    size_t n, cap;
} Slot;

static Slot s_slot[NSLOT];
static int s_cur;                          /* the slot the keys use */
static int s_recording = -1, s_replaying = -1;
static size_t s_pos;                       /* the replay's next frame */
static int s_differs;
static _Atomic int s_pending;              /* 1 save, 2 load, 3 replay (+ slot << 4): run at the frame's top */

static size_t total_bytes(void) { return mvc2_net_state_bytes() + mvc2_teams_state_bytes() + mvc2_sim_state_bytes(); }

static uint64_t fighters_hash(void)
{
    const uint64_t *w = (const uint64_t *)GP(MVC2_FIGHTER_BASE);
    size_t i, k = 6 * MVC2_FIGHTER_STRIDE / 8;
    uint64_t h = 0xCBF29CE484222325ull;
    for (i = 0; i < k; i++) h = (h ^ w[i]) * 0x100000001B3ull;
    return h;
}

static void chars_now(uint32_t c[6])
{
    int i;
    for (i = 0; i < 6; i++) memcpy(&c[i], GP(MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)i + CHAR_OFF), 4);
}

static void say(const char *fmt, int slot)
{
    char b[64];
    snprintf(b, sizeof b, fmt, slot + 1);
    fprintf(stderr, "[STATE] %s\n", b);
    mvc2_menu_notice(b);
}

static void file_path(char *b, size_t n, int k, const char *ext)
{
#ifdef __ANDROID__
    extern const char *mvc2_data_dir(void);
    snprintf(b, n, "%s/savestates", mvc2_data_dir());
#else
    snprintf(b, n, "data/savestates");
#endif
    mkdir_(b);
    snprintf(b + strlen(b), n - strlen(b), "/slot%d.%s", k + 1, ext);
}

static void write_state(int k)
{
    Slot *s = &s_slot[k];
    char path[1024];
    uint32_t h[5] = { 1, (uint32_t)mvc2_net_state_bytes(), (uint32_t)mvc2_teams_state_bytes(),
                      (uint32_t)mvc2_sim_state_bytes(), s->rng };
    FILE *f;
    file_path(path, sizeof path, k, "state");
    if (!(f = fopen(path, "wb"))) { fprintf(stderr, "[STATE] cannot write %s\n", path); return; }
    fwrite("MVC2STAT", 1, 8, f);
    fwrite(h, 4, 5, f);
    fwrite(s->chars, 4, 6, f);
    fwrite(s->mem, 1, total_bytes(), f);
    fclose(f);
    fprintf(stderr, "[STATE] slot %d written to %s\n", k + 1, path);
}

static void write_inputs(int k)
{
    Slot *s = &s_slot[k];
    char path[1024];
    uint32_t n = (uint32_t)s->n;
    FILE *f;
    file_path(path, sizeof path, k, "inputs");
    if (!(f = fopen(path, "wb"))) return;
    fwrite("MVC2INP6", 1, 8, f);
    fwrite(&n, 4, 1, f);
    fwrite(s->in, sizeof *s->in, s->n, f);
    fclose(f);
    fprintf(stderr, "[STATE] slot %d: %u frames of inputs written to %s\n", k + 1, n, path);
}

static void stop_recording(void)
{
    if (s_recording >= 0) write_inputs(s_recording);
    s_recording = -1;
}

static void do_save(int k)
{
    Slot *s = &s_slot[k];
    uint8_t *d;
    if (!mvc2_teams_fight_frames()) { say("NO SAVE OUTSIDE A FIGHT (SLOT %d)", k); return; }
    if (!s->mem && !(s->mem = (uint8_t *)malloc(total_bytes()))) { say("NO MEMORY FOR SLOT %d", k); return; }
    d = s->mem;
    mvc2_net_state_copy(d, &s->rng);
    d += mvc2_net_state_bytes();
    mvc2_teams_state_copy(d);
    d += mvc2_teams_state_bytes();
    mvc2_sim_state_copy(d);
    chars_now(s->chars);
    s->used = 1;
    stop_recording();
    s->n = 0;
    s_recording = k;
    write_state(k);
    s_replaying = -1;
    say("SAVED SLOT %d, RECORDING INPUTS", k);
}

static int do_load(int k)
{
    Slot *s = &s_slot[k];
    uint32_t c[6];
    const uint8_t *p;
    if (!s->used) { say("SLOT %d IS EMPTY", k); return 0; }
    chars_now(c);
    if (!mvc2_teams_fight_frames() || memcmp(c, s->chars, sizeof c)) { say("SLOT %d IS FROM ANOTHER FIGHT", k); return 0; }
    p = s->mem;
    mvc2_net_state_paste(p, s->rng);
    p += mvc2_net_state_bytes();
    mvc2_teams_state_paste(p);
    p += mvc2_teams_state_bytes();
    mvc2_sim_state_paste(p);
    stop_recording();                          /* the recording so far stays: F8 plays it */
    s_replaying = -1;
    return 1;
}

/* F4 (a debug aid): team 1 wins the fight now. Every team 2 fighter's health goes to 0, which the game takes as
 * knocked out; the fight then ends as when the last of them falls. */
static void win_fight(void)
{
    int m;
    if (!mvc2_teams_fight_frames()) { say("NOT IN A FIGHT", 0); return; }
    for (m = 0; m < 3; m++) {
        uint8_t *p = GP(0x5FA2C0u + 0x5C0u * (uint32_t)(m * 2 + 1));
        *(int32_t *)(p + 0x434) = 0;      /* health */
        *(int32_t *)(p + 0x438) = 0;      /* red health */
    }
    fprintf(stderr, "[STATE] team 1 wins the fight (F4)\n");
    say("TEAM 1 WINS", 0);
}

static void run_pending(int v)
{
    int what = v & 15, k = v >> 4;
    extern void mvc2_session_mark(int slot), mvc2_session_action(int what, int slot);
    mvc2_session_action(what, k);              /* in the session recording, so a replay of it does the same */
    if (what == 1) { mvc2_session_mark(k); do_save(k); }
    else if (what == 2) { if (do_load(k)) say("LOADED SLOT %d", k); }
    else if (what == 3 && do_load(k)) {
        s_replaying = k;
        s_pos = 0;
        s_differs = 0;
        fprintf(stderr, "[STATE] replay of slot %d: %zu frames\n", k + 1, s_slot[k].n);
        say("REPLAY SLOT %d", k);
    }
    else if (what == 4) win_fight();
}

/* Asked from the menu (another thread) or the lab: runs at the next frame's top. what: 1 save, 2 load, 3 replay,
 * 4 win the fight. */
void mvc2_savestate_request(int what, int slot)
{
    if (slot < 0 || slot >= NSLOT) slot = s_cur;
    atomic_store(&s_pending, what | (slot << 4));
}
int mvc2_savestate_slot(void) { return s_cur; }
void mvc2_savestate_set_slot(int k) { s_cur = ((k % NSLOT) + NSLOT) % NSLOT; }
int mvc2_savestate_used(int k) { return k >= 0 && k < NSLOT && s_slot[k].used; }

/* The top of the frame loop (mvc2_net_run_frame, offline), where a state is taken and put back. */
void mvc2_savestate_frame_top(void)
{
    static const int vk[4] = { 0x74, 0x75, 0x76, 0x77 };   /* F5 F6 F7 F8 */
    static int down[4], down_f4;
    int i, v;
    for (i = 0; i < 4; i++) {
        int d = xbox_FramebufferKeyDown(vk[i]) != 0;
        if (d && !down[i]) {
            if (i == 1) { s_cur = (s_cur + 1) % NSLOT; say(s_slot[s_cur].used ? "SLOT %d" : "SLOT %d (EMPTY)", s_cur); }
            else mvc2_savestate_request(i == 0 ? 1 : i == 2 ? 2 : 3, s_cur);
        }
        down[i] = d;
    }
    {   /* F4: win the fight (debug) */
        int d = xbox_FramebufferKeyDown(0x73) != 0;
        if (d && !down_f4) mvc2_savestate_request(4, s_cur);
        down_f4 = d;
    }
    { extern void mvc2_session_frame_top(void); mvc2_session_frame_top(); }   /* session recording / replay */
    v = atomic_exchange(&s_pending, 0);
    if (v) run_pending(v);
}

/* The pad poll (mvc2_net_pad_hook, offline), before the teams' routing: the raw entries as the pads gave them. */
void mvc2_savestate_pad(void)
{
    static int last_frames;
    Slot *s;
    int k;
    { extern void mvc2_session_pad(void); mvc2_session_pad(); }   /* session recording / replay: the pads first */
    /* The previous frame's result, for the frame recorded or replayed then. */
    if (s_recording >= 0 && s_slot[s_recording].n) s_slot[s_recording].in[s_slot[s_recording].n - 1].fighters = fighters_hash();
    if (s_replaying >= 0 && s_pos && !s_differs && s_slot[s_replaying].in[s_pos - 1].fighters &&
        s_slot[s_replaying].in[s_pos - 1].fighters != fighters_hash()) {
        s_differs = 1;
        fprintf(stderr, "[STATE] replay differs at frame %zu of %zu\n", s_pos - 1, s_slot[s_replaying].n);
    }
    if (!mvc2_teams_fight_frames() && last_frames) {   /* the fight is over */
        if (s_recording >= 0 || s_replaying >= 0) fprintf(stderr, "[STATE] fight over: recording and replay stop\n");
        stop_recording();
        s_replaying = -1;
    }
    last_frames = mvc2_teams_fight_frames() != 0;
    if ((k = s_replaying) >= 0) {
        s = &s_slot[k];
        if (s_pos < s->n) {
            for (int i = 0; i < NPAD; i++) memcpy(pad_entry(i), s->in[s_pos].pad[i], RAW_STRIDE);
            s_pos++;
            return;
        }
        s_replaying = -1;
        fprintf(stderr, "[STATE] replay of slot %d done%s\n", k + 1, s_differs ? " (it differed)" : ", exact");
        say(s_differs ? "REPLAY %d DONE (DIFFERED)" : "REPLAY %d DONE", k);
    }
    if ((k = s_recording) >= 0) {
        s = &s_slot[k];
        if (s->n == s->cap) {
            size_t cap = s->cap ? s->cap * 2 : 3600;
            Frame *f = (Frame *)realloc(s->in, cap * sizeof *f);
            if (!f) { s_recording = -1; return; }
            s->in = f;
            s->cap = cap;
        }
        for (int i = 0; i < NPAD; i++) memcpy(s->in[s->n].pad[i], pad_entry(i), RAW_STRIDE);
        s->in[s->n].fighters = 0;
        s->n++;
    }
}
