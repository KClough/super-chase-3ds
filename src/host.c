/* Mac host: plays Super Chase in a window (SDL2), or runs a script headless and writes pictures. BSD-3-Clause.
 *   sc <zip>[;zip...] [--frames n] [--shot a,b,c] [--play] [--headless] [--wav f] [--hash] [--prof]
 *   --play: coin at 1200, start at 1300 (as tools/mame_shots.lua is driven), gas held after 1400. */
#include "sc.h"
#include "miniz.h"
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef SC_SDL
#include <SDL.h>
#endif

static u32 frame_rgba[SC_W * SC_H];
static void write_png(const char *path, const u32 *rgba, int w, int h)
{
    size_t n = 0;
    void *png = tdefl_write_image_to_png_file_in_memory(rgba, w, h, 4, &n);
    FILE *f = fopen(path, "wb"); if (f && png) fwrite(png, 1, n, f); if (f) fclose(f);
    mz_free(png);
}
static u32 hash_ram(sc_machine *m)
{
    u32 h = 2166136261u;
    const u8 *p[] = { m->ram_main, m->shared, m->spriteram, m->ram_sub }; const size_t n[] = { sizeof m->ram_main, sizeof m->shared, sizeof m->spriteram, sizeof m->ram_sub };
    for (int k = 0; k < 4; k++) for (size_t i = 0; i < n[k]; i++) h = (h ^ p[k][i]) * 16777619u;
    return h;
}

/* the same presses as tools/mame_shots.lua with TZ_PRESS="1200:Coin 1:6,1300:1 Player Start:6,1400:Gas Pedal:..." */
static void script(sc_controls *c, int f)
{
    memset(c, 0, sizeof *c);
    c->low_gear = getenv("SC_LOWG") != NULL;          /* high, as MAME's default */
    c->coin = f >= 1200 && f < 1206;
    c->start = f >= 1300 && f < 1306;
    c->gas = f >= 1400;
    const char *st = getenv("SC_STEER"); if (st && f >= 2600) c->steer = (float)atof(st);
    if (getenv("SC_FUZZ")) {          /* (coverage runs) varied driving, and coins to continue */
        u32 r = (u32)f * 2654435761u; r ^= r >> 15;
        c->steer = sinf(f / 53.0f) * (0.3f + 0.7f * fabsf(sinf(f / 400.0f)));
        c->brake = (f / 90) % 7 == 3; c->gas = f >= 1400 && !c->brake;
        c->low_gear = (f / 500) % 3 != 1; c->nitro = (f / 60) % 23 == 5;
        if (f > 1400) { c->coin = f % 1500 < 6; c->start = f % 1500 >= 100 && f % 1500 < 106; }
        (void)r;
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "sc <superchs.zip> [--frames n] [--shot a,b] [--play] [--headless] [--hash] [--prof]\n"); return 1; }
    int frames = 0; bool play = false, headless = false, hash = false, prof = false; const char *shots = "";
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--frames") && i + 1 < argc) frames = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--shot") && i + 1 < argc) shots = argv[++i];
        else if (!strcmp(argv[i], "--play")) play = true;
        else if (!strcmp(argv[i], "--headless")) headless = true;
        else if (!strcmp(argv[i], "--hash")) hash = true;
        else if (!strcmp(argv[i], "--prof")) prof = true;
    }
    static sc_machine M; sc_machine *m = &M; g_sc = m;
    if (!sc_load_roms(m, argv[1])) return 1;
    { extern int sc_idle_skip, sc_recomp_enabled; if (getenv("SC_NOSKIP")) sc_idle_skip = 0; if (getenv("SC_NORC")) sc_recomp_enabled = 0; }
    { extern int sc_show; if (getenv("SC_SHOW")) sc_show = (int)strtol(getenv("SC_SHOW"), 0, 0); }
    sc_reset(m);
    if (getenv("SC_DUMP")) { FILE *f = fopen("main.bin", "wb"); fwrite(m->rom_main, 1, 0x100000, f); fclose(f); f = fopen("sub.bin", "wb"); fwrite(m->rom_sub, 1, 0x40000, f); fclose(f); f = fopen("snd.bin", "wb"); fwrite(m->rom_snd, 1, 0x40000, f); fclose(f); return 0; }
#ifdef SC_PCPROF
    { extern u32 *sc_pc_count[3]; for (int c = 0; c < 3; c++) sc_pc_count[c] = calloc(0x80000, 4); }
    int prof_from = getenv("SC_PROF_FROM") ? atoi(getenv("SC_PROF_FROM")) : 0;
