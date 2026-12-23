#include <stdlib.h>
/* Super Chase picture, software: TC0480SCP (4 zooming layers + text) and the sprites. The reference renderer for
 * the Mac; the 3DS draws the same things with its GPU. BSD-3-Clause.
 *
 * TC0480SCP, as this game uses it (single-width maps, 32x32 tiles of 16x16):
 *   RAM words: layer n tiles at n*0x800 (2 words a tile: attr, code), row scroll at 0x2000+n*0x200 (+0x800 the
 *   fraction), layers 2/3: row zoom at 0x3000/0x3200, column scroll at 0x3400/0x3600; text map at 0x6000 (64x64),
 *   its 8x8 characters in RAM at 0x7000.
 *   Registers: 0-3 x scroll, 4-7 y scroll, 8-11 zoom (x high byte, y low byte), 12/13 text scroll, 15 control
 *   (bits 2-4 layer order, 0x80 double width), 16-19 x fraction, 20-23 y fraction.
 * Sprites: 512 entries of 4 longs; each names a block in the sprite-map ROM of 2x2 or 4x4 tiles of 16x16,
 *   zoomed to (zoom+1) pixels. Sprite priority 0-3 puts it under layers 2+3, under 3, or over all. */
#include "sc.h"
#include <string.h>

static u32 pal[0x2000];
static u8 pri[SC_W * SC_H];
static u16 line[SC_W];
int sc_show = 63;

static inline u16 w16(const u8 *p, u32 word) { return (u16)(p[word * 2] << 8 | p[word * 2 + 1]); }

static void make_palette(sc_machine *m)
{
    for (int i = 0; i < 0x2000; i++) {
        const u8 *p = m->palette + i * 4;
        pal[i] = 0xff000000u | (u32)p[3] << 16 | (u32)p[2] << 8 | p[1];
    }
}

/* tile pixel: TC0480SCP tiles, 128 bytes, a row of 16 pixels in 8 bytes; pixel pairs low nibble first */
static const u8 tx_byte[16] = { 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7 };   /* (checked against MAME: title text) */
static inline int tile_px(const u8 *t, int x, int y)
{
    u8 b = t[y * 8 + tx_byte[x]];
    return (x & 1) ? b >> 4 : b & 15;
}

static void draw_layer(sc_machine *m, int L, bool opaque, u8 prio, u32 *out)
{
    const u8 *ram = m->scp_ram; const u16 *c = m->scp_ctrl;
    bool dbl = c[15] & 0x80; int cols = dbl ? 64 : 32, wmask = dbl ? 0x3ff : 0x1ff;
    u32 map, scr, rz = 0, cs = 0;
    if (L < 2) { map = dbl ? L * 0x1000 : L * 0x800; scr = (dbl ? 0x4000 : 0x2000) + L * 0x200; }
    else {
        map = dbl ? (L == 2 ? 0x2000 : 0x3000) : (L == 2 ? 0x1000 : 0x1800);
        scr = (dbl ? 0x4400 : 0x2400) + (L - 2) * 0x200;
        rz = (dbl ? 0x5000 : 0x3000) + (L - 2) * 0x200; cs = (dbl ? 0x5400 : 0x3400) + (L - 2) * 0x200;
    }
    s32 xzoom = 0x10000 - (c[8 + L] & 0xff00);
    s32 yzoom = 0x10000 - (((c[8 + L] & 0xff) - 0x7f) * 512);
    s32 scrollx = -(s16)(c[L] + 4 * L), scrolly = (s16)c[4 + L];
    s32 sx = ((scrollx + 15 + 4 * L) << 16) + ((255 - (c[0x10 + L] & 0xff)) << 8) + (0x20 - 15 - 4 * L) * xzoom;
    s32 yi = (scrolly << 16) + ((c[0x14 + L] & 0xff) << 8) + 8 * yzoom;
    for (int y = 0; y < SC_H; y++, yi += yzoom) {
        int sy = (yi >> 16) & 0x1ff;
        if (L >= 2) sy = (sy + (s16)w16(ram, cs + ((y + 8) & 0x1ff))) & 0x1ff;
        s32 xi = sx - ((s32)(s16)w16(ram, scr + sy) << 16) - (((s32)w16(ram, scr + sy + 0x800) << 8) & 0xffff);
        s32 step = xzoom;
        if (L >= 2 && (c[15] & (L - 1))) {
            u16 r = w16(ram, rz + sy);
            xi -= (1 + 4 * L) * ((r & 0xff) << 8);
            if (r) step -= (r & 0xff) << 8;
        }
        int trow = sy >> 4, ty = sy & 15;
        u32 *o = out + y * SC_W; u8 *pr = pri + y * SC_W;
        int last_tx = -1; const u8 *tile = NULL; int base = 0; bool fx = false;
        for (int x = 0; x < SC_W; x++, xi += step) {
            int px = (xi >> 16) & wmask, tx = px >> 4;
            if (tx != last_tx) {
                last_tx = tx;
                u32 e = map + (u32)(trow * cols + tx) * 2;
                u16 attr = w16(ram, e), code = w16(ram, e + 1) & 0x3fff;
                tile = m->tiles + (u32)code * 128; base = (attr & 0xff) * 16; fx = attr & 0x4000;
                int yy = (attr & 0x8000) ? 15 - ty : ty;
                tile += yy * 8;
            }
            int xx = px & 15; if (fx) xx = 15 - xx;
            u8 b = tile[tx_byte[xx]]; int v = (xx & 1) ? b >> 4 : b & 15;
            if (v || opaque) { o[x] = pal[base + v]; pr[x] = prio; }
        }
    }
}

