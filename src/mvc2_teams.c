/*
 * mvc2_teams.c -- fighters per team, and a controller per fighter (the launcher menu's, mvc2_menu_sdl.c; or
 * MVC2_TEAM_SIZE=<team 1>,<team 2> and MVC2_PAD_PER_FIGHTER=1).
 *
 * Fighters per team (1-3 each side, so 3v3, 2v3, 2v2, 1v1...): the game always picks three, and a team's members past
 * its size start every fight knocked out. Health 0 is all the game goes by: it never brings such a fighter in, its
 * assist calls the living partner instead, and the fight ends when the team's living members are down. Checked on a
 * 2-fighter team: the third member never came in and the fight ended after the other two (MVC2_TEAMEXP experiments,
 * December 2026). The size is taken at each fight's start, so a change in the menu applies from the next fight.
 *
 * A controller per fighter: each fighter has a player (controller), by default handed out in order over the fighters
 * that play (mvc2_teams_auto_player: 3v1 is players 1-3 against 4, 2v2 1 and 2 against 3 and 4), or set one by one
 * (the launcher menu's FIGHTER PLAYERS).
 * In a fight the team's input is the controller of whoever is on point (the game's rotation, MVC2_F_ORDER): when a
 * partner is tagged in, its own player takes over. A partner's player calls their own fighter's assist with one
 * button and tags it in with another (the menu's PARTNER ASSIST and PARTNER TAG, L1 and R1 by default; the tag is the
 * game's LP+LK or HP+HK for that partner, sent for TAG_FRAMES), as the point player still can; the game takes a tag
 * only from a point fighter free to make one. Their other buttons do nothing until their fighter is on point.
 * During a hyper combo the next fighter's player can enter their fighter's own hyper combo command to DHC.
 * Each fighter's controller also owns the team's cursor while choosing that fighter and its assist type.
 * In other menus team 1's controllers work as player 1, team 2's as player 2.
 * A controller that is not connected leaves its fighters to the team's other one.
 *
 * Neither is used in a netplay session (both PCs would have to agree). How the game reads its pads, and which pad
 * entry is which controller, is in mvc2_netplay.c (the raw entries: entry n is controller n + 1).
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mvc2_fighters.h"

extern ptrdiff_t g_xbox_mem_offset;
extern int mvc2_net_session(void);
#define GP(a)      ((uint8_t *)g_xbox_mem_offset + (uint32_t)(a))
#define FPTR(slot) GP(MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)(slot))
#define RAW_PADS   0x590380u
#define RAW_STRIDE 0x34u
#define RAW(i)     GP(RAW_PADS + RAW_STRIDE * (uint32_t)(i))
#define TEAM_ORDER 0x5F8ED8u    /* two arrays of three guest fighter pointers, in rotation order */

static int s_size[2] = { 3, 3 };              /* fighters per team, the setting */
static int s_fight_size[2] = { 3, 3 };        /* taken at the fight's start */
static int s_per_fighter;
static int s_env_done;
static int s_debug;                            /* MVC2_TEAMS_DEBUG=1: who is on point, which controller plays it */
static uint32_t s_fight_frames;

void mvc2_teams_set_size(int team1, int team2);

static void env_once(void)
{
    const char *e;
    if (s_env_done) return;
    s_env_done = 1;
    s_debug = getenv("MVC2_TEAMS_DEBUG") != NULL;
    if ((e = getenv("MVC2_TEAM_SIZE")) != NULL) {
        const char *c = strchr(e, ',');
        mvc2_teams_set_size(atoi(e), c ? atoi(c + 1) : atoi(e));
    }
    if ((e = getenv("MVC2_PAD_PER_FIGHTER")) != NULL) s_per_fighter = atoi(e) != 0;
}

void mvc2_teams_set_size(int team1, int team2)
{
    s_size[0] = team1 < 1 ? 1 : team1 > 3 ? 3 : team1;
    s_size[1] = team2 < 1 ? 1 : team2 > 3 ? 3 : team2;
}
void mvc2_teams_get_size(int *team1, int *team2) { env_once(); *team1 = s_size[0]; *team2 = s_size[1]; }
void mvc2_teams_set_per_fighter(int on) { s_per_fighter = on != 0; }
int  mvc2_teams_per_fighter(void) { env_once(); return s_per_fighter; }

/* ---- fighters per team ------------------------------------------------------------------------------------------- */

/* The final boss: Abyss's three forms (character IDs 0x18-0x1A, mvc2_fighters.c) are team 2's three members, the next
 * coming in when one is beaten. Such a team keeps all three whatever its size, and fights one at a time (mvc2_sim.c). */
int mvc2_teams_boss(int sd)
{
    int m;
    for (m = 0; m < 3; m++) {
        uint8_t id = FPTR(MVC2_FIGHTER_SLOT(sd, m))[1];
        if (id >= 0x18 && id <= 0x1A) return 1;
    }
    return 0;
}

static int s_rand_teams = 1;
static int s_perm[6] = { 0, 1, 2, 3, 4, 5 };   /* NPL players */
static int pad_on(int i);
static int base_player(int sd, int m);
static int player_of(int sd, int m);
/* At the character select's start (no picks made yet): the players shuffled, so each picks the fighter they will
 * play; kept until the next select (a training restart, the fights after). Both sides played by people only
 * (0x6555F8: the sides in, 1 and 2; 1 alone in Arcade and Score Attack). */
