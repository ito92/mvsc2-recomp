/*
 * mugen_files.c -- MUGEN's files: text files of [sections] (.def .cmd .cns .air), sprites (.sff version 1, PCX images),
 * palettes (.act) and sounds (.snd).
 *
 * SFF v1: a 512-byte header ("ElecbyteSpr\0", version, u32 groups, u32 images, u32 first subfile, u32 subheader size,
 * u8 palette type), then subfiles: u32 next, u32 length, s16 axis x, s16 axis y, u16 group, u16 image, u16 linked index
 * (a length of 0: the same image as that one), u8 same palette as the previous image, 13 bytes of comment, then a PCX
 * file (8 bits, RLE), whose 768-byte palette closes it when it has its own. A character's own palette is the one its
 * sprite 0,0 starts (the portraits, group 9000, keep theirs): an .act replaces that one. An .act lists its 256 colors
 * last first.
 * SFF v2 (MUGEN 1.0 on): a 512-byte header ("ElecbyteSpr\0", version 0,0,0,2 at 12), then at 36: u32 first sprite node,
 * u32 sprites, u32 first palette node, u32 palettes, u32 ldata offset, u32 ldata length, u32 tdata offset, u32 length.
 * A sprite node (28 bytes): u16 group, u16 image, u16 w, u16 h, s16 axis x, s16 axis y, u16 linked index, u8 format
 * (0 raw, 1 linked, 2 RLE8, 3 RLE5, 4 LZ5, 10..12 PNG: not read), u8 colour depth, u32 offset (into ldata, or tdata
 * when flags bit 0), u32 length (0: linked), u16 palette index, u16 flags. Compressed data starts with its u32 size.
 * A palette node (16 bytes): u16 group, u16 item, u16 colours, u16 linked index, u32 ldata offset, u32 length (0:
 * linked); its colours are R, G, B, unused. The character's own palettes are 1,1 to 1,12; a sprite of palette 1,1
 * takes the one picked.
 * SND: a 512-byte header ("ElecbyteSnd\0", version, u32 sounds, u32 first subfile), then subfiles: u32 next, u32 length,
 * u32 group, u32 sample, then a WAV file of that length.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mugen.h"

static uint8_t *read_file(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b;
    long len;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    len = ftell(f);
    fseek(f, 0, SEEK_SET);
    b = (uint8_t *)malloc((size_t)len + 1);
    if (b && fread(b, 1, (size_t)len, f) != (size_t)len) { free(b); b = NULL; }
    fclose(f);
    if (b) { b[len] = 0; *n = (size_t)len; }
    return b;
}

static uint32_t u32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* ---- text ------------------------------------------------------------------------------------------------------- */

static char *trim(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t') s++;
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

int mugen_ini_parse(MugenIni *ini, const char *text)
{
    char *p, *line;
    int lineno = 0, cap = 0;
    memset(ini, 0, sizeof *ini);
    ini->buf = strdup(text);
    if (!ini->buf) return -1;
    for (p = ini->buf; p && *p; ) {
        char *nl = strchr(p, '\n'), *c, *q;
        int inq = 0;
        line = p;
        if (nl) { *nl = 0; p = nl + 1; } else p = NULL;
        lineno++;
        for (c = line; *c; c++) {                        /* a comment, outside quotes */
            if (*c == '"') inq = !inq;
            else if (*c == ';' && !inq) { *c = 0; break; }
        }
        line = trim(line);
        if (!*line) continue;
        if (*line == '[') {
            MugenSection *s;
            char *end = strchr(line, ']');
            if (end) *end = 0;
            if (ini->n == cap) {
                cap = cap ? cap * 2 : 64;
                ini->sec = (MugenSection *)realloc(ini->sec, (size_t)cap * sizeof *ini->sec);
            }
            s = &ini->sec[ini->n++];
            memset(s, 0, sizeof *s);
            s->name = trim(line + 1);
            s->line = lineno;
            continue;
        }
        if (!ini->n) continue;
        {
            MugenSection *s = &ini->sec[ini->n - 1];
            MugenKV *kv;
            if ((s->n & 15) == 0) s->kv = (MugenKV *)realloc(s->kv, (size_t)(s->n + 16) * sizeof *s->kv);
            kv = &s->kv[s->n++];
            kv->line = lineno;
            q = strchr(line, '=');
            if (q) { *q = 0; kv->key = trim(line); kv->val = trim(q + 1); }
            else { kv->key = line; kv->val = NULL; }
        }
    }
    return 0;
}

int mugen_ini_load(MugenIni *ini, const char *path)
{
    size_t n;
    uint8_t *b = read_file(path, &n);
    int r;
    if (!b) { memset(ini, 0, sizeof *ini); return -1; }
    r = mugen_ini_parse(ini, (const char *)b);
    free(b);
    return r;
}

void mugen_ini_free(MugenIni *ini)
{
    int i;
    for (i = 0; i < ini->n; i++) free(ini->sec[i].kv);
    free(ini->sec);
    free(ini->buf);
    memset(ini, 0, sizeof *ini);
}

const MugenSection *mugen_ini_section(const MugenIni *ini, const char *name)
{
    int i;
    for (i = 0; i < ini->n; i++) if (!strcasecmp(ini->sec[i].name, name)) return &ini->sec[i];
    return NULL;
}

const char *mugen_ini_get(const MugenSection *s, const char *key)
{
    int i;
    if (!s) return NULL;
    for (i = 0; i < s->n; i++) if (s->kv[i].val && !strcasecmp(s->kv[i].key, key)) return s->kv[i].val;
    return NULL;
}

/* ---- sprites ---------------------------------------------------------------------------------------------------- */

static int pcx_decode(const uint8_t *d, uint32_t len, MugenSprite *s)
{
    int w, h, bpl, x, y;
    uint32_t i = 128;
    if (len < 128 || d[0] != 10 || d[3] != 8) return -1;
    w = u16(d + 8) - u16(d + 4) + 1;
    h = u16(d + 10) - u16(d + 6) + 1;
    bpl = u16(d + 66);
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || bpl < w || d[65] != 1) return -1;
    s->w = w; s->h = h;
    s->px = (uint8_t *)calloc((size_t)w * (size_t)h, 1);
    if (!s->px) return -1;
    for (y = 0; y < h; y++) {
        x = 0;
        while (x < bpl && i < len) {
            uint8_t b = d[i++], v = b;
            int run = 1;
            if ((b & 0xC0) == 0xC0) { run = b & 0x3F; v = i < len ? d[i++] : 0; }
            while (run-- > 0 && x < bpl) { if (x < w) s->px[y * w + x] = v; x++; }
        }
    }
    return 0;
}

