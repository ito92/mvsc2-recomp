/*
 * mvc2_mugen.c -- MUGEN characters in MvC2: the MUGEN runtime (src/mugen) plays a character in a fight in place of a
 * stand-in fighter the game runs as usual everywhere else.
 *
 * The characters: the first .def of each folder in data/mugen/chars beside the game (Android: there, else in its data folder;
 * MVC2_MUGEN_DIR: another folder). The first one
 * gets a cell on the character select grid, the empty corner at row 6, column 0, offline only.
 *
 * Select screen. The cell holds the stand-in's character id (Ken, STANDIN), so the cursor stops on it and the game
 * takes the pick as Ken. A pick made with the cursor there marks that team member as the MUGEN character
 * (MVC2_SELECT_PICKS: bit m when member m is picked).
 *
 * Fight. While the stand-in is on screen and alive, its own per-fighter update is replaced by the MUGEN character's
 * (mvc2_mugen_fighter_update, from recomp_manual.c): its input, the MUGEN world's tick, and then the stand-in's
 * structure made to match. The structure keeps everything the game reads of it each frame:
 *   +0x34/+0x38 position, +0x120 and +0x140 facing, +0x434 health (MUGEN life 1000 = 144),
 *   +0x1D4 the box list (+0 an attack box, +4..+0xA four hurt boxes, indices into +0x180's table of 8-byte boxes:
 *   x, half width, y, half height, int16, in units of the fighter's scale (+0x50, +0x54) times 5/3 (0x2CDE90) and
 *   15/7 (0x2C7BDC); x points backwards: forward is -x; y points up from the feet, so a box above them is negative),
 *   +0x184 the attack table (0x1C bytes an attack: +0 damage, +1 launch and knock-down bits, +2 low and overhead,
 *   +5 hit stop, +8 hit stun) and +0x1B5 the attack in it.
 * The game's own collision (sub_0009E0A0, after the updates) then hits with them and is hit by them: the push between
 * the two (the table's push boxes at +0x7E0, kept), its hits on the opponents (their hit reactions and damage are the
 * game's own) and theirs on the stand-in, which leave +0x1B3 set and +0x1C8 the attacker for the next frame.
 * The stand-in's drawing is hidden (its palettes, mvc2_mugen_hidden_palettes) and the MUGEN character drawn there.
 * When a hit would knock the MUGEN character out, the stand-in gets its own update back with 1 health and the hit
 * still pending: the game knocks it out and goes on to the next team member as for any fighter.
 *
 * Not yet: the MUGEN character calling assists and tagging out (its point's update is not the game's), its sounds,
 * throws on MvC2 fighters (MUGEN binds them), and in netplay (both PCs would need the same characters).
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <windows.h>
#include "mvc2_mugen.h"
#include "mvc2_fighters.h"
#include "mugen/mugen.h"

#include <sys/stat.h>
#ifdef _WIN32
#else
#include <dirent.h>
#endif

extern ptrdiff_t g_xbox_mem_offset;
#define GP(a) ((uint8_t *)g_xbox_mem_offset + (uint32_t)(a))
static uint32_t K32(uint32_t a) { uint32_t v; memcpy(&v, GP(a), 4); return v; }
static void W32(uint32_t a, uint32_t v) { memcpy(GP(a), &v, 4); }
static float KF(uint32_t a) { float v; memcpy(&v, GP(a), 4); return v; }
static void WF(uint32_t a, float v) { memcpy(GP(a), &v, 4); }
static void W16(uint32_t a, int v) { int16_t s = (int16_t)v; memcpy(GP(a), &s, 2); }

#define STANDIN      0x27u           /* Ken */
#define GRID_CELL    0x002E3FF8u     /* the select grid (8 x 8 ids from 0x2E3FC8): row 6, column 0, 0xFF empty */
#define SEL_COL      0x005C9DC4u
#define SEL_ROW      0x005C9DC6u
#define POINTS       0x005F8ED8u     /* each side's team order: 3 fighter pointers, side 1 from +0xC */
#define PAL_TABLE    0x00373AA4u     /* a slot's 16 palettes (guest addresses): +slot * 0x4C0 + n * 0x4C */
#define PAUSED       0x005FA280u     /* u8: 1 while the pause menu is open (found by a diff) */
#define ROUND_PHASE  0x005F8EC0u     /* u8: the round's phase, 4 from "FIGHT!" on (below it, the intro and READY) */
#define INREC        0x00600940u     /* the sides' input records, 0x18 each: +0 the buttons held */
#define S            2.0             /* MUGEN units (a 320-wide screen) to the game's (640) */
#define GROUND_Y     444.0           /* the screen row of the ground at the camera's resting height */
#define CAM          0x005C9E4Cu     /* the camera: x, y */
#define CAM_Y_REST   95.0f
#define MUGEN_MAXOTHER_ 8

static MugenDef *s_def[8];
static int s_ndef = -1;
static int s_mugen_member[2][3];     /* team member picked as the MUGEN character (index + 1 into s_def), 0 none */
static int s_mugen_pal[2][3];        /* its palette (1-6), from the button that picked it, as the game's colors; 0 not known */
static int s_sel_button[2];          /* the side's last button pressed on the select screen: that palette */
static uint8_t s_prev_picks[2];
static int s_sel_hover[2];           /* a side's cursor is on the MUGEN cell */
static int s_test;                   /* MVC2_MUGEN_TEST: whoever plays that slot is the stand-in */

/* A fight */
typedef struct {
    int on;                          /* this slot's stand-in is played by s_def[def] */
    int def;
    int drive;                       /* the MUGEN character plays it now */
    int shown;                       /* its MUGEN character is drawn (driving, or knocked out and lying there) */
    int ko;                          /* knocked out: the game's own from then on */
    int32_t last_hp;                 /* the health it was given last frame */
    int hold;                        /* frames since a tag went to the game (0: none) */
    int arm;                         /* an assist call armed: frames since the press (0: none) */
    int rel;                         /* the assist button let go: frames left of the game's update */
    struct Chain { uint32_t as; int state, armed; } chain[2];   /* light punch, light kick (mugen_input) */
    uint16_t last_in;                /* the game's input record last frame */
    int pass;                        /* this frame the game's own update runs: an assist call or a tag asked for */
    int intro;                       /* playing its intro (before the game's fighter updates run) */
    int tagged;                      /* it left on a tag: placed in the air, falling, when back */
    int tagout;                      /* tagged out: the stand-in leaves on its own, the MUGEN character parked */
    int assist, assist_t;            /* a partner's assist: the MUGEN character shown where the stand-in is */
    int win;                         /* the fight is won: 1 on its way to its win pose (180), 2 posing */
    MugenChar *c;
    uint32_t mem;                    /* guest: box table (0x1000), box list (+0x1000), attack table (+0x1100) */
    uint32_t orig_180, orig_184, orig_1d4;
    float last_x;
    uint32_t in;                     /* its MUGEN input this frame */
    int guarding;                    /* the stand-in made to guard (fighter_update) */
    int play, play_t;                /* an assist from a recorded move (s_arec): playing it, frames so far; type + 1 */
    int played;                      /* this assist's move done: the game takes the stand-in out */
    int pend_victim;                 /* a hit the MUGEN character made, for the game's collision this frame */
    int pend_state;                  /* the state the pending hit was made in (damage.txt's "state N") */
    int jug_victim, jug_t, jug_state; /* the victim of its move's lifting hit (slot + 1), frames left, the move's state */
    int taunted;                     /* its assist's move done, its taunt played */
    int hold_victim, hold_t, hold_base; float hold_dx;   /* TargetState's victim (slot + 1), held in reach while the move goes on */
    MugenHitDef pend;
} Slot;
static Slot s_slot[6];
static MugenWorld *s_world;
static uint32_t s_frame, s_ticked;
static uint32_t s_pause_until;
static int s_cut_slot = -1;          /* a hyper's cut-in: the slot whose hyper (its SuperPause), from s_cut_start */
static uint32_t s_cut_start, s_cut_len;
static uint32_t s_update_frame;     /* the last frame the game ran any fighter's update: a fight is on screen */
static int s_training;               /* the game refills health (training): no knock-outs */
static int32_t s_seen_hp[6];
static int s_other_slot[MUGEN_MAXOTHER_];

static CRITICAL_SECTION s_lock;
static int s_lock_init;
#define NQ 160
static Mvc2MugenQuad s_q[2][NQ];
static int s_nq[2];

static void lock(void) { if (!s_lock_init) { InitializeCriticalSection(&s_lock); s_lock_init = 1; } EnterCriticalSection(&s_lock); }
static void unlock(void) { LeaveCriticalSection(&s_lock); }

/* ---- assists made from a character's own moves (DEBUG > MUGEN ASSIST REC) --------------------------------------
 * In a fight, with a type armed (mvc2_mugen_assist_rec_set), the next move the MUGEN point character makes is taken
 * down: its input each frame, directions as forward and back, from the first press until it stands with control again
 * (it got hit: dropped). It becomes that assist type (alpha, beta, gamma: the one picked for it on the select screen)
 * and is written to mvc2_assists.txt in the character's folder, one line a type:
 *   alpha = D D+F F+x -*12        (+ joins a frame's buttons, - none, *N the same N frames; U D B F a b c x y z s)
 * Called as an assist, the character comes in as the game brings its stand-in, and from the frame the stand-in would
 * attack it plays the move itself (its hits, its movement), the game's update held; then the game takes it out, the
 * rest of the stand-in's own attack harmless (its attack boxes taken away). */
#define REC_MAX 600
typedef struct { int n; uint16_t in[REC_MAX]; } AssistRec;   /* MUGEN_IN_* bits, L = back and R = forward */
static AssistRec s_arec[8][3];
static char s_def_dir[8][640];
static time_t s_asst_mtime[8];   /* the assists file as last read or written: one saved since is read again */
static time_t file_mtime(const char *path) { struct stat sb; return stat(path, &sb) == 0 ? sb.st_mtime : 0; }
static int s_rec_arm = -1;           /* the type the next move becomes, -1 none */
static int s_rec_on, s_rec_attack, s_rec_def;
static AssistRec s_rec_cur;
static const char *const k_type_name[3] = { "alpha", "beta", "gamma" };
static const char k_btn_ch[] = "UDBFabcxyzs";   /* MUGEN_IN_ bits 0-10, L = B, R = F */

static void rec_notice(const char *m)   /* the launcher menu's line at the top left (none on Windows) */
{
#ifdef _WIN32
    fprintf(stderr, "[MUGEN] %s\n", m);
#else
    extern void mvc2_menu_notice(const char *t);
    mvc2_menu_notice(m);
#endif
}

static uint32_t rel_turn(uint32_t in, int facing)   /* screen <-> forward/back (its own inverse) */
{
    if (facing < 0) in = (in & ~(uint32_t)(MUGEN_IN_L | MUGEN_IN_R)) | ((in & MUGEN_IN_L) ? MUGEN_IN_R : 0) | ((in & MUGEN_IN_R) ? MUGEN_IN_L : 0);
    return in;
}

static void assists_save(int def)
{
    char path[700];
    FILE *f;
    int t, i;
    snprintf(path, sizeof path, "%s/mvc2_assists.txt", s_def_dir[def]);
    if (!(f = fopen(path, "w"))) { fprintf(stderr, "[MUGEN] cannot write %s\n", path); return; }
    fprintf(f, "; MvC2 assists for %s, from the launcher menu's DEBUG > MUGEN ASSIST REC.\n", mugen_def_name(s_def[def]));
    fprintf(f, "; Each frame's buttons: U D B F (back, forward) a b c x y z s joined by +, - for none; *N: N frames.\n");
    for (t = 0; t < 3; t++) {
        const AssistRec *r = &s_arec[def][t];
        if (!r->n) continue;
        fprintf(f, "%s =", k_type_name[t]);
        for (i = 0; i < r->n; ) {
            int run = 1, b, any = 0;
            while (i + run < r->n && r->in[i + run] == r->in[i]) run++;
            fputc(' ', f);
            for (b = 0; b < 11; b++) if (r->in[i] & (1u << b)) { if (any) fputc('+', f); fputc(k_btn_ch[b], f); any = 1; }
            if (!any) fputc('-', f);
            if (run > 1) fprintf(f, "*%d", run);
            i += run;
        }
        fputc('\n', f);
    }
    fclose(f);
    s_asst_mtime[def] = file_mtime(path);
    fprintf(stderr, "[MUGEN] assists written to %s\n", path);
}

static void assists_load(int def)
{
    char path[700], line[8192];
    FILE *f;
    snprintf(path, sizeof path, "%s/mvc2_assists.txt", s_def_dir[def]);
    memset(s_arec[def], 0, sizeof s_arec[def]);
    if (!(f = fopen(path, "r"))) return;
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '='), *tok;
        int t;
        AssistRec *r;
        if (line[0] == ';' || !eq) continue;
        for (t = 0; t < 3; t++) if (!strncmp(line, k_type_name[t], strlen(k_type_name[t]))) break;
        if (t == 3) continue;
        r = &s_arec[def][t];
        r->n = 0;
        for (tok = strtok(eq + 1, " \t\r\n"); tok; tok = strtok(NULL, " \t\r\n")) {
            uint16_t m = 0;
            int run = 1, k;
            char *c;
            for (c = tok; *c && *c != '*'; c++) { const char *b = strchr(k_btn_ch, *c); if (b) m |= (uint16_t)(1u << (b - k_btn_ch)); }
            if (*c == '*') run = atoi(c + 1);
            m &= (uint16_t)~MUGEN_IN_S;                        /* Start: the menu's */
            if (!m && !r->n) continue;                         /* the wait before the move (older files) */
            for (k = 0; k < run && r->n < REC_MAX; k++) r->in[r->n++] = m;
        }
        fprintf(stderr, "[MUGEN] %s: assist %s, %d frames\n", mugen_def_name(s_def[def]), k_type_name[t], r->n);
    }
    fclose(f);
}

/* ---- damage.txt: a character's damage, by move ----------------------------------------------------------------------
 * mvc2_damage.txt in the character's folder, made on the first start with every state that can hit: multipliers on
 * each hit's MUGEN damage (a character's life is 1000 there, the game's 144), all of the lines that apply multiplied
 * together. Saved, it applies at once (the game looks at the file twice a second; the assists file too). */
#define DMG_MAX 256
typedef struct { int show, n; double all, cls[3]; int st[DMG_MAX]; double k[DMG_MAX]; } DmgTune;
static DmgTune s_dmg[8];
static time_t s_dmg_mtime[8];
static const char k_dmg_file[] = "mvc2_damage.txt";

static double dmg_mult(int def, int state, int attr_class)
{
    const DmgTune *t = &s_dmg[def & 7];
    double k = t->all;
    int i;
    if (attr_class & 4) k *= t->cls[2]; else if (attr_class & 2) k *= t->cls[1]; else k *= t->cls[0];
    for (i = 0; i < t->n; i++) if (t->st[i] == state) { k *= t->k[i]; break; }
    return k;
}

/* the .cmd's "[State -1, Name]" ChangeStates: a move's name by its state, "" none */
/* a .cmd command ("~D, DF, F, x") the way the game's command lists write it: D DF F + LP (x LP, y MP, z HP, a LK,
 * b MK, c HK: the medium ones are the light after a light) */
static void cmd_pretty(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    int ntok = 0;
    out[0] = 0;
    while (*in && o + 8 < cap) {
        char tok[32];
        size_t k = 0;
        while (*in == ' ' || *in == '\t' || *in == ',' || *in == '\r' || *in == '\n') in++;
        while (*in && *in != ',' && k + 1 < sizeof tok) { if (*in != ' ' && *in != '\t' && *in != '\r' && *in != '\n') tok[k++] = *in; in++; }
        tok[k] = 0;
        if (!k) continue;
        {
            char *t = tok, buf[48] = "";
            size_t b = 0;
            int button = 0;
            while (*t == '~' || *t == '$' || *t == '/' || *t == '>' || (*t >= '0' && *t <= '9')) t++;   /* release, hold, charge time */
            for (; *t && b + 6 < sizeof buf; t++) {
                static const char *k_btn[] = { "LP", "MP", "HP", "LK", "MK", "HK" };
                const char *nm = NULL;
                switch (*t) {
                case 'x': nm = k_btn[0]; break; case 'y': nm = k_btn[1]; break; case 'z': nm = k_btn[2]; break;
                case 'a': nm = k_btn[3]; break; case 'b': nm = k_btn[4]; break; case 'c': nm = k_btn[5]; break;
                case 's': nm = "START"; break;
                }
                if (nm) { button = 1; b += (size_t)snprintf(buf + b, sizeof buf - b, "%s", nm); }
                else if (*t == '~' || *t == '$' || *t == '/' || *t == '>') {}
                else buf[b++] = *t, buf[b] = 0;
            }
            if (!button) {   /* a direction: its arrow (UTF-8) */
                static const struct { const char *k, *arrow; } k_dir[] = {
                    { "DF", "\xE2\x86\x98" }, { "DB", "\xE2\x86\x99" }, { "UF", "\xE2\x86\x97" }, { "UB", "\xE2\x86\x96" },
                    { "D", "\xE2\x86\x93" }, { "U", "\xE2\x86\x91" }, { "F", "\xE2\x86\x92" }, { "B", "\xE2\x86\x90" } };
                int d;
                for (d = 0; d < 8; d++) if (!strcmp(buf, k_dir[d].k)) { snprintf(buf, sizeof buf, "%s", k_dir[d].arrow); break; }
            }
            o += (size_t)snprintf(out + o, cap - o, "%s%s", ntok ? (button ? " + " : "") : "", buf);
            ntok++;
        }
    }
}

/* a [State -1]'s line: the commands its triggers ask for (command = "name"; not the != ones) */
static void blk_cmds(const char *l, char (*out)[32], int *n)
{
    const char *k;
    if (*l == ';') return;
    for (k = strstr(l, "command"); k && *n < 4; k = strstr(k + 7, "command")) {
        const char *p2 = k + 7, *q1, *q2;
        int j, dup = 0;
        while (*p2 == ' ' || *p2 == '\t') p2++;
        if (*p2 != '=') continue;
        q1 = strchr(p2, '"'); q2 = q1 ? strchr(q1 + 1, '"') : NULL;
        if (!q1 || !q2 || q2 - q1 - 1 >= 32 || q2 == q1 + 1) continue;
        for (j = 0; j < *n; j++) if (!strncmp(out[j], q1 + 1, (size_t)(q2 - q1 - 1)) && !out[j][q2 - q1 - 1]) dup = 1;
        if (dup) continue;
        memcpy(out[*n], q1 + 1, (size_t)(q2 - q1 - 1)); out[*n][q2 - q1 - 1] = 0; (*n)++;
    }
}

/* how hard a .cmd command is with the game's buttons: two buttons together with a medium in them (MP and MK come
 * from a chain, never with another) or LP+LK (the game's tag) */
static int cmd_penalty(const char *text)
{
    const char *last = strrchr(text, ','), *p;
    int n = 0, med = 0, x = 0, a = 0;
    for (p = last ? last + 1 : text; *p; p++) {
        if (*p == 'x' || *p == 'y' || *p == 'z' || *p == 'a' || *p == 'b' || *p == 'c') n++;
        if (*p == 'y' || *p == 'b') med = 1;
        if (*p == 'x') x = 1;
        if (*p == 'a') a = 1;
    }
    return (n > 1 && med) + 2 * (x && a);
}