#define SIDES_IN 0x006555F8u
static void shuffle_players(void)
{
    int list[6], n = 0, sd, m, i, j, seen[6] = { 0 };
    uint32_t h = 2166136261u;
    static uint32_t rounds;
    for (i = 0; i < 6; i++) s_perm[i] = i;
    {   /* MVC2_RANDOM_PLAYERS=0|1 overrides the menu */
        static int env = -2;
        if (env == -2) { const char *e = getenv("MVC2_RANDOM_PLAYERS"); env = e && *e ? atoi(e) > 0 : -1; }
        if (!(env >= 0 ? env : s_rand_teams) || !s_per_fighter) return;
    }
    if ((*GP(SIDES_IN) & 3) != 3) return;   /* a CPU side */
    for (sd = 0; sd < 2; sd++)
        for (m = 0; m < s_size[sd]; m++) {
            int p = base_player(sd, m);
            if (p >= 0 && p < 6 && !seen[p] && pad_on(p)) { seen[p] = 1; list[n++] = p; }
        }
    if (n < 3) return;   /* two players: one on each team as it is */
    for (i = 0; i < 0x200; i += 4) h = (h ^ *(const uint32_t *)GP(0x006555A0u + (uint32_t)i)) * 16777619u;
    h ^= ++rounds * 0x9E3779B9u;
    {
        int sh[6];
        memcpy(sh, list, sizeof sh);
        for (i = n - 1; i > 0; i--) {
            int t;
            h = h * 1664525u + 1013904223u;
            j = (int)((h >> 8) % (uint32_t)(i + 1));
            t = sh[i]; sh[i] = sh[j]; sh[j] = t;
        }
        for (i = 0; i < n; i++) s_perm[list[i]] = sh[i];
    }
    fprintf(stderr, "[TEAMS] random player teams:");
    for (sd = 0; sd < 2; sd++) {
        fprintf(stderr, sd ? " against" : "");
        for (m = 0; m < s_size[sd]; m++) if (pad_on(player_of(sd, m))) fprintf(stderr, " P%d", player_of(sd, m) + 1);
    }
    fprintf(stderr, "\n");
}

static void team_sizes(void)
{
    int sd, m;
    if (s_fight_frames == 1) {
        s_fight_size[0] = s_size[0];
        s_fight_size[1] = s_size[1];
        if (s_fight_size[0] < 3 || s_fight_size[1] < 3)
            fprintf(stderr, "[TEAMS] fight: %d v %d\n", s_fight_size[0], s_fight_size[1]);
        for (sd = 0; sd < 2; sd++)   /* a CPU team after all: as set */
            for (m = 0; m < 3; m++) if (FPTR(MVC2_FIGHTER_SLOT(sd, m))[0x541]) { int i; for (i = 0; i < 6; i++) s_perm[i] = i; }
    }
    for (sd = 0; sd < 2; sd++)
        for (m = mvc2_teams_boss(sd) ? 3 : s_fight_size[sd]; m < 3; m++) {   /* kept at 0 the whole fight: the game sets health during the intro */
            uint8_t *p = FPTR(MVC2_FIGHTER_SLOT(sd, m));
            *(int32_t *)(p + MVC2_F_HEALTH) = 0;
            *(int32_t *)(p + MVC2_F_RED) = 0;
        }
}

/* ---- a controller per fighter ------------------------------------------------------------------------------------ */

/* Players 5 and 6 (a 3v3 of six people): the Xbox has four controllers, the game four raw entries, so these two are read
 * here from the toolkit's player ports 4 and 5 (the launcher menu's PLAYER 5 and 6) and turned into entries of the
 * same kind (mvc2_teams_extra_read), which the routing below treats like the game's. The game never reads them itself:
 * a fighter of theirs gets their input through its side's entry (1 per team: on point) or its own input record
 * (simultaneous, mvc2_sim.c). Session recordings and savestate replays keep them with the four. */
#define NPL 6
static uint8_t s_xpad[NPL - 4][RAW_STRIDE];
#define PAD(i) ((i) < 4 ? RAW(i) : s_xpad[(i) - 4])

static int pad_on(int i) { return i >= 0 && i < NPL && PAD(i)[0] == 1; }

uint8_t *mvc2_teams_extra_pad(int i) { return i >= 0 && i < NPL - 4 ? s_xpad[i] : NULL; }

/* The toolkit's pad state (xinput_xbox.h's XBOX_INPUT_STATE). */
typedef struct { uint32_t packet; uint16_t buttons; uint8_t analog[8]; int16_t lx, ly, rx, ry; } HostPad;
extern uint32_t xbox_InputGetState(uint32_t port, HostPad *state);
extern volatile int xbox_input_block;

/* Players 5 and 6 from the toolkit, as the game's pad poll (sub_001F6570) makes an entry: +0 1 when connected, +1 the
 * pad's type, +8 the buttons (MVC2_IN_*: A LK, B HK, X LP, Y HP, Black KK, White PP, the triggers A1 and A2, Back, Start)
 * with the d-pad, or the left stick past half way, in the low four bits. Neutral while the launcher menu is up. */
