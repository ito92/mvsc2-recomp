/*
 * mugen_load.c -- a character from its .def: the sprites, sounds, palettes, animations (.air), commands (.cmd) and
 * states (.cmd's, .cns, the st files, then the common states for the numbers it leaves out: mugen_common.c).
 *
 * A state number defined twice keeps the first definition (the character's files are read before the common ones).
 * Paths in a .def are relative to its folder and, as made on Windows, may differ in case from the files: they are
 * looked up without regard to case.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <dirent.h>
#include <strings.h>
#endif
#include "mugen_int.h"

int mugen_log_on;
void mugen_set_log(int on) { mugen_log_on = on; }

/* <dir>/<rel>, the case of each part matched to what is on disk */
static void resolve(char *out, size_t n, const char *dir, const char *rel)
{
    char path[1024], part[256];
    const char *p = rel;
    snprintf(path, sizeof path, "%s", dir);
    while (*p == ' ' || *p == '"') p++;
    while (*p) {
        size_t k = 0;
        while (*p && *p != '/' && *p != '\\' && k < sizeof part - 1) part[k++] = *p++;
        while (k && (part[k - 1] == ' ' || part[k - 1] == '"' || part[k - 1] == '\r')) k--;
        part[k] = 0;
        if (*p) p++;
        if (!k || !strcmp(part, ".")) continue;
#ifndef _WIN32
        {
            DIR *d = opendir(path);
            struct dirent *e;
            int found = 0;
            if (d) {
                while ((e = readdir(d)) != NULL) if (!strcasecmp(e->d_name, part)) { snprintf(part, sizeof part, "%s", e->d_name); found = 1; break; }
                closedir(d);
            }
            (void)found;
        }
#endif
        {
            size_t l = strlen(path);
            snprintf(path + l, sizeof path - l, "/%s", part);
        }
    }
    snprintf(out, n, "%s", path);
}

/* ---- animations ------------------------------------------------------------------------------------------------- */

static int parse_ints(const char *s, int *v, int max)
{
    int n = 0;
    while (*s && n < max) {
        char *e;
        long x;
        while (*s == ' ' || *s == '\t' || *s == ',') s++;
        if (!*s) break;
        x = strtol(s, &e, 10);
        if (e == s) break;
        v[n++] = (int)x;
        s = e;
    }
    return n;
}

static int anim_cmp(const void *a, const void *b) { return ((const MugenAnim *)a)->no - ((const MugenAnim *)b)->no; }

static MugenBox *boxes_copy(const MugenBox *b, int n)
{
    MugenBox *r;
    if (!n) return NULL;
    r = (MugenBox *)malloc((size_t)n * sizeof *r);
    memcpy(r, b, (size_t)n * sizeof *r);
    return r;
}

static void trans_parse(const char *t, MugenFrame *f)
{
    char u[32];
    size_t i;
    for (i = 0; t[i] && i < sizeof u - 1; i++) u[i] = (char)toupper((unsigned char)t[i]);
    u[i] = 0;
    f->src = 256; f->dst = 256;
    if (!strcmp(u, "A")) f->trans = 1;
    else if (!strcmp(u, "A1")) { f->trans = 3; f->src = 256; f->dst = 128; }
    else if (!strcmp(u, "S")) f->trans = 2;
    else if (u[0] == 'A' && u[1] == 'S') {
        const char *d = strchr(u, 'D');
        f->trans = 3;
        f->src = atoi(u + 2);
        f->dst = d ? atoi(d + 1) : 256;
    }
}

