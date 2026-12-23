/* Super Chase video on the New 3DS (citro3d): the same chips as src/video.c, drawn by the GPU. BSD-3-Clause.
 * The texture layout helpers, the quad/batch scheme and the stereo shader come from the Taito Z port (which took
 * them from the Lucky & Wild port, BSD-3-Clause).
 *
 *   zoom layers  one 1024x512 texture each (64x32 cells of 16x16: the chip's double-width maps; a single-width
 *                map is put in twice side by side); a cell is redone when its map words or its colours change. Drawn as one quad a line (zoom, row scroll, row zoom and column scroll all
 *                change per line), lines that continue each other merged.
 *   text layer   512x512 (64x64 cells of 8x8, characters in RAM).
 *   sprites      16x16 pieces (src/video.c sc_build_sprites), each from a 1024x1024 atlas of decoded pieces
 *                (4096 slots, kept by piece and colour, oldest thrown out), one quad each.
 * Priorities: every layer writes its priority as depth (0, 2, 4, 8 in drawing order); a sprite piece is tested
 *   against it (level 0: 3, under the top two layers; 1: 6, under the top one; 2-3: over all) and only writes
 *   colour; the text layer goes over everything.
 * Stereo, while a road is shown (a layer with row zoom): layer 0 (sky, sea) and 1 (mountains) far, each road line
 *   by its zoom (the nearest line at the screen), a sprite at the depth of the road line its bottom edge stands
 *   on (above the road: by its own scale), the text layer at the screen. Without a road everything is flat. */
#include "video_3ds.h"
#include "sc_shbin.h"
#include <3ds.h>
#include <citro3d.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

scv_stats scv;
u64 scv_part[5];
bool scv_skip;
int scv_show_tex = -1;     /* (test) draw this layer's whole texture instead of the picture: 0-3, 4 text, 5 sprite atlas */
float scv_slider, scv_strength = 1;

#define W SC_W
#define H SC_H

/* ---------------- textures: where texel (x, y) lives. Row 0 is stored last, so v runs downwards ---------------- */
static const u8 zx[8] = { 0, 1, 4, 5, 16, 17, 20, 21 }, zy[8] = { 0, 2, 8, 10, 32, 34, 40, 42 };
static inline u32 blockat(u32 bx, u32 by, u32 bw, u32 bh) { return ((bh - 1 - by) * bw + bx) * 64; }   /* in 8x8 blocks */
static u8 zc[64];
/* written parts of textures, so only those leave the data cache for the GPU (a whole-texture flush of the 2 MB
   atlas and four 1 MB layers costs milliseconds on the console); too many: whole textures */
typedef struct { u32 a, n; } range;
typedef struct { range r[384]; int n; bool over; } flushlist;
static flushlist fl_lay, fl_spr;
static void fl_add(flushlist *f, const void *p, u32 n)
{
    if (f->over) return;
    if (f->n && f->r[f->n - 1].a + f->r[f->n - 1].n == (u32)p) { f->r[f->n - 1].n += n; return; }
    if (f->n == 384) { f->over = true; return; }
    f->r[f->n++] = (range){ (u32)p, n };
}
static bool fl_flush(flushlist *f)     /* false: too many, flush the textures whole */
{
    bool ok = !f->over;
    if (ok) for (int i = 0; i < f->n; i++) svcFlushProcessDataCache(CUR_PROCESS_HANDLE, f->r[i].a, f->r[i].n);
    f->n = 0; f->over = false; return ok;
}
static void cell_order(void) { for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) zc[y * 8 + x] = zx[x] + zy[7 - y]; }

/* ---------------- colours: 8192 entries (R G B in bytes 1-3) -> RGBA5551; changes followed per group of 16 ---------------- */
static u16 pal16[0x2000]; static u32 palcopy[0x2000];
static u64 changed[8]; static bool all_colours = true;
static bool any_col;
static u32 col_ver[512];       /* changes of each colour group: a cached sprite piece keeps the count it was decoded at,
                                  so colours changed while it was off screen still reach it */