static void cmd_names(int def, int *no, char (*name)[40], char (*input)[48], char (*cmdname)[32], int *n, int max)
{
    static char cname[256][32], cinput[256][48];
    static int cpen[256];
    int ncmd = 0, nbc = 0;
    char path[700], line[512], cur[40] = "", lastname[32] = "", bc[4][32];
    FILE *f;
#ifdef _WIN32
    WIN32_FIND_DATAA fd;
    HANDLE h;
    snprintf(path, sizeof path, "%s\\*.cmd", s_def_dir[def]);
    if ((h = FindFirstFileA(path, &fd)) == INVALID_HANDLE_VALUE) return;
    snprintf(path, sizeof path, "%s\\%s", s_def_dir[def], fd.cFileName);
    FindClose(h);
#else
    DIR *dd = opendir(s_def_dir[def]);
    struct dirent *e;
    path[0] = 0;
    while (dd && (e = readdir(dd)) != NULL) {
        size_t l = strlen(e->d_name);
        if (l > 4 && !strcasecmp(e->d_name + l - 4, ".cmd")) { snprintf(path, sizeof path, "%s/%s", s_def_dir[def], e->d_name); break; }
    }
    if (dd) closedir(dd);
#endif
    if (!path[0] || !(f = fopen(path, "r"))) return;
    while (fgets(line, sizeof line, f)) {
        char *c = line;
        line[strcspn(line, "\r\n")] = 0;
        while (*c == ' ' || *c == '\t') c++;
        if (!cur[0] && (!strncasecmp(c, "name", 4) || !strncasecmp(c, "command", 7))) {   /* [Command]: name, then its keys (a name's first) */
            char *q1 = strchr(c, '"'), *q2 = q1 ? strchr(q1 + 1, '"') : NULL, *eq = strchr(c, '=');
            if (!strncasecmp(c, "name", 4) && q1 && q2 && q2 - q1 - 1 < 32) { memcpy(lastname, q1 + 1, (size_t)(q2 - q1 - 1)); lastname[q2 - q1 - 1] = 0; continue; }
            if (!strncasecmp(c, "command", 7) && lastname[0] && eq && ncmd < 256) {
                int j, dup = -1, pen;
                char *e2 = eq + 1, *sc = strchr(e2, ';');
                if (sc) *sc = 0;
                pen = cmd_penalty(e2);
                for (j = 0; j < ncmd; j++) if (!strcmp(cname[j], lastname)) dup = j;
                if (dup < 0) { snprintf(cname[ncmd], 32, "%s", lastname); cmd_pretty(e2, cinput[ncmd], 48); cpen[ncmd] = pen; ncmd++; }
                else if (pen < cpen[dup]) { cmd_pretty(e2, cinput[dup], 48); cpen[dup] = pen; }   /* one the game's buttons can do */
                lastname[0] = 0;
                continue;
            }
        }
        if (*c == '[') {
            char *comma = strchr(c, ','), *end = strchr(c, ']');
            cur[0] = 0; nbc = 0;
            if (comma && end && comma < end && !strncasecmp(c + 1, "state -1", 8)) {
                size_t k;
                comma++; while (*comma == ' ') comma++;
                for (k = 0; k + 1 < sizeof cur && comma + k < end; k++) cur[k] = comma[k];
                cur[k] = 0;
            }
            continue;
        }
        if (!cur[0]) continue;
        blk_cmds(c, bc, &nbc);
        if (!strncasecmp(c, "value", 5) && *n < max) {
            char *eq = strchr(c, '='), excmd[32] = "";
            int vals[2], nv = 0, vi;
            if (!eq) continue;
            eq++; while (*eq == ' ' || *eq == '\t') eq++;
            if (!strncasecmp(eq, "ifelse", 6)) {   /* Ifelse(command = "XEX" && ..., 1350, 1300): both, the first the EX one */
                char *o = strchr(eq, '('), *p2;
                int depth = 0, comma[8], nc2 = 0;
                if (!o) continue;
                for (p2 = o; *p2; p2++) {
                    if (*p2 == '(') depth++;
                    else if (*p2 == ')') { if (--depth == 0) break; }
                    else if (*p2 == ',' && depth == 1 && nc2 < 8) comma[nc2++] = (int)(p2 - eq);
                }
                if (nc2 != 2) continue;
                vals[0] = atoi(eq + comma[0] + 1); vals[1] = atoi(eq + comma[1] + 1);
                nv = 2;
                {   /* the condition's command */
                    char cond[256];
                    int l = comma[0] - (int)(o - eq) - 1, cn = 0;
                    char cc[4][32];
                    if (l > 255) l = 255;
                    memcpy(cond, o + 1, (size_t)(l > 0 ? l : 0)); cond[l > 0 ? l : 0] = 0;
                    blk_cmds(cond, cc, &cn);
                    if (cn) snprintf(excmd, 32, "%s", cc[0]);
                }
            } else { vals[0] = atoi(eq); nv = 1; }
            for (vi = 0; vi < nv && *n < max; vi++) {
            int v = vals[vi], j, dup = 0;
            if (v <= 0) continue;
            for (j = 0; j < *n; j++) if (no[j] == v) dup = 1;
            if (!dup) {
                /* the block's lines after the value too, then: a held direction (hold...) and the move's own */
                long at = ftell(f);
                char l2[512];
                const char *hold = NULL, *act = NULL;
                while (fgets(l2, sizeof l2, f)) {
                    char *k = l2;
                    while (*k == ' ' || *k == '\t') k++;
                    if (*k == '[') break;
                    blk_cmds(k, bc, &nbc);
                }
                fseek(f, at, SEEK_SET);
                no[*n] = v; input[*n][0] = 0; if (cmdname) cmdname[*n][0] = 0;
                if (nv == 2 && excmd[0]) snprintf(name[*n], 40, vi == 0 ? "%.33s (EX)" : "%.39s", cur);   /* the EX one: its command */
                else snprintf(name[*n], 40, "%s", cur);
                for (j = 0; j < nbc; j++) {
                    int q;
                    if (nv == 2 && excmd[0] && (vi == 0) != !strcmp(bc[j], excmd)) continue;
                    for (q = 0; q < ncmd && strcmp(cname[q], bc[j]); q++) {}
                    if (q == ncmd || !cinput[q][0]) continue;
                    if (!strncasecmp(bc[j], "hold", 4)) { if (!hold) hold = cinput[q]; }
                    else if (!act) { act = cinput[q]; if (cmdname) snprintf(cmdname[*n], 32, "%s", bc[j]); }
                }
                if (hold && act) snprintf(input[*n], 48, "%s + %s", hold, act);
                else if (act || hold) snprintf(input[*n], 48, "%s", act ? act : hold);
                (*n)++;
            }
            }
        }
    }
    fclose(f);
}

static void dmg_template(int def, const char *path)
{
    int st[DMG_MAX], ns = mugen_def_hit_states(s_def[def], st, DMG_MAX), cno[512], nc = 0, i, j;
    static char cname[512][40], cin[512][48];
    FILE *f = fopen(path, "w");
    if (!f) return;
    cmd_names(def, cno, cname, cin, NULL, &nc, 512);
    fprintf(f, "; MvC2 damage for %s. Saved changes apply at once in a fight.\n", mugen_def_name(s_def[def]));
    fprintf(f, "; Each hit's damage is its MUGEN damage times these (every line that applies, multiplied).\n");
    fprintf(f, "; A MUGEN character's life is 1000, so damage 100 is 10%% of the game's health bar. The game's own\n");
    fprintf(f, "; combo scaling still lowers the later hits of a combo.\n");
    fprintf(f, "; show = 1: each hit's state and damage at the top left of the screen, to find the line for it.\n");
    fprintf(f, "; Inputs facing right. MP and MK: a light attack after a light attack.\n");
    fprintf(f, "; (follow-up): a state the move goes on into by itself (its next hits, its fireball), no input of its own.\n\n");
    fprintf(f, "show = 0\nall = 1.0\nnormal = 1.0\nspecial = 1.0\nhyper = 1.0\n\n");
    fprintf(f, "; One line a move: state N = multiplier. Remove the ';' to use one.\n");
    for (i = 0; i < ns; i++) {
        const char *nm = "", *in = "";
        int best = -1;
        for (j = 0; j < nc; j++) if (cno[j] == st[i]) { nm = cname[j]; in = cin[j]; }
        if (!nm[0])   /* a part of a move (its next state, its fireball): the move's whose state is just before */
            for (j = 0; j < nc; j++) if (cno[j] <= st[i] && st[i] - cno[j] < 50 && (best < 0 || cno[j] > cno[best])) best = j;
        if (nm[0] && in[0]) fprintf(f, ";state %d = 1.0      ; %s: %s\n", st[i], nm, in);
        else if (nm[0]) fprintf(f, ";state %d = 1.0      ; %s\n", st[i], nm);
        else if (best >= 0 && cin[best][0]) fprintf(f, ";state %d = 1.0      ; %s: %s (follow-up)\n", st[i], cname[best], cin[best]);
        else if (best >= 0) fprintf(f, ";state %d = 1.0      ; %s (follow-up)\n", st[i], cname[best]);
        else fprintf(f, ";state %d = 1.0\n", st[i]);
    }
    fclose(f);
    fprintf(stderr, "[MUGEN] %s written\n", path);
}

static void dmg_load(int def)
{
    char path[700], line[256];
    FILE *f;
    DmgTune *t = &s_dmg[def];
    snprintf(path, sizeof path, "%s/%s", s_def_dir[def], k_dmg_file);
    if (!file_mtime(path)) dmg_template(def, path);
    memset(t, 0, sizeof *t);
    t->all = t->cls[0] = t->cls[1] = t->cls[2] = 1.0;
    s_dmg_mtime[def] = file_mtime(path);
    if (!(f = fopen(path, "r"))) return;
    while (fgets(line, sizeof line, f)) {
        char *c = line, *eq;
        double v;
        while (*c == ' ' || *c == '\t') c++;
        if (*c == ';' || !(eq = strchr(c, '='))) continue;
        v = atof(eq + 1);
        if (!strncasecmp(c, "show", 4)) t->show = v != 0;
        else if (!strncasecmp(c, "all", 3)) t->all = v;
        else if (!strncasecmp(c, "normal", 6)) t->cls[0] = v;
        else if (!strncasecmp(c, "special", 7)) t->cls[1] = v;
        else if (!strncasecmp(c, "hyper", 5)) t->cls[2] = v;
        else if (!strncasecmp(c, "state", 5) && t->n < DMG_MAX) { t->st[t->n] = atoi(c + 5); t->k[t->n] = v; t->n++; }
    }
    fclose(f);
    fprintf(stderr, "[MUGEN] %s: damage all %.2f normal %.2f special %.2f hyper %.2f, %d moves\n", mugen_def_name(s_def[def]), t->all, t->cls[0], t->cls[1], t->cls[2], t->n);
}

/* ---- mvc2_moves.txt: more inputs for the character's moves (MvC2's hyper input, a direction and two buttons) ---- */

static const char k_moves_file[] = "mvc2_moves.txt";
static time_t s_moves_mtime[8];
static int s_taunt[8];               /* the character's taunt state (its move named Taunt), 0 none */

/* an input as the files write it (arrows or D DF F, then + and LP MP HP LK MK HK) as a .cmd's: "D, DF, F, a+c" */
static int input_to_cmd(const char *in, char *out, size_t cap, int *ndir)
{
    static const struct { const char *arrow, *dir; } k_ar[] = {
        { "\xE2\x86\x93", "D" }, { "\xE2\x86\x98", "DF" }, { "\xE2\x86\x92", "F" }, { "\xE2\x86\x99", "DB" },
        { "\xE2\x86\x90", "B" }, { "\xE2\x86\x96", "UB" }, { "\xE2\x86\x91", "U" }, { "\xE2\x86\x97", "UF" } };
    static const struct { const char *nm; char b; } k_bt[] = {
        { "LP", 'x' }, { "MP", 'y' }, { "HP", 'z' }, { "LK", 'a' }, { "MK", 'b' }, { "HK", 'c' } };
    size_t o = 0;
    int nb = 0, i;
    char btn[8];
    *ndir = 0; out[0] = 0;
    while (*in) {
        if (*in == ' ' || *in == '\t' || *in == ',' || *in == '+') { in++; continue; }
        for (i = 0; i < 8; i++) if (!strncmp(in, k_ar[i].arrow, 3)) break;
        if (i < 8) { o += (size_t)snprintf(out + o, cap - o, "%s%s", o ? ", " : "", k_ar[i].dir); in += 3; (*ndir)++; continue; }
        {
            char w[8];
            size_t k = 0;
            while (((*in >= 'A' && *in <= 'Z') || (*in >= 'a' && *in <= 'z')) && k < sizeof w - 1) w[k++] = (char)(*in++ & ~32);
            w[k] = 0;
            if (!k) return -1;   /* something else */
            for (i = 0; i < 6 && strcmp(w, k_bt[i].nm); i++) {}
            if (i < 6) { if (nb < 7) btn[nb++] = k_bt[i].b; continue; }
            if (!strcmp(w, "D") || !strcmp(w, "DF") || !strcmp(w, "F") || !strcmp(w, "DB") || !strcmp(w, "B") ||
                !strcmp(w, "UB") || !strcmp(w, "U") || !strcmp(w, "UF")) {
                o += (size_t)snprintf(out + o, cap - o, "%s%s", o ? ", " : "", w); (*ndir)++; continue;
            }
            return -1;
        }
    }
    if (!nb) return -1;   /* a button at the end, always */
    o += (size_t)snprintf(out + o, cap - o, "%s", o ? ", " : "");
    for (i = 0; i < nb && o + 3 < cap; i++) { if (i) out[o++] = '+'; out[o++] = btn[i]; }
    out[o] = 0;
    return 0;
}

static void moves_template(int def, const char *path)
{
    static int no[512];
    static char nm[512][40], in[512][48], cn[512][32];
    char taken[8][48];
    int n = 0, i, j, nt = 0;
    FILE *f;
    cmd_names(def, no, nm, in, cn, &n, 512);
    if (!(f = fopen(path, "w"))) return;
    fprintf(f, "; More inputs for %s's moves, the MvC2 way. Saved changes apply at once.\n", mugen_def_name(s_def[def]));
    fprintf(f, "; A line: <input> = <move>. The input in arrows (\xE2\x86\x93\xE2\x86\x98\xE2\x86\x92 \xE2\x86\x99\xE2\x86\x90 \xE2\x86\x96\xE2\x86\x91\xE2\x86\x97) or letters (D DF F DB B UB U UF), then + and the buttons\n");
    fprintf(f, "; (LP HP LK HK; LP+HP both punches, LK+HK both kicks; MP MK a light after a light). Facing right.\n");
    fprintf(f, "; The move by its name in the list at the end. A move keeps its own input too; up to %d lines.\n\n", MUGEN_EXTRA_CMDS);
    for (i = 0; i < n; i++) {   /* the supers with a double motion and one button: that motion once, with two buttons */
        const char *p = in[i], *plus;
        char once[48], def_in[48];
        size_t half;
        if (no[i] < 3000 || no[i] >= 4000 || !cn[i][0] || strstr(nm[i], "Air") || strstr(nm[i], "MAX")) continue;
        plus = strstr(p, " + ");
        if (!plus || strchr(plus + 3, '+')) continue;
        half = (size_t)(plus - p) / 2;
        if (!half || (size_t)(plus - p) != half * 2 || strncmp(p, p + half, half) || half >= sizeof once) continue;
        memcpy(once, p, half); once[half] = 0;
        snprintf(def_in, sizeof def_in, "%s + %s", once, plus[4] == 'P' ? "LP+HP" : "LK+HK");
        for (j = 0; j < nt && strcmp(taken[j], def_in); j++) {}
        if (j < nt || nt == 8) continue;
        snprintf(taken[nt++], 48, "%s", def_in);
        fprintf(f, "%s = %s\n", def_in, nm[i]);
    }
    fprintf(f, "\n; The moves and their own inputs:\n");
    for (i = 0; i < n; i++) {
        for (j = 0; j < i && strcmp(nm[j], nm[i]); j++) {}
        if (j == i && in[i][0] && cn[i][0]) fprintf(f, ";   %s: %s\n", nm[i], in[i]);
    }
    fclose(f);
    fprintf(stderr, "[MUGEN] %s written\n", path);
}

static void moves_load(int def)
{
    static int no[512];
    static char nm[512][40], in[512][48], cn[512][32];
    char path[700], line[256];
    int n = 0, k = 0, i;
    FILE *f;
    snprintf(path, sizeof path, "%s/%s", s_def_dir[def], k_moves_file);
    if (!file_mtime(path)) moves_template(def, path);
    s_moves_mtime[def] = file_mtime(path);
    cmd_names(def, no, nm, in, cn, &n, 512);
    for (i = 0, s_taunt[def] = 0; i < n; i++) if (!strcasecmp(nm[i], "Taunt")) s_taunt[def] = no[i];
    if ((f = fopen(path, "r")) != NULL) {
        while (fgets(line, sizeof line, f) && k < MUGEN_EXTRA_CMDS) {
            char *c = line, *eq, *name, *e, text[160];
            int nd;
            line[strcspn(line, "\r\n;")] = 0;
            while (*c == ' ' || *c == '\t') c++;
            if (!*c || !(eq = strchr(c, '='))) continue;
            *eq = 0; name = eq + 1;
            while (*name == ' ' || *name == '\t') name++;
            e = name + strlen(name);
            while (e > name && (e[-1] == ' ' || e[-1] == '\t')) *--e = 0;
            for (i = 0; i < n && (strcasecmp(nm[i], name) || !cn[i][0]); i++) {}
            if (i == n) { fprintf(stderr, "[MUGEN] %s: no move \"%s\"\n", k_moves_file, name); continue; }
            if (input_to_cmd(c, text, sizeof text, &nd) != 0) { fprintf(stderr, "[MUGEN] %s: cannot read the input \"%s\"\n", k_moves_file, c); continue; }
            if (mugen_def_set_command(s_def[def], k, cn[i], text, nd > 3 ? 24 : 15) == 0) {
                fprintf(stderr, "[MUGEN] %s: %s also with %s (%s)\n", mugen_def_name(s_def[def]), nm[i], text, cn[i]);
                k++;
            }
        }
        fclose(f);
    }
    for (i = k; i < MUGEN_EXTRA_CMDS; i++) mugen_def_set_command(s_def[def], i, NULL, NULL, 0);
}

/* twice a second: a file saved since, read again */
static void tune_watch(void)
{
    static uint32_t last;
    int d;
    char path[700];
    if (s_frame - last < 30) return;
    last = s_frame;
    for (d = 0; d < s_ndef; d++) {
        time_t m;
        snprintf(path, sizeof path, "%s/%s", s_def_dir[d], k_dmg_file);
        if ((m = file_mtime(path)) != s_dmg_mtime[d]) { dmg_load(d); rec_notice("DAMAGE FILE RELOADED"); }
        snprintf(path, sizeof path, "%s/%s", s_def_dir[d], k_moves_file);
        if ((m = file_mtime(path)) != s_moves_mtime[d]) { moves_load(d); rec_notice("MOVES FILE RELOADED"); }
        snprintf(path, sizeof path, "%s/mvc2_assists.txt", s_def_dir[d]);
        if ((m = file_mtime(path)) != s_asst_mtime[d]) { s_asst_mtime[d] = m; if (m) { assists_load(d); rec_notice("ASSISTS FILE RELOADED"); } }
    }
}

