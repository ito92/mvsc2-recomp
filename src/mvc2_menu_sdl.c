/*
 * The launcher menu on macOS and Android: hold Start (any controller, or Enter on the keyboard, which is also the
 * touch overlay's START) for a second and it opens over the game, which is paused under it. The Windows build has its
 * own, larger F1 menu (mvc2_overlay.c); this one is drawn into the toolkit's SDL window (fb_present_sdl.c's overlay
 * and event hooks, toolkit patch 0046) and is worked entirely with a controller or the keys:
 *
 *   Up/Down (d-pad, left stick, arrow keys)   choose a line
 *   Left/Right                                change its setting
 *   A, Enter, Z, Space                        change / choose
 *   B, Back, Esc, X, Backspace                close
 *
 * Every controller works it, and every connected one is listed (the toolkit opens them as they are plugged in, up to
 * four, and gives a joystick SDL has no mapping for the common layout). The touch overlay's buttons are keys, so they
 * work it too.
 *
 * Settings, saved when the menu closes in data/launcher.ini (resolution=, target_fps=, frameskip=, team1=, team2=,
 * pad_per_fighter=) and read at start:
 *  - Resolution: the GPU back end's render resolution, 100, 75, 50 or 25% of the game's 640x480 (gpu_backend_gl.c),
 *    for a device that is short of GPU time; the window stretches the picture to fit. Applies when the menu closes.
 *  - Target FPS: render up to the selected number of frames per 60 game updates, dropping more when late.
 *    Frame skip is a shortcut for 60 (auto), 30, 20 and 15 FPS. The toolkit applies the cadence at flip boundaries,
 *    independently of rollback's draw skip. Disabled during netplay.
 *  - Team 1 / Team 2 fighters: 3, 2 or 1 a side (3v3, 2v3, 1v1...), from the next fight; and Controllers: one per team
 *    as always, or one per fighter (team 1 on controllers 1 and 2, team 2 on 3 and 4). Both in mvc2_teams.c.
 * MVC2_RESOLUTION, MVC2_FRAMESKIP and MVC2_TARGET_FPS (environment, or env.txt on Android) override the file.
 *
 * While the menu is up the game reads every pad as neutral (xbox_input_block) and stays so after it closes until the
 * buttons are let go; Start reaches the game on release when it was tapped (xbox_input_start_hold_ms), so holding it
 * does not also open the game's pause menu. In a netplay session the game is not paused, as on Windows.
 */
#if !defined(_WIN32)
#include <SDL.h>
#ifdef __ANDROID__
#include <jni.h>
#endif
#include <stdint.h>
#include <stdatomic.h>
#include <time.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define HOLD_MS 1000u

extern volatile int xbox_input_block, xbox_input_start_hold_ms, xbox_apu_hold, xbox_nv2a_skip_draws;
extern int xbox_nv2a_skip_frame;
extern int (*xbox_fbsdl_event_hook)(const SDL_Event *ev);
extern int (*xbox_fbsdl_overlay_hook)(SDL_Renderer *ren, SDL_Window *win);
void mvc2_savestate_request(int what, int slot);   /* mvc2_savestate.c */
int mvc2_savestate_slot(void);
void mvc2_savestate_set_slot(int k);
int mvc2_savestate_used(int k);
extern void (*xbox_nv2a_frame_hook)(void);
extern int  xbox_InputPadCount(void);
extern void xbox_InputPadName(int port, char *out, size_t n);
extern void mvc2_render_percent(int pct);
extern void mvc2_gpu_vsh_set(int on);
extern int  mvc2_net_session(void);
extern int  mvc2_net_offline(void);
extern uint64_t xbox_HostNowNs(void);

static volatile int s_open, s_paused;
static const int k_skip_fps[] = { 60, 30, 20, 15 };
static int s_target_fps = 60;                /* menu selection, in frames per 60 game frames */
static _Atomic int s_active_fps = 60;        /* published to the executor on resume */
static const int k_pcts[] = { 100, 75, 50, 25 };
static int s_res;                            /* index into k_pcts */
/* GPU vertex programs by default everywhere: since their constants go up in a uniform-buffer ring with many sets a
 * draw (gpu_backend_gl.c), a fight on a Galaxy A53 holds 60 fps against 54 with the CPU interpreter (December 2026).
 * Before that, one draw per set of constants made them slower on phones, and the Android default was the CPU. */
static int s_gpu_vsh = 1;
static int s_sel;
static int s_unblock;                        /* closed: pads neutral until the buttons are let go */
static int s_start_held;                     /* Start is down (since s_start_t) */
static uint32_t s_start_t;
static int s_start_armed = 1;                /* Start went up since the menu opened or closed */
static int s_axis_x, s_axis_y;               /* left stick past the threshold: -1, 0, 1 */
static uint32_t s_axis_next;                 /* stick held: when it repeats */
static _Atomic uint32_t s_game_flips, s_game_updates, s_rendered_flips;
static _Atomic int s_late, s_pace_reset;

/* The menu's lines, on three pages: the main one, PLAYER INPUTS and DEBUG. */
enum { ITEM_SCALE, ITEM_FSKIP, ITEM_TEAM1, ITEM_TEAM2, ITEM_CONTROLS, ITEM_FIGHTERS, ITEM_PASSIST, ITEM_PTAG, ITEM_INPUTS,
       ITEM_DEBUG, ITEM_RESUME, ITEM_P1, ITEM_P2, ITEM_P3, ITEM_P4, ITEM_UNLOCK, ITEM_GAMEDIR, ITEM_BACK,
       ITEM_F11, ITEM_F12, ITEM_F13, ITEM_F21, ITEM_F22, ITEM_F23, ITEM_TARGET, ITEM_QUIT, ITEM_VSH, ITEM_SIM,
       ITEM_SSLOT, ITEM_SSAVE, ITEM_SLOAD, ITEM_SREPLAY, ITEM_RECORD, ITEM_P5, ITEM_P6, ITEM_RANDOM, ITEM_MASSIST, ITEM_DESP, ITEM_RPLAYERS, ITEM_COUNT };
#define NPLAYERS 6                                /* the toolkit's player ports (xinput_device.c): 4 the game reads, 2 more */
/* The player a PLAYER n line is for, 0-5, or -1. */
static int player_item(int it) { return it >= ITEM_P1 && it <= ITEM_P4 ? it - ITEM_P1 : it == ITEM_P5 ? 4 : it == ITEM_P6 ? 5 : -1; }
enum { PAGE_MAIN, PAGE_INPUTS, PAGE_DEBUG, PAGE_FIGHTERS };
static const int k_page_main[] = { ITEM_SCALE, ITEM_FSKIP, ITEM_TARGET, ITEM_TEAM1, ITEM_TEAM2, ITEM_CONTROLS, ITEM_FIGHTERS,
                                   ITEM_SIM, ITEM_DESP, ITEM_RPLAYERS, ITEM_PASSIST, ITEM_PTAG, ITEM_INPUTS, ITEM_DEBUG, ITEM_RESUME, ITEM_QUIT };
static const int k_page_inputs[] = { ITEM_P1, ITEM_P2, ITEM_P3, ITEM_P4, ITEM_P5, ITEM_P6, ITEM_BACK };
static const int k_page_fighters[] = { ITEM_F11, ITEM_F12, ITEM_F13, ITEM_F21, ITEM_F22, ITEM_F23, ITEM_BACK };
#ifdef __ANDROID__
static const int k_page_debug[] = { ITEM_UNLOCK, ITEM_RANDOM, ITEM_VSH, ITEM_SSLOT, ITEM_SSAVE, ITEM_SLOAD, ITEM_SREPLAY,
                                     ITEM_RECORD, ITEM_MASSIST, ITEM_GAMEDIR, ITEM_BACK };
#elif defined(__APPLE__)
static const int k_page_debug[] = { ITEM_UNLOCK, ITEM_RANDOM, ITEM_VSH, ITEM_SSLOT, ITEM_SSAVE, ITEM_SLOAD, ITEM_SREPLAY,
                                     ITEM_RECORD, ITEM_MASSIST, ITEM_BACK };
#else
static const int k_page_debug[] = { ITEM_UNLOCK, ITEM_RANDOM, ITEM_MASSIST, ITEM_BACK };
#endif
static int s_gamedir_forgotten;
static int s_record = 1;                      /* record_sessions= (mvc2_session.c reads it at the start) */
int mvc2_sim_setting(void);

