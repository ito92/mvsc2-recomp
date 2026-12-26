/*
 * mvc2_lab.c -- a live memory lab for reverse engineering (MVC2_LAB=<file>), off unless set.
 *
 * Every frame (the pad poll, mvc2_teams_pad_hook) the lines appended to <file> since the last read are run:
 *   w8|w16|w32 <addr> <value>     write once (hex)
 *   h8|h16|h32 <addr> <value>     hold: write every frame until "unhold <addr>" or "unhold"
 *   wf <addr> <float>             write a float once
 *   dump <path>                   the six fighter structures (6 x 0x5C0) and the team order (24 bytes) to <path>
 *   rec <frames> <path>           the same, appended every frame for <frames> frames
 *   mem <addr> <len> <path>       any guest range to <path>
 *   mrec <frames> <addr> <len> <path>  that range appended every frame (u32 frame first) for <frames> frames (4 at once)
 *   keys                          the keyboard keys (Windows virtual-key codes) the toolkit holds as down
 *   when8 <addr> <value> <line>   run <line> (any command above) once, on the first frame the byte equals <value>
 *   at <frame> <line>             run <line> once, at the lab's frame <frame> (decimal) or the first one after
 *   touch <path> [text]           create a file holding [text] (a shot request, <path>.req: text names it)
 *   say <text>                    echo to stderr with the frame number (to mark a log)
 *   state save|load|replay [slot] a debug savestate (mvc2_savestate.c), slot 1-4, at the next frame's top
 *   pad <n> <bits> <frames>       set the game's input bits (MVC2_IN_*, hex) of controller n's (0-3) pad entry
 *                                 for <frames> frames, after the ones queued for it (several lines: a sequence);
 *                                 4 and 5 are players 5 and 6 (mvc2_teams_extra_pad), connected meanwhile
 *   player <team> <fighter> <p>   FIGHTER PLAYERS: team 1-2's fighter 1-3 is played by player p (1-6, 0 auto)
 *   random 0|1                    DEBUG > RANDOM CHARACTERS off or on
 * Addresses are guest addresses; F<n>+<off> is fighter slot n's structure plus <off> (hex).
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mvc2_fighters.h"

extern ptrdiff_t g_xbox_mem_offset;
#define GP(a) ((uint8_t *)g_xbox_mem_offset + (uint32_t)(a))
#define NHOLD 64

typedef struct { uint32_t addr, val; int size; } Hold;
static Hold s_hold[NHOLD];
static int s_nhold;
static FILE *s_rec;
static int s_rec_left;
#define NMREC 4
static FILE *s_mrec[NMREC];
static int s_mrec_left[NMREC];
static uint32_t s_mrec_addr[NMREC], s_mrec_len[NMREC];
static uint32_t s_frame;
#define NWHEN 64
typedef struct { uint32_t addr; uint8_t val; uint32_t at; char line[200]; } When;
static When s_when[NWHEN];
static int s_nwhen;
typedef struct { uint32_t bits; int frames; } PadPress;
#define NPRESS 64
static PadPress s_press[6][NPRESS];
static int s_npress[6];
uint8_t *mvc2_teams_extra_pad(int i);

static uint32_t parse_addr(const char *s)
{
    if (s[0] == 'F' || s[0] == 'f') {
        int slot = atoi(s + 1);
        const char *p = strchr(s, '+');
        return MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)slot + (p ? (uint32_t)strtoul(p + 1, NULL, 16) : 0);
    }
    return (uint32_t)strtoul(s, NULL, 16);
}

static void put(uint32_t a, uint32_t v, int size)
{
    if (size == 1) *GP(a) = (uint8_t)v;
    else if (size == 2) memcpy(GP(a), &(uint16_t){ (uint16_t)v }, 2);
    else memcpy(GP(a), &v, 4);
}

static void dump_to(FILE *f)
{
    fwrite(GP(MVC2_FIGHTER_BASE), 1, 6 * MVC2_FIGHTER_STRIDE, f);
    fwrite(GP(0x5F8ED8u), 1, 24, f);
}

static void run(char *line)
{
    char cmd[16] = "", a[300] = "", b[300] = "", c[300] = "";
    int n = sscanf(line, "%15s %299s %299s %299s", cmd, a, b, c);
    if (n < 1) return;
    if ((!strcmp(cmd, "when8") || !strcmp(cmd, "at")) && n >= 3 && s_nwhen < NWHEN) {
        int at = cmd[0] == 'a';
        const char *rest = line;
        int w;
        for (w = 0; w < (at ? 2 : 3) && *rest; w++) { while (*rest == ' ') rest++; while (*rest && *rest != ' ') rest++; }
        while (*rest == ' ') rest++;
        s_when[s_nwhen].addr = at ? 0 : parse_addr(a);
        s_when[s_nwhen].val = at ? 0 : (uint8_t)strtoul(b, NULL, 16);
        s_when[s_nwhen].at = at ? (uint32_t)atoi(a) : 0;
        snprintf(s_when[s_nwhen].line, sizeof s_when[0].line, "%s", rest);
        s_nwhen++;
        fprintf(stderr, "[LAB] f%u %s", s_frame, line);
        return;
    }
    if (!strcmp(cmd, "keys")) {
        extern int xbox_FramebufferKeyDown(int vk);
        int vk;
        fprintf(stderr, "[LAB] f%u keys down:", s_frame);
        for (vk = 1; vk < 256; vk++) if (xbox_FramebufferKeyDown(vk)) fprintf(stderr, " %02X", vk);
        fprintf(stderr, "\n");
        return;
    }
    if (!strcmp(cmd, "state") && n >= 2) {
        extern void mvc2_savestate_request(int what, int slot);
        int what = !strcmp(a, "save") ? 1 : !strcmp(a, "load") ? 2 : !strcmp(a, "replay") ? 3 : !strcmp(a, "win") ? 4 : 0;
        if (what) mvc2_savestate_request(what, n >= 3 ? atoi(b) - 1 : -1);
        return;
    }
    if (!strcmp(cmd, "touch") && n >= 2) { FILE *t = fopen(a, "wb"); if (t) { if (n >= 3) fputs(b, t); fclose(t); } return; }   /* a request file (MVC2_SHOT's, MVC2_GL_DRAWLOG's) on a set frame */
    if (!strcmp(cmd, "say")) { fprintf(stderr, "[LAB] f%u %s", s_frame, line + 4); return; }
    if (cmd[0] == 'w' && cmd[1] != 'f' && n >= 3) {
        put(parse_addr(a), (uint32_t)strtoul(b, NULL, 16), atoi(cmd + 1) / 8);
    } else if (!strcmp(cmd, "wf") && n >= 3) {
        float v = strtof(b, NULL);
        memcpy(GP(parse_addr(a)), &v, 4);
    } else if (cmd[0] == 'h' && n >= 3 && s_nhold < NHOLD) {
        s_hold[s_nhold++] = (Hold){ parse_addr(a), (uint32_t)strtoul(b, NULL, 16), atoi(cmd + 1) / 8 };
    } else if (!strcmp(cmd, "unhold")) {
        if (n < 2) s_nhold = 0;
        else {
            uint32_t ad = parse_addr(a);
            int i, j = 0;
            for (i = 0; i < s_nhold; i++) if (s_hold[i].addr != ad) s_hold[j++] = s_hold[i];
            s_nhold = j;
        }
    } else if (!strcmp(cmd, "dump") && n >= 2) {
        FILE *f = fopen(a, "wb");
        if (f) { dump_to(f); fclose(f); }
    } else if (!strcmp(cmd, "mrec") && n >= 4) {
        char p5[512] = "";
        sscanf(line, "%*s %*s %*s %*s %511s", p5);
        int k;
        for (k = 0; k < NMREC - 1 && s_mrec[k]; k++) {}
        if (s_mrec[k]) fclose(s_mrec[k]);
        s_mrec[k] = fopen(p5, "wb");
        s_mrec_left[k] = atoi(a);
        s_mrec_addr[k] = (uint32_t)strtoul(b, NULL, 16);
        s_mrec_len[k] = (uint32_t)strtoul(c, NULL, 16);
    } else if (!strcmp(cmd, "rec") && n >= 3) {
        if (s_rec) fclose(s_rec);
        s_rec = fopen(b, "wb");
        s_rec_left = atoi(a);
    } else if (!strcmp(cmd, "pad") && n >= 4) {
        int pd = atoi(a);
        if (pd < 0 || pd > 5) pd = 0;
        if (s_npress[pd] < NPRESS) s_press[pd][s_npress[pd]++] = (PadPress){ (uint32_t)strtoul(b, NULL, 16), atoi(c) };
    } else if (!strcmp(cmd, "mstate") && n >= 3) {   /* mstate <slot> <state>: a MUGEN character into a state */
        extern void mvc2_mugen_lab_state(int slot, int state);
        mvc2_mugen_lab_state(atoi(a), atoi(b));
    } else if (!strcmp(cmd, "massist") && n >= 2) {   /* massist <0-2 | -1>: DEBUG > MUGEN ASSIST REC */
        extern void mvc2_mugen_assist_rec_set(int t);
        mvc2_mugen_assist_rec_set(atoi(a));
    } else if (!strcmp(cmd, "random") && n >= 2) {
        extern void mvc2_random_teams_set(int on);
        mvc2_random_teams_set(atoi(a));
    } else if (!strcmp(cmd, "player") && n >= 4) {
        extern void mvc2_teams_set_fighter_player(int sd, int m, int player);
        mvc2_teams_set_fighter_player(atoi(a) - 1, atoi(b) - 1, atoi(c) - 1);
    } else if (!strcmp(cmd, "hit") && n >= 4) {
        /* hit <attacker slot> <victim slot> <attack index>: register a hit the game's way (sub_0009DBD0) */
        extern __thread uint32_t g_eax, g_ecx, g_edx, g_esp, g_ebx, g_esi, g_edi;
        extern void sub_0009DBD0(void);
        uint32_t at = MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)atoi(a);
        uint32_t vi = MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)atoi(b);
        uint32_t se = g_eax, sc = g_ecx, sd = g_edx, sb = g_ebx, ss = g_esi, sdi = g_edi, sp = g_esp;
        GP(at)[0x1B5] = (uint8_t)strtoul(c, NULL, 16);
        GP(at)[0x1B0] = 0;
        g_esi = at; g_ecx = vi; g_eax = 1;
        g_esp -= 4; memcpy(GP(g_esp), &(uint32_t){ 0 }, 4);
        sub_0009DBD0();
        g_eax = se; g_ecx = sc; g_edx = sd; g_ebx = sb; g_esi = ss; g_edi = sdi; g_esp = sp;
    } else if (!strcmp(cmd, "alloc") && n >= 2) {
        extern uint32_t xbox_HeapAlloc(uint32_t size, uint32_t alignment);
        uint32_t g = xbox_HeapAlloc((uint32_t)strtoul(a, NULL, 16), 16);
        if (g) memset(GP(g), 0, strtoul(a, NULL, 16));
        fprintf(stderr, "[LAB] alloc %08X\n", g);
    } else if (!strcmp(cmd, "copy") && n >= 4) {
        memmove(GP(parse_addr(b)), GP(parse_addr(a)), strtoul(c, NULL, 16));
    } else if (!strcmp(cmd, "mem") && n >= 4) {
        FILE *f = fopen(c, "wb");
        if (f) { fwrite(GP(parse_addr(a)), 1, strtoul(b, NULL, 16), f); fclose(f); }
    } else {
        fprintf(stderr, "[LAB] ? %s", line);
        return;
    }
    fprintf(stderr, "[LAB] f%u %s", s_frame, line);
}

