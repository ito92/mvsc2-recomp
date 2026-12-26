/*
 * mugen.h -- a MUGEN character runtime (WinMUGEN / MUGEN 1.0 characters: .def, .sff v1, .air, .snd, .cmd, .cns).
 *
 * The runtime is the game's own business only through MugenHost (below): it knows nothing of MvC2. A MvC2 fight gives
 * it the stage, the camera, the opponents and the hits (mvc2_mugen.c); the test player (tools/mugen_play) plays two
 * MUGEN characters against each other.
 *
 * Coordinates are MUGEN's: x to the right, y down, 0 the ground; a character's "front" is its facing (1 right, -1 left).
 */
#ifndef MUGEN_H
#define MUGEN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- files -------------------------------------------------------------------------------------------------------- */

typedef struct { int x1, y1, x2, y2; } MugenBox;              /* x1 <= x2, y1 <= y2, relative to the axis */

typedef struct {
    int group, image, x, y, time;                                /* time -1: forever */
    int flip;                                                    /* bit 0 horizontal, bit 1 vertical */
    int trans;                                                   /* 0 none, 1 add, 2 sub, 3 add alpha (src/dst) */
    int src, dst;
    int n1, n2;                                                  /* Clsn1 (attack), Clsn2 (body) boxes */
    MugenBox *clsn1, *clsn2;
} MugenFrame;

typedef struct {
    int no, n, loop;                                             /* loop: the frame index Loopstart names */
    MugenFrame *f;
    int total;                                                   /* ticks of one pass, -1 when a frame lasts forever */
} MugenAnim;

typedef struct {
    int group, image, w, h, ax, ay;                              /* ax, ay: the axis, from the image's top left */
    int pal;                                                     /* index into MugenSff.pals */
    uint8_t *px;                                                 /* w * h palette indices, 0 transparent */
    int linked;                                                  /* px is another sprite's (a linked image) */
} MugenSprite;

typedef struct {
    int n;
    MugenSprite *s;
    int npal;
    uint8_t (*pals)[768];                                        /* RGB */
    int char_pal;                                                /* the palette an .act replaces, -1 none */
    uint16_t (*pal_id)[2];                                       /* SFF v2: each palette's group and item; else NULL */
} MugenSff;

typedef struct { int group, sample; uint32_t len; uint8_t *wav; } MugenSound;
typedef struct { int n; MugenSound *s; } MugenSnd;

int  mugen_sff_load(MugenSff *sff, const char *path);
void mugen_sff_free(MugenSff *sff);
const MugenSprite *mugen_sff_find(const MugenSff *sff, int group, int image);
/* SFF v2: the palette group,item's index into pals, -1 none (v1 files have no numbered palettes) */
int  mugen_sff_palette(const MugenSff *sff, int group, int item);
int  mugen_act_load(uint8_t out[768], const char *path);       /* an .act palette, in index order */
int  mugen_snd_load(MugenSnd *snd, const char *path);
void mugen_snd_free(MugenSnd *snd);
const MugenSound *mugen_snd_find(const MugenSnd *snd, int group, int sample);

/* ---- text files: [sections] of key = value lines --------------------------------------------------------------- */

typedef struct { char *key, *val; int line; } MugenKV;
typedef struct { char *name; int line; int n; MugenKV *kv; } MugenSection;
typedef struct { int n; MugenSection *sec; char *buf; } MugenIni;

int  mugen_ini_load(MugenIni *ini, const char *path);
int  mugen_ini_parse(MugenIni *ini, const char *text);          /* text is copied */
void mugen_ini_free(MugenIni *ini);
const MugenSection *mugen_ini_section(const MugenIni *ini, const char *name);   /* case-insensitive */
const char *mugen_ini_get(const MugenSection *s, const char *key);

/* ---- the runtime ------------------------------------------------------------------------------------------------ */

typedef struct MugenChar MugenChar;
typedef struct MugenWorld MugenWorld;
typedef struct MugenDef MugenDef;                              /* a loaded character (mugen_load.c) */
struct MugenHitDef;

