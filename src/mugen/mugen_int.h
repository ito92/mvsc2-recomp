/* mugen_int.h -- the MUGEN runtime's own types (mugen_expr.c, mugen_load.c, mugen_run.c). */
#ifndef MUGEN_INT_H
#define MUGEN_INT_H

#include "mugen.h"

/* ---- expressions -------------------------------------------------------------------------------------------------- */

enum {
    N_NUM, N_NEG, N_NOT, N_BNOT,
    N_BIN,                       /* bop: one of B_* */
    N_RANGE,                     /* a in [b, c]: lo_open/hi_open, neg for != */
    N_TRIG,                      /* trig, a/b/c its arguments, axis */
    N_REDIR,                     /* trig: R_*, a: id argument (or NULL), b: the redirected trigger */
    N_SYMCMP,                    /* a symbol trigger (trig) compared with str (neg for !=) */
    N_ANIMELEM,                  /* animelem = a [, cmp b]: bop the comparison (B_EQ when none) */
    N_ASSIGN,                    /* a := b (MUGEN 1.0): a the Var/FVar/SysVar/SysFVar trigger; the value assigned */
};
enum { B_OR, B_XOR_L, B_AND, B_BOR, B_BXOR, B_BAND, B_EQ, B_NE, B_LT, B_LE, B_GT, B_GE, B_ADD, B_SUB, B_MUL, B_DIV,
       B_MOD, B_POW };

typedef struct MNode {
    uint8_t op, bop, isf, axis;  /* axis: 0 x, 1 y */
    uint8_t lo_open, hi_open, neg, pad;
    int16_t trig;
    double num;
    struct MNode *a, *b, *c;
    char *str;
} MNode;

/* the triggers (mugen_expr.c's table names them) */
enum {
    T_NONE,
    /* plain */
    T_ALIVE, T_ANIM, T_ANIMTIME, T_BACKEDGEBODYDIST, T_BACKEDGEDIST, T_CANRECOVER, T_CTRL, T_DRAWGAME, T_E, T_FACING,
    T_FRONTEDGEBODYDIST, T_FRONTEDGEDIST, T_GAMETIME, T_HITCOUNT, T_HITFALL, T_HITOVER, T_HITPAUSETIME, T_HITSHAKEOVER,
    T_INGUARDDIST, T_LIFE, T_LIFEMAX, T_LOSE, T_MATCHNO, T_MATCHOVER, T_MOVECONTACT, T_MOVEGUARDED, T_MOVEHIT,
    T_MOVEREVERSED, T_NUMENEMY, T_NUMPARTNER, T_NUMPROJ, T_P2LIFE, T_P2STATENO, T_PALNO, T_PI, T_POWER, T_POWERMAX,
    T_PREVSTATENO, T_RANDOM, T_ROUNDNO, T_ROUNDSEXISTED, T_ROUNDSTATE, T_STATENO, T_TEAMSIDE, T_TICKSPERSECOND,
    T_TIME, T_UNIQHITCOUNT, T_WIN, T_WINKO, T_WINTIME, T_WINPERFECT, T_ID, T_ISHELPER, T_NUMEXPLOD, T_NUMHELPER,
    T_NUMTARGET, T_PROJCONTACT, T_PROJHIT, T_PROJGUARDED, T_PROJCONTACTTIME, T_PROJHITTIME, T_PROJGUARDEDTIME,
    T_NUMPROJID, T_PLAYERIDEXIST, T_AILEVEL, T_STAGEVAR, T_ISHOMETEAM,
    /* x / y */
    T_VEL, T_POS, T_P2BODYDIST, T_P2DIST, T_PARENTDIST, T_ROOTDIST, T_SCREENPOS, T_HITVEL,
    /* (args) */
    T_VAR, T_FVAR, T_SYSVAR, T_SYSFVAR, T_ANIMELEMTIME, T_ANIMELEMNO, T_ANIMEXIST, T_SELFANIMEXIST, T_CONST,
    T_GETHITVAR, T_IFELSE, T_COND, T_ABS, T_FLOOR, T_CEIL, T_SIN, T_COS, T_TAN, T_ASIN, T_ACOS, T_ATAN, T_EXP, T_LN,
    T_LOG, T_CONST240P, T_CONST480P, T_CONST720P,
    /* symbols, compared with = and != */
    T_STATETYPE, T_P2STATETYPE, T_MOVETYPE, T_P2MOVETYPE, T_COMMAND, T_NAME, T_P1NAME, T_P2NAME, T_P3NAME, T_P4NAME,
    T_AUTHORNAME, T_HITDEFATTR, T_TEAMMODE,
    T_ANIMELEM,
    T_COUNT
};
enum { R_PARENT = 1, R_ROOT, R_HELPER, R_TARGET, R_PARTNER, R_ENEMY, R_ENEMYNEAR, R_PLAYERID };