static void take_palette(sc_machine *m)
{
    /* only the groups the main CPU wrote since the last picture (machine.c marks them) */
    memset(changed, 0, sizeof changed); any_col = false;
    const u32 *src = (const u32 *)m->palette;
    for (int w = 0; w < 8; w++) {
        u64 bits = all_colours ? ~0ull : m->pal_dirty[w];
        while (bits) {
            int g = w * 64 + __builtin_ctzll(bits); bits &= bits - 1;
            if (!all_colours && !memcmp(&palcopy[g * 16], &src[g * 16], 64)) continue;
            memcpy(&palcopy[g * 16], &src[g * 16], 64);
            for (int i = g * 16; i < g * 16 + 16; i++) {
                const u8 *p = m->palette + i * 4;
                pal16[i] = (u16)((p[1] >> 3) << 11 | (p[2] >> 3) << 6 | (p[3] >> 3) << 1 | 1);
            }
            changed[g >> 6] |= 1ull << (g & 63); any_col = true; col_ver[g]++;
        }
    }
    memset(m->pal_dirty, 0, sizeof m->pal_dirty);
    all_colours = false;
}
static inline bool col_changed(int g) { return changed[(g >> 6) & 7] >> (g & 63) & 1; }

/* ---------------- quads ---------------- */
typedef struct { float x, y, z, u, v, d; } vert;
#define MAXQ 6000
static vert *vb[2], *vp; static int nq, slot; static u16 *ib;
enum { M_LAYER, M_OPAQUE, M_SPRITE, M_TOP };
typedef struct { C3D_Tex *tex; int first, count, mode; } batch;
static batch batches[1024]; static int nb;
static DVLB_s *dvlb; static shaderProgram_s prog; static int u_eye; static C3D_AttrInfo attr;
static int margin;      /* pixels drawn past the picture's sides, for the eyes' shift */

/* picture pixels -> the 400x240 screen, centred */
static void quad(C3D_Tex *t, int mode, float x0, float y0, float x1, float y1, int pri, float ua, float va, float ub, float vb_, float d0, float d1)
{
    if (nq >= MAXQ) { scv.lost++; return; }
    if (!nb || batches[nb - 1].tex != t || batches[nb - 1].mode != mode) {
        if (nb == 1024) { scv.lost++; return; }
        batches[nb++] = (batch){ t, nq, 0, mode };
    }
    batches[nb - 1].count++;
    x0 = (x0 + 40) / 200 - 1; x1 = (x1 + 40) / 200 - 1; y0 = 1 - y0 / 120; y1 = 1 - y1 / 120;
    float z = -(pri + 1) / 17.0f; vert *v = vp + nq++ * 4;
    v[0] = (vert){ x0, y0, z, ua, va, d0 }; v[1] = (vert){ x1, y0, z, ub, va, d0 };
    v[2] = (vert){ x0, y1, z, ua, vb_, d1 }; v[3] = (vert){ x1, y1, z, ub, vb_, d1 };
}

static inline u16 w16(const u8 *p, u32 word) { return (u16)(p[word * 2] << 8 | p[word * 2 + 1]); }

