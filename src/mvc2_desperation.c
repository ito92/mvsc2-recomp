/* Desperation mode (launcher menu, on by default): a team with fewer fighters standing than the other hits harder.
 *
 * Each fighter missing against the other team is worth 50% more damage, shared by the fighters the team has left:
 * 3 against 1, the one deals 200% (+100%); 3 against 3 with one of them knocked out, the other two 125% each (+50%
 * between them), and the last one, against three, 200%. A team as large as the other or larger: 100%.
 *
 * Standing: a member the team sizes count (team 1-2 fighters), on its side's slots (side + 2 * member), with health.
 * The game's damage (sub_0005FB50: the hit's damage taken from the victim's health) is scaled by the attacking side's
 * multiplier there (scripts/patch_gen.ps1 'desperation'); a MUGEN character's damage taken in mvc2_mugen.c.
 * Never in netplay: both PCs must run the same game, whatever each one's menu says. MVC2_DESPERATION=0|1 overrides. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mvc2_fighters.h"

extern ptrdiff_t g_xbox_mem_offset;
#define GP(a) ((uint8_t *)g_xbox_mem_offset + (uint32_t)(a))

int  mvc2_net_session(void);                     /* mvc2_netplay.c */
void mvc2_teams_get_size(int *t1, int *t2);       /* mvc2_teams.c */

static int s_on = 1, s_env = -2;
static int env_on(void)
{
    if (s_env == -2) { const char *e = getenv("MVC2_DESPERATION"); s_env = e && *e ? atoi(e) > 0 : -1; }
    return s_env;
}
void mvc2_desperation_set(int on) { s_on = on != 0; }
int  mvc2_desperation_setting(void) { return s_on; }
int  mvc2_desperation_on(void) { return !mvc2_net_session() && (env_on() >= 0 ? env_on() : s_on); }

static int standing(int side)
{
    int t[2], m, n = 0;
    mvc2_teams_get_size(&t[0], &t[1]);
    for (m = 0; m < t[side] && m < 3; m++) {
        int32_t hp;
        memcpy(&hp, GP(MVC2_FIGHTER_BASE + MVC2_FIGHTER_STRIDE * (uint32_t)(side + 2 * m) + MVC2_F_HEALTH), 4);
        if (hp > 0) n++;
    }
    return n;
}

/* The damage multiplier of the side's hits, x 1000 */
int mvc2_desperation_permille(int side)
{
    int own, other;
    if (!mvc2_desperation_on() || !mvc2_match_on()) return 1000;
    side &= 1;
    own = standing(side); other = standing(side ^ 1);
    if (own <= 0 || other <= own) return 1000;
    return 1000 + 500 * (other - own) / own;
}

/* sub_0005FB50: the damage the victim takes from a hit (the attacker is the other side) */
uint32_t mvc2_desperation_damage(uint32_t victim, uint32_t dmg)
{
    int k, d = (int)(dmg & 0xFFFF);
    static int lg = -1;
    if (victim < MVC2_FIGHTER_BASE || victim >= MVC2_FIGHTER_BASE + 6 * MVC2_FIGHTER_STRIDE || d <= 0) return dmg;
    k = mvc2_desperation_permille(GP(victim)[2] ^ 1);
    if (k == 1000) return dmg;
    if (lg < 0) lg = getenv("MVC2_DESPERATION_LOG") != NULL;
    if (lg) fprintf(stderr, "[DESPERATION] side %d hits for %d x%.2f\n", (GP(victim)[2] ^ 1) & 1, d, k / 1000.0);
    d = (d * k + 500) / 1000;
    if (d > 0x7FFF) d = 0x7FFF;
    return (dmg & 0xFFFF0000u) | (uint32_t)d;
}
