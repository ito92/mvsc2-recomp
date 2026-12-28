/*
 * mvc2_session.c -- session recordings: every offline run's inputs from boot, to replay it exactly elsewhere.
 *
 * Recording (on unless MVC2_RECORD=0 or launcher.ini record_sessions=0): data/recordings/session-<date>-<time>.mvr
 * (on Android under the data folder); the newest KEEP are kept. It holds
 *   - a copy of the game's save (<save dir>/UDATA/43430007/...), as it was when the game started,
 *   - the launcher settings the game plays by (team sizes, controllers per fighter, simultaneous, partner buttons,
 *     unlock all, random characters), at the start and whenever they change,
 *   - the four raw pad entries the game reads (0x590380, 4 x 0x34 bytes), every frame they change, and players 5 and
 *     6's entries (mvc2_teams_extra_pad) when there are any,
 *   - a hash of the game's memory every 60 frames (mvc2_net_live_hash), to see where a replay parts from it,
 *   - a mark for every F5 (mvc2_savestate.c): "the bug is here".
 * Replay: MVC2_REPLAY=<file.mvr>. The save is put in <file>.save/ (XDG_DATA_HOME points there: the player's own save
 * is never touched), the settings and pads are played back by frame, and the hashes are compared ("[SESSION] replay
 * differs from frame n"). Past the recording's end the pads are live again.
 * Both ways the game's clock is fixed and file reads finish on the frame they are asked for (mvc2_netplay.c, as in
 * netplay), so that a run is the same every time.
 *
 * Format, little-endian: "MVC2SESS", u32 version 1, u32 file count, per file { u32 name length, name (relative to
 * the save dir, '/'), u32 size, bytes }, then records { u8 type, u32 frame, ... }:
 *   1 pads     u64 mask of the 52 words of the four entries that changed, then those words (u32 each)
 *   2 settings Settings
 *   3 hash     u64
 *   4 mark     u32 slot (1-4)
 *   5 poll     u32 pad polls so far (every 60 frames: frames and polls stay in step, or the replay says so)
 *   6 action   u32 savestate action: what | slot << 4 (1 save, 2 load, 3 input replay, 4 win the fight)
 *   7 fast     u32 0: Tab fast forward held outside a fight, from this frame
 *   8 pads 5-6 u32 mask of the 26 words of players 5 and 6's entries that changed, then those words (u32 each); it
 *              comes right after the frame's record 1, if any
 * A frame is one pass of the game's frame loop (mvc2_net_run_frame); records of a frame come before its pad poll.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <dirent.h>
#include <unistd.h>
#endif

extern ptrdiff_t g_xbox_mem_offset;
#define GP(a) ((uint8_t *)g_xbox_mem_offset + (uint32_t)(a))
#define RAW_PADS 0x590380u
#define PAD_WORDS (4 * 0x34 / 4)
#define KEEP 10
#define TITLE_DIR "UDATA/43430007"

uint64_t mvc2_net_live_hash(void);
void mvc2_teams_get_size(int *t1, int *t2);
void mvc2_teams_set_size(int t1, int t2);
int mvc2_teams_per_fighter(void);
void mvc2_teams_set_per_fighter(int on);
int mvc2_teams_fighter_player(int sd, int m);
void mvc2_teams_set_fighter_player(int sd, int m, int player);
int mvc2_teams_partner_button(int which);
void mvc2_teams_set_partner_button(int which, int i);
int mvc2_sim_setting(void);
void mvc2_sim_set(int on);
void mvc2_desperation_set(int on);
void mvc2_teams_set_random_players(int on);
int mvc2_teams_random_players(void);
int mvc2_desperation_setting(void);
int mvc2_unlocks_active(void);
void mvc2_unlocks_force(int on);
void mvc2_unlocks_live(int on);

typedef struct {
    int32_t t1, t2, per_fighter, player[6], sim, button[2], unlock;   /* unlock: bit 0 unlock all, bit 1 random characters, bit 2 desperation, bit 3 random player teams */
} Settings;
int mvc2_random_teams(void);
void mvc2_random_teams_set(int on);

static FILE *s_out, *s_in;
static int s_replay, s_det;
static uint32_t s_frame, s_polls;
static uint32_t s_pads[PAD_WORDS];         /* recording: as last written; replay: as last read */
#define XPAD_WORDS (2 * 0x34 / 4)
static uint32_t s_xpads[XPAD_WORDS];       /* the same for players 5 and 6 */
uint8_t *mvc2_teams_extra_pad(int i);
static Settings s_set;
static int s_have_set;
static int s_differs;
static int s_have_actions;          /* the recording has savestate actions (record 6): its marks are only marks */
/* replay: the next record, read ahead */
static int s_next_type = -1;
static uint32_t s_next_frame;