/* ---------------- zoom layers ---------------- */
typedef struct { C3D_Tex tex; u32 key[2048]; bool dirty; } layer;
static layer lay[4];
static const u8 tx_byte[16] = { 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7 };
static bool dbl;            /* double-width maps (control bit 0x80) */
static u32 layer_map(int L) { return dbl ? (L < 2 ? (u32)L * 0x1000 : (L == 2 ? 0x2000 : 0x3000)) : (L < 2 ? (u32)L * 0x800 : (L == 2 ? 0x1000 : 0x1800)); }
static void decode_cell(sc_machine *m, layer *L, int i, u16 attr, u16 code)
{
    const u16 *pal = &pal16[(attr & 0xff) << 4]; const u8 *t = m->tiles + (u32)code * 128;
    int fx = attr & 0x4000 ? 15 : 0, fy = attr & 0x8000 ? 15 : 0, cx = i & 63, cy = i >> 6;
    u16 *tex = (u16 *)L->tex.data;
    for (int by = 0; by < 2; by++) fl_add(&fl_lay, tex + blockat(cx * 2, cy * 2 + by, 128, 64), 256);
    for (int by = 0; by < 2; by++) for (int bx = 0; bx < 2; bx++) {
        u16 *o = tex + blockat(cx * 2 + bx, cy * 2 + by, 128, 64);
        for (int y = 0; y < 8; y++) {
            const u8 *row = t + ((by * 8 + y) ^ fy) * 8;
            for (int x = 0; x < 8; x++) {
                int xx = (bx * 8 + x) ^ fx; u8 b = row[tx_byte[xx]]; int p = (xx & 1) ? b >> 4 : b & 15;
                u16 c = pal[p]; o[zc[y * 8 + x]] = p ? c : (u16)(c & ~1);      /* pen 0 keeps its colour for the opaque layer */
            }
        }
    }
    L->dirty = true; scv.cells++;
}
static bool full_scan = true;   /* every cell: the first picture, and after the maps change width */
static void layer_cell(sc_machine *m, layer *L, u32 e, int i)
{
    u16 attr = w16(m->scp_ram, e), code = w16(m->scp_ram, e + 1) & 0x3fff; u32 k = (u32)attr << 16 | code;
    if (k != L->key[i]) { L->key[i] = k; decode_cell(m, L, i, attr, code); }
}
static void update_layer(sc_machine *m, int n)
{
    layer *L = &lay[n]; u32 map = layer_map(n);
    if (full_scan) {
        for (int i = 0; i < 2048; i++) {
            u32 e = map + (u32)(dbl ? i : ((i >> 6) * 32 + (i & 31))) * 2;      /* (single width: each map row twice) */
            u16 attr = w16(m->scp_ram, e), code = w16(m->scp_ram, e + 1) & 0x3fff;
            L->key[i] = (u32)attr << 16 | code; decode_cell(m, L, i, attr, code);
        }
        return;
    }
    /* map words the main CPU wrote (machine.c marks them), then cells whose colours changed */
    u32 len = dbl ? 0x1000 : 0x800;
    for (u32 w = map >> 5; w < (map + len) >> 5; w++) {
        u32 bits = m->scp_dirty[w];
        while (bits) {
            u32 e = ((w << 5) + (u32)__builtin_ctz(bits) - map) >> 1; bits &= bits - 1;
            if (dbl) layer_cell(m, L, map + e * 2, (int)e);
            else { int i = (int)(e >> 5) * 64 + (int)(e & 31); layer_cell(m, L, map + e * 2, i); layer_cell(m, L, map + e * 2, i + 32); }
        }
    }
    if (any_col) for (int i = 0; i < 2048; i++) { u32 k = L->key[i]; if (col_changed((k >> 16) & 0xff)) decode_cell(m, L, i, (u16)(k >> 16), (u16)(k & 0x3fff)); }
}

