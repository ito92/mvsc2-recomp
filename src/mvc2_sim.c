/* Simultaneous fighters: two or three members of a team on screen at once (work in progress).
 *
 * sub_0005A4A0(fighter, state) is the game's set-state call (+0x1E4 state, +0x1E5 the one before). A partner that is
 * not the point, back to standing after an assist, asks it for state 28 (leave the screen); simultaneous mode keeps it
 * there instead. scripts/patch_gen.ps1 calls mvc2_sim_state at the function's entry: the return value is the state to
 * set, or -1 to drop the request.
 *
 * MVC2_SIM_LOG=1 logs every request for state 28, with the caller. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mvc2_fighters.h"

extern ptrdiff_t g_xbox_mem_offset;
#define GP(a) ((uint8_t *)g_xbox_mem_offset + (uint32_t)(a))

int mvc2_sim_state(uint32_t ret, uint32_t fighter, uint32_t state)
{
    static int log = -1;
    if (log < 0) log = getenv("MVC2_SIM_LOG") != NULL;
    state &= 0xFF;
    if (log && state == 28 && fighter >= MVC2_FIGHTER_BASE && fighter < MVC2_FIGHTER_BASE + 6 * MVC2_FIGHTER_STRIDE) {
        const uint8_t *f = GP(fighter);
        fprintf(stderr, "[SIM] F%u -> 28 from %08X: was %u, on %u act %u place %u alive %u\n",
                (fighter - MVC2_FIGHTER_BASE) / MVC2_FIGHTER_STRIDE, ret, f[0x1E4], f[0], f[0x13C], f[0x425], f[4]);
    }
    return (int)state;
}

/* The launcher menu's setting (launcher.ini simultaneous=); MVC2_SIM=0|1 overrides it. */
static int s_on, s_env = -1;
static int env_sim(void)
{
    if (s_env == -1) { const char *e = getenv("MVC2_SIM"); s_env = e && *e ? atoi(e) > 0 : -2; }
    return s_env;
}
int  mvc2_net_session(void);   /* mvc2_netplay.c */
/* Never in netplay: both PCs must run the same game, whatever each one's menu says. */
int  mvc2_sim_on(void) { return !mvc2_net_session() && (env_sim() >= 0 ? env_sim() : s_on); }
void mvc2_sim_set(int on) { s_on = on != 0; }
int mvc2_sim_setting(void) { return s_on; }   /* the menu's setting, without the overrides */

/* sub_0016CA20, the team manager, is about to send this on-screen, idle partner out: non-zero keeps it on screen. */
int mvc2_sim_keep(uint32_t fighter)
{
    if (!mvc2_sim_on() || fighter < MVC2_FIGHTER_BASE || fighter >= MVC2_FIGHTER_BASE + 6 * MVC2_FIGHTER_STRIDE)
        return 0;
    return GP(fighter)[4] == 1;   /* alive */
}

/* ---- each fighter its own controller ---------------------------------------------------------------------------
 * The game turns pads into input records (0x18 bytes from 0x600940, sub_0001A0E0): record 0 and 1 are the two sides',
 * 2 and 3 the controllers no side uses; +0x14 is the controller's number. A fighter reads its side's record. Around
 * a fighter's update (sub_000566B0, wrapped in recomp_manual.c) its side's record is swapped for that of the
 * controller that plays it (mvc2_teams: FIGHTER PLAYERS), or for an empty one when it has none: a partner with no
 * player of its own stands. Players 5 and 6, whom the game has no controller for, get a record made the same way
 * (mvc2_teams_extra_record). The point of a team played 1 per team keeps its side's input. A CPU fighter (+0x541) is
 * left to the game. */
#define REC(i)    GP(0x600940u + 0x18u * (uint32_t)(i))
#define REC_SIZE  0x18u
int  mvc2_teams_sim_pad(int sd, int m);   /* mvc2_teams.c: the controller for that fighter, -1 none, -2 its side's */

static uint8_t s_saved[REC_SIZE];
static int s_side = -1, s_other = -1;