/* Android: the activity forgets the game folder, and the next start asks for it again (MvC2Activity.java). */
static void forget_game_folder(void)
{
#ifdef __ANDROID__
    JNIEnv *env = (JNIEnv *)SDL_AndroidGetJNIEnv();
    jobject act = (jobject)SDL_AndroidGetActivity();
    jclass cls = act ? (*env)->GetObjectClass(env, act) : NULL;
    jmethodID m = cls ? (*env)->GetStaticMethodID(env, cls, "forgetGameFolder", "()V") : NULL;
    if (m) { (*env)->CallStaticVoidMethod(env, cls, m); s_gamedir_forgotten = 1; }
    if (cls) (*env)->DeleteLocalRef(env, cls);
    if (act) (*env)->DeleteLocalRef(env, act);
#endif
}
static const struct { const int *items; int n; const char *title; } k_pages[] = {
    { k_page_main, (int)(sizeof k_page_main / sizeof k_page_main[0]), "GAME PAUSED" },
    { k_page_inputs, (int)(sizeof k_page_inputs / sizeof k_page_inputs[0]), "PLAYER INPUTS" },
    { k_page_debug, (int)(sizeof k_page_debug / sizeof k_page_debug[0]), "DEBUG" },
    { k_page_fighters, (int)(sizeof k_page_fighters / sizeof k_page_fighters[0]), "FIGHTER PLAYERS" },
};
static int s_ret_sel;                          /* the main page's line a page was opened from */

/* Who plays each fighter with a controller per fighter (mvc2_teams.c): -1 auto, else player 0-3. */
extern void mvc2_teams_set_fighter_player(int sd, int m, int player);
extern int  mvc2_teams_fighter_player(int sd, int m);
extern int  mvc2_teams_auto_player(int sd, int m);
static int s_page;
static int s_bind_port = -1;
#define CUR (k_pages[s_page].items[s_sel])

/* The partners' buttons (mvc2_teams.c) and "unlock everything" (mvc2_unlocks.c). */
extern int  mvc2_teams_button_count(void);
extern const char *mvc2_teams_button_name(int i);
extern int  mvc2_teams_partner_button(int which);
extern void mvc2_teams_set_partner_button(int which, int i);
extern int  mvc2_unlocks_active(void);
extern void mvc2_unlocks_live(int on);

/* Where each player's input comes from (the toolkit's xinput_device.c): -1 auto (controller n plays player n, the
 * keyboard player 1), 0 nobody, 1 the keyboard (and the touch buttons, which are keys), 2-7 controller 1-6 in the
 * order listed. Players 5 and 6 are read by mvc2_teams.c: the game has four controllers. */
extern volatile int xbox_input_assign[NPLAYERS];
extern int  mvc2_mugen_assist_rec(void);    /* mvc2_mugen.c: DEBUG > MUGEN ASSIST REC, the armed type (-1 none) */
extern void mvc2_mugen_assist_rec_set(int t);
extern const char *mvc2_mugen_assist_rec_info(int t);
extern int  mvc2_random_teams(void);        /* mvc2_bot.c: DEBUG > RANDOM CHARACTERS */
extern void mvc2_random_teams_set(int on);
int  mvc2_sim_on(void);           /* mvc2_sim.c */
void mvc2_sim_set(int on);
void mvc2_desperation_set(int on);
void mvc2_teams_set_random_players(int on);
int mvc2_teams_random_players(void);
int mvc2_desperation_setting(void), mvc2_desperation_on(void);
extern int xbox_InputBindPad(int port, SDL_JoystickID id);
extern void xbox_InputSetBinding(int port, const char *identity);
extern void xbox_InputGetBinding(int port, char *out, size_t n);
static const int k_assign_cycle[] = { -1, 1, 2, 3, 4, 5, 6, 7, 0 };
#define NASSIGN ((int)(sizeof k_assign_cycle / sizeof k_assign_cycle[0]))

/* Fighters per team and a controller per fighter: mvc2_teams.c */
extern void mvc2_teams_set_size(int team1, int team2);
extern void mvc2_teams_get_size(int *team1, int *team2);
extern void mvc2_teams_set_per_fighter(int on);
extern int  mvc2_teams_per_fighter(void);

/* ---- settings ------------------------------------------------------------------------------------------------------ */

static int skip_index(void)
{
    for (int i = 0; i < 4; ++i)
        if (s_target_fps == k_skip_fps[i]) return i;
    return -1;
}

static int valid_target(int fps) { return fps >= 1 && fps <= 60; }

static const char *ini_path(void)
{
#ifdef __ANDROID__
    extern const char *mvc2_data_dir(void);
    static char path[1024];
    snprintf(path, sizeof path, "%s/launcher.ini", mvc2_data_dir());
    return path;
#else
    return "data/launcher.ini";
#endif
}

static void save_settings(void)
{
    FILE *f;
#ifndef __ANDROID__
    mkdir("data", 0755);
#endif
    f = fopen(ini_path(), "w");
    if (!f) { fprintf(stderr, "[MENU] cannot write %s\n", ini_path()); return; }
    {
        int t1, t2;
        mvc2_teams_get_size(&t1, &t2);
        int skip = skip_index();
        fprintf(f, "resolution=%d\nframeskip=%d\ntarget_fps=%d\nvertex_shaders=%d\nteam1=%d\nteam2=%d\npad_per_fighter=%d\n", k_pcts[s_res],
                skip < 0 ? 0 : skip, s_target_fps, s_gpu_vsh, t1, t2,
                mvc2_teams_per_fighter());
        for (int i = 0; i < NPLAYERS; ++i) fprintf(f, "input%d=%d\n", i + 1, xbox_input_assign[i]);
        for (int i = 0; i < NPLAYERS; ++i) {
            char identity[112];
            xbox_InputGetBinding(i, identity, sizeof identity);
            if (identity[0]) fprintf(f, "binding%d=%s\n", i + 1, identity);
        }
        fprintf(f, "fighter_players=%d,%d,%d,%d,%d,%d\n", mvc2_teams_fighter_player(0, 0), mvc2_teams_fighter_player(0, 1),
                mvc2_teams_fighter_player(0, 2), mvc2_teams_fighter_player(1, 0), mvc2_teams_fighter_player(1, 1),
                mvc2_teams_fighter_player(1, 2));
        fprintf(f, "simultaneous=%d\n", mvc2_sim_setting());
        fprintf(f, "desperation=%d\n", mvc2_desperation_setting());
        fprintf(f, "random_player_teams=%d\n", mvc2_teams_random_players());
        fprintf(f, "record_sessions=%d\n", s_record);
        fprintf(f, "partner_assist=%s\npartner_tag=%s\n", mvc2_teams_button_name(mvc2_teams_partner_button(0)),
                mvc2_teams_button_name(mvc2_teams_partner_button(1)));
    }
    fclose(f);
}

/* The nearest of 100/75/50/25 at or above pct; 100 for anything else. */
static int res_index(int pct)
{
    int i;
    for (i = 3; i > 0; i--) if (pct > 0 && pct <= k_pcts[i]) return i;
    return 0;
}