void mvc2_teams_extra_read(void)
{
    static const uint32_t k_analog[8] = { MVC2_IN_LK, MVC2_IN_HK, MVC2_IN_LP, MVC2_IN_HP, MVC2_IN_KK, MVC2_IN_PP,
                                          MVC2_IN_A1, MVC2_IN_A2 };
    int i, b;
    for (i = 0; i < NPL - 4; i++) {
        HostPad st;
        uint8_t *e = s_xpad[i];
        uint32_t in = 0;
        memset(e, 0, RAW_STRIDE);
        memset(&st, 0, sizeof st);
        if (xbox_InputGetState((uint32_t)(4 + i), &st) != 0) continue;
        e[0] = 1; e[1] = 0x63; e[2] = 1;
        if (!xbox_input_block) {
            in = st.buttons & 0xF;
            if (st.lx > 16384) in |= MVC2_IN_RIGHT;
            if (st.lx < -16384) in |= MVC2_IN_LEFT;
            if (st.ly > 16384) in |= MVC2_IN_UP;      /* the toolkit's Y points up */
            if (st.ly < -16384) in |= MVC2_IN_DOWN;
            if ((in & (MVC2_IN_UP | MVC2_IN_DOWN)) == (MVC2_IN_UP | MVC2_IN_DOWN)) in &= ~(MVC2_IN_UP | MVC2_IN_DOWN);
            if ((in & (MVC2_IN_LEFT | MVC2_IN_RIGHT)) == (MVC2_IN_LEFT | MVC2_IN_RIGHT)) in &= ~(MVC2_IN_LEFT | MVC2_IN_RIGHT);
            for (b = 0; b < 8; b++) if (st.analog[b] > 30) in |= k_analog[b];
            if (st.buttons & 0x10) in |= MVC2_IN_START;
            if (st.buttons & 0x20) in |= MVC2_IN_TAUNT;
        }
        *(uint32_t *)(e + 8) = in;
    }
}

/* An input record (0x18 bytes from 0x600940, mvc2_sim.c) for player 5 or 6, as the game's sub_0001A0E0 makes one from
 * an entry: +0 the buttons in its own order, +2 the last frame's, +4 those just pressed, +6 those just let go, +0x14 the
 * controller's number. Built once a frame (mvc2_teams_pad_hook), so the presses are this frame's. */
static uint8_t s_xrec[NPL - 4][0x18];
static uint16_t rec_word(uint32_t c)
{
    uint16_t w = 0;
    if (c & 1) w |= 0x2000;
    if (c & 2) w |= 0x1000;
    if (c & 4) w |= 0x800;
    if (c & 8) w |= 0x400;
    if (c & 0x8000) w |= 0x8000;
    if (c & 0x4000) w |= 2;
    if (c & 0x100) w |= 0x200;
    if (c & 0x200) w |= 0x100;
    if (c & 0x80) w |= 0x80;
    if (c & 0x10) w |= 0x40;
    if (c & 0x20) w |= 0x20;
    if (c & 0x400) w |= 0x10;
    if (c & 0x40) w |= 8;
    if (c & 0x800) w |= 4;
    return w;
}
static void extra_records(void)
{
    int i;
    for (i = 0; i < NPL - 4; i++) {
        uint8_t *r = s_xrec[i];
        uint16_t prev = *(uint16_t *)r, now = s_xpad[i][0] == 1 ? rec_word(*(uint32_t *)(s_xpad[i] + 8)) : 0;
        memset(r, 0, sizeof s_xrec[i]);
        *(uint16_t *)(r + 0) = now;
        *(uint16_t *)(r + 2) = prev;
        *(uint16_t *)(r + 4) = (uint16_t)(now & ~prev);
        *(uint16_t *)(r + 6) = (uint16_t)(~now & prev);
        *(uint32_t *)(r + 0x14) = (uint32_t)(4 + i);
    }
}
/* Player 5 or 6's record (pad 4 or 5), or NULL. */
const uint8_t *mvc2_teams_extra_record(int pad) { return pad >= 4 && pad < NPL ? s_xrec[pad - 4] : NULL; }

/* Which player (controller 0-3) plays each fighter: -1 auto, else that player (the launcher menu's FIGHTER PLAYERS).
 * Auto hands the six players out in order over the fighters that play, team 1's first: 3v3 is players 1-3 against
 * 4-6, 3v1 1-3 against 4, 2v2 1 and 2 against 3 and 4. A fighter sitting out (the team size) goes to its team's first
 * fighter's player. */
static int s_fighter_pad[2][3] = { { -1, -1, -1 }, { -1, -1, -1 } };

void mvc2_teams_set_fighter_player(int sd, int m, int player) { if (sd >= 0 && sd < 2 && m >= 0 && m < 3) s_fighter_pad[sd][m] = player < -1 || player >= NPL ? -1 : player; }
int  mvc2_teams_fighter_player(int sd, int m) { return sd >= 0 && sd < 2 && m >= 0 && m < 3 ? s_fighter_pad[sd][m] : -1; }

/* The player auto gives fighter m of team sd, for these team sizes: players in order over the fighters that play,
 * team 1's first (3v1: players 1-3 against player 4, or the CPU in Arcade; 2v2: 1 and 2 against 3 and 4). A fighter
 * left over once the four are given out, or sitting out, goes to its team's first fighter's player. */
int mvc2_teams_auto_player(int sd, int m)
{
    int map[2][3], next = 0, t, f, size[2];
    if (s_fight_frames) { size[0] = s_fight_size[0]; size[1] = s_fight_size[1]; }
    else { size[0] = s_size[0]; size[1] = s_size[1]; }
    for (t = 0; t < 2; t++)
        for (f = 0; f < 3; f++)
            map[t][f] = f < size[t] && next < NPL ? next++ : -1;
    for (t = 0; t < 2; t++) {
        if (map[t][0] < 0) map[t][0] = NPL - 1;   /* (team 1 always has player 1: only team 2 can run out) */
        for (f = 1; f < 3; f++) if (map[t][f] < 0) map[t][f] = map[t][0];
    }
    return map[sd][m];
}

/* Random player teams (the launcher menu, on by default): at each fight's start the players who play it (connected,
 * on fighters that fight) are shuffled over the places FIGHTER PLAYERS gives them, so the teams come out mixed: 2v2
 * with four players 1 and 3 against 2 and 4, with three 1 and 3 against 2. Only 1 per fighter, offline, with no
 * CPU team. The shuffle is drawn from the fighters at the start (the same again in a replay). */
void mvc2_teams_set_random_players(int on) { s_rand_teams = on != 0; }
int  mvc2_teams_random_players(void) { return s_rand_teams; }

