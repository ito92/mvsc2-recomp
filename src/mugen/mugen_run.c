/*
 * mugen_run.c -- MUGEN characters at play: input and commands, triggers, state controllers, animation, physics, hits,
 * helpers and explods, and what to draw.
 *
 * A tick, for each character in turn (roots and helpers, in the order they were made): its input into the command
 * buffers; unless it is in a hit pause, states -3, -2 (the character's files) and -1 (the .cmd's: commands into moves)
 * then its current state, a state change running the new state at once; the engine's own moves for a character in
 * control (walk, crouch, jump, guard, turn: MUGEN does these itself, not common1); then physics and the animation.
 * After everyone: the hits (HitDef boxes on the others' body boxes), body pushing, the stage's edges.
 * MvC2 or another host takes part through MugenHost and MugenOther (mugen.h).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mugen_int.h"

typedef struct { double v; int f; } MV;
static MV iv(double v) { MV r = { (double)(int32_t)v, 0 }; return r; }
static MV fv(double v) { MV r = { v, 1 }; return r; }
static int32_t toi(MV v) { return v.f ? (int32_t)v.v : (int32_t)v.v; }

static MV eval(MugenChar *c, const MNode *n);
static double evd(MugenChar *c, const MNode *n, double def) { return n ? eval(c, n).v : def; }
static int evi(MugenChar *c, const MNode *n, int def) { return n ? toi(eval(c, n)) : def; }

#define SP_INVISIBLE       1u
#define SP_NOWALK          2u
#define SP_NOAUTOTURN      4u
#define SP_NOSTANDGUARD    8u
#define SP_NOCROUCHGUARD  16u
#define SP_NOAIRGUARD     32u
#define SP_UNGUARDABLE    64u
#define SP_NOSHADOW      128u
#define SP_INTRO         256u
#define SP_ROUNDNOTOVER  512u
#define SP_NOJUGGLECHECK 1024u

/* ---- the world ---------------------------------------------------------------------------------------------------- */

MugenWorld *mugen_world_new(const MugenHost *host)
{
    MugenWorld *w = (MugenWorld *)calloc(1, sizeof *w);
    if (host) w->host = *host;
    if (w->host.stage_right <= w->host.stage_left) { w->host.stage_left = -480; w->host.stage_right = 480; }
    if (w->host.screen_right <= w->host.screen_left) { w->host.screen_left = -160; w->host.screen_right = 160; }
    w->rnd = 12345;
    w->roundstate = 2;
    w->next_id = 56;
    return w;
}

void mugen_world_set_screen(MugenWorld *w, double left, double right) { w->host.screen_left = left; w->host.screen_right = right; }

static void char_free(MugenChar *c) { free(c->cmd_left); free(c->persist); free(c); }

void mugen_world_free(MugenWorld *w)
{
    int i;
    if (!w) return;
    for (i = 0; i < w->nc; i++) char_free(w->c[i]);
    free(w);
}

static int rnd(MugenWorld *w, int n)                 /* 0 .. n-1 */
{
    w->rnd = w->rnd * 1103515245u + 12345u;
    return n > 0 ? (int)((w->rnd >> 8) % (uint32_t)n) : 0;
}

int mugen_world_count(const MugenWorld *w) { return w->nc; }
MugenChar *mugen_world_char(MugenWorld *w, int i) { return i >= 0 && i < w->nc ? w->c[i] : NULL; }
int mugen_char_life(const MugenChar *c) { return c->life; }
int mugen_char_power(const MugenChar *c) { return c->power; }
int mugen_char_movecontact(const MugenChar *c) { return c->movecontact; }
int mugen_char_is_helper(const MugenChar *c) { return c->is_helper; }
int mugen_char_live_attacks(const MugenChar *c)   /* its helpers that attack (a fireball in flight) */
{
    int i, n = 0;
    for (i = 0; i < c->w->nc; i++) {
        const MugenChar *h = c->w->c[i];
        if (h && h != c && h->is_helper && h->root == c && !h->destroyed && h->movetype == 'A') n++;
    }
    return n;
}
int mugen_char_side(const MugenChar *c) { return c->side; }
void mugen_char_set_life(MugenChar *c, int life) { c->life = life; }
void mugen_char_set_power(MugenChar *c, int power) { c->power = power < 0 ? 0 : power > c->powermax ? c->powermax : power; }
void mugen_char_set_pos(MugenChar *c, double x, double y) { c->x = x; c->y = y; }
static void change_state(MugenChar *c, int no, int ctrl, int anim, const MugenDef *owner);
void mugen_char_set_state(MugenChar *c, int no) { c->vx = c->vy = 0; change_state(c, no, 0, -1, c->d); }
void mugen_world_set_roundstate(MugenWorld *w, int r) { w->roundstate = r; }
void mugen_world_freeze(MugenWorld *w, int time) { w->pause_time = time; w->pause_super = 1; w->pause_who = NULL; w->pause_darken = 0; }
void mugen_char_drop(MugenChar *c)
{
    c->vx = c->vy = 0;
    if (c->y < -1) change_state(c, 50, 0, -1, c->d);   /* in the air: falling (the common jump state), lands on its own */
    else { c->y = 0; change_state(c, 0, 1, -1, c->d); }
}
void mugen_char_park(MugenChar *c, int on) { c->parked = on != 0; if (on) { c->vx = c->vy = 0; } }
void mugen_char_input(MugenChar *c, uint32_t b) { c->in_now = b; }

void mugen_world_others(MugenWorld *w, int n, const MugenOther *o, const int *side)
{
    int i;
    if (n > MUGEN_MAXOTHER) n = MUGEN_MAXOTHER;
    w->nother = n;
    for (i = 0; i < n; i++) { w->other[i] = o[i]; w->other_side[i] = side[i]; }
}

static const MugenAnim *anim_of(const MugenDef *d, int no) { return d ? manim_find(d->anim, d->nanim, no) : NULL; }

static void set_anim(MugenChar *c, int no, int elem, const MugenDef *from)
{
    const MugenAnim *a = anim_of(from ? from : c->d, no);
    if (!a) { MLOG("[MUGEN] %s: no animation %d (state %d)\n", c->d->name, no, c->stateno); return; }
    c->adef = from ? from : c->d;
    c->anim = a;
    c->animno = no;
    c->aelem = 0; c->aelemtime = 0; c->animtime = 0;
    if (elem > 1 && elem <= a->n) {
        int k;
        for (k = 0; k < elem - 1; k++) c->animtime += a->f[k].time > 0 ? a->f[k].time : 0;
        c->aelem = elem - 1;
    }
    c->anim_changed = 1;
}

static void enter_state(MugenChar *c, int no, int ctrl, int anim);

MugenChar *mugen_char_new(MugenWorld *w, MugenDef *d, int side, double x, int facing, int pal)
{
    MugenChar *c;
    if (w->nc >= MUGEN_MAXCHAR) return NULL;
    c = (MugenChar *)calloc(1, sizeof *c);
    c->w = w; c->d = d; c->sdef = d; c->adef = d;
    c->id = w->next_id++;
    c->side = side;
    c->root = c;
    c->x = x; c->facing = facing >= 0 ? 1 : -1;
    c->life = c->lifemax = d->life;
    c->powermax = d->power_max;
    c->pal = pal >= 1 && pal <= 12 ? pal : 1;
    c->attack_mul = c->defence_mul = 1;
    c->keyctrl = 1;
    c->screenbound = 1; c->screenbound_movecamera_x = c->screenbound_movecamera_y = 1;
    c->playerpush = 1;
    c->cmd_left = (int *)calloc((size_t)d->ncmd + 1, sizeof *c->cmd_left);
    c->persist = (uint8_t *)calloc((size_t)d->nctrl_total + 1, 1);
    c->xscale_draw = c->yscale_draw = 1;
    w->c[w->nc++] = c;
    c->statetype = 'S'; c->movetype = 'I'; c->physics = 'S';
    enter_state(c, 0, 1, 0);
    set_anim(c, 0, 0, NULL);
    return c;
}

/* ---- who is who ------------------------------------------------------------------------------------------------ */

static int alive_char(const MugenChar *c) { return c && !c->destroyed && !c->root->parked; }

/* The nearest enemy: a MUGEN root of the other side, or a host fighter. *mc or *oi says which (the other -1/NULL). */
static int nearest_enemy(MugenChar *c, MugenChar **mc, int *oi, int n)
{
    MugenWorld *w = c->w;
    double best[8];
    int i, k = 0, j;
    MugenChar *bm[8]; int bo[8];
    for (i = 0; i < w->nc; i++) {
        MugenChar *o = w->c[i];
        if (!alive_char(o) || o->is_helper || o->side == c->side) continue;
        if (k < 8) { best[k] = fabs(o->x - c->x); bm[k] = o; bo[k] = -1; k++; }
    }
    for (i = 0; i < w->nother; i++) {
        if (w->other_side[i] == c->side) continue;
        if (k < 8) { best[k] = fabs(w->other[i].x - c->x) + (w->other[i].alive ? 0 : 10000) + (w->other[i].partner ? 5000 : 0); bm[k] = NULL; bo[k] = i; k++; }
    }
    /* sort by distance */
    for (i = 0; i < k; i++)
        for (j = i + 1; j < k; j++)
            if (best[j] < best[i]) {
                double t = best[i]; MugenChar *tm = bm[i]; int to = bo[i];
                best[i] = best[j]; bm[i] = bm[j]; bo[i] = bo[j];
                best[j] = t; bm[j] = tm; bo[j] = to;
            }
    if (n >= k) { *mc = NULL; *oi = -1; return 0; }
    *mc = bm[n]; *oi = bo[n];
    return 1;
}

static void view_of_char(const MugenChar *c, MugenOther *o);

/* The nearest enemy as a view (false: none). */
static int p2view(MugenChar *c, MugenOther *out, MugenChar **mc)
{
    MugenChar *m; int oi;
    if (!nearest_enemy(c, &m, &oi, 0)) { if (mc) *mc = NULL; return 0; }
    if (mc) *mc = m;
    if (m) view_of_char(m, out); else *out = c->w->other[oi];
    return 1;
}

static MugenChar *find_id(MugenWorld *w, int id)
{
    int i;
    for (i = 0; i < w->nc; i++) if (w->c[i]->id == id && alive_char(w->c[i])) return w->c[i];
    return NULL;
}

static MugenChar *helper_of(MugenChar *c, int hid)   /* a helper of c's root with that id (-1: any) */
{
    int i;
    for (i = 0; i < c->w->nc; i++) {
        MugenChar *h = c->w->c[i];
        if (alive_char(h) && h->is_helper && h->root == c->root && (hid < 0 || h->helper_id == hid)) return h;
    }
    return NULL;
}

/* ---- boxes ------------------------------------------------------------------------------------------------------ */

static const MugenFrame *frame_of(const MugenChar *c) { return c->anim && c->anim->n ? &c->anim->f[c->aelem] : NULL; }

/* A box of the current frame in stage coordinates. */
static MugenBox box_world(const MugenChar *c, const MugenBox *b)
{
    MugenBox r;
    double xs = c->d->xscale, ys = c->d->yscale;
    int fl = (frame_of(c) && (frame_of(c)->flip & 1)) ? -1 : 1;
    double x1 = b->x1 * xs * c->facing * fl, x2 = b->x2 * xs * c->facing * fl;
    r.x1 = (int)(c->x + (x1 < x2 ? x1 : x2));
    r.x2 = (int)(c->x + (x1 < x2 ? x2 : x1));
    r.y1 = (int)(c->y + b->y1 * ys);
    r.y2 = (int)(c->y + b->y2 * ys);
    return r;
}

static int overlap(const MugenBox *a, const MugenBox *b) { return a->x1 <= b->x2 && b->x1 <= a->x2 && a->y1 <= b->y2 && b->y1 <= a->y2; }

static void view_of_char(const MugenChar *c, MugenOther *o)
{
    const MugenFrame *f = frame_of(c);
    int i;
    memset(o, 0, sizeof *o);
    o->x = c->x; o->y = c->y; o->vx = c->vx * c->facing; o->vy = c->vy;
    o->facing = c->facing;
    o->statetype = c->statetype; o->movetype = c->movetype;
    o->life = c->life; o->lifemax = c->lifemax; o->stateno = c->stateno; o->alive = c->life > 0; o->ctrl = c->ctrl;
    o->body.x1 = (int)-(c->statetype == 'A' ? c->d->air_back : c->d->ground_back);
    o->body.x2 = (int)(c->statetype == 'A' ? c->d->air_front : c->d->ground_front);
    if (c->facing < 0) { int t = o->body.x1; o->body.x1 = -o->body.x2; o->body.x2 = -t; }
    o->body.y1 = (int)-c->d->height; o->body.y2 = 0;
    if (f) {
        for (i = 0; i < f->n2 && i < 8; i++) { MugenBox b = box_world(c, &f->clsn2[i]); b.x1 -= (int)c->x; b.x2 -= (int)c->x; b.y1 -= (int)c->y; b.y2 -= (int)c->y; o->hurt[o->nhurt++] = b; }
        if (c->hd.active)
            for (i = 0; i < f->n1 && i < 8; i++) { MugenBox b = box_world(c, &f->clsn1[i]); b.x1 -= (int)c->x; b.x2 -= (int)c->x; b.y1 -= (int)c->y; b.y2 -= (int)c->y; o->attack[o->nattack++] = b; }
    }
    o->name = c->d->name;
}
void mugen_char_view(const MugenChar *c, MugenOther *out) { view_of_char(c, out); }

/* ---- commands --------------------------------------------------------------------------------------------------- */

/* A tick's input, relative to the facing: bit 0 U 1 D 2 B 3 F, buttons as given. */
static uint32_t rel_input(const MugenChar *c, uint32_t in)
{
    uint32_t r = in & ~0xFu;
    int left = (in & MUGEN_IN_L) != 0, right = (in & MUGEN_IN_R) != 0;
    if (left && right) left = right = 0;
    if (in & MUGEN_IN_U) r |= 1;
    if (in & MUGEN_IN_D) r |= 2;
    if ((c->facing > 0 && left) || (c->facing < 0 && right)) r |= 4;
    if ((c->facing > 0 && right) || (c->facing < 0 && left)) r |= 8;
    if ((r & 3) == 3) r &= ~3u;
    return r;
}

static int dir_code(uint32_t r)   /* K_* of a relative input's directions, 0 neutral */
{
    int u = r & 1, d = (r >> 1) & 1, b = (r >> 2) & 1, f = (r >> 3) & 1;
    if (d && b) return K_DB; if (d && f) return K_DF; if (u && b) return K_UB; if (u && f) return K_UF;
    if (d) return K_D; if (u) return K_U; if (b) return K_B; if (f) return K_F;
    return 0;
}

static int dir_has(uint32_t r, int k)   /* "$" directions: D is any of D, DB, DF */
{
    switch (k) {
    case K_D: return (r & 2) != 0; case K_U: return (r & 1) != 0; case K_B: return (r & 4) != 0; case K_F: return (r & 8) != 0;
    case K_DB: return (r & 6) == 6; case K_DF: return (r & 10) == 10; case K_UB: return (r & 5) == 5; case K_UF: return (r & 9) == 9;
    }
    return 0;
}

static uint32_t hist_at(const MugenChar *c, int ago) { return c->hist[(c->hpos - ago + MUGEN_HIST * 4) % MUGEN_HIST]; }

