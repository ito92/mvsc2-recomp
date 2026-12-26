/*
 * mvc2_mugen.h -- MUGEN characters in MvC2 (mvc2_mugen.c): a cell on the character select grid, and in a fight the
 * MUGEN runtime (src/mugen) playing the character in place of a hidden stand-in fighter.
 */
#ifndef MVC2_MUGEN_H
#define MVC2_MUGEN_H

#include <stdint.h>

/* Once a frame, from the pad poll (mvc2_teams_pad_hook): the select grid's cell, the picks, a fight's start and end. */
void mvc2_mugen_frame(void);

/* From the per-fighter update (recomp_manual.c): 1 when the MUGEN character played the stand-in fighter's frame, and
 * the game's own update must not run. */
int mvc2_mugen_fighter_update(uint32_t fighter);

/* What the renderer draws for it: quads in the guest's 640 x 480 screen, each a sprite (palette indices) with its
 * palette. Layer 0 goes where the stand-in would have been drawn, layer 1 on top of the frame (the select screen). */
typedef struct {
    const uint8_t *px;          /* w * h palette indices, 0 transparent */
    int w, h;
    uint8_t pal[768];           /* RGB */
    uint64_t key;               /* the same key: the same picture */
    float x[4], y[4];           /* corners: top left, top right, bottom right, bottom left (the sprite's) */
    int trans, alpha_src, alpha_dst;   /* 0 normal, 1 add, 2 subtract, 3 alpha src/dst (0-256) */
} Mvc2MugenQuad;

/* Copies out layer's quads for the frame being drawn (at most max); returns how many. */
int mvc2_mugen_quads(int layer, Mvc2MugenQuad *out, int max);

/* The palettes (guest addresses) the stand-ins' drawing uses: the renderer hides what is drawn with them. */
int mvc2_mugen_hidden_palettes(uint32_t *out, int max);

/* The renderer, for each texture it draws: 1 (and an RGBA image, w x h, rows top down, and a key that changes with it)
 * when that texture is to show the MUGEN character's picture instead (a portrait the stand-in's art is in). */
int mvc2_mugen_tex_override(uint32_t offset, uint32_t w, uint32_t h, const uint8_t **rgba, uint64_t *key);

/* The select grid's cells: one draw each from this 512 x 512 atlas of 64 x 64 tiles. The renderer reports each one's
 * tile and screen box (pixels of the 640 x 480 surface), so that a MUGEN character's cell goes where its slot is. */
#define MVC2_MUGEN_GRID_TEX 0x8222C000u
void mvc2_mugen_grid_cell(int tile_u, int tile_v, float x0, float y0, float x1, float y1);

#endif