static int base_player(int sd, int m)
{
    return s_fighter_pad[sd][m] >= 0 ? s_fighter_pad[sd][m] : mvc2_teams_auto_player(sd, m);
}
static int player_of(int sd, int m)
{
    int p = base_player(sd, m);
    return p >= 0 && p < NPL ? s_perm[p] : p;
}

/* The controller (0-3) that plays team sd's member m: its player's, or, not connected, the first of the team's
 * players that is. */
static int pad_of(int sd, int m)
{
    int want = player_of(sd, m), i;
    if (pad_on(want)) return want;
    for (i = 0; i < 3; i++) if (pad_on(player_of(sd, i))) return player_of(sd, i);
    return want;
}

/* The main game task at 0x6555A0 dispatches game mode 2 (sub_001DED60), then the
 * character-selection handler either directly (phase 3, sub_001DBBF0) or through
 * phase 1's subphase 1 (sub_001DBA30). Step 3 (sub_00171600 -> sub_00171520) is the grid.
 * This distinguishes it from the title, handicap card, stage selection and other menus. */
static int character_select_on(void)
{
    uint32_t task = *(const uint32_t *)GP(0x6555A0u);
    if (task != 0x6555E0u) return 0;
    const uint8_t *state = GP(task);
    return state[0] == 2 && state[3] == 3 &&
           (state[1] == 3 || (state[1] == 1 && state[2] == 1));
}

int mvc2_teams_select_on(void) { return character_select_on(); }

/* The same pick owns its assist menu. Only advance once both bits are set.
 * When all three picks are done the last picker retains control until leaving the grid. */
static int select_member(int sd)
{
    uint8_t picks = *GP(MVC2_SELECT_PICKS + (uint32_t)sd);
    for (int m = 0; m < 3; ++m) {
        unsigned mask = 0x11u << m;
        if ((picks & mask) != mask) return m;
    }
    return 2;
}

static int s_select_pad[2] = { -1, -1 };
static int s_select_wait_release[2];

static void select_input(int sd, uint8_t *entry)
{
    int pad = pad_of(sd, select_member(sd));
    if (pad != s_select_pad[sd]) {
        if (s_debug) fprintf(stderr, "[TEAMS] select: team %d member %d picked by controller %d%s\n", sd + 1, select_member(sd) + 1, pad + 1, pad_on(pad) ? "" : " (not connected)");
        s_select_pad[sd] = pad;
        s_select_wait_release[sd] = 1;
    }
    if (!pad_on(pad)) return;
    memcpy(entry, PAD(pad), RAW_STRIDE);
    /* Ignore a button already held by the next picker until they release it. */
    if (s_select_wait_release[sd]) {
        if (*(const uint32_t *)(entry + 8) == 0) s_select_wait_release[sd] = 0;
        else memset(entry + 8, 0, RAW_STRIDE - 8);
    }
}

#define ATTACKS (MVC2_IN_LP | MVC2_IN_HP | MVC2_IN_LK | MVC2_IN_HK | MVC2_IN_PP | MVC2_IN_KK)

/* The buttons a partner's player calls their assist and tags in with (the launcher menu's): by default L1 and R1.
 * A modern pad's L1 and R1 are the Xbox pad's Black and White (the toolkit's mapping, xinput_device.c). */
static const struct { const char *name; uint32_t bit; } k_buttons[] = {
    { "L1/BLACK", MVC2_IN_KK }, { "R1/WHITE", MVC2_IN_PP }, { "LT", MVC2_IN_A1 }, { "RT", MVC2_IN_A2 },
    { "A", MVC2_IN_LK }, { "B", MVC2_IN_HK }, { "X", MVC2_IN_LP }, { "Y", MVC2_IN_HP }, { "BACK", MVC2_IN_TAUNT },
};
#define NBUTTONS ((int)(sizeof k_buttons / sizeof k_buttons[0]))
static int s_btn_assist = 0, s_btn_tag = 1;

int mvc2_teams_button_count(void) { return NBUTTONS; }
const char *mvc2_teams_button_name(int i) { return i >= 0 && i < NBUTTONS ? k_buttons[i].name : "?"; }
/* which: 0 the partner's assist button, 1 the tag button; i an index into the list above. The two are never the
 * same: setting one to the other's takes the other's place. */
int  mvc2_teams_partner_button(int which) { return which ? s_btn_tag : s_btn_assist; }
void mvc2_teams_set_partner_button(int which, int i)
{
    if (i < 0 || i >= NBUTTONS) return;
    if (which) { if (i == s_btn_assist) s_btn_assist = s_btn_tag; s_btn_tag = i; }
    else { if (i == s_btn_tag) s_btn_tag = s_btn_assist; s_btn_assist = i; }
}
#define TAG_FRAMES 5
/* A partner's assist: a press this long, the point player's stick held neutral meanwhile. The game reads the assist
 * button together with the point's stick: a quarter circle forward + assist is a snapback, toward + assist while
 * guarding a Variable Counter, each worth a meter level, so a partner calling their assist while the point player
 * moved spent the team's meter on one (seen with meter only, December 2026). MVC2_PARTNER_ASSIST_NEUTRAL=0: not. */
#define ASSIST_FRAMES 3
#define ASSIST_BUFFER_FRAMES 60
#define ASSIST_RETRY_FRAMES 8
#define ASSIST_BUTTONS (MVC2_IN_A1 | MVC2_IN_A2)
#define STICK_BITS 0xFFFF000Fu   /* the d-pad bits and the stick's copy above them */

typedef struct {
    int member, remaining, pulse, retry, sent;
} AssistRequest;

typedef struct {
    int point, pad, claimed;
} DhcControl;