#ifdef _WIN32
int mvc2_session_frame(void) { return -1; }
int mvc2_session_deterministic(void) { return 0; }
void mvc2_session_init(void) {}
void mvc2_session_frame_top(void) {}
void mvc2_session_pad(void) {}
void mvc2_session_mark(int slot) { (void)slot; }
void mvc2_session_action(int what, int slot) { (void)what; (void)slot; }
void mvc2_session_fast(void) {}
#else

int mvc2_session_deterministic(void) { return s_det; }

/* The frame on screen while a session is recorded or replayed (mvc2_menu_sdl.c shows it), else -1: the number a
 * recording's records and marks use, and mvr_info.py prints. */
int mvc2_session_frame(void) { return (s_out || s_in) && s_frame ? (int)(s_frame - 1) : -1; }

static void settings_now(Settings *s)
{
    int i, t1, t2;
    memset(s, 0, sizeof *s);
    mvc2_teams_get_size(&t1, &t2);
    s->t1 = t1; s->t2 = t2;
    s->per_fighter = mvc2_teams_per_fighter();
    for (i = 0; i < 6; i++) s->player[i] = mvc2_teams_fighter_player(i / 3, i % 3);
    s->sim = mvc2_sim_setting();
    s->button[0] = mvc2_teams_partner_button(0);
    s->button[1] = mvc2_teams_partner_button(1);
    s->unlock = (mvc2_unlocks_active() ? 1 : 0) | (mvc2_random_teams() ? 2 : 0) | (mvc2_desperation_setting() ? 4 : 0) | (mvc2_teams_random_players() ? 8 : 0);
}

static void settings_apply(const Settings *s)
{
    int i;
    mvc2_teams_set_size(s->t1, s->t2);
    mvc2_teams_set_per_fighter(s->per_fighter);
    for (i = 0; i < 6; i++) mvc2_teams_set_fighter_player(i / 3, i % 3, s->player[i]);
    mvc2_sim_set(s->sim);
    mvc2_teams_set_partner_button(0, s->button[0]);
    mvc2_teams_set_partner_button(1, s->button[1]);
    if ((s->unlock & 1) != (mvc2_unlocks_active() != 0)) mvc2_unlocks_live(s->unlock & 1);
    mvc2_random_teams_set(s->unlock >> 1 & 1);
    mvc2_desperation_set(s->unlock >> 2 & 1);   /* older recordings: off, as they were played */
    mvc2_teams_set_random_players(s->unlock >> 3 & 1);
}

static const char *data_dir(void)
{
#ifdef __ANDROID__
    extern const char *mvc2_data_dir(void);
    return mvc2_data_dir();
#else
    return "data";
#endif
}

/* The toolkit's save dir (kernel_path.c xbox_path_init with no save dir): $XDG_DATA_HOME/xboxrecomp, or
 * ~/.local/share/xboxrecomp. */
static void save_dir(char *b, size_t n)
{
    const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    if (x && x[0]) snprintf(b, n, "%s/xboxrecomp", x);
    else snprintf(b, n, "%s/.local/share/xboxrecomp", h && h[0] ? h : ".");
}

static void mkdirs(const char *path)
{
    char d[1024], *q;
    snprintf(d, sizeof d, "%s", path);
    for (q = d + 1; *q; q++) if (*q == '/') { *q = 0; mkdir(d, 0755); *q = '/'; }
    mkdir(d, 0755);
}

static void w32(uint32_t v) { fwrite(&v, 4, 1, s_out); }

/* The title's save files, under <root>/<rel>, into the recording. */
static uint32_t copy_tree(const char *root, const char *rel, int count_only)
{
    char path[1024];
    DIR *d;
    struct dirent *e;
    uint32_t n = 0;
    snprintf(path, sizeof path, "%s/%s", root, rel);
    if (!(d = opendir(path))) return 0;
    while ((e = readdir(d)) != NULL) {
        char r[512], full[1024];
        struct stat st;
        if (e->d_name[0] == '.') continue;
        snprintf(r, sizeof r, "%s/%s", rel, e->d_name);
        snprintf(full, sizeof full, "%s/%s", root, r);
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) { n += copy_tree(root, r, count_only); continue; }
        if (!S_ISREG(st.st_mode) || st.st_size > (16 << 20)) continue;
        n++;
        if (!count_only) {
            FILE *f = fopen(full, "rb");
            uint8_t *buf = (uint8_t *)malloc((size_t)st.st_size + 1);
            size_t got = f && buf ? fread(buf, 1, (size_t)st.st_size, f) : 0;
            w32((uint32_t)strlen(r));
            fwrite(r, 1, strlen(r), s_out);
            w32((uint32_t)got);
            fwrite(buf, 1, got, s_out);
            free(buf);
            if (f) fclose(f);
        }
    }
    closedir(d);
    return n;
}