int mload_air(MugenAnim **out, const MugenIni *ini)
{
    int i, n = 0;
    MugenAnim *a = (MugenAnim *)calloc((size_t)ini->n + 1, sizeof *a);
    for (i = 0; i < ini->n; i++) {
        const MugenSection *s = &ini->sec[i];
        MugenAnim *an;
        MugenBox def1[32], def2[32], one1[32], one2[32];
        int nd1 = 0, nd2 = 0, no1 = -1, no2 = -1, cap = 0, k, *cur_n = NULL, cur_max = 0;
        MugenBox *cur = NULL;
        if (strncasecmp(s->name, "begin action", 12)) continue;
        an = &a[n++];
        an->no = atoi(s->name + 12);
        an->loop = 0;
        for (k = 0; k < s->n; k++) {
            const char *key = s->kv[k].key, *val = s->kv[k].val;
            if (!strncasecmp(key, "clsn", 4)) {
                int which = key[4] == '1' ? 1 : 2;
                if (!val) {                                   /* Clsn2Default: 3 / Clsn1: 2 */
                    const char *c = strchr(key, ':');
                    int cnt = c ? atoi(c + 1) : 0, isdef = strncasecmp(key + 5, "default", 7) == 0;
                    if (cnt > 32) cnt = 32;
                    if (isdef) { if (which == 1) { nd1 = 0; cur = def1; cur_n = &nd1; } else { nd2 = 0; cur = def2; cur_n = &nd2; } }
                    else if (which == 1) { no1 = 0; cur = one1; cur_n = &no1; }
                    else { no2 = 0; cur = one2; cur_n = &no2; }
                    cur_max = cnt;
                } else if (cur && cur_n && *cur_n < cur_max) {   /* Clsn2[0] = x1, y1, x2, y2 */
                    int v[4];
                    if (parse_ints(val, v, 4) == 4) {
                        MugenBox b = { v[0] < v[2] ? v[0] : v[2], v[1] < v[3] ? v[1] : v[3], v[0] < v[2] ? v[2] : v[0], v[1] < v[3] ? v[3] : v[1] };
                        cur[(*cur_n)++] = b;
                    }
                }
                continue;
            }
            if (!val && !strncasecmp(key, "loopstart", 9)) { an->loop = an->n; continue; }
            if (!val && (isdigit((unsigned char)key[0]) || key[0] == '-')) {   /* group, image, x, y, time, flip, trans */
                int v[5] = { 0, 0, 0, 0, 1 }, f = 0;
                const char *rest = key;
                MugenFrame *fr;
                char flip[16] = "", trans[32] = "";
                for (f = 0; f < 5; f++) {
                    char *e;
                    while (*rest == ' ' || *rest == '\t') rest++;
                    v[f] = (int)strtol(rest, &e, 10);
                    if (e == rest) break;
                    rest = e;
                    while (*rest == ' ' || *rest == '\t') rest++;
                    if (*rest == ',') rest++; else { f++; break; }
                }
                if (f < 5) { if (f < 2) continue; }
                /* flip and trans: the next two comma separated words */
                {
                    const char *c = rest;
                    size_t m = 0;
                    while (*c == ' ' || *c == '\t') c++;
                    while (*c && *c != ',' && m < sizeof flip - 1) { if (*c != ' ') flip[m++] = *c; c++; }
                    flip[m] = 0;
                    if (*c == ',') {
                        c++; m = 0;
                        while (*c == ' ' || *c == '\t') c++;
                        while (*c && *c != ',' && m < sizeof trans - 1) { if (*c != ' ') trans[m++] = *c; c++; }
                        trans[m] = 0;
                    }
                }
                if (an->n == cap) { cap = cap ? cap * 2 : 8; an->f = (MugenFrame *)realloc(an->f, (size_t)cap * sizeof *an->f); }
                fr = &an->f[an->n++];
                memset(fr, 0, sizeof *fr);
                fr->group = v[0]; fr->image = v[1]; fr->x = v[2]; fr->y = v[3]; fr->time = v[4];
                if (strchr(flip, 'H') || strchr(flip, 'h')) fr->flip |= 1;
                if (strchr(flip, 'V') || strchr(flip, 'v')) fr->flip |= 2;
                fr->src = fr->dst = 256;
                if (trans[0]) trans_parse(trans, fr);
                if (no1 >= 0) { fr->n1 = no1; fr->clsn1 = boxes_copy(one1, no1); no1 = -1; }
                else { fr->n1 = nd1; fr->clsn1 = boxes_copy(def1, nd1); }
                if (no2 >= 0) { fr->n2 = no2; fr->clsn2 = boxes_copy(one2, no2); no2 = -1; }
                else { fr->n2 = nd2; fr->clsn2 = boxes_copy(def2, nd2); }
                cur = NULL;
            }
        }
        if (an->loop >= an->n) an->loop = 0;
        an->total = 0;
        for (k = 0; k < an->n; k++) { if (an->f[k].time < 0) { an->total = -1; break; } an->total += an->f[k].time; }
        if (!an->n) n--;
    }
    qsort(a, (size_t)n, sizeof *a, anim_cmp);
    *out = a;
    return n;
}