static int rotation_member(int sd, uint32_t address)
{
    for (int m = 0; m < 3; ++m)
        if (address == MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)MVC2_FIGHTER_SLOT(sd, m)) return m;
    return -1;
}

/* sub_0005C320 is the game's DHC handler. It checks the point fighter's hyper state and passes its
 * command input to rotation slot 1. A short team can leave its disabled third fighter in that slot
 * after tagging. Move that inactive fighter behind the surviving partner, matching the game's KO order. */
static int dhc_target(int sd, int point)
{
    uint32_t *order = (uint32_t *)GP(TEAM_ORDER + 12u * (uint32_t)sd);
    int next = rotation_member(sd, order[1]);
    int last = rotation_member(sd, order[2]);
    if (rotation_member(sd, order[0]) != point || next < 0 || last < 0 || next == last || next == point || last == point)
        return -1;
    uint8_t *n = FPTR(MVC2_FIGHTER_SLOT(sd, next));
    uint8_t *l = FPTR(MVC2_FIGHTER_SLOT(sd, last));
    if (n[MVC2_F_ORDER] != 1 || l[MVC2_F_ORDER] != 2) return -1;
    if (*(const int32_t *)(n + MVC2_F_HEALTH) > 0) return next;
    if (next < s_fight_size[sd] || n[MVC2_F_POINT] || *(const int32_t *)(l + MVC2_F_HEALTH) <= 0) return -1;
    uint32_t dead = order[1];
    order[1] = order[2];
    order[2] = dead;
    n[MVC2_F_ORDER] = 2;
    l[MVC2_F_ORDER] = 1;
    return last;
}

/* The native game still checks the DHC timing, command and meter. Once its intended next player
 * starts a motion, keep their direction and attack inputs together until the hyper ends or the
 * fighters rotate. In particular L1/R1 are punch/kick shortcuts here, not ordinary assist/tag. */
static int route_dhc(int sd, int point, int src, DhcControl *control, const uint32_t previous[NPL],
                     const uint32_t current[NPL], uint8_t *entry, uint32_t *in)
{
    const uint32_t command_bits = STICK_BITS | ATTACKS;
    int pad = -1;
    if (FPTR(MVC2_FIGHTER_SLOT(sd, point))[MVC2_F_STATE] == MVC2_ST_HYPER) {
        int target = dhc_target(sd, point);
        if (target >= 0) {
            int candidate = pad_of(sd, target);
            if (candidate != src && pad_on(candidate)) pad = candidate;
        }
    }
    if (control->point != point || control->pad != pad) {
        *control = (DhcControl){ .point = point, .pad = pad };
    }
    if (pad < 0) return 0;
    uint32_t pin = current[pad];
    if (!control->claimed && ((pin & STICK_BITS) || (pin & ATTACKS & ~previous[pad]))) {
        control->claimed = 1;
        if (s_debug) fprintf(stderr, "[TEAMS] team %d: controller %d enters DHC command\n", sd + 1, pad + 1);
    }
    if (control->claimed) {
        /* Keep Start working from the point controller; gameplay input comes from the DHC player. */
        memcpy(entry, PAD(pad), RAW_STRIDE);
        *in = (*in & MVC2_IN_START) | (pin & (command_bits | MVC2_IN_START));
    }
    return 1;
}

/* per_fighter()'s values from frame to frame, in one place so a debug savestate keeps them (mvc2_teams_state). */
static struct {
    int tag_left[2];                        /* frames of a partner's tag still to send */
    AssistRequest assist[2];
    uint32_t suppress_assist[2];            /* held point inputs awaiting their physical release */
    int last_point[2], last_src[2];
    int neutral;
    uint32_t tag_bits[2];
    int prev_trig[NPL], prev_atk[NPL];
    uint32_t previous[NPL];
    DhcControl dhc[2];
} s_pf = { .last_point = { -1, -1 }, .last_src = { -1, -1 }, .neutral = -1,
           .dhc = { { -1, -1, 0 }, { -1, -1, 0 } } };