#endif
    if (headless) {
        clock_t t0 = clock();
        FILE *wav = getenv("SC_WAV") ? fopen(getenv("SC_WAV"), "wb") : NULL; long wav_n = 0; int wav_rate = 0;
        if (wav) fseek(wav, 44, SEEK_SET);
        for (int f = 0; !frames || f < frames; f++) {
            sc_controls c; if (play) script(&c, f); else memset(&c, 0, sizeof c);
            sc_apply_controls(m, &c);
#ifdef SC_PCPROF
            if (f == prof_from) { extern u32 *sc_pc_count[3]; for (int k = 0; k < 3; k++) memset(sc_pc_count[k], 0, 0x80000 * 4); }
#endif
            { const char *sp = getenv("SC_SPLIT");      /* (test) the 3DS's order: 1 sub+sound first, 2 main first */
              if (sp && *sp == '1') { sc_run_subsnd_frame(m); sc_run_main_frame(m); }
              else if (sp && *sp == '2') { sc_run_main_frame(m); sc_run_subsnd_frame(m); }
              else if (sp && *sp == '4') { int n = atoi(sp + 1); m->dual = true; for (int k = 0; k < n; k++) { sc_run_main_part(m, k, n); sc_run_subsnd_part(m, k, n); sc_sync_shared(m); } }
              else if (sp && *sp == '5') { int n = atoi(sp + 1); m->dual = true; for (int k = 0; k < n; k++) { sc_run_main_part(m, k, n); sc_run_sub_part(m, k, n); sc_sync_shared(m); } for (int i = 0; i < SC_LINES; i++) sc_snd_slice(m, i); }
              else if (sp && *sp == '3') { m->dual = true; sc_run_main_frame(m); sc_run_subsnd_frame(m); sc_sync_shared(m); }
              else sc_run_frame(m); }
            if (wav) { extern int es5505_rate(const es5505 *); wav_rate = es5505_rate(m->es); fwrite(m->audio, 4, (size_t)m->audio_n, wav); wav_n += m->audio_n; }
            const char *s = shots; bool want = false;
            while (*s) { int n = atoi(s); if (n == f) want = true; s = strchr(s, ','); if (!s) break; s++; }
            static u8 spr_ring[4][sizeof m->spriteram], spr_now[sizeof m->spriteram]; int lag = getenv("SC_SPRLAG") ? atoi(getenv("SC_SPRLAG")) : 0;   /* (test) sprites n frames late */
            if (lag > 3) lag = 3;
            memcpy(spr_ring[f & 3], m->spriteram, sizeof spr_now);
            if (want) { if (lag) { memcpy(spr_now, m->spriteram, sizeof spr_now); memcpy(m->spriteram, spr_ring[(f - lag) & 3], sizeof spr_now); }
                        sc_render(m, frame_rgba); char p[64]; snprintf(p, sizeof p, "shot_%d.png", f); write_png(p, frame_rgba, SC_W, SC_H);
                        if (lag) memcpy(m->spriteram, spr_now, sizeof spr_now); }
            if (getenv("SC_CAR") && f >= atoi(getenv("SC_CAR")) && f < atoi(getenv("SC_CAR")) + 40) {   /* (debug) the lowest big sprite */
                static sc_piece pc[SC_MAX_PIECES]; int n = sc_build_sprites(m, pc, SC_SPR_XOFF, SC_SPR_YOFF), minx = 999, maxx = -999, miny = 999, maxy = -999;
                for (int i = 0; i < n; i++) if (pc[i].bottom > 200 && pc[i].scale > 0.9f) { if (pc[i].x < minx) minx = pc[i].x; if (pc[i].x + pc[i].w > maxx) maxx = pc[i].x + pc[i].w; if (pc[i].y < miny) miny = pc[i].y; if (pc[i].y + pc[i].h > maxy) maxy = pc[i].y + pc[i].h; }
                printf("car f %d: x %d-%d y %d-%d\n", f, minx, maxx, miny, maxy);
            }
            if (getenv("SC_RZ") && f >= atoi(getenv("SC_RZ")) && f < atoi(getenv("SC_RZ")) + 30) {     /* (debug) road row zoom */
                const u16 *c = m->scp_ctrl; bool dbl = c[15] & 0x80; printf("rz f %d ctl %04x:", f, c[15]);
                for (int L = 2; L < 4; L++) { s32 xz = 0x10000 - (c[8 + L] & 0xff00); u32 rz = (dbl ? 0x5000 : 0x3000) + (L - 2) * 0x200;
                    int mn = 0x7fffffff, mx = 0; for (int sy = 0; sy < 512; sy++) { u16 r = (u16)(m->scp_ram[(rz + sy) * 2] << 8 | m->scp_ram[(rz + sy) * 2 + 1]); s32 st = xz - (r ? (r & 0xff) << 8 : 0); if (r && st < mn) mn = st; if (r && st > mx) mx = st; }
                    printf("  L%d xz %x step %x..%x", L, xz, mn, mx); }
                printf("\n"); }
            if (getenv("SC_LEVELS") && f == atoi(getenv("SC_LEVELS"))) {      /* (debug) sprite levels in use */
                static sc_piece pc[SC_MAX_PIECES]; int n = sc_build_sprites(m, pc, SC_SPR_XOFF, SC_SPR_YOFF), cnt[4] = {0};
                for (int i = 0; i < n; i++) cnt[pc[i].level & 3]++;
                printf("levels f %d ctl15 %04x: %d %d %d %d\n", f, m->scp_ctrl[15], cnt[0], cnt[1], cnt[2], cnt[3]);
                for (int i = 0; i < n; i++) if (pc[i].y > 100 && pc[i].y < 140 && pc[i].x > 40 && pc[i].x < 100) printf("  piece x %d y %d level %d\n", pc[i].x, pc[i].y, pc[i].level);
            }
            if (getenv("SC_PALCNT")) {           /* (debug) frames whose colours / map / chars change */
                static u8 pp[sizeof m->palette], sp[sizeof m->scp_ram]; static int pc, mc, cc;
                pc += memcmp(pp, m->palette, sizeof pp) != 0; mc += memcmp(sp, m->scp_ram, 0x4000 * 2) != 0; cc += memcmp(sp + 0xe000, m->scp_ram + 0xe000, 0x2000) != 0;
                memcpy(pp, m->palette, sizeof pp); memcpy(sp, m->scp_ram, sizeof sp);
                if (f % 600 == 599) { printf("f %d: palette changed in %d frames, maps %d, chars %d\n", f, pc, mc, cc); pc = mc = cc = 0; }
            }
            if (getenv("SC_CTRL") && f % 100 == 0) { printf("f %d ctrl:", f); for (int i = 0; i < 0x18; i++) printf(" %04x", m->scp_ctrl[i]); printf("\n"); }
            if (getenv("SC_PEEK") && f % 100 == 0) { printf("f %d:", f); for (const char *q = getenv("SC_PEEK"); *q; ) { u32 a = (u32)strtoul(q, (char **)&q, 16); printf(" %06x=%04x", a, sc_read16(0, a)); while (*q == ',') q++; } printf("\n"); }
            if (hash && f % 600 == 0) printf("frame %d hash %08x pc %06x %06x %06x\n", f, hash_ram(m), sc_cpu_pc(0), sc_cpu_pc(1), sc_cpu_pc(2));
        }
        if (prof) { extern u64 sc_idle_skipped[2]; extern u64 sc_recomp_interp_count[3]; printf("interpreted instructions: %llu %llu %llu\n", (unsigned long long)sc_recomp_interp_count[0], (unsigned long long)sc_recomp_interp_count[1], (unsigned long long)sc_recomp_interp_count[2]); printf("%.2f s for %d frames, cycles skipped: main %.1f%% sub %.1f%%\n", (double)(clock() - t0) / CLOCKS_PER_SEC, frames, 100.0 * sc_idle_skipped[0] / ((double)frames * (SC_MAIN_HZ / 60)), 100.0 * sc_idle_skipped[1] / ((double)frames * (SC_SUB_HZ / 60))); }
        if (getenv("SC_EEDUMP")) { for (int i = 0; i < 64; i++) printf("%04x%c", m->eeprom.data[i], i % 16 == 15 ? '\n' : ' '); }
        if (wav) {           /* 16-bit stereo PCM header */
            u32 h[11] = { 0x46464952, (u32)(36 + wav_n * 4), 0x45564157, 0x20746d66, 16, 0x00020001, (u32)wav_rate, (u32)wav_rate * 4, 0x00100004, 0x61746164, (u32)(wav_n * 4) };
            fseek(wav, 0, SEEK_SET); fwrite(h, 4, 11, wav); fclose(wav);
        }
#ifdef SC_PCPROF
        { extern u32 *sc_pc_count[3]; FILE *f = fopen("pcprof.bin", "wb"); for (int c = 0; c < 3; c++) fwrite(sc_pc_count[c], 4, 0x80000, f); fclose(f); }
#endif
        return 0;
    }