/* Is element e satisfied at `ago` ticks back (the press, release or hold happening then)? */
static int el_at(const MugenChar *c, const MCmdEl *e, int ago)
{
    uint32_t now = hist_at(c, ago), prev = hist_at(c, ago + 1);
    int dnow, dprev;
    if (e->flags & MK_HOLD) {
        if (e->dir && !((e->flags & MK_ANY) ? dir_has(now, e->dir) : dir_code(now) == e->dir)) return 0;
        if (e->btn && (now & e->btn) != e->btn) return 0;
        return 1;
    }
    if (e->flags & MK_REL) {
        int held = 0, k;
        if (e->dir) {
            int was = (e->flags & MK_ANY) ? dir_has(prev, e->dir) : dir_code(prev) == e->dir;
            int is = (e->flags & MK_ANY) ? dir_has(now, e->dir) : dir_code(now) == e->dir;
            if (!was || is) return 0;
            if (e->charge) {
                for (k = ago + 1; k < MUGEN_HIST - 1 && held < e->charge; k++)
                    if ((e->flags & MK_ANY) ? dir_has(hist_at(c, k), e->dir) : dir_has(hist_at(c, k), e->dir)) held++; else break;
                if (held < e->charge) return 0;
            }
        }
        if (e->btn) {
            if (!(prev & e->btn) || (now & e->btn)) return 0;
            if (e->charge) {
                for (k = ago + 1; k < MUGEN_HIST - 1 && held < e->charge; k++) if (hist_at(c, k) & e->btn) held++; else break;
                if (held < e->charge) return 0;
            }
        }
        return 1;
    }
    if (e->dir) {
        dnow = (e->flags & MK_ANY) ? dir_has(now, e->dir) : dir_code(now) == e->dir;
        dprev = (e->flags & MK_ANY) ? dir_has(prev, e->dir) : dir_code(prev) == e->dir;
        if (!dnow) return 0;
        if (!e->btn && dprev) return 0;                     /* a direction: entered then */
    }
    if (e->btn) {
        /* buttons together: all down now, at least one pressed now, the rest pressed within the last 2 ticks */
        uint32_t pressed_now = now & ~prev & e->btn, recent = 0;
        int k;
        if ((now & e->btn) != e->btn || !pressed_now) return 0;
        for (k = 0; k <= 2; k++) recent |= hist_at(c, ago + k) & ~hist_at(c, ago + k + 1);
        if ((recent & e->btn) != e->btn) return 0;
    }
    return 1;
}

static int cmd_match(const MugenChar *c, const MCommand *m)
{
    int i, ago = 0;
    if (!m->n) return 0;
    if (!el_at(c, &m->el[m->n - 1], 0)) return 0;
    for (i = m->n - 2; i >= 0; i--) {
        int k, found = -1;
        const MCmdEl *x = &m->el[i], *y = &m->el[i + 1];
        /* a different element may happen on the same tick as the next (~D and DF: D lets go as DF comes) */
        int same = x->flags != y->flags || x->dir != y->dir || x->btn != y->btn;
        for (k = same ? ago : ago + 1; k <= m->time && k < MUGEN_HIST - 2; k++) {
            if (el_at(c, &m->el[i], k)) { found = k; break; }
            if (m->el[i + 1].flags & MK_NOGAP) {
                /* nothing else may be pressed between: a new button or direction breaks it */
                uint32_t a = hist_at(c, k), b = hist_at(c, k + 1);
                if ((a & ~b & 0xFFF0u) || dir_code(a) != dir_code(b)) return 0;
            }
        }
        if (found < 0) return 0;
        ago = found;
    }
    return ago <= m->time;
}

static void commands_tick(MugenChar *c)
{
    int i;
    uint32_t in = c->keyctrl && (!c->is_helper || c->keyctrl) ? c->root->in_now : 0;
    c->hpos = (c->hpos + 1) % MUGEN_HIST;
    c->hist[c->hpos] = rel_input(c, in);
    for (i = 0; i < c->d->ncmd; i++) {
        /* in a hit pause (and its first tick after) a command stays on: state -1 waits out the pause, as MUGEN's */
        if (c->cmd_left[i] > 0 && c->hitpause <= 0 && !c->cmd_paused) c->cmd_left[i]--;
        if (cmd_match(c, &c->d->cmd[i])) c->cmd_left[i] = c->d->cmd[i].buffer_time;
    }
    c->cmd_paused = c->hitpause > 0;
}

static int command_on(const MugenChar *c, const char *name)
{
    int i, any = 0;
    for (i = 0; i < c->d->ncmd; i++)
        if (!strcasecmp(c->d->cmd[i].name, name)) { any = 1; if (c->cmd_left[i] > 0) return 1; }
    (void)any;
    return 0;
}

/* ---- animation time ----------------------------------------------------------------------------------------------- */

static int elem_start(const MugenAnim *a, int idx)   /* ticks before frame idx starts */
{
    int k, t = 0;
    for (k = 0; k < idx && k < a->n; k++) t += a->f[k].time > 0 ? a->f[k].time : 0;
    return t;
}

static int anim_time_trig(const MugenChar *c)
{
    if (!c->anim) return 0;
    if (c->anim->total < 0) return c->animtime - elem_start(c->anim, c->anim->n) - 1;
    return c->animtime - c->anim->total;
}

static int animelemtime(const MugenChar *c, int n)
{
    if (!c->anim || n < 1 || n > c->anim->n) return -9999;
    /* in a frame shown for good (time -1) AnimTime stops, the element's time goes on: AnimElem = n is then true once */
    if (c->aelem < c->anim->n && c->anim->f[c->aelem].time < 0) return c->animtime + c->aelemtime - elem_start(c->anim, n - 1);
    return c->animtime - elem_start(c->anim, n - 1);
}

static int animelemno(const MugenChar *c, int t)
{
    int k, at;
    if (!c->anim) return 0;
    at = c->animtime + t;
    for (k = c->anim->n - 1; k >= 0; k--) if (at >= elem_start(c->anim, k)) return k + 1;
    return 1;
}

static void anim_tick(MugenChar *c)
{
    const MugenAnim *a = c->anim;
    const MugenFrame *f;
    if (!a || !a->n) return;
    /* AnimTime reads 0 for the one tick after the last frame ends; the loop's time starts on the next */
    if (a->total > 0 && c->animtime >= a->total) c->animtime = elem_start(a, a->loop);
    f = &a->f[c->aelem];
    if (f->time < 0) { c->aelemtime++; return; }   /* a frame for good: the element's own time still counts (AnimElemTime) */
    c->aelemtime++;
    c->animtime++;
    if (c->aelemtime >= f->time) {
        c->aelemtime = 0;
        c->aelem++;
        if (c->aelem >= a->n) c->aelem = a->loop;
    }
}

/* ---- triggers ------------------------------------------------------------------------------------------------------ */

static int symbol_match(char have, const char *want)   /* StateType = SCA: any of them */
{
    for (; *want; want++) if (*want == ',' ) break; else if ((*want | 32) == (have | 32)) return 1;
    return 0;
}

static int hitdefattr_match(const MugenChar *c, const char *want)
{
    /* want: "SCA,NA,SA": the HitDef's state type among the first, and its class among the rest */
    char st[8] = "";
    const char *p = want;
    size_t k = 0;
    if (!c->hd.active && !c->hd.hits_done) return 0;
    while (*p && *p != ',' && k < sizeof st - 1) st[k++] = (char)(*p++ | 32);
    st[k] = 0;
    if (!strchr(st, c->hd.attr_st | 32)) return 0;
    while (*p) {
        char a = 0, b = 0;
        int bits;
        if (*p == ',') p++;
        a = (char)(p[0] | 32); b = p[0] ? (char)(p[1] | 32) : 0;
        while (*p && *p != ',') p++;
        bits = (a == 'n' ? 1 : a == 's' ? 2 : a == 'h' ? 4 : a == 'a' ? 7 : 0) * (b == 'a' ? 1 : b == 't' ? 8 : b == 'p' ? 64 : 0);
        if (c->hd.attr_class & bits) return 1;
    }
    return 0;
}

static double gethitvar(const MugenChar *c, const char *name)
{
    const MGetHit *g = &c->gh;
    if (!strcmp(name, "xvel")) return g->xvel;
    if (!strcmp(name, "yvel")) return g->yvel;
    if (!strcmp(name, "yaccel")) return g->yaccel;
    if (!strcmp(name, "hittime")) return g->hittime;
    if (!strcmp(name, "slidetime")) return g->slidetime;
    if (!strcmp(name, "ctrltime")) return g->ctrltime;
    if (!strcmp(name, "recovertime")) return g->recovertime;
    if (!strcmp(name, "hitshaketime")) return g->hitshaketime;
    if (!strcmp(name, "animtype")) return g->animtype;
    if (!strcmp(name, "airtype")) return g->airtype;
    if (!strcmp(name, "groundtype")) return g->groundtype;
    if (!strcmp(name, "damage")) return g->damage;
    if (!strcmp(name, "hitcount")) return g->hitcount;
    if (!strcmp(name, "fallcount")) return g->fall_count;
    if (!strcmp(name, "fall")) return g->fall;
    if (!strcmp(name, "fall.recover")) return g->fall_recover;
    if (!strcmp(name, "fall.recovertime")) return g->fall_recovertime;
    if (!strcmp(name, "fall.damage")) return g->fall_damage;
    if (!strcmp(name, "fall.kill")) return g->fall_kill;
    if (!strcmp(name, "fall.xvel")) return g->fall_xvel;
    if (!strcmp(name, "fall.yvel")) return g->fall_yvel;
    if (!strcmp(name, "fall.envshake.time")) return g->fall_envshake_time;
    if (!strcmp(name, "fall.envshake.ampl")) return g->fall_envshake_ampl;
    if (!strcmp(name, "guarded")) return g->guarded;
    if (!strcmp(name, "isbound")) return g->isbound;
    if (!strcmp(name, "chainid")) return g->chainid;
    if (!strcmp(name, "down.velocity.x") || !strcmp(name, "down.xvel")) return g->down_vx;
    if (!strcmp(name, "down.velocity.y") || !strcmp(name, "down.yvel")) return g->down_vy;
    if (!strcmp(name, "down.hittime")) return g->down_hittime;
    return 0;
}

static int num_targets(const MugenChar *c, int id)
{
    int i, n = 0;
    for (i = 0; i < c->ntarget; i++) if (id < 0 || c->target[i].hitid == id) n++;
    return n;
}

static int explod_count(const MugenChar *c, int id)
{
    int i, n = 0;
    for (i = 0; i < MUGEN_MAXEXPLOD; i++) if (c->w->ex[i].used && c->w->ex[i].owner == c && (id < 0 || c->w->ex[i].id == id)) n++;
    return n;
}

static int helper_count(const MugenChar *c, int id)
{
    int i, n = 0;
    for (i = 0; i < c->w->nc; i++) {
        MugenChar *h = c->w->c[i];
        if (alive_char(h) && h->is_helper && h->root == c->root && (id < 0 || h->helper_id == id)) n++;
    }
    return n;
}

static double edge_dist(const MugenChar *c, int front, int body)
{
    const MugenHost *h = &c->w->host;
    double left = h->screen_left > h->stage_left ? h->screen_left : h->stage_left;
    double right = h->screen_right < h->stage_right ? h->screen_right : h->stage_right;
    double d = (c->facing > 0) == (front != 0) ? right - c->x : c->x - left;
    if (body) d -= front ? (c->statetype == 'A' ? c->d->air_front : c->d->ground_front) : (c->statetype == 'A' ? c->d->air_back : c->d->ground_back);
    return d;
}

static int in_guard_dist(MugenChar *c)
{
    MugenWorld *w = c->w;
    int i;
    for (i = 0; i < w->nc; i++) {
        MugenChar *o = w->c[i];
        if (!alive_char(o) || o->side == c->side || o->movetype != 'A') continue;
        if (fabs(o->x - c->x) <= mdef_const(o->d, "size.attack.dist", NULL) + 20) return 1;
    }
    for (i = 0; i < w->nother; i++)
        if (w->other_side[i] != c->side && w->other[i].movetype == 'A' && fabs(w->other[i].x - c->x) <= 180) return 1;
    return 0;
}

static MV eval_view(const MugenOther *o, const MNode *n, const MugenChar *self)   /* a trigger on a host fighter */
{
    switch (n->trig) {
    case T_POS: return fv(n->axis ? o->y : o->x);
    case T_VEL: return fv(n->axis ? o->vy : o->vx);
    case T_LIFE: return iv(o->life);
    case T_LIFEMAX: return iv(o->lifemax);
    case T_STATENO: return iv(o->stateno);
    case T_FACING: return iv(o->facing);
    case T_ALIVE: return iv(o->alive);
    case T_CTRL: return iv(o->ctrl);
    case T_ID: return iv(-1);
    default: (void)self; return iv(0);
    }
}

static MugenChar *redirect(MugenChar *c, const MNode *n, const MugenOther **other)
{
    int id = n->a ? evi(c, n->a, 0) : -1;
    *other = NULL;
    switch (n->trig) {
    case R_PARENT: return c->parent ? c->parent : NULL;
    case R_ROOT: return c->root;
    case R_HELPER: return helper_of(c, id);
    case R_PLAYERID: return find_id(c->w, id);
    case R_PARTNER: return NULL;
    case R_TARGET: {
        int i;
        for (i = 0; i < c->ntarget; i++)
            if (id < 0 || c->target[i].hitid == id) {
                if (c->target[i].is_other) { *other = &c->w->other[c->target[i].who]; return NULL; }
                return find_id(c->w, c->target[i].who);
            }
        return NULL;
    }
    case R_ENEMY: case R_ENEMYNEAR: {
        MugenChar *m; int oi;
        if (!nearest_enemy(c, &m, &oi, id < 0 ? 0 : id)) return NULL;
        if (!m) { *other = &c->w->other[oi]; return NULL; }
        return m;
    }
    }
    return NULL;
}

static double const_of(const MugenChar *c, const char *name)
{
    int found;
    double v = mdef_const(c->d, name, &found);
    if (!found) MLOG("[MUGEN] %s: const(%s) unknown\n", c->d->name, name);
    return v;
}

