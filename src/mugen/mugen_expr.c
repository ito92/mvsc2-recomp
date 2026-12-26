/*
 * mugen_expr.c -- MUGEN's expressions (triggers and controller parameters) into trees, which mugen_run.c evaluates.
 *
 * Operators, loosest first: || ^^ && | ^ & (= != and the intervals "= [a,b]", "!= (a,b]") (< <= > >=) (+ -) (* / %)
 * ** (! ~ unary -). Triggers are names, some with an axis ("Vel X"), some with arguments in parentheses ("Var(3)"),
 * some compared with a symbol rather than a number ("StateType = A", "Command = "x"", "HitDefAttr = SC, NA, SA"), and
 * AnimElem with its own form ("AnimElem = 3, >= 2"). A redirection ("Root, Var(1)", "Helper(10), Pos X") runs a
 * trigger on another character.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mugen_int.h"

static const struct { const char *name; int trig; int args; int axis; } k_trig[] = {
    { "alive", T_ALIVE, 0, 0 }, { "anim", T_ANIM, 0, 0 }, { "animtime", T_ANIMTIME, 0, 0 },
    { "backedgebodydist", T_BACKEDGEBODYDIST, 0, 0 }, { "backedgedist", T_BACKEDGEDIST, 0, 0 },
    { "canrecover", T_CANRECOVER, 0, 0 }, { "ctrl", T_CTRL, 0, 0 }, { "drawgame", T_DRAWGAME, 0, 0 },
    { "e", T_E, 0, 0 }, { "facing", T_FACING, 0, 0 }, { "frontedgebodydist", T_FRONTEDGEBODYDIST, 0, 0 },
    { "frontedgedist", T_FRONTEDGEDIST, 0, 0 }, { "gametime", T_GAMETIME, 0, 0 }, { "hitcount", T_HITCOUNT, 0, 0 },
    { "hitfall", T_HITFALL, 0, 0 }, { "hitover", T_HITOVER, 0, 0 }, { "hitpausetime", T_HITPAUSETIME, 0, 0 },
    { "hitshakeover", T_HITSHAKEOVER, 0, 0 }, { "inguarddist", T_INGUARDDIST, 0, 0 }, { "life", T_LIFE, 0, 0 },
    { "lifemax", T_LIFEMAX, 0, 0 }, { "lose", T_LOSE, 0, 0 }, { "loseko", T_LOSE, 0, 0 }, { "losetime", T_LOSE, 0, 0 },
    { "matchno", T_MATCHNO, 0, 0 }, { "matchover", T_MATCHOVER, 0, 0 }, { "movecontact", T_MOVECONTACT, 0, 0 },
    { "moveguarded", T_MOVEGUARDED, 0, 0 }, { "movehit", T_MOVEHIT, 0, 0 }, { "movereversed", T_MOVEREVERSED, 0, 0 },
    { "numenemy", T_NUMENEMY, 0, 0 }, { "numpartner", T_NUMPARTNER, 0, 0 }, { "numproj", T_NUMPROJ, 0, 0 },
    { "p2life", T_P2LIFE, 0, 0 }, { "p2stateno", T_P2STATENO, 0, 0 }, { "palno", T_PALNO, 0, 0 }, { "pi", T_PI, 0, 0 },
    { "power", T_POWER, 0, 0 }, { "powermax", T_POWERMAX, 0, 0 }, { "prevstateno", T_PREVSTATENO, 0, 0 },
    { "random", T_RANDOM, 0, 0 }, { "roundno", T_ROUNDNO, 0, 0 }, { "roundsexisted", T_ROUNDSEXISTED, 0, 0 },
    { "roundstate", T_ROUNDSTATE, 0, 0 }, { "stateno", T_STATENO, 0, 0 }, { "teamside", T_TEAMSIDE, 0, 0 }, { "ishometeam", T_ISHOMETEAM, 0, 0 },
    { "tickspersecond", T_TICKSPERSECOND, 0, 0 }, { "time", T_TIME, 0, 0 }, { "statetime", T_TIME, 0, 0 },
    { "uniqhitcount", T_UNIQHITCOUNT, 0, 0 }, { "win", T_WIN, 0, 0 }, { "winko", T_WINKO, 0, 0 },
    { "wintime", T_WINTIME, 0, 0 }, { "winperfect", T_WINPERFECT, 0, 0 }, { "id", T_ID, 0, 0 },
    { "ishelper", T_ISHELPER, -1, 0 }, { "numexplod", T_NUMEXPLOD, -1, 0 }, { "numhelper", T_NUMHELPER, -1, 0 },
    { "numtarget", T_NUMTARGET, -1, 0 }, { "projcontact", T_PROJCONTACT, 0, 0 }, { "projhit", T_PROJHIT, 0, 0 },
    { "projguarded", T_PROJGUARDED, 0, 0 }, { "projcontacttime", T_PROJCONTACTTIME, 1, 0 },
    { "projhittime", T_PROJHITTIME, 1, 0 }, { "projguardedtime", T_PROJGUARDEDTIME, 1, 0 },
    { "numprojid", T_NUMPROJID, 1, 0 }, { "playeridexist", T_PLAYERIDEXIST, 1, 0 }, { "ailevel", T_AILEVEL, 0, 0 },
    { "stagevar", T_STAGEVAR, 1, 0 },
    { "vel", T_VEL, 0, 1 }, { "pos", T_POS, 0, 1 }, { "p2bodydist", T_P2BODYDIST, 0, 1 }, { "p2dist", T_P2DIST, 0, 1 },
    { "parentdist", T_PARENTDIST, 0, 1 }, { "rootdist", T_ROOTDIST, 0, 1 }, { "screenpos", T_SCREENPOS, 0, 1 },
    { "hitvel", T_HITVEL, 0, 1 },
    { "var", T_VAR, 1, 0 }, { "fvar", T_FVAR, 1, 0 }, { "sysvar", T_SYSVAR, 1, 0 }, { "sysfvar", T_SYSFVAR, 1, 0 },
    { "animelemtime", T_ANIMELEMTIME, 1, 0 }, { "animelemno", T_ANIMELEMNO, 1, 0 }, { "animexist", T_ANIMEXIST, 1, 0 },
    { "selfanimexist", T_SELFANIMEXIST, 1, 0 }, { "const", T_CONST, 1, 0 },
    { "const240p", T_CONST240P, 1, 0 }, { "const480p", T_CONST480P, 1, 0 }, { "const720p", T_CONST720P, 1, 0 }, { "gethitvar", T_GETHITVAR, 1, 0 },
    { "ifelse", T_IFELSE, 3, 0 }, { "cond", T_COND, 3, 0 }, { "abs", T_ABS, 1, 0 }, { "floor", T_FLOOR, 1, 0 },
    { "ceil", T_CEIL, 1, 0 }, { "sin", T_SIN, 1, 0 }, { "cos", T_COS, 1, 0 }, { "tan", T_TAN, 1, 0 },
    { "asin", T_ASIN, 1, 0 }, { "acos", T_ACOS, 1, 0 }, { "atan", T_ATAN, 1, 0 }, { "exp", T_EXP, 1, 0 },
    { "ln", T_LN, 1, 0 }, { "log", T_LOG, 2, 0 },
    { "statetype", T_STATETYPE, 0, 0 }, { "p2statetype", T_P2STATETYPE, 0, 0 }, { "movetype", T_MOVETYPE, 0, 0 },
    { "p2movetype", T_P2MOVETYPE, 0, 0 }, { "command", T_COMMAND, 0, 0 }, { "name", T_NAME, 0, 0 },
    { "p1name", T_P1NAME, 0, 0 }, { "p2name", T_P2NAME, 0, 0 }, { "p3name", T_P3NAME, 0, 0 },
    { "p4name", T_P4NAME, 0, 0 }, { "authorname", T_AUTHORNAME, 0, 0 }, { "hitdefattr", T_HITDEFATTR, 0, 0 },
    { "teammode", T_TEAMMODE, 0, 0 }, { "animelem", T_ANIMELEM, 0, 0 },
};
#define NTRIG ((int)(sizeof k_trig / sizeof k_trig[0]))

int mexpr_trig_is_symbol(int t) { return t >= T_STATETYPE && t <= T_TEAMMODE; }

/* ---- tokens ----------------------------------------------------------------------------------------------------- */