static void per_fighter(void)
{
#define tag_left s_pf.tag_left
#define assist s_pf.assist
#define suppress_assist s_pf.suppress_assist
#define last_point s_pf.last_point
#define last_src s_pf.last_src
#define neutral s_pf.neutral
#define tag_bits s_pf.tag_bits
#define prev_trig s_pf.prev_trig
#define prev_atk s_pf.prev_atk
#define previous s_pf.previous
#define dhc s_pf.dhc
    int trig[NPL], atk[NPL];
    uint32_t current[NPL];
    uint8_t e[2][RAW_STRIDE];
    int sd, m, i;
    int selecting = !s_fight_frames && character_select_on();
    if (s_fight_frames <= 1) {
        memset(assist, 0, sizeof assist);
        memset(tag_left, 0, sizeof tag_left);
        last_point[0] = last_point[1] = last_src[0] = last_src[1] = -1;
        dhc[0] = dhc[1] = (DhcControl){ .point = -1, .pad = -1 };
    }
    /* Read every controller's edges, including the point player's. A held button must not become
     * a new assist when its player tags out, and a release while on point must re-arm it. */
    for (i = 0; i < NPL; ++i) {
        uint32_t pin = pad_on(i) ? *(uint32_t *)(PAD(i) + 8) : 0;
        current[i] = pin;
        trig[i] = (pin & k_buttons[s_btn_assist].bit) != 0;
        atk[i] = (pin & k_buttons[s_btn_tag].bit) != 0;
    }
    for (sd = 0; sd < 2; sd++) {
        memset(e[sd], 0, RAW_STRIDE);
        if (!selecting) s_select_pad[sd] = -1;
        if (s_fight_frames && pad_on(pad_of(sd, 0))) {
            int point = 0, src;
            uint32_t in;
            AssistRequest *request = &assist[sd];
            for (m = 0; m < 3; m++) if (FPTR(MVC2_FIGHTER_SLOT(sd, m))[MVC2_F_ORDER] == 0) point = m;
            src = pad_of(sd, point);
            memcpy(e[sd], PAD(src), RAW_STRIDE);
            in = *(uint32_t *)(PAD(src) + 8);
            if (point != last_point[sd] || src != last_src[sd]) {
                /* An already-held trigger on the incoming controller must not become a new assist
                 * or a simultaneous two-trigger Variable Combination merely because it tagged in. */
                suppress_assist[sd] = in & ASSIST_BUTTONS;
                if (s_debug) fprintf(stderr, "[TEAMS] team %d: member %d on point, controller %d plays it\n", sd + 1, point + 1, src + 1);
                last_point[sd] = point;
                last_src[sd] = src;
            }
            suppress_assist[sd] &= in;
            in &= ~suppress_assist[sd];
            if (route_dhc(sd, point, src, &dhc[sd], previous, current, e[sd], &in)) {
                /* Normal partner shortcuts must never turn a DHC command into a tag or assist, nor
                 * should a pending assist overwrite its direction. The native hyper may chain next. */
                request->remaining = 0;
                tag_left[sd] = 0;
                *(uint32_t *)(e[sd] + 8) = in;
                continue;
            }
            for (m = 0; m < 3; m++) {               /* a partner's player: either trigger calls their own assist */
                int pad = pad_of(sd, m), ord = FPTR(MVC2_FIGHTER_SLOT(sd, m))[MVC2_F_ORDER];
                uint32_t pin;
                if (m == point || pad == src || !pad_on(pad)) continue;
                pin = *(uint32_t *)(PAD(pad) + 8);
                if (ord >= 1 && ord <= 2 && *(const int32_t *)(FPTR(MVC2_FIGHTER_SLOT(sd, m)) + MVC2_F_HEALTH) > 0) {
                    /* The assist button calls their fighter; LP+LK tags in the partner in place 1,
                     * HP+HK the one in place 2. The initial assist frame releases both commands so
                     * even a trigger held on the point controller cannot swallow our press. */
                    if (trig[pad] && !prev_trig[pad] && !request->remaining) {
                        *request = (AssistRequest){ .member = m, .remaining = ASSIST_BUFFER_FRAMES };
                        if (s_debug) fprintf(stderr, "[TEAMS] team %d: controller %d calls member %d's assist\n", sd + 1, pad + 1, m + 1);
                    }
                    if (atk[pad] && !prev_atk[pad] && !tag_left[sd]) {
                        tag_left[sd] = TAG_FRAMES;
                        tag_bits[sd] = ord == 2 ? (MVC2_IN_HP | MVC2_IN_HK) : (MVC2_IN_LP | MVC2_IN_LK);
                        if (s_debug) fprintf(stderr, "[TEAMS] team %d: controller %d tags member %d in\n", sd + 1, pad + 1, m + 1);
                    }
                }
                in |= pin & MVC2_IN_START;
            }
            if (request->remaining) {
                uint8_t *member = FPTR(MVC2_FIGHTER_SLOT(sd, request->member));
                int ord = member[MVC2_F_ORDER];
                /* A tag may still be animating or the game may reject the first press.
                 * Keep one request until the chosen fighter actually appears, with a bounded retry window. */
                if (request->member == point || ord < 1 || ord > 2 ||
                    *(const int32_t *)(member + MVC2_F_HEALTH) <= 0 ||
                    (request->sent && member[MVC2_F_POINT])) {
                    request->remaining = 0;
                } else {
                    request->remaining--;
                    if (request->retry) request->retry--;
                    if (!member[MVC2_F_POINT] && !tag_left[sd] && !request->pulse && !request->retry) {
                        request->pulse = ASSIST_FRAMES + 1;
                        request->retry = ASSIST_RETRY_FRAMES;
                        request->sent = 1;
                        /* If we release a held physical assist to send this request, do not restore it
                         * as a fresh press (especially both triggers together) at the end of the pulse. */
                        suppress_assist[sd] |= *(uint32_t *)(PAD(src) + 8) & ASSIST_BUTTONS;
                    }
                    if (request->pulse) {
                        if (neutral < 0) neutral = !getenv("MVC2_PARTNER_ASSIST_NEUTRAL") || atoi(getenv("MVC2_PARTNER_ASSIST_NEUTRAL"));
                        if (neutral) in &= ~STICK_BITS;
                        in &= ~ASSIST_BUTTONS;
                        if (request->pulse <= ASSIST_FRAMES) in |= ord == 2 ? MVC2_IN_A2 : MVC2_IN_A1;
                        request->pulse--;
                    }
                }
            }
            if (tag_left[sd] > 0) {                 /* the tag replaces the point player's attack buttons meanwhile */
                in = (in & ~ATTACKS) | tag_bits[sd];
                tag_left[sd]--;
            }
            *(uint32_t *)(e[sd] + 8) = in;
        } else if (selecting) {
            select_input(sd, e[sd]);
        } else {                                    /* other menus: any of the team's players */
            uint32_t in = 0, seen = 0;
            int first = -1;
            for (m = 0; m < 3; m++) {
                int pad = player_of(sd, m);
                if (!pad_on(pad) || (seen & (1u << pad))) continue;
                seen |= 1u << pad;
                if (first < 0) first = pad;
                in |= *(uint32_t *)(PAD(pad) + 8);
            }
            if (first >= 0) { memcpy(e[sd], PAD(first), RAW_STRIDE); *(uint32_t *)(e[sd] + 8) = in; }
        }
    }
    memcpy(prev_trig, trig, sizeof trig);
    memcpy(prev_atk, atk, sizeof atk);
    memcpy(previous, current, sizeof current);
    for (i = 0; i < 4; i++) memset(RAW(i), 0, RAW_STRIDE);
    memcpy(RAW(0), e[0], RAW_STRIDE);
    memcpy(RAW(1), e[1], RAW_STRIDE);
#undef tag_left
#undef assist
#undef suppress_assist
#undef last_point
#undef last_src
#undef neutral
#undef tag_bits
#undef prev_trig
#undef prev_atk
#undef previous
#undef dhc
}