/* What a fighter in the world looks like to a MUGEN character: its own kind, or the host's (an MvC2 fighter). */
typedef struct {
    double x, y, vx, vy;
    int facing;
    char statetype, movetype;                                    /* 'S' 'C' 'A' 'L', 'I' 'A' 'H' */
    int life, lifemax, stateno, alive, ctrl;
    int partner;                 /* only in for a moment (an assist): faced, as P2, only when no one else is */
    MugenBox body;                                               /* a box around it, relative to x, y */
    int nhurt; MugenBox hurt[8];                                 /* where it can be hit, relative to x, y, facing applied */
    int nattack; MugenBox attack[8];                             /* where it hits now, likewise */
    const char *name;
} MugenOther;

/* The host: the stage, the screen and anything outside the MUGEN characters. */
typedef struct {
    void *user;
    double stage_left, stage_right;                              /* MUGEN x of the stage's edges */
    double screen_left, screen_right;                            /* and of the screen's, now */
    /* sounds: a character's (group, sample) to play, on channel (-1: any), at volume percent (100: as recorded) */
    void (*sound)(void *user, const MugenSound *s, int channel, int volume);
    int host_hit_sounds;   /* the host makes the sounds of hits and of falls (its own): the HitDefs' and the get-hit states' left out */
    /* A MUGEN character's attack touches a host fighter (index into others): 1 it is hit, 2 it guarded, 0 neither
     * (it cannot be hit now). */
    int (*hit_other)(void *user, int other, const struct MugenHitDef *hd, MugenChar *by);
    /* what a MUGEN character does to a host fighter it hit (a throw): op MUGEN_OP_*, values a, b */
    void (*target_op)(void *user, int other, int op, double a, double b, MugenChar *by);
    /* the screen shakes */
    void (*shake)(void *user, int time, double ampl);
    /* the game pauses for everyone but `who` for `time` ticks (a super) */
    void (*pause)(void *user, int time, MugenChar *who, int darken);
} MugenHost;

enum { MUGEN_OP_LIFEADD = 1, MUGEN_OP_BIND, MUGEN_OP_STATE, MUGEN_OP_VELSET, MUGEN_OP_VELADD, MUGEN_OP_FACING,
       MUGEN_OP_DROP };

/* A HitDef, as the controller set it (mugen_run.c reads its parameters once). */
typedef struct MugenHitDef {
    int active;
    char attr_st;                                                /* 'S' 'C' 'A' */
    int attr_class;                                              /* bits: 1 normal, 2 special, 4 hyper; x8 throw x16 projectile */
    int hitflag, guardflag;                                      /* bits: 1 H 2 L 4 A 8 F 16 D, '-' and '+' 32 64 */
    int damage, guard_damage, pause_p1, pause_p2, gpause_p1, gpause_p2;
    int animtype, air_animtype, fall_animtype, ground_type, air_type;
    int ground_slidetime, ground_hittime, guard_slidetime, guard_hittime, guard_ctrltime, air_hittime;
    double ground_vx, ground_vy, air_vx, air_vy, guard_vx, airguard_vx, airguard_vy;
    double down_vx, down_vy;
    int down_bounce;
    double yaccel;
    int fall, air_fall, fall_recover, fall_recovertime, fall_damage, fall_kill, down_hittime;
    double fall_xvel, fall_yvel;
    int fall_bounce;
    int p1stateno, p2stateno, p2getp1state, p1facing, p2facing, p1getp2facing;
    int hitsound_g, hitsound_s, hitsound_player, guardsound_g, guardsound_s, guardsound_player;
    int sparkno, guard_sparkno, spark_player; double sparkx, sparky;
    int givepower_hit, givepower_guard, getpower_hit, getpower_guard;
    int id, chainid, nochainid[2], kill, guard_kill, numhits, priority, air_juggle;
    double snap_x, snap_y; int has_snap;
    int envshake_time; double envshake_ampl;
    int fall_envshake_time; double fall_envshake_ampl;
    double p1sprpriority, p2sprpriority;
    int hits_done;                                               /* hits given this activation */
} MugenHitDef;

MugenWorld *mugen_world_new(const MugenHost *host);
void        mugen_world_free(MugenWorld *w);
/* where the screen is now (MUGEN x of its left and right edges): the camera moved */
void        mugen_world_set_screen(MugenWorld *w, double left, double right);