const MugenAnim *manim_find(const MugenAnim *a, int n, int no)
{
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (a[mid].no == no) return &a[mid];
        if (a[mid].no < no) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

/* ---- controllers -------------------------------------------------------------------------------------------------- */

static const char *const k_ctrl_names[C_COUNT] = {
    "null", "changestate", "selfstate", "changeanim", "changeanim2", "playsnd", "stopsnd", "hitdef", "velset", "veladd",
    "velmul", "posset", "posadd", "posfreeze", "ctrlset", "varset", "varadd", "varrandom", "varrangeset", "turn",
    "explod", "removeexplod", "modifyexplod", "helper", "destroyself", "parentvarset", "parentvaradd", "afterimage",
    "afterimagetime", "palfx", "allpalfx", "bgpalfx", "envshake", "assertspecial", "nothitby", "hitby", "targetbind",
    "bindtotarget", "bindtoroot", "bindtoparent", "targetstate", "targetlifeadd", "targetvelset", "targetveladd",
    "targetfacing", "targetpoweradd", "targetdrop", "lifeadd", "lifeset", "poweradd", "powerset", "superpause",
    "pause", "screenbound", "makedust", "gravity", "hitvelset", "hitfallvel", "hitfalldamage", "hitfallset",
    "fallenvshake", "sprpriority", "width", "angledraw", "angleset", "angleadd", "anglemul", "statetypeset",
    "movehitreset", "hitadd", "trans", "playerpush", "attackmulset", "defencemulset", "gamemakeanim", "projectile",
    "reversaldef", "envcolor", "offset", "hitoverride", "attackdist", "sndpan", "remappal", "",
};

int mctrl_type(const char *name)
{
    int i;
    char n[64];
    size_t k = 0;
    while (*name && k < sizeof n - 1) { if (*name != ' ' && *name != '\t') n[k++] = (char)tolower((unsigned char)*name); name++; }
    n[k] = 0;
    for (i = 0; i < C_IGNORED; i++) if (!strcmp(n, k_ctrl_names[i])) return i;
    if (!strcmp(n, "forcefeedback") || !strcmp(n, "displaytoclipboard") || !strcmp(n, "appendtoclipboard") ||
        !strcmp(n, "clearclipboard") || !strcmp(n, "victoryquote") || !strcmp(n, "bgpalfx")) return C_IGNORED;
    return -1;
}

MParam *mctrl_param(const MCtrl *c, const char *key)
{
    int i;
    for (i = 0; i < c->nparams; i++) if (!strcasecmp(c->p[i].key, key)) return &c->p[i];
    return NULL;
}

/* A parameter's values, split at the commas outside parentheses and quotes, compiled once. */
MNode **mparam_ex(MParam *p)
{
    if (p->nex < 0) {
        char buf[1024], err[160];
        const char *s = p->raw;
        int depth = 0, inq = 0, cap = 4;
        size_t k = 0;
        p->nex = 0;
        p->ex = (MNode **)calloc((size_t)cap, sizeof *p->ex);
        for (;; s++) {
            if (!*s || (*s == ',' && !depth && !inq)) {
                buf[k] = 0;
                if (p->nex == cap) { cap *= 2; p->ex = (MNode **)realloc(p->ex, (size_t)cap * sizeof *p->ex); }
                {
                    char *t = buf;
                    while (*t == ' ') t++;
                    p->ex[p->nex++] = *t ? mexpr_parse(t, err, sizeof err) : NULL;
                    if (*t && err[0]) MLOG("[MUGEN] parameter %s = %s: %s\n", p->key, p->raw, err);
                }
                k = 0;
                if (!*s) break;
                continue;
            }
            if (*s == '"') inq = !inq;
            if (*s == '(' || *s == '[') depth++;
            if ((*s == ')' || *s == ']') && depth) depth--;
            if (k < sizeof buf - 1) buf[k++] = *s;
        }
        if (p->nex == 1 && !p->ex[0]) p->nex = 0;
    }
    return p->ex;
}

static MNode *parse_or_log(const char *text, const char *file, int line)
{
    char err[200];
    MNode *n = mexpr_parse(text, err, sizeof err);
    if (err[0]) MLOG("[MUGEN] %s:%d: %s: %s\n", file, line, text, err);
    return n;
}

static int st_cmp(const void *a, const void *b) { return ((const MStatedef *)a)->no - ((const MStatedef *)b)->no; }

static char sd_letter(const char *v)
{
    while (*v == ' ') v++;
    return (char)toupper((unsigned char)*v);
}

/* The [Statedef n] and [State n, ...] sections of one file. Statedefs already known are skipped (with their
 * controllers). */
int mload_states(MugenDef *d, const MugenIni *ini, const char *file, int allow_override)
{
    int i, cap = d->nstate, added = 0;
    MStatedef *cur = NULL;
    (void)allow_override;
    for (i = 0; i < ini->n; i++) {
        const MugenSection *s = &ini->sec[i];
        int k;
        if (!strncasecmp(s->name, "statedef", 8)) {
            int no = atoi(s->name + 8), j;
            cur = NULL;
            for (j = 0; j < d->nstate; j++) if (d->st[j].no == no) break;
            if (j < d->nstate) continue;                           /* already defined: the first one stands */
            if (d->nstate == cap || !d->st) { cap = cap ? cap * 2 : 256; d->st = (MStatedef *)realloc(d->st, (size_t)cap * sizeof *d->st); }
            cur = &d->st[d->nstate++];
            memset(cur, 0, sizeof *cur);
            cur->no = no;
            added++;
            for (k = 0; k < s->n; k++) {
                const char *key = s->kv[k].key, *val = s->kv[k].val;
                if (!val) continue;
                if (!strcasecmp(key, "type")) cur->type = sd_letter(val);
                else if (!strcasecmp(key, "movetype")) cur->movetype = sd_letter(val);
                else if (!strcasecmp(key, "physics")) cur->physics = sd_letter(val);
                else if (!strcasecmp(key, "anim")) cur->anim = parse_or_log(val, file, s->kv[k].line);
                else if (!strcasecmp(key, "ctrl")) cur->ctrl = parse_or_log(val, file, s->kv[k].line);
                else if (!strcasecmp(key, "poweradd")) cur->poweradd = parse_or_log(val, file, s->kv[k].line);
                else if (!strcasecmp(key, "juggle")) cur->juggle = parse_or_log(val, file, s->kv[k].line);
                else if (!strcasecmp(key, "facep2")) cur->facep2 = parse_or_log(val, file, s->kv[k].line);
                else if (!strcasecmp(key, "sprpriority")) cur->sprpriority = parse_or_log(val, file, s->kv[k].line);
                else if (!strcasecmp(key, "hitdefpersist")) cur->hitdefpersist = atoi(val);
                else if (!strcasecmp(key, "movehitpersist")) cur->movehitpersist = atoi(val);
                else if (!strcasecmp(key, "hitcountpersist")) cur->hitcountpersist = atoi(val);
                else if (!strcasecmp(key, "velset")) {
                    char buf[256], *c;
                    snprintf(buf, sizeof buf, "%s", val);
                    c = strchr(buf, ',');
                    if (c) *c = 0;
                    cur->velx = parse_or_log(buf, file, s->kv[k].line);
                    if (c) { char *c2 = strchr(c + 1, ','); if (c2) *c2 = 0; cur->vely = parse_or_log(c + 1, file, s->kv[k].line); }
                    cur->has_velset = 1;
                }
            }
            continue;
        }
        if (!strncasecmp(s->name, "state ", 6) || !strncasecmp(s->name, "state\t", 6)) {
            MCtrl c;
            int type = -1;
            if (!cur) continue;
            memset(&c, 0, sizeof c);
            c.line = s->line;
            c.file = file;
            for (k = 0; k < s->n; k++) {
                const char *key = s->kv[k].key, *val = s->kv[k].val;
                if (!val) continue;
                if (!strcasecmp(key, "type")) type = mctrl_type(val);
                else if (!strcasecmp(key, "triggerall")) {
                    c.tall = (MNode **)realloc(c.tall, (size_t)(c.ntall + 1) * sizeof *c.tall);
                    c.tall[c.ntall++] = parse_or_log(val, file, s->kv[k].line);
                } else if (!strncasecmp(key, "trigger", 7) && isdigit((unsigned char)key[7])) {
                    int g = atoi(key + 7);
                    if (g < 1 || g > 64) continue;
                    if (g > c.ngroups) {
                        c.g = (MTrigGroup *)realloc(c.g, (size_t)g * sizeof *c.g);
                        memset(c.g + c.ngroups, 0, (size_t)(g - c.ngroups) * sizeof *c.g);
                        c.ngroups = g;
                    }
                    c.g[g - 1].t = (MNode **)realloc(c.g[g - 1].t, (size_t)(c.g[g - 1].n + 1) * sizeof(MNode *));
                    c.g[g - 1].t[c.g[g - 1].n++] = parse_or_log(val, file, s->kv[k].line);
                } else if (!strcasecmp(key, "persistent")) c.persistent = parse_or_log(val, file, s->kv[k].line);
                else if (!strcasecmp(key, "ignorehitpause")) c.ignorehitpause = parse_or_log(val, file, s->kv[k].line);
                else {
                    MParam *p;
                    c.p = (MParam *)realloc(c.p, (size_t)(c.nparams + 1) * sizeof *c.p);
                    p = &c.p[c.nparams++];
                    memset(p, 0, sizeof *p);
                    snprintf(p->key, sizeof p->key, "%s", key);
                    {
                        char *r = s->kv[k].val;
                        /* S8000 / F60: a sound or animation from the character (S) or the common files (F) */
                        if ((r[0] == 'S' || r[0] == 's' || r[0] == 'F' || r[0] == 'f') && (isdigit((unsigned char)r[1]) || r[1] == ' ' || r[1] == '-')) {
                            p->prefix = toupper((unsigned char)r[0]);
                            r++;
                        }
                        p->raw = r;
                    }
                    p->nex = -1;
                }
            }
            if (type < 0) {
                MLOG("[MUGEN] %s:%d: unknown controller type, skipped\n", file, s->line);
                type = C_NULL;
            }
            c.type = type;
            c.index = d->nctrl_total++;
            cur->c = (MCtrl *)realloc(cur->c, (size_t)(cur->n + 1) * sizeof *cur->c);
            cur->c[cur->n++] = c;
        }
    }
    qsort(d->st, (size_t)d->nstate, sizeof *d->st, st_cmp);
    return added;
}

const MStatedef *mdef_state(const MugenDef *d, int no)
{
    int lo = 0, hi = d->nstate - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (d->st[mid].no == no) return &d->st[mid];
        if (d->st[mid].no < no) lo = mid + 1; else hi = mid - 1;
    }
    return NULL;
}