/* one layer, line by line: the same arithmetic as src/video.c draw_layer */
static float road_d[H]; static bool road_line[H]; static bool road_on;
static void line_params(sc_machine *m, int L, int y, int *row, s32 *x0, s32 *step)
{
    const u8 *ram = m->scp_ram; const u16 *c = m->scp_ctrl;
    u32 sb = dbl ? 0x4000 : 0x2000, zb = dbl ? 0x5000 : 0x3000;
    u32 scr = sb + (L < 2 ? L * 0x200 : 0x400 + (L - 2) * 0x200), rz = zb + (L - 2) * 0x200, cs = zb + 0x400 + (L - 2) * 0x200;
    s32 xzoom = 0x10000 - (c[8 + L] & 0xff00);
    s32 yzoom = 0x10000 - (((c[8 + L] & 0xff) - 0x7f) * 512);
    s32 scrollx = -(s16)(c[L] + 4 * L), scrolly = (s16)c[4 + L];
    s32 sx = ((scrollx + 15 + 4 * L) << 16) + ((255 - (c[0x10 + L] & 0xff)) << 8) + (0x20 - 15 - 4 * L) * xzoom;
    s32 yi = (scrolly << 16) + ((c[0x14 + L] & 0xff) << 8) + 8 * yzoom + y * yzoom;
    int sy = (yi >> 16) & 0x1ff;
    if (L >= 2) sy = (sy + (s16)w16(ram, cs + ((y + 8) & 0x1ff))) & 0x1ff;
    s32 xi = sx - ((s32)(s16)w16(ram, scr + sy) << 16) - (((s32)w16(ram, scr + sy + 0x800) << 8) & 0xffff);
    s32 st = xzoom;
    if (L >= 2 && (c[15] & (L - 1))) {
        u16 r = w16(ram, rz + sy);
        xi -= (1 + 4 * L) * ((r & 0xff) << 8);
        if (r) st -= (r & 0xff) << 8;
    }
    *row = sy; *x0 = xi; *step = st;
}
static bool has_rowzoom(sc_machine *m, int L) { return L >= 2 && (m->scp_ctrl[15] & (L - 1)); }
static void road_depths(sc_machine *m, const bool *shown)
{
    /* each road line's zoom: the texels a pixel steps over; the nearest line (fewest) is at the screen */
    road_on = false; memset(road_line, 0, sizeof road_line);
    static s32 steps[H]; s32 smin = 0x7fffffff;
    for (int y = 0; y < H; y++) {
        steps[y] = 0;
        for (int L = 3; L >= 2; L--) if (shown[L] && has_rowzoom(m, L)) {
            int row; s32 x0, st; line_params(m, L, y, &row, &x0, &st);
            if (st > 0) { steps[y] = st; road_line[y] = true; road_on = true; if (st < smin) smin = st; break; }
        }
    }
    /* against a fixed step (the race's nearest lines step 0x8100-0x8400), not this frame's nearest: that moves with
       every bump and would pump the whole road and everything on it in and out */
    (void)smin;
    for (int y = 0; y < H; y++) { float s = steps[y] ? (float)0x8000 / steps[y] : 0; road_d[y] = s >= 1 ? 0 : s <= 0 ? 1 : 1 - s; }
}
static void draw_layer(sc_machine *m, int L, int mode, int pri, bool stereo)
{
    layer *T = &lay[L]; bool road = stereo && has_rowzoom(m, L);
    float far = !stereo ? 0 : L == 0 ? 1 : L == 1 ? 0.85f : 0;
    int g0 = 0, grow = 0; s32 gx = 0, gst = 0;
    for (int y = 0; y <= H; y++) {
        int row = 0; s32 x0 = 0, st = 0;
        if (y < H) line_params(m, L, y, &row, &x0, &st);
        bool cont = y > 0 && y < H && !road && x0 == gx && st == gst && row == ((grow + y - g0) & 0x1ff);
        if (cont) continue;
        if (y > 0) {
            /* lines g0..y-1: texel rows grow.., columns from gx (16.16) stepping gst a pixel */
            /* the chip takes texel (gx + x * gst) >> 16 for pixel x; the GPU samples at x + 1/2: start half a step
               earlier, then a little later again so the sample is not on a texel edge (at full size: the centre) */
            s32 gc = gst == 0x10000 ? (gx & ~0xffff) : gx - gst / 2 + 0x400;
            float u0 = (float)((double)(gc - (s32)margin * gst) / 65536.0 / 1024.0), u1 = (float)((double)(gc + (s32)(W + margin) * gst) / 65536.0 / 1024.0);
            float v0 = grow / 512.0f, v1 = (grow + (y - g0)) / 512.0f;
            float d = road ? road_d[g0] : far;
            quad(&T->tex, mode, -margin, g0, W + margin, y, pri, u0, v0, u1, v1, d, d);
        }
        g0 = y; grow = row; gx = x0; gst = st;
    }
}