int mvc2_sim_input_begin(uint32_t fighter)
{
    const uint8_t *f;
    int slot, sd, pad, r;
    if (!mvc2_sim_on() || !mvc2_match_on() || fighter < MVC2_FIGHTER_BASE ||
        fighter >= MVC2_FIGHTER_BASE + 6 * MVC2_FIGHTER_STRIDE || (fighter - MVC2_FIGHTER_BASE) % MVC2_FIGHTER_STRIDE)
        return 0;
    f = GP(fighter);
    if (f[0x541]) return 0;
    slot = (int)((fighter - MVC2_FIGHTER_BASE) / MVC2_FIGHTER_STRIDE);
    sd = slot & 1;
    pad = mvc2_teams_sim_pad(sd, slot >> 1);
    if (pad == -2) return 0;
    for (r = 0; r < 4; r++) if (pad >= 0 && pad < 4 && GP(0x600940u + 0x18u * (uint32_t)r)[0x14] == pad) break;
    {   /* MVC2_SIM_LOG: what each fighter reads, when it changes */
        static int log = -1, last[6] = { -9, -9, -9, -9, -9, -9 };
        if (log < 0) log = getenv("MVC2_SIM_LOG") != NULL;
        if (log && last[slot] != pad * 8 + r) {
            fprintf(stderr, "[SIM] F%d (team %d fighter %d): controller %d, record %d\n", slot, sd + 1, slot / 2 + 1, pad, r);
            last[slot] = pad * 8 + r;
        }
    }
    if (r == sd) return 0;                       /* its side's own controller */
    s_side = sd;
    memcpy(s_saved, REC(sd), REC_SIZE);
    if (r < 4) {                                  /* swap the two records */
        uint8_t t[REC_SIZE];
        s_other = r;
        memcpy(t, REC(r), REC_SIZE);
        memcpy(REC(r), REC(sd), REC_SIZE);
        memcpy(REC(sd), t, REC_SIZE);
    } else {                                      /* no controller: no buttons (the record's other fields kept) */
        extern const uint8_t *mvc2_teams_extra_record(int pad);
        const uint8_t *x = mvc2_teams_extra_record(pad);   /* players 5 and 6: a record made for them (mvc2_teams.c) */
        s_other = -1;
        if (x) memcpy(REC(sd), x, 0x10);
        else memset(REC(sd), 0, 0x10);
    }
    /* +0x4F0, the buttons its input history is built from, was copied from the side's record before the fighters'
     * updates: this fighter's own instead. */
    memcpy(GP(fighter) + 0x4F0, REC(sd), 2);
    return 1;
}

void mvc2_sim_input_end(void)
{
    if (s_side < 0) return;
    if (s_other >= 0) {
        uint8_t t[REC_SIZE];
        memcpy(t, REC(s_other), REC_SIZE);
        memcpy(REC(s_other), REC(s_side), REC_SIZE);
        memcpy(REC(s_side), t, REC_SIZE);
    } else memcpy(REC(s_side), s_saved, REC_SIZE);
    s_side = s_other = -1;
}

/* ---- bringing the partners in ------------------------------------------------------------------------------------
 * Every frame of a fight (the pad hook): a living partner off screen, its point standing on the ground in control,
 * jumps in the way a tag brings a fighter in (state 28, +0x26A 9), keeping its place in the rotation, so the point
 * stays the point. The team manager then keeps it (mvc2_sim_keep). */
#define F_ON      0x000
#define F_ALIVE   0x004
#define F_HIT     0x005
#define F_ACTIVE  0x13C
#define F_STATE   0x1E4
#define F_PREV    0x1E5
#define F_ENTRY   0x26A
#define F_ORDER   0x425
#define F_HEALTH  0x434

#define F_X       0x034   /* float */
#define BEHIND    55.0f   /* how far behind the one in front a partner lands */

static float s_target[6];
static int s_entering[6];
static int s_joined[6];      /* a partner this file brought in and that has landed: the camera follows it too */

static void enter(uint8_t *p)
{
    p[F_ENTRY] = 9; p[0x269] = 1; p[6] = 0; p[7] = 0; p[F_ALIVE] = 1; p[F_HIT] = 0;
    p[F_ACTIVE] = 1; p[F_ON] = 1; p[F_PREV] = p[F_STATE]; p[F_STATE] = 28;
}

static float fx(const uint8_t *p) { float v; memcpy(&v, p + F_X, 4); return v; }