/* ---- commands ----------------------------------------------------------------------------------------------------- */

static int dir_bits(const char *s, size_t n)
{
    static const struct { const char *t; int b; } k[] = {
        { "DB", K_DB }, { "DF", K_DF }, { "UB", K_UB }, { "UF", K_UF }, { "B", K_B }, { "D", K_D }, { "F", K_F }, { "U", K_U },
    };
    int i;
    for (i = 0; i < 8; i++) if (strlen(k[i].t) == n && !strncmp(s, k[i].t, n)) return k[i].b;   /* B back, b a button */
    return 0;
}

static int btn_bit(char c)
{
    switch (c) {
    case 'a': return MUGEN_IN_A; case 'b': return MUGEN_IN_B; case 'c': return MUGEN_IN_C;
    case 'x': return MUGEN_IN_X; case 'y': return MUGEN_IN_Y; case 'z': return MUGEN_IN_Z; case 's': return MUGEN_IN_S;
    }
    return 0;
}

static void cmd_parse(MCommand *c, const char *text)
{
    const char *p = text;
    c->n = 0;
    while (*p && c->n < 16) {
        MCmdEl el;
        char item[64];
        size_t k = 0;
        memset(&el, 0, sizeof el);
        while (*p == ' ' || *p == '\t' || *p == '"') p++;
        while (*p && *p != ',' && k < sizeof item - 1) { if (*p != ' ' && *p != '\t' && *p != '"') item[k++] = *p; p++; }
        item[k] = 0;
        if (*p == ',') p++;
        if (!k) continue;
        {
            const char *q = item;
            /* prefixes: > ~ (with a charge time) / $ */
            for (;;) {
                if (*q == '>') { el.flags |= MK_NOGAP; q++; }
                else if (*q == '~') { el.flags |= MK_REL; q++; if (isdigit((unsigned char)*q)) { el.charge = atoi(q); while (isdigit((unsigned char)*q)) q++; } }
                else if (*q == '/') { el.flags |= MK_HOLD; q++; }
                else if (*q == '$') { el.flags |= MK_ANY; q++; }
                else break;
            }
            /* items joined by + */
            while (*q) {
                char one[16];
                size_t m = 0;
                while (*q == '+') q++;
                while (*q && *q != '+' && m < sizeof one - 1) one[m++] = *q++;
                one[m] = 0;
                if (!m) continue;
                if (one[0] == '$') { el.flags |= MK_ANY; memmove(one, one + 1, m); m--; }
                if (one[0] == '/') { el.flags |= MK_HOLD; memmove(one, one + 1, m); m--; }
                if (dir_bits(one, m)) el.dir = (uint8_t)dir_bits(one, m);
                else if (m == 1 && btn_bit(one[0])) el.btn |= (uint16_t)btn_bit(one[0]);
            }
        }
        c->el[c->n++] = el;
    }
}