MNode *mexpr_parse(const char *text, char *err, size_t errn);
void   mexpr_free(MNode *n);
int    mexpr_trig_is_symbol(int trig);

/* ---- characters on disk -------------------------------------------------------------------------------------------- */

typedef struct {
    char key[32];
    char *raw;                   /* the text after '=' */
    int prefix;                  /* 'S' or 'F' before a number (a sound or anim from the char or the common files) */
    int nex;                     /* compiled, comma separated; -1 not yet */
    MNode **ex;
} MParam;

typedef struct {
    int n;
    MNode **t;
} MTrigGroup;

typedef struct {
    int type;                    /* C_* */
    int index;                   /* among all of the character's controllers: its persistent counter */
    int ntall; MNode **tall;     /* triggerall */
    int ngroups; MTrigGroup *g;  /* trigger1..n */
    MNode *persistent, *ignorehitpause;
    int nparams; MParam *p;
    int line;
    const char *file;
} MCtrl;

typedef struct {
    int no;
    char type, movetype, physics;            /* 0: unchanged ('U') */
    MNode *anim, *ctrl, *poweradd, *juggle, *facep2, *sprpriority, *velx, *vely;
    int has_velset;
    int hitdefpersist, movehitpersist, hitcountpersist;
    int n; MCtrl *c;
} MStatedef;

/* commands (.cmd) */
enum { K_B = 1, K_DB = 2, K_D = 4, K_DF = 8, K_F = 16, K_UF = 32, K_U = 64, K_UB = 128 };   /* dir bits: exact */
#define MK_REL   1               /* ~ */
#define MK_HOLD  2               /* / */
#define MK_ANY   4               /* $ */
#define MK_NOGAP 8               /* > */
typedef struct {
    uint8_t flags;
    uint8_t dir;                 /* one of K_* or 0 */
    uint16_t btn;                /* MUGEN_IN_A.. bits (A B C X Y Z S) */
    int charge;                  /* ~30 */
} MCmdEl;
typedef struct {
    char name[48];
    int n;
    MCmdEl el[16];
    int time, buffer_time;
} MCommand;

/* constants (const()) */
typedef struct { char name[48]; double v; } MConst;

struct MugenDef {
    char name[64], displayname[64], author[64], dir[512];
    MugenSff sff;
    MugenSnd snd;
    int npal; uint8_t pal[12][768]; int pal_ok[12];
    int nanim; MugenAnim *anim;              /* by number */
    int nstate; MStatedef *st;               /* by number */
    int nctrl_total;
    int ncmd; MCommand *cmd;
    int cmd_extra;                           /* the first of MUGEN_EXTRA_CMDS spare commands (the host's own inputs), at the end */
    int nconst; MConst *k;
    /* the constants the engine uses itself */
    int life, attack, defence, airjuggle, liedown_time, fall_defence_up, sparkno, guard_sparkno, power_max;
    double xscale, yscale, ground_back, ground_front, air_back, air_front, height;
    double yaccel, stand_friction, crouch_friction;
    double walk_fwd, walk_back, run_fwd_x, run_fwd_y, run_back_x, run_back_y, jump_y, jump_neu, jump_back, jump_fwd;
    double runjump_back_x, runjump_back_y, runjump_fwd_x, runjump_fwd_y, airjump_neu, airjump_back, airjump_fwd, airjump_y;
    int airjump_num; double airjump_height;
    char *texts;                             /* strings the parsed files point into */
    MugenIni files[16]; int nfiles;          /* the .cmd, .cns and st files, kept: params point into them */
    MugenSff *fightfx; MugenAnim *fx_anim; int fx_nanim;   /* the common sparks (fightfx), if found */
};

const MStatedef *mdef_state(const MugenDef *d, int no);
double mdef_const(const MugenDef *d, const char *name, int *found);

/* ---- the controllers ----------------------------------------------------------------------------------------------- */