#ifdef SC_SDL
    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO);
    SDL_Window *win = SDL_CreateWindow("Super Chase", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 960, 720, SDL_WINDOW_RESIZABLE);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    SDL_RenderSetLogicalSize(ren, 960, 720);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, SC_W, SC_H);
    bool low = true;
    for (int f = 0;; f++) {
        SDL_Event e; bool quit = false;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) quit = true;
            if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_SPACE) low = !low;
            if (e.type == SDL_KEYDOWN && e.key.keysym.sym == SDLK_ESCAPE) quit = true;
        }
        if (quit) break;
        const u8 *k = SDL_GetKeyboardState(NULL);
        sc_controls c = { 0 };
        c.steer = k[SDL_SCANCODE_LEFT] ? -1 : k[SDL_SCANCODE_RIGHT] ? 1 : 0;
        c.gas = k[SDL_SCANCODE_Z]; c.brake = k[SDL_SCANCODE_X]; c.nitro = k[SDL_SCANCODE_C]; c.low_gear = low;
        c.coin = k[SDL_SCANCODE_5]; c.start = k[SDL_SCANCODE_1]; c.test = k[SDL_SCANCODE_F2];
        sc_apply_controls(m, &c);
        sc_run_frame(m);
        sc_render(m, frame_rgba);
        SDL_UpdateTexture(tex, NULL, frame_rgba, SC_W * 4);
        SDL_RenderClear(ren); SDL_RenderCopy(ren, tex, NULL, NULL); SDL_RenderPresent(ren);
    }
#endif
    return 0;
}