/* A fighter turns to face the fighter +0x220 points to (sub_00059CB0, called from most states); round setup
 * (sub_00059910) sets it to the opposing point. With whole teams on screen it is kept on the nearest opponent on
 * screen. (+0x1CC, the opposing point for a partner, is left alone: pointed elsewhere, partners moved in slow motion.) The choice is this file's own, kept from frame to frame and changed only
 * once another opponent is clearly nearer, so two at about the same distance do not make it turn back and forth
 * either. (+0x1DC is the other fighter of a throw, set only while one is on: left alone.) */
#define F_TARGET  0x220
#define SWITCH_MARGIN 32.0f

static uint32_t s_aim[6], s_aim_was[6];
static uint32_t s_updates[6];   /* each fighter's updates (MVC2_SIM_LOG: per second) */
static int s_log = -1;

static void aim_at_nearest(void)
{
    int s, t;
    for (s = 0; s < 6; s++) {
        uint32_t me = MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)s, best = 0, cur = s_aim[s], t2;
        uint8_t *p = GP(me);
        float bd = 1e9f, cd = 1e9f;
        if (!p[F_ON]) { s_aim[s] = s_aim_was[s] = 0; continue; }
        for (t = (s & 1) ^ 1; t < 6; t += 2) {
            uint32_t q = MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)t;
            const uint8_t *o = GP(q);
            float d;
            if (!o[F_ON] || *(const int32_t *)(o + F_HEALTH) <= 0) continue;
            d = fx(o) - fx(p); if (d < 0) d = -d;
            if (d < bd) { bd = d; best = q; }
            if (q == cur) cd = d;
        }
        if (!best) continue;                                   /* nobody to face: the game's own */
        /* the one chosen is gone, or another is clearly nearer; not while guarding (18, 19): back is away from the one
         * aimed at, so a guard held stays one when another opponent comes nearer on the other side */
        if (cd >= 1e9f || (bd + SWITCH_MARGIN < cd && p[F_STATE] != 18 && p[F_STATE] != 19)) cur = best;
        s_aim[s] = cur;
        memcpy(&t2, p + F_TARGET, 4);
        if (s_log && s_aim_was[s] && t2 != s_aim_was[s])   /* the game put another one there since the last frame */
            { static int said[6]; if (said[s]++ < 3) fprintf(stderr, "[SIM] F%d target %08X put back to %08X by the game\n", s, s_aim_was[s], t2); }
        memcpy(p + F_TARGET, &cur, 4);
        s_aim_was[s] = cur;
    }
}

/* The tag-in jump leaps toward the opponent; a partner is kept at its spot behind its point (on its own side) until
 * it has landed. */
static int s_wait[6];
#define wait s_wait