static MV trig(MugenChar *c, const MNode *n)
{
    MugenOther p2;
    MugenChar *p2c = NULL;
    switch (n->trig) {
    case T_ALIVE: return iv(c->life > 0);
    case T_ANIM: return iv(c->animno);
    case T_ANIMTIME: return iv(anim_time_trig(c));
    case T_BACKEDGEBODYDIST: return iv(edge_dist(c, 0, 1));
    case T_BACKEDGEDIST: return iv(edge_dist(c, 0, 0));
    case T_FRONTEDGEBODYDIST: return iv(edge_dist(c, 1, 1));
    case T_FRONTEDGEDIST: return iv(edge_dist(c, 1, 0));
    case T_CANRECOVER: return iv(c->gh.fall_recover && c->time >= c->gh.fall_recovertime);
    case T_CTRL: return iv(c->ctrl);
    case T_DRAWGAME: return iv(0);
    case T_E: return fv(2.718281828459045);
    case T_FACING: return iv(c->facing);
    case T_GAMETIME: return iv(c->w->gametime);
    case T_HITCOUNT: return iv(c->hitcount);
    case T_UNIQHITCOUNT: return iv(c->uniqhitcount);
    case T_HITFALL: return iv(c->gh.fall);
    case T_HITOVER: return iv(c->hitover_time <= 0);
    case T_HITPAUSETIME: return iv(c->hitpause);
    case T_HITSHAKEOVER: return iv(c->hitpause <= 0);
    case T_INGUARDDIST: return iv(in_guard_dist(c));
    case T_LIFE: return iv(c->life);
    case T_LIFEMAX: return iv(c->lifemax);
    case T_LOSE: return iv(0);
    case T_WIN: case T_WINKO: case T_WINTIME: case T_WINPERFECT: return iv(0);
    case T_MATCHNO: return iv(1);
    case T_MATCHOVER: return iv(0);
    case T_MOVECONTACT: return iv(c->movecontact);
    case T_MOVEGUARDED: return iv(c->moveguarded);
    case T_MOVEHIT: return iv(c->movehit);
    case T_MOVEREVERSED: return iv(c->movereversed);
    case T_NUMENEMY: { MugenChar *m; int oi, k = 0; while (nearest_enemy(c, &m, &oi, k)) k++; return iv(k); }
    case T_NUMPARTNER: return iv(0);
    case T_NUMPROJ: case T_NUMPROJID: return iv(0);
    case T_P2LIFE: return iv(p2view(c, &p2, NULL) ? p2.life : 0);
    case T_P2STATENO: return iv(p2view(c, &p2, NULL) ? p2.stateno : 0);
    case T_PALNO: return iv(c->root->pal);
    case T_PI: return fv(3.141592653589793);
    case T_POWER: return iv(c->root->power);
    case T_POWERMAX: return iv(c->root->powermax);
    case T_PREVSTATENO: return iv(c->prevstateno);
    case T_RANDOM: return iv(rnd(c->w, 1000));
    case T_ROUNDNO: return iv(1);
    case T_ROUNDSEXISTED: return iv(0);
    case T_ROUNDSTATE: return iv(c->w->roundstate);
    case T_STATENO: return iv(c->stateno);
    case T_TEAMSIDE: return iv(c->side + 1);
    case T_ISHOMETEAM: return iv(c->side == 0);
    case T_TICKSPERSECOND: return iv(60);
    case T_TIME: return iv(c->time);
    case T_ID: return iv(c->id);
    case T_ISHELPER: return iv(c->is_helper && (!n->a || c->helper_id == evi(c, n->a, 0)));
    case T_NUMEXPLOD: return iv(explod_count(c, n->a ? evi(c, n->a, 0) : -1));
    case T_NUMHELPER: return iv(helper_count(c, n->a ? evi(c, n->a, 0) : -1));
    case T_NUMTARGET: return iv(num_targets(c, n->a ? evi(c, n->a, 0) : -1));
    case T_PROJCONTACT: case T_PROJHIT: case T_PROJGUARDED: return iv(0);
    case T_PROJCONTACTTIME: case T_PROJHITTIME: case T_PROJGUARDEDTIME: return iv(-1);
    case T_PLAYERIDEXIST: return iv(find_id(c->w, evi(c, n->a, 0)) != NULL);
    case T_AILEVEL: return iv(0);
    case T_STAGEVAR: return iv(0);
    case T_VEL: return fv(n->axis ? c->vy : c->vx);
    case T_POS: return fv(n->axis ? c->y : c->x - (c->w->host.screen_left + c->w->host.screen_right) / 2);
    case T_SCREENPOS: return fv(n->axis ? c->y + 240 : c->x - c->w->host.screen_left);
    case T_HITVEL: return fv(n->axis ? c->gh.yvel : c->gh.xvel);
    case T_P2BODYDIST: case T_P2DIST:
        if (!p2view(c, &p2, &p2c)) return fv(0);
        if (n->axis) return fv(p2.y - c->y);
        {
            double d = (p2.x - c->x) * c->facing;
            if (n->trig == T_P2BODYDIST) {
                double mine = c->statetype == 'A' ? c->d->air_front : c->d->ground_front;
                double theirs = p2.body.x2 - p2.body.x1 > 0 ? (p2.body.x2 - p2.body.x1) / 2.0 : 15;
                d -= mine + theirs;
            }
            return fv(d);
        }
    case T_PARENTDIST: if (!c->parent) return fv(0); return fv(n->axis ? c->parent->y - c->y : (c->parent->x - c->x) * c->facing);
    case T_ROOTDIST: return fv(n->axis ? c->root->y - c->y : (c->root->x - c->x) * c->facing);
    case T_VAR: { int i = evi(c, n->a, 0); return iv(i >= 0 && i < 60 ? c->var[i] : 0); }
    case T_FVAR: { int i = evi(c, n->a, 0); return fv(i >= 0 && i < 40 ? c->fvar[i] : 0); }
    case T_SYSVAR: { int i = evi(c, n->a, 0); return iv(i >= 0 && i < 5 ? c->sysvar[i] : 0); }
    case T_SYSFVAR: { int i = evi(c, n->a, 0); return fv(i >= 0 && i < 5 ? c->sysfvar[i] : 0); }
    case T_ANIMELEMTIME: return iv(animelemtime(c, evi(c, n->a, 0)));
    case T_ANIMELEMNO: return iv(animelemno(c, evi(c, n->a, 0)));
    case T_ANIMEXIST: return iv(anim_of(c->adef, evi(c, n->a, 0)) != NULL);
    case T_SELFANIMEXIST: return iv(anim_of(c->d, evi(c, n->a, 0)) != NULL);
    case T_CONST: return fv(const_of(c, n->str ? n->str : ""));
    /* MUGEN 1.1's units of a 320 x 240, 640 x 480 or 1280 x 720 screen, in the character's: this runtime's are 320 x 240 */
    case T_CONST240P: return fv(evd(c, n->a, 0));
    case T_CONST480P: return fv(evd(c, n->a, 0) / 2);
    case T_CONST720P: return fv(evd(c, n->a, 0) / 3);
    case T_GETHITVAR: return fv(gethitvar(c, n->str ? n->str : ""));
    case T_IFELSE: case T_COND: return toi(eval(c, n->a)) ? eval(c, n->b) : eval(c, n->c);
    case T_ABS: { MV v = eval(c, n->a); v.v = fabs(v.v); return v; }
    case T_FLOOR: return iv(floor(evd(c, n->a, 0)));
    case T_CEIL: return iv(ceil(evd(c, n->a, 0)));
    case T_SIN: return fv(sin(evd(c, n->a, 0)));
    case T_COS: return fv(cos(evd(c, n->a, 0)));
    case T_TAN: return fv(tan(evd(c, n->a, 0)));
    case T_ASIN: return fv(asin(evd(c, n->a, 0)));
    case T_ACOS: return fv(acos(evd(c, n->a, 0)));
    case T_ATAN: return fv(atan(evd(c, n->a, 0)));
    case T_EXP: return fv(exp(evd(c, n->a, 0)));
    case T_LN: { double v = evd(c, n->a, 0); return fv(v > 0 ? log(v) : 0); }
    case T_LOG: { double a = evd(c, n->a, 0), b = evd(c, n->b, 0); return fv(a > 0 && b > 0 && a != 1 ? log(b) / log(a) : 0); }
    }
    return iv(0);
}

static MV symcmp(MugenChar *c, const MNode *n)
{
    MugenOther p2;
    const char *s = n->str ? n->str : "";
    int r = 0;
    switch (n->trig) {
    case T_STATETYPE: r = symbol_match(c->statetype, s); break;
    case T_MOVETYPE: r = symbol_match(c->movetype, s); break;
    case T_P2STATETYPE: r = p2view(c, &p2, NULL) && symbol_match(p2.statetype, s); break;
    case T_P2MOVETYPE: r = p2view(c, &p2, NULL) && symbol_match(p2.movetype, s); break;
    case T_COMMAND: r = command_on(c, s); break;
    case T_NAME: case T_P1NAME: r = !strcasecmp(c->d->name, s); break;
    case T_P2NAME: r = p2view(c, &p2, NULL) && p2.name && !strcasecmp(p2.name, s); break;
    case T_P3NAME: case T_P4NAME: r = 0; break;
    case T_AUTHORNAME: r = !strcasecmp(c->d->author, s); break;
    case T_HITDEFATTR: r = hitdefattr_match(c, s); break;
    case T_TEAMMODE: r = !strcasecmp(s, "single"); break;
    }
    return iv(n->neg ? !r : r);
}

static int cmp(int bop, double a, double b)
{
    switch (bop) {
    case B_EQ: return a == b; case B_NE: return a != b; case B_LT: return a < b; case B_LE: return a <= b;
    case B_GT: return a > b; case B_GE: return a >= b;
    }
    return 0;
}

static MV eval(MugenChar *c, const MNode *n)
{
    if (!n) return iv(0);
    switch (n->op) {
    case N_NUM: return n->isf ? fv(n->num) : iv(n->num);
    case N_NEG: { MV v = eval(c, n->a); v.v = -v.v; return v; }
    case N_NOT: return iv(!eval(c, n->a).v);
    case N_BNOT: return iv(~toi(eval(c, n->a)));
    case N_TRIG: return trig(c, n);
    case N_SYMCMP: return symcmp(c, n);
    case N_ASSIGN: {
        MV v = eval(c, n->b);
        int i = evi(c, n->a->a, 0);
        switch (n->a->trig) {
        case T_VAR: if (i >= 0 && i < 60) c->var[i] = toi(v); return iv(toi(v));
        case T_FVAR: if (i >= 0 && i < 40) c->fvar[i] = v.v; return fv(v.v);
        case T_SYSVAR: if (i >= 0 && i < 5) c->sysvar[i] = toi(v); return iv(toi(v));
        case T_SYSFVAR: if (i >= 0 && i < 5) c->sysfvar[i] = v.v; return fv(v.v);
        }
        return v;
    }
    case N_REDIR: {
        const MugenOther *o;
        MugenChar *t = redirect(c, n, &o);
        if (t) return eval(t, n->b);
        if (o) {
            if (n->b && n->b->op == N_SYMCMP) {
                int r = 0;
                if (n->b->trig == T_STATETYPE) r = symbol_match(o->statetype, n->b->str);
                else if (n->b->trig == T_MOVETYPE) r = symbol_match(o->movetype, n->b->str);
                else if (n->b->trig == T_NAME) r = o->name && !strcasecmp(o->name, n->b->str);
                return iv(n->b->neg ? !r : r);
            }
            if (n->b && n->b->op == N_TRIG) return eval_view(o, n->b, c);
        }
        return iv(0);
    }
    case N_ANIMELEM: {
        int no = evi(c, n->a, 1), t = animelemtime(c, no), r;
        if (t == -9999) r = 0;
        else if (n->b) r = cmp(n->bop, t, evd(c, n->b, 0));
        else r = t == 0;
        return iv(n->neg ? !r : r);
    }
    case N_RANGE: {
        double v = eval(c, n->a).v, lo = eval(c, n->b).v, hi = eval(c, n->c).v;
        int r = (n->lo_open ? v > lo : v >= lo) && (n->hi_open ? v < hi : v <= hi);
        return iv(n->neg ? !r : r);
    }
    case N_BIN: {
        MV a, b;
        if (n->bop == B_AND) return iv(eval(c, n->a).v && eval(c, n->b).v);
        if (n->bop == B_OR) return iv(eval(c, n->a).v || eval(c, n->b).v);
        a = eval(c, n->a); b = eval(c, n->b);
        switch (n->bop) {
        case B_XOR_L: return iv((a.v != 0) != (b.v != 0));
        case B_BOR: return iv(toi(a) | toi(b));
        case B_BXOR: return iv(toi(a) ^ toi(b));
        case B_BAND: return iv(toi(a) & toi(b));
        case B_EQ: case B_NE: case B_LT: case B_LE: case B_GT: case B_GE: return iv(cmp(n->bop, a.v, b.v));
        case B_ADD: return a.f || b.f ? fv(a.v + b.v) : iv(a.v + b.v);
        case B_SUB: return a.f || b.f ? fv(a.v - b.v) : iv(a.v - b.v);
        case B_MUL: return a.f || b.f ? fv(a.v * b.v) : iv(a.v * b.v);
        case B_DIV:
            if (b.v == 0) return iv(0);
            return a.f || b.f ? fv(a.v / b.v) : iv((double)(toi(a) / toi(b)));
        case B_MOD: return toi(b) ? iv(toi(a) % toi(b)) : iv(0);
        case B_POW:
            if (!a.f && !b.f && b.v >= 0) return iv(pow(a.v, b.v));
            return fv(pow(a.v, b.v));
        }
    }
    }
    return iv(0);
}

/* ---- parameters ------------------------------------------------------------------------------------------------ */

static MNode *pex(const MCtrl *ct, const char *key, int i)
{
    MParam *p = mctrl_param(ct, key);
    MNode **ex;
    if (!p) return NULL;
    ex = mparam_ex(p);
    return i < p->nex ? ex[i] : NULL;
}
static int has(const MCtrl *ct, const char *key) { return mctrl_param(ct, key) != NULL; }
static int pi_(MugenChar *c, const MCtrl *ct, const char *key, int i, int def) { MNode *e = pex(ct, key, i); return e ? evi(c, e, def) : def; }
static double pd_(MugenChar *c, const MCtrl *ct, const char *key, int i, double def) { MNode *e = pex(ct, key, i); return e ? evd(c, e, def) : def; }
static const char *praw(const MCtrl *ct, const char *key) { MParam *p = mctrl_param(ct, key); return p ? p->raw : NULL; }
static int pprefix(const MCtrl *ct, const char *key) { MParam *p = mctrl_param(ct, key); return p ? p->prefix : 0; }

static int word_is(const char *raw, const char *w)
{
    while (raw && (*raw == ' ' || *raw == '"')) raw++;
    return raw && !strncasecmp(raw, w, strlen(w));
}

/* ---- states ------------------------------------------------------------------------------------------------------- */

static void run_state(MugenChar *c, const MStatedef *sd, int depth);

static void enter_state(MugenChar *c, int no, int ctrl, int anim)
{
    const MStatedef *sd = mdef_state(c->sdef, no);
    if (!sd && c->sdef != c->d) { c->sdef = c->d; sd = mdef_state(c->d, no); }
    if (!sd) { MLOG("[MUGEN] %s: no state %d\n", c->d->name, no); return; }
    MLOG("[MUGEN] %s%s: state %d -> %d\n", c->d->name, c->is_helper ? " (helper)" : "", c->stateno, no);
    c->prevstateno = c->stateno;
    c->stateno = no;
    c->sd = sd;
    c->time = 0;
    c->change_pending = 1;
    if (sd->c) {
        int k;
        for (k = 0; k < sd->n; k++) c->persist[sd->c[k].index] = 0;
    }
    /* left out of the statedef: MUGEN's defaults (S, I, N); U keeps the one before */
    if (sd->type != 'U') c->statetype = sd->type ? sd->type : 'S';
    if (sd->movetype != 'U') c->movetype = sd->movetype ? sd->movetype : 'I';
    if (sd->physics != 'U') c->physics = sd->physics ? sd->physics : 'N';
    if (!sd->hitdefpersist) { c->hd.active = 0; c->hd.hits_done = 0; }
    if (!sd->movehitpersist) { c->movecontact = c->movehit = c->moveguarded = c->movereversed = 0; }
    if (!sd->hitcountpersist) { c->hitcount = 0; c->uniqhitcount = 0; }
    if (sd->has_velset) { c->vx = evd(c, sd->velx, 0); c->vy = evd(c, sd->vely, 0); }
    if (sd->ctrl) c->ctrl = evi(c, sd->ctrl, 0) != 0;
    else if (ctrl >= 0) c->ctrl = ctrl;
    if (ctrl >= 0 && sd->ctrl) c->ctrl = ctrl;   /* ChangeState's own ctrl wins */
    if (sd->poweradd) { c->root->power += evi(c, sd->poweradd, 0); if (c->root->power > c->root->powermax) c->root->power = c->root->powermax; if (c->root->power < 0) c->root->power = 0; }
    if (sd->juggle) c->juggle = evi(c, sd->juggle, 0);
    if (sd->sprpriority) c->sprpriority = evi(c, sd->sprpriority, 0);
    if (sd->facep2 && evi(c, sd->facep2, 0)) {
        MugenOther p2;
        if (p2view(c, &p2, NULL) && (p2.x - c->x) * c->facing < 0) c->facing = -c->facing;
    }
    if (anim >= 0) set_anim(c, anim, 0, c->sdef != c->d ? c->sdef : NULL);
    else if (sd->anim) set_anim(c, evi(c, sd->anim, 0), 0, c->sdef != c->d ? c->sdef : NULL);
}