void mvc2_mugen_lab_state(int slot, int state)   /* lab "mstate": the slot's MUGEN character into a state, full power */
{
    if (slot < 0 || slot >= 6 || !s_slot[slot].c) return;
    mugen_char_set_power(s_slot[slot].c, 3000);
    if (state >= 0) mugen_char_set_state(s_slot[slot].c, state);   /* -1: the power only */
}
int mvc2_mugen_assist_rec(void) { return s_rec_arm; }
const char *mvc2_mugen_assist_rec_info(int t)   /* the menu's: what a type holds now */
{
    static char b[40];
    int d, n = 0;
    for (d = 0; d < (s_ndef > 0 ? s_ndef : 0); d++) if (s_arec[d][t].n) n = s_arec[d][t].n;
    snprintf(b, sizeof b, n ? "%d FRAMES" : "THE GAME'S", n);
    return b;
}
void mvc2_mugen_assist_rec_set(int t)
{
    char m[48];
    s_rec_arm = t >= 0 && t < 3 ? t : -1;
    s_rec_on = 0;
    if (s_rec_arm >= 0) { snprintf(m, sizeof m, "ASSIST %s: DO THE MOVE", s_rec_arm == 0 ? "ALPHA" : s_rec_arm == 1 ? "BETA" : "GAMMA"); rec_notice(m); }
}

/* the MUGEN point's input this frame, while a type is armed (v: before this frame's tick) */
static void rec_frame(int def, const MugenOther *v, uint32_t in)
{
    char m[48];
    if (s_rec_arm < 0) return;
    in &= ~(uint32_t)MUGEN_IN_S;   /* Start: the menu's (closing it), never the move's */
    if (!s_rec_on) {
        if (!in || !v->ctrl || v->movetype != 'I') return;
        s_rec_on = 1; s_rec_attack = 0; s_rec_def = def; s_rec_cur.n = 0;
    }
    if (v->movetype == 'H') { s_rec_on = 0; rec_notice("ASSIST: HIT, DO IT AGAIN"); return; }
    if (v->movetype == 'A') s_rec_attack = 1;
    if (s_rec_attack && v->ctrl && v->movetype == 'I' && v->statetype != 'A') {   /* done: it can act again */
        while (s_rec_cur.n > 0 && !s_rec_cur.in[s_rec_cur.n - 1]) s_rec_cur.n--;
        s_arec[s_rec_def][s_rec_arm] = s_rec_cur;
        assists_save(s_rec_def);
        snprintf(m, sizeof m, "ASSIST %s SAVED: %d FRAMES", s_rec_arm == 0 ? "ALPHA" : s_rec_arm == 1 ? "BETA" : "GAMMA", s_rec_cur.n);
        rec_notice(m);
        fprintf(stderr, "[MUGEN] %s\n", m);
        s_rec_arm = -1; s_rec_on = 0;
        return;
    }
    if (s_rec_cur.n < REC_MAX) s_rec_cur.in[s_rec_cur.n++] = (uint16_t)rel_turn(in, v->facing);
    else { s_rec_on = 0; s_rec_arm = -1; rec_notice("ASSIST: TOO LONG, NOT SAVED"); }
}

static void load_all(void)
{
    extern const char *mvc2_data_dir(void);
    char dir[600], err[256];
    const char *e = getenv("MVC2_MUGEN_DIR");
    s_ndef = 0;
    if (e && *e) snprintf(dir, sizeof dir, "%s", e);
#ifdef __ANDROID__
    else {   /* beside the game first (the game folder, the working directory: an SD card the app may only read, its
              * data folder then in the app's own storage), else in the data folder */
        struct stat st;
        if (stat("data/mugen/chars", &st) == 0 && S_ISDIR(st.st_mode)) snprintf(dir, sizeof dir, "data/mugen/chars");
        else snprintf(dir, sizeof dir, "%s/mugen/chars", mvc2_data_dir());
    }
#else
    else snprintf(dir, sizeof dir, "data/mugen/chars");   /* beside the game, as launcher.ini and the recordings */
#endif
#ifndef _WIN32
    { char *c; for (c = dir; *c; c++) if (*c == '\\') *c = '/'; }   /* the game's own paths use backslashes */
#endif
#ifdef _WIN32
    {
        WIN32_FIND_DATAA fd, fd2;
        char pat[700];
        HANDLE h, h2;
        snprintf(pat, sizeof pat, "%s\\*", dir);
        h = FindFirstFileA(pat, &fd);
        if (h == INVALID_HANDLE_VALUE) return;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
            snprintf(pat, sizeof pat, "%s\\%s\\*.def", dir, fd.cFileName);
            h2 = FindFirstFileA(pat, &fd2);
            if (h2 == INVALID_HANDLE_VALUE) continue;
            snprintf(pat, sizeof pat, "%s\\%s\\%s", dir, fd.cFileName, fd2.cFileName);
            FindClose(h2);
            if (s_ndef < 8 && (s_def[s_ndef] = mugen_def_load(pat, err, sizeof err)) != NULL) {
                snprintf(s_def_dir[s_ndef], sizeof s_def_dir[0], "%s\\%s", dir, fd.cFileName);
                fprintf(stderr, "[MUGEN] %s: %s\n", pat, mugen_def_name(s_def[s_ndef++]));
            }
            else fprintf(stderr, "[MUGEN] %s: %s\n", pat, err);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    {
        DIR *d = opendir(dir), *d2;
        struct dirent *de, *de2;
        char sub[900], path[1300];
        if (!d) { fprintf(stderr, "[MUGEN] no characters folder (%s)\n", dir); return; }
        while ((de = readdir(d)) != NULL && s_ndef < 8) {
            if (de->d_name[0] == '.') continue;
            snprintf(sub, sizeof sub, "%s/%s", dir, de->d_name);
            if (!(d2 = opendir(sub))) continue;
            path[0] = 0;
            while ((de2 = readdir(d2)) != NULL) {
                size_t n = strlen(de2->d_name);
                if (n > 4 && (!strcmp(de2->d_name + n - 4, ".def") || !strcmp(de2->d_name + n - 4, ".DEF"))) {
                    /* the folder's own name first: other .def files can be its stages or extras */
                    snprintf(path, sizeof path, "%s/%s", sub, de2->d_name);
                    if (!strncmp(de2->d_name, de->d_name, n - 4)) break;
                }
            }
            closedir(d2);
            if (!path[0]) continue;
            if ((s_def[s_ndef] = mugen_def_load(path, err, sizeof err)) != NULL) {
                snprintf(s_def_dir[s_ndef], sizeof s_def_dir[0], "%s", sub);
                fprintf(stderr, "[MUGEN] %s: %s\n", path, mugen_def_name(s_def[s_ndef++]));
            }
            else fprintf(stderr, "[MUGEN] %s: %s\n", path, err);
        }
        closedir(d);
    }
#endif
    { int i; for (i = 0; i < s_ndef; i++) { char pa[700]; assists_load(i); dmg_load(i); moves_load(i); snprintf(pa, sizeof pa, "%s/mvc2_assists.txt", s_def_dir[i]); s_asst_mtime[i] = file_mtime(pa); } }
}

static int select_on(void)
{
    extern int mvc2_teams_select_on(void);
    return mvc2_teams_select_on();
}

/* ---- the fight ------------------------------------------------------------------------------------------------------- */

static uint32_t fighter_of(int slot) { return MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)slot; }
static int slot_of(uint32_t f)
{
    if (f < MVC2_FIGHTER_BASE || f >= MVC2_FIGHTER_BASE + 6 * MVC2_FIGHTER_STRIDE || (f - MVC2_FIGHTER_BASE) % MVC2_FIGHTER_STRIDE) return -1;
    return (int)((f - MVC2_FIGHTER_BASE) / MVC2_FIGHTER_STRIDE);
}

static void give_back(Slot *s, uint32_t f);
static void end_fight(void)
{
    int i;
    for (i = 0; i < 6; i++)   /* the stand-ins get their own tables back first (a fight that goes on keeps its hits) */
        if (s_slot[i].mem && K32(fighter_of(i) + 0x184) == s_slot[i].mem + 0x1100u) give_back(&s_slot[i], fighter_of(i));
    if (s_world) mugen_world_free(s_world);
    s_world = NULL;
    for (i = 0; i < 6; i++) {
        uint32_t m = s_slot[i].mem;
        int on = s_slot[i].on, def = s_slot[i].def;
        memset(&s_slot[i], 0, sizeof s_slot[i]);
        s_slot[i].mem = m; s_slot[i].on = on; s_slot[i].def = def;
    }
    s_training = 0;
    s_pause_until = 0;
    s_cut_slot = -1;
    memset(s_seen_hp, 0, sizeof s_seen_hp);
    lock(); s_nq[0] = 0; unlock();
    { extern void mvc2_mugen_sound_stop_all(void); mvc2_mugen_sound_stop_all(); }
}

static int hit_other(void *user, int other, const MugenHitDef *hd, MugenChar *by);
static void target_op(void *user, int other, int op, double a, double b, MugenChar *by);
/* A SuperPause (a hyper's start): the game's fighters stand still and the stage darkens behind, for its time */
static int s_pause_dark;
static void pause_cb(void *user, int time, MugenChar *who, int darken)
{
    int i;
    (void)user;
    if (time <= 0) return;
    s_pause_until = s_frame + (uint32_t)time;
    s_pause_dark = darken;   /* 2: a SuperPause without darkening: a hyper here all the same, as the game's are dark */
    if (darken)   /* a SuperPause: a hyper (as the game's own: the stage black, a speed-line panel with the portrait) */
        for (i = 0; i < 6; i++)
            if (s_slot[i].c == who) { s_cut_slot = i; s_cut_start = s_frame; s_cut_len = (uint32_t)time; }
}
int mvc2_mugen_darken(void) { return s_pause_dark && s_world && (int32_t)(s_pause_until - s_frame) > 0 ? 242 : 0; }

static void sound(void *user, const MugenSound *snd, int channel, int volume)
{
    extern void mvc2_mugen_sound(const void *owner, const MugenSound *s, int channel, int volume);
    static int lg = -1;
    if (lg < 0) lg = getenv("MVC2_MUGEN_LOG") != NULL;
    if (lg && snd) fprintf(stderr, "[MUGEN] sound %d,%d (%u bytes) channel %d\n", snd->group, snd->sample, snd->len, channel);
    mvc2_mugen_sound(user, snd, channel, volume);
}

static void world_make(void)
{
    MugenHost h;
    memset(&h, 0, sizeof h);
    h.stage_left = -2000 / S; h.stage_right = 2000 / S;
    h.hit_other = hit_other;
    h.target_op = target_op;
    h.sound = sound;
    h.host_hit_sounds = 1;   /* the game's hit sounds: it plays them for the hits it makes */
    h.pause = pause_cb;
    s_world = mugen_world_new(&h);
}

/* a fighter's box (index into its table) in the stage's coordinates: centre and half sizes */
static int box_world(uint32_t f, int idx, double *cx, double *cy, double *hw, double *hh)
{
    uint32_t t = K32(f + 0x180);
    int16_t b[4];
    double sx = KF(f + 0x50) * KF(0x2CDE90u), sy = KF(f + 0x54) * KF(0x2C7BDCu);
    idx &= 0x1FFF;
    if (!idx || t < 0x10000u || t >= 0x84000000u) return 0;
    memcpy(b, GP(t + (uint32_t)idx * 8u), 8);
    *cx = KF(f + 0x34) + (GP(f)[0x140] ? -b[0] : b[0]) * sx;
    *hw = b[1] * sx;
    *cy = KF(f + 0x38) - b[2] * sy;
    *hh = b[3] * sy;
    return 1;
}

static void put_box(uint32_t f, int idx, double cx, double cy, double hw, double hh)
{
    uint32_t t = K32(f + 0x180);
    double sx = KF(f + 0x50) * KF(0x2CDE90u), sy = KF(f + 0x54) * KF(0x2C7BDCu);
    double x = KF(f + 0x34), y = KF(f + 0x38);
    if (sx == 0 || sy == 0) return;
    W16(t + (uint32_t)idx * 8u + 0, (int)lround((GP(f)[0x140] ? x - cx : cx - x) / sx));
    W16(t + (uint32_t)idx * 8u + 2, (int)lround(hw / sx));
    W16(t + (uint32_t)idx * 8u + 4, (int)lround((y - cy) / sy));
    W16(t + (uint32_t)idx * 8u + 6, (int)lround(hh / sy));
}

/* the MvC2 fighters on screen, for the MUGEN world: where they are and can be hit */
static int mvc2_sim_on_(void);
static void others_update(void)
{
    MugenOther o[MUGEN_MAXOTHER_];
    int side[MUGEN_MAXOTHER_], n = 0, i, k;
    for (i = 0; i < 6 && n < MUGEN_MAXOTHER_; i++) {
        uint32_t f = fighter_of(i), l;
        const uint8_t *p = GP(f);
        int st = p[MVC2_F_STATE];
        MugenOther *e = &o[n];
        if (s_slot[i].drive || !p[0]) continue;
        memset(e, 0, sizeof *e);
        e->x = KF(f + 0x34) / S;
        e->y = -KF(f + 0x38) / S;
        e->facing = p[MVC2_F_FACING] ? 1 : -1;
        e->statetype = e->y < -1 ? 'A' : (st >= 5 && st <= 7) ? 'C' : 'S';
        e->movetype = st == MVC2_ST_HIT ? 'H' : (st == MVC2_ST_NORMAL || st == MVC2_ST_SPECIAL || st == MVC2_ST_HYPER) ? 'A' : 'I';
        e->life = *(const int32_t *)(p + MVC2_F_HEALTH) * 1000 / MVC2_HEALTH_MAX;
        e->lifemax = 1000;
        e->alive = e->life > 0;
        e->ctrl = st <= 7;
        e->partner = p[MVC2_F_ORDER] != 0 && !mvc2_sim_on_() && !getenv("MVC2_MUGEN_NOEX");   /* an assist (simultaneous: all of them fight) */
        e->stateno = st;
        e->body.x1 = -15; e->body.x2 = 15; e->body.y1 = -90; e->body.y2 = 0;
        l = K32(f + 0x1D4);
        if (l >= 0x10000u && l < 0x84000000u)
            for (k = 0; k < 4; k++) {
                int16_t ix;
                double cx, cy, hw, hh;
                memcpy(&ix, GP(l + 4u + 2u * (uint32_t)k), 2);
                if (ix <= 0 || !box_world(f, ix, &cx, &cy, &hw, &hh)) continue;
                e->hurt[e->nhurt].x1 = (int)((cx - hw) / S - e->x);
                e->hurt[e->nhurt].x2 = (int)((cx + hw) / S - e->x);
                e->hurt[e->nhurt].y1 = (int)(-(cy + hh) / S - e->y);
                e->hurt[e->nhurt].y2 = (int)(-(cy - hh) / S - e->y);
                e->nhurt++;
            }
        e->name = "MvC2";
        side[n] = p[2] & 1;
        s_other_slot[n] = i;
        n++;
    }
    mugen_world_others(s_world, n, o, side);
}

static int hit_other(void *user, int other, const MugenHitDef *hd, MugenChar *by)
{
    int i;
    (void)user;
    if (other < 0 || other >= MUGEN_MAXOTHER_) return 0;
    for (i = 0; i < 6; i++)
        if (s_slot[i].drive && s_slot[i].c && (s_slot[i].c == by || mugen_char_side(by) == mugen_char_side(s_slot[i].c))) {
            if (s_slot[i].pend_victim) return 0;          /* one a frame */
            s_slot[i].pend_victim = s_other_slot[other] + 1;
            s_slot[i].pend = *hd;
            { MugenOther o; mugen_char_view(by, &o); s_slot[i].pend_state = o.stateno; }   /* the hitting one's (a helper: its own) */
            return 1;
        }
    return 0;
}

static void target_op(void *user, int other, int op, double a, double b, MugenChar *by)
{
    (void)user; (void)b; (void)by;
    if (other < 0 || other >= MUGEN_MAXOTHER_) return;
    if (op == MUGEN_OP_LIFEADD) {   /* throws' damage */
        uint32_t f = fighter_of(s_other_slot[other]);
        int32_t hp = *(int32_t *)GP(f + MVC2_F_HEALTH) + (int32_t)lround(a * MVC2_HEALTH_MAX / 1000.0);
        if (hp < 1) hp = 1;
        memcpy(GP(f + MVC2_F_HEALTH), &hp, 4);
    } else if (op == MUGEN_OP_STATE && by) {
        /* TargetState: the victim into the move's own state for it (held, thrown about). The game's fighters have
         * none of those: held where it is, in reach, while the move (its next states) goes on */
        int i;
        MugenOther me;
        MugenChar *root = mugen_char_root(by);
        mugen_char_view(root, &me);
        for (i = 0; i < 6; i++)
            if (s_slot[i].c == root) {
                uint32_t f = fighter_of(i), vf = fighter_of(s_other_slot[other]);
                float dx = KF(vf + 0x34) - KF(f + 0x34), fac = me.facing > 0 ? 1.0f : -1.0f;
                float ahead = dx * fac;
                if (ahead > 55 * S) ahead = (float)(55 * S);
                if (ahead < 20 * S) ahead = (float)(20 * S);
                s_slot[i].hold_victim = s_other_slot[other] + 1;
                s_slot[i].hold_t = 300;
                s_slot[i].hold_base = me.stateno;
                s_slot[i].hold_dx = ahead * fac;
            }
    } else if (op == MUGEN_OP_BIND) {   /* TargetBind: held where the move puts it (Super Hammer's: in reach of the next hits) */
        uint32_t f = fighter_of(s_other_slot[other]);
        if (GP(f)[0] && *(const int32_t *)GP(f + MVC2_F_HEALTH) > 0) {
            WF(f + 0x34, (float)(a * S));
            if (KF(f + 0x38) > 0 || b < 0) WF(f + 0x38, (float)(-b * S));
        }
    }
}

/* the game's input record (its own bit order, mvc2_teams.c rec_word) to MUGEN's buttons, as MvC2 plays: light punch x,
 * heavy punch z, light kick a, heavy kick c; the medium ones (y, b) as MvC2 makes them, a light attack again while the
 * light one hits or is guarded (a chain). Both punches' button x + z, both kicks' a + c. The triggers (A1, A2) are
 * the game's alone (assists, tags): nothing here. */
static uint32_t mugen_input(Slot *s, int sd)
{
    static const uint16_t k_light[2] = { 0x0200, 0x0040 };
    static const uint32_t k_lo[2] = { MUGEN_IN_X, MUGEN_IN_A }, k_mid[2] = { MUGEN_IN_Y, MUGEN_IN_B };
    uint16_t r;
    uint32_t m = 0;
    int k;
    MugenOther v;
    memcpy(&r, GP(INREC + 0x18u * (uint32_t)sd), 2);
    mugen_char_view(s->c, &v);
    if (r & 0x2000) m |= MUGEN_IN_U;
    if (r & 0x1000) m |= MUGEN_IN_D;
    if (r & 0x0800) m |= MUGEN_IN_L;
    if (r & 0x0400) m |= MUGEN_IN_R;
    for (k = 0; k < 2; k++) {
        struct Chain *c = &s->chain[k];
        if (c->armed && v.movetype == 'A' && c->state < 0) c->state = v.stateno;        /* the light attack began */
        if (c->state >= 0 && (v.stateno != c->state || v.movetype != 'A')) c->armed = 0, c->state = -1;   /* it ended */
        if ((r & k_light[k]) && !(s->last_in & k_light[k])) {                              /* pressed */
            if (c->armed && c->state >= 0 && mugen_char_movecontact(s->c) > 0) { c->as = k_mid[k]; c->armed = 0; c->state = -1; }
            else { c->as = k_lo[k]; c->armed = 1; c->state = -1; }
        }
        if (r & k_light[k]) m |= c->as ? c->as : k_lo[k];
    }
    if (r & 0x0100) m |= MUGEN_IN_Z;      /* HP */
    if (r & 0x0020) m |= MUGEN_IN_C;      /* HK */
    if (r & 0x0010) m |= MUGEN_IN_X | MUGEN_IN_Z;   /* both punches */
    if (r & 0x0008) m |= MUGEN_IN_A | MUGEN_IN_C;   /* both kicks */
    if (r & 0x8000) m |= MUGEN_IN_S;
    s->last_in = r;
    return m;
}