static void load_cmd(MugenDef *d, const MugenIni *ini)
{
    int i, deft = 15, defb = 1;
    const MugenSection *s = mugen_ini_section(ini, "Defaults");
    if (s) {
        const char *v;
        if ((v = mugen_ini_get(s, "command.time"))) deft = atoi(v);
        if ((v = mugen_ini_get(s, "command.buffer.time"))) defb = atoi(v);
    }
    for (i = 0; i < ini->n; i++) {
        const MugenSection *c = &ini->sec[i];
        const char *v;
        MCommand *m;
        if (strcasecmp(c->name, "command")) continue;
        if (!(v = mugen_ini_get(c, "name"))) continue;
        d->cmd = (MCommand *)realloc(d->cmd, (size_t)(d->ncmd + 1) * sizeof *d->cmd);
        m = &d->cmd[d->ncmd++];
        memset(m, 0, sizeof *m);
        {
            size_t k = 0;
            while (*v == ' ' || *v == '"') v++;
            while (*v && *v != '"' && k < sizeof m->name - 1) m->name[k++] = *v++;
            m->name[k] = 0;
        }
        m->time = (v = mugen_ini_get(c, "time")) ? atoi(v) : deft;
        m->buffer_time = (v = mugen_ini_get(c, "buffer.time")) ? atoi(v) : defb;
        if (m->buffer_time < 1) m->buffer_time = 1;
        if ((v = mugen_ini_get(c, "command"))) cmd_parse(m, v);
    }
}

/* ---- constants ---------------------------------------------------------------------------------------------------- */

static void kset(MugenDef *d, const char *name, double v)
{
    int i;
    for (i = 0; i < d->nconst; i++) if (!strcasecmp(d->k[i].name, name)) { d->k[i].v = v; return; }
    d->k = (MConst *)realloc(d->k, (size_t)(d->nconst + 1) * sizeof *d->k);
    snprintf(d->k[d->nconst].name, sizeof d->k[0].name, "%s", name);
    d->k[d->nconst++].v = v;
}

double mdef_const(const MugenDef *d, const char *name, int *found)
{
    int i;
    for (i = 0; i < d->nconst; i++) if (!strcasecmp(d->k[i].name, name)) { if (found) *found = 1; return d->k[i].v; }
    if (found) *found = 0;
    return 0;
}

static void load_consts(MugenDef *d, const MugenIni *ini)
{
    static const char *const secs[] = { "data", "size", "velocity", "movement" };
    int s, k;
    for (s = 0; s < 4; s++) {
        const MugenSection *sec = mugen_ini_section(ini, secs[s]);
        if (!sec) continue;
        for (k = 0; k < sec->n; k++) {
            char name[48];
            const char *v = sec->kv[k].val, *c;
            double x, y;
            int two;
            if (!v) continue;
            x = atof(v);
            c = strchr(v, ',');
            two = c != NULL;
            y = c ? atof(c + 1) : 0;
            /* velocities, positions and offsets have .x and .y; the rest is one number */
            if (s == 2 || strstr(sec->kv[k].key, ".pos") || strstr(sec->kv[k].key, "offset") || two) {
                snprintf(name, sizeof name, "%s.%s.x", secs[s], sec->kv[k].key); kset(d, name, x);
                snprintf(name, sizeof name, "%s.%s.y", secs[s], sec->kv[k].key); kset(d, name, y);
                if (s == 3 || s == 0) { snprintf(name, sizeof name, "%s.%s", secs[s], sec->kv[k].key); kset(d, name, x); }
            } else {
                snprintf(name, sizeof name, "%s.%s", secs[s], sec->kv[k].key);
                kset(d, name, x);
            }
        }
    }
}