enum {
    C_NULL, C_CHANGESTATE, C_SELFSTATE, C_CHANGEANIM, C_CHANGEANIM2, C_PLAYSND, C_STOPSND, C_HITDEF, C_VELSET, C_VELADD,
    C_VELMUL, C_POSSET, C_POSADD, C_POSFREEZE, C_CTRLSET, C_VARSET, C_VARADD, C_VARRANDOM, C_VARRANGESET, C_TURN,
    C_EXPLOD, C_REMOVEEXPLOD, C_MODIFYEXPLOD, C_HELPER, C_DESTROYSELF, C_PARENTVARSET, C_PARENTVARADD, C_AFTERIMAGE,
    C_AFTERIMAGETIME, C_PALFX, C_ALLPALFX, C_BGPALFX, C_ENVSHAKE, C_ASSERTSPECIAL, C_NOTHITBY, C_HITBY, C_TARGETBIND,
    C_BINDTOTARGET, C_BINDTOROOT, C_BINDTOPARENT, C_TARGETSTATE, C_TARGETLIFEADD, C_TARGETVELSET, C_TARGETVELADD,
    C_TARGETFACING, C_TARGETPOWERADD, C_TARGETDROP, C_LIFEADD, C_LIFESET, C_POWERADD, C_POWERSET, C_SUPERPAUSE,
    C_PAUSE, C_SCREENBOUND, C_MAKEDUST, C_GRAVITY, C_HITVELSET, C_HITFALLVEL, C_HITFALLDAMAGE, C_HITFALLSET,
    C_FALLENVSHAKE, C_SPRPRIORITY, C_WIDTH, C_ANGLEDRAW, C_ANGLESET, C_ANGLEADD, C_ANGLEMUL, C_STATETYPESET,
    C_MOVEHITRESET, C_HITADD, C_TRANS, C_PLAYERPUSH, C_ATTACKMULSET, C_DEFENCEMULSET, C_GAMEMAKEANIM, C_PROJECTILE,
    C_REVERSALDEF, C_ENVCOLOR, C_OFFSET, C_HITOVERRIDE, C_ATTACKDIST, C_SNDPAN, C_REMAPPAL, C_IGNORED, C_COUNT
};
int mctrl_type(const char *name);   /* C_* or -1 */

/* ---- the runtime -------------------------------------------------------------------------------------------------- */

#define MUGEN_HIST 64
#define MUGEN_MAXTARGET 8

/* a target: a MUGEN character (id) or a host fighter (other index), with the hit's id */
typedef struct { int is_other, who, hitid; } MTarget;

typedef struct {
    int time; int attr_st; int attr_class;   /* 0 time: none */
    int is_hitby;                            /* HitBy (only these) or NotHitBy (all but these) */
} MHitBy;

typedef struct {
    int hitshaketime, hittime, slidetime, ctrltime, recovertime, animtype, airtype, groundtype, damage;
    double xvel, yvel, yaccel, fall_xvel, fall_yvel;
    int fall, fall_recover, fall_recovertime, fall_damage, fall_kill, fall_count, down_bounce, fall_bounce;
    int guarded, hitcount, isbound, chainid;
    double down_vx, down_vy;
    int down_hittime;
    int fall_envshake_time; double fall_envshake_ampl;
} MGetHit;

typedef struct {
    int on, time, length, timegap, framegap, palcolor, palinvert;
    double palbright[3], palcontrast[3], paladd[3], palmul[3];
    int trans, src, dst;
    int n, head;
    struct { const MugenSprite *spr; double x, y; int flip, facing; double angle; } f[64];
    int ticks;
} MAfterImage;

typedef struct {
    int time, sintime; double add[3], mul[3], sinadd[3], color, invert;
    int t;
} MPalFX;