/* the computer's MUGEN character: walk in, attack up close, guard sometimes */
static uint32_t ai_input(Slot *s, uint32_t f)
{
    static uint32_t rr = 12345;
    MugenOther me, *near = NULL;
    double best = 1e9;
    int i;
    uint32_t b = 0;
    mugen_char_view(s->c, &me);
    for (i = 0; i < 6; i++) {
        const uint8_t *p = GP(fighter_of(i));
        double d;
        if (!p[0] || (p[2] & 1) == (GP(f)[2] & 1)) continue;
        d = fabs(KF(fighter_of(i) + 0x34) / S - me.x);
        if (d < best) { best = d; near = &me; }
    }
    rr = rr * 1103515245u + 12345u;
    if (!near) return 0;
    if (best > 60) b |= me.facing > 0 ? MUGEN_IN_R : MUGEN_IN_L;
    else {
        int r = (int)((rr >> 16) % 16);
        if (r < 3) b |= MUGEN_IN_X; else if (r < 5) b |= MUGEN_IN_A; else if (r < 6) b |= MUGEN_IN_Y;
        else if (r < 7) b |= MUGEN_IN_B; else if (r < 10) b |= me.facing > 0 ? MUGEN_IN_L : MUGEN_IN_R;
    }
    return b;
}

/* the stand-in's launcher in its attack table: a ground normal (0-5 standing, 6-11 crouching light, medium, heavy
 * punches then kicks) with +0x12 bit 6 (the launch: Ken's and Ryu's crouching heavy punch); crouching ones first */
static int launcher_of(const Slot *s)
{
    static const int order[] = { 8, 7, 10, 11, 9, 6, 2, 1, 5, 4, 0, 3 };
    int k;
    if (s->orig_184 < 0x10000u || s->orig_184 >= 0x84000000u) return -1;
    for (k = 0; k < 12; k++) {
        const uint8_t *e = GP(s->orig_184 + 0x1Cu * (uint32_t)order[k]);
        if ((e[0x12] & 0x40) && e[0]) return order[k];
    }
    return -1;
}

/* the box list the stand-in shows the game: one attack box (index 1) and up to four hurt boxes (2-5) */
static void boxes_update(Slot *s, uint32_t f)
{
    uint32_t list = s->mem + 0x1000u;
    MugenOther v;
    int k, n;
    mugen_char_view(s->c, &v);
    /* the game points these back at Ken's own data when his animation changes (a hit taken, a landing): ours again */
    if (K32(f + 0x1D4) != list || K32(f + 0x180) != s->mem || K32(f + 0x184) != s->mem + 0x1100u) {
        if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u slot tables reset by the game (1d4 %08x): ours again\n", s_frame, K32(f + 0x1D4));
        W32(f + 0x180, s->mem);
        W32(f + 0x184, s->mem + 0x1100u);
        W32(f + 0x1D4, list);
    }
    for (k = 0; k < 6; k++) W16(list + 2u * (uint32_t)k, 0);
    W16(list + 2, -1);
    n = v.nhurt < 4 ? v.nhurt : 4;
    if (!v.alive) n = 0;
    for (k = 0; k < n; k++) {
        MugenBox b = v.hurt[k];
        if (k == 3) {   /* the rest in the last one */
            int j;
            for (j = 4; j < v.nhurt; j++) {
                if (v.hurt[j].x1 < b.x1) b.x1 = v.hurt[j].x1; if (v.hurt[j].x2 > b.x2) b.x2 = v.hurt[j].x2;
                if (v.hurt[j].y1 < b.y1) b.y1 = v.hurt[j].y1; if (v.hurt[j].y2 > b.y2) b.y2 = v.hurt[j].y2;
            }
        }
        put_box(f, 2 + k, (v.x + (b.x1 + b.x2) / 2.0) * S, -(v.y + (b.y1 + b.y2) / 2.0) * S,
                (b.x2 - b.x1) / 2.0 * S, (b.y2 - b.y1) / 2.0 * S);
        W16(list + 4u + 2u * (uint32_t)k, 2 + k);
    }
    if (s->pend_victim) {
        /* the hit the MUGEN world found: an attack box on the victim's middle, the attack made from the HitDef */
        uint32_t vf = fighter_of(s->pend_victim - 1), at = s->mem + 0x1100u, l = K32(vf + 0x1D4);
        const MugenHitDef *h = &s->pend;
        double cx = KF(vf + 0x34), cy = KF(vf + 0x38) + 80, hw, hh;
        int16_t ix;
        uint8_t *r;
        /* a launcher (thrown up and falling: MUGEN animtype up, a strong upward velocity) is the stand-in's own
         * launcher (launcher_of): the game's launched state, super jump and air combo follow */
        int launch = h->fall && h->ground_vy <= -8 && (h->animtype == 4 || h->animtype == 5 || h->ground_vy <= -10) ? launcher_of(s) : -1;
        /* a knock-down hit on a victim already in its hit state (a multi-hit move's next hits): the game takes no
         * knock-down attack then, a hard hit it does (its air combo's) */
        int falling = GP(vf)[MVC2_F_STATE] == MVC2_ST_HIT;
        int tmpl = launch >= 0 ? launch : h->fall && !falling ? 11 : h->fall || h->animtype >= 2 ? 2 : h->animtype == 1 ? 1 : 0, dmg;
        if (l >= 0x10000u && l < 0x84000000u) {   /* on its first hurt box (a falling one's first entries can be empty) */
            int e;
            for (e = 0; e < 4; e++) { memcpy(&ix, GP(l + 4u + 2u * (uint32_t)e), 2); ix &= 0x1FFF; if (ix > 0 && box_world(vf, ix, &cx, &cy, &hw, &hh)) break; }
        }
        put_box(f, 1, cx, cy, 24, 24);
        W16(list, 1);
        r = GP(at + 0x1Cu * (uint32_t)tmpl);   /* at the template's own index: the game reads it by index too (launchers) */
        memcpy(r, GP(s->orig_184 + 0x1Cu * (uint32_t)tmpl), 0x1C);
        {
            double k = dmg_mult(s->def, s->pend_state, h->attr_class);
            dmg = (int)lround(h->damage * k * MVC2_HEALTH_MAX / 1000.0);
            if (s_dmg[s->def].show) {
                char m[48];
                snprintf(m, sizeof m, "STATE %d: %d X%.2g = %d", s->pend_state, h->damage, k, dmg < 1 ? 1 : dmg);
                rec_notice(m);
            }
        }
        r[0] = (uint8_t)(dmg < 1 ? 1 : dmg > 120 ? 120 : dmg);
        r[2] = (uint8_t)((h->guardflag & 1) && !(h->guardflag & 2) ? 2 : !(h->guardflag & 1) && (h->guardflag & 2) ? 4 : 0);
        if (h->pause_p2 > 0) r[5] = (uint8_t)(h->pause_p2 > 40 ? 40 : h->pause_p2);
        if (h->ground_hittime > 0 && launch < 0) r[8] = (uint8_t)(h->ground_hittime > 60 ? 60 : h->ground_hittime);
        GP(f)[0x1B5] = (uint8_t)tmpl;
        GP(f)[0x1B2] = 0;
        GP(f)[0x1C2] |= 0x80;   /* the attack is live: the game clears this bit at every hit (sub_0009DA60) */
        if (GP(f)[MVC2_F_STATE] != MVC2_ST_HIT) GP(f)[MVC2_F_STATE] = MVC2_ST_NORMAL;   /* a projectile's hit: attacking */
        if (s->hold_t > 0 && s->hold_victim == s->pend_victim) s->hold_t = 300;   /* each hit on the held one: kept held (a long move outlasts one hold) */
        if (getenv("MVC2_MUGEN_LOG")) { MugenOther me; mugen_char_view(s->c, &me); fprintf(stderr, "[MUGEN] f%u hit from state %d: MUGEN damage %d\n", s_frame, me.stateno, h->damage); }
        if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u hit passed to the game: victim slot %d, damage %d, stun %d, attack %d (fall %d vy %.1f anim %d) (victim hp %d st %d 1b2 %d 1b3 %d 1b5 %d 1c8 %08x)\n", s_frame, s->pend_victim - 1, r[0], r[8], tmpl, h->fall, h->ground_vy, h->animtype,
            GP(vf)[0x434], GP(vf)[MVC2_F_STATE], GP(vf)[0x1B2], GP(vf)[0x1B3], GP(vf)[0x1B5], K32(vf + 0x1C8));
        if (h->fall && (h->attr_class & 6)) { MugenOther me; mugen_char_view(s->c, &me); s->jug_victim = s->pend_victim; s->jug_t = 240; s->jug_state = me.stateno; }   /* a hyper's or special's lift: kept with it */
        s->pend_victim = 0;
    }
    if (s->hold_t > 0 && s->hold_victim) {   /* TargetState's victim: in reach while the move goes on (its next states) */
        uint32_t vf = fighter_of(s->hold_victim - 1);
        s->hold_t--;
        if (v.stateno < s->hold_base || v.stateno >= s->hold_base + 50 || v.movetype == 'H' || !GP(vf)[0] ||
            *(const int32_t *)GP(vf + MVC2_F_HEALTH) <= 0 || (GP(vf)[MVC2_F_STATE] != MVC2_ST_HIT && s->hold_t < 296)) {
            if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u hold ends: state %d (base %d) movetype %c, victim state %d t %d\n", s_frame, v.stateno, s->hold_base, v.movetype, GP(vf)[MVC2_F_STATE], s->hold_t);
            s->hold_t = 0;
        }
        else WF(vf + 0x34, (float)(v.x * S) + s->hold_dx);
    }
    if (s->jug_t > 0 && s->jug_victim) {
        /* the victim of a hyper's or special's lifting hit, while the move goes on: rising with the MUGEN character
         * (MUGEN's victim goes where the HitDef's velocity sends it, up with a rising spin; the game's knock-down
         * falls away), so its next hits reach. +0x60: the fighter's vertical speed, up positive. */
        uint32_t vf = fighter_of(s->jug_victim - 1);
        float my = (float)(-v.y * S), vy = (float)(-v.vy * S);
        s->jug_t--;
        if (getenv("MVC2_MUGEN_LOGALL")) fprintf(stderr, "[MUGEN] f%u jug: me st %d y %.1f vy %.2f victim st %d y %.1f\n", s_frame, v.stateno, my, vy, GP(vf)[MVC2_F_STATE], KF(vf + 0x38));
        if (v.stateno != s->jug_state || (GP(vf)[MVC2_F_STATE] != MVC2_ST_HIT && s->jug_t < 236)) s->jug_t = 0;   /* the move's over, or it fell out (its hit state comes a frame later) */
        else GP(vf)[6] = 0;   /* the game's "down, no more hits" of its knock-down: the move's next hits still reach (MUGEN's juggle) */
        if (s->jug_t > 0 && v.vy < 0 && KF(vf + 0x38) < my - 24) {   /* rising, and the victim below it: up with it */
            WF(vf + 0x38, my - 24);
            WF(vf + 0x60, vy + 1.5f);
        }
    }
}

/* a hit the game's collision gave the stand-in last frame, onto the MUGEN character; 0 when it knocks it out */
/* a fighter structure's address (not a projectile's or any other object's) */
static int is_fighter(uint32_t a)
{
    return a >= MVC2_FIGHTER_BASE && a < MVC2_FIGHTER_BASE + 6u * MVC2_FIGHTER_STRIDE && (a - MVC2_FIGHTER_BASE) % MVC2_FIGHTER_STRIDE == 0;
}

static int got_hit(Slot *s, uint32_t f)
{
    uint32_t a = K32(f + 0x1C8), tab;
    uint8_t r[0x1C];
    MugenHitDef h;
    MugenOther me;
    int dmg, life;
    memset(r, 0, sizeof r);
    r[0] = 8; r[8] = 0x18; r[5] = 10;
    if (a >= 0x10000u && a < 0x84000000u) {
        tab = K32(a + 0x184);
        if (tab >= 0x10000u && tab < 0x84000000u) memcpy(r, GP(tab + 0x1Cu * (GP(a)[0x1B5] & 0x7Fu)), sizeof r);
    }
    dmg = r[0] ? r[0] : 1;
    memset(&h, 0, sizeof h);
    h.active = 1;
    h.attr_st = 'S'; h.attr_class = 1;
    h.hitflag = 1 | 2 | 4 | 8;
    h.guardflag = (r[2] & 4) ? 2 | 4 : (r[2] & 2) ? 1 | 4 : 1 | 2 | 4;
    {   /* desperation mode (mvc2_desperation.c): the attacking side's multiplier, as the game's hits get it */
        extern int mvc2_desperation_permille(int side);
        h.damage = (int)((int64_t)dmg * 1000 * mvc2_desperation_permille((GP(f)[2] & 1) ^ 1) / 1000 / MVC2_HEALTH_MAX);
    }
    h.guard_damage = 0;
    h.pause_p2 = h.gpause_p2 = r[5] ? r[5] : 8;
    h.animtype = dmg < 6 ? 0 : dmg < 10 ? 1 : 2;
    h.air_animtype = h.animtype; h.fall_animtype = 3;
    h.ground_type = 1; h.air_type = 1;
    h.ground_hittime = r[8] ? r[8] : 16;
    h.ground_slidetime = h.ground_hittime / 2;
    h.guard_hittime = h.ground_hittime / 2 + 2; h.guard_slidetime = h.guard_ctrltime = h.guard_hittime;
    h.air_hittime = 20;
    h.ground_vx = -(2.0 + dmg / 4.0); h.guard_vx = -3;
    h.air_vx = -3; h.air_vy = (r[1] & 1) ? -9 : -4;
    h.airguard_vx = -3; h.airguard_vy = -2;
    h.down_vx = -3; h.down_vy = -4; h.down_hittime = 20;
    h.yaccel = 0.35;
    h.fall = (r[1] & 5) != 0; h.air_fall = 1;
    h.fall_recover = 1; h.fall_recovertime = 4; h.fall_kill = 1; h.fall_xvel = -9999; h.fall_yvel = -4.5; h.fall_bounce = 1;
    h.p1stateno = h.p2stateno = -1; h.p2getp1state = 1;
    h.hitsound_g = h.guardsound_g = -1;
    h.sparkno = h.guard_sparkno = -1;
    h.kill = h.guard_kill = 1; h.numhits = 1; h.priority = 4; h.chainid = -1;
    h.envshake_ampl = -4; h.fall_envshake_ampl = -4;
    mugen_char_view(s->c, &me);
    if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u hit by %08x (owner %08x, x %.1f, char %02x) me x %.1f face %d\n", s_frame, a, a >= 0x10000u && a < 0x84000000u ? K32(a + 0x18) : 0,
                                          a >= 0x10000u && a < 0x84000000u ? KF(a + 0x34) / S : -9999.0, a >= 0x10000u && a < 0x84000000u ? GP(a)[1] : 0xFF, me.x, me.facing);
    life = mugen_char_life(s->c);
    {   /* blocked: the game's chip damage, a quarter, from specials and hypers only (a projectile's: its owner's) */
        uint32_t by = a;
        if (!is_fighter(by) && a >= 0x10000u && a < 0x84000000u) by = K32(a + 0x18);
        if (!is_fighter(by) || GP(by)[MVC2_F_STATE] == MVC2_ST_SPECIAL || GP(by)[MVC2_F_STATE] == MVC2_ST_HYPER)
            h.guard_damage = h.damage / 4 > 0 ? h.damage / 4 : 1;
    }
    if (s_training && h.damage >= life) h.damage = life - 1;   /* training: never knocked out */
    if (s_training && h.guard_damage >= life) h.guard_damage = life - 1;
    if (h.guard_damage >= life) { h.guardflag = 0; if (h.damage < life) h.damage = life; }   /* chipped out: a knock-out as any hit's (it falls) */
    {   /* faced: the fighter that hit; a projectile's (a beam's x can be anywhere along it), its owner at +0x18;
         * none: as it faces (in front) */
        uint32_t by = a;
        if (!is_fighter(by) && a >= 0x10000u && a < 0x84000000u) by = K32(a + 0x18);
        mugen_char_get_hit(s->c, &h, is_fighter(by) ? KF(by + 0x34) / S : me.x + me.facing * 30,
                           is_fighter(by) ? (GP(by)[MVC2_F_FACING] ? 1 : -1) : -me.facing);
    }
    /* still up: its life after the hit as taken (a blocked one, only its chip) */
    return mugen_char_life(s->c) > 0;
}

static int other_side_has(int slot)
{
    int j;
    for (j = 0; j < 6; j++) if ((j & 1) != (slot & 1) && s_slot[j].c) return 1;
    return 0;
}

/* the slot's palette: the one its pick button chose (the def's keymap order, x y z a b c = LP A1 HP LK A2 HK), the
 * next one if a character of the other side already wears it (the same character against itself) */
static int slot_pal(int slot)
{
    int pal = s_mugen_pal[slot & 1][slot >> 1], j, used;
    if (pal < 1) pal = other_side_has(slot) ? 2 : 1;
    do {
        used = 0;
        for (j = 0; j < 6; j++)
            if ((j & 1) != (slot & 1) && s_slot[j].c && s_slot[j].def == s_slot[slot].def && mugen_char_palno(s_slot[j].c) == pal) used = 1;
        if (used) pal = pal % 6 + 1;
    } while (used && pal != s_mugen_pal[slot & 1][slot >> 1]);
    return pal;
}

static void install(Slot *s, uint32_t f);
static int make_char(Slot *s, int slot, uint32_t f)
{
    const uint8_t *p = GP(f);
    if (!s_world) world_make();
    if (!s->c) {
        s->c = mugen_char_new(s_world, s_def[s->def], p[2] & 1, KF(f + 0x34) / S, p[MVC2_F_FACING] ? 1 : -1, slot_pal(slot));
        if (!s->c) return 0;
        mugen_char_init_vars(s->c);   /* its options (its statedef 5900's), as its chain combos */
        if (s_test && getenv("MVC2_MUGEN_LIFE")) mugen_char_set_life(s->c, atoi(getenv("MVC2_MUGEN_LIFE")));   /* tests */
    }
    return 1;
}