static double kget(MugenDef *d, const char *name, double def)
{
    int f;
    double v = mdef_const(d, name, &f);
    if (!f) { kset(d, name, def); return def; }
    return v;
}

static void engine_consts(MugenDef *d)
{
    d->life = (int)kget(d, "data.life", 1000);
    d->attack = (int)kget(d, "data.attack", 100);
    d->defence = (int)kget(d, "data.defence", 100);
    d->fall_defence_up = (int)kget(d, "data.fall.defence_up", 50);
    d->liedown_time = (int)kget(d, "data.liedown.time", 60);
    d->airjuggle = (int)kget(d, "data.airjuggle", 15);
    d->sparkno = (int)kget(d, "data.sparkno", 2);
    d->guard_sparkno = (int)kget(d, "data.guard.sparkno", 40);
    d->power_max = (int)kget(d, "data.power", 3000);
    d->xscale = kget(d, "size.xscale", 1);
    d->yscale = kget(d, "size.yscale", 1);
    d->ground_back = kget(d, "size.ground.back", 15);
    d->ground_front = kget(d, "size.ground.front", 16);
    d->air_back = kget(d, "size.air.back", 12);
    d->air_front = kget(d, "size.air.front", 12);
    d->height = kget(d, "size.height", 60);
    kget(d, "size.attack.dist", 160);
    kget(d, "size.proj.attack.dist", 90);
    kget(d, "size.head.pos.x", -5); kget(d, "size.head.pos.y", -90);
    kget(d, "size.mid.pos.x", -5); kget(d, "size.mid.pos.y", -60);
    kget(d, "size.shadowoffset", 0);
    d->walk_fwd = kget(d, "velocity.walk.fwd.x", 2.4);
    d->walk_back = kget(d, "velocity.walk.back.x", -2.2);
    d->run_fwd_x = kget(d, "velocity.run.fwd.x", 4.6);
    d->run_fwd_y = kget(d, "velocity.run.fwd.y", 0);
    d->run_back_x = kget(d, "velocity.run.back.x", -4.5);
    d->run_back_y = kget(d, "velocity.run.back.y", -3.8);
    d->jump_y = kget(d, "velocity.jump.y", -8.4);
    d->jump_neu = kget(d, "velocity.jump.neu.x", 0);
    d->jump_back = kget(d, "velocity.jump.back.x", -2.55);
    d->jump_fwd = kget(d, "velocity.jump.fwd.x", 2.5);
    d->runjump_back_x = kget(d, "velocity.runjump.back.x", -2.55);
    d->runjump_back_y = kget(d, "velocity.runjump.back.y", -8.1);
    d->runjump_fwd_x = kget(d, "velocity.runjump.fwd.x", 4);
    d->runjump_fwd_y = kget(d, "velocity.runjump.fwd.y", -8.1);
    d->airjump_neu = kget(d, "velocity.airjump.neu.x", 0);
    d->airjump_back = kget(d, "velocity.airjump.back.x", -2.55);
    d->airjump_fwd = kget(d, "velocity.airjump.fwd.x", 2.5);
    d->airjump_y = kget(d, "velocity.airjump.y", -8.1);
    /* velocity.jump.y as MUGEN writes it: "jump.neu = 0,-8.4" gives jump.neu.y, which is the jump's y */
    {
        int f;
        double v = mdef_const(d, "velocity.jump.neu.y", &f);
        if (f && v) { d->jump_y = v; kset(d, "velocity.jump.y", v); }
        v = mdef_const(d, "velocity.airjump.neu.y", &f);
        if (f && v) { d->airjump_y = v; kset(d, "velocity.airjump.y", v); }
        v = mdef_const(d, "velocity.runjump.fwd.y", &f);   /* velocity.runjump.y: the running jump's y (MUGEN 1.0) */
        kset(d, "velocity.runjump.y", f && v ? v : d->jump_y);
    }
    d->airjump_num = (int)kget(d, "movement.airjump.num", 1);
    d->airjump_height = kget(d, "movement.airjump.height", 35);
    d->yaccel = kget(d, "movement.yaccel", 0.44);
    d->stand_friction = kget(d, "movement.stand.friction", 0.85);
    d->crouch_friction = kget(d, "movement.crouch.friction", 0.82);
    kget(d, "movement.stand.friction.threshold", 2);
    kget(d, "movement.crouch.friction.threshold", 0.05);
    kget(d, "movement.jump.changeanim.threshold", 0);
    kget(d, "movement.air.gethit.groundlevel", 25);
    kget(d, "movement.air.gethit.groundrecover.ground.threshold", -20);
    kget(d, "movement.air.gethit.groundrecover.groundlevel", 10);
    kget(d, "movement.air.gethit.airrecover.threshold", -1);
    kget(d, "movement.air.gethit.airrecover.yaccel", 0.35);
    kget(d, "movement.air.gethit.trip.groundlevel", 15);
    kget(d, "movement.down.bounce.offset.x", 0);
    kget(d, "movement.down.bounce.offset.y", 20);
    kget(d, "movement.down.bounce.yaccel", 0.4);
    kget(d, "movement.down.bounce.groundlevel", 12);
    kget(d, "movement.down.friction.threshold", 0.05);
    kget(d, "movement.air.gethit.airrecover.mul.x", 0.5);
    kget(d, "movement.air.gethit.airrecover.mul.y", 0.2);
    kget(d, "movement.air.gethit.airrecover.add.x", 0);
    kget(d, "movement.air.gethit.airrecover.add.y", -4.5);
    kget(d, "movement.air.gethit.airrecover.back", -1);
    kget(d, "movement.air.gethit.airrecover.fwd", 0);
    kget(d, "movement.air.gethit.airrecover.up", -2);
    kget(d, "movement.air.gethit.airrecover.down", 1.5);
}