static void draw_text(sc_machine *m, u32 *out)
{
    const u8 *ram = m->scp_ram; const u16 *c = m->scp_ctrl;
    int scx = -(s16)(c[12] - 0x22), scy = -(s16)(c[13] - 8);
    for (int y = 0; y < SC_H; y++) {
        int vy = (y + scy) & 0x1ff, row = vy >> 3, cy = vy & 7;
        for (int x = 0; x < SC_W; x++) {
            int vx = (x + scx) & 0x1ff, col = vx >> 3, cx = vx & 7;
            u16 attr = w16(ram, 0x6000 + (u32)(row * 64 + col));
            int code = attr & 0xff, colr = (attr >> 8) & 0x3f;
            int xx = (attr & 0x4000) ? 7 - cx : cx, yy = (attr & 0x8000) ? 7 - cy : cy;
            u16 w = w16(ram, 0x7000 + (u32)code * 16 + (u32)yy * 2 + (xx >> 2));
            int v = (w >> ((xx & 3) * 4)) & 15;
            if (v) out[y * SC_W + x] = pal[colr * 16 + v];
        }
    }
}

/* ---------------- sprites ---------------- */
typedef sc_piece piece;
static piece pieces[SC_MAX_PIECES];

int sc_build_sprites(sc_machine *m, sc_piece *pieces, int xoff, int yoff)
{
    static const u32 prio_mask[4] = { 0xfffc, 0xfff0, 0xff00, 0x0000 };
    int n = 0;
    for (int offs = 0x800 - 4; offs >= 0; offs -= 4) {
        const u8 *s = m->spriteram + offs * 4;
        u32 d0 = (u32)s[0] << 24 | s[1] << 16 | s[2] << 8 | s[3];
        u32 d2 = (u32)s[8] << 24 | s[9] << 16 | s[10] << 8 | s[11];
        u32 d3 = (u32)s[12] << 24 | s[13] << 16 | s[14] << 8 | s[15];
        int tilenum = d0 & 0x7fff; if (!tilenum) continue;
        bool flipx = d0 & 0x00800000; int zoomx = ((d0 >> 16) & 0x7f) + 1;
        int prio = (d2 >> 18) & 3, colour = ((d2 >> 10) & 0xff) | 0x100, x = d2 & 0x3ff;
        bool dbl = d3 & 0x00040000, flipy = !(d3 & 0x00020000); int zoomy = ((d3 >> 10) & 0x7f) + 1, y = d3 & 0x3ff;
        y += yoff;
        if (x > 0x340) x -= 0x400;
        if (y > 0x340) y -= 0x400;
        x -= xoff;
        int dim = dbl ? 4 : 2, total = dim * dim, map = tilenum << 2;
        for (int k = 0; k < total; k++) {
            int j = k / dim, i = k % dim;
            int px = flipx ? dim - 1 - i : i, py = flipy ? dim - 1 - j : j;
            u16 code = m->spritemap[(map + px + (py << (dbl ? 2 : 1))) & 0x3ffff];
            if (code == 0xffff) continue;
            int x0 = x + i * zoomx / dim, y0 = y + j * zoomy / dim;
            piece *p = &pieces[n++];
            p->code = code; p->colour = colour; p->x = x0; p->y = y0;
            p->w = x + (i + 1) * zoomx / dim - x0; p->h = y + (j + 1) * zoomy / dim - y0;
            p->fx = !flipx; p->fy = flipy; p->prio = (int)prio_mask[prio]; p->level = prio;
            p->bottom = y + zoomy; p->scale = (float)zoomx / (dim * 16);
            if (n == SC_MAX_PIECES) return n;
        }
    }
    return n;
}