static void take_over(Slot *s, int slot, uint32_t f)
{
    if (!make_char(s, slot, f)) return;
    if (!s->mem) {
        extern uint32_t xbox_HeapAlloc(uint32_t size, uint32_t alignment);
        s->mem = xbox_HeapAlloc(0x1800, 16);
        if (!s->mem) return;
    }
    install(s, f);
    {   /* back on stage (the first time, or tagged back in): where the stand-in is */
        mugen_char_park(s->c, 0);
        mugen_char_set_pos(s->c, KF(f + 0x34) / S, -KF(f + 0x38) / S);
        mugen_char_drop(s->c);
        s->tagged = 0;
    }
    {   /* its health as the game has it now: off screen, it got red health back (not training's refill) */
        int32_t hp = *(const int32_t *)GP(f + MVC2_F_HEALTH);
        if (hp > 0 && s->last_hp > 0 && hp != s->last_hp)
            mugen_char_set_life(s->c, hp >= MVC2_HEALTH_MAX ? 1000 : hp * 1000 / MVC2_HEALTH_MAX);
        if (hp > 0) s->last_hp = hp;
    }
    if (s->intro) { s->intro = 0; mugen_world_set_roundstate(s_world, 2); }
    s->drive = s->shown = 1;
    s->assist = s->tagout = 0;
    fprintf(stderr, "[MUGEN] %s plays fighter slot %d\n", mugen_def_name(s_def[s->def]), slot);
}

/* the stand-in's box and attack tables: ours */
static void install(Slot *s, uint32_t f)
{
    if (K32(f + 0x184) != s->mem + 0x1100u) {   /* not ours already: the game's own, kept for give_back */
        s->orig_180 = K32(f + 0x180); s->orig_184 = K32(f + 0x184); s->orig_1d4 = K32(f + 0x1D4);
    }
    memset(GP(s->mem), 0, 0x1800);
    if (s->orig_180 >= 0x10000u && s->orig_180 < 0x84000000u) memcpy(GP(s->mem), GP(s->orig_180), 0x1000);   /* push boxes */
    if (s->orig_184 >= 0x10000u && s->orig_184 < 0x84000000u) memcpy(GP(s->mem + 0x1100u), GP(s->orig_184), 0x1C);
    W32(f + 0x180, s->mem);
    W32(f + 0x184, s->mem + 0x1100u);
    W32(f + 0x1D4, s->mem + 0x1000u);
    s->last_x = KF(f + 0x34);
}

static void give_back(Slot *s, uint32_t f)
{
    W32(f + 0x180, s->orig_180);
    W32(f + 0x184, s->orig_184);
    W32(f + 0x1D4, s->orig_1d4);
    s->drive = 0;
}

#define SH_W 64
#define SH_H 16
static int quad_sprite(Mvc2MugenQuad *q, const MugenDef *d, int group, int image, int pal);

/* The hyper cut-in, as the game's own: a panel from the hyper's side of the screen, its edge a point, warm colours
 * with speed lines running through, the character's big portrait (SFF 9000,1) faded into it. It slides in, holds and
 * slides back out over CUT_LEN frames of the SuperPause. */
#define CUT_W   128
#define CUT_H   192
#define CUT_LEN 44
#define CUT_FREEZE 36   /* an EX move's freeze (frames), as long as the game's own hyper's */
static int cut_quads(Mvc2MugenQuad *q, int room)
{
    static uint8_t px[CUT_W * CUT_H];
    static uint8_t pal[768];
    const Slot *s;
    uint32_t t = s_frame - s_cut_start, len = s_cut_len < CUT_LEN ? s_cut_len : CUT_LEN;
    double in, off, sx, sy;
    int x, y, n = 0, k, right;
    if (s_cut_slot < 0 || t >= len || room < 2 || (int32_t)(s_pause_until - s_frame) <= 0) return 0;
    s = &s_slot[s_cut_slot];
    if (!s->c || !s->shown) return 0;
    if (!pal[3]) {   /* 1-127 the panel from deep brown to amber, 128-255 the lines, pale */
        for (k = 1; k < 128; k++) {
            double a = k / 127.0;
            pal[k * 3] = (uint8_t)(110 + 135 * a); pal[k * 3 + 1] = (uint8_t)(48 + 130 * a); pal[k * 3 + 2] = (uint8_t)(14 + 60 * a);
        }
        for (k = 128; k < 256; k++) {
            double a = (k - 128) / 127.0;
            pal[k * 3] = (uint8_t)(235 + 20 * a); pal[k * 3 + 1] = (uint8_t)(190 + 60 * a); pal[k * 3 + 2] = (uint8_t)(120 + 120 * a);
        }
    }
    for (y = 0; y < CUT_H; y++) {   /* the edge: the screen's top at 56%, a point at 60% down at 95%, the bottom at 62% */
        double fy = y / (double)CUT_H, edge = fy < 0.6 ? 0.56 + (0.95 - 0.56) * fy / 0.6 : 0.95 - (0.95 - 0.62) * (fy - 0.6) / 0.4;
        for (x = 0; x < CUT_W; x++) {
            double fx = x / (double)CUT_W;
            /* streaks rising to the right (screen pixels: across them X + 2Y, along them 2X - Y), each line its own
             * dashes, running up along it */
            double X = fx * 320.0, Y = fy * 480.0, band = (X + 2.0 * Y) / 14.0;
            int line = (int)floor(band), on;
            uint32_t h = (uint32_t)line * 2654435761u;
            double ph = band - line, along = (2.0 * X - Y) / 2.236 + t * (14.0 + ((h >> 12) & 15)) + ((h >> 4) & 255);
            double dash = along / (90.0 + ((h >> 16) & 63)) ;
            on = (h >> 29) < 3 && ph < 0.16 + ((h >> 20) & 3) * 0.06 && dash - floor(dash) < 0.55;
            px[y * CUT_W + x] = fx > edge ? 0 : on ? (uint8_t)(160 + 90 * fx) : (uint8_t)(1 + 126 * fmin(1.0, fx / edge));
        }
    }
    right = (s_cut_slot & 1) != 0;
    in = t < 6 ? t / 6.0 : t + 6 > len ? (len - t) / 6.0 : 1.0;
    off = -320.0 * (1.0 - in);   /* sliding from its side */
    memset(&q[n], 0, sizeof q[n]);
    q[n].px = px; q[n].w = CUT_W; q[n].h = CUT_H;
    memcpy(q[n].pal, pal, 768);
    q[n].key = 0xC07100000000ull + t;
    for (k = 0; k < 4; k++) {
        double X = ((k == 1 || k == 2) ? 320.0 : 0.0) + off, Y = k >= 2 ? 480.0 : 0.0;
        q[n].x[k] = (float)(right ? 640.0 - X : X); q[n].y[k] = (float)Y;
    }
    n++;
    if (quad_sprite(&q[n], s_def[s->def], 9000, 1, -1)) {   /* the portrait, sepia, half blended in */
        double h = 380.0, w;
        for (k = 1; k < 256; k++) {
            double l = (q[n].pal[k * 3] * 0.3 + q[n].pal[k * 3 + 1] * 0.59 + q[n].pal[k * 3 + 2] * 0.11) / 255.0;
            q[n].pal[k * 3] = (uint8_t)fmin(255, 70 + 185 * l); q[n].pal[k * 3 + 1] = (uint8_t)fmin(255, 35 + 165 * l); q[n].pal[k * 3 + 2] = (uint8_t)fmin(255, 10 + 110 * l);
        }
        q[n].key ^= 0x5E9100000000000ull;
        w = h * q[n].w / q[n].h;
        sx = 150.0 + off; sy = 230.0;
        for (k = 0; k < 4; k++) {
            int fx = k == 1 || k == 2;   /* from the right, mirrored below: facing in */
            double X = sx + (fx ? w / 2 : -w / 2), Y = sy + (k >= 2 ? h / 2 : -h / 2);
            q[n].x[k] = (float)(right ? 640.0 - X : X); q[n].y[k] = (float)Y;
        }
        q[n].trans = 3; q[n].alpha_src = 120; q[n].alpha_dst = 150;
        n++;
    }
    return n;
}

static void quads_update(void)
{
    static MugenDraw dr[256];
    int n = mugen_world_draws(s_world, dr, 256), i, nq = 0;
    double camx = KF(CAM), camy = KF(CAM + 4);
    static uint8_t blob[SH_W * SH_H];
    lock();
    if (!blob[SH_W / 2 + SH_H / 2 * SH_W]) {   /* the blob shadow: an ellipse, index 1 (black) */
        int x, y;
        for (y = 0; y < SH_H; y++)
            for (x = 0; x < SH_W; x++) {
                double ex = (x + 0.5 - SH_W / 2.0) / (SH_W / 2.0), ey = (y + 0.5 - SH_H / 2.0) / (SH_H / 2.0);
                blob[y * SH_W + x] = ex * ex + ey * ey <= 1.0;
            }
    }
    for (i = 0; i < 6 && nq < NQ; i++) {   /* under each MUGEN character on the ground, as the game's own fighters */
        MugenOther v;
        Mvc2MugenQuad *q = &s_q[0][nq];
        double cx, gy, w, h;
        if (!s_slot[i].c || !s_slot[i].shown || !(s_slot[i].drive || s_slot[i].win)) continue;
        mugen_char_view(s_slot[i].c, &v);
        w = 54 * S * (v.y < 0 ? fmax(0.5, 1 + v.y / 200.0) : 1);   /* smaller up in the air */
        h = 8 * S * (v.y < 0 ? fmax(0.5, 1 + v.y / 200.0) : 1);
        cx = 320 + (v.x * S - camx);
        gy = GROUND_Y + (camy - CAM_Y_REST) - 8;   /* the game's own sit a little above the feet's row */
        q->x[0] = q->x[3] = (float)(cx - w / 2); q->x[1] = q->x[2] = (float)(cx + w / 2);
        q->y[0] = q->y[1] = (float)(gy - h / 2); q->y[2] = q->y[3] = (float)(gy + h / 2);
        q->px = blob; q->w = SH_W; q->h = SH_H;
        memset(q->pal, 0, 768);
        q->key = 0x5AD0B10B5AD0B10Bull;
        q->trans = 3; q->alpha_src = 0; q->alpha_dst = 140;   /* the ground darkened under it */
        nq++;
    }
    nq += cut_quads(&s_q[0][nq], NQ - nq);
    for (i = 0; i < n && nq < NQ; i++) {
        const MugenDraw *d = &dr[i];
        const MugenSprite *sp = d->spr;
        Mvc2MugenQuad *q = &s_q[0][nq];
        double px, py, sx = fabs(d->xscale) * S, sy = fabs(d->yscale) * S, ca, sa;
        int fx = (d->flip & 1) != (d->xscale < 0), fy = ((d->flip >> 1) & 1) != (d->yscale < 0), k;
        static const int cxs[4] = { 0, 1, 1, 0 }, cys[4] = { 0, 0, 1, 1 };
        if (!sp || !sp->px || !d->pal) continue;
        if (d->screen_space) { px = d->x * S; py = d->y * S; }
        else { px = 320 + (d->x * S - camx); py = GROUND_Y + d->y * S + (camy - CAM_Y_REST); }
        ca = cos(d->angle * 3.14159265358979 / 180); sa = -sin(d->angle * 3.14159265358979 / 180);
        for (k = 0; k < 4; k++) {
            /* texel corner k (top left, top right, bottom right, bottom left) relative to the axis, flipped about it,
             * scaled, rotated */
            double u = cxs[k] ? sp->w : 0, v = cys[k] ? sp->h : 0;
            double ox = (u - sp->ax) * (fx ? -sx : sx), oy = (v - sp->ay) * (fy ? -sy : sy);
            q->x[k] = (float)(px + ox * ca - oy * sa);
            q->y[k] = (float)(py + ox * sa + oy * ca);
        }
        q->px = sp->px; q->w = sp->w; q->h = sp->h;
        memcpy(q->pal, d->pal, 768);
        {
            uint64_t k64 = (uint64_t)(uintptr_t)sp->px * 0x9E3779B97F4A7C15ull;
            int j;
            for (j = 0; j < 768; j += 3) k64 = (k64 ^ (uint64_t)(d->pal[j] | d->pal[j + 1] << 8 | d->pal[j + 2] << 16)) * 0x100000001B3ull;
            q->key = k64;
        }
        q->trans = d->trans; q->alpha_src = d->alpha_src; q->alpha_dst = d->alpha_dst;
        nq++;
    }
    s_nq[0] = nq;
    unlock();
}

/* the team's hyper meter (found by its growing with the fireballs): u16 0-143 in the level, u8 the level (0-5) */
#define METER_PART   0x005F8F16u
#define METER_LEVELS 0x005F8F1Au
#define METER_LEVEL  144
static int meter_get(int sd)
{
    uint16_t part;
    memcpy(&part, GP(METER_PART + 2u * (uint32_t)sd), 2);
    return GP(METER_LEVELS + (uint32_t)sd)[0] * METER_LEVEL + (part < METER_LEVEL ? part : METER_LEVEL - 1);
}
static void meter_set(int sd, int v)
{
    uint16_t part;
    if (v < 0) v = 0;
    if (v > 5 * METER_LEVEL) v = 5 * METER_LEVEL;
    if (v / METER_LEVEL >= 5) { GP(METER_LEVELS + (uint32_t)sd)[0] = 5; part = 0; }
    else { GP(METER_LEVELS + (uint32_t)sd)[0] = (uint8_t)(v / METER_LEVEL); part = (uint16_t)(v % METER_LEVEL); }
    memcpy(GP(METER_PART + 2u * (uint32_t)sd), &part, 2);
}

/* the world, once a frame: from the first of the MUGEN characters' updates, with the inputs they had last frame */
static void tick_world(void)
{
    double camx = KF(CAM);
    s_ticked = s_frame;
    if (!s_world) return;
    int i, sd, given[2] = { -1, -1 }, who[2] = { -1, -1 };
    others_update();
    mugen_world_set_screen(s_world, (camx - 320) / S, (camx + 320) / S);
    for (i = 0; i < 6; i++)   /* the team's hyper meter is the MUGEN character's power: 1000 a level */
        if (s_slot[i].drive && s_slot[i].c && who[i & 1] < 0) {
            sd = i & 1;
            mugen_char_set_power(s_slot[i].c, meter_get(sd) * 1000 / METER_LEVEL);
            given[sd] = mugen_char_power(s_slot[i].c);
            who[sd] = i;
        }
    mugen_world_tick(s_world);
    for (sd = 0; sd < 2; sd++)
        if (who[sd] >= 0) {
            int d = mugen_char_power(s_slot[who[sd]].c) - given[sd];
            if (d) meter_set(sd, meter_get(sd) + (d * METER_LEVEL + (d > 0 ? 999 : -999)) / 1000);
            if (d <= -500 && (int32_t)(s_pause_until - s_frame) <= 0 && !getenv("MVC2_MUGEN_NOEX")) {   /* the env: replays of older sessions */
                /* half a bar or more spent outside a SuperPause (an EX move): a hyper in MvC2's terms, so as the game's
                 * own: everyone frozen a moment, the stage black, the cut-in */
                mugen_world_freeze(s_world, CUT_FREEZE);
                s_pause_until = s_frame + CUT_FREEZE;
                s_pause_dark = 1;
                s_cut_slot = who[sd];
                s_cut_start = s_frame;
                s_cut_len = CUT_FREEZE;
                if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u slot %d spent %d power: hyper freeze\n", s_frame, who[sd], -d);
            }
        }
    quads_update();
}

static int mvc2_sim_on_(void) { extern int mvc2_sim_on(void); return mvc2_sim_on(); }
#define mvc2_sim_on mvc2_sim_on_

/* a partner's assist: the game runs it (its hits, its coming and going), the MUGEN character is drawn there attacking */
static void assist_follow(Slot *s, int slot, uint32_t f)
{
    if (!make_char(s, slot, f)) return;
    if (!s->assist) {
        s->assist = 1; s->shown = 1; s->assist_t = 0;
        mugen_char_park(s->c, 0);
    }
    mugen_char_set_pos(s->c, KF(f + 0x34) / S, -KF(f + 0x38) / S);
    mugen_char_input(s->c, s->assist_t < 4 && !s->played && !s_arec[s->def][GP(f)[0x4DD] % 3].n ? MUGEN_IN_Y : 0);
    s->assist_t++;
}

/* tagged out: the game takes the stand-in off (its jump out, as every character's), the MUGEN character drawn there
 * in its own jump (its common state 50) once off the ground, till the stand-in is off the screen */
static void tagout_follow(Slot *s, uint32_t f)
{
    MugenOther v;
    double y = -KF(f + 0x38) / S;
    if (!s->c) return;
    if (s->tagout == 1) { mugen_char_park(s->c, 0); s->tagout = 2; }
    mugen_char_view(s->c, &v);
    if (y < -4 && (v.stateno < 40 || v.stateno > 59)) mugen_char_set_state(s->c, 50);
    mugen_char_set_pos(s->c, KF(f + 0x34) / S, y);
    mugen_char_input(s->c, 0);
}

/* After the game's own update ran for a MUGEN character's assist call or tag: back to the MUGEN character, or it is
 * tagging out (the stand-in left its standing states) and goes on its own. */
/* The game's own update of a MUGEN character's stand-in (knocked out, an assist, a tag) is running: the sounds it
 * queues are Ken's (his voice, his moves), never heard. mvc2_netplay.c's sound push hook asks. */
static uint32_t s_game_upd;
int mvc2_mugen_snd_mute(uint32_t cmd)
{
    {   /* a sound from the stand-in's own bank (the fighter slot's: Ken's voice, as its knock-out scream that the
         * hit pass queues), wherever it is queued from; the common banks (6 on) play */
        uint32_t c[3], bank;
        memcpy(c, GP(cmd), sizeof c);
        bank = (c[2] >> 16) & 0xFFu;
        if (c[0] == 1 && c[1] != 1 && bank < 6 && s_slot[bank].on && mvc2_match_on() && GP(fighter_of((int)bank))[MVC2_F_CHAR] == STANDIN) {
            if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u stand-in bank %u sound muted: %08x\n", s_frame, bank, c[2]);
            return 1;   /* not queued (a stop in its place can leave the game waiting on the sound: a freeze) */
        }
    }
    if (!s_game_upd) return 0;
    if (getenv("MVC2_MUGEN_LOG")) {
        uint32_t c[4];
        memcpy(c, GP(cmd), sizeof c);
        fprintf(stderr, "[MUGEN] f%u stand-in sound muted: %08x %08x %08x %08x\n", s_frame, c[0], c[1], c[2], c[3]);
    }
    return 1;
}

void mvc2_mugen_fighter_post(uint32_t f)
{
    int slot = slot_of(f);
    Slot *s;
    const uint8_t *p;
    int st;
    s_game_upd = 0;
    if (slot >= 0 && s_slot[slot].played && !s_slot[slot].drive && s_slot[slot].mem) {
        /* an assist whose recorded move is done: what is left of the stand-in's own attack hits nothing (its box
         * list, copied, without the attack box; the game points it at its own again as the animation goes on) */
        uint32_t l = K32(f + 0x1D4), ours = s_slot[slot].mem + 0x1000u;
        if (l >= 0x10000u && l < 0x84000000u) {
            if (l != ours) { memmove(GP(ours), GP(l), 0x10); W32(f + 0x1D4, ours); }
            W16(ours, 0); W16(ours + 2u, 0);   /* its two attack boxes */
        }
    }
    if (slot < 0 || !s_slot[slot].pass) return;
    s = &s_slot[slot];
    p = GP(f);
    s->pass = 0;
    st = p[MVC2_F_STATE];
    if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u slot %d after the game: state %d order %d\n", s_frame, slot, st, p[MVC2_F_ORDER]);
    if (p[MVC2_F_ORDER] == 0 && st != 28) {   /* still the point (an assist went out, or nothing): ours again */
        MugenOther v;
        mugen_char_view(s->c, &v);
        install(s, f);
        WF(f + 0x34, (float)(v.x * S)); WF(f + 0x38, (float)(-v.y * S));
        s->last_x = (float)(v.x * S);
    } else {
        fprintf(stderr, "[MUGEN] slot %d tags out (state %d)\n", slot, st);
        s->drive = 0;
        s->tagout = 1;
        s->tagged = 1;
        mugen_char_park(s->c, 1);
    }
}