/* Loads <dir>/<name>.def (or a .def path), palette pal (1-12). NULL on failure, with the reason in err. */
MugenDef  *mugen_def_load(const char *def_path, char *err, size_t errn);
void       mugen_def_free(MugenDef *d);
const char *mugen_def_name(const MugenDef *d);
int mugen_def_hit_states(const MugenDef *d, int *out, int max);   /* its states that can hit (HitDef, Projectile) */
#define MUGEN_EXTRA_CMDS 16
/* spare command k (0 to MUGEN_EXTRA_CMDS - 1): another way to give the named command (a .cmd's "~D, DF, F, a+c"); NULL clears it */
int mugen_def_set_command(MugenDef *d, int k, const char *name, const char *text, int time);
const MugenSff *mugen_def_sff(const MugenDef *d);
const MugenAnim *mugen_def_anim(const MugenDef *d, int no);

/* A character in the world, on side 0 or 1, at x facing right (1) or left (-1). */
MugenChar *mugen_char_new(MugenWorld *w, MugenDef *d, int side, double x, int facing, int pal);
int  mugen_char_palno(const MugenChar *c);                   /* its palette number (PalNo), 1-12 */
MugenChar *mugen_char_root(MugenChar *c);                    /* a helper's root character (itself for one) */

/* Its buttons this tick: MUGEN_IN_* bits, directions as on the screen (the runtime turns them to B/F). */
enum { MUGEN_IN_U = 1, MUGEN_IN_D = 2, MUGEN_IN_L = 4, MUGEN_IN_R = 8, MUGEN_IN_A = 16, MUGEN_IN_B = 32,
       MUGEN_IN_C = 64, MUGEN_IN_X = 128, MUGEN_IN_Y = 256, MUGEN_IN_Z = 512, MUGEN_IN_S = 1024 };
void mugen_char_input(MugenChar *c, uint32_t buttons);
void mugen_char_park(MugenChar *c, int on);
void mugen_char_init_vars(MugenChar *c);   /* statedef 5900's settings (variables, palette remaps), at its start */
void mugen_char_drop(MugenChar *c);
void mugen_char_set_state(MugenChar *c, int no);   /* a ChangeState from the host (the intro: 191) */
void mugen_world_freeze(MugenWorld *w, int time);   /* everyone stands still for time ticks (the host's own super freeze) */
void mugen_world_set_roundstate(MugenWorld *w, int r);   /* 1 the intros, 2 the fight */   /* placed by the host (a tag in): falls if in the air, else stands */   /* off stage (tagged out): not run, drawn or hit until unparked */

/* The host's fighters this tick, for the MUGEN characters to see and hit (side: whose team). */
void mugen_world_others(MugenWorld *w, int n, const MugenOther *o, const int *side);
/* A host fighter hit a MUGEN character: a HitDef the host made of its attack. */
void mugen_char_get_hit(MugenChar *c, const MugenHitDef *hd, double attacker_x, int attacker_facing);

/* One tick of everyone: input, states, animation, physics, hits. */
void mugen_world_tick(MugenWorld *w);

/* Drawing: each sprite to draw this tick, back to front. */
typedef struct {
    const MugenSprite *spr;
    const uint8_t *pal;                                          /* RGB x 256, after palette effects */
    double x, y;                                                 /* where the sprite's axis goes, MUGEN coordinates */
    double xscale, yscale, angle;                                /* angle in degrees, counterclockwise */
    int flip;                                                    /* bit 0 horizontal, bit 1 vertical */
    int trans, alpha_src, alpha_dst;
    int priority;
    int screen_space;                                            /* an explod bound to the screen, not the stage */
} MugenDraw;
int mugen_world_draws(MugenWorld *w, MugenDraw *out, int max);

/* For the host: a character's state as a fighter (the root, not its helpers). */
int  mugen_world_count(const MugenWorld *w);
MugenChar *mugen_world_char(MugenWorld *w, int i);
void mugen_char_view(const MugenChar *c, MugenOther *out);
int  mugen_char_life(const MugenChar *c);
int  mugen_char_power(const MugenChar *c);
int  mugen_char_movecontact(const MugenChar *c);   /* ticks since its attack hit or was guarded, 0 none */
int  mugen_char_is_helper(const MugenChar *c);
int  mugen_char_live_attacks(const MugenChar *c);   /* its helpers attacking now (projectiles), 0 none */
int  mugen_char_side(const MugenChar *c);
void mugen_char_set_life(MugenChar *c, int life);
void mugen_char_set_power(MugenChar *c, int power);
void mugen_char_set_pos(MugenChar *c, double x, double y);

/* Debug: what each character does (MUGEN_LOG=1 or this). */
void mugen_set_log(int on);

#ifdef __cplusplus
}
#endif
#endif