/* This frame's presses into the pad entries: from mvc2_lab_frame, and again after a session replay has put the
 * recorded pads in (mvc2_teams_pad_hook), so that the presses also work while replaying. */
static uint32_t s_now[6];
static int s_now_on[6];
void mvc2_lab_pads(void)
{
    int i;
    for (i = 0; i < 6; i++)
        if (s_now_on[i]) {
            uint8_t *e = i < 4 ? GP(0x590380u + 0x34u * (uint32_t)i) : mvc2_teams_extra_pad(i - 4);   /* the raw pad entries (mvc2_teams.c RAW) */
            if (i >= 4) { e[0] = 1; e[1] = 0x63; e[2] = 1; }
            *(uint32_t *)(e + 8) = s_now[i];
        }
}

void mvc2_lab_frame(void)
{
    static const char *path;
    static int checked;
    static long pos;
    int i;
    if (!checked) { checked = 1; path = getenv("MVC2_LAB"); }
    if (!path) return;
    s_frame++;
    {
        FILE *f = fopen(path, "rb");
        if (f) {
            char line[512];
            fseek(f, pos, SEEK_SET);
            while (fgets(line, sizeof line, f)) {
                if (!strchr(line, '\n')) break;    /* a line still being written */
                pos = ftell(f);
                run(line);
            }
            fclose(f);
        }
    }
    for (i = 0; i < s_nwhen; i++)
        if (s_when[i].at ? s_frame >= s_when[i].at : *GP(s_when[i].addr) == s_when[i].val) {
            char l[200];
            snprintf(l, sizeof l, "%s", s_when[i].line);
            memmove(&s_when[i], &s_when[i + 1], (size_t)(--s_nwhen - i) * sizeof s_when[0]);
            i--;
            run(l);
        }
    for (i = 0; i < s_nhold; i++) put(s_hold[i].addr, s_hold[i].val, s_hold[i].size);
    for (i = 0; i < 6; i++) {
        s_now_on[i] = s_npress[i] != 0;
        if (s_npress[i]) {
            s_now[i] = s_press[i][0].bits;
            if (--s_press[i][0].frames <= 0) memmove(&s_press[i][0], &s_press[i][1], --s_npress[i] * sizeof s_press[i][0]);
        }
    }
    mvc2_lab_pads();
    for (i = 0; i < NMREC; i++) if (s_mrec[i]) {
        fwrite(&s_frame, 4, 1, s_mrec[i]);
        fwrite(GP(s_mrec_addr[i]), 1, s_mrec_len[i], s_mrec[i]);
        if (--s_mrec_left[i] <= 0) { fclose(s_mrec[i]); s_mrec[i] = NULL; fprintf(stderr, "[LAB] f%u mrec done\n", s_frame); }
    }
    if (s_rec) {
        fwrite(&s_frame, 4, 1, s_rec);
        dump_to(s_rec);
        if (--s_rec_left <= 0) { fclose(s_rec); s_rec = NULL; fprintf(stderr, "[LAB] f%u rec done\n", s_frame); }
    }
}