/* ---------------- text layer ---------------- */
static layer text; static u8 chars[256 * 32]; static u32 text_key[4096];
static void text_cell(int i, u16 a)
{
    int ch = a & 0xff, col = (a >> 8) & 0x3f;
    text_key[i] = a;
    const u16 *pal = &pal16[col << 4]; u16 *o = (u16 *)text.tex.data + blockat(i & 63, i >> 6, 64, 64);
    fl_add(&fl_lay, o, 128);
    int fx = a & 0x4000 ? 7 : 0, fy = a & 0x8000 ? 7 : 0;
    for (int y = 0; y < 8; y++) {
        const u8 *r = &chars[ch * 32 + ((y ^ fy) * 2) * 2];
        u16 w0 = (u16)(r[0] << 8 | r[1]), w1 = (u16)(r[2] << 8 | r[3]);
        for (int x = 0; x < 8; x++) { int xx = x ^ fx; u16 w = xx < 4 ? w0 : w1; int p = (w >> ((xx & 3) * 4)) & 15; o[zc[y * 8 + x]] = p ? pal[p] : 0; }
    }
    text.dirty = true; scv.cells++;
}
static void update_text(sc_machine *m)
{
    const u8 *ram = m->scp_ram; static u8 ch_changed[256]; bool any_ch = false;
    if (full_scan) {
        memcpy(chars, ram + 0x7000 * 2, sizeof chars);
        for (int i = 0; i < 4096; i++) text_cell(i, w16(ram, 0x6000 + i));
        return;
    }
    memset(ch_changed, 0, sizeof ch_changed);
    for (u32 w = 0x7000 >> 5; w < 0x8000 >> 5; w++) {          /* characters written */
        u32 bits = m->scp_dirty[w];
        while (bits) { int c = (int)(((w << 5) + (u32)__builtin_ctz(bits) - 0x7000) >> 4); bits &= bits - 1; ch_changed[c] = 1; any_ch = true; }
    }
    if (any_ch) for (int c = 0; c < 256; c++) if (ch_changed[c]) memcpy(&chars[c * 32], ram + (0x7000 + c * 16) * 2, 32);
    for (u32 w = 0x6000 >> 5; w < 0x7000 >> 5; w++) {          /* map words written */
        u32 bits = m->scp_dirty[w];
        while (bits) { int i = (int)((w << 5) + (u32)__builtin_ctz(bits) - 0x6000); bits &= bits - 1; u16 a = w16(ram, 0x6000 + (u32)i); if (a != text_key[i]) text_cell(i, a); }
    }
    if (any_ch || any_col) for (int i = 0; i < 4096; i++) { u16 a = (u16)text_key[i]; if (ch_changed[a & 0xff] || col_changed((a >> 8) & 0x3f)) text_cell(i, a); }
}
static void draw_text(sc_machine *m)
{
    const u16 *c = m->scp_ctrl; int scx = -(s16)(c[12] - 0x22), scy = -(s16)(c[13] - 8);
    float u0 = (scx - margin) / 512.0f, u1 = (scx + W + margin) / 512.0f, v0 = (scy & 511) / 512.0f, v1 = ((scy & 511) + H) / 512.0f;
    quad(&text.tex, M_TOP, -margin, 0, W + margin, H, 12, u0, v0, u1, v1, 0, 0);
}