/* the fight's end: its last knock-out (5), the winner's pose (6 on), the results (8, 9) */
#define PHASE_KO  5
#define PHASE_WIN 6
/* the slot's team won: more health left on screen than the other (the other's last one knocked out, or the time
 * ran out); members off screen not counted (a 2 v 3's empty places) */
static int team_won(int slot)
{
    int32_t mine = 0, theirs = 0;
    int j;
    for (j = 0; j < 6; j++) {
        int32_t hp;
        if (!GP(fighter_of(j))[0]) continue;
        memcpy(&hp, GP(fighter_of(j) + MVC2_F_HEALTH), 4);
        if (hp > 0) { if ((j & 1) == (slot & 1)) mine += hp; else theirs += hp; }
    }
    return mine > theirs;
}

/* The winner's pose: a MUGEN character on screen when its team wins (the point, a partner out on an assist, or a
 * simultaneous partner) plays its own (state 180, which picks one of its poses) once it stands; the game's update
 * of its stand-in held meanwhile (an assist's stand-in would leave the screen). 1: this frame is ours. */
static int win_pose(Slot *s, int slot, uint32_t f)
{
    const uint8_t *p = GP(f);
    MugenOther v;
    if (GP(ROUND_PHASE)[0] < PHASE_WIN || s->ko || s->tagout || !p[0] || !s->c) return 0;
    if (!s->win) {
        if (!(s->drive || s->assist) || !team_won(slot)) return 0;
        s->win = 1;
        s->assist = 0;
        mugen_char_park(s->c, 0);
        mugen_world_set_roundstate(s_world, 3);
        if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u slot %d won (%s)\n", s_frame, slot, s->drive ? "on point" : "an assist");
    }
    if (s_ticked != s_frame) tick_world();
    mugen_char_input(s->c, 0);
    mugen_char_view(s->c, &v);
    if (s->win == 1 && v.statetype != 'A' && v.movetype != 'H' && v.movetype != 'A') {
        mugen_char_set_state(s->c, 180);
        s->win = 2;
        if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u slot %d win pose\n", s_frame, slot);
    }
    WF(f + 0x34, (float)(v.x * S)); WF(f + 0x38, (float)(-v.y * S));
    s->last_x = (float)(v.x * S);
    s->shown = 1;
    return 1;
}

static int fighter_update(uint32_t f);
int mvc2_mugen_fighter_update(uint32_t f)
{
    int r = fighter_update(f), slot = slot_of(f);
    s_game_upd = !r && slot >= 0 && s_slot[slot].on && mvc2_match_on() && GP(f)[MVC2_F_CHAR] == STANDIN ? f : 0;
    return r;
}

static int fighter_update(uint32_t f)
{
    int slot = slot_of(f);
    Slot *s;
    const uint8_t *p;
    if (slot >= 0) s_update_frame = s_frame;
    if (slot >= 0 && s_world && (int32_t)(s_pause_until - s_frame) > 0 && !s_slot[slot].drive && mvc2_match_on())
        return 1;   /* a MUGEN character's SuperPause: the game's fighters held */
    if (slot < 0 || !s_slot[slot].on || !mvc2_match_on()) return 0;
    s = &s_slot[slot];
    p = GP(f);
    if (p[MVC2_F_CHAR] != STANDIN && !s_test) return 0;
    if (win_pose(s, slot, f)) return 1;
    if (s->shown && s_ticked != s_frame) tick_world();
    if (s->drive && s->ko) {   /* knocked out: ours to the end, health 0 (Ken's own knock-out never shown or heard) */
        MugenOther v;
        int32_t zero = 0;
        GP(f)[0x1B3] = 0;
        mugen_char_input(s->c, 0);
        mugen_char_view(s->c, &v);
        WF(f + 0x34, (float)(v.x * S)); WF(f + 0x38, (float)(-v.y * S));
        s->last_x = (float)(v.x * S);
        memcpy(GP(f + MVC2_F_HEALTH), &zero, 4);
        memcpy(GP(f + 0x438u), &zero, 4);   /* the red health too: with any left, a partner heals back up to it */
        GP(f)[MVC2_F_STATE] = MVC2_ST_HIT;
        boxes_update(s, f);
        if (++s->ko > 40) {   /* down: the game's own update from here (its knock-out, the next member), out of sight */
            give_back(s, f);
            GP(f)[MVC2_F_STATE] = MVC2_ST_STAND;
            if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u slot %d to the game, health 0\n", s_frame, slot);
            return 0;
        }
        return 1;
    }
    if (!s->drive) {
        int32_t hp = *(const int32_t *)(p + MVC2_F_HEALTH);
        if (s->tagout && !s->ko && p[0] && hp > 0) { tagout_follow(s, f); return 0; }   /* leaving: the game's, drawn as ours */
        if (s->ko || s->tagout || !p[0] || hp <= 0) return 0;   /* knocked out, leaving, not on screen: the game's own */
        if (!(p[MVC2_F_ORDER] == 0 || mvc2_sim_on())) {         /* a partner's assist: the game's, drawn as the MUGEN one */
            int st = p[MVC2_F_STATE], t = p[0x4DD] % 3;
            if (!s->played && s_arec[s->def][t].n && (st == MVC2_ST_NORMAL || st == MVC2_ST_SPECIAL || st == MVC2_ST_HYPER)
                && GP(ROUND_PHASE)[0] >= 4 && GP(ROUND_PHASE)[0] < PHASE_KO) {
                /* its attack begins: the recorded move instead, the MUGEN character playing the stand-in */
                take_over(s, slot, f);
                if (!s->drive) return 0;   /* (take_over's drop: standing, control) */
                s->play = t + 1; s->play_t = 0; s->taunted = 0;
                if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u slot %d assist %s: the recorded move\n", s_frame, slot, k_type_name[t]);
                if (s_ticked != s_frame) tick_world();
            } else {
                assist_follow(s, slot, f);
                return 0;
            }
        } else {
            if (s->shown && !s->assist && !s->intro) return 0;
            take_over(s, slot, f);
            if (!s->drive) return 0;
            if (s_ticked != s_frame) tick_world();
        }
    }

    {   /* the game raised its health since last frame: training's refill */
        int32_t hp = *(const int32_t *)(p + MVC2_F_HEALTH);
        if (hp > s->last_hp + 4 && s->last_hp > 0) {
            s_training = 1;
            mugen_char_set_life(s->c, hp >= MVC2_HEALTH_MAX ? 1000 : hp * 1000 / MVC2_HEALTH_MAX);
        }
    }
    if (p[0x1B3]) {   /* hit last frame */
        if (!got_hit(s, f)) {
            fprintf(stderr, "[MUGEN] f%u slot %d knocked out\n", s_frame, slot);
            s->ko = 1;   /* the MUGEN character falls on its own; the game sees no health (the next member) */
        }
        GP(f)[0x1B3] = 0;
    }
    if (s->play) {   /* an assist's recorded move: its input, then back to the game once it can act again */
        const AssistRec *r = &s_arec[s->def][s->play - 1];
        MugenOther v;
        mugen_char_view(s->c, &v);
        if ((s->play_t >= r->n && v.ctrl && v.movetype == 'I' && v.statetype != 'A' && !mugen_char_live_attacks(s->c)) || s->play_t > r->n + 240 || s->ko) {
            if (!s->ko && !s->taunted && s_taunt[s->def] && s->play_t <= r->n + 240) {   /* its taunt first, as the game's assists */
                s->taunted = 1;
                mugen_char_set_state(s->c, s_taunt[s->def]);
                if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u slot %d assist move done: its taunt\n", s_frame, slot);
                goto mugen_drives;
            }
            if (!s->ko) {
                if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u slot %d assist move done: to the game\n", s_frame, slot);
                WF(f + 0x34, (float)(v.x * S)); WF(f + 0x38, 0);
                give_back(s, f);
                GP(f)[MVC2_F_STATE] = MVC2_ST_STAND; GP(f)[5] = 0; GP(f)[0x20D] = 0;
                s->play = 0; s->played = 1; s->assist = 1; s->assist_t = 99;
                s->guarding = 0;
                return 0;
            }
            s->play = 0;
        } else goto mugen_drives;
    }
    {   /* an assist call or a tag (both punches' or kicks' light and heavy pairs): the game's own update, this frame */
        uint16_t now, pressed;
        MugenOther v;
        memcpy(&now, GP(INREC + 0x18u * (uint32_t)(p[2] & 1)), 2);
        memcpy(&pressed, GP(INREC + 0x18u * (uint32_t)(p[2] & 1) + 4u), 2);
        mugen_char_view(s->c, &v);
        if (getenv("MVC2_MUGEN_LOG") && (pressed & 0x3E4)) fprintf(stderr, "[MUGEN] f%u pressed %04X now %04X: ctrl %d %c %c hold %d arm %d\n", s_frame, pressed, now, v.ctrl, v.statetype, v.movetype, s->hold, s->arm);
        if (GP(ROUND_PHASE)[0] < 4 || GP(ROUND_PHASE)[0] >= PHASE_KO) now = pressed = 0, s->arm = 0;   /* before "FIGHT!" or after the last knock-out: no assists or tags either */
        {
            int ok = !mvc2_sim_on() && !p[0x541] && v.ctrl && v.statetype != 'A' && v.movetype != 'H', give = 0, fresh = 0;
            if (s->hold) {                       /* a tag: the next few frames too, as its buttons come */
                if (++s->hold > 6) s->hold = 0; else give = 1;
            } else if (s->rel) {                 /* an assist call, the button let go: the game calls the partner now */
                s->rel--; give = 1;
            } else if (s->arm) {                 /* an assist call armed (the game's sub_0005CF40 arms on the press, for 16
                                                  * of its frames, and calls once the button is let go): the MUGEN
                                                  * character goes on meanwhile, the game's update again on the release */
                if (++s->arm > 14 || !ok) s->arm = 0;
                else if (!(now & 0x84)) { s->arm = 0; s->rel = 2; give = 1; }
            } else if (ok && (((now & 0x240) == 0x240 && (pressed & 0x240)) || ((now & 0x120) == 0x120 && (pressed & 0x120)))) {
                s->hold = 1; give = fresh = 1;
            } else if (ok && (pressed & 0x84)) {
                s->arm = 1; give = fresh = 1;
            }
            if (!give) goto mugen_drives;
            if (fresh) {   /* the fighter's own record of its last frames' buttons (+0x354 the newest, three before) is
                            * only kept up while the game runs it: as it was the last time (a button from then still
                            * "held"), the game would see no new press. Its bits are not the input record's (A2 0x10
                            * there): emptied, what is held now is pressed. */
                memset(GP(f + 0x354u), 0, 8);
            }
            if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u slot %d to the game (hold %d arm %d rel %d, buttons %04X)\n", s_frame, slot, s->hold, s->arm, s->rel, now);
            WF(f + 0x34, (float)(v.x * S)); WF(f + 0x38, 0);
            GP(f)[MVC2_F_STATE] = MVC2_ST_STAND;
            /* what the game last left in the stand-in (a move's phase +0x20D, +5): its "can act" check (sub_0005C6B0)
             * wants both 0, as any fighter's standing with control; the MUGEN character is, it was checked above */
            GP(f)[0x20D] = 0;
            GP(f)[5] = 0;
            give_back(s, f);
            s->drive = 1;
            s->pass = 1;
            return 0;
        }
    }
mugen_drives:
    {   /* the game moved it (the push between fighters, the screen's edges) */
        float x = KF(f + 0x34);
        if (fabsf(x - s->last_x) > 0.01f) { MugenOther v; mugen_char_view(s->c, &v); mugen_char_set_pos(s->c, v.x + (x - s->last_x) / S, v.y); }
    }
    {
        uint32_t in;
        if (s->play) {
            const AssistRec *r = &s_arec[s->def][s->play - 1];
            MugenOther v;
            mugen_char_view(s->c, &v);
            in = s->play_t < r->n ? rel_turn(r->in[s->play_t], v.facing) : 0;
            s->play_t++;
        } else {
            /* before "FIGHT!" (READY): walking and crouching only, as the game's own fighters; no attacks */
            in = GP(ROUND_PHASE)[0] >= PHASE_KO ? 0 : GP(ROUND_PHASE)[0] < 4 ? (p[0x541] || s->intro ? 0 : mugen_input(s, p[2] & 1) & (MUGEN_IN_L | MUGEN_IN_R | MUGEN_IN_D))
                 : p[0x541] ? ai_input(s, f) : mugen_input(s, p[2] & 1);
            if (!p[0x541] && p[MVC2_F_ORDER] == 0) { MugenOther v; mugen_char_view(s->c, &v); rec_frame(s->def, &v, in); }
        }
        static int lg = -1;
        if (lg < 0) lg = getenv("MVC2_MUGEN_LOG") != NULL;
        if (lg && (s_frame % 30 == 0 || in || getenv("MVC2_MUGEN_LOGALL"))) {
            MugenOther v; mugen_char_view(s->c, &v);
            fprintf(stderr, "[MUGEN] f%u slot %d in %03X%s x %.1f y %.1f face %d state %d life %d hp %d ctrl %d %c%c\n", s_frame, slot, in, p[0x541] ? " (cpu)" : "",
                    v.x, v.y, v.facing, v.stateno, v.life, *(const int32_t *)(p + MVC2_F_HEALTH), v.ctrl, v.statetype, v.movetype);
        }
        mugen_char_input(s->c, in);
        s->in = in;
    }
    {
        MugenOther v;
        int32_t hp;
        int guard;
        mugen_char_view(s->c, &v);
        WF(f + 0x34, (float)(v.x * S));
        WF(f + 0x38, (float)(-v.y * S));
        s->last_x = (float)(v.x * S);
        GP(f)[MVC2_F_FACING] = GP(f)[0x140] = (uint8_t)(v.facing > 0);
        GP(f)[0x1E6] = (uint8_t)(v.facing > 0);   /* the side the game pushes it from (sub_00058950's push boxes, the corner bits): its own update keeps it as the facing */
        hp = (mugen_char_life(s->c) * MVC2_HEALTH_MAX + 999) / 1000;
        if (hp < 1 && s_training) hp = 1;
        memcpy(GP(f + MVC2_F_HEALTH), &hp, 4);
        s->last_hp = hp;
        /* guarding: the game's block (18), which its collision reads when a hit lands (guarded: no combo count, guard
         * sparks and sound; MUGEN guards it too, from the same input). MUGEN's guard states 120-155 (guard start,
         * guarding, guard end, the guard hits with movetype H), and, as MvC2 guards, back held on the ground while it
         * can act: a hit (a projectile above all) can reach it before MUGEN's own guard start. */
        {
            int back = (s->in & (v.facing > 0 ? MUGEN_IN_L : MUGEN_IN_R)) != 0;
            guard = (v.stateno >= 120 && v.stateno <= 155) || (back && v.ctrl && v.statetype != 'A' && v.movetype == 'I');
            /* the game's guard (sub_000624A0 -> sub_0005B0F0, sub_00059F30, sub_000611F0) also needs +5 = 0 and +0x20D
             * its posture, 0 standing, 1 crouching (2, busy, is what Ken's last move left: no guard); a low hit is guarded
             * crouching or with down (0x10) in the newest byte of its input history (+0x355). Put back afterwards: the
             * stand-in stays "busy" otherwise, as before (the game's throws, its "can act" checks). */
            if (guard) {
                GP(f)[5] = 0;
                GP(f)[0x20D] = v.statetype == 'C' ? 1 : 0;
                GP(f)[0x355] = (s->in & MUGEN_IN_D) ? 0x10 : 0;
                s->guarding = 1;
            } else if (s->guarding) {
                GP(f)[5] = 3; GP(f)[0x20D] = 2; GP(f)[0x355] = 0;
                s->guarding = 0;
            }
        }
        GP(f)[MVC2_F_STATE] = (uint8_t)(guard ? MVC2_ST_BLOCK : v.movetype == 'H' ? MVC2_ST_HIT : v.movetype == 'A' ? MVC2_ST_NORMAL : v.statetype == 'A' ? MVC2_ST_AIR :
                                        v.statetype == 'C' ? MVC2_ST_CROUCH : MVC2_ST_STAND);
        boxes_update(s, f);
    }
    return 1;
}

/* A MUGEN fight is on: its characters drawn, wherever the game draws their stand-ins (the GL backend draws them at
 * the stand-in's first sprite, so never on a screen that does not show it: the results, the menus) */
static int fight_drawn(void) { return s_world && mvc2_match_on() && GP(ROUND_PHASE)[0] != 0; }   /* (phase 0: quit, the save's screen, the fight flag still up) */

int mvc2_mugen_hidden_palettes(uint32_t *out, int max)
{
    int i, k, n = 0, fresh = fight_drawn();
    /* the hovered tile's sparkle (a 64 x 64 texture, its palette 0x80571000) stays on the stand-in's own tile (Ken's):
     * off while a cursor is on the MUGEN cell (both sides' go: it is one palette) */
    if ((s_sel_hover[0] || s_sel_hover[1]) && s_nq[1] && n < max) out[n++] = 0x80571000u;
    for (i = 0; i < 6; i++)
        /* on the select screen only player 2's preview's (the stand-in standing there, ours drawn over it); player 1's
         * is in its own texture, written over, and its palette is also the cards' (they went with it) */
        if ((s_slot[i].shown && fresh) || (i == 1 && s_sel_hover[i] && s_nq[1]))
            for (k = 0; k < (s_slot[i].shown && fresh ? 16 : 1) && n < max; k++)
                out[n++] = K32(PAL_TABLE + 0x4C0u * (uint32_t)i + 0x4Cu * (uint32_t)k);
    return n;
}

int mvc2_mugen_quads(int layer, Mvc2MugenQuad *out, int max)
{
    int n;
    if (layer < 0 || layer > 1) return 0;
    if (layer == 0 && !fight_drawn()) return 0;   /* the fight is over (its results, the menus after) */
    lock();
    n = s_nq[layer] < max ? s_nq[layer] : max;
    memcpy(out, s_q[layer], (size_t)n * sizeof *out);
    unlock();
    return n;
}

/* ---- the select screen ----------------------------------------------------------------------------------------------- */

/* The select screen: each side's big portrait and the picked character standing. */

/* The slot's neighbours as the renderer last drew them (mvc2_mugen_grid_cell): the cell above it (row 5 column 0, the
 * atlas tile 4,0) and the one after it (row 6 column 1, tile 5,0). Its box: from the one above's left to the next's
 * left, as high as the next. */
static float s_cell_above[4], s_cell_next[4];
static uint32_t s_cell_seen[2];
void mvc2_mugen_grid_cell(int tile_u, int tile_v, float x0, float y0, float x1, float y1)
{
    float *c = tile_v != 0 ? NULL : tile_u == 4 ? s_cell_above : tile_u == 5 ? s_cell_next : NULL;
    if (!c) return;
    c[0] = x0; c[1] = y0; c[2] = x1; c[3] = y1;
    s_cell_seen[c == s_cell_next] = s_frame;
}
static int cell_box(float x[4], float y[4])
{
    float l, r, t, b;
    if (s_frame - s_cell_seen[0] > 8 || s_frame - s_cell_seen[1] > 8) return 0;   /* not drawn just now */
    l = s_cell_above[0]; r = s_cell_next[0]; t = s_cell_next[1]; b = s_cell_next[3];
    if (r - l < 8 || r - l > 120 || b - t < 8) return 0;
    x[0] = l; x[1] = r; x[2] = r; x[3] = l;
    y[0] = t; y[1] = t; y[2] = b; y[3] = b;
    return 1;
}
static const float k_stand_x[2] = { 95, 570 }, k_stand_y = 440;