/* The oldest recordings past KEEP go (only session-*.mvr, the files this makes). */
static void prune(const char *dir)
{
    char names[64][64];
    int n = 0, i, j;
    DIR *d = opendir(dir);
    struct dirent *e;
    if (!d) return;
    while ((e = readdir(d)) != NULL && n < 64)
        if (!strncmp(e->d_name, "session-", 8) && strstr(e->d_name, ".mvr") && strlen(e->d_name) < 64)
            snprintf(names[n++], 64, "%s", e->d_name);
    closedir(d);
    for (i = 0; i < n; i++)            /* the names sort by time */
        for (j = i + 1; j < n; j++)
            if (strcmp(names[j], names[i]) < 0) { char t[64]; memcpy(t, names[i], 64); memcpy(names[i], names[j], 64); memcpy(names[j], t, 64); }
    for (i = 0; i + KEEP < n; i++) {
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", dir, names[i]);
        remove(p);
    }
}

static int record_setting(void)
{
    const char *e = getenv("MVC2_RECORD");
    char path[1024], line[256];
    FILE *f;
    int on = 1;
    if (e) return atoi(e) != 0;
    snprintf(path, sizeof path, "%s/launcher.ini", data_dir());
    if ((f = fopen(path, "r")) != NULL) {
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "record_sessions=", 16)) on = atoi(line + 16) != 0;
        fclose(f);
    }
    return on;
}