/* ---------------- sprites: 16x16 pieces from an atlas ---------------- */
static sc_piece pc[SC_MAX_PIECES]; static int npc;
static C3D_Tex atlas;
#define SLOTS 4096
typedef struct { u32 key, used_at, ver; } slotinfo;      /* used_at: the last picture that drew it; ver: col_ver when decoded */
static slotinfo slots[SLOTS]; static s16 hashtab[16384]; static u32 picture; static int clock_hand;
static int find_slot(u32 key)
{
    for (int k = 0, h = (int)((key * 2654435761u) >> 18); k < 16384; k++, h = (h + 1) & 16383) {
        if (hashtab[h] < 0) return -1;
        if (hashtab[h] != 0x7fff && slots[hashtab[h]].key == key) return hashtab[h];
    }
    return -1;
}
static void hash_put(u32 key, int s) { for (int h = (int)((key * 2654435761u) >> 18); ; h = (h + 1) & 16383) if (hashtab[h] < 0 || hashtab[h] == 0x7fff) { hashtab[h] = (s16)s; return; } }
static void hash_del(u32 key) { for (int h = (int)((key * 2654435761u) >> 18), k = 0; k < 16384; k++, h = (h + 1) & 16383) { if (hashtab[h] < 0) return; if (hashtab[h] != 0x7fff && slots[hashtab[h]].key == key) { hashtab[h] = 0x7fff; return; } } }
static int tombs;
static void decode_piece(sc_machine *m, int s, int code, int colour)
{
    const u16 *pal = &pal16[colour << 4]; const u8 *t = m->sprites + (u32)code * 128;
    int sx = (s & 63) * 2, sy = (s >> 6) * 2; u16 *tex = (u16 *)atlas.data; slots[s].ver = col_ver[colour & 0x1ff];
    for (int by = 0; by < 2; by++) fl_add(&fl_spr, tex + blockat(sx, sy + by, 128, 128), 256);
    for (int by = 0; by < 2; by++) for (int bx = 0; bx < 2; bx++) {
        u16 *o = tex + blockat(sx + bx, sy + by, 128, 128);
        for (int y = 0; y < 8; y++) {
            const u8 *row = t + (by * 8 + y) * 8, *b = bx ? row : row + 4;     /* pixels 0-7 from bytes 4-7, 8-15 from bytes 0-3 */
            for (int x = 0; x < 8; x++) { int bit = 7 - x; int v = ((b[0] >> bit) & 1) << 3 | ((b[1] >> bit) & 1) << 2 | ((b[2] >> bit) & 1) << 1 | ((b[3] >> bit) & 1); o[zc[y * 8 + x]] = v ? pal[v] : 0; }
        }
    }
    scv.built++;
}
static int piece_slot(sc_machine *m, const sc_piece *p)
{
    u32 key = (u32)p->code << 9 | (u32)(p->colour & 0x1ff);
    int s = find_slot(key);
    if (s >= 0) {
        /* new colours: decode again, once a picture (a piece drawn many times is in use already) */
        if (slots[s].ver != col_ver[p->colour & 0x1ff]) decode_piece(m, s, p->code, p->colour);
        slots[s].used_at = picture; return s;
    }
    for (int k = 0; k < SLOTS; k++) {          /* the next slot not used by this picture */
        s = clock_hand; clock_hand = (clock_hand + 1) % SLOTS;
        if (slots[s].used_at != picture || !slots[s].key) break;
        s = -1;
    }
    if (s < 0) { scv.lost++; return -1; }
    if (slots[s].key) { hash_del(slots[s].key); tombs++; }
    if (tombs > 1024) { memset(hashtab, 0xff, sizeof hashtab); tombs = 0; for (int i = 0; i < SLOTS; i++) if (slots[i].key && i != s) hash_put(slots[i].key, i); }
    slots[s].key = key; slots[s].used_at = picture; hash_put(key, s);
    decode_piece(m, s, p->code, p->colour);
    return s;
}
static float stand_d(int y)
{
    if (y >= H) y = H - 1; if (y < 0) return -1;
    for (int k = y; k >= 0 && k > y - 24; k--) if (road_line[k]) return road_d[k];
    for (int k = y; k < H && k < y + 24; k++) if (road_line[k]) return road_d[k];
    return -1;
}
static void draw_sprites(sc_machine *m, bool stereo)
{
    static const int level_pri[4] = { 3, 6, 10, 10 };
    u64 tb = svcGetSystemTick(); npc = sc_build_sprites(m, pc, SC_SPR_XOFF, SC_SPR_YOFF); scv_part[4] += svcGetSystemTick() - tb;
    /* the chip draws the list from its end and the first drawn wins (src/video.c); here the last drawn wins,
       so draw from the start */
    for (int i = 0; i < npc; i++) {
        const sc_piece *p = &pc[i];
        if (p->w <= 0 || p->h <= 0 || p->x >= W + margin || p->x + p->w <= -margin || p->y >= H || p->y + p->h <= 0) continue;
        int s = piece_slot(m, p); if (s < 0) continue;
        /* the chip picks texel floor(i * 16 / size) for pixel i (counted from the far edge when flipped). Azahar
           samples at pixel centres; the console does not seem to (the chip-exact centre offsets gave stray lines
           there only), and a sample exactly on a texel edge reads the neighbour, at a piece's edge the next piece
           of the atlas. So the texture moves a quarter pixel along the screen: a pixel's corner then samples a
           quarter pixel into its texel and its centre three quarters, both inside the piece and (full size) the
           chip's texel, wherever the GPU samples between them */
        float ua = (s & 63) * 16 / 1024.0f, va = (s >> 6) * 16 / 1024.0f, ub = ua + 16 / 1024.0f, vb_ = va + 16 / 1024.0f;
        if (p->fx) { float q = ua; ua = ub; ub = q; } if (p->fy) { float q = va; va = vb_; vb_ = q; }
        float qu = (p->fx ? -4.0f : 4.0f) / p->w / 1024.0f, qv = (p->fy ? -4.0f : 4.0f) / p->h / 1024.0f;
        ua += qu; ub += qu; va += qv; vb_ += qv;
        float d = 0;
        if (stereo) { d = stand_d(p->bottom - 1); if (d < 0) d = p->scale >= 1 ? 0 : p->scale <= 0 ? 1 : 1 - p->scale; }
        quad(&atlas, M_SPRITE, p->x, p->y, p->x + p->w, p->y + p->h, level_pri[p->level & 3], ua, va, ub, vb_, d, d); scv.pieces++;
    }
}