enum { K_END, K_NUM, K_ID, K_STR, K_OP };
typedef struct {
    const char *s, *p;
    int kind;
    char tok[256];
    double num; int isf;
    char *err; size_t errn;
    int failed;
} P;

static void fail(P *p, const char *msg)
{
    if (!p->failed && p->err) snprintf(p->err, p->errn, "%s at \"%.40s\"", msg, p->p);
    p->failed = 1;
}

static void next(P *p)
{
    const char *s = p->p;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    p->tok[0] = 0;
    if (!*s) { p->kind = K_END; p->p = s; return; }
    if (isdigit((unsigned char)*s) || (*s == '.' && isdigit((unsigned char)s[1]))) {
        char *e;
        const char *q = s;
        int dot = 0;
        while (isdigit((unsigned char)*q) || *q == '.') { if (*q == '.') dot = 1; q++; }
        p->num = strtod(s, &e);
        p->isf = dot;
        p->kind = K_NUM;
        p->p = q;
        return;
    }
    if (isalpha((unsigned char)*s) || *s == '_') {
        size_t n = 0;
        while ((isalnum((unsigned char)*s) || *s == '_' || *s == '.') && n < sizeof p->tok - 1) p->tok[n++] = (char)tolower((unsigned char)*s++);
        p->tok[n] = 0;
        p->kind = K_ID;
        p->p = s;
        return;
    }
    if (*s == '"') {
        size_t n = 0;
        s++;
        while (*s && *s != '"' && n < sizeof p->tok - 1) p->tok[n++] = *s++;
        p->tok[n] = 0;
        if (*s == '"') s++;
        p->kind = K_STR;
        p->p = s;
        return;
    }
    {
        static const char *const ops[] = { "**", "!=", "<=", ">=", "&&", "||", "^^", ":=", "=", "<", ">", "!", "~", "&",
                                           "|", "^", "+", "-", "*", "/", "%", "(", ")", "[", "]", ",", NULL };
        int i;
        for (i = 0; ops[i]; i++) {
            size_t l = strlen(ops[i]);
            if (!strncmp(s, ops[i], l)) { memcpy(p->tok, ops[i], l + 1); p->kind = K_OP; p->p = s + l; return; }
        }
    }
    p->tok[0] = *s; p->tok[1] = 0;
    p->kind = K_OP;
    p->p = s + 1;
    fail(p, "unexpected character");
}