static int quad_sprite(Mvc2MugenQuad *q, const MugenDef *d, int group, int image, int pal)
{
    const MugenSff *sf = mugen_def_sff(d);
    const MugenSprite *sp = sf ? mugen_sff_find(sf, group, image) : NULL;
    int j;
    if (!sp || !sp->px || !sf->npal) return 0;
    if (pal < 0 || pal >= sf->npal) pal = sp->pal;
    if (sf->char_pal < 0 || sp->pal != sf->char_pal) pal = sp->pal;   /* a sprite with its own palette keeps it */
    memset(q, 0, sizeof *q);
    q->px = sp->px; q->w = sp->w; q->h = sp->h;
    memcpy(q->pal, sf->pals[pal], 768);
    q->key = (uint64_t)(uintptr_t)sp->px * 0x9E3779B97F4A7C15ull + (uint64_t)pal;
    for (j = 0; j < 4; j++) { q->x[j] = (float)((j == 1 || j == 2) ? sp->w : 0); q->y[j] = (float)(j >= 2 ? sp->h : 0); }
    return 1;
}

/* The select screen's portraits are the game's own: each side's 256 x 256 A1R5G5B5 atlas (swizzled) holds the name
 * banner (x 0-63) and a 64 x 256 strip per team member (x 64 (m + 1)), drawn as the tall card (100 x 300 on screen),
 * the hovered member's large. A member that is the MUGEN character (picked, or the cursor on its cell) shows the
 * stand-in's strip: ours over it, every frame (the renderer hashes texture contents). */
#define SEL_ATLAS0 0x80E69000u
#define SEL_ATLAS1 0x80E89000u
static uint32_t swz256(int x, int y)
{
    uint32_t o = 0;
    int i;
    for (i = 0; i < 8; i++) o |= (uint32_t)((x >> i) & 1) << (2 * i) | (uint32_t)((y >> i) & 1) << (2 * i + 1);
    return o;
}
static void sel_strip(int sd, int m, const MugenDef *d)
{
    Mvc2MugenQuad q;
    uint32_t at = sd ? SEL_ATLAS1 : SEL_ATLAS0;
    int tx, ty;
    if (!quad_sprite(&q, d, 9000, 1, -1)) return;
    /* the card shows a strip texel 1.5625 x 1.17 screen pixels: the bust at 1.8 x its size, at the card's foot, the
     * middle 100 pixels of its width (its face a little left of its middle) */
    for (ty = 0; ty < 256; ty++)
        for (tx = 0; tx < 64; tx++) {
            const double k = 1.8;
            double px = tx * 1.5625, py = ty * 1.171875;
            int sx = (int)floor((px - 50.0) / k + q.w * 0.45), sy = (int)floor((py - (300.0 - q.h * k)) / k);
            uint16_t c = 0xFFFF;
            if (sx >= 0 && sy >= 0 && sx < q.w && sy < q.h && q.px[sy * q.w + sx]) {
                const uint8_t *rgb = q.pal + 3 * q.px[sy * q.w + sx];
                c = (uint16_t)(0x8000 | (rgb[0] >> 3) << 10 | (rgb[1] >> 3) << 5 | (rgb[2] >> 3));
            }
            memcpy(GP(at + 2u * swz256(64 * (m + 1) + tx, ty)), &c, 2);
        }
}

/* Player 1's standing preview: a 256 x 256 8-bit texture (swizzled) and its palette (BGRA), the hovered character
 * there at its feet (128, 212): the MUGEN character's standing frame instead, each frame */
#define SEL_PREVIEW0     0x8226C000u
#define SEL_PREVIEW0_PAL 0x8227C000u
static void sel_preview(const MugenDef *d, int group, int image)
{
    const MugenSff *sf = mugen_def_sff(d);
    const MugenSprite *sp = sf ? mugen_sff_find(sf, group, image) : NULL;
    Mvc2MugenQuad q;
    uint8_t *tex = GP(SEL_PREVIEW0), *pal = GP(SEL_PREVIEW0_PAL);
    int x, y, k;
    if (!sp || !quad_sprite(&q, d, group, image, -1)) return;
    memset(tex, 0, 0x10000);
    for (y = 0; y < q.h; y++)
        for (x = 0; x < q.w; x++) {
            int tx = 127 + sp->ax - x, ty = 212 - sp->ay + y;   /* mirrored: the game shows this texture flipped (its art faces left) */
            uint8_t ix = q.px[y * q.w + x];
            if (ix && tx >= 0 && ty >= 0 && tx < 256 && ty < 256) tex[swz256(tx, ty)] = ix;
        }
    for (k = 0; k < 256; k++) {
        pal[4 * k] = q.pal[3 * k + 2]; pal[4 * k + 1] = q.pal[3 * k + 1]; pal[4 * k + 2] = q.pal[3 * k];
        pal[4 * k + 3] = k ? 0xFF : 0;
    }
}