/* SFF v2's image codings, to w * h bytes (out, zeroed); src of n bytes */
static void rle8_decode(const uint8_t *src, uint32_t n, uint8_t *out, uint32_t len)
{
    uint32_t i = 0, j = 0;
    while (j < len && i < n) {
        uint8_t d = src[i++];
        int run = 1;
        if ((d & 0xC0) == 0x40) { run = d & 0x3F; d = i < n ? src[i++] : 0; }
        while (run-- > 0 && j < len) out[j++] = d;
    }
}
static void rle5_decode(const uint8_t *src, uint32_t n, uint8_t *out, uint32_t len)
{
    uint32_t i = 0, j = 0;
    while (j < len && i + 1 < n) {
        int rl = src[i++], dl = src[i] & 0x7F;
        uint8_t c = 0;
        if (src[i] & 0x80) { i++; c = i < n ? src[i] : 0; }
        i++;
        for (;;) {
            if (j < len) out[j++] = c;
            if (--rl < 0) {
                if (--dl < 0 || i >= n) break;
                c = src[i] & 0x1F; rl = src[i] >> 5; i++;
            }
        }
    }
}
static void lz5_decode(const uint8_t *src, uint32_t n, uint8_t *out, uint32_t len)
{
    uint32_t i = 0, j = 0, cts = 0, rbc = 0;
    uint8_t ct, rb = 0;
    if (!n) return;
    ct = src[i++];
    while (j < len && i < n) {
        int d = src[i++], cnt;
        if (ct & (1u << cts)) {   /* a copy from earlier output */
            if ((d & 0x3F) == 0) {
                d = ((d << 2) | (i < n ? src[i++] : 0)) + 1;
                cnt = (i < n ? src[i++] : 0) + 2;
            } else {
                rb |= (uint8_t)((d & 0xC0) >> rbc);
                rbc += 2;
                cnt = d & 0x3F;
                if (rbc < 8) d = (i < n ? src[i++] : 0) + 1;
                else { d = rb + 1; rb = 0; rbc = 0; }
            }
            for (; cnt >= 0; cnt--) { if (j < len) { out[j] = (uint32_t)d <= j ? out[j - (uint32_t)d] : 0; j++; } }
        } else {                  /* a run of one colour */
            if ((d & 0xE0) == 0) cnt = (i < n ? src[i++] : 0) + 8;
            else { cnt = d >> 5; d &= 0x1F; }
            for (; cnt > 0; cnt--) if (j < len) out[j++] = (uint8_t)d;
        }
        if (++cts >= 8) { cts = 0; if (i < n) ct = src[i++]; else break; }
    }
}