/* ---------------- the screen: one eye (2D) or two, 400x240 each ---------------- */
static C3D_RenderTarget *targets[2]; static int view = -1; static float shift;
static void set_view(int v)
{
    if (v == view) return;
    C3D_FrameSync(); for (int e = 0; e < 2; e++) if (targets[e]) { C3D_RenderTargetDelete(targets[e]); targets[e] = NULL; }
    gfxSet3D(v != 0);
    for (int e = 0; e < (v ? 2 : 1); e++) {
        targets[e] = C3D_RenderTargetCreate(240, 400, GPU_RB_RGBA8, GPU_RB_DEPTH16); if (!targets[e]) { scv.lost++; continue; }
        C3D_RenderTargetSetOutput(targets[e], GFX_TOP, e ? GFX_RIGHT : GFX_LEFT, GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) | GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) | GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));
    }
    view = v; scv.view = v;
}
static void submit(void)
{
    C3D_BindProgram(&prog); C3D_SetAttrInfo(&attr);
    C3D_BufInfo *bi = C3D_GetBufInfo(); BufInfo_Init(bi); BufInfo_Add(bi, vb[slot], sizeof(vert), 2, 0x10);
    C3D_CullFace(GPU_CULL_NONE);
    for (int i = 0; i < 6; i++) C3D_TexEnvInit(C3D_GetTexEnv(i));
    C3D_TexEnvSrc(C3D_GetTexEnv(0), C3D_Both, GPU_TEXTURE0, 0, 0); C3D_TexEnvFunc(C3D_GetTexEnv(0), C3D_Both, GPU_REPLACE);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    for (int e = 0; e < 2; e++) if (targets[e]) {
        C3D_RenderTargetClear(targets[e], C3D_CLEAR_ALL, 0x000000ff, 0); C3D_FrameDrawOn(targets[e]);
        float ex = view ? (e ? shift : -shift) / 200 : 0; int mode = -1;
        C3D_SetScissor(GPU_SCISSOR_NORMAL, 0, 40, 240, 360);       /* the picture's sides */
        for (int i = 0; i < nb; i++) {
            const batch *b = &batches[i];
            if (b->mode != mode) {
                mode = b->mode;
                C3D_FVUnifSet(GPU_VERTEX_SHADER, u_eye, ex, mode == M_SPRITE ? 1 : 0, 200, 1 / 200.0f);
                C3D_AlphaTest(mode != M_OPAQUE, GPU_GREATER, 0x7f);
                C3D_DepthTest(mode != M_TOP, GPU_GEQUAL, mode == M_SPRITE || mode == M_TOP ? GPU_WRITE_COLOR : GPU_WRITE_ALL);
            }
            C3D_TexBind(0, b->tex);
            C3D_DrawElements(GPU_TRIANGLES, b->count * 6, C3D_UNSIGNED_SHORT, ib + b->first * 6);
        }
    }
}