void mvc2_sim_frame(int fight_frames)
{
    int sd, m;
    if (!mvc2_sim_on() || !fight_frames) {
        memset(wait, 0, sizeof wait); memset(s_entering, 0, sizeof s_entering); memset(s_aim, 0, sizeof s_aim); memset(s_aim_was, 0, sizeof s_aim_was);
        memset(s_joined, 0, sizeof s_joined);
        return;
    }
    if (s_log < 0) s_log = getenv("MVC2_SIM_LOG") != NULL;
    {
        static uint32_t n;
        if (s_log > 0 && ++n % 45 == 0) {
            uint32_t c0, c1;
            float cx;
            memcpy(&c0, GP(0x334FB0u), 4); memcpy(&c1, GP(0x334F7Cu), 4); memcpy(&cx, GP(0x5C9E4Cu), 4);
            extern int mvc2_session_frame(void);
            fprintf(stderr, "[SIM] frame %d updates/s: %u %u %u %u %u %u; camera x %.0f on F%d and F%d\n", mvc2_session_frame(), s_updates[0],
                    s_updates[1], s_updates[2], s_updates[3], s_updates[4], s_updates[5], cx,
                    (int)((c0 - MVC2_FIGHTER_BASE) / MVC2_FIGHTER_STRIDE), (int)((c1 - MVC2_FIGHTER_BASE) / MVC2_FIGHTER_STRIDE));
            memset(s_updates, 0, sizeof s_updates);
        }
    }
    aim_at_nearest();
    for (sd = 0; sd < 2; sd++) {
        const uint8_t *point = NULL, *opp = NULL;
        int behind = 0;
        for (m = 0; m < 3; m++) {
            const uint8_t *p = GP(MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)(m * 2 + sd));
            const uint8_t *q = GP(MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)(m * 2 + (sd ^ 1)));
            if (p[F_ORDER] == 0) point = p;
            if (q[F_ORDER] == 0) opp = q;
        }
        for (m = 0; m < 3; m++) {   /* a partner still dropping in: held at its spot */
            int slot = m * 2 + sd;
            uint8_t *p = GP(MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)slot);
            if (!s_entering[slot]) continue;
            if (p[F_STATE] == 28 && p[F_ON]) memcpy(p + F_X, &s_target[slot], 4);
            else { s_entering[slot] = 0; s_joined[slot] = 1; }
        }
        if (!point || !point[F_ON] || point[F_STATE] != 0) continue;     /* the point standing: the round is on */
        { extern int mvc2_teams_boss(int); if (mvc2_teams_boss(sd)) continue; }   /* Abyss: its forms one at a time */
        for (m = 0; m < 3; m++) {
            int slot = m * 2 + sd;
            uint8_t *p = GP(MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)slot);
            if (p == point || p[F_ON] || *(const int32_t *)(p + F_HEALTH) <= 0) { wait[slot] = 0; continue; }
            if (++wait[slot] >= 30) {   /* half a second off screen */
                float away = opp && fx(opp) < fx(point) ? 1.0f : -1.0f;   /* the way from the opponent */
                int k, on = 0;
                for (k = 0; k < 3; k++) {   /* behind the point and any partner already in */
                    const uint8_t *q = GP(MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)(k * 2 + sd));
                    if (q != point && q != p && q[F_ON]) on++;
                }
                behind = on + 1;
                s_target[slot] = fx(point) + away * BEHIND * (float)behind;
                s_entering[slot] = 1;
                enter(p);
                if (s_log) fprintf(stderr, "[SIM] F%d enters\n", slot);
                memcpy(p + F_X, &s_target[slot], 4);
                wait[slot] = 0;
            }
        }
    }
}

/* sub_000566B0 builds a fighter's input history (sub_00057580, what its moves read) only for the point (+0x425 0):
 * non-zero lets a partner through too that has a player of its own, or that the game's CPU plays (mvc2_sim_place). */
int mvc2_sim_controls(uint32_t fighter)
{
    int slot;
    if (!mvc2_sim_on() || fighter < MVC2_FIGHTER_BASE || fighter >= MVC2_FIGHTER_BASE + 6 * MVC2_FIGHTER_STRIDE)
        return 0;
    slot = (int)((fighter - MVC2_FIGHTER_BASE) / MVC2_FIGHTER_STRIDE);
    if (!GP(fighter)[F_ON]) return 0;
    if (GP(fighter)[0x541]) return mvc2_match_on();
    return mvc2_teams_sim_pad(slot & 1, slot >> 1) >= 0;
}

/* The game's CPU opponent (sub_00045420, patched) thinks only for a fighter in rotation place 0 (+0x425), the point:
 * in a simultaneous fight every fighter on screen is given place 0 there, so the CPU's partners fight too. */
int mvc2_sim_place(uint32_t fighter)
{
    const uint8_t *p = GP(fighter);
    if (mvc2_sim_on() && mvc2_match_on() && p[F_ON] && *(const int32_t *)(p + F_HEALTH) > 0) return 0;
    return p[0x425];
}

/* The end of sub_0016BF60 (scripts/patch_gen.ps1), every frame, after it has pointed every fighter's opponent at the
 * other team's point: each fighter's nearest opponent again, so the hit checks, pushes and camera between it and the
 * fighters' updates see the same one as the update. */
void mvc2_sim_retarget(void)
{
    int s;
    if (!mvc2_sim_on()) return;
    for (s = 0; s < 6; s++) {
        uint8_t *p = GP(MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)s);
        if (s_aim[s] && p[F_ON]) memcpy(p + F_TARGET, &s_aim[s], 4);
    }
}