static const struct { char c; uint8_t row[7]; } k_font5x7[] = {
    { '&', { 0x0C, 0x12, 0x14, 0x08, 0x15, 0x12, 0x0D } },
    { '-', { 0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00 } },
    { '.', { 0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C } },
    { '0', { 0x0E, 0x13, 0x15, 0x15, 0x19, 0x11, 0x0E } },
    { '1', { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E } },
    { '2', { 0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F } },
    { '3', { 0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E } },
    { '4', { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 } },
    { '5', { 0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E } },
    { '6', { 0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E } },
    { '7', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08 } },
    { '8', { 0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E } },
    { '9', { 0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C } },
    { 'A', { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
    { 'B', { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E } },
    { 'C', { 0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E } },
    { 'D', { 0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E } },
    { 'E', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F } },
    { 'F', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 } },
    { 'G', { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F } },
    { 'H', { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
    { 'I', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x1F } },
    { 'J', { 0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C } },
    { 'K', { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 } },
    { 'L', { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F } },
    { 'M', { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 } },
    { 'N', { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 } },
    { 'O', { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
    { 'P', { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 } },
    { 'Q', { 0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D } },
    { 'R', { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 } },
    { 'S', { 0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E } },
    { 'T', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 } },
    { 'U', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
    { 'V', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04 } },
    { 'W', { 0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A } },
    { 'X', { 0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11 } },
    { 'Y', { 0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04 } },
    { 'Z', { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F } },
};

/* The name banner (the atlas's x 0-31, the name reading upward, centred on y 128): the stand-in's name off, the MUGEN
 * character's on, in white 5 x 7 letters at 3 x on a block of the band's middle colour sized to it */
static void sel_banner(int sd, const char *name)
{
    uint32_t at = sd ? SEL_ATLAS1 : SEL_ATLAS0;
    uint16_t top[32], mid[32];
    char up[24];
    int x, y, n = 0, len, y0, y1, i;
    if (strlen(name) > 9 && strrchr(name, ' ')) name = strrchr(name, ' ') + 1;   /* a long name: its last word, as the game's fit */
    for (i = 0; name[i] && n < 9; i++) {
        char c = name[i] >= 'a' && name[i] <= 'z' ? (char)(name[i] - 32) : name[i];
        up[n++] = c;
    }
    up[n] = 0;
    for (x = 0; x < 32; x++) {   /* the plate's colour per column: its top, and its block's (the most common colour from
                                    * y 40 to 215 but the top's and white: the letters, the game's or ours of a frame before) */
        uint16_t seen[16]; int cnt[16], ns = 0, j, b = -1;
        memcpy(&top[x], GP(at + 2u * swz256(x, 0)), 2);
        for (y = 40; y < 216; y++) {
            uint16_t c;
            memcpy(&c, GP(at + 2u * swz256(x, y)), 2);
            if (c == top[x] || (c & 0x7FFF) == 0x7FFF) continue;
            for (j = 0; j < ns && seen[j] != c; j++) {}
            if (j == ns) { if (ns == 16) continue; seen[ns] = c; cnt[ns++] = 0; }
            cnt[j]++;
        }
        for (j = 0; j < ns; j++) if (b < 0 || cnt[j] > cnt[b]) b = j;
        mid[x] = b >= 0 ? seen[b] : top[x];
    }
    len = n * 18 - 3;                    /* 15 a letter, 3 between */
    y0 = 128 - len / 2; y1 = y0 + len;
    for (y = 0; y < 256; y++)
        for (x = 0; x < 32; x++) {
            uint16_t c = (y >= y0 - 8 && y < y1 + 8 && x >= 3 && x < 29) ? mid[x] : top[x];
            memcpy(GP(at + 2u * swz256(x, y)), &c, 2);
        }
    for (i = 0; i < n; i++) {   /* letter i: its columns along y (the banner reads with y), its rows across x */
        int g, r, col;
        for (g = 0; g < (int)(sizeof k_font5x7 / sizeof k_font5x7[0]) && k_font5x7[g].c != up[i]; g++) {}
        if (g == (int)(sizeof k_font5x7 / sizeof k_font5x7[0])) continue;   /* a space, or a sign not drawn */
        for (r = 0; r < 7; r++)
            for (col = 0; col < 5; col++) {
                int sx, sy;
                if (!((k_font5x7[g].row[r] >> (4 - col)) & 1)) continue;
                for (sy = 0; sy < 3; sy++)
                    for (sx = 0; sx < 3; sx++) {
                        int tx = 5 + r * 3 + sx, ty = y1 - 1 - (i * 18 + col * 3 + sy);   /* as the game's: tops toward x 0, read from y 255 up */
                        uint16_t wht = 0xFFFF;
                        if (ty >= 0 && ty < 256) memcpy(GP(at + 2u * swz256(tx, ty)), &wht, 2);
                    }
            }
    }
}

/* The renderer's texture overrides (mvc2_mugen_tex_override): set each frame for the screens that show them */
typedef struct { uint32_t offset, w, h; uint64_t key; const uint8_t *rgba; } TexOverride;
static TexOverride s_ov[8];
static int s_nov;
int mvc2_mugen_tex_override(uint32_t offset, uint32_t w, uint32_t h, const uint8_t **rgba, uint64_t *key)
{
    int i, r = 0;
    if (!s_nov) return 0;
    lock();
    for (i = 0; i < s_nov; i++)
        if (s_ov[i].offset == offset && s_ov[i].w == w && s_ov[i].h == h) { *rgba = s_ov[i].rgba; *key = s_ov[i].key; r = 1; break; }
    unlock();
    return r;
}

/* The versus screen (screen bytes 2, 2): a hexagon per fighter, 128 x 128 8-bit textures 0x4000 apart from
 * VS_HEX0, team 1's three then team 2's, sepia art shown 110 x 96 (squeezed: a texel 0.866 x 0.75 pixels). A MUGEN
 * member's: its bust in the same tones (dark brown to pale yellow by brightness) on the art's yellow to orange. */
#define SCREEN      0x006555E2u   /* u8 x 2: 1, 3 the select screen; 2, 2 the versus screen; 2, 3 the fight */
#define VS_HEX0     0x80E89000u
static const uint8_t *vs_hex_image(const MugenDef *d)
{
    static uint8_t img[128 * 128 * 4];
    static const MugenDef *made;
    Mvc2MugenQuad q;
    int x, y;
    if (made == d) return img;
    if (!quad_sprite(&q, d, 9000, 1, -1)) return NULL;
    for (y = 0; y < 128; y++)
        for (x = 0; x < 128; x++) {
            const double dsc = 0.8;   /* the bust's scale on screen */
            int sx = (int)floor((x - 64) * 0.866 / dsc + q.w * 0.45), sy = (int)floor(y * 0.75 / dsc);
            double fy = y / 127.0, l;
            uint8_t *o = img + 4 * (y * 128 + x);
            o[0] = (uint8_t)(250 - 25 * fy); o[1] = (uint8_t)(222 - 110 * fy); o[2] = (uint8_t)(120 - 85 * fy); o[3] = 255;
            if (sx < 0 || sy < 0 || sx >= q.w || sy >= q.h || !q.px[sy * q.w + sx]) continue;
            {
                const uint8_t *c = q.pal + 3 * q.px[sy * q.w + sx];
                l = (c[0] * 0.3 + c[1] * 0.59 + c[2] * 0.11) / 255.0;
            }
            o[0] = (uint8_t)(95 + 160 * l); o[1] = (uint8_t)(42 + 190 * l); o[2] = (uint8_t)(12 + 128 * l);
        }
    made = d;
    return img;
}

/* The fight's HUD: a 32 x 32 8-bit icon per fighter at HUD_ICON0 + 0x2000 (side 3 + member), its palette 0x1000 on,
 * and its name plate at HUD_NAME0 likewise: a 128 x 8 line kept as four 32 x 8 rows. A MUGEN member's: its small
 * portrait (SFF 9000,0) on the stand-in icon's background, its name in white on the stand-in plate's colours. */
#define HUD_ICON0 0x826CB000u
#define HUD_NAME0 0x826D7000u
static uint32_t swz32(int x, int y)
{
    uint32_t o = 0;
    int i;
    for (i = 0; i < 5; i++) o |= (uint32_t)((x >> i) & 1) << (2 * i) | (uint32_t)((y >> i) & 1) << (2 * i + 1);
    return o;
}
static void guest_px32(uint32_t tex, int x, int y, uint8_t *rgba)   /* an 8-bit 32 x 32 texture's texel, palette at +0x1000 */
{
    const uint8_t *c = GP(tex + 0x1000u + 4u * GP(tex)[swz32(x, y)]);
    rgba[0] = c[2]; rgba[1] = c[1]; rgba[2] = c[0]; rgba[3] = c[3];
}
static uint64_t hash_img(const uint8_t *p, size_t n)
{
    uint64_t h = 0xCBF29CE484222325ull;
    size_t i;
    for (i = 0; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}
static int font_glyph(char c)
{
    int g;
    if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    for (g = 0; g < (int)(sizeof k_font5x7 / sizeof k_font5x7[0]); g++) if (k_font5x7[g].c == c) return g;
    return -1;
}
static void hud_icon_image(int k, const MugenDef *d, uint8_t *img)
{
    Mvc2MugenQuad q;
    uint8_t bg[4];
    int x, y;
    guest_px32(HUD_ICON0 + 0x2000u * (uint32_t)k, 0, 0, bg);
    for (y = 0; y < 32; y++)
        for (x = 0; x < 32; x++) memcpy(img + 4 * (y * 32 + x), bg, 4);
    if (!quad_sprite(&q, d, 9000, 0, -1)) return;
    for (y = 0; y < 32; y++)
        for (x = 0; x < 32; x++) {
            int sx = x * q.w / 32, sy = y * q.h / 32;
            uint8_t ix = q.px[sy * q.w + sx];
            if (!ix) continue;
            img[4 * (y * 32 + x)] = q.pal[3 * ix]; img[4 * (y * 32 + x) + 1] = q.pal[3 * ix + 1];
            img[4 * (y * 32 + x) + 2] = q.pal[3 * ix + 2]; img[4 * (y * 32 + x) + 3] = 255;
        }
}
static void hud_name_image(int k, const char *name, uint8_t *img)
{
    uint32_t tex = HUD_NAME0 + 0x2000u * (uint32_t)k;
    uint8_t line[128 * 8 * 4], top[128][4];
    char up[24];
    int x, y, n = 0, i, x0;
    if (strlen(name) > 9 && strrchr(name, ' ')) name = strrchr(name, ' ') + 1;
    for (i = 0; name[i] && n < 20; i++) up[n++] = name[i];
    up[n] = 0;
    for (x = 0; x < 128; x++) guest_px32(tex, x & 31, (x >> 5) * 8, top[x]);   /* each column's top: the plate without letters */
    for (y = 0; y < 8; y++) for (x = 0; x < 128; x++) memcpy(line + 4 * (y * 128 + x), top[x], 4);
    x0 = 64 - (n * 12 - 2) / 2;   /* letters twice as wide (the plate is shown at about half its width, as the game's are) */
    for (i = 0; i < n; i++) {
        int g = font_glyph(up[i]), r, c;
        if (g < 0) continue;
        for (r = 0; r < 7; r++)
            for (c = 0; c < 5; c++)
                if ((k_font5x7[g].row[r] >> (4 - c)) & 1) {
                    int px = x0 + i * 12 + c * 2, py = r + 1, e;
                    for (e = 0; e < 2; e++) if (px + e >= 0 && px + e < 128) memset(line + 4 * (py * 128 + px + e), 255, 4);
                }
    }
    for (y = 0; y < 32; y++)   /* the line back into its four rows */
        for (x = 0; x < 32; x++) memcpy(img + 4 * (y * 32 + x), line + 4 * ((y & 7) * 128 + (y >> 3) * 32 + x), 4);
}

/* The screens after a fight (the win screen, the score ranking; screen bytes 2, 4) show each member's big art: a
 * 256 x 256 8-bit texture at RESULT_ART0 + 0x11000 * member (its palette 0x10000 on, entry 0 clear). A MUGEN
 * member's is the stand-in's (Ken's: recognised by its texels' hash, whatever its colours): its big portrait (SFF
 * 9000,1) instead, as large as the art fits, standing on the bottom edge. */
#define RESULT_ART0   0x80E8B000u
#define KEN_ART_HASH  0x97EBA60626538E1Aull
static const uint8_t *result_art_image(const MugenDef *d)
{
    static uint8_t img[256 * 256 * 4];
    static const MugenDef *made;
    Mvc2MugenQuad q;
    int x, y;
    double sc;
    if (made == d) return img;
    if (!quad_sprite(&q, d, 9000, 1, -1) || q.w <= 0 || q.h <= 0) return NULL;
    sc = 250.0 / q.h < 250.0 / q.w ? 250.0 / q.h : 250.0 / q.w;
    memset(img, 0, sizeof img);
    for (y = 0; y < 256; y++)
        for (x = 0; x < 256; x++) {
            int sx = (int)floor((x - 128) / sc + q.w / 2.0), sy = (int)floor((y - (256 - q.h * sc)) / sc);
            const uint8_t *c;
            uint8_t *o = img + 4 * (y * 256 + x);
            if (sx < 0 || sy < 0 || sx >= q.w || sy >= q.h || !q.px[sy * q.w + sx]) continue;
            c = q.pal + 3 * q.px[sy * q.w + sx];
            o[0] = c[0]; o[1] = c[1]; o[2] = c[2]; o[3] = 255;
        }
    made = d;
    return img;
}

static uint64_t s_hud_sig[2];   /* the stand-in's HUD icon and name plate: their texels' hashes */
static void overrides_update(void)
{
    TexOverride ov[8];
    int n = 0, sd, m;
    if (GP(SCREEN)[0] == 2 && GP(SCREEN)[1] == 2 && s_ndef > 0) {
        const uint8_t *img = vs_hex_image(s_def[0]);
        for (sd = 0; sd < 2 && img; sd++)
            for (m = 0; m < 3; m++)
                if (s_mugen_member[sd][m]) {
                    ov[n].offset = VS_HEX0 + 0x4000u * (uint32_t)(sd * 3 + m); ov[n].w = ov[n].h = 128;
                    ov[n].rgba = img; ov[n].key = 0x7E4E000000000000ull ^ (uint64_t)(uintptr_t)s_def[0];
                    n++;
                }
    }
    if (!(mvc2_match_on() && GP(ROUND_PHASE)[0] != 0) && s_ndef > 0) {   /* the win screen, the ranking (no fight drawn): a MUGEN member's big art */
        const uint8_t *img = NULL;
        for (m = 0; m < 3 && n < 6; m++) {
            uint32_t at = RESULT_ART0 + 0x11000u * (uint32_t)m;
            if (!s_mugen_member[0][m] && !s_mugen_member[1][m]) continue;
            if (hash_img(GP(at), 0x10000) != KEN_ART_HASH) continue;
            if (!img && !(img = result_art_image(s_def[0]))) break;
            ov[n].offset = at; ov[n].w = ov[n].h = 256; ov[n].rgba = img;
            ov[n].key = 0x4E5A000000000000ull ^ (uint64_t)(uintptr_t)s_def[0];
            n++;
        }
    }
    if (!mvc2_match_on()) s_hud_sig[0] = s_hud_sig[1] = 0;
    else if (s_ndef > 0) {   /* the fight's HUD: the slots that hold the stand-in's icon (its texels' hash, taken from the
                              * member's own slot at the start: the bars may change places when the team tags) */
        static uint8_t icon[6][32 * 32 * 4], plate[6][32 * 32 * 4];
        int k;
        for (sd = 0; sd < 2 && !s_hud_sig[0]; sd++)
            for (m = 0; m < 3; m++)
                if (s_mugen_member[sd][m]) {
                    k = sd * 3 + m;
                    s_hud_sig[0] = hash_img(GP(HUD_ICON0 + 0x2000u * (uint32_t)k), 0x400);
                    s_hud_sig[1] = hash_img(GP(HUD_NAME0 + 0x2000u * (uint32_t)k), 0x400);
                    break;
                }
        for (k = 0; k < 6 && s_hud_sig[0]; k++) {
                int is_icon = hash_img(GP(HUD_ICON0 + 0x2000u * (uint32_t)k), 0x400) == s_hud_sig[0];
                int is_name = hash_img(GP(HUD_NAME0 + 0x2000u * (uint32_t)k), 0x400) == s_hud_sig[1];
                if (!is_icon || !is_name || n > 6) continue;
                /* the stand-in's own character can be on the team too (Ken): the HUD's textures are the members'
                 * (k = side * 3 + member, whatever their place in the rotation), only the MUGEN member's is ours */
                if (!s_mugen_member[k / 3][k % 3]) continue;
                hud_icon_image(k, s_def[0], icon[k]);
                hud_name_image(k, mugen_def_name(s_def[0]), plate[k]);
                ov[n].offset = HUD_ICON0 + 0x2000u * (uint32_t)k; ov[n].w = ov[n].h = 32; ov[n].rgba = icon[k];
                ov[n].key = hash_img(icon[k], sizeof icon[k]); n++;
                ov[n].offset = HUD_NAME0 + 0x2000u * (uint32_t)k; ov[n].w = ov[n].h = 32; ov[n].rgba = plate[k];
                ov[n].key = hash_img(plate[k], sizeof plate[k]); n++;
        }
    }
    lock();
    memcpy(s_ov, ov, (size_t)n * sizeof ov[0]);
    s_nov = n;
    unlock();
}

/* The cursor's ring (sub_00020EF0's object) is placed on the sphere from a table of angles per side and character
 * (0x2E45E0 + (side * 0x3B + id) * 8: two int32), read when the cursor arrives on a cell. Mario's cell holds Ken's id,
 * so it lit Ken's cell. While a side's cursor is in the grid's lower half (Mario's cell is row 6, Ken's own row 2),
 * that side's Ken entry gets the angles of row 6, column 0: the row's from its neighbour (1, 6), the column's from
 * (0, 5). Set from the row so it is right before the move that brings the cursor there. (That object is the flash
 * of a confirmed pick.)
 * The hover glow: each tile (one per character, sub_0001F4F0) is lit and grown while 0x5C9DF0 + side == its
 * character + 1, which the cursor's move writes when the hovered character changes. On Mario's cell it would light
 * Ken's tile: cleared there (Mario's cell is drawn lit by select_quads).
 * The cursor's ring follows the hovered character's cell from 0x2CB820 + id * 2 (column, row), which the tiles also
 * read when the screen builds them: Ken's entry says row 6 while a cursor is in the rows from 4 down (the only way
 * onto Mario's cell; Ken's own is row 2), the screen up a while. (One table for both sides: a cursor on Ken's own cell at the same time has its ring there too.) */
#define RING_POS     0x002E45E0u
#define HOVER_TILE   0x005C9DF0u
#define CHAR_CELL    0x002CB820u
static void ring_update(int on)
{
    static int saved, up;
    static uint8_t orig[2][8], orig_cell[2];
    int sd, any = 0;
    if (!saved) memcpy(orig_cell, GP(CHAR_CELL + STANDIN * 2u), 2);
    up = on ? up + 1 : 0;
    for (sd = 0; sd < 2; sd++) {
        uint32_t a = RING_POS + ((uint32_t)sd * 0x3Bu + STANDIN) * 8u;
        if (!saved) memcpy(orig[sd], GP(a), 8);
        if (on && GP(SEL_ROW + (uint32_t)sd)[0] >= 4) {
            uint8_t nx = GP(GRID_CELL + 1)[0], ny = GP(GRID_CELL - 8)[0];
            if (nx < 0x3B && ny < 0x3B) {
                memcpy(GP(a), GP(RING_POS + ((uint32_t)sd * 0x3Bu + nx) * 8u), 4);
                memcpy(GP(a + 4), GP(RING_POS + ((uint32_t)sd * 0x3Bu + ny) * 8u + 4u), 4);
            }
        } else memcpy(GP(a), orig[sd], 8);
        if (on && s_sel_hover[sd] && GP(HOVER_TILE + (uint32_t)sd)[0] == STANDIN + 1) GP(HOVER_TILE + (uint32_t)sd)[0] = 0;
        any |= on && GP(SEL_ROW + (uint32_t)sd)[0] >= 4;   /* before the move onto the cell: the ring reads it then */
    }
    if (any && up > 30) { GP(CHAR_CELL + STANDIN * 2u)[0] = 0; GP(CHAR_CELL + STANDIN * 2u)[1] = 6; }
    else memcpy(GP(CHAR_CELL + STANDIN * 2u), orig_cell, 2);
    saved = 1;
}

/* the cursor's glow on the MUGEN character's cell, as the game lights a hovered tile (its own art lit, pink for player
 * 1, blue for 2): a soft frame round the cell's box, added on, pulsing */
#define GLOW_N 64
static uint8_t s_glow_px[GLOW_N * GLOW_N];
static int glow_quad(Mvc2MugenQuad *q, const float bx[4], const float by[4], int sd, uint32_t t)
{
    static const uint8_t col[2][3] = { { 255, 90, 190 }, { 120, 200, 255 } };
    int i, lv = (int)(t / 3u % 16u);
    double pulse = 0.65 + 0.35 * (lv < 8 ? lv : 16 - lv) / 8.0;
    float cx = (bx[0] + bx[1]) / 2, cy = (by[0] + by[2]) / 2, hw = (bx[1] - bx[0]) * 0.75f, hh = (by[2] - by[0]) * 0.75f;
    if (!s_glow_px[GLOW_N / 2]) {   /* the picture: brightest just outside the cell (its box is the middle 2/3), fading out */
        int x, y;
        for (y = 0; y < GLOW_N; y++)
            for (x = 0; x < GLOW_N; x++) {
                double dx = fabs((x + 0.5) / GLOW_N * 2 - 1), dy = fabs((y + 0.5) / GLOW_N * 2 - 1);
                double d = dx > dy ? dx : dy, v = d < 0.62 ? 0.35 : d < 0.70 ? 1.0 : 1.0 - (d - 0.70) / 0.30;
                s_glow_px[y * GLOW_N + x] = (uint8_t)(v <= 0 ? 0 : 1 + (int)(v * 254));
            }
    }
    memset(q, 0, sizeof *q);
    q->px = s_glow_px; q->w = q->h = GLOW_N;
    for (i = 1; i < 256; i++) {
        double k = (i - 1) / 254.0 * pulse;
        q->pal[3 * i] = (uint8_t)(col[sd][0] * k); q->pal[3 * i + 1] = (uint8_t)(col[sd][1] * k); q->pal[3 * i + 2] = (uint8_t)(col[sd][2] * k);
    }
    q->key = 0x67C0F00Dull + (uint64_t)sd * 64u + (uint64_t)lv;
    q->trans = 1;
    q->x[0] = q->x[3] = cx - hw; q->x[1] = q->x[2] = cx + hw;
    q->y[0] = q->y[1] = cy - hh; q->y[2] = q->y[3] = cy + hh;
    return 1;
}

static void select_quads(void)
{
    static uint32_t t;
    Mvc2MugenQuad q[10];
    const MugenDef *d = s_def[0];
    int n = 0, sd, k, hover = 0;
    t++;
    if ((GP(MVC2_SELECT_PICKS)[0] & 0x77) == 0x77 && (GP(MVC2_SELECT_PICKS + 1)[0] & 0x77) == 0x77) {   /* done: the menus after */
        s_sel_hover[0] = s_sel_hover[1] = 0;
        lock(); s_nq[1] = 0; unlock();
        return;
    }
    for (sd = 0; sd < 2; sd++) {
        s_sel_hover[sd] = GP(SEL_COL + (uint32_t)sd)[0] == 0 && GP(SEL_ROW + (uint32_t)sd)[0] == 6;
        hover |= s_sel_hover[sd];
    }
    if (GP(MVC2_SELECT_PICKS)[0] & 7 & ~(GP(MVC2_SELECT_PICKS)[0] >> 4)) {}   /* player 1's assist type menu (a member picked, its type not yet) covers the cell: none */
    else if (cell_box(q[n].x, q[n].y) && quad_sprite(&q[n], d, 9000, 0, -1)) {   /* the cell, where its slot is */
        float cx[4], cy[4];
        cell_box(cx, cy);
        for (k = 0; k < 4; k++) { q[n].x[k] = cx[k]; q[n].y[k] = cy[k]; }
        n++;
        for (sd = 0; sd < 2; sd++) if (s_sel_hover[sd]) n += glow_quad(&q[n], cx, cy, sd, t);   /* a cursor on it: lit */
    }
    for (sd = 0; sd < 2; sd++) {   /* the cards: picked members, and the one being picked while the cursor is on it */
        uint8_t pk = GP(MVC2_SELECT_PICKS + (uint32_t)sd)[0] & 7;
        int m, cur = (pk & 1) + ((pk >> 1) & 1) + ((pk >> 2) & 1);
        for (m = 0; m < 3; m++)
            if ((pk & (1u << m)) ? s_mugen_member[sd][m] != 0 : m == cur && s_sel_hover[sd]) sel_strip(sd, m, d);
        if (s_sel_hover[sd] && cur < 3) sel_banner(sd, mugen_def_name(d));   /* the hovered one's name */
    }
    for (sd = 0; sd < 2; sd++) {
        const MugenAnim *a;
        if (!s_sel_hover[sd]) continue;
        if ((a = mugen_def_anim(d, 0)) != NULL && a->n > 0) {   /* standing, its animation 0 */
            int tot = 0, i, at;
            const MugenFrame *fr = &a->f[0];
            for (i = 0; i < a->n; i++) tot += a->f[i].time > 0 ? a->f[i].time : 1;
            at = (int)(t % (uint32_t)(tot ? tot : 1));
            for (i = 0; i < a->n; i++) { int tm = a->f[i].time > 0 ? a->f[i].time : 1; if (at < tm) { fr = &a->f[i]; break; } at -= tm; }
            if (sd == 0) sel_preview(d, fr->group, fr->image);   /* player 1's: in the game's own preview */
            else if (quad_sprite(&q[n], d, fr->group, fr->image, -1)) {
                const MugenSprite *sp = mugen_sff_find(mugen_def_sff(d), fr->group, fr->image);
                int flip = sd == 1;   /* facing the middle */
                for (k = 0; k < 4; k++) {
                    double u = (k == 1 || k == 2) ? sp->w : 0, v = k >= 2 ? sp->h : 0;
                    double ox = (u - sp->ax + fr->x) * S * (flip ? -1 : 1), oy = (v - sp->ay + fr->y) * S;
                    q[n].x[k] = (float)(k_stand_x[sd] + ox); q[n].y[k] = (float)(k_stand_y + oy);
                }
                n++;
            }
        }
    }
    lock();
    memcpy(s_q[1], q, (size_t)n * sizeof q[0]);
    s_nq[1] = n;
    unlock();
}

void mvc2_mugen_frame(void)
{
    extern int mvc2_net_offline(void);
    static int was_fight;
    int sd, fight;
    s_frame++;
    if (s_ndef < 0) {
        const char *t = getenv("MVC2_MUGEN_TEST");   /* MVC2_MUGEN_TEST=<slot>: that slot is the MUGEN character, whatever was picked */
        load_all();
        if (t && s_ndef > 0) { int sl = atoi(t); s_test = 1; if (sl >= 0 && sl < 6) s_mugen_member[sl & 1][sl >> 1] = 1; }
    }
    if (s_ndef <= 0) return;
    tune_watch();
    if (!mvc2_net_offline()) return;
    overrides_update();
    if (GP(GRID_CELL)[0] == 0xFF) GP(GRID_CELL)[0] = (uint8_t)STANDIN;
    if (select_on() && !s_test) {
        for (sd = 0; sd < 2; sd++) {   /* the buttons pressed: the palette a pick takes */
            static uint16_t last[2];
            static const struct { uint16_t bit; int pal; } k_btn[] = {
                { 0x0200, 1 }, { 0x0010, 2 }, { 0x0100, 3 }, { 0x0040, 4 }, { 0x0008, 5 }, { 0x0020, 6 } };
            uint16_t r;
            int b;
            memcpy(&r, GP(INREC + 0x18u * (uint32_t)sd), 2);
            for (b = 0; b < 6; b++) if ((r & k_btn[b].bit) && !(last[sd] & k_btn[b].bit)) s_sel_button[sd] = k_btn[b].pal;
            last[sd] = r;
        }
        for (sd = 0; sd < 2; sd++) {
            uint8_t pk = GP(MVC2_SELECT_PICKS + (uint32_t)sd)[0] & 7, prev = s_prev_picks[sd];
            int m, rising = 0;
            for (m = 0; m < 3; m++) rising += (pk & (1u << m)) && !(prev & (1u << m));
            for (m = 0; m < 3; m++) {
                /* more than one at once: the team shown again, not picked (Arcade's next fight): kept as it was */
                if ((pk & (1u << m)) && !(prev & (1u << m)) && rising == 1) {
                    int on = GP(SEL_COL + (uint32_t)sd)[0] == 0 && GP(SEL_ROW + (uint32_t)sd)[0] == 6;
                    s_mugen_member[sd][m] = on ? 1 : 0;
                    s_mugen_pal[sd][m] = s_sel_button[sd];
                    if (on) fprintf(stderr, "[MUGEN] team %d member %d: %s, palette %d\n", sd + 1, m + 1, mugen_def_name(s_def[0]), s_sel_button[sd]);
                }
                if (!(pk & (1u << m)) && (prev & (1u << m))) s_mugen_member[sd][m] = 0;
            }
            s_prev_picks[sd] = pk;
        }
        {   /* the picks are the next fight's line-up now (training's character select can come back with the fight
             * flag still up: the fight's start would keep the last one's) */
            static uint32_t sel_seen;
            int i;
            if (s_frame - sel_seen > 1 && s_world) end_fight();   /* the select screen again: the last fight's gone */
            sel_seen = s_frame;
            for (i = 0; i < 6; i++) if (!s_slot[i].c) { s_slot[i].on = s_mugen_member[i & 1][i >> 1]; s_slot[i].def = 0; }
        }
        select_quads();
        ring_update(1);
    } else {
        ring_update(0);
        s_prev_picks[0] = s_prev_picks[1] = 0;
        s_sel_hover[0] = s_sel_hover[1] = 0;
        lock(); s_nq[1] = 0; unlock();
    }
    fight = mvc2_match_on();
    if (fight != was_fight && getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u fight flag %d\n", s_frame, fight);
    {
        static uint32_t last_upd;
        if (s_update_frame != last_upd && s_update_frame == s_frame && last_upd + 1 != s_frame && getenv("MVC2_MUGEN_LOG"))
            fprintf(stderr, "[MUGEN] f%u fighter updates start (fight flag %d)\n", s_frame, fight);
        last_upd = s_update_frame;
    }
    if (fight && !was_fight) {
        int i;
        end_fight();
        for (i = 0; i < 6; i++) { s_slot[i].on = s_mugen_member[i & 1][i >> 1]; s_slot[i].def = 0; }
    }
    if (!fight && was_fight) end_fight();
    if (fight && was_fight) {
        /* the next fight without the flag going down (Arcade): the round timer back up, or no fighter updates for
         * a while (the screens between) */
        static uint8_t last_timer;
        uint8_t tm = GP(MVC2_TIMER)[0];
        int i;
        if (tm > last_timer + 5 && last_timer && !GP(PAUSED)[0]) end_fight();
        last_timer = tm;
        for (i = 0; i < 6; i++) {   /* a refill on any fighter: training */
            int32_t hp = *(const int32_t *)GP(fighter_of(i) + MVC2_F_HEALTH);
            if (!s_slot[i].drive && s_seen_hp[i] > 0 && hp >= s_seen_hp[i] + 20) s_training = 1;
            s_seen_hp[i] = hp;
        }
    }
    was_fight = fight;
    if (fight) {   /* the intros: the game draws its fighters before their updates run; ours plays its own */
        int i, any = 0;
        for (i = 0; i < 6; i++) {
            Slot *s = &s_slot[i];
            uint32_t f = fighter_of(i);
            const uint8_t *p = GP(f);
            if (!s->on || s->drive || s->ko || s->tagout || s->assist || !p[0] || (p[MVC2_F_CHAR] != STANDIN && !s_test)) continue;
            if (s_frame - s_update_frame <= 2) continue;       /* the fight runs: take_over's */
            if (!s->intro) {
                if (s->shown || p[MVC2_F_ORDER] != 0) continue;  /* only a point, at the start */
                if (!make_char(s, i, f)) continue;
                mugen_char_park(s->c, 0);
                mugen_char_set_pos(s->c, KF(f + 0x34) / S, 0);
                mugen_world_set_roundstate(s_world, 1);
                mugen_char_set_state(s->c, 191);
                s->intro = s->shown = 1;
                if (getenv("MVC2_MUGEN_LOG")) fprintf(stderr, "[MUGEN] f%u slot %d intro\n", s_frame, i);
            }
            any = 1;
        }
        if (any && s_ticked != s_frame) tick_world();
    }
    {   /* gone from the screen (the next member came in): no longer drawn */
        int i;
        for (i = 0; i < 6; i++)
            if (s_slot[i].shown && !s_slot[i].drive && !GP(fighter_of(i))[0]) {
                s_slot[i].shown = s_slot[i].assist = s_slot[i].tagout = s_slot[i].played = s_slot[i].play = 0;
                if (s_slot[i].c && !s_slot[i].ko) mugen_char_park(s_slot[i].c, 1);
            }
    }
}