void scv_vblank(sc_machine *m)
{
    if (scv_skip) return;
    shift = scv_slider * scv_strength * 7;                   /* pixels that an eye moves what is infinitely far */
    margin = scv_slider > 0.02f ? (int)ceilf(shift) + 1 : 0;
    set_view(margin ? 1 : 0);
    u64 w0 = svcGetSystemTick(); C3D_FrameBegin(0); scv.wait += svcGetSystemTick() - w0;    /* the GPU is done with every texture */
    u64 t = svcGetSystemTick();
    picture++; slot ^= 1; vp = vb[slot]; nq = nb = 0;
    scv.pieces = scv.built = scv.cells = 0;
    take_palette(m);
    for (int i = 0; i < 4; i++) lay[i].dirty = false;
    text.dirty = false;
    static const u16 order[8] = { 0x0123, 0x1230, 0x2301, 0x3012, 0x3210, 0x2103, 0x1032, 0x0321 };
    u16 ord = order[(m->scp_ctrl[15] & 0x1c) >> 2];
    bool shown[4] = { true, true, true, true };
    bool d = (m->scp_ctrl[15] & 0x80) != 0;
    if (d != dbl) { dbl = d; full_scan = true; }
    for (int L = 0; L < 4; L++) update_layer(m, L);
    update_text(m);
    memset(m->scp_dirty, 0, sizeof m->scp_dirty); full_scan = false;
    if (!fl_flush(&fl_lay)) { for (int i = 0; i < 4; i++) if (lay[i].dirty) C3D_TexFlush(&lay[i].tex); if (text.dirty) C3D_TexFlush(&text.tex); }
    u64 q1 = svcGetSystemTick(); scv_part[0] += q1 - t;
    road_depths(m, shown);
    bool stereo = margin > 0 && road_on;
    static const u8 lp[4] = { 0, 2, 4, 8 };
    for (int i = 0; i < 4; i++) draw_layer(m, (ord >> (12 - 4 * i)) & 15, i == 0 ? M_OPAQUE : M_LAYER, lp[i], stereo);
    u64 q2 = svcGetSystemTick(); scv_part[1] += q2 - q1;
    draw_sprites(m, stereo);
    if (!fl_flush(&fl_spr)) C3D_TexFlush(&atlas);
    u64 q3 = svcGetSystemTick(); scv_part[2] += q3 - q2;
    draw_text(m);
    if (scv_show_tex >= 0) {
        C3D_Tex *tx = scv_show_tex < 4 ? &lay[scv_show_tex].tex : scv_show_tex == 4 ? &text.tex : &atlas;
        nq = nb = 0; quad(tx, M_OPAQUE, 40, 0, 280, 240, 0, 0, 0, 1, 1, 0, 0);
    }
    scv.decode += svcGetSystemTick() - t; t = svcGetSystemTick();
    submit(); C3D_FrameEnd(0); scv_part[3] += svcGetSystemTick() - t;
    scv.quads = nq; scv.batches = nb;
}

void scv_open(void)
{
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE * 2);
    set_view(0);
    dvlb = DVLB_ParseFile((u32 *)sc_shbin, sc_shbin_size); shaderProgramInit(&prog); shaderProgramSetVsh(&prog, &dvlb->DVLE[0]);
    u_eye = shaderInstanceGetUniformLocation(prog.vertexShader, "eye");
    AttrInfo_Init(&attr); AttrInfo_AddLoader(&attr, 0, GPU_FLOAT, 3); AttrInfo_AddLoader(&attr, 1, GPU_FLOAT, 3);
    for (int i = 0; i < 2; i++) vb[i] = linearAlloc(MAXQ * 4 * sizeof(vert));
    ib = linearAlloc(MAXQ * 12);
    for (int i = 0; i < MAXQ; i++) { static const u8 q[6] = { 0, 2, 1, 1, 2, 3 }; for (int k = 0; k < 6; k++) ib[i * 6 + k] = (u16)(i * 4 + q[k]); }
    cell_order();
    for (int i = 0; i < 5; i++) {
        layer *L = i < 4 ? &lay[i] : &text; int w = i < 4 ? 1024 : 512;
        C3D_TexInit(&L->tex, w, 512, GPU_RGBA5551); C3D_TexSetFilter(&L->tex, GPU_NEAREST, GPU_NEAREST); C3D_TexSetWrap(&L->tex, GPU_REPEAT, GPU_REPEAT);
        memset(L->tex.data, 0, w * 512 * 2); memset(L->key, 0xff, sizeof L->key);
    }
    memset(chars, 0xff, sizeof chars); memset(text_key, 0xff, sizeof text_key);
    C3D_TexInit(&atlas, 1024, 1024, GPU_RGBA5551); C3D_TexSetFilter(&atlas, GPU_NEAREST, GPU_NEAREST); C3D_TexSetWrap(&atlas, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    memset(atlas.data, 0, 1024 * 1024 * 2);
    memset(hashtab, 0xff, sizeof hashtab); memset(slots, 0, sizeof slots);
}
void scv_close(void) { C3D_Fini(); }      /* (no C3D_FrameSync: when HOME closes a suspended app no vblank comes, it would wait for ever) */