static void start_recording(void)
{
    char dir[1024], path[1200], sd[1024];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(dir, sizeof dir, "%s/recordings", data_dir());
    mkdirs(dir);
    snprintf(path, sizeof path, "%s/session-%04d%02d%02d-%02d%02d%02d.mvr", dir, tm.tm_year + 1900, tm.tm_mon + 1,
             tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    if (!(s_out = fopen(path, "wb"))) { fprintf(stderr, "[SESSION] cannot write %s\n", path); return; }
    fwrite("MVC2SESS", 1, 8, s_out);
    w32(1);
    save_dir(sd, sizeof sd);
    w32(copy_tree(sd, TITLE_DIR, 1));
    copy_tree(sd, TITLE_DIR, 0);
    fflush(s_out);
    fprintf(stderr, "[SESSION] recording to %s\n", path);
    prune(dir);
}

/* --- replay ------------------------------------------------------------------------------------- */
static int r32(uint32_t *v) { return fread(v, 4, 1, s_in) == 1; }

static void read_next(void)
{
    int c = fgetc(s_in);
    if (c == EOF || !r32(&s_next_frame)) { s_next_type = -1; return; }
    s_next_type = c;
}

static void start_replay(const char *path)
{
    char magic[8], sd[1200], root[1100];
    uint32_t ver, nfiles, i;
    if (!(s_in = fopen(path, "rb")) || fread(magic, 1, 8, s_in) != 8 || memcmp(magic, "MVC2SESS", 8) || !r32(&ver) ||
        ver != 1 || !r32(&nfiles)) {
        fprintf(stderr, "[SESSION] cannot read %s\n", path);
        if (s_in) fclose(s_in);
        s_in = NULL;
        return;
    }
    snprintf(root, sizeof root, "%s.save", path);   /* XDG_DATA_HOME: the replay's own save, not the player's */
    snprintf(sd, sizeof sd, "%s/xboxrecomp", root);
    for (i = 0; i < nfiles; i++) {
        uint32_t ln, size;
        char name[512], full[1800];
        uint8_t *buf;
        FILE *f;
        if (!r32(&ln) || ln >= sizeof name || fread(name, 1, ln, s_in) != ln) break;
        name[ln] = 0;
        if (!r32(&size)) break;
        buf = (uint8_t *)malloc(size + 1u);
        if (!buf || fread(buf, 1, size, s_in) != size) { free(buf); break; }
        if (strstr(name, "..")) { free(buf); continue; }
        snprintf(full, sizeof full, "%s/%s", sd, name);
        { char *slash = strrchr(full, '/'); *slash = 0; mkdirs(full); *slash = '/'; }
        if ((f = fopen(full, "wb")) != NULL) { fwrite(buf, 1, size, f); fclose(f); }
        free(buf);
    }
    setenv("XDG_DATA_HOME", root, 1);
    s_replay = 1;
    read_next();
    if (s_next_type == 2) {   /* frame 0's settings: unlock all is read at boot, before any frame */
        long at = ftell(s_in);
        Settings st;
        if (fread(&st, sizeof st, 1, s_in) == 1) mvc2_unlocks_force(st.unlock & 1);
        fseek(s_in, at, SEEK_SET);
    }
    fprintf(stderr, "[SESSION] replaying %s (%u save files, save in %s)\n", path, nfiles, sd);
}

extern void mvc2_savestate_request(int what, int slot);

/* The records of this frame, up to its pad poll (type 1 is applied by mvc2_session_pad). */
static void replay_until_pads(void)
{
    while (s_next_type >= 0 && s_next_frame <= s_frame && s_next_type != 1 && s_next_type != 8) {
        if (s_next_type == 2) {
            Settings s;
            if (fread(&s, sizeof s, 1, s_in) == 1) settings_apply(&s);
        } else if (s_next_type == 3) {
            uint64_t h, now = mvc2_net_live_hash();
            if (fread(&h, 8, 1, s_in) == 1 && h != now && !s_differs) {
                s_differs = 1;
                fprintf(stderr, "[SESSION] replay differs from frame %u on (memory hash)\n", s_next_frame);
            }
        } else if (s_next_type == 4) {
            uint32_t slot;
            if (r32(&slot)) fprintf(stderr, "[SESSION] mark (F5, slot %u) at frame %u, pad poll %u\n", slot, s_next_frame, s_polls);
            if (!s_have_actions && slot >= 1) mvc2_savestate_request(1, (int)slot - 1);   /* older recordings: the save */
        } else if (s_next_type == 7) {
            uint32_t z;
            if (r32(&z)) fprintf(stderr, "[SESSION] fast forward outside a fight at frame %u: the replay may differ from here\n", s_next_frame);
        } else if (s_next_type == 6) {
            uint32_t a;
            if (r32(&a)) {
                s_have_actions = 1;
                mvc2_savestate_request((int)(a & 15), (int)(a >> 4));
                fprintf(stderr, "[SESSION] %s slot %u at frame %u\n", (a & 15) == 1 ? "save" : (a & 15) == 2 ? "load" : (a & 15) == 4 ? "win the fight, with" : "input replay of",
                        (a >> 4) + 1, s_next_frame);
            }
        } else if (s_next_type == 5) {
            uint32_t p;
            if (r32(&p) && p != s_polls && !s_differs) {
                s_differs = 1;
                fprintf(stderr, "[SESSION] replay differs at frame %u: %u pad polls, the recording had %u\n", s_next_frame, s_polls, p);
            }
        } else { s_next_type = -1; break; }
        read_next();
    }
    {   /* MVC2_REPLAY_UNTIL=<frame> (tests): the replay stops there, the pads are live from then on */
        static long until = -2;
        if (until == -2) { const char *u = getenv("MVC2_REPLAY_UNTIL"); until = u && u[0] ? atol(u) : -1; }
        if (until >= 0 && s_in && s_frame >= (uint32_t)until) s_next_type = -1;
    }
    if (s_next_type < 0 && s_in) {
        fprintf(stderr, "[SESSION] end of the recording at frame %u%s\n", s_frame, s_differs ? " (it differed)" : ", it matched");
        fclose(s_in);
        s_in = NULL;
    }
}

/* --- hooks -------------------------------------------------------------------------------------- */

/* mvc2_net_init, before the toolkit sets up the save dir. */
void mvc2_session_init(void)
{
    const char *r = getenv("MVC2_REPLAY");
    if (r && r[0]) start_replay(r);
    else if (record_setting()) start_recording();
    s_det = s_replay || s_out;
}

/* The top of each offline frame (mvc2_savestate_frame_top). */
void mvc2_session_frame_top(void)
{
    if (s_out) {
        Settings now;
        settings_now(&now);
        if (!s_have_set || memcmp(&now, &s_set, sizeof now)) {
            fputc(2, s_out); w32(s_frame); fwrite(&now, sizeof now, 1, s_out);
            s_set = now;
            s_have_set = 1;
        }
        if (s_frame % 60 == 0) {
            uint64_t h = mvc2_net_live_hash();
            fputc(3, s_out); w32(s_frame); fwrite(&h, 8, 1, s_out);
            fputc(5, s_out); w32(s_frame); w32(s_polls);
            fflush(s_out);
        }
    } else if (s_in)
        replay_until_pads();
    s_frame++;
}

/* The pad poll (mvc2_savestate_pad), before the teams' routing. */
void mvc2_session_pad(void)
{
    uint32_t *live = (uint32_t *)GP(RAW_PADS);
    int i;
    uint32_t f = s_frame ? s_frame - 1 : 0;   /* the frame whose top has run */
    s_polls++;
    uint32_t xlive[XPAD_WORDS];
    memcpy(xlive, mvc2_teams_extra_pad(0), 0x34);
    memcpy(xlive + 0x34 / 4, mvc2_teams_extra_pad(1), 0x34);
    if (s_out) {
        uint64_t mask = 0;
        uint32_t xmask = 0;
        for (i = 0; i < PAD_WORDS; i++) if (live[i] != s_pads[i]) mask |= 1ull << i;
        if (mask) {
            fputc(1, s_out); w32(f); fwrite(&mask, 8, 1, s_out);
            for (i = 0; i < PAD_WORDS; i++) if (mask >> i & 1) { w32(live[i]); s_pads[i] = live[i]; }
        }
        for (i = 0; i < XPAD_WORDS; i++) if (xlive[i] != s_xpads[i]) xmask |= 1u << i;
        if (xmask) {
            fputc(8, s_out); w32(f); w32(xmask);
            for (i = 0; i < XPAD_WORDS; i++) if (xmask >> i & 1) { w32(xlive[i]); s_xpads[i] = xlive[i]; }
        }
    } else if (s_in || s_replay == 1) {
        while (s_in && (s_next_type == 1 || s_next_type == 8) && s_next_frame <= f) {
            if (s_next_type == 1) {
                uint64_t mask;
                if (fread(&mask, 8, 1, s_in) != 1) { s_next_type = -1; break; }
                for (i = 0; i < PAD_WORDS; i++) if (mask >> i & 1) r32(&s_pads[i]);
            } else {
                uint32_t xmask;
                if (!r32(&xmask)) { s_next_type = -1; break; }
                for (i = 0; i < XPAD_WORDS; i++) if (xmask >> i & 1) r32(&s_xpads[i]);
            }
            read_next();
        }
        if (s_in) {
            memcpy(live, s_pads, sizeof s_pads);
            memcpy(mvc2_teams_extra_pad(0), s_xpads, 0x34);
            memcpy(mvc2_teams_extra_pad(1), s_xpads + 0x34 / 4, 0x34);
        }
        else if (s_replay == 1) s_replay = 2;   /* past the end: the pads are live */
    }
}

/* A savestate action (mvc2_savestate.c: 1 save, 2 load, 3 input replay) at this frame's top: a replay does it at
 * the same frame, so a session where states were loaded replays too. Record 6: u32 what | slot << 4. */
void mvc2_session_action(int what, int slot)
{
    if (!s_out) return;
    fputc(6, s_out); w32(s_frame ? s_frame - 1 : 0); w32((uint32_t)(what & 15) | (uint32_t)slot << 4);
    fflush(s_out);
}

/* Tab held outside a fight (mvc2_net_fast_now): record 7 (u32 0) at the first such frame of each hold. A replay only
 * reports it: the frames such a screen took depended on the speed, so the replay may differ from there. */
void mvc2_session_fast(void)
{
    static uint32_t last = 0xFFFFFFFFu;
    uint32_t f = s_frame ? s_frame - 1 : 0;
    if (!s_out) return;
    if (last == 0xFFFFFFFFu || f > last + 1) { fputc(7, s_out); w32(f); w32(0); fflush(s_out); }
    last = f;
}

/* F5 (mvc2_savestate.c): a mark in the recording. */
void mvc2_session_mark(int slot)
{
    if (!s_out) return;
    fputc(4, s_out); w32(s_frame ? s_frame - 1 : 0); w32((uint32_t)slot + 1u);
    fflush(s_out);
    fprintf(stderr, "[SESSION] mark at frame %u (pad poll %u)\n", s_frame ? s_frame - 1 : 0, s_polls);
}
#endif