static void change_state(MugenChar *c, int no, int ctrl, int anim, const MugenDef *owner)
{
    if (owner) c->sdef = owner;
    enter_state(c, no, ctrl, anim);
}

static int triggers_ok(MugenChar *c, const MCtrl *ct)
{
    int i, g;
    for (i = 0; i < ct->ntall; i++) if (!eval(c, ct->tall[i]).v) return 0;
    if (!ct->ngroups) return ct->ntall > 0;
    for (g = 0; g < ct->ngroups; g++) {
        const MTrigGroup *tg = &ct->g[g];
        int ok = tg->n > 0;
        for (i = 0; i < tg->n && ok; i++) if (!eval(c, tg->t[i]).v) ok = 0;
        if (ok) return 1;
    }
    return 0;
}

/* ---- hits --------------------------------------------------------------------------------------------------------- */

static int flag_bits(const char *s)   /* H L A F D M - + */
{
    int b = 0;
    for (; s && *s; s++)
        switch (*s | 32) {
        case 'h': b |= 1; break; case 'l': b |= 2; break; case 'a': b |= 4; break; case 'f': b |= 8; break;
        case 'd': b |= 16; break; case 'm': b |= 3; break; case '-': b |= 32; break; case '+': b |= 64; break;
        case 'p': b |= 128; break;
        }
    return b;
}

static int animtype_of(const char *s, int def)
{
    if (!s) return def;
    while (*s == ' ') s++;
    switch (*s | 32) {
    case 'l': return 0; case 'm': return 1; case 'h': return 2; case 'b': return 3; case 'u': return 4; case 'd': return 5;
    }
    return def;
}

static int groundtype_of(const char *s, int def)
{
    if (!s) return def;
    while (*s == ' ') s++;
    switch (*s | 32) { case 'h': return 1; case 'l': return 2; case 't': return 3; case 'n': return 0; }
    return def;
}

static void hitdef_read(MugenChar *c, const MCtrl *ct)
{
    MugenHitDef *h = &c->hd;
    const char *a = praw(ct, "attr");
    memset(h, 0, sizeof *h);
    h->active = 1;
    h->attr_st = 'S';
    h->attr_class = 1;
    if (a) {
        char st[8] = ""; size_t k = 0;
        while (*a == ' ') a++;
        while (*a && *a != ',' && k < sizeof st - 1) { if (*a != ' ') st[k++] = (char)(*a | 32); a++; }
        st[k] = 0;
        h->attr_st = strchr(st, 'a') ? 'A' : strchr(st, 'c') ? 'C' : 'S';
        if (*a == ',') {
            char x, y;
            a++;
            while (*a == ' ') a++;
            x = (char)(a[0] | 32); y = a[0] ? (char)(a[1] | 32) : 0;
            h->attr_class = (x == 'n' ? 1 : x == 's' ? 2 : x == 'h' ? 4 : 1) * (y == 't' ? 8 : y == 'p' ? 64 : 1);
        }
    }
    h->hitflag = has(ct, "hitflag") ? flag_bits(praw(ct, "hitflag")) : 7;   /* MAF */
    if (!has(ct, "hitflag")) h->hitflag |= 8;
    h->guardflag = has(ct, "guardflag") ? flag_bits(praw(ct, "guardflag")) : 0;
    h->damage = pi_(c, ct, "damage", 0, 0);
    h->guard_damage = pi_(c, ct, "damage", 1, 0);
    h->pause_p1 = pi_(c, ct, "pausetime", 0, 0);
    h->pause_p2 = pi_(c, ct, "pausetime", 1, 0);
    h->gpause_p1 = pi_(c, ct, "guard.pausetime", 0, h->pause_p1);
    h->gpause_p2 = pi_(c, ct, "guard.pausetime", 1, h->pause_p2);
    h->animtype = animtype_of(praw(ct, "animtype"), 0);
    h->air_animtype = animtype_of(praw(ct, "air.animtype"), h->animtype);
    h->fall_animtype = animtype_of(praw(ct, "fall.animtype"), h->air_animtype == 4 ? 4 : 3);
    h->ground_type = groundtype_of(praw(ct, "ground.type"), 1);
    h->air_type = groundtype_of(praw(ct, "air.type"), h->ground_type);
    h->ground_slidetime = pi_(c, ct, "ground.slidetime", 0, 0);
    h->ground_hittime = pi_(c, ct, "ground.hittime", 0, 0);
    h->guard_slidetime = pi_(c, ct, "guard.slidetime", 0, h->ground_slidetime);
    h->guard_hittime = pi_(c, ct, "guard.hittime", 0, h->ground_hittime);
    h->guard_ctrltime = pi_(c, ct, "guard.ctrltime", 0, h->guard_slidetime);
    h->air_hittime = pi_(c, ct, "air.hittime", 0, 20);
    h->ground_vx = pd_(c, ct, "ground.velocity", 0, 0);
    h->ground_vy = pd_(c, ct, "ground.velocity", 1, 0);
    h->air_vx = pd_(c, ct, "air.velocity", 0, 0);
    h->air_vy = pd_(c, ct, "air.velocity", 1, 0);
    h->guard_vx = pd_(c, ct, "guard.velocity", 0, h->ground_vx);
    h->airguard_vx = pd_(c, ct, "airguard.velocity", 0, h->air_vx * 1.5);
    h->airguard_vy = pd_(c, ct, "airguard.velocity", 1, h->air_vy * 0.5);
    h->down_vx = pd_(c, ct, "down.velocity", 0, h->air_vx);
    h->down_vy = pd_(c, ct, "down.velocity", 1, h->air_vy);
    h->down_hittime = pi_(c, ct, "down.hittime", 0, 20);
    h->down_bounce = pi_(c, ct, "down.bounce", 0, 0);
    h->yaccel = pd_(c, ct, "yaccel", 0, 0.35);
    h->fall = pi_(c, ct, "fall", 0, 0);
    h->air_fall = pi_(c, ct, "air.fall", 0, h->fall);
    h->fall_recover = pi_(c, ct, "fall.recover", 0, 1);
    h->fall_recovertime = pi_(c, ct, "fall.recovertime", 0, 4);
    h->fall_damage = pi_(c, ct, "fall.damage", 0, 0);
    h->fall_kill = pi_(c, ct, "fall.kill", 0, 1);
    h->fall_xvel = pd_(c, ct, "fall.xvelocity", 0, -9999);
    h->fall_yvel = pd_(c, ct, "fall.yvelocity", 0, -4.5);
    h->fall_bounce = 1;
    h->p1stateno = pi_(c, ct, "p1stateno", 0, -1);
    h->p2stateno = pi_(c, ct, "p2stateno", 0, -1);
    h->p2getp1state = pi_(c, ct, "p2getp1state", 0, 1);
    h->p1facing = pi_(c, ct, "p1facing", 0, 0);
    h->p2facing = pi_(c, ct, "p2facing", 0, 0);
    h->p1getp2facing = pi_(c, ct, "p1getp2facing", 0, 0);
    h->hitsound_player = pprefix(ct, "hitsound") == 'S';
    h->hitsound_g = pi_(c, ct, "hitsound", 0, -1);
    h->hitsound_s = pi_(c, ct, "hitsound", 1, 0);
    h->guardsound_player = pprefix(ct, "guardsound") == 'S';
    h->guardsound_g = pi_(c, ct, "guardsound", 0, -1);
    h->guardsound_s = pi_(c, ct, "guardsound", 1, 0);
    h->spark_player = pprefix(ct, "sparkno") == 'S';
    h->sparkno = has(ct, "sparkno") ? pi_(c, ct, "sparkno", 0, -1) : -1;
    h->guard_sparkno = has(ct, "guard.sparkno") ? pi_(c, ct, "guard.sparkno", 0, -1) : -1;
    h->sparkx = pd_(c, ct, "sparkxy", 0, 0);
    h->sparky = pd_(c, ct, "sparkxy", 1, 0);
    h->givepower_hit = pi_(c, ct, "givepower", 0, h->damage);
    h->givepower_guard = pi_(c, ct, "givepower", 1, h->givepower_hit / 2);
    h->getpower_hit = pi_(c, ct, "getpower", 0, (int)(h->damage * 0.7));
    h->getpower_guard = pi_(c, ct, "getpower", 1, h->getpower_hit / 2);
    h->id = pi_(c, ct, "id", 0, 0);
    h->chainid = pi_(c, ct, "chainid", 0, -1);
    h->kill = pi_(c, ct, "kill", 0, 1);
    h->guard_kill = pi_(c, ct, "guard.kill", 0, 1);
    h->numhits = pi_(c, ct, "numhits", 0, 1);
    h->priority = pi_(c, ct, "priority", 0, 4);
    h->air_juggle = pi_(c, ct, "air.juggle", 0, 0);
    if (has(ct, "snap")) { h->has_snap = 1; h->snap_x = pd_(c, ct, "snap", 0, 0); h->snap_y = pd_(c, ct, "snap", 1, 0); }
    h->envshake_time = pi_(c, ct, "envshake.time", 0, 0);
    h->envshake_ampl = pd_(c, ct, "envshake.ampl", 0, -4);
    h->fall_envshake_time = pi_(c, ct, "fall.envshake.time", 0, 0);
    h->fall_envshake_ampl = pd_(c, ct, "fall.envshake.ampl", 0, -4);
    h->p1sprpriority = pd_(c, ct, "p1sprpriority", 0, 1);
    h->p2sprpriority = pd_(c, ct, "p2sprpriority", 0, 0);
}

static void play_sound(MugenChar *c, int player, int g, int s, int channel, int volume)
{
    const MugenSound *snd;
    if (g < 0 || !c->w->host.sound) return;
    if (c->w->host.host_hit_sounds && channel == -2) return;                           /* a HitDef's (hitsound, guardsound) */
    if (c->w->host.host_hit_sounds && c->stateno >= 5000 && c->stateno < 5200) return;   /* being hit, falling, bouncing */
    snd = player ? mugen_snd_find(&c->d->snd, g, s) : NULL;
    if (!player) { /* the common fight.snd: the host may have one for (g, s) */
        static MugenSound common;
        common.group = g; common.sample = s; common.len = 0; common.wav = NULL;
        c->w->host.sound(c->w->host.user, &common, channel, volume);
        return;
    }
    if (snd) c->w->host.sound(c->w->host.user, snd, channel, volume);
}

static MExplod *explod_new(MugenWorld *w)
{
    int i;
    for (i = 0; i < MUGEN_MAXEXPLOD; i++) if (!w->ex[i].used) { memset(&w->ex[i], 0, sizeof w->ex[i]); w->ex[i].used = 1; return &w->ex[i]; }
    return NULL;
}

static void spark(MugenChar *by, int player, int no, double x, double y)
{
    MExplod *e;
    const MugenAnim *a;
    if (no < 0) return;
    a = player ? anim_of(by->d, no) : (by->w->have_fx ? manim_find(by->w->fx_anim, by->w->fx_nanim, no) : NULL);
    if (!a) return;
    if (!(e = explod_new(by->w))) return;
    e->d = player ? by->d : NULL;
    e->anim = a;
    e->x = x; e->y = y; e->facing = by->facing; e->vfacing = 1;
    e->removetime = -2;
    e->xscale = e->yscale = 1;
    e->sprpriority = 5; e->ontop = 1;
    e->owner = by; e->id = -1;
    e->src = e->dst = 256;
}

static void add_target(MugenChar *c, int is_other, int who, int hitid)
{
    int i;
    for (i = 0; i < c->ntarget; i++) if (c->target[i].is_other == is_other && c->target[i].who == who) { c->target[i].hitid = hitid; return; }
    if (c->ntarget < MUGEN_MAXTARGET) { MTarget t = { is_other, who, hitid }; c->target[c->ntarget++] = t; }
}

static int can_guard(const MugenChar *v, const MugenHitDef *h)
{
    int holding_back = (hist_at(v, 0) & 4) != 0;
    if (!holding_back || (h->attr_class & 0)) return 0;
    if (!(v->ctrl || (v->stateno >= 120 && v->stateno <= 155))) return 0;
    if (v->statetype == 'S' && (!(h->guardflag & 1) || (v->special & SP_NOSTANDGUARD))) return 0;
    if (v->statetype == 'C' && (!(h->guardflag & 2) || (v->special & SP_NOCROUCHGUARD))) return 0;
    if (v->statetype == 'A' && (!(h->guardflag & 4) || (v->special & SP_NOAIRGUARD))) return 0;
    if (v->statetype == 'L') return 0;
    return 1;
}

static int hitflag_ok(const MugenChar *v, const MugenHitDef *h)
{
    int f = h->hitflag;
    if ((f & 32) && v->movetype == 'H') return 0;
    if ((f & 64) && v->movetype != 'H') return 0;
    switch (v->statetype) {
    case 'S': return (f & 1) != 0;
    case 'C': return (f & 2) != 0;
    case 'A': return v->gh.fall && v->movetype == 'H' ? (f & 8) != 0 || (f & 4) != 0 : (f & 4) != 0;
    case 'L': return (f & 16) != 0;
    }
    return 1;
}

static int hitby_ok(const MugenChar *v, const MugenHitDef *h)
{
    int i;
    for (i = 0; i < 2; i++) {
        const MHitBy *b = &v->hitby[i];
        int st_ok, cl_ok, match;
        if (b->time <= 0) continue;
        st_ok = (b->attr_st & (h->attr_st == 'S' ? 1 : h->attr_st == 'C' ? 2 : 4)) != 0;
        cl_ok = (b->attr_class & h->attr_class) != 0 || b->attr_class == 0x7F;
        match = st_ok && cl_ok;
        if (b->is_hitby ? !match : match) return 0;
    }
    return 1;
}