/* ---- the .def ---------------------------------------------------------------------------------------------------- */

static void copy_quoted(char *out, size_t n, const char *v)
{
    size_t k = 0;
    if (!v) { out[0] = 0; return; }
    while (*v == ' ' || *v == '"') v++;
    while (*v && *v != '"' && k < n - 1) out[k++] = *v++;
    while (k && out[k - 1] == ' ') k--;
    out[k] = 0;
}

static int load_state_file(MugenDef *d, const char *path, const char **done, int *ndone)
{
    int i;
    MugenIni *ini;
    for (i = 0; i < *ndone; i++) if (!strcasecmp(done[i], path)) return 1;   /* the same file twice (cns = st) */
    if (d->nfiles >= (int)(sizeof d->files / sizeof d->files[0])) return -1;
    ini = &d->files[d->nfiles];
    if (mugen_ini_load(ini, path) != 0) { MLOG("[MUGEN] cannot read %s\n", path); return -1; }
    d->nfiles++;
    done[(*ndone)++] = strdup(path);
    {
        int added = mload_states(d, ini, path, 0);
        MLOG("[MUGEN] %s: %d states\n", path, added);
    }
    return 0;
}

MugenDef *mugen_def_load(const char *def_path, char *err, size_t errn)
{
    MugenDef *d = (MugenDef *)calloc(1, sizeof *d);
    MugenIni def;
    const MugenSection *info, *files;
    char path[1024];
    const char *v, *done[16];
    int ndone = 0, i;
    if (err && errn) err[0] = 0;
    if (mugen_ini_load(&def, def_path) != 0) { snprintf(err, errn, "cannot read %s", def_path); free(d); return NULL; }
    snprintf(d->dir, sizeof d->dir, "%s", def_path);
    {
        char *sl = strrchr(d->dir, '/');
        if (sl) *sl = 0; else strcpy(d->dir, ".");
    }
    info = mugen_ini_section(&def, "Info");
    files = mugen_ini_section(&def, "Files");
    copy_quoted(d->name, sizeof d->name, mugen_ini_get(info, "name"));
    copy_quoted(d->displayname, sizeof d->displayname, mugen_ini_get(info, "displayname"));
    copy_quoted(d->author, sizeof d->author, mugen_ini_get(info, "author"));
    if (!d->displayname[0]) snprintf(d->displayname, sizeof d->displayname, "%s", d->name);
    if (!files) { snprintf(err, errn, "%s has no [Files]", def_path); mugen_ini_free(&def); free(d); return NULL; }

    if ((v = mugen_ini_get(files, "sprite"))) {
        resolve(path, sizeof path, d->dir, v);
        if (mugen_sff_load(&d->sff, path) != 0) { snprintf(err, errn, "cannot read the sprites %s (SFF version 1, or 2 without PNG images)", path); }
    }
    if ((v = mugen_ini_get(files, "sound"))) { resolve(path, sizeof path, d->dir, v); mugen_snd_load(&d->snd, path); }
    if ((v = mugen_ini_get(files, "anim"))) {
        MugenIni air;
        resolve(path, sizeof path, d->dir, v);
        if (mugen_ini_load(&air, path) == 0) { d->nanim = mload_air(&d->anim, &air); mugen_ini_free(&air); }
        else snprintf(err, errn, "cannot read the animations %s", path);
    }
    for (i = 0; i < 12; i++) {
        char key[8];
        snprintf(key, sizeof key, "pal%d", i + 1);
        if ((v = mugen_ini_get(files, key))) {
            resolve(path, sizeof path, d->dir, v);
            d->pal_ok[i] = mugen_act_load(d->pal[i], path) == 0;
            if (d->pal_ok[i]) d->npal = i + 1;
        }
        if (!d->pal_ok[i]) {   /* SFF v2: its own palette 1,i+1 */
            int k = mugen_sff_palette(&d->sff, 1, i + 1);
            if (k >= 0) { memcpy(d->pal[i], d->sff.pals[k], 768); d->pal_ok[i] = 1; d->npal = i + 1; }
        }
    }
    /* the states: the .cmd's, the .cns, st, st1..st9; then the common ones */
    if ((v = mugen_ini_get(files, "cmd"))) {
        resolve(path, sizeof path, d->dir, v);
        if (d->nfiles < (int)(sizeof d->files / sizeof d->files[0]) && mugen_ini_load(&d->files[d->nfiles], path) == 0) {
            load_cmd(d, &d->files[d->nfiles]);
            {   /* the spare ones, empty (never on) */
                int k;
                d->cmd = (MCommand *)realloc(d->cmd, (size_t)(d->ncmd + MUGEN_EXTRA_CMDS) * sizeof *d->cmd);
                d->cmd_extra = d->ncmd;
                for (k = 0; k < MUGEN_EXTRA_CMDS; k++) memset(&d->cmd[d->ncmd++], 0, sizeof *d->cmd);
            }
            mload_states(d, &d->files[d->nfiles], strdup(path), 0);
            done[ndone++] = strdup(path);
            d->nfiles++;
        }
    }
    if ((v = mugen_ini_get(files, "cns"))) {
        resolve(path, sizeof path, d->dir, v);
        int r = load_state_file(d, path, done, &ndone);
        if (r == 0) load_consts(d, &d->files[d->nfiles - 1]);
        else if (r == 1)                                       /* already read (as the .cmd): its constants */
            for (i = 0; i < d->nfiles; i++) if (mugen_ini_section(&d->files[i], "Data")) load_consts(d, &d->files[i]);
    }
    {
        static const char *const keys[] = { "st", "st0", "st1", "st2", "st3", "st4", "st5", "st6", "st7", "st8", "st9" };
        for (i = 0; i < (int)(sizeof keys / sizeof keys[0]); i++)
            if ((v = mugen_ini_get(files, keys[i]))) { resolve(path, sizeof path, d->dir, v); load_state_file(d, path, done, &ndone); }
    }
    {   /* the common states, for the numbers the character leaves out */
        static MugenIni common;
        static int common_ok;
        if (!common_ok) common_ok = mugen_ini_parse(&common, mugen_common_cns) == 0 ? 1 : -1;
        if (common_ok > 0) { int nst = mload_states(d, &common, "common", 0); MLOG("[MUGEN] common states: %d\n", nst); }
    }
    engine_consts(d);
    for (i = 0; i < ndone; i++) free((void *)done[i]);
    mugen_ini_free(&def);
    if (!d->nanim || !d->sff.n) {
        if (err && !err[0]) snprintf(err, errn, "no sprites or animations");
        mugen_def_free(d);
        return NULL;
    }
    MLOG("[MUGEN] %s: %d sprites, %d sounds, %d animations, %d states, %d commands, %d palettes\n", d->displayname,
         d->sff.n, d->snd.n, d->nanim, d->nstate, d->ncmd, d->npal);
    return d;
}