static void load_settings(void)
{
    FILE *f = fopen(ini_path(), "r");
    char line[160], bindings[NPLAYERS][112] = {{0}};
    const char *e;
    int t1 = 3, t2 = 3, pf = 0, skip = 0, target = 0;
    while (f && fgets(line, sizeof line, f)) {
        if (!strncmp(line, "resolution=", 11)) s_res = res_index(atoi(line + 11));
        else if (!strncmp(line, "frameskip=", 10)) skip = atoi(line + 10);
        else if (!strncmp(line, "target_fps=", 11)) target = atoi(line + 11);
        else if (!strncmp(line, "vertex_shaders=", 15)) s_gpu_vsh = atoi(line + 15) != 0;
        else if (!strncmp(line, "team1=", 6)) t1 = atoi(line + 6);
        else if (!strncmp(line, "team2=", 6)) t2 = atoi(line + 6);
        else if (!strncmp(line, "pad_per_fighter=", 16)) pf = atoi(line + 16);
        else if (!strncmp(line, "record_sessions=", 16)) s_record = atoi(line + 16) != 0;   /* read by mvc2_session.c */
        else if (!strncmp(line, "simultaneous=", 13)) mvc2_sim_set(atoi(line + 13) != 0);   /* MVC2_SIM overrides (mvc2_sim.c) */
        else if (!strncmp(line, "random_player_teams=", 20)) mvc2_teams_set_random_players(atoi(line + 20) != 0);
        else if (!strncmp(line, "desperation=", 12)) mvc2_desperation_set(atoi(line + 12) != 0);   /* MVC2_DESPERATION overrides */
        else if (!strncmp(line, "fighter_players=", 16)) {
            char *q = line + 16;
            int i;
            for (i = 0; i < 6 && *q; i++) {
                mvc2_teams_set_fighter_player(i / 3, i % 3, (int)strtol(q, &q, 10));
                if (*q == ',') q++;
            }
        }
        else if (!strncmp(line, "partner_assist=", 15) || !strncmp(line, "partner_tag=", 12)) {
            int which = line[8] == 't', i;
            char *v = strchr(line, '=') + 1, *end = v + strlen(v);
            while (end > v && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ')) *--end = 0;
            for (i = 0; i < mvc2_teams_button_count(); i++)
                if (!strcmp(v, mvc2_teams_button_name(i))) mvc2_teams_set_partner_button(which, i);
        }
        else if (!strncmp(line, "input", 5) && line[5] >= '1' && line[5] < '1' + NPLAYERS && line[6] == '=') {
            int v = atoi(line + 7);
            xbox_input_assign[line[5] - '1'] = v >= -1 && v <= 1 + NPLAYERS ? v : -1;
        }
        else if (!strncmp(line, "binding", 7) && line[7] >= '1' && line[7] < '1' + NPLAYERS && line[8] == '=') {
            char *v = line + 9;
            v[strcspn(v, "\r\n")] = 0;
            snprintf(bindings[line[7] - '1'], sizeof bindings[0], "%s", v);
        }
    }
    for (int i = 0; i < NPLAYERS; ++i)
        if (bindings[i][0]) xbox_InputSetBinding(i, bindings[i]);
    mvc2_teams_set_size(t1, t2);           /* MVC2_TEAM_SIZE and MVC2_PAD_PER_FIGHTER override these (mvc2_teams.c) */
    mvc2_teams_set_per_fighter(pf);
    if (f) fclose(f);
    if ((e = getenv("MVC2_RESOLUTION")) != NULL) s_res = res_index(atoi(e));
    s_target_fps = valid_target(target) ? target : k_skip_fps[skip >= 0 && skip <= 3 ? skip : 0];
    if ((e = getenv("MVC2_FRAMESKIP")) != NULL) {
        skip = atoi(e);
        s_target_fps = k_skip_fps[skip >= 0 && skip <= 3 ? skip : 0];
    }
    if ((e = getenv("MVC2_TARGET_FPS")) != NULL && valid_target(atoi(e))) s_target_fps = atoi(e);
    if ((e = getenv("MVC2_GPU_VSH")) != NULL) s_gpu_vsh = e[0] != '0';
    if ((e = getenv("MVC2_INPUTS")) != NULL)   /* tests: "1,1,-1": players 1-6's inputs as input1= etc. (not saved) */
        for (int i = 0; i < NPLAYERS && *e; ++i) {
            int v = atoi(e);
            xbox_input_assign[i] = v >= -1 && v <= 1 + NPLAYERS ? v : -1;
            e = strchr(e, ',');
            if (!e) break;
            e++;
        }
}

/* ---- offline game clock (game thread) ------------------------------------------------------------------------------ */

/* One original game update per 1/60 second. A missed deadline leaves time debt, rather than waiting an entire
 * extra video interval. This clock touches only the main offline loop: the emulated display, audio and DPCs keep
 * receiving real 60 Hz vblanks. After a long load, discard all but a few frames of debt to avoid a large burst. */
int mvc2_menu_frame_begin(void)
{
    static uint64_t start, count;
    static int last_reset, enabled = -1;
    uint64_t now, due;
    int reset;
    if (enabled < 0) {
        const char *e = getenv("MVC2_REALTIME");
        enabled = !(e && e[0] == '0') && !getenv("RECOMP_VBLANK_HZ") && !getenv("MVC2_NET_TURBO");
    }
    while (s_open && s_paused) SDL_Delay(5);
    if (!enabled) return 0;
    { extern int mvc2_fast_now(void); if (mvc2_fast_now()) return 0; }   /* a replay fast forwarding */

    now = xbox_HostNowNs();
    reset = atomic_load(&s_pace_reset);
    if (!start || reset != last_reset) {
        start = now;
        count = 0;
        last_reset = reset;
    }
    due = start + count * 1000000000ull / 60;
    if (now > due + 250000000ull) {
        start = now - 100000000ull;
        count = 0;
        due = start;
    }
    ++count;
    while (now < due) {
        uint64_t left = due - now;
        struct timespec delay = { (time_t)(left / 1000000000ull), (long)(left % 1000000000ull) };
        if (nanosleep(&delay, NULL) != 0 && errno != EINTR) break;
        now = xbox_HostNowNs();
    }
    atomic_store(&s_late, now > due + 16666667ull);
    return 1;
}

void mvc2_menu_frame_end(void) { atomic_fetch_add(&s_game_updates, 1); }

/* ---- frame skip and the frame count (the pushbuffer thread, at every flip) ----------------------------------------- */

static void frame_hook(void)
{
    static int phase, previous, since_render;
    int target = mvc2_net_session() ? 60 : atomic_load(&s_active_fps);
    atomic_fetch_add(&s_game_flips, 1);
    if (!xbox_nv2a_skip_draws && !xbox_nv2a_skip_frame) {
        atomic_fetch_add(&s_rendered_flips, 1);
        since_render = 0;
    } else if (since_render < 120) ++since_render;

    if (previous != target) { previous = target; phase = 0; }
    phase += target;
    xbox_nv2a_skip_frame = phase < 60;
    if (!xbox_nv2a_skip_frame) {
        int max_gap = (120 + target - 1) / target;
        if (max_gap < 4) max_gap = 4;
        phase -= 60;
        /* On a missed update deadline, drop a scheduled render to give simulation time back. Keep
         * showing periodic frames even if the hardware cannot quite sustain the original game speed. */
        if (mvc2_net_offline() && atomic_load(&s_late) && since_render + 1 < max_gap)
            xbox_nv2a_skip_frame = 1;
    }
}

/* Offline updates and rendered frames for the FPS counter (main.c). Netplay reports flips. */
uint32_t mvc2_game_flips(void)
{
    return mvc2_net_offline() ? atomic_load(&s_game_updates) : atomic_load(&s_game_flips);
}
uint32_t mvc2_rendered_flips(void) { return atomic_load(&s_rendered_flips); }

/* ---- open, close, and the pause -------------------------------------------------------------------------------- */

static void open_menu(void)
{
    if (s_open) return;
    s_sel = 0;
    s_page = PAGE_MAIN;
    s_bind_port = -1;
    s_paused = !mvc2_net_session();
    if (s_paused) xbox_apu_hold = 1;
    xbox_input_block = 1;
    s_unblock = 0;
    s_start_armed = 0;                       /* the Start that opened it is still down */
    s_open = 1;
    fprintf(stderr, "[MENU] open\n");
}

static void close_menu(void)
{
    if (!s_open) return;
    s_open = 0;
    s_bind_port = -1;
    if (s_paused) xbox_apu_hold = 0;
    s_paused = 0;
    s_unblock = 1;
    s_start_armed = 0;
    s_start_held = 0;
    save_settings();
    mvc2_render_percent(k_pcts[s_res]);
    mvc2_gpu_vsh_set(s_gpu_vsh);
    atomic_store(&s_active_fps, s_target_fps);
    atomic_fetch_add(&s_pace_reset, 1);
    {
        int t1, t2;
        mvc2_teams_get_size(&t1, &t2);
        fprintf(stderr, "[MENU] closed: resolution %d%%, target FPS %d, teams %dv%d, %s (partner assist %s, tag %s), "
                "unlock all %s\n", k_pcts[s_res], s_target_fps, t1, t2,
                mvc2_teams_per_fighter() ? "a controller per fighter" : "a controller per team",
                mvc2_teams_button_name(mvc2_teams_partner_button(0)), mvc2_teams_button_name(mvc2_teams_partner_button(1)),
                mvc2_unlocks_active() ? "on" : "off");
    }
}

/* The pushbuffer thread, at the end of every drawn flip: the game waits here while the menu is up. */
void mvc2_overlay_flip_wait(void)
{
    while (s_open && s_paused) SDL_Delay(5);
}

/* The game is paused while the menu is up, so no new frame then is not a freeze. */
int mvc2_overlay_active(void) { return s_open && s_paused; }

/* ---- input ----------------------------------------------------------------------------------------------------- */

static void change(int dir)
{
    int it = CUR;
    if (it == ITEM_SCALE) s_res = (s_res + dir + 4) % 4;
    else if (it == ITEM_FSKIP && !mvc2_net_session()) {
        int skip = skip_index();
        if (skip < 0) skip = dir > 0 ? 0 : 1;
        s_target_fps = k_skip_fps[(skip + dir + 4) % 4];
    } else if (it == ITEM_TARGET && !mvc2_net_session()) {
        int fps = s_target_fps + dir;
        if (valid_target(fps)) s_target_fps = fps;
    }
    else if (it == ITEM_TEAM1 || it == ITEM_TEAM2) {
        int t[2];
        mvc2_teams_get_size(&t[0], &t[1]);
        t[it - ITEM_TEAM1] = (t[it - ITEM_TEAM1] - 1 + dir + 3) % 3 + 1;
        mvc2_teams_set_size(t[0], t[1]);
    } else if (it == ITEM_CONTROLS) mvc2_teams_set_per_fighter(!mvc2_teams_per_fighter());
    else if (it == ITEM_SIM) mvc2_sim_set(!mvc2_sim_on());
    else if (it == ITEM_DESP) mvc2_desperation_set(!mvc2_desperation_setting());
    else if (it == ITEM_RPLAYERS) mvc2_teams_set_random_players(!mvc2_teams_random_players());
    else if (it == ITEM_SSLOT) mvc2_savestate_set_slot(mvc2_savestate_slot() + dir);
    else if (it == ITEM_RECORD) s_record = !s_record;
    else if (it == ITEM_PASSIST || it == ITEM_PTAG) {
        int which = it == ITEM_PTAG, n = mvc2_teams_button_count();
        int i = (mvc2_teams_partner_button(which) + dir + n) % n;
        if (i == mvc2_teams_partner_button(!which)) i = (i + dir + n) % n;   /* the other's: step past it */
        mvc2_teams_set_partner_button(which, i);
    } else if (player_item(it) >= 0) {
        int port = player_item(it), k = 0;
        while (k < NASSIGN && k_assign_cycle[k] != xbox_input_assign[port]) k++;
        xbox_InputSetBinding(port, "");
        xbox_input_assign[port] = k_assign_cycle[((k < NASSIGN ? k : 0) + dir + NASSIGN) % NASSIGN];
    } else if (it >= ITEM_F11 && it <= ITEM_F23) {
        int k = it - ITEM_F11, v = mvc2_teams_fighter_player(k / 3, k % 3);   /* -1 auto, 0-5 */
        mvc2_teams_set_fighter_player(k / 3, k % 3, (v + 1 + dir + NPLAYERS + 1) % (NPLAYERS + 1) - 1);
    } else if (it == ITEM_UNLOCK) mvc2_unlocks_live(!mvc2_unlocks_active());
    else if (it == ITEM_RANDOM) mvc2_random_teams_set(!mvc2_random_teams());
    else if (it == ITEM_MASSIST) mvc2_mugen_assist_rec_set((mvc2_mugen_assist_rec() + 1 + dir + 4) % 4 - 1);
    else if (it == ITEM_VSH) s_gpu_vsh = !s_gpu_vsh;
    else if (it == ITEM_GAMEDIR && !s_gamedir_forgotten) forget_game_folder();
}

static void move(int dir) { s_sel = (s_sel + dir + k_pages[s_page].n) % k_pages[s_page].n; }

static void go_page(int page, int sel) { s_page = page; s_sel = sel; fprintf(stderr, "[MENU] page: %s\n", k_pages[page].title); }

/* B, Esc: back to the main page (on the line the page was opened from), or close from it. */
static void go_back(void)
{
    if (s_bind_port >= 0) s_bind_port = -1;
    else if (s_page != PAGE_MAIN) go_page(PAGE_MAIN, s_ret_sel);
    else close_menu();
}

static void confirm(void)
{
    int it = CUR;
    if (it == ITEM_RESUME) close_menu();
    else if (it >= ITEM_SSAVE && it <= ITEM_SREPLAY) {   /* at the game's next frame: when the menu has closed */
        mvc2_savestate_request(it - ITEM_SSAVE + 1, -1);
        close_menu();
    }
    else if (it == ITEM_QUIT) {
        SDL_Event ev;
        SDL_zero(ev);
        ev.type = SDL_QUIT;
        save_settings();
        if (SDL_PushEvent(&ev) == 1) fprintf(stderr, "[MENU] quit\n");
    }
    else if (player_item(it) >= 0) {
        s_bind_port = player_item(it);
        s_axis_x = s_axis_y = 0;
    }
    else if (it == ITEM_INPUTS) { s_ret_sel = s_sel; go_page(PAGE_INPUTS, 0); }
    else if (it == ITEM_DEBUG) { s_ret_sel = s_sel; go_page(PAGE_DEBUG, 0); }
    else if (it == ITEM_FIGHTERS) { s_ret_sel = s_sel; go_page(PAGE_FIGHTERS, 0); }
    else if (it == ITEM_BACK) go_back();
    else if (it == ITEM_TARGET && !mvc2_net_session()) {
        int skip = skip_index();
        s_target_fps = k_skip_fps[(skip + 1) % 4];
    }
    else change(1);
}

static int any_button_down(void)
{
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    int j;
    if (k[SDL_SCANCODE_RETURN] || k[SDL_SCANCODE_ESCAPE] || k[SDL_SCANCODE_Z] || k[SDL_SCANCODE_X]
            || k[SDL_SCANCODE_SPACE] || k[SDL_SCANCODE_BACKSPACE] || k[SDL_SCANCODE_KP_ENTER])
        return 1;
    for (j = 0; j < SDL_NumJoysticks(); j++) {
        SDL_GameController *c = SDL_GameControllerFromInstanceID(SDL_JoystickGetDeviceInstanceID(j));
        if (c && (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_A) || SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_B)
                  || SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_START)
                  || SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_BACK)))
            return 1;
    }
    return 0;
}