/* A hit (or a guard) of h on the MUGEN character v. by: its attacker (NULL: a host fighter at ax, facing af). */
static void apply_hit(MugenChar *v, const MugenHitDef *h, MugenChar *by, double ax, int af)
{
    int guarded = can_guard(v, h) && !(by && (by->special & SP_UNGUARDABLE));
    int air = v->statetype == 'A';
    int dmg;
    MGetHit *g = &v->gh;
    (void)af;
    /* face the attacker */
    if (h->p2facing >= 0 || 1) {
        int want = ax > v->x ? 1 : ax < v->x ? -1 : v->facing;
        if (h->p2facing == -1) want = -want;
        if (h->p2facing != 0 || !guarded || 1) v->facing = want;
    }
    memset(g, 0, sizeof *g);
    g->hitcount = v->gh.hitcount + 1;
    if (guarded) {
        dmg = (int)(h->guard_damage * (by ? by->attack_mul : 1) / v->defence_mul * 100 / (v->d->defence ? v->d->defence : 100));
        v->life -= dmg;
        if (v->life < 1 && !h->guard_kill) v->life = 1;
        g->guarded = 1;
        g->hitshaketime = h->gpause_p2;
        g->hittime = h->guard_hittime;
        g->slidetime = h->guard_slidetime;
        g->ctrltime = h->guard_ctrltime;
        g->xvel = air ? h->airguard_vx : h->guard_vx;
        g->yvel = air ? h->airguard_vy : 0;
        g->yaccel = h->yaccel;
        v->hitpause = h->gpause_p2;
        v->hitover_time = g->hittime;
        v->root->power += h->givepower_guard;
        v->ctrl = 0;
        v->movetype = 'H';
        change_state(v, air ? 154 : v->statetype == 'C' ? 152 : 150, 0, -1, NULL);
        if (by) {
            by->moveguarded = 1; by->movecontact = 1; by->hitpause = h->gpause_p1;
            by->root->power += h->getpower_guard;
            play_sound(by, h->guardsound_player, h->guardsound_g, h->guardsound_s, -2, 100);
            spark(by, h->spark_player, h->guard_sparkno, v->x + h->sparkx * by->facing * -1, by->y + h->sparky);
        }
    } else {
        dmg = (int)(h->damage * (by ? by->attack_mul : 1) / v->defence_mul * 100 / (v->d->defence ? v->d->defence : 100));
        v->life -= dmg;
        if (v->life < 1 && !h->kill) v->life = 1;
        if (v->life < 0) v->life = 0;
        g->damage = dmg;
        g->hitshaketime = h->pause_p2;
        g->groundtype = air ? h->air_type : h->ground_type;
        g->airtype = h->air_type;
        g->animtype = air ? h->air_animtype : h->animtype;
        g->fall = air ? h->air_fall : h->fall;
        if (g->groundtype == 3) g->fall = 1;   /* trip */
        if (v->life <= 0) g->fall = 1;
        if (g->fall) g->animtype = h->fall_animtype > g->animtype ? h->fall_animtype : g->animtype;
        g->hittime = air ? h->air_hittime : h->ground_hittime;
        g->slidetime = h->ground_slidetime;
        g->ctrltime = g->hittime;
        g->xvel = air || g->fall ? h->air_vx : h->ground_vx;
        g->yvel = air || g->fall ? h->air_vy : h->ground_vy;
        if (v->statetype == 'L') { g->xvel = h->down_vx; g->yvel = h->down_vy; g->hittime = h->down_hittime; }
        g->yaccel = h->yaccel;
        g->fall_recover = h->fall_recover;
        g->fall_recovertime = h->fall_recovertime;
        g->fall_damage = h->fall_damage;
        g->fall_kill = h->fall_kill;
        g->fall_xvel = h->fall_xvel == -9999 ? g->xvel : h->fall_xvel;
        g->fall_yvel = h->fall_yvel;
        g->fall_envshake_time = h->fall_envshake_time;
        g->fall_envshake_ampl = h->fall_envshake_ampl;
        g->down_bounce = h->down_bounce;
        g->chainid = h->chainid;
        v->hitpause = h->pause_p2;
        v->hitover_time = g->hittime;
        v->root->power += h->givepower_hit;
        v->ctrl = 0;
        v->movetype = 'H';
        if (by && h->p2stateno >= 0) {
            change_state(v, h->p2stateno, 0, -1, h->p2getp1state ? by->d : NULL);
            add_target(by, 0, v->id, h->id);
        } else {
            int st = v->statetype == 'A' || (g->fall && (g->yvel < 0 || air)) ? 5020 : v->statetype == 'C' ? 5010 : v->statetype == 'L' ? 5100 : 5000;
            if (g->fall && !air && g->yvel < 0) { /* launched from the ground: the air states, shaking first */ }
            change_state(v, st, 0, -1, v->d);
        }
        if (by) {
            by->movehit = 1; by->movecontact = 1; by->hitpause = h->pause_p1;
            by->hitcount++; by->uniqhitcount++;
            by->root->power += h->getpower_hit;
            add_target(by, 0, v->id, h->id);
            play_sound(by, h->hitsound_player, h->hitsound_g, h->hitsound_s, -2, 100);
            spark(by, h->spark_player, h->sparkno, v->x + h->sparkx * by->facing * -1, by->y + h->sparky);
            if (h->envshake_time && by->w->host.shake) by->w->host.shake(by->w->host.user, h->envshake_time, h->envshake_ampl);
            if (h->p1stateno >= 0) change_state(by, h->p1stateno, -1, -1, by->d);
            if (h->has_snap) { v->x = by->x + h->snap_x * by->facing; v->y = by->y + h->snap_y; }
        }
    }
    if (v->root->power > v->root->powermax) v->root->power = v->root->powermax;
    if (by && by->root->power > by->root->powermax) by->root->power = by->root->powermax;
    MLOG("[MUGEN] %s %s %s for %d (life %d)\n", by ? by->d->name : "host", guarded ? "guarded by" : "hits", v->d->name, dmg, v->life);
}

void mugen_char_get_hit(MugenChar *c, const MugenHitDef *hd, double ax, int af)
{
    if (!hitflag_ok(c, hd)) return;
    apply_hit(c, hd, NULL, ax, af);
}

/* every active HitDef against every enemy body */
static void hits(MugenWorld *w)
{
    int i, j, k, m;
    for (i = 0; i < w->nc; i++) {
        MugenChar *a = w->c[i];
        const MugenFrame *fa;
        if (!alive_char(a) || !a->hd.active || a->hitpause > 0) continue;
        fa = frame_of(a);
        if (!fa || !fa->n1) continue;
        for (j = 0; j < w->nc && a->hd.active; j++) {
            MugenChar *v = w->c[j];
            const MugenFrame *fv_;
            int touch = 0;
            if (!alive_char(v) || v->side == a->side || v == a) continue;
            if (v->is_helper) continue;                             /* helpers: not hit (unless they ask; later) */
            if (!hitflag_ok(v, &a->hd) || !hitby_ok(v, &a->hd)) continue;
            fv_ = frame_of(v);
            if (!fv_) continue;
            for (k = 0; k < fa->n1 && !touch; k++) {
                MugenBox ab = box_world(a, &fa->clsn1[k]);
                for (m = 0; m < fv_->n2 && !touch; m++) { MugenBox vb = box_world(v, &fv_->clsn2[m]); touch = overlap(&ab, &vb); }
            }
            if (!touch) continue;
            apply_hit(v, &a->hd, a, a->x, a->facing);
            a->hd.active = 0;
            a->hd.hits_done++;
        }
        for (j = 0; j < w->nother && a->hd.active; j++) {
            const MugenOther *o = &w->other[j];
            int touch = 0, r;
            if (w->other_side[j] == a->side || !o->alive) continue;
            for (k = 0; k < fa->n1 && !touch; k++) {
                MugenBox ab = box_world(a, &fa->clsn1[k]);
                for (m = 0; m < o->nhurt && !touch; m++) {
                    MugenBox vb = { (int)(o->x + o->hurt[m].x1), (int)(o->y + o->hurt[m].y1), (int)(o->x + o->hurt[m].x2), (int)(o->y + o->hurt[m].y2) };
                    touch = overlap(&ab, &vb);
                }
            }
            if (!touch || !w->host.hit_other) continue;
            r = w->host.hit_other(w->host.user, j, &a->hd, a);
            if (!r) continue;
            a->movecontact = 1;
            if (r == 1) { a->movehit = 1; a->hitcount++; a->uniqhitcount++; a->hitpause = a->hd.pause_p1; a->root->power += a->hd.getpower_hit;
                          play_sound(a, a->hd.hitsound_player, a->hd.hitsound_g, a->hd.hitsound_s, -2, 100);
                          spark(a, a->hd.spark_player, a->hd.sparkno, o->x + a->hd.sparkx * a->facing * -1, a->y + a->hd.sparky);
                          if (a->hd.p1stateno >= 0) change_state(a, a->hd.p1stateno, -1, -1, a->d);
                          add_target(a, 1, j, a->hd.id); }
            else { a->moveguarded = 1; a->hitpause = a->hd.gpause_p1; a->root->power += a->hd.getpower_guard;
                   play_sound(a, a->hd.guardsound_player, a->hd.guardsound_g, a->hd.guardsound_s, -2, 100); }
            if (a->root->power > a->root->powermax) a->root->power = a->root->powermax;
            a->hd.active = 0;
            a->hd.hits_done++;
        }
    }
}

/* ---- helpers and explods ------------------------------------------------------------------------------------------- */

static void pos_by_type(MugenChar *c, const char *postype, double ox, double oy, double *x, double *y, int *facing)
{
    MugenOther p2;
    const MugenHost *h = &c->w->host;
    int t = 0;
    if (postype) {
        while (*postype == ' ') postype++;
        if (!strncasecmp(postype, "p2", 2)) t = 1;
        else if (!strncasecmp(postype, "front", 5)) t = 2;
        else if (!strncasecmp(postype, "back", 4)) t = 3;
        else if (!strncasecmp(postype, "left", 4)) t = 4;
        else if (!strncasecmp(postype, "right", 5)) t = 5;
    }
    *facing = c->facing;
    switch (t) {
    case 1:
        if (p2view(c, &p2, NULL)) { *x = p2.x + ox * p2.facing; *y = p2.y + oy; *facing = p2.facing; }
        else { *x = c->x + ox * c->facing; *y = c->y + oy; }
        break;
    case 2: *x = (c->facing > 0 ? h->screen_right : h->screen_left) + ox * c->facing; *y = oy; break;
    case 3: *x = (c->facing > 0 ? h->screen_left : h->screen_right) + ox * c->facing; *y = oy; break;
    case 4: *x = h->screen_left + ox; *y = oy; *facing = 1; break;
    case 5: *x = h->screen_right + ox; *y = oy; *facing = 1; break;
    default: *x = c->x + ox * c->facing; *y = c->y + oy; break;
    }
}

static void do_explod(MugenChar *c, const MCtrl *ct)
{
    MExplod *e = explod_new(c->w);
    int fac, pf = pprefix(ct, "anim");
    double x, y;
    if (!e) return;
    e->owner = c;
    e->d = pf == 'F' ? NULL : c->d;
    e->anim = pf == 'F' ? (c->w->have_fx ? manim_find(c->w->fx_anim, c->w->fx_nanim, pi_(c, ct, "anim", 0, 0)) : NULL) : anim_of(c->d, pi_(c, ct, "anim", 0, 0));
    if (!e->anim) { e->used = 0; return; }
    e->id = pi_(c, ct, "id", 0, -1);
    pos_by_type(c, praw(ct, "postype"), pd_(c, ct, "pos", 0, 0), pd_(c, ct, "pos", 1, 0), &x, &y, &fac);
    e->x = x; e->y = y;
    e->facing = fac * (pi_(c, ct, "facing", 0, 1) < 0 ? -1 : 1);
    e->vfacing = pi_(c, ct, "vfacing", 0, 1) < 0 ? -1 : 1;
    e->vx = pd_(c, ct, "vel", 0, 0) * e->facing; e->vy = pd_(c, ct, "vel", 1, 0);
    e->ax = pd_(c, ct, "accel", 0, 0) * e->facing; e->ay = pd_(c, ct, "accel", 1, 0);
    if (has(ct, "random")) {
        int rx = pi_(c, ct, "random", 0, 0), ry = pi_(c, ct, "random", 1, 0);
        if (rx) e->x += rnd(c->w, rx + 1) - rx / 2;
        if (ry) e->y += rnd(c->w, ry + 1) - ry / 2;
    }
    e->bindtime = pi_(c, ct, "bindtime", 0, 0);
    e->bind_x = e->x - c->x; e->bind_y = e->y - c->y;
    e->removetime = pi_(c, ct, "removetime", 0, -2);
    e->sprpriority = pi_(c, ct, "sprpriority", 0, 0);
    e->ontop = pi_(c, ct, "ontop", 0, 0);
    e->under = pi_(c, ct, "under", 0, 0);
    e->ownpal = pi_(c, ct, "ownpal", 0, 0);
    e->removeongethit = pi_(c, ct, "removeongethit", 0, 0);
    e->pausemovetime = pi_(c, ct, "pausemovetime", 0, 0);
    e->supermovetime = pi_(c, ct, "supermovetime", 0, 0);
    e->xscale = pd_(c, ct, "scale", 0, 1); e->yscale = pd_(c, ct, "scale", 1, 1);
    e->angle = 0;
    e->ignorehitpause = pi_(c, ct, "ignorehitpause", 0, 1);
    e->src = e->dst = 256;
    {
        const char *t = praw(ct, "trans");
        if (t) {
            if (word_is(t, "addalpha")) { e->trans = 3; e->src = pi_(c, ct, "alpha", 0, 256); e->dst = pi_(c, ct, "alpha", 1, 0); }
            else if (word_is(t, "add1")) { e->trans = 3; e->src = 256; e->dst = 128; }
            else if (word_is(t, "add")) e->trans = 1;
            else if (word_is(t, "sub")) e->trans = 2;
        }
    }
    {
        const char *pt = praw(ct, "postype");
        e->screen = pt && (word_is(pt, "left") || word_is(pt, "right"));
    }
}

static void explods_tick(MugenWorld *w)
{
    int i;
    for (i = 0; i < MUGEN_MAXEXPLOD; i++) {
        MExplod *e = &w->ex[i];
        const MugenAnim *a;
        if (!e->used) continue;
        if (w->pause_time > 0 && !(e->owner == w->pause_who) && e->supermovetime <= 0 && e->pausemovetime <= 0) continue;
        if (e->owner && e->owner->hitpause > 0 && !e->ignorehitpause) continue;
        a = e->anim;
        e->time++;
        if (e->bindtime != 0 && e->owner && alive_char(e->owner)) {
            e->x = e->owner->x + e->bind_x; e->y = e->owner->y + e->bind_y;
            if (e->bindtime > 0) e->bindtime--;
        } else {
            e->x += e->vx; e->y += e->vy;
            e->vx += e->ax; e->vy += e->ay;
        }
        if (a && a->n && a->f[e->aelem].time >= 0) {
            e->aelemtime++; e->animtime++;
            if (e->aelemtime >= a->f[e->aelem].time) {
                e->aelemtime = 0;
                if (++e->aelem >= a->n) {
                    if (e->removetime == -2) { e->used = 0; continue; }
                    e->aelem = a->loop;
                }
            }
        }
        if (e->removetime >= 0 && e->time >= e->removetime) e->used = 0;
        if (e->owner && !alive_char(e->owner)) e->used = 0;
    }
}

static MugenChar *do_helper(MugenChar *c, const MCtrl *ct)
{
    MugenChar *h;
    double x, y;
    int fac;
    if (c->w->nc >= MUGEN_MAXCHAR) return NULL;
    h = (MugenChar *)calloc(1, sizeof *h);
    *h = *c;   /* the variables and stats are its own from here on; a copy is a fine start */
    h->cmd_left = (int *)calloc((size_t)c->d->ncmd + 1, sizeof *h->cmd_left);
    h->persist = (uint8_t *)calloc((size_t)c->d->nctrl_total + 1, 1);
    h->id = c->w->next_id++;
    h->is_helper = 1;
    h->helper_id = pi_(c, ct, "id", 0, 0);
    h->parent = c;
    h->root = c->root;
    h->ntarget = 0;
    h->hd.active = 0;
    memset(h->var, 0, sizeof h->var); memset(h->fvar, 0, sizeof h->fvar);
    h->keyctrl = pi_(c, ct, "keyctrl", 0, 0);
    h->ownpal = pi_(c, ct, "ownpal", 0, 0);
    h->life = h->lifemax = c->d->life;
    h->hitpause = 0; h->bind_time = 0;
    h->ai.on = 0;
    memset(&h->palfx, 0, sizeof h->palfx);
    h->pausemovetime = pi_(c, ct, "pausemovetime", 0, 0);
    h->supermovetime = pi_(c, ct, "supermovetime", 0, 0);
    pos_by_type(c, praw(ct, "postype"), pd_(c, ct, "pos", 0, 0), pd_(c, ct, "pos", 1, 0), &x, &y, &fac);
    h->x = x; h->y = y;
    h->facing = fac * (pi_(c, ct, "facing", 0, 1) < 0 ? -1 : 1);
    h->vx = h->vy = 0;
    h->sdef = c->d; h->adef = c->d;
    h->stateno = 0;   /* a new helper's PrevStateNo is 0 ("!PrevStateNo": just made) */
    h->statetype = 'S'; h->movetype = 'I'; h->physics = 'N';
    h->ctrl = 0;
    c->w->c[c->w->nc++] = h;
    change_state(h, pi_(c, ct, "stateno", 0, 0), -1, -1, NULL);
    return h;
}