struct MugenChar {
    MugenWorld *w;
    MugenDef *d;                 /* its own files */
    const MugenDef *sdef;        /* whose states it is in (a throw puts it in the thrower's) */
    const MugenDef *adef;        /* whose animations it shows (ChangeAnim2) */
    int id, side, slot;
    int is_helper, helper_id, destroyed;
    MugenChar *parent, *root;
    double x, y, vx, vy;
    int facing;
    char statetype, movetype, physics;
    int ctrl;
    int stateno, prevstateno, time;
    const MStatedef *sd;
    int change_pending;          /* changed state in this tick's run */
    /* animation */
    int animno;
    const MugenAnim *anim;
    int aelem, aelemtime, animtime;  /* frame index, ticks in it, ticks since the anim started */
    int anim_changed;
    /* stats */
    int life, lifemax, power, powermax, pal;
    int var[60]; double fvar[40]; int sysvar[5]; double sysfvar[5];
    int remap[4][2], nremap;     /* RemapPal: its sprites of palette [0] (an index into its SFF's) take [1] */
    double attack_mul, defence_mul;
    /* attacking */
    MugenHitDef hd;
    int movecontact, movehit, moveguarded, movereversed;   /* ticks since, 0 none */
    int hitcount, uniqhitcount;
    int hitpause;                /* hit shake left: P1's or P2's pause */
    int hitpause_frozen;         /* the pause froze its state this tick */
    int ntarget; MTarget target[MUGEN_MAXTARGET];
    int juggle, juggle_points;
    /* being hit */
    MGetHit gh;
    int hitover_time;            /* ticks of hittime left */
    MHitBy hitby[2];
    int hit_by_id, hit_by_other;
    /* specials (AssertSpecial, this tick) */
    uint32_t special;
    int posfreeze_x, posfreeze_y;
    int screenbound, screenbound_movecamera_x, screenbound_movecamera_y;
    int playerpush;
    double width_front, width_back; int width_set;
    /* binding */
    int bind_time, bind_to; double bind_x, bind_y; int bind_facing; int bind_kind;   /* 1 target, 2 root, 3 parent */
    /* drawing */
    int sprpriority;
    double angle; int angledraw; double xscale_draw, yscale_draw;
    int trans, alpha_src, alpha_dst;
    MAfterImage ai;
    MPalFX palfx;
    uint8_t pal_now[768];
    /* input */
    int keyctrl;
    uint32_t in_now;
    uint32_t hist[MUGEN_HIST];   /* relative: bit 0 U 1 D 2 B 3 F, buttons as MUGEN_IN */
    int hpos;
    int *cmd_left;               /* per command: ticks it stays active */
    int cmd_paused;              /* last tick in a hit pause: its commands kept (MUGEN's, so a chain can be entered then) */
    uint8_t *persist;            /* per controller: fired already (persistent = 0) or count */
    /* helpers */
    int ownpal;
    int pausemovetime, supermovetime;
    int hit_this_tick;
    int airjumps;
    int parked;                  /* the host has it off stage (tagged out): not run, drawn or hit (mugen_char_park) */                /* air jumps made since leaving the ground */
};

typedef struct {
    int used, id, ownerid;
    const MugenDef *d;           /* NULL: the common fightfx */
    const MugenAnim *anim;
    int aelem, aelemtime, animtime;
    double x, y, vx, vy, ax, ay;
    int facing, vfacing, bindtime, bind_owner; double bind_x, bind_y;
    int postype;                 /* 0 p1, 1 p2, 2 front, 3 back, 4 left, 5 right */
    int removetime, time, sprpriority, ontop, under, shadow, ownpal, removeongethit, pausemovetime, supermovetime;
    double xscale, yscale, angle;
    int trans, src, dst;
    int screen;                  /* drawn on the screen, not the stage (postype left/right) */
    int ignorehitpause;
    MugenChar *owner;
} MExplod;

#define MUGEN_MAXCHAR 64
#define MUGEN_MAXEXPLOD 256
#define MUGEN_MAXOTHER 8

struct MugenWorld {
    MugenHost host;
    MugenChar *c[MUGEN_MAXCHAR];
    int nc, next_id;
    MExplod ex[MUGEN_MAXEXPLOD];
    int nother; MugenOther other[MUGEN_MAXOTHER]; int other_side[MUGEN_MAXOTHER];
    int gametime, roundstate;
    uint32_t rnd;
    int pause_time, pause_super, pause_darken; MugenChar *pause_who;
    int shake_time; double shake_ampl;
    MugenSff fightfx; MugenAnim *fx_anim; int fx_nanim; int have_fx;
};

/* the common states (mugen_common.c): CNS text the loader reads after a character's own */
extern const char mugen_common_cns[];

/* mugen_load.c */
int  mload_air(MugenAnim **out, const MugenIni *ini);
int  mload_states(MugenDef *d, const MugenIni *ini, const char *file, int allow_override);
const MugenAnim *manim_find(const MugenAnim *a, int n, int no);
MNode **mparam_ex(MParam *p);
MParam *mctrl_param(const MCtrl *c, const char *key);

extern int mugen_log_on;
#define MLOG(...) do { if (mugen_log_on) fprintf(stderr, __VA_ARGS__); } while (0)

#endif