static int is_op(P *p, const char *op) { return p->kind == K_OP && !strcmp(p->tok, op); }

static MNode *node(int op)
{
    MNode *n = (MNode *)calloc(1, sizeof *n);
    n->op = (uint8_t)op;
    return n;
}

void mexpr_free(MNode *n)
{
    if (!n) return;
    mexpr_free(n->a); mexpr_free(n->b); mexpr_free(n->c);
    free(n->str);
    free(n);
}

static MNode *expr(P *p, int level);

static MNode *num_node(double v, int isf) { MNode *n = node(N_NUM); n->num = v; n->isf = (uint8_t)isf; return n; }

/* A trigger by name: p->tok holds it (lowercase). */
static MNode *trigger(P *p)
{
    char name[256];
    int i;
    snprintf(name, sizeof name, "%s", p->tok);
    /* redirections */
    {
        static const struct { const char *n; int r; int arg; } k_red[] = {
            { "parent", R_PARENT, 0 }, { "root", R_ROOT, 0 }, { "helper", R_HELPER, 1 }, { "target", R_TARGET, 1 },
            { "partner", R_PARTNER, 0 }, { "enemy", R_ENEMY, 1 }, { "enemynear", R_ENEMYNEAR, 1 },
            { "playerid", R_PLAYERID, 2 },
        };
        for (i = 0; i < (int)(sizeof k_red / sizeof k_red[0]); i++)
            if (!strcmp(name, k_red[i].n)) {
                MNode *n = node(N_REDIR);
                const char *save = p->p;
                n->trig = (int16_t)k_red[i].r;
                next(p);
                if (k_red[i].arg && is_op(p, "(")) {
                    next(p);
                    n->a = expr(p, 0);
                    if (!is_op(p, ")")) fail(p, "expected )");
                    next(p);
                }
                if (!is_op(p, ",")) {                          /* not a redirection after all ("parent" alone) */
                    p->p = save;
                    mexpr_free(n);
                    fail(p, "redirection without a trigger");
                    return num_node(0, 0);
                }
                next(p);
                if (p->kind != K_ID) { fail(p, "expected a trigger after the redirection"); return n; }
                n->b = trigger(p);
                return n;
            }
    }
    /* ProjHit1200 and the like: the number is an id */
    {
        static const char *const k_proj[] = { "projcontact", "projhit", "projguarded" };
        for (i = 0; i < 3; i++) {
            size_t l = strlen(k_proj[i]);
            if (!strncmp(name, k_proj[i], l) && name[l] && isdigit((unsigned char)name[l]) && !strstr(name, "time")) {
                MNode *n = node(N_TRIG);
                n->trig = (int16_t)(T_PROJCONTACT + i);
                n->a = num_node(atoi(name + l), 0);
                next(p);
                return n;
            }
        }
    }
    for (i = 0; i < NTRIG; i++) if (!strcmp(name, k_trig[i].name)) break;
    if (i == NTRIG) {
        /* an unknown trigger: 0, so a character using one still loads */
        fail(p, "unknown trigger");
        next(p);
        return num_node(0, 0);
    }
    {
        MNode *n = node(N_TRIG);
        n->trig = (int16_t)k_trig[i].trig;
        next(p);
        if (k_trig[i].axis) {
            if (p->kind == K_ID && (!strcmp(p->tok, "x") || !strcmp(p->tok, "y"))) { n->axis = p->tok[0] == 'y'; next(p); }
        } else if (k_trig[i].args) {
            int want = k_trig[i].args, k = 0;
            if (want < 0 && !is_op(p, "(")) return n;      /* optional argument */
            if (!is_op(p, "(")) { fail(p, "expected ("); return n; }
            next(p);
            if (n->trig == T_CONST || n->trig == T_GETHITVAR) {   /* a name, not an expression */
                char buf[128] = "";
                while (p->kind != K_END && !is_op(p, ")")) {
                    if (strlen(buf) + strlen(p->tok) < sizeof buf - 1) strcat(buf, p->tok);
                    next(p);
                }
                n->str = strdup(buf);
            } else {
                MNode **slot[3] = { &n->a, &n->b, &n->c };
                for (;;) {
                    MNode *e = expr(p, 0);
                    if (k < 3) *slot[k] = e; else mexpr_free(e);
                    k++;
                    if (is_op(p, ",")) { next(p); continue; }
                    break;
                }
            }
            if (!is_op(p, ")")) fail(p, "expected )");
            next(p);
        }
        return n;
    }
}