static void draw_piece(sc_machine *m, const piece *p, u32 *out)
{
    if (p->w <= 0 || p->h <= 0) return;
    const u8 *t = m->sprites + (u32)p->code * 128;
    for (int dy = 0; dy < p->h; dy++) {
        int y = p->y + dy; if (y < 0 || y >= SC_H) continue;
        int sy = (p->fy ? (p->h - 1 - dy) : dy) * ((16 << 16) / p->h) >> 16;   /* the chip's (and MAME's) fixed-point step */
        const u8 *row = t + sy * 8;
        for (int dx = 0; dx < p->w; dx++) {
            int x = p->x + dx; if (x < 0 || x >= SC_W) continue;
            int sx = (p->fx ? (p->w - 1 - dx) : dx) * ((16 << 16) / p->w) >> 16;
            static int var = -1; if (var < 0) { const char *e = getenv("SC_SPRVAR"); var = e ? atoi(e) : 0; }
            int hx = (var & 1) ? !(sx < 8) : (sx < 8);
            const u8 *b = hx ? row + 4 : row; int bit = (var & 2) ? (sx & 7) : 7 - (sx & 7);
            int v = (var & 4) ? (((b[3] >> bit) & 1) << 3 | ((b[2] >> bit) & 1) << 2 | ((b[1] >> bit) & 1) << 1 | ((b[0] >> bit) & 1))
                              : (((b[0] >> bit) & 1) << 3 | ((b[1] >> bit) & 1) << 2 | ((b[2] >> bit) & 1) << 1 | ((b[3] >> bit) & 1));
            if (!v) continue;
            u8 *q = &pri[y * SC_W + x];
            if (!((p->prio >> *q) & 1) && *q != 31) out[y * SC_W + x] = pal[p->colour * 16 + v];
            *q = 31;                 /* the first sprite drawn here keeps the pixel, even when a layer hides it */
        }
    }
}

void sc_render(sc_machine *m, u32 *out)
{
    static const u16 order[8] = { 0x0123, 0x1230, 0x2301, 0x3012, 0x3210, 0x2103, 0x1032, 0x0321 };
    make_palette(m);
    u16 ord = order[(m->scp_ctrl[15] & 0x1c) >> 2];
    static const u8 lp[4] = { 0, 1, 2, 4 };
    int show = sc_show;        /* (debug) bits 0-3 the layers, 4 sprites, 5 text */
    for (int i = 0; i < SC_W * SC_H; i++) out[i] = 0xff000000u;
    for (int i = 0; i < 4; i++) { int L = (ord >> (12 - 4 * i)) & 15; if (show >> L & 1) draw_layer(m, L, i == 0, lp[i], out); }
    int n = sc_build_sprites(m, pieces, SC_SPR_XOFF, SC_SPR_YOFF);
    /* the list runs from the end of sprite RAM to its start; the chip draws it from its end and the first
       drawn wins, so the sprite nearest the start of sprite RAM is on top */
    if (show & 16) for (int i = n - 1; i >= 0; i--) draw_piece(m, &pieces[i], out);
    if (show & 32) draw_text(m, out);
    (void)line;
}