/* Start on a controller, or Enter while the menu is closed. In the menu Start does nothing: let go, the game would
 * take it as a press (xbox_input_start_hold_ms) once the menu had closed. */
static void start_event(int down)
{
    if (down) {
        if (!s_open && s_start_armed && !s_start_held) { s_start_held = 1; s_start_t = SDL_GetTicks(); }
    } else {
        if (s_start_held && !s_open && SDL_GetTicks() - s_start_t >= HOLD_MS) open_menu();
        s_start_held = 0;
        s_start_armed = 1;
    }
}

static int event_hook(const SDL_Event *ev)
{
    if (s_bind_port >= 0) {
        if (ev->type == SDL_CONTROLLERBUTTONDOWN) {
            if (ev->cbutton.button == SDL_CONTROLLER_BUTTON_BACK) s_bind_port = -1;
            else {
                int slot = xbox_InputBindPad(s_bind_port, ev->cbutton.which);
                if (slot >= 0) {
                    fprintf(stderr, "[MENU] bound gamepad %d to player %d\n", slot + 1, s_bind_port + 1);
                    s_bind_port = -1;
                }
            }
        } else if (ev->type == SDL_KEYDOWN && (ev->key.keysym.sym == SDLK_ESCAPE || ev->key.keysym.sym == SDLK_x
                  || ev->key.keysym.sym == SDLK_BACKSPACE || ev->key.keysym.sym == SDLK_AC_BACK)) s_bind_port = -1;
        return 1;
    }
    switch (ev->type) {
    case SDL_KEYDOWN:
    case SDL_KEYUP: {
        SDL_Keycode k = ev->key.keysym.sym;
        int down = ev->type == SDL_KEYDOWN;
        if (k == SDLK_RETURN || k == SDLK_KP_ENTER) {
            /* Closed: the game's Start key, held to open the menu. Open: OK, once it has been let go after opening. */
            if (!ev->key.repeat) {
                if (!s_open) start_event(down);
                else if (!down) { s_start_armed = 1; s_start_held = 0; }
                else if (s_start_armed) confirm();
            }
            return 1;
        }
        if (!s_open || !down) return s_open;
        switch (k) {
        case SDLK_UP: move(-1); break;
        case SDLK_DOWN: move(1); break;
        case SDLK_LEFT: change(-1); break;
        case SDLK_RIGHT: change(1); break;
        case SDLK_z: case SDLK_SPACE: if (!ev->key.repeat) confirm(); break;
        case SDLK_ESCAPE: case SDLK_x: case SDLK_BACKSPACE: case SDLK_AC_BACK: if (!ev->key.repeat) go_back(); break;
        default: break;
        }
        return 1;
    }
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP: {
        int down = ev->type == SDL_CONTROLLERBUTTONDOWN;
        if (ev->cbutton.button == SDL_CONTROLLER_BUTTON_START) { start_event(down); return s_open; }
        if (!s_open || !down) return s_open;
        switch (ev->cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: move(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: move(1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: change(-1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: change(1); break;
        case SDL_CONTROLLER_BUTTON_A: confirm(); break;
        case SDL_CONTROLLER_BUTTON_B: case SDL_CONTROLLER_BUTTON_BACK: go_back(); break;
        default: break;
        }
        return 1;
    }
    case SDL_CONTROLLERAXISMOTION: {
        int v = ev->caxis.value, d = v > 20000 ? 1 : v < -20000 ? -1 : 0;
        if (!s_open) return 0;
        if (ev->caxis.axis == SDL_CONTROLLER_AXIS_LEFTY && d != s_axis_y) {
            s_axis_y = d;
            if (d) { move(d); s_axis_next = SDL_GetTicks() + 400; }
        } else if (ev->caxis.axis == SDL_CONTROLLER_AXIS_LEFTX && d != s_axis_x) {
            s_axis_x = d;
            if (d) { change(d); s_axis_next = SDL_GetTicks() + 400; }
        }
        return 1;
    }
    default:
        return 0;
    }
}

/* ---- drawing: a 5x7 font of the characters the menu uses ------------------------------------------------------- */

static const struct { char c; const char *rows[7]; } k_font[] = {
    {'A', {" ### ", "#   #", "#   #", "#####", "#   #", "#   #", "#   #"}},
    {'B', {"#### ", "#   #", "#   #", "#### ", "#   #", "#   #", "#### "}},
    {'C', {" ### ", "#   #", "#    ", "#    ", "#    ", "#   #", " ### "}},
    {'D', {"#### ", "#   #", "#   #", "#   #", "#   #", "#   #", "#### "}},
    {'E', {"#####", "#    ", "#    ", "#### ", "#    ", "#    ", "#####"}},
    {'F', {"#####", "#    ", "#    ", "#### ", "#    ", "#    ", "#    "}},
    {'G', {" ### ", "#   #", "#    ", "# ###", "#   #", "#   #", " ####"}},
    {'H', {"#   #", "#   #", "#   #", "#####", "#   #", "#   #", "#   #"}},
    {'I', {" ### ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", " ### "}},
    {'J', {"  ###", "   # ", "   # ", "   # ", "   # ", "#  # ", " ##  "}},
    {'K', {"#   #", "#  # ", "# #  ", "##   ", "# #  ", "#  # ", "#   #"}},
    {'L', {"#    ", "#    ", "#    ", "#    ", "#    ", "#    ", "#####"}},
    {'M', {"#   #", "## ##", "# # #", "# # #", "#   #", "#   #", "#   #"}},
    {'N', {"#   #", "#   #", "##  #", "# # #", "#  ##", "#   #", "#   #"}},
    {'O', {" ### ", "#   #", "#   #", "#   #", "#   #", "#   #", " ### "}},
    {'P', {"#### ", "#   #", "#   #", "#### ", "#    ", "#    ", "#    "}},
    {'Q', {" ### ", "#   #", "#   #", "#   #", "# # #", "#  # ", " ## #"}},
    {'R', {"#### ", "#   #", "#   #", "#### ", "# #  ", "#  # ", "#   #"}},
    {'S', {" ####", "#    ", "#    ", " ### ", "    #", "    #", "#### "}},
    {'T', {"#####", "  #  ", "  #  ", "  #  ", "  #  ", "  #  ", "  #  "}},
    {'U', {"#   #", "#   #", "#   #", "#   #", "#   #", "#   #", " ### "}},
    {'V', {"#   #", "#   #", "#   #", "#   #", "#   #", " # # ", "  #  "}},
    {'W', {"#   #", "#   #", "#   #", "# # #", "# # #", "# # #", " # # "}},
    {'X', {"#   #", "#   #", " # # ", "  #  ", " # # ", "#   #", "#   #"}},
    {'Y', {"#   #", "#   #", " # # ", "  #  ", "  #  ", "  #  ", "  #  "}},
    {'Z', {"#####", "    #", "   # ", "  #  ", " #   ", "#    ", "#####"}},
    {'0', {" ### ", "#   #", "#  ##", "# # #", "##  #", "#   #", " ### "}},
    {'1', {"  #  ", " ##  ", "  #  ", "  #  ", "  #  ", "  #  ", " ### "}},
    {'2', {" ### ", "#   #", "    #", "   # ", "  #  ", " #   ", "#####"}},
    {'3', {"#####", "   # ", "  #  ", "   # ", "    #", "#   #", " ### "}},
    {'4', {"   # ", "  ## ", " # # ", "#  # ", "#####", "   # ", "   # "}},
    {'5', {"#####", "#    ", "#### ", "    #", "    #", "#   #", " ### "}},
    {'6', {"  ## ", " #   ", "#    ", "#### ", "#   #", "#   #", " ### "}},
    {'7', {"#####", "    #", "   # ", "  #  ", " #   ", " #   ", " #   "}},
    {'8', {" ### ", "#   #", "#   #", " ### ", "#   #", "#   #", " ### "}},
    {'9', {" ### ", "#   #", "#   #", " ####", "    #", "   # ", " ##  "}},
    {':', {"     ", "  #  ", "  #  ", "     ", "  #  ", "  #  ", "     "}},
    {'.', {"     ", "     ", "     ", "     ", "     ", " ##  ", " ##  "}},
    {',', {"     ", "     ", "     ", "     ", " ##  ", "  #  ", " #   "}},
    {'-', {"     ", "     ", "     ", " ### ", "     ", "     ", "     "}},
    {'+', {"     ", "  #  ", "  #  ", "#####", "  #  ", "  #  ", "     "}},
    {'/', {"    #", "    #", "   # ", "  #  ", " #   ", "#    ", "#    "}},
    {'<', {"   # ", "  #  ", " #   ", "#    ", " #   ", "  #  ", "   # "}},
    {'>', {" #   ", "  #  ", "   # ", "    #", "   # ", "  #  ", " #   "}},
    {'(', {"   # ", "  #  ", " #   ", " #   ", " #   ", "  #  ", "   # "}},
    {')', {" #   ", "  #  ", "   # ", "   # ", "   # ", "  #  ", " #   "}},
    {'!', {"  #  ", "  #  ", "  #  ", "  #  ", "  #  ", "     ", "  #  "}},
    {'?', {" ### ", "#   #", "    #", "   # ", "  #  ", "     ", "  #  "}},
    {'%', {"##  #", "##  #", "   # ", "  #  ", " #   ", "#  ##", "#  ##"}},
    {'\'', {"  #  ", "  #  ", "     ", "     ", "     ", "     ", "     "}},
};
#define NGLYPH ((int)(sizeof k_font / sizeof k_font[0]))

static SDL_Texture *s_font;
static SDL_Renderer *s_font_ren;

static int glyph_index(char c)
{
    int i;
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    for (i = 0; i < NGLYPH; i++) if (k_font[i].c == c) return i;
    return -1;
}

static void make_font(SDL_Renderer *ren)
{
    static uint32_t px[7 * 5 * NGLYPH];
    int g, y, x;
    if (s_font && s_font_ren == ren) return;
    for (g = 0; g < NGLYPH; g++)
        for (y = 0; y < 7; y++)
            for (x = 0; x < 5; x++)
                px[y * 5 * NGLYPH + g * 5 + x] = k_font[g].rows[y][x] == '#' ? 0xFFFFFFFFu : 0x00FFFFFFu;
    s_font = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 5 * NGLYPH, 7);
    if (!s_font) return;
    SDL_UpdateTexture(s_font, NULL, px, 5 * NGLYPH * 4);
    SDL_SetTextureBlendMode(s_font, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(s_font, SDL_ScaleModeNearest);
    s_font_ren = ren;
}

/* Text at (x, y) in the window's 640x480, each font pixel `sc` units. Returns the width drawn. */
static int text(SDL_Renderer *ren, int x, int y, int sc, const char *s, Uint8 r, Uint8 g, Uint8 b)
{
    int x0 = x;
    if (!s_font) return 0;
    SDL_SetTextureColorMod(s_font, r, g, b);
    for (; *s; s++, x += 6 * sc) {
        int i = glyph_index(*s);
        SDL_Rect src, dst;
        if (i < 0) continue;
        src.x = i * 5; src.y = 0; src.w = 5; src.h = 7;
        dst.x = x; dst.y = y; dst.w = 5 * sc; dst.h = 7 * sc;
        SDL_RenderCopy(ren, s_font, &src, &dst);
    }
    return x - x0;
}

static int text_w(const char *s, int sc) { return (int)strlen(s) * 6 * sc - sc; }
static int text_a(SDL_Renderer *ren, int x, int y, int sc, const char *s, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{
    int w;
    if (!s_font) return 0;
    SDL_SetTextureAlphaMod(s_font, a);
    w = text(ren, x, y, sc, s, r, g, b);
    SDL_SetTextureAlphaMod(s_font, 255);
    return w;
}

static void fill(SDL_Renderer *ren, int x, int y, int w, int h, Uint8 r, Uint8 g, Uint8 b, Uint8 a)
{
    SDL_Rect rc;
    rc.x = x; rc.y = y; rc.w = w; rc.h = h;
    SDL_SetRenderDrawColor(ren, r, g, b, a);
    SDL_RenderFillRect(ren, &rc);
}

/* A short line at the top left for 2 seconds (debug savestates). Set from the game's thread. */
static char s_notice[48];
static _Atomic uint32_t s_notice_until;
void mvc2_menu_notice(const char *t)
{
    snprintf(s_notice, sizeof s_notice, "%s", t);
    atomic_store(&s_notice_until, SDL_GetTicks() + 2000);
}

static const char *item_label(int it)
{
    static const char *const l[ITEM_COUNT] = {
        "RESOLUTION", "FRAME SKIP", "TEAM 1 FIGHTERS", "TEAM 2 FIGHTERS", "CONTROLLERS", "FIGHTER PLAYERS",
        "PARTNER ASSIST", "PARTNER TAG",
        "PLAYER INPUTS", "DEBUG", "RESUME", "PLAYER 1", "PLAYER 2", "PLAYER 3", "PLAYER 4", "UNLOCK ALL CHARACTERS",
        "GAME FOLDER", "BACK", "TEAM 1 FIGHTER 1", "TEAM 1 FIGHTER 2", "TEAM 1 FIGHTER 3", "TEAM 2 FIGHTER 1",
        "TEAM 2 FIGHTER 2", "TEAM 2 FIGHTER 3", "TARGET FPS", "QUIT GAME", "VERTEX SHADERS", "SIMULTANEOUS",
        "STATE SLOT", "SAVE STATE", "LOAD STATE", "REPLAY INPUTS", "RECORD SESSIONS", "PLAYER 5", "PLAYER 6",
        "RANDOM CHARACTERS", "MUGEN ASSIST REC", "DESPERATION", "RANDOM PLAYER TEAMS" };
    return l[it];
}

static const char *item_hint(int it)
{
    switch (it) {
    case ITEM_SCALE: return "LOWER IS FASTER, LESS SHARP. APPLIES ON RESUME.";
    case ITEM_FSKIP: return "AUTO UP TO 60, OR 30, 20, 15 FPS. OFF IN NETPLAY.";
    case ITEM_TARGET: return "MAX DRAW FPS. DROP MORE IF LATE. A: PRESETS. ARROWS: 1 FPS.";
    case ITEM_TEAM1: case ITEM_TEAM2: return "PICK 3 AS ALWAYS: THE ONES PAST THIS SIT OUT. NEXT FIGHT.";
    case ITEM_CONTROLS: return "PER FIGHTER: EACH FIGHTER HAS ITS OWN PLAYER (FIGHTER PLAYERS).";
    case ITEM_FIGHTERS: return "WHICH PLAYER PLAYS EACH FIGHTER, WITH 1 PER FIGHTER.";
    case ITEM_F11: case ITEM_F12: case ITEM_F13: case ITEM_F21: case ITEM_F22: case ITEM_F23:
        return "AUTO: PLAYERS IN ORDER, TEAM 1 FIRST (FIGHTER = PICK ORDER).";
    case ITEM_SIM: return "WHOLE TEAM ON SCREEN. PARTNERS NEED 1 PER FIGHTER PLAYERS.";
    case ITEM_RPLAYERS: return "EACH FIGHT: THE PLAYERS SHUFFLED OVER THE TEAMS. 1 PER FIGHTER, NO CPU TEAM.";
    case ITEM_DESP: return "FEWER STANDING: +50% DAMAGE PER MISSING FIGHTER, SHARED. OFF IN NETPLAY.";
    case ITEM_SSLOT: return "KEYBOARD: F5 SAVE, F6 SLOT, F7 LOAD, F8 REPLAY.";
    case ITEM_SSAVE: return "IN A FIGHT. RECORDS ALL PADS FROM HERE ON.";
    case ITEM_SLOAD: return "BACK TO THE SAVED MOMENT. PADS LIVE.";
    case ITEM_SREPLAY: return "BACK TO THE SAVED MOMENT, PLAYS THE RECORDED PADS.";
    case ITEM_RECORD: return "INPUTS FROM THE START TO DATA/RECORDINGS. F5: A MARK.";
    case ITEM_PASSIST: return "PER FIGHTER, OFF SCREEN: CALL YOUR FIGHTER AS AN ASSIST.";
    case ITEM_PTAG: return "PER FIGHTER, OFF SCREEN: TAG YOUR FIGHTER IN.";
    case ITEM_INPUTS: return "WHICH KEYBOARD OR GAMEPAD PLAYS EACH PLAYER.";
    case ITEM_DEBUG: return "UNLOCKS AND OTHER TOOLS.";
    case ITEM_P1: case ITEM_P2: case ITEM_P3: case ITEM_P4: case ITEM_P5: case ITEM_P6:
        return s_bind_port >= 0 ? "PRESS A BUTTON ON THE GAMEPAD. BACK CANCELS." : "A/ENTER: BIND GAMEPAD. LEFT/RIGHT: CHOOSE INPUT.";
    case ITEM_UNLOCK: return "EVERY CHARACTER, COLOR, STAGE AND ARTWORK. YOUR SAVE KEEPS ITS OWN.";
    case ITEM_RANDOM: return "EACH MATCH: RANDOM TEAMS. ANY PICK GIVES THE DRAWN ONE. OFFLINE.";
    case ITEM_MASSIST: return mvc2_mugen_assist_rec() < 0 ? "PICK A TYPE, THEN DO THE MUGEN POINT'S MOVE (TRAINING)." : "RESUME AND DO THE MOVE: IT BECOMES THAT ASSIST TYPE.";
    case ITEM_GAMEDIR: return "PICK THE FOLDER WITH DEFAULT.XBE AGAIN, AT THE NEXT START.";
    case ITEM_BACK: return "BACK TO THE MAIN PAGE.";
    case ITEM_QUIT: return "CLOSE THE GAME AND SAVE MENU SETTINGS.";
    case ITEM_VSH: return "GPU: TRANSLATED SHADERS. CPU: INTERPRETER. APPLIES ON RESUME.";
    default: return "BACK TO THE GAME.";
    }
}

/* A keyboard player's area when two or more players are given the keyboard (the toolkit splits it, in port order:
 * 0 left half, 1 right half, 2 keypad, 3+ none), else -1: one keyboard player has every key. Port NPLAYERS (none)
 * asks only whether the keyboard is split. */
static int keyboard_area(int port)
{
    int i, n = 0, rank = 0;
    for (i = 0; i < NPLAYERS; i++)
        if (xbox_input_assign[i] == 1) { if (i < port) rank++; n++; }
    return n < 2 ? -1 : rank;
}

/* The value shown on the right of a line, "" for none. */
static void item_value(int it, char *buf, size_t n)
{
    int t[2];
    buf[0] = 0;
    mvc2_teams_get_size(&t[0], &t[1]);
    if (it == ITEM_SCALE) {
        int p = k_pcts[s_res];
        snprintf(buf, n, "%d%%  %dX%d", p, 640 * p / 100, 480 * p / 100);
    } else if (it == ITEM_FSKIP) {
        static const char *const skip_txt[] = { "AUTO", "1 IN 2", "1 IN 3", "1 IN 4" };
        int skip = skip_index();
        snprintf(buf, n, "%s", mvc2_net_session() ? "OFF (NETPLAY)" : skip < 0 ? "CUSTOM" : skip_txt[skip]);
    } else if (it == ITEM_TARGET) {
        if (mvc2_net_session()) snprintf(buf, n, "60 (NETPLAY)");
        else snprintf(buf, n, "%d FPS", s_target_fps);
    } else if (it == ITEM_TEAM1 || it == ITEM_TEAM2) snprintf(buf, n, "%d", t[it - ITEM_TEAM1]);
    else if (it == ITEM_CONTROLS) snprintf(buf, n, "%s", mvc2_teams_per_fighter() ? "1 PER FIGHTER" : "1 PER TEAM");
    else if (it == ITEM_SIM) snprintf(buf, n, "%s", mvc2_sim_on() ? "ON" : "OFF");
    else if (it == ITEM_DESP) snprintf(buf, n, "%s", mvc2_desperation_on() ? "ON" : "OFF");
    else if (it == ITEM_RPLAYERS) snprintf(buf, n, "%s", mvc2_teams_random_players() ? "ON" : "OFF");
    else if (it == ITEM_SSLOT) snprintf(buf, n, "%d%s", mvc2_savestate_slot() + 1, mvc2_savestate_used(mvc2_savestate_slot()) ? "" : " (EMPTY)");
    else if (it >= ITEM_SSAVE && it <= ITEM_SREPLAY) snprintf(buf, n, "A");
    else if (it == ITEM_RECORD) snprintf(buf, n, "%s", s_record ? "ON" : "OFF");
    else if (it == ITEM_PASSIST || it == ITEM_PTAG)
        snprintf(buf, n, "%s", mvc2_teams_button_name(mvc2_teams_partner_button(it == ITEM_PTAG)));
    else if (it == ITEM_INPUTS || it == ITEM_DEBUG || it == ITEM_FIGHTERS) snprintf(buf, n, ">");
    else if (it >= ITEM_F11 && it <= ITEM_F23) {
        int k = it - ITEM_F11, v = mvc2_teams_fighter_player(k / 3, k % 3);
        if (k % 3 >= t[k / 3]) snprintf(buf, n, "SITS OUT");
        else if (v < 0) snprintf(buf, n, "AUTO (P%d)", mvc2_teams_auto_player(k / 3, k % 3) + 1);
        else snprintf(buf, n, "PLAYER %d", v + 1);
    }
    else if (player_item(it) >= 0) {
        int a = xbox_input_assign[player_item(it)];
        char identity[112];
        xbox_InputGetBinding(player_item(it), identity, sizeof identity);
        if (s_bind_port == player_item(it)) snprintf(buf, n, "PRESS BUTTON");
        else if (a == -1) snprintf(buf, n, "AUTO");
        else if (a == 0) snprintf(buf, n, "%s", identity[0] ? "DISCONNECTED" : "NONE");
        else if (a == 1) {
            int z = keyboard_area(player_item(it));
            snprintf(buf, n, "%s", z < 0 ? "KEYBOARD" : z < 3 ? (const char *[]){ "KEYS: LEFT", "KEYS: RIGHT", "KEYS: KEYPAD" }[z] : "KEYS: NONE LEFT");
        }
        else snprintf(buf, n, "GAMEPAD %d", a - 1);
    } else if (it == ITEM_UNLOCK) snprintf(buf, n, "%s", mvc2_unlocks_active() ? "ON" : "OFF");
    else if (it == ITEM_RANDOM) snprintf(buf, n, "%s", mvc2_net_session() ? "OFF (NETPLAY)" : mvc2_random_teams() ? "ON" : "OFF");
    else if (it == ITEM_MASSIST) {
        int t = mvc2_mugen_assist_rec();
        if (t < 0) snprintf(buf, n, "OFF");
        else snprintf(buf, n, "%s (NOW %s)", t == 0 ? "ALPHA" : t == 1 ? "BETA" : "GAMMA", mvc2_mugen_assist_rec_info(t));
    }
    else if (it == ITEM_VSH) snprintf(buf, n, "%s", s_gpu_vsh ? "GPU" : "CPU");
    else if (it == ITEM_GAMEDIR) snprintf(buf, n, "%s", s_gamedir_forgotten ? "ASKS NEXT START" : "CHANGE");
}

static void draw(SDL_Renderer *ren)
{
    const int px = 80, pw = 480, py = 8, ph = 464;
    char buf[112];
    int i, y, npads, t[2];
    const char *sub = s_page == PAGE_MAIN && !s_paused ? "NETPLAY: THE GAME GOES ON" : k_pages[s_page].title;

    mvc2_teams_get_size(&t[0], &t[1]);
    make_font(ren);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    fill(ren, 0, 0, 640, 480, 0, 0, 0, 150);
    fill(ren, px, py, pw, ph, 18, 22, 40, 235);
    fill(ren, px, py, pw, 3, 230, 60, 60, 255);
    fill(ren, px, py + ph - 3, pw, 3, 60, 110, 230, 255);
    text(ren, 320 - text_w("MVC2 MENU", 3) / 2, py + 12, 3, "MVC2 MENU", 255, 214, 64);
    text(ren, 320 - text_w(sub, 1) / 2, py + 38, 1, sub, 150, 160, 190);

    y = py + 58;
    for (i = 0; i < k_pages[s_page].n; i++, y += k_pages[s_page].n > 13 ? 24 : 26) {
        int it = k_pages[s_page].items[i], sel = i == s_sel;
        if (sel) fill(ren, px + 12, y - 5, pw - 24, 24, 60, 80, 150, 200);
        text(ren, px + 24, y, 2, item_label(it), 255, 255, 255);
        item_value(it, buf, sizeof buf);
        if (buf[0]) {
            char v[128];
            int arrows = sel && s_bind_port < 0 && strcmp(buf, ">");
            snprintf(v, sizeof v, "%s%s%s", arrows ? "< " : "", buf, arrows ? " >" : "");
            text(ren, px + pw - 24 - text_w(v, 2), y, 2, v, sel ? 255 : 190, sel ? 230 : 200, sel ? 120 : 220);
        }
    }
    if (CUR == ITEM_TEAM1 || CUR == ITEM_TEAM2) snprintf(buf, sizeof buf, "%dV%d.  %s", t[0], t[1], item_hint(CUR));
    else snprintf(buf, sizeof buf, "%s", item_hint(CUR));
    text(ren, px + 24, y - 2, 1, buf, 150, 160, 190);

    if (s_page != PAGE_DEBUG) {
        y += 18;
        npads = xbox_InputPadCount();
        snprintf(buf, sizeof buf, "GAMEPADS CONNECTED: %d", npads);
        text(ren, px + 24, y, 2, buf, 120, 220, 140);
        y += 20;
        if (!npads) text(ren, px + 24, y, 1, "NONE: THE KEYBOARD / TOUCH BUTTONS PLAY", 190, 200, 220);
        for (i = 0; i < NPLAYERS && s_page == PAGE_INPUTS; i++) {   /* each gamepad, and the players it plays */
            char name[64], who[24];
            int pl, o = 0;
            xbox_InputPadName(i, name, sizeof name);
            if (!name[0]) continue;
            if (strlen(name) > 40) name[40] = 0;
            who[0] = 0;
            for (pl = 0; pl < NPLAYERS; pl++) {
                int a = xbox_input_assign[pl], mine = a == 2 + i;
                if (a == -1 && pl == i) {   /* auto: unless another player was given it */
                    int q; mine = 1;
                    for (q = 0; q < NPLAYERS; q++) if (q != pl && xbox_input_assign[q] == 2 + i) mine = 0;
                }
                if (mine) o += snprintf(who + o, sizeof who - (size_t)o, "%sP%d", o ? "+" : "", pl + 1);
            }
            snprintf(buf, sizeof buf, "GAMEPAD %d  %-40s %s", i + 1, name, who[0] ? who : "-");
            text(ren, px + 24, y, 1, buf, 190, 200, 220);
            y += 12;
        }
        if (s_page == PAGE_INPUTS && keyboard_area(NPLAYERS) >= 0) {   /* the keyboard is split: who has which keys */
            static const char *const k_area[3][2] = {
                { "LEFT:   MOVE W A S D   START 1   BACK 2   LT Q   RT E",
                  "        X R  Y T  WHITE Y   A F  B G  BLACK H" },
                { "RIGHT:  MOVE ARROWS   START ENTER   BACK BACKSPACE   LT M   RT ,",
                  "        X U  Y I  WHITE O   A J  B K  BLACK L" },
                { "KEYPAD: MOVE 8 4 5 6   START STAR   BACK /   LT 0   RT .",
                  "        X 7  Y 9  WHITE +   A 1  B 2  BLACK 3" },
            };
            int pl;
            y += 6;
            for (pl = 0; pl < NPLAYERS; pl++) {
                int z = xbox_input_assign[pl] == 1 ? keyboard_area(pl) : -1;
                if (z < 0) continue;
                snprintf(buf, sizeof buf, "P%d %s", pl + 1, z < 3 ? k_area[z][0] : "NO KEYS LEFT: GIVE IT A GAMEPAD");
                text(ren, px + 24, y, 1, buf, 255, 214, 64);
                y += 12;
                if (z < 3) { snprintf(buf, sizeof buf, "   %s", k_area[z][1]); text(ren, px + 24, y, 1, buf, 255, 214, 64); y += 12; }
            }
        }
    }

    text(ren, 320 - text_w("UP/DOWN CHOOSE   LEFT/RIGHT CHANGE   A/ENTER OK   B/ESC BACK", 1) / 2, py + ph - 18, 1,
         "UP/DOWN CHOOSE   LEFT/RIGHT CHANGE   A/ENTER OK   B/ESC BACK", 150, 160, 190);
}

/* Tests: MVC2_MENU_SCRIPT=<ms>:<key>,... types keys into the window at those times (ms from start), for driving the
 * menu with nobody at it. Keys: hold (Enter held 1.2 s: opens the menu), up down left right, ok (Z), back (Esc). */
static void menu_script(uint32_t now)
{
    static const char *spec;
    static int init;
    static uint32_t release_at;
    const char *p;
    if (!init) { init = 1; spec = getenv("MVC2_MENU_SCRIPT"); }
    if (release_at && now >= release_at) {
        SDL_Event ev;
        memset(&ev, 0, sizeof ev);
        ev.type = SDL_KEYUP; ev.key.keysym.sym = SDLK_RETURN; ev.key.keysym.scancode = SDL_SCANCODE_RETURN;
        SDL_PushEvent(&ev);
        release_at = 0;
    }
    while (spec && *spec) {
        char key[16];
        unsigned long at = strtoul(spec, (char **)&p, 10);
        int n = 0;
        SDL_Event ev;
        if (*p != ':' || at > now) return;
        p++;
        while (*p && *p != ',' && n < 15) key[n++] = *p++;
        key[n] = 0;
        spec = *p == ',' ? p + 1 : p;
        memset(&ev, 0, sizeof ev);
        ev.type = SDL_KEYDOWN;
        if (!strcmp(key, "hold")) { ev.key.keysym.sym = SDLK_RETURN; ev.key.keysym.scancode = SDL_SCANCODE_RETURN; release_at = now + 1200; }
        else if (!strcmp(key, "up")) ev.key.keysym.sym = SDLK_UP;
        else if (!strcmp(key, "down")) ev.key.keysym.sym = SDLK_DOWN;
        else if (!strcmp(key, "left")) ev.key.keysym.sym = SDLK_LEFT;
        else if (!strcmp(key, "right")) ev.key.keysym.sym = SDLK_RIGHT;
        else if (!strcmp(key, "ok")) ev.key.keysym.sym = SDLK_z;
        else if (!strcmp(key, "back")) ev.key.keysym.sym = SDLK_ESCAPE;
        else continue;
        fprintf(stderr, "[MENU] script: %s\n", key);
        SDL_PushEvent(&ev);
    }
}

#if defined(__APPLE__)
#include <SDL_syswm.h>
#include <objc/message.h>
#include <objc/runtime.h>
/* MVC2_WINDOW_HIDE=1 (test runs beside other work): the window, still drawn into, made invisible: fully transparent,
 * letting the mouse through, behind every other window. Screenshots (MVC2_SHOT) still work. */
static void window_hide(SDL_Window *win)
{
    typedef void (*msg_void_double)(id, SEL, double);
    typedef void (*msg_void_bool)(id, SEL, BOOL);
    typedef void (*msg_void_id)(id, SEL, id);
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(win, &info) || info.subsystem != SDL_SYSWM_COCOA || !info.info.cocoa.window) return;
    ((msg_void_double)objc_msgSend)((id)info.info.cocoa.window, sel_registerName("setAlphaValue:"), 0.0);
    ((msg_void_bool)objc_msgSend)((id)info.info.cocoa.window, sel_registerName("setIgnoresMouseEvents:"), YES);
    ((msg_void_id)objc_msgSend)((id)info.info.cocoa.window, sel_registerName("orderBack:"), (id)0);
}
#endif

static void menu_shot(SDL_Renderer *ren)
{
    {   /* tests: MVC2_SHOT=<path>, and <path>.menu.req made: the window with the overlay (the menu, the tags) to <path>.menu.ppm */
        static const char *shot;
        static int checked;
        char req[1024], out[1024];
        FILE *f;
        if (!checked) { checked = 1; shot = getenv("MVC2_SHOT"); }
        if (shot) {
            snprintf(req, sizeof req, "%s.menu.req", shot);
            if ((f = fopen(req, "rb")) != NULL) {
                int w = 0, h = 0, k;
                uint8_t *px;
                char name[64] = "";
                if (!fgets(name, sizeof name, f)) name[0] = 0;   /* a name in it: <path>.<name>.menu.ppm */
                for (k = 0; name[k]; k++) if (!(isalnum((unsigned char)name[k]) || name[k] == '_')) { name[k] = 0; break; }
                fclose(f);
                remove(req);
                SDL_GetRendererOutputSize(ren, &w, &h);
                px = w > 0 && h > 0 ? (uint8_t *)malloc((size_t)w * (size_t)h * 3) : NULL;
                if (px && SDL_RenderReadPixels(ren, NULL, SDL_PIXELFORMAT_RGB24, px, w * 3) == 0) {
                    snprintf(out, sizeof out, "%s%s%s.menu.ppm", shot, name[0] ? "." : "", name);
                    if ((f = fopen(out, "wb")) != NULL) { fprintf(f, "P6\n%d %d\n255\n", w, h); fwrite(px, 3, (size_t)w * (size_t)h, f); fclose(f); }
                }
                free(px);
            }
        }
    }
}

/* Every pass of the window's loop; ren is NULL on a pass that does not draw. Nonzero while the menu is up. */
static int overlay_hook(SDL_Renderer *ren, SDL_Window *win)
{
    uint32_t now = SDL_GetTicks();
#if defined(__APPLE__)
    {
        static int hidden;
        const char *h;
        if (!hidden && win && (h = getenv("MVC2_WINDOW_HIDE")) != NULL && h[0] == '1') { hidden = 1; window_hide(win); }
    }
#endif
    (void)win;
    menu_script(now);
    if (!s_open && s_start_held && now - s_start_t >= HOLD_MS) open_menu();
    if (s_unblock && !any_button_down()) { s_unblock = 0; xbox_input_block = 0; }
    if (s_open && s_bind_port < 0 && (s_axis_x || s_axis_y) && (int32_t)(now - s_axis_next) >= 0) {   /* stick held: repeat */
        if (s_axis_y) move(s_axis_y); else change(s_axis_x);
        s_axis_next = now + 140;
    }
    if (ren && !s_open) {   /* the players' tags at a fight's start (mvc2_teams.c) */
        extern int mvc2_teams_player_tags(float *x, float *y, int *player, int *alpha, int max);
        extern void mvc2_teams_select_tags(int out[2]);
        static const uint8_t col[6][3] = { { 255, 70, 70 }, { 70, 150, 255 }, { 255, 215, 50 }, { 70, 225, 110 },
                                           { 255, 150, 40 }, { 200, 110, 255 } };
        float tx[6], ty[6];
        int tp[6], ta[6], nt = mvc2_teams_player_tags(tx, ty, tp, ta, 6), i;
        int sel[2];
        mvc2_teams_select_tags(sel);
        for (i = 0; i < 2; i++) {   /* the character select: who picks now, over each side's column */
            char t[8];
            int w, x0;
            const uint8_t *c;
            if (!sel[i]) continue;
            c = col[(sel[i] - 1) % 6];
            snprintf(t, sizeof t, "P%d", sel[i]);
            make_font(ren);
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
            w = text_w(t, 4);
            x0 = i ? 640 - 70 - w / 2 : 70 - w / 2;
            fill(ren, x0 - 5, 30, w + 10, 38, 0, 0, 0, 170);
            text(ren, x0, 35, 4, t, c[0], c[1], c[2]);
        }
        if (nt > 0) {
            make_font(ren);
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
            for (i = 0; i < nt; i++) {
                char t[8];
                int w, x0, y0;
                const uint8_t *c = col[(tp[i] - 1) % 6];
                snprintf(t, sizeof t, "P%d", tp[i]);
                w = text_w(t, 3);
                x0 = (int)tx[i] - w / 2; y0 = (int)ty[i] - 12;
                if (x0 < 2) x0 = 2;
                if (x0 > 638 - w) x0 = 638 - w;
                if (y0 < 24) y0 = 24;
                fill(ren, x0 - 4, y0 - 3, w + 8, 27, 0, 0, 0, (uint8_t)(ta[i] * 150 / 255));
                text_a(ren, x0, y0, 3, t, c[0], c[1], c[2], (uint8_t)ta[i]);
            }
        }
    }
    if (ren && !s_open) {   /* a session being recorded: its frame number, to say where a bug is (mvc2_session.c) */
        extern int mvc2_session_frame(void);
        int f = mvc2_session_frame();
        if (f >= 0) {
            char t[24];
            snprintf(t, sizeof t, "FRAME %d", f);
            make_font(ren);
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
            fill(ren, 0, 0, text_w(t, 2) + 8, 20, 0, 0, 0, 150);
            text(ren, 4, 3, 2, t, 200, 230, 255);
        }
    }
    if (s_open && ren) draw(ren);
    else if (ren && (int32_t)(atomic_load(&s_notice_until) - now) > 0) {
        char t[48];
        memcpy(t, s_notice, sizeof t);
        t[sizeof t - 1] = 0;
        make_font(ren);
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
        fill(ren, 4, 22, text_w(t, 2) + 8, 22, 0, 0, 0, 170);
        text(ren, 8, 26, 2, t, 255, 230, 90);
    }
    if (ren) menu_shot(ren);   /* with the overlay, menu or not */
    return s_open || s_start_held;
}

void mvc2_menu_init(void)
{
    load_settings();
    mvc2_render_percent(k_pcts[s_res]);
    mvc2_gpu_vsh_set(s_gpu_vsh);
    atomic_store(&s_active_fps, s_target_fps);
    xbox_nv2a_frame_hook = frame_hook;
    xbox_fbsdl_event_hook = event_hook;
    xbox_fbsdl_overlay_hook = overlay_hook;
    xbox_input_start_hold_ms = HOLD_MS;
    fprintf(stderr, "[MENU] hold Start for the menu (resolution %d%%, target FPS %d)\n", k_pcts[s_res], s_target_fps);
}
#endif