static int sff2_load(MugenSff *sff, uint8_t *d, size_t n)
{
    uint32_t spo = u32(d + 36), nspr = u32(d + 40), pao = u32(d + 44), npal = u32(d + 48);
    uint32_t lo = u32(d + 52), to = u32(d + 60), i;
    int *links;
    if ((uint64_t)spo + 28ull * nspr > n || (uint64_t)pao + 16ull * npal > n) return -2;
    sff->s = (MugenSprite *)calloc(nspr ? nspr : 1, sizeof *sff->s);
    sff->pals = (uint8_t (*)[768])calloc(npal ? npal : 1, 768);
    sff->pal_id = (uint16_t (*)[2])calloc(npal ? npal : 1, sizeof *sff->pal_id);
    links = (int *)calloc(nspr ? nspr : 1, sizeof *links);
    for (i = 0; i < npal; i++) {   /* the palettes: linked ones after, as their targets may come later */
        const uint8_t *h = d + pao + 16 * i;
        uint32_t cols = u16(h + 4), off = u32(h + 8), len = u32(h + 12), k;
        sff->pal_id[i][0] = u16(h); sff->pal_id[i][1] = u16(h + 2);
        if (len && (uint64_t)lo + off + len <= n)
            for (k = 0; k < cols && k < 256 && 4 * k + 3 <= len; k++) memcpy(sff->pals[i] + 3 * k, d + lo + off + 4 * k, 3);
    }
    for (i = 0; i < npal; i++) {
        const uint8_t *h = d + pao + 16 * i;
        uint32_t lk = u16(h + 6);
        if (!u32(h + 12) && lk < npal && lk != i) memcpy(sff->pals[i], sff->pals[lk], 768);
    }
    sff->npal = (int)npal;
    for (i = 0; i < nspr; i++) {
        const uint8_t *h = d + spo + 28 * i;
        MugenSprite *s = &sff->s[i];
        uint32_t w = u16(h + 4), ht = u16(h + 6), fmt = h[14], off = u32(h + 16), len = u32(h + 20);
        uint32_t base = (u16(h + 26) & 1) ? to : lo;
        s->group = u16(h); s->image = u16(h + 2); s->ax = (int16_t)u16(h + 8); s->ay = (int16_t)u16(h + 10);
        s->pal = u16(h + 24) < npal ? u16(h + 24) : 0;
        links[i] = -1;
        if (!len) { links[i] = u16(h + 12); continue; }
        if (!w || !ht || w > 4096 || ht > 4096 || (uint64_t)base + off + len > n) continue;
        if (!(s->px = (uint8_t *)calloc((size_t)w * ht, 1))) continue;
        s->w = (int)w; s->h = (int)ht;
        {
            const uint8_t *src = d + base + off;
            switch (fmt) {
            case 0: memcpy(s->px, src, len < w * ht ? len : w * ht); break;
            case 2: if (len > 4) rle8_decode(src + 4, len - 4, s->px, w * ht); break;
            case 3: if (len > 4) rle5_decode(src + 4, len - 4, s->px, w * ht); break;
            case 4: if (len > 4) lz5_decode(src + 4, len - 4, s->px, w * ht); break;
            default: free(s->px); s->px = NULL; s->w = s->h = 0; break;   /* PNG: not read */
            }
        }
    }
    sff->n = (int)nspr;
    for (i = 0; i < nspr; i++)                  /* a linked image: the same pixels (shared, not copied) */
        if (links[i] >= 0 && links[i] < sff->n && !sff->s[i].px && sff->s[links[i]].px) {
            const MugenSprite *t = &sff->s[links[i]];
            sff->s[i].w = t->w; sff->s[i].h = t->h; sff->s[i].px = t->px;
            sff->s[i].linked = 1;
        }
    free(links);
    sff->char_pal = mugen_sff_palette(sff, 1, 1);
    return 0;
}

int mugen_sff_palette(const MugenSff *sff, int group, int item)
{
    int i;
    if (!sff->pal_id) return -1;
    for (i = 0; i < sff->npal; i++) if (sff->pal_id[i][0] == group && sff->pal_id[i][1] == item) return i;
    return -1;
}