/* The camera follows two fighters, which sub_00013E20 takes every frame from the team order: the two points
 * (0x334FB0 and 0x334F7C). With whole teams on screen they are the leftmost and the rightmost of those two and the
 * partners that have entered and landed (hooked after it, scripts/patch_gen.ps1), so a partner at the edge of the
 * screen scrolls it too. Only those: before a round starts the partners stand on screen at spots the camera must not
 * go to. A fighter knocked out is left out, even a point, unless that leaves fewer than two (the end of the round). */
void mvc2_sim_camera(void)
{
    uint32_t a = 0, b = 0, cam0, cam1;
    float lo = 1e9f, hi = -1e9f;
    int s;
    if (!mvc2_sim_on()) return;
    memcpy(&cam0, GP(0x334FB0u), 4);
    memcpy(&cam1, GP(0x334F7Cu), 4);
    for (s = 0; s < 6; s++) {
        uint32_t f = MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)s;
        const uint8_t *p = GP(f);
        float x;
        if (*(const int32_t *)(p + F_HEALTH) <= 0) continue;   /* knocked out, lying on the floor: not followed */
        if (f != cam0 && f != cam1 && (!s_joined[s] || !p[F_ON] || p[F_STATE] == 28)) continue;
        x = fx(p);
        if (x < lo) { lo = x; a = f; }
        if (x > hi) { hi = x; b = f; }
    }
    if (!a || !b || a == b) return;
    if ((a == cam0 && b == cam1) || (a == cam1 && b == cam0)) return;
    if (fx(GP(cam0)) > fx(GP(cam1))) { uint32_t t = a; a = b; b = t; }   /* the side the game put each on */
    memcpy(GP(0x334FB0u), &a, 4);
    memcpy(GP(0x334F7Cu), &b, 4);
}

/* Around each fighter's update (recomp_manual.c): the game puts the opposing point back in +0x220 every frame, so
 * the nearest opponent chosen for it is set again right before its update. */
void mvc2_sim_update_pre(uint32_t fighter)
{
    int slot;
    if (!mvc2_sim_on() || fighter < MVC2_FIGHTER_BASE || fighter >= MVC2_FIGHTER_BASE + 6 * MVC2_FIGHTER_STRIDE ||
        (fighter - MVC2_FIGHTER_BASE) % MVC2_FIGHTER_STRIDE)
        return;
    slot = (int)((fighter - MVC2_FIGHTER_BASE) / MVC2_FIGHTER_STRIDE);
    s_updates[slot]++;
    if (s_aim[slot] && GP(fighter)[F_ON]) memcpy(GP(fighter) + F_TARGET, &s_aim[slot], 4);
}

void mvc2_sim_update_post(uint32_t fighter)
{
    static int said[6];
    uint32_t t;
    int slot;
    if (s_log <= 0 || fighter < MVC2_FIGHTER_BASE || fighter >= MVC2_FIGHTER_BASE + 6 * MVC2_FIGHTER_STRIDE ||
        (fighter - MVC2_FIGHTER_BASE) % MVC2_FIGHTER_STRIDE)
        return;
    slot = (int)((fighter - MVC2_FIGHTER_BASE) / MVC2_FIGHTER_STRIDE);
    memcpy(&t, GP(fighter) + F_TARGET, 4);
    if (s_aim[slot] && t != s_aim[slot] && said[slot]++ < 3)
        fprintf(stderr, "[SIM] F%d target put back to %08X inside its own update\n", slot, t);
}
#undef wait

/* A debug savestate's share of this file (mvc2_savestate.c): the partners' entries and each fighter's chosen
 * opponent. */
#define SIM_PART(X) X(s_wait) X(s_target) X(s_entering) X(s_joined) X(s_aim) X(s_aim_was)
#define SIM_SIZE(v) + sizeof v
#define SIM_COPY(v) memcpy(d, v, sizeof v); d += sizeof v;
#define SIM_PASTE(v) memcpy(v, s, sizeof v); s += sizeof v;
size_t mvc2_sim_state_bytes(void) { return 0 SIM_PART(SIM_SIZE); }
void mvc2_sim_state_copy(uint8_t *d) { SIM_PART(SIM_COPY) }
void mvc2_sim_state_paste(const uint8_t *s) { SIM_PART(SIM_PASTE) }