/* A simultaneous fight leaves the controllers' entries as they are (mvc2_sim.c gives each fighter its own), but the
 * game takes entries 0 and 1 for the two sides: Start pressed on entry 1 by a player of team 1 is a challenger for
 * side 2 ("here comes a new challenger"). Start goes to the entry of the team its player plays on instead: a pause
 * there, nothing for the other side, and never for a side the CPU plays. */
static void sim_start(void)
{
    uint32_t start[2] = { 0, 0 };
    int i, sd, m;
    for (i = 0; i < NPL; i++) {
        uint32_t *in = (uint32_t *)(PAD(i) + 8);
        int team = -1;
        if (!pad_on(i) || !(*in & MVC2_IN_START)) continue;
        for (sd = 0; sd < 2 && team < 0; sd++)
            for (m = 0; m < 3; m++) if (player_of(sd, m) == i) { team = sd; break; }
        if (team < 0 || team == i) continue;     /* no fighter, or already on its team's entry */
        *in &= ~MVC2_IN_START;
        start[team] |= MVC2_IN_START;
    }
    for (sd = 0; sd < 2; sd++) {
        int cpu = 0;
        for (m = 0; m < 3; m++) if (FPTR(MVC2_FIGHTER_SLOT(sd, m))[0x541]) cpu = 1;   /* the CPU's side: no challenge */
        if (start[sd] && pad_on(sd) && !cpu) *(uint32_t *)(RAW(sd) + 8) |= start[sd];
    }
}

/* A debug savestate's share of this file (mvc2_savestate.c): the fight's frame count and size, per_fighter()'s
 * values. Settings (sizes, controllers) are not in it: they stay as the menu has them. */
typedef struct { uint32_t fight_frames; int fight_size[2]; int perm[NPL]; } TeamsMatch;
uint32_t mvc2_teams_fight_frames(void) { return s_fight_frames; }
size_t mvc2_teams_state_bytes(void) { return sizeof(TeamsMatch) + sizeof s_pf; }
void mvc2_teams_state_copy(uint8_t *d)
{
    TeamsMatch t;
    t.fight_frames = s_fight_frames; t.fight_size[0] = s_fight_size[0]; t.fight_size[1] = s_fight_size[1];
    memcpy(t.perm, s_perm, sizeof t.perm);
    memcpy(d, &t, sizeof t);
    memcpy(d + sizeof t, &s_pf, sizeof s_pf);
}
void mvc2_teams_state_paste(const uint8_t *s)
{
    TeamsMatch t;
    memcpy(&t, s, sizeof t);
    s_fight_frames = t.fight_frames; s_fight_size[0] = t.fight_size[0]; s_fight_size[1] = t.fight_size[1];
    memcpy(s_perm, t.perm, sizeof s_perm);
    memcpy(&s_pf, s + sizeof t, sizeof s_pf);
}

/* The game's pad poll, after the raw entries are filled (mvc2_net_pad_hook), every frame. */
int mvc2_sim_on(void);   /* mvc2_sim.c */

static volatile int s_game_up;   /* the game's memory is there: its pad poll has run (the overlay reads it) */
void mvc2_teams_pad_hook(void)
{
    extern void mvc2_lab_frame(void);
    s_game_up = 1;
    env_once();
    mvc2_teams_extra_read();   /* players 5 and 6, before the lab's presses */
    mvc2_lab_frame();
    { extern void mvc2_mugen_frame(void); mvc2_mugen_frame(); }
    { extern void mvc2_unlocks_frame(void); mvc2_unlocks_frame(); }
    {   /* debug savestates and session recordings (mvc2_savestate.c), offline: the pads as the game got them, with
         * the lab's presses */
        extern int mvc2_net_offline(void);
        extern void mvc2_savestate_pad(void);
        if (mvc2_net_offline()) { extern void mvc2_lab_pads(void); mvc2_savestate_pad(); mvc2_lab_pads(); }
        else memset(s_xpad, 0, sizeof s_xpad);   /* netplay: four players */
        extra_records();
    }
    if (s_debug) {   /* what each controller sends the game, when it changes */
        static uint32_t last[NPL];
        int i;
        for (i = 0; i < NPL; i++) {
            uint32_t v = PAD(i)[0] == 1 ? *(uint32_t *)(PAD(i) + 8) : 0xFFFFFFFFu;
            if (v != last[i]) {
                if (v == 0xFFFFFFFFu) fprintf(stderr, "[TEAMS] controller %d: not connected\n", i + 1);
                else fprintf(stderr, "[TEAMS] controller %d: input %04X\n", i + 1, v);
            }
            last[i] = v;
        }
    }
    if (mvc2_net_session()) return;
    if (mvc2_match_on()) s_fight_frames++;
    else s_fight_frames = 0;
    {   /* the character select starts: the players shuffled (random player teams) */
        static int was;
        int sel = !s_fight_frames && character_select_on() && !*GP(MVC2_SELECT_PICKS) && !*GP(MVC2_SELECT_PICKS + 1);
        if (sel && !was) shuffle_players();
        was = sel;
    }
    if (s_fight_frames) team_sizes();
    if (s_debug && s_fight_frames) {   /* each change of point, and whether the one leaving was knocked out */
        static int pt[2] = { -1, -1 };
        int sd, m;
        for (sd = 0; sd < 2; sd++) {
            int now = -1;
            for (m = 0; m < 3; m++) if (FPTR(MVC2_FIGHTER_SLOT(sd, m))[MVC2_F_ORDER] == 0) now = m;
            if (s_fight_frames == 1) pt[sd] = now;
            else if (now != pt[sd] && now >= 0) {
                int hp = pt[sd] >= 0 ? *(const int32_t *)(FPTR(MVC2_FIGHTER_SLOT(sd, pt[sd])) + MVC2_F_HEALTH) : 0;
                fprintf(stderr, "[TEAMS] team %d: point %d -> %d (%s)\n", sd + 1, pt[sd] + 1, now + 1,
                        hp > 0 ? "left with health: tag or snapback" : "knocked out");
                pt[sd] = now;
            }
        }
    }
    if (s_debug && s_fight_frames % 120 == 1) {
        char line[300]; int o = 0, sd, m;
        for (sd = 0; sd < 2; sd++) for (m = 0; m < 3; m++) {
            const uint8_t *p = FPTR(MVC2_FIGHTER_SLOT(sd, m));
            o += snprintf(line + o, sizeof line - o, " T%dM%d:c%u:%s%s#%u", sd + 1, m + 1, p[1], *(const int32_t *)(p + MVC2_F_HEALTH) > 0 ? "up" : "KO",
                          p[MVC2_F_POINT] ? "*" : "", p[MVC2_F_ORDER]);
        }
        fprintf(stderr, "[TEAMS] f%u%s\n", s_fight_frames, line);
    }
    { extern void mvc2_sim_frame(int); mvc2_sim_frame(s_fight_frames); }
    if (s_per_fighter && !(s_fight_frames && mvc2_sim_on())) per_fighter();   /* simultaneous: mvc2_sim.c routes */
    else {
        s_select_pad[0] = s_select_pad[1] = -1;
        if (s_per_fighter && s_fight_frames) sim_start();
    }
}