int mugen_sff_load(MugenSff *sff, const char *path)
{
    size_t n;
    uint8_t *d = read_file(path, &n);
    uint32_t nimg, off, i;
    int cur_pal = -1, *links;
    memset(sff, 0, sizeof *sff);
    sff->char_pal = -1;
    if (!d) return -1;
    if (n >= 512 && !memcmp(d, "ElecbyteSpr", 11) && d[15] == 2) {   /* version 2 */
        int r = sff2_load(sff, d, n);
        free(d);
        return r;
    }
    if (n < 512 || memcmp(d, "ElecbyteSpr", 11) || d[15] != 1) { free(d); return -2; }
    nimg = u32(d + 20);
    off = u32(d + 24);
    sff->s = (MugenSprite *)calloc(nimg ? nimg : 1, sizeof *sff->s);
    links = (int *)calloc(nimg ? nimg : 1, sizeof *links);
    sff->pals = (uint8_t (*)[768])calloc(nimg ? nimg : 1, 768);
    for (i = 0; i < nimg && off && off + 32 <= n; i++) {
        const uint8_t *h = d + off;
        uint32_t next = u32(h), len = u32(h + 4);
        MugenSprite *s = &sff->s[sff->n];
        s->ax = (int16_t)u16(h + 8); s->ay = (int16_t)u16(h + 10);
        s->group = u16(h + 12); s->image = u16(h + 14);
        links[sff->n] = -1;
        if (len == 0) {
            links[sff->n] = u16(h + 16);
        } else if (off + 32 + len <= n) {
            const uint8_t *pcx = h + 32;
            int same = h[18];
            if (pcx_decode(pcx, len, s) == 0) {
                if (!same || cur_pal < 0) {
                    if (len >= 128 + 769 && pcx[len - 769] == 12) memcpy(sff->pals[sff->npal], pcx + len - 768, 768);
                    cur_pal = sff->npal++;
                }
                s->pal = cur_pal;
                if (s->group == 0 && s->image == 0) sff->char_pal = cur_pal;
            }
        }
        sff->n++;
        if (!next || next <= off) break;
        off = next;
    }
    for (i = 0; i < (uint32_t)sff->n; i++)                  /* a linked image: the same pixels (shared, not copied) */
        if (links[i] >= 0 && links[i] < sff->n && !sff->s[i].px) {
            const MugenSprite *t = &sff->s[links[i]];
            sff->s[i].w = t->w; sff->s[i].h = t->h; sff->s[i].px = t->px; sff->s[i].pal = t->pal;
            sff->s[i].linked = 1;
        }
    if (sff->char_pal < 0 && sff->npal) sff->char_pal = sff->npal > 1 ? 1 : 0;
    free(links);
    free(d);
    return 0;
}

void mugen_sff_free(MugenSff *sff)
{
    int i;
    for (i = 0; i < sff->n; i++) if (!sff->s[i].linked) free(sff->s[i].px);
    free(sff->s);
    free(sff->pals);
    free(sff->pal_id);
    memset(sff, 0, sizeof *sff);
}

const MugenSprite *mugen_sff_find(const MugenSff *sff, int group, int image)
{
    int i;
    for (i = 0; i < sff->n; i++)
        if (sff->s[i].group == group && sff->s[i].image == image && sff->s[i].px) return &sff->s[i];
    return NULL;
}

int mugen_act_load(uint8_t out[768], const char *path)
{
    size_t n;
    uint8_t *d = read_file(path, &n);
    int i;
    if (!d) return -1;
    if (n < 768) { free(d); return -2; }
    for (i = 0; i < 256; i++) memcpy(out + i * 3, d + (255 - i) * 3, 3);
    free(d);
    return 0;
}

/* ---- sounds ----------------------------------------------------------------------------------------------------- */

int mugen_snd_load(MugenSnd *snd, const char *path)
{
    size_t n;
    uint8_t *d = read_file(path, &n);
    uint32_t cnt, off, i;
    memset(snd, 0, sizeof *snd);
    if (!d) return -1;
    if (n < 512 || memcmp(d, "ElecbyteSnd", 11)) { free(d); return -2; }
    cnt = u32(d + 16);
    off = u32(d + 20);
    snd->s = (MugenSound *)calloc(cnt ? cnt : 1, sizeof *snd->s);
    for (i = 0; i < cnt && off && off + 16 <= n; i++) {
        const uint8_t *h = d + off;
        uint32_t next = u32(h), len = u32(h + 4);
        MugenSound *s = &snd->s[snd->n];
        if (off + 16 + len > n) break;
        s->group = (int)u32(h + 8); s->sample = (int)u32(h + 12); s->len = len;
        s->wav = (uint8_t *)malloc(len ? len : 1);
        memcpy(s->wav, h + 16, len);
        snd->n++;
        if (!next || next <= off) break;
        off = next;
    }
    free(d);
    return 0;
}

void mugen_snd_free(MugenSnd *snd)
{
    int i;
    for (i = 0; i < snd->n; i++) free(snd->s[i].wav);
    free(snd->s);
    memset(snd, 0, sizeof *snd);
}

const MugenSound *mugen_snd_find(const MugenSnd *snd, int group, int sample)
{
    int i;
    if (!snd) return NULL;
    for (i = 0; i < snd->n; i++) if (snd->s[i].group == group && snd->s[i].sample == sample) return &snd->s[i];
    return NULL;
}