/* ---- controllers -------------------------------------------------------------------------------------------------- */

static void var_assign(MugenChar *c, const MCtrl *ct, int add)
{
    int i;
    for (i = 0; i < ct->nparams; i++) {
        const char *k = ct->p[i].key;
        int fl = 0, sys = 0, idx;
        const char *q;
        if (!strncasecmp(k, "sysfvar(", 8)) { sys = 1; fl = 1; q = k + 8; }
        else if (!strncasecmp(k, "sysvar(", 7)) { sys = 1; q = k + 7; }
        else if (!strncasecmp(k, "fvar(", 5)) { fl = 1; q = k + 5; }
        else if (!strncasecmp(k, "var(", 4)) q = k + 4;
        else continue;
        idx = atoi(q);
        {
            MNode **ex = mparam_ex(&ct->p[i]);
            double v = ct->p[i].nex ? evd(c, ex[0], 0) : 0;
            if (sys && fl) { if (idx >= 0 && idx < 5) c->sysfvar[idx] = add ? c->sysfvar[idx] + v : v; }
            else if (sys) { if (idx >= 0 && idx < 5) c->sysvar[idx] = add ? c->sysvar[idx] + (int)v : (int)v; }
            else if (fl) { if (idx >= 0 && idx < 40) c->fvar[idx] = add ? c->fvar[idx] + v : v; }
            else if (idx >= 0 && idx < 60) c->var[idx] = add ? c->var[idx] + (int)v : (int)v;
        }
        return;
    }
    if (has(ct, "v")) {
        int idx = pi_(c, ct, "v", 0, 0), v = pi_(c, ct, "value", 0, 0);
        if (idx >= 0 && idx < 60) c->var[idx] = add ? c->var[idx] + v : v;
    } else if (has(ct, "fv")) {
        int idx = pi_(c, ct, "fv", 0, 0);
        double v = pd_(c, ct, "value", 0, 0);
        if (idx >= 0 && idx < 40) c->fvar[idx] = add ? c->fvar[idx] + v : v;
    }
}

static int attr_st_bits(const char *s)
{
    int b = 0;
    for (; s && *s && *s != ','; s++) { if ((*s | 32) == 's') b |= 1; if ((*s | 32) == 'c') b |= 2; if ((*s | 32) == 'a') b |= 4; }
    return b;
}

static int attr_class_bits(const char *s)
{
    int b = 0;
    const char *p = s ? strchr(s, ',') : NULL;
    if (!p) return 0x7F;
    while (p && *p) {
        char x, y;
        p++;
        while (*p == ' ') p++;
        x = (char)(p[0] | 32); y = p[0] ? (char)(p[1] | 32) : 0;
        b |= (x == 'n' ? 1 : x == 's' ? 2 : x == 'h' ? 4 : x == 'a' ? 7 : 0) * (y == 'a' ? 1 : y == 't' ? 8 : y == 'p' ? 64 : 0);
        p = strchr(p, ',');
    }
    return b;
}

static void target_each(MugenChar *c, const MCtrl *ct, void (*fn)(MugenChar *c, const MCtrl *ct, MugenChar *t, int other))
{
    int id = pi_(c, ct, "id", 0, -1), i;
    for (i = 0; i < c->ntarget; i++) {
        if (id >= 0 && c->target[i].hitid != id) continue;
        if (c->target[i].is_other) fn(c, ct, NULL, c->target[i].who);
        else { MugenChar *t = find_id(c->w, c->target[i].who); if (t) fn(c, ct, t, -1); }
    }
}

static void t_bind(MugenChar *c, const MCtrl *ct, MugenChar *t, int o)
{
    double x = c->x + pd_(c, ct, "pos", 0, 0) * c->facing, y = c->y + pd_(c, ct, "pos", 1, 0);
    if (t) { t->bind_time = pi_(c, ct, "time", 0, 1); t->bind_to = c->id; t->bind_kind = 4; t->bind_x = pd_(c, ct, "pos", 0, 0); t->bind_y = pd_(c, ct, "pos", 1, 0); t->x = x; t->y = y; }
    else if (c->w->host.target_op) c->w->host.target_op(c->w->host.user, o, MUGEN_OP_BIND, x, y, c);
}
static void t_state(MugenChar *c, const MCtrl *ct, MugenChar *t, int o)
{
    int no = pi_(c, ct, "value", 0, 0);
    if (t) change_state(t, no, -1, -1, c->d);
    else if (c->w->host.target_op) c->w->host.target_op(c->w->host.user, o, MUGEN_OP_STATE, no, 0, c);
}
static void t_life(MugenChar *c, const MCtrl *ct, MugenChar *t, int o)
{
    int v = pi_(c, ct, "value", 0, 0), kill = pi_(c, ct, "kill", 0, 1), abs_ = pi_(c, ct, "absolute", 0, 0);
    if (t) {
        if (!abs_ && v < 0) v = (int)(v * c->attack_mul / t->defence_mul * 100 / (t->d->defence ? t->d->defence : 100));
        t->life += v;
        if (t->life < 1 && !kill) t->life = 1;
        if (t->life < 0) t->life = 0;
        if (t->life > t->lifemax) t->life = t->lifemax;
    } else if (c->w->host.target_op) c->w->host.target_op(c->w->host.user, o, MUGEN_OP_LIFEADD, v, kill, c);
}
static void t_velset(MugenChar *c, const MCtrl *ct, MugenChar *t, int o)
{
    if (t) { if (has(ct, "x")) t->vx = pd_(c, ct, "x", 0, 0); if (has(ct, "y")) t->vy = pd_(c, ct, "y", 0, 0); }
    else if (c->w->host.target_op) c->w->host.target_op(c->w->host.user, o, MUGEN_OP_VELSET, pd_(c, ct, "x", 0, 0) * c->facing, pd_(c, ct, "y", 0, 0), c);
}
static void t_veladd(MugenChar *c, const MCtrl *ct, MugenChar *t, int o)
{
    if (t) { t->vx += pd_(c, ct, "x", 0, 0); t->vy += pd_(c, ct, "y", 0, 0); }
    else if (c->w->host.target_op) c->w->host.target_op(c->w->host.user, o, MUGEN_OP_VELADD, pd_(c, ct, "x", 0, 0) * c->facing, pd_(c, ct, "y", 0, 0), c);
}
static void t_facing(MugenChar *c, const MCtrl *ct, MugenChar *t, int o)
{
    int v = pi_(c, ct, "value", 0, 1);
    if (t) t->facing = v > 0 ? c->facing : -c->facing;
    else if (c->w->host.target_op) c->w->host.target_op(c->w->host.user, o, MUGEN_OP_FACING, v > 0 ? c->facing : -c->facing, 0, c);
}
static void t_power(MugenChar *c, const MCtrl *ct, MugenChar *t, int o)
{
    (void)o;
    if (t) { t->root->power += pi_(c, ct, "value", 0, 0); if (t->root->power < 0) t->root->power = 0; }
}

static void palfx_set(MPalFX *p, MugenChar *c, const MCtrl *ct)
{
    int k;
    memset(p, 0, sizeof *p);
    p->time = pi_(c, ct, "time", 0, 0);
    for (k = 0; k < 3; k++) {
        p->add[k] = pd_(c, ct, "add", k, 0);
        p->mul[k] = pd_(c, ct, "mul", k, 256);
        p->sinadd[k] = pd_(c, ct, "sinadd", k, 0);
    }
    p->sintime = pi_(c, ct, "sinadd", 3, 0);
    p->color = pd_(c, ct, "color", 0, 256);
    p->invert = pi_(c, ct, "invertall", 0, 0);
    p->t = 0;
}