static MNode *unary(P *p)
{
    MNode *n;
    if (p->failed) return num_node(0, 0);
    if (is_op(p, "-")) { next(p); n = node(N_NEG); n->a = unary(p); return n; }
    if (is_op(p, "+")) { next(p); return unary(p); }
    if (is_op(p, "!")) { next(p); n = node(N_NOT); n->a = unary(p); return n; }
    if (is_op(p, "~")) { next(p); n = node(N_BNOT); n->a = unary(p); return n; }
    if (p->kind == K_NUM) { n = num_node(p->num, p->isf); next(p); return n; }
    if (is_op(p, "(")) {
        next(p);
        n = expr(p, 0);
        if (!is_op(p, ")")) fail(p, "expected )");
        next(p);
        return n;
    }
    if (p->kind == K_ID) return trigger(p);
    if (p->kind == K_STR) { n = num_node(0, 0); next(p); return n; }
    fail(p, "expected a value");
    return num_node(0, 0);
}

/* After "symbol-trigger =": the symbol. HitDefAttr takes "SCA, NA, SA" (the commas belong to it). */
static void symbol_rhs(P *p, MNode *n)
{
    char buf[256] = "";
    if (p->kind == K_STR || p->kind == K_ID) {
        snprintf(buf, sizeof buf, "%s", p->tok);
        next(p);
        if (n->trig == T_HITDEFATTR)
            while (is_op(p, ",")) {
                const char *save = p->p;
                next(p);
                if (p->kind != K_ID) { p->p = save; p->kind = K_OP; strcpy(p->tok, ","); break; }
                if (strlen(buf) + strlen(p->tok) + 2 < sizeof buf) { strcat(buf, ","); strcat(buf, p->tok); }
                next(p);
            }
    } else fail(p, "expected a symbol");
    n->str = strdup(buf);
}

static int bin_level(P *p, int *bop)
{
    static const struct { const char *op; int level, bop; } k_ops[] = {
        { "||", 1, B_OR }, { "^^", 2, B_XOR_L }, { "&&", 3, B_AND }, { "|", 4, B_BOR }, { "^", 5, B_BXOR },
        { "&", 6, B_BAND }, { "=", 7, B_EQ }, { "!=", 7, B_NE }, { "<", 8, B_LT }, { "<=", 8, B_LE }, { ">", 8, B_GT },
        { ">=", 8, B_GE }, { "+", 9, B_ADD }, { "-", 9, B_SUB }, { "*", 10, B_MUL }, { "/", 10, B_DIV }, { "%", 10, B_MOD },
        { "**", 11, B_POW },
    };
    int i;
    if (p->kind != K_OP) return 0;
    for (i = 0; i < (int)(sizeof k_ops / sizeof k_ops[0]); i++)
        if (!strcmp(p->tok, k_ops[i].op)) { *bop = k_ops[i].bop; return k_ops[i].level; }
    return 0;
}