/* The players' tags at a fight's start (the launcher's overlay draws them, mvc2_menu_sdl.c): over each fighter a person
 * plays (simultaneous: every one on screen; else the points), its player's number, from the intro to a while after
 * FIGHT!, fading. Screen positions in the game's 640 x 480: x 320 + (fighter x - camera x), y from the ground's row. */
/* The character select's tags (drawn as the fight's): per side the player picking now (0: none), until the side's
 * picks are all made. */
void mvc2_teams_select_tags(int out[2])
{
    int sd;
    out[0] = out[1] = 0;
    if (!s_game_up || s_fight_frames || !character_select_on() || !s_per_fighter || mvc2_net_session()) return;
    for (sd = 0; sd < 2; sd++) {
        int pad = pad_of(sd, select_member(sd));
        if ((*GP(MVC2_SELECT_PICKS + (uint32_t)sd) & 0x77) == 0x77 || !pad_on(pad)) continue;
        out[sd] = pad + 1;
    }
}

#define TAG_CAM      0x005C9E4Cu
#define TAG_PHASE    0x005F8EC0u
#define TAG_SHOW     150            /* frames after FIGHT! (phase 4) */
#define TAG_FADE     40
int mvc2_teams_player_tags(float *x, float *y, int *player, int *alpha, int max)
{
    static uint32_t fight_at, seen_frames;
    int n = 0, sd, m, a;
    float camx, camy;
    uint8_t phase;
    if (!s_fight_frames || mvc2_net_session()) { fight_at = 0; return 0; }
    if (s_fight_frames < seen_frames) fight_at = 0;   /* a new fight */
    seen_frames = s_fight_frames;
    phase = *GP(TAG_PHASE);
    if (phase < 2) return 0;
    if (phase >= 4 && !fight_at) fight_at = s_fight_frames;
    if (fight_at && s_fight_frames - fight_at >= TAG_SHOW) return 0;
    a = fight_at && s_fight_frames - fight_at > TAG_SHOW - TAG_FADE ? (int)(TAG_SHOW - (s_fight_frames - fight_at)) * 255 / TAG_FADE : 255;
    memcpy(&camx, GP(TAG_CAM), 4); memcpy(&camy, GP(TAG_CAM + 4), 4);
    for (sd = 0; sd < 2; sd++)
        for (m = 0; m < 3 && n < max; m++) {
            const uint8_t *f = FPTR(MVC2_FIGHTER_SLOT(sd, m));
            float fx, fy;
            int pad;
            if (!f[0] || f[0x541] || *(const int32_t *)(f + MVC2_F_HEALTH) <= 0) continue;
            if (!mvc2_sim_on() && f[MVC2_F_ORDER] != 0) continue;
            pad = s_per_fighter ? pad_of(sd, m) : sd;
            if (!pad_on(pad)) continue;
            memcpy(&fx, f + 0x34, 4); memcpy(&fy, f + 0x38, 4);
            x[n] = 320.0f + (fx - camx);
            y[n] = 444.0f + fy + (camy - 95.0f) - 215.0f;
            player[n] = pad + 1; alpha[n] = a;
            n++;
        }
    return n;
}

/* Simultaneous fighters (mvc2_sim.c): the controller that plays team sd's member m, -1 for none, or -2 for its
 * side's own. Played 1 per fighter, its player's controller when connected; 1 per team, the point has the side's and
 * the partners none. */
int mvc2_teams_sim_pad(int sd, int m)
{
    if (!s_per_fighter) return FPTR(MVC2_FIGHTER_SLOT(sd, m))[MVC2_F_ORDER] == 0 ? -2 : -1;
    return pad_on(player_of(sd, m)) ? player_of(sd, m) : -1;
}