void mugen_def_free(MugenDef *d)
{
    int i;
    if (!d) return;
    mugen_sff_free(&d->sff);
    mugen_snd_free(&d->snd);
    for (i = 0; i < d->nanim; i++) {
        int k;
        for (k = 0; k < d->anim[i].n; k++) { free(d->anim[i].f[k].clsn1); free(d->anim[i].f[k].clsn2); }
        free(d->anim[i].f);
    }
    free(d->anim);
    /* (the states' trees are kept: a character is loaded once per run) */
    for (i = 0; i < d->nfiles; i++) mugen_ini_free(&d->files[i]);
    free(d->cmd);
    free(d->k);
    free(d);
}

const char *mugen_def_name(const MugenDef *d) { return d->displayname; }
int mugen_def_hit_states(const MugenDef *d, int *out, int max)   /* the states with a HitDef or a Projectile, ascending */
{
    int i, j, n = 0;
    for (i = 0; i < d->nstate && n < max; i++)
        for (j = 0; j < d->st[i].n; j++)
            if (d->st[i].c[j].type == C_HITDEF || d->st[i].c[j].type == C_PROJECTILE) { out[n++] = d->st[i].no; break; }
    for (i = 1; i < n; i++) { int v = out[i], k = i; while (k > 0 && out[k - 1] > v) { out[k] = out[k - 1]; k--; } out[k] = v; }
    return n;
}
const MugenSff *mugen_def_sff(const MugenDef *d) { return &d->sff; }
const MugenAnim *mugen_def_anim(const MugenDef *d, int no) { return manim_find(d->anim, d->nanim, no); }

int mugen_def_set_command(MugenDef *d, int k, const char *name, const char *text, int time)
{
    MCommand *m;
    if (k < 0 || k >= MUGEN_EXTRA_CMDS || d->cmd_extra + k >= d->ncmd || !d->cmd_extra) return -1;
    m = &d->cmd[d->cmd_extra + k];
    memset(m, 0, sizeof *m);
    if (!name || !text) return 0;
    snprintf(m->name, sizeof m->name, "%s", name);
    m->time = time > 0 ? time : 15;
    m->buffer_time = 1;
    cmd_parse(m, text);
    return m->n > 0 ? 0 : -1;
}