static MNode *expr(P *p, int min)
{
    MNode *l = unary(p);
    if (is_op(p, ":=") && l->op == N_TRIG && (l->trig == T_VAR || l->trig == T_FVAR || l->trig == T_SYSVAR || l->trig == T_SYSFVAR)) {
        /* Var(3) := value: the value up to the next &&, ||, ^^ ("1 || Var(3) := X || Var(4) := Y" sets both) */
        MNode *n = node(N_ASSIGN);
        next(p);
        n->a = l;
        n->b = expr(p, 3);
        l = n;
    }
    for (;;) {
        int bop, lv = bin_level(p, &bop);
        if (!lv || lv <= min || p->failed) break;
        next(p);
        if (bop == B_EQ || bop == B_NE) {
            MNode **in = &l;   /* the trigger compared: inside its redirections ("EnemyNear, MoveType = A") */
            while ((*in)->op == N_REDIR && (*in)->b) in = &(*in)->b;
            if ((*in)->op == N_TRIG && mexpr_trig_is_symbol((*in)->trig)) {     /* StateType = A */
                MNode *n = node(N_SYMCMP);
                n->trig = (*in)->trig;
                n->neg = bop == B_NE;
                mexpr_free(*in);
                symbol_rhs(p, n);
                *in = n;
                continue;
            }
            if ((*in)->op == N_TRIG && (*in)->trig == T_ANIMELEM) {              /* AnimElem = 3, >= 2 */
                MNode *n = node(N_ANIMELEM);
                mexpr_free(*in);
                n->neg = bop == B_NE;
                n->a = expr(p, 8);
                n->bop = B_EQ;
                if (is_op(p, ",")) {
                    int b2;
                    next(p);
                    if (bin_level(p, &b2) == 7 || bin_level(p, &b2) == 8) { n->bop = (uint8_t)b2; next(p); }
                    n->b = expr(p, 8);
                } else {   /* "AnimElem = 2 > 0", no comma (MUGEN reads it as "AnimElem = 2, > 0") */
                    int b2, lv = bin_level(p, &b2);
                    if ((lv == 7 || lv == 8) && b2 != B_EQ && b2 != B_NE) { n->bop = (uint8_t)b2; next(p); n->b = expr(p, 8); }
                }
                *in = n;
                continue;
            }
            if (is_op(p, "[") || is_op(p, "(")) {                         /* an interval, or a parenthesis */
                const char *save = p->p;
                int lo_open = is_op(p, "(");
                MNode *a, *b;
                next(p);
                a = expr(p, 0);
                if (is_op(p, ",")) {
                    MNode *n = node(N_RANGE);
                    next(p);
                    b = expr(p, 0);
                    n->lo_open = (uint8_t)lo_open;
                    n->hi_open = is_op(p, ")");
                    if (!is_op(p, ")") && !is_op(p, "]")) fail(p, "expected ] or )");
                    next(p);
                    n->neg = bop == B_NE;
                    n->a = l; n->b = a; n->c = b;
                    l = n;
                    continue;
                }
                /* a parenthesis after all: parse again as an ordinary operand */
                mexpr_free(a);
                p->p = save; p->kind = K_OP; strcpy(p->tok, lo_open ? "(" : "[");
                if (!lo_open) { fail(p, "bad interval"); break; }
            }
        }
        {
            MNode *n = node(N_BIN);
            n->bop = (uint8_t)bop;
            n->a = l;
            n->b = expr(p, bop == B_POW ? lv - 1 : lv);   /* ** to the right */
            l = n;
        }
    }
    return l;
}

MNode *mexpr_parse(const char *text, char *err, size_t errn)
{
    P p;
    MNode *n;
    memset(&p, 0, sizeof p);
    p.s = p.p = text;
    p.err = err; p.errn = errn;
    if (err && errn) err[0] = 0;
    next(&p);
    n = expr(&p, 0);
    if (!p.failed && p.kind != K_END) fail(&p, "unexpected text");
    return n;
}