static void run_ctrl(MugenChar *c, const MCtrl *ct)
{
    MugenWorld *w = c->w;
    switch (ct->type) {
    case C_NULL: case C_IGNORED: case C_ENVCOLOR: case C_OFFSET: case C_SNDPAN: case C_ATTACKDIST: break;
    case C_CHANGESTATE:
        change_state(c, pi_(c, ct, "value", 0, c->stateno), has(ct, "ctrl") ? pi_(c, ct, "ctrl", 0, 0) != 0 : -1,
                     has(ct, "anim") ? pi_(c, ct, "anim", 0, 0) : -1, NULL);
        break;
    case C_SELFSTATE:
        c->sdef = c->d;
        change_state(c, pi_(c, ct, "value", 0, c->stateno), has(ct, "ctrl") ? pi_(c, ct, "ctrl", 0, 0) != 0 : -1,
                     has(ct, "anim") ? pi_(c, ct, "anim", 0, 0) : -1, c->d);
        break;
    case C_CHANGEANIM:
        set_anim(c, pi_(c, ct, "value", 0, 0), pi_(c, ct, "elem", 0, 0), c->adef != c->d && c->sdef != c->d ? c->adef : NULL);
        break;
    case C_CHANGEANIM2:
        set_anim(c, pi_(c, ct, "value", 0, 0), pi_(c, ct, "elem", 0, 0), c->sdef);
        break;
    case C_PLAYSND:
    {   /* volume: the old offset (-255 silent .. 255 twice as loud); volumescale: MUGEN 1.0's percent */
        int vol = pi_(c, ct, "volume", 0, 0), scale = pi_(c, ct, "volumescale", 0, 100);
        int pct = scale * (255 + (vol < -255 ? -255 : vol > 255 ? 255 : vol)) / 255;
        play_sound(c, pprefix(ct, "value") != 'F', pi_(c, ct, "value", 0, -1), pi_(c, ct, "value", 1, 0),
                   pi_(c, ct, "channel", 0, -1), pct < 0 ? 0 : pct > 400 ? 400 : pct);
    }
        break;
    case C_STOPSND: break;
    case C_HITDEF:
        hitdef_read(c, ct);
        break;
    case C_VELSET:
        if (has(ct, "x")) c->vx = pd_(c, ct, "x", 0, 0);
        if (has(ct, "y")) c->vy = pd_(c, ct, "y", 0, 0);
        break;
    case C_VELADD:
        c->vx += pd_(c, ct, "x", 0, 0); c->vy += pd_(c, ct, "y", 0, 0);
        break;
    case C_VELMUL:
        if (has(ct, "x")) c->vx *= pd_(c, ct, "x", 0, 1);
        if (has(ct, "y")) c->vy *= pd_(c, ct, "y", 0, 1);
        break;
    case C_POSSET:
        if (has(ct, "x")) c->x = (w->host.screen_left + w->host.screen_right) / 2 + pd_(c, ct, "x", 0, 0);
        if (has(ct, "y")) c->y = pd_(c, ct, "y", 0, 0);
        break;
    case C_POSADD:
        c->x += pd_(c, ct, "x", 0, 0) * c->facing; c->y += pd_(c, ct, "y", 0, 0);
        break;
    case C_POSFREEZE: { int v = pi_(c, ct, "value", 0, 1); c->posfreeze_x = c->posfreeze_y = v; break; }
    case C_CTRLSET: c->ctrl = pi_(c, ct, "value", 0, 0) != 0; break;
    case C_VARSET: var_assign(c, ct, 0); break;
    case C_VARADD: var_assign(c, ct, 1); break;
    case C_PARENTVARSET: if (c->parent) { MugenChar *p = c->parent; MugenChar tmp = *c; (void)tmp; var_assign(p, ct, 0); } break;
    case C_PARENTVARADD: if (c->parent) var_assign(c->parent, ct, 1); break;
    case C_VARRANDOM: {
        int idx = pi_(c, ct, "v", 0, 0), lo = pi_(c, ct, "range", 0, 0), hi = pi_(c, ct, "range", 1, 1000);
        if (!mctrl_param(ct, "range") || !pex(ct, "range", 1)) { hi = lo; lo = 0; }
        if (idx >= 0 && idx < 60) c->var[idx] = lo + rnd(w, hi - lo + 1);
        break;
    }
    case C_VARRANGESET: {
        int first = pi_(c, ct, "first", 0, 0), last = pi_(c, ct, "last", 0, 59), i;
        if (has(ct, "fvalue")) { double v = pd_(c, ct, "fvalue", 0, 0); for (i = first; i <= last && i < 40; i++) if (i >= 0) c->fvar[i] = v; }
        else { int v = pi_(c, ct, "value", 0, 0); for (i = first; i <= last && i < 60; i++) if (i >= 0) c->var[i] = v; }
        break;
    }
    case C_TURN: c->facing = -c->facing; break;
    case C_EXPLOD: do_explod(c, ct); break;
    case C_REMOVEEXPLOD: {
        int id = pi_(c, ct, "id", 0, -1), i;
        for (i = 0; i < MUGEN_MAXEXPLOD; i++) if (w->ex[i].used && w->ex[i].owner == c && (id < 0 || w->ex[i].id == id)) w->ex[i].used = 0;
        break;
    }
    case C_MODIFYEXPLOD: {
        int id = pi_(c, ct, "id", 0, -1), i;
        for (i = 0; i < MUGEN_MAXEXPLOD; i++) {
            MExplod *e = &w->ex[i];
            if (!e->used || e->owner != c || (id >= 0 && e->id != id)) continue;
            if (has(ct, "pos")) { double x, y; int f; pos_by_type(c, praw(ct, "postype"), pd_(c, ct, "pos", 0, 0), pd_(c, ct, "pos", 1, 0), &x, &y, &f); e->x = x; e->y = y; e->bind_x = x - c->x; e->bind_y = y - c->y; }
            if (has(ct, "vel")) { e->vx = pd_(c, ct, "vel", 0, 0) * e->facing; e->vy = pd_(c, ct, "vel", 1, 0); }
            if (has(ct, "removetime")) e->removetime = e->time + pi_(c, ct, "removetime", 0, -2);
            if (has(ct, "scale")) { e->xscale = pd_(c, ct, "scale", 0, 1); e->yscale = pd_(c, ct, "scale", 1, 1); }
            if (has(ct, "bindtime")) e->bindtime = pi_(c, ct, "bindtime", 0, 0);
        }
        break;
    }
    case C_HELPER: do_helper(c, ct); break;
    case C_DESTROYSELF: if (c->is_helper) c->destroyed = 1; break;
    case C_AFTERIMAGE: {
        MAfterImage *a = &c->ai;
        int k;
        memset(a, 0, sizeof *a);
        a->on = 1;
        a->time = pi_(c, ct, "time", 0, 1);
        a->length = pi_(c, ct, "length", 0, 20);
        if (a->length > 64) a->length = 64;
        a->timegap = pi_(c, ct, "timegap", 0, 1);
        a->framegap = pi_(c, ct, "framegap", 0, 4);
        for (k = 0; k < 3; k++) {
            a->palbright[k] = pd_(c, ct, "palbright", k, 30);
            a->palcontrast[k] = pd_(c, ct, "palcontrast", k, 120);
            a->paladd[k] = pd_(c, ct, "paladd", k, 10);
            a->palmul[k] = pd_(c, ct, "palmul", k, 0.65);
        }
        a->trans = 1;
        { const char *t = praw(ct, "trans"); if (t && word_is(t, "none")) a->trans = 0; }
        break;
    }
    case C_AFTERIMAGETIME: if (pi_(c, ct, "time", 0, pi_(c, ct, "value", 0, 0)) <= 0) c->ai.on = 0; else { c->ai.time = pi_(c, ct, "time", 0, pi_(c, ct, "value", 0, 0)); c->ai.on = 1; } break;
    case C_PALFX: palfx_set(&c->palfx, c, ct); break;
    case C_REMAPPAL: {   /* source = group, item; dest = group, item: palettes of its own SFF (v2: numbered ones) */
        int sg = pi_(c, ct, "source", 0, -1), si = pi_(c, ct, "source", 1, 0);
        int dg = pi_(c, ct, "dest", 0, -1), di = pi_(c, ct, "dest", 1, 0), k;
        int from = mugen_sff_palette(&c->d->sff, sg, si), to = mugen_sff_palette(&c->d->sff, dg, di);
        if (from < 0) break;
        for (k = 0; k < c->nremap && c->remap[k][0] != from; k++) {}
        if (to < 0 || to == from) { if (k < c->nremap) c->remap[k][0] = c->remap[--c->nremap][0], c->remap[k][1] = c->remap[c->nremap][1]; break; }
        if (k == c->nremap) { if (k == 4) break; c->nremap++; }
        c->remap[k][0] = from; c->remap[k][1] = to;
        break;
    }
    case C_ALLPALFX: { int i; for (i = 0; i < w->nc; i++) palfx_set(&w->c[i]->palfx, c, ct); break; }
    case C_BGPALFX: break;
    case C_ENVSHAKE: if (w->host.shake) w->host.shake(w->host.user, pi_(c, ct, "time", 0, 0), pd_(c, ct, "ampl", 0, -4)); break;
    case C_ASSERTSPECIAL: {
        static const struct { const char *n; uint32_t b; } k[] = {
            { "invisible", SP_INVISIBLE }, { "nowalk", SP_NOWALK }, { "noautoturn", SP_NOAUTOTURN },
            { "nostandguard", SP_NOSTANDGUARD }, { "nocrouchguard", SP_NOCROUCHGUARD }, { "noairguard", SP_NOAIRGUARD },
            { "unguardable", SP_UNGUARDABLE }, { "noshadow", SP_NOSHADOW }, { "intro", SP_INTRO },
            { "roundnotover", SP_ROUNDNOTOVER }, { "nojugglecheck", SP_NOJUGGLECHECK },
        };
        static const char *const keys[] = { "flag", "flag2", "flag3" };
        int i, j;
        for (i = 0; i < 3; i++) {
            const char *v = praw(ct, keys[i]);
            if (!v) continue;
            while (*v == ' ') v++;
            for (j = 0; j < (int)(sizeof k / sizeof k[0]); j++) if (!strncasecmp(v, k[j].n, strlen(k[j].n))) c->special |= k[j].b;
        }
        break;
    }
    case C_NOTHITBY: case C_HITBY: {
        int slot = has(ct, "value2") ? 1 : 0;
        const char *v = praw(ct, slot ? "value2" : "value");
        MHitBy *b = &c->hitby[slot];
        b->time = pi_(c, ct, "time", 0, 1);
        b->attr_st = attr_st_bits(v);
        b->attr_class = attr_class_bits(v);
        b->is_hitby = ct->type == C_HITBY;
        break;
    }
    case C_TARGETBIND: target_each(c, ct, t_bind); break;
    case C_TARGETSTATE: target_each(c, ct, t_state); break;
    case C_TARGETLIFEADD: target_each(c, ct, t_life); break;
    case C_TARGETVELSET: target_each(c, ct, t_velset); break;
    case C_TARGETVELADD: target_each(c, ct, t_veladd); break;
    case C_TARGETFACING: target_each(c, ct, t_facing); break;
    case C_TARGETPOWERADD: target_each(c, ct, t_power); break;
    case C_TARGETDROP: {
        int keep = pi_(c, ct, "keepone", 0, 1), ex = pi_(c, ct, "excludeid", 0, -1), i, n = 0;
        for (i = 0; i < c->ntarget; i++) if (ex < 0 || c->target[i].hitid == ex) c->target[n++] = c->target[i];
        if (keep && n > 1) n = 1;
        c->ntarget = n;
        break;
    }
    case C_BINDTOTARGET: {
        int i, id = pi_(c, ct, "id", 0, -1);
        for (i = 0; i < c->ntarget; i++) if (id < 0 || c->target[i].hitid == id) {
            c->bind_time = pi_(c, ct, "time", 0, 1); c->bind_kind = 1; c->bind_to = c->target[i].who;
            c->bind_x = pd_(c, ct, "pos", 0, 0); c->bind_y = pd_(c, ct, "pos", 1, 0);
            if (c->target[i].is_other) c->bind_kind = 5;
            break;
        }
        break;
    }
    case C_BINDTOROOT: case C_BINDTOPARENT:
        c->bind_time = pi_(c, ct, "time", 0, 1); c->bind_kind = ct->type == C_BINDTOROOT ? 2 : 3;
        c->bind_x = pd_(c, ct, "pos", 0, 0); c->bind_y = pd_(c, ct, "pos", 1, 0); c->bind_facing = pi_(c, ct, "facing", 0, 0);
        break;
    case C_LIFEADD: {
        int v = pi_(c, ct, "value", 0, 0), kill = pi_(c, ct, "kill", 0, 1);
        c->life += v;
        if (c->life < 1 && !kill) c->life = 1;
        if (c->life < 0) c->life = 0;
        if (c->life > c->lifemax) c->life = c->lifemax;
        break;
    }
    case C_LIFESET: c->life = pi_(c, ct, "value", 0, c->life); if (c->life > c->lifemax) c->life = c->lifemax; if (c->life < 0) c->life = 0; break;
    case C_POWERADD: c->root->power += pi_(c, ct, "value", 0, 0); if (c->root->power > c->root->powermax) c->root->power = c->root->powermax; if (c->root->power < 0) c->root->power = 0; break;
    case C_POWERSET: c->root->power = pi_(c, ct, "value", 0, 0); if (c->root->power > c->root->powermax) c->root->power = c->root->powermax; if (c->root->power < 0) c->root->power = 0; break;
    case C_SUPERPAUSE: case C_PAUSE: {
        int t = pi_(c, ct, "time", 0, 30);
        w->pause_time = t;
        w->pause_super = ct->type == C_SUPERPAUSE;
        w->pause_who = c;
        c->supermovetime = pi_(c, ct, "movetime", 0, 0);
        c->pausemovetime = c->supermovetime;
        w->pause_darken = ct->type == C_SUPERPAUSE ? pi_(c, ct, "darken", 0, 1) : 0;
        if (ct->type == C_SUPERPAUSE) {
            if (has(ct, "poweradd")) { c->root->power += pi_(c, ct, "poweradd", 0, 0); if (c->root->power > c->root->powermax) c->root->power = c->root->powermax; if (c->root->power < 0) c->root->power = 0; }
            if (has(ct, "sound")) play_sound(c, pprefix(ct, "sound") == 'S', pi_(c, ct, "sound", 0, -1), pi_(c, ct, "sound", 1, 0), -1, 100);
            if (has(ct, "anim")) spark(c, pprefix(ct, "anim") == 'S', pi_(c, ct, "anim", 0, -1), c->x + pd_(c, ct, "pos", 0, 0) * c->facing, c->y + pd_(c, ct, "pos", 1, 0));
        }
        /* the host: darken 1 as asked, 2 a SuperPause that does not (a super all the same), 0 a Pause */
        if (w->host.pause) w->host.pause(w->host.user, t, c, w->pause_darken ? 1 : w->pause_super ? 2 : 0);
        break;
    }
    case C_SCREENBOUND:
        c->screenbound = pi_(c, ct, "value", 0, 0);
        c->screenbound_movecamera_x = pi_(c, ct, "movecamera", 0, 0);
        c->screenbound_movecamera_y = pi_(c, ct, "movecamera", 1, 0);
        break;
    case C_MAKEDUST: case C_GAMEMAKEANIM: break;
    case C_GRAVITY: c->vy += c->d->yaccel; break;
    case C_HITVELSET:
        if (pi_(c, ct, "x", 0, 1)) c->vx = c->gh.xvel;
        if (pi_(c, ct, "y", 0, 1)) c->vy = c->gh.yvel;
        break;
    case C_HITFALLVEL: if (c->gh.fall) { c->vx = c->gh.fall_xvel; c->vy = c->gh.fall_yvel; } break;
    case C_HITFALLDAMAGE: if (c->gh.fall) { c->life -= c->gh.fall_damage; if (c->life < 0) c->life = 0; c->gh.fall_damage = 0; } break;
    case C_HITFALLSET:
        if (has(ct, "value")) { int v = pi_(c, ct, "value", 0, -1); if (v >= 0) c->gh.fall = v; }
        if (has(ct, "xvel")) c->gh.fall_xvel = pd_(c, ct, "xvel", 0, 0);
        if (has(ct, "yvel")) c->gh.fall_yvel = pd_(c, ct, "yvel", 0, 0);
        break;
    case C_FALLENVSHAKE: if (c->gh.fall_envshake_time && w->host.shake) { w->host.shake(w->host.user, c->gh.fall_envshake_time, c->gh.fall_envshake_ampl); c->gh.fall_envshake_time = 0; } break;
    case C_SPRPRIORITY: c->sprpriority = pi_(c, ct, "value", 0, 0); break;
    case C_WIDTH:
        c->width_set = 1;
        c->width_front = pd_(c, ct, "value", 0, pd_(c, ct, "edge", 0, 0));
        c->width_back = pd_(c, ct, "value", 1, pd_(c, ct, "edge", 1, 0));
        break;
    case C_ANGLEDRAW: c->angledraw = 1; if (has(ct, "value")) c->angle = pd_(c, ct, "value", 0, c->angle);
        if (has(ct, "scale")) { c->xscale_draw = pd_(c, ct, "scale", 0, 1); c->yscale_draw = pd_(c, ct, "scale", 1, 1); } break;
    case C_ANGLESET: c->angle = pd_(c, ct, "value", 0, 0); break;
    case C_ANGLEADD: c->angle += pd_(c, ct, "value", 0, 0); break;
    case C_ANGLEMUL: c->angle *= pd_(c, ct, "value", 0, 1); break;
    case C_STATETYPESET: {
        const char *v;
        if ((v = praw(ct, "statetype"))) { while (*v == ' ') v++; c->statetype = (char)(*v & ~32); }
        if ((v = praw(ct, "movetype"))) { while (*v == ' ') v++; c->movetype = (char)(*v & ~32); }
        if ((v = praw(ct, "physics"))) { while (*v == ' ') v++; c->physics = (char)(*v & ~32); }
        break;
    }
    case C_MOVEHITRESET: c->movecontact = c->movehit = c->moveguarded = 0; break;
    case C_HITADD: c->hitcount += pi_(c, ct, "value", 0, 0); break;
    case C_TRANS: {
        const char *t = praw(ct, "trans");
        c->trans = 0; c->alpha_src = 256; c->alpha_dst = 256;
        if (t) {
            if (word_is(t, "addalpha")) { c->trans = 3; c->alpha_src = pi_(c, ct, "alpha", 0, 256); c->alpha_dst = pi_(c, ct, "alpha", 1, 0); }
            else if (word_is(t, "add1")) { c->trans = 3; c->alpha_src = 256; c->alpha_dst = 128; }
            else if (word_is(t, "add")) c->trans = 1;
            else if (word_is(t, "sub")) c->trans = 2;
        }
        break;
    }
    case C_PLAYERPUSH: c->playerpush = pi_(c, ct, "value", 0, 1); break;
    case C_ATTACKMULSET: c->attack_mul = pd_(c, ct, "value", 0, 1); break;
    case C_DEFENCEMULSET: c->defence_mul = pd_(c, ct, "value", 0, 1); if (c->defence_mul <= 0) c->defence_mul = 1; break;
    case C_PROJECTILE: case C_REVERSALDEF: case C_HITOVERRIDE:
        MLOG("[MUGEN] %s: controller %d not done yet (%s:%d)\n", c->d->name, ct->type, ct->file, ct->line);
        break;
    }
}

/* Run one state's controllers. A state change runs the new state at once (at most a few times a tick). */
static void run_state(MugenChar *c, const MStatedef *sd, int depth)
{
    int k;
    if (!sd) return;
    for (k = 0; k < sd->n; k++) {
        const MCtrl *ct = &sd->c[k];
        int persist;
        if (c->destroyed) return;
        if (c->hitpause > 0 && !(ct->ignorehitpause && evi(c, ct->ignorehitpause, 0))) continue;
        if (!triggers_ok(c, ct)) continue;
        persist = ct->persistent ? evi(c, ct->persistent, 1) : 1;
        if (persist == 0) { if (c->persist[ct->index]) continue; c->persist[ct->index] = 1; }
        else if (persist > 1) {
            if (c->persist[ct->index]) { c->persist[ct->index]--; continue; }
            c->persist[ct->index] = (uint8_t)(persist - 1);
        }
        c->change_pending = 0;
        run_ctrl(c, ct);
        if (c->change_pending && (ct->type == C_CHANGESTATE || ct->type == C_SELFSTATE)) {
            /* a state change within its own state: the new state runs from its start (not for -1/-2/-3) */
            if (sd->no >= 0 && depth < 8) run_state(c, c->sd, depth + 1);
            return;
        }
        if (c->change_pending && sd->no < 0) {
            /* changed from -1: the new state runs this tick, after the special states */
            return;
        }
    }
}

/* The engine's statedef 5900 at a character's start (MUGEN goes through it every round): here only its settings,
 * the variables and palette remaps it sets (the character's options, as its chain combos), not its state changes (an
 * intro, played on its own) or the helpers it may make (a palette selector). */
void mugen_char_init_vars(MugenChar *c)
{
    const MStatedef *sd = mdef_state(c->d, 5900);
    int k;
    if (!sd) return;
    for (k = 0; k < sd->n; k++) {
        const MCtrl *ct = &sd->c[k];
        if (ct->type != C_VARSET && ct->type != C_VARADD && ct->type != C_VARRANGESET && ct->type != C_REMAPPAL) continue;
        if (!triggers_ok(c, ct)) continue;
        run_ctrl(c, ct);
    }
}

/* ---- the engine's own moves -------------------------------------------------------------------------------------- */

static void auto_moves(MugenChar *c)
{
    uint32_t r = hist_at(c, 0), pr = hist_at(c, 1);
    MugenOther p2;
    int has_p2 = p2view(c, &p2, NULL);
    if (!c->ctrl || c->is_helper || c->hitpause > 0) return;
    /* turn to the opponent */
    if (has_p2 && !(c->special & SP_NOAUTOTURN) && (p2.x - c->x) * c->facing < -1 &&
        (c->stateno == 0 || c->stateno == 11 || c->stateno == 20 || c->stateno == 52)) {
        c->facing = -c->facing;
        if (c->stateno == 11) { if (anim_of(c->d, 6)) set_anim(c, 6, 0, NULL); }
        else if (c->stateno != 52 && anim_of(c->d, 5)) set_anim(c, 5, 0, NULL);
        r = rel_input(c, c->root->in_now);
        c->hist[c->hpos] = r;
    }
    if (c->statetype == 'A') {
        if ((r & 4) && in_guard_dist(c) && c->stateno != 120 && c->stateno < 130) { change_state(c, 120, 0, -1, NULL); return; }
        if ((r & 1) && !(pr & 1) && c->airjumps < c->d->airjump_num && c->y < -c->d->airjump_height && c->stateno == 50) {
            c->airjumps++;
            change_state(c, 45, 0, -1, NULL);
        }
        return;
    }
    c->airjumps = 0;
    if ((r & 4) && in_guard_dist(c) && (c->stateno == 0 || c->stateno == 11 || c->stateno == 20 || c->stateno == 10 || c->stateno == 12)) {
        change_state(c, 120, 0, -1, NULL);
        return;
    }
    if (r & 1) { if (c->stateno != 40) change_state(c, 40, 0, -1, NULL); return; }
    if (r & 2) {
        if (c->statetype == 'S' && c->stateno != 10 && c->stateno != 11) change_state(c, 10, -1, -1, NULL);
        return;
    }
    if (c->stateno == 11) { change_state(c, 12, -1, -1, NULL); return; }
    if ((r & 12) && !(c->special & SP_NOWALK)) { if (c->stateno == 0) change_state(c, 20, -1, -1, NULL); return; }
    if (c->stateno == 20) change_state(c, 0, -1, -1, NULL);
}

/* ---- physics ---------------------------------------------------------------------------------------------------- */

static void physics(MugenChar *c)
{
    if (c->bind_time) {
        MugenChar *t = NULL;
        if (c->bind_kind == 2) t = c->root;
        else if (c->bind_kind == 3) t = c->parent;
        else if (c->bind_kind == 1 || c->bind_kind == 4) t = find_id(c->w, c->bind_to);
        if (c->bind_kind == 5 && c->bind_to >= 0 && c->bind_to < c->w->nother) {
            c->x = c->w->other[c->bind_to].x + c->bind_x * c->w->other[c->bind_to].facing;
            c->y = c->w->other[c->bind_to].y + c->bind_y;
        } else if (t && c->bind_kind != 4) {
            c->x = t->x + c->bind_x * t->facing; c->y = t->y + c->bind_y;
            if (c->bind_facing) c->facing = c->bind_facing > 0 ? t->facing : -t->facing;
        } else if (t && c->bind_kind == 4) {   /* TargetBind: held by the binder */
            c->x = t->x + c->bind_x * t->facing; c->y = t->y + c->bind_y;
        }
        if (c->bind_time > 0) c->bind_time--;
        return;
    }
    if (!c->posfreeze_x) c->x += c->vx * c->facing;
    if (!c->posfreeze_y) c->y += c->vy;
    switch (c->physics) {
    case 'S': c->vx *= c->d->stand_friction; if (fabs(c->vx) < 0.05) c->vx = 0; break;
    case 'C': c->vx *= c->d->crouch_friction; if (fabs(c->vx) < 0.05) c->vx = 0; break;
    case 'A':
        c->vy += c->d->yaccel;
        if (c->y >= 0 && c->vy > 0 && c->movetype != 'H') {
            c->y = 0;
            change_state(c, 52, -1, -1, c->d);
        }
        break;
    }
    if (c->physics != 'A' && c->physics != 'N' && c->y > 0) c->y = 0;
}

static void bounds(MugenChar *c)
{
    const MugenHost *h = &c->w->host;
    double back = c->statetype == 'A' ? c->d->air_back : c->d->ground_back;
    double front = c->statetype == 'A' ? c->d->air_front : c->d->ground_front;
    double l = h->stage_left + (c->facing > 0 ? back : front), r = h->stage_right - (c->facing > 0 ? front : back);
    if (c->is_helper) return;
    if (c->screenbound) {
        if (h->screen_left + back > l) l = h->screen_left + (c->facing > 0 ? back : front);
        if (h->screen_right - front < r) r = h->screen_right - (c->facing > 0 ? front : back);
    }
    if (c->x < l) c->x = l;
    if (c->x > r) c->x = r;
}

static void push(MugenWorld *w)
{
    int i, j;
    for (i = 0; i < w->nc; i++) {
        MugenChar *a = w->c[i];
        if (!alive_char(a) || a->is_helper || !a->playerpush) continue;
        for (j = i + 1; j < w->nc; j++) {
            MugenChar *b = w->c[j];
            double wa, wb, dx, need;
            if (!alive_char(b) || b->is_helper || !b->playerpush || b->side == a->side) continue;
            if (a->y < b->y - b->d->height || b->y < a->y - a->d->height) continue;
            wa = a->d->ground_front; wb = b->d->ground_front;
            dx = b->x - a->x;
            need = wa + wb;
            if (fabs(dx) < need) {
                double over = (need - fabs(dx)) / 2, s = dx >= 0 ? 1 : -1;
                a->x -= over * s; b->x += over * s;
            }
        }
        for (j = 0; j < w->nother; j++) {
            const MugenOther *o = &w->other[j];
            double dx, need;
            if (w->other_side[j] == a->side || !o->alive) continue;
            if (a->y < o->y + o->body.y1 || o->y < a->y - a->d->height) continue;
            dx = o->x - a->x;
            need = a->d->ground_front + (o->body.x2 - o->body.x1) / 2.0;
            if (fabs(dx) < need) a->x -= (need - fabs(dx)) * (dx >= 0 ? 1 : -1);
        }
    }
}

/* ---- the tick ----------------------------------------------------------------------------------------------------- */

static void char_tick(MugenChar *c)
{
    MugenWorld *w = c->w;
    const MStatedef *sd;
    int frozen = w->pause_time > 0 && w->pause_who != c && c->supermovetime <= 0 && c->pausemovetime <= 0;
    if (c->destroyed) return;
    if (frozen) return;
    if (w->pause_time > 0 && w->pause_who != c) { if (c->supermovetime > 0) c->supermovetime--; if (c->pausemovetime > 0) c->pausemovetime--; }
    c->special = 0;
    c->posfreeze_x = c->posfreeze_y = 0;
    if (c->angledraw) c->angledraw = 0;
    commands_tick(c);
    c->anim_changed = 0;
    if (c->hitpause > 0) {
        /* only what ignores the hit pause runs */
        if (!c->is_helper && (sd = mdef_state(c->d, -2))) run_state(c, sd, 0);
        if (!c->is_helper && c->keyctrl && (sd = mdef_state(c->d, -1))) run_state(c, sd, 0);
        run_state(c, c->sd, 0);
        c->hitpause--;
        return;
    }
    if (!c->is_helper) {
        if ((sd = mdef_state(c->d, -3))) run_state(c, sd, 0);
        if ((sd = mdef_state(c->d, -2))) run_state(c, sd, 0);
        if (c->keyctrl && (sd = mdef_state(c->d, -1))) run_state(c, sd, 0);
    }
    auto_moves(c);
    /* lying down: the engine gets it up after data.liedown.time */
    if (c->stateno == 5110 && c->life > 0 && c->time >= c->d->liedown_time && !c->is_helper) change_state(c, 5120, -1, -1, c->d);
    run_state(c, c->sd, 0);
    if (c->destroyed) return;
    physics(c);
    bounds(c);
    if (!c->anim_changed || c->time > 0) anim_tick(c);
    c->time++;
    if (c->hitover_time > 0) c->hitover_time--;
    if (c->movecontact) c->movecontact++;
    if (c->movehit) c->movehit++;
    if (c->moveguarded) c->moveguarded++;
    { int i; for (i = 0; i < 2; i++) if (c->hitby[i].time > 0) c->hitby[i].time--; }
    if (c->palfx.time > 0) { c->palfx.t++; if (c->palfx.t >= c->palfx.time) memset(&c->palfx, 0, sizeof c->palfx); }
    else if (c->palfx.time < 0) c->palfx.t++;
    if (c->ai.on) {
        MAfterImage *a = &c->ai;
        const MugenFrame *f = frame_of(c);
        if (a->ticks++ % (a->timegap > 0 ? a->timegap : 1) == 0 && f) {
            const MugenSprite *s = mugen_sff_find(&c->adef->sff, f->group, f->image);
            a->head = (a->head + 1) % 64;
            a->f[a->head].spr = s; a->f[a->head].x = c->x + f->x * c->facing; a->f[a->head].y = c->y + f->y;
            a->f[a->head].flip = f->flip; a->f[a->head].facing = c->facing; a->f[a->head].angle = c->angle;
            if (a->n < a->length) a->n++;
        }
        if (a->time > 0 && --a->time == 0) a->on = 0;
    }
}

void mugen_world_tick(MugenWorld *w)
{
    int i, n;
    w->gametime++;
    n = w->nc;
    for (i = 0; i < n; i++) if (!w->c[i]->root->parked) char_tick(w->c[i]);
    {   /* MUGEN_TRACE=1: each helper, each tick */
        static int tr = -1;
        if (tr < 0) tr = getenv("MUGEN_TRACE") != NULL;
        for (i = 0; tr && i < w->nc; i++) {
            const MugenChar *h = w->c[i];
            if (!h->is_helper) continue;
            fprintf(stderr, "[MUGEN-T] t%d helper id %d state %d anim %d elem %d x %.1f y %.1f hitdef %d parked %d pause %d\n", w->gametime,
                    h->helper_id, h->stateno, h->anim ? h->anim->no : -1, h->aelem + 1, h->x, h->y, h->hd.active, h->root->parked, w->pause_time);
        }
    }
    hits(w);
    push(w);
    explods_tick(w);
    if (w->pause_time > 0) w->pause_time--;
    /* the destroyed helpers go */
    for (i = 0, n = 0; i < w->nc; i++) {
        if (w->c[i]->destroyed) {
            int k;
            for (k = 0; k < MUGEN_MAXEXPLOD; k++) if (w->ex[k].used && w->ex[k].owner == w->c[i]) w->ex[k].used = 0;
            char_free(w->c[i]);
        } else w->c[n++] = w->c[i];
    }
    w->nc = n;
}

/* ---- drawing ------------------------------------------------------------------------------------------------------ */

static const uint8_t *base_pal(const MugenChar *c, const MugenSprite *s, const MugenDef *d)
{
    const MugenDef *pd = c->root->d;
    {   /* RemapPal: its own, else its root's */
        const MugenChar *r[2] = { c, c->root };
        int j, k;
        for (j = 0; j < 2; j++)
            if (r[j] && r[j]->d == d)
                for (k = 0; k < r[j]->nremap; k++)
                    if (r[j]->remap[k][0] == s->pal && r[j]->remap[k][1] < d->sff.npal) return d->sff.pals[r[j]->remap[k][1]];
    }
    if (s->pal == d->sff.char_pal) {
        int p = c->root->pal - 1;
        if (d == pd && p >= 0 && p < 12 && pd->pal_ok[p]) return pd->pal[p];
    }
    return d->sff.pals[s->pal];
}

static const uint8_t *fx_pal(MugenChar *c, const uint8_t *pal)
{
    const MPalFX *f = &c->palfx;
    int i, k;
    if (!f->time) return pal;
    for (i = 0; i < 256; i++)
        for (k = 0; k < 3; k++) {
            double v = pal[i * 3 + k];
            double add = f->add[k];
            if (f->sintime > 0) add += f->sinadd[k] * sin(2 * 3.14159265 * f->t / f->sintime);
            v = (v + add) * f->mul[k] / 256.0;
            if (f->invert) v = 255 - v;
            c->pal_now[i * 3 + k] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
        }
    return c->pal_now;
}

int mugen_world_draws(MugenWorld *w, MugenDraw *out, int max)
{
    int i, n = 0, j;
    for (i = 0; i < w->nc && n < max; i++) {
        MugenChar *c = w->c[i];
        const MugenFrame *f = frame_of(c);
        const MugenSprite *s;
        if (!alive_char(c) || !f || (c->special & SP_INVISIBLE)) continue;
        if (c->ai.on || c->ai.n) {
            MAfterImage *a = &c->ai;
            int k;
            for (k = a->n - 1; k >= 1 && n < max; k -= a->framegap > 0 ? a->framegap : 1) {
                int idx = (a->head - k + 64 * 4) % 64;
                if (!a->f[idx].spr) continue;
                out[n].spr = a->f[idx].spr; out[n].pal = base_pal(c, a->f[idx].spr, c->adef);
                out[n].x = a->f[idx].x; out[n].y = a->f[idx].y;
                out[n].xscale = c->d->xscale * a->f[idx].facing; out[n].yscale = c->d->yscale;
                out[n].flip = a->f[idx].flip; out[n].angle = 0;
                out[n].trans = 3; out[n].alpha_src = 256 * (a->n - k) / (a->n + 1); out[n].alpha_dst = 256;
                out[n].priority = c->sprpriority - 1; out[n].screen_space = 0;
                n++;
            }
            if (!c->ai.on) a->n = 0;
        }
        s = mugen_sff_find(&c->adef->sff, f->group, f->image);
        if (!s || n >= max) continue;
        out[n].spr = s;
        out[n].pal = fx_pal(c, base_pal(c, s, c->adef));
        out[n].x = c->x + f->x * c->facing * c->d->xscale;
        out[n].y = c->y + f->y * c->d->yscale;
        out[n].xscale = c->d->xscale * c->facing * (c->angledraw ? c->xscale_draw : 1);
        out[n].yscale = c->d->yscale * (c->angledraw ? c->yscale_draw : 1);
        out[n].angle = c->angledraw ? c->angle : 0;
        out[n].flip = f->flip;
        out[n].trans = c->trans ? c->trans : f->trans;
        out[n].alpha_src = c->trans ? c->alpha_src : f->src;
        out[n].alpha_dst = c->trans ? c->alpha_dst : f->dst;
        out[n].priority = c->sprpriority;
        out[n].screen_space = 0;
        n++;
    }
    for (i = 0; i < MUGEN_MAXEXPLOD && n < max; i++) {
        MExplod *e = &w->ex[i];
        const MugenFrame *f;
        const MugenSprite *s;
        const MugenSff *sff;
        if (!e->used || !e->anim || !e->anim->n) continue;
        f = &e->anim->f[e->aelem];
        sff = e->d ? &e->d->sff : (w->have_fx ? &w->fightfx : NULL);
        if (!sff || !(s = mugen_sff_find(sff, f->group, f->image))) continue;
        out[n].spr = s;
        out[n].pal = e->d && e->owner ? base_pal(e->owner, s, e->d) : sff->pals[s->pal];
        out[n].x = e->x + f->x * e->facing * e->xscale;
        out[n].y = e->y + f->y * e->yscale;
        out[n].xscale = e->xscale * e->facing;
        out[n].yscale = e->yscale * e->vfacing;
        out[n].angle = e->angle;
        out[n].flip = f->flip;
        out[n].trans = e->trans ? e->trans : f->trans;
        out[n].alpha_src = e->trans ? e->src : f->src;
        out[n].alpha_dst = e->trans ? e->dst : f->dst;
        out[n].priority = e->ontop ? 1000 : e->under ? -1000 : e->sprpriority;
        out[n].screen_space = e->screen;
        n++;
    }
    /* back to front, stable */
    for (i = 1; i < n; i++) {
        MugenDraw t = out[i];
        for (j = i - 1; j >= 0 && out[j].priority > t.priority; j--) out[j + 1] = out[j];
        out[j + 1] = t;
    }
    return n;
}

int mugen_char_palno(const MugenChar *c) { return c ? c->pal : 0; }
MugenChar *mugen_char_root(MugenChar *c) { return c ? c->root : NULL; }
