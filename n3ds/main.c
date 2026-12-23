/* Super Chase on the New 3DS. BSD-3-Clause.
 * Core 0: the main 68EC020 (recompiled) and the picture. Core 2: the sub 68000 and the sound board (68000 +
 * ES5505), a frame at a time; the two sides only meet through RAM. The sound of a frame goes out a frame later.
 * The MAME set superchs.zip (or superchsu.zip) goes in sdmc:/3ds/superchase/.
 * Test runs: superchase-test.txt there: "frames <n>", "shot <n>", "pace" (real time, else flat out), "play" (coin,
 * start and gas by script), "stereo <percent>" (the slider), "flip <n>" (2D and 3D in turn), "prof".
 * Log: superchase-log.txt. */
#include "sc.h"
#include "es5505.h"
#include "video_3ds.h"
#include <3ds.h>
#include <citro3d.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

u32 __stacksize__ = 1 << 20;
#define DIR "sdmc:/3ds/superchase/"
#define SCREEN_HZ (268111856.0 / 4481136.0)      /* 59.83: one game frame a refresh */
u64 sc_cpu_interp_count(void);

/* The log never touches the SD card from the game's threads: lines go to a RAM buffer, a writer thread at the
   lowest priority appends it about once a second, the rest at quit. */
static FILE *lg;
#define LOGBUF (64 * 1024)
static char logbuf[2][LOGBUF]; static int lognow, logn; static LightLock loglock; static Thread logth; static volatile bool logquit;
static void log_put(const char *b)
{
    if (!lg) return;
    int n = strlen(b);
    LightLock_Lock(&loglock);
    if (logn + n <= LOGBUF) { memcpy(logbuf[lognow] + logn, b, n); logn += n; }
    LightLock_Unlock(&loglock);
}
static void log_swap_write(void)
{
    LightLock_Lock(&loglock); int k = lognow, n = logn; lognow ^= 1; logn = 0; LightLock_Unlock(&loglock);
    if (n) { fwrite(logbuf[k], 1, n, lg); fflush(lg); }
}
static void log_writer(void *arg) { (void)arg; for (int t = 0; !logquit; t++) { svcSleepThread(100000000LL); if (t % 10 == 9) log_swap_write(); } }
static void log_start(const char *path)
{
    lg = fopen(path, "w"); if (!lg) return;
    LightLock_Init(&loglock);
    logth = threadCreate(log_writer, NULL, 16 * 1024, 0x3f, 0, false);
}
static void log_end(void)
{
    if (!lg) return;
    logquit = true;
    if (logth && R_FAILED(threadJoin(logth, 500000000LL))) { lg = NULL; return; }
    if (logth) threadFree(logth);
    log_swap_write(); fclose(lg); lg = NULL;
}
static void say(const char *f, ...) { va_list a; va_start(a, f); char b[400]; vsnprintf(b, sizeof b, f, a); va_end(a); log_put(b); }
static double ms(u64 t) { return (double)t / CPU_TICKS_PER_MSEC; }

/* ---------------- core 2: the sub CPU and the sound board, a frame each time it is started ---------------- */
#define NBUF 10
#define BUFLEN 1024
#define AHEAD 3
static sc_machine *M;
static LightSemaphore go, done; static Thread th; static volatile bool stop; static bool dsp, busy, two_cores;
static ndspWaveBuf wb[NBUF]; static s16 *wdata; static int wat; static volatile u64 side_ticks; static volatile int gaps, peak;
static int rate;
static void push(const s16 *src, int n)
{
    ndspWaveBuf *w = &wb[wat]; s16 *o = wdata + wat * BUFLEN * 2;
    if (w->status == NDSP_WBUF_QUEUED || w->status == NDSP_WBUF_PLAYING) return;
    if (n > BUFLEN) n = BUFLEN;
    if (src) {
        for (int i = 0; i < n * 2; i++) { int v = src[i] * 2; o[i] = (s16)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }   /* (the chip's level is low) */
        for (int i = 0; i < n * 2; i += 16) if (abs(o[i]) > peak) peak = abs(o[i]);
    } else memset(o, 0, (size_t)n * 4);
    memset(w, 0, sizeof *w); w->data_vaddr = o; w->nsamples = n; DSP_FlushDataCache(o, n * 4); ndspChnWaveBufAdd(0, w); wat = (wat + 1) % NBUF;
}
/* The main CPU and the sub (road) CPU meet PARTS times a frame: with a whole frame between meetings each sees the
   other's results a frame late, and the player's car (main) and the road (sub) chase each other: the car shakes.
   Core 2 runs sub part k as soon as core 0 has merged part k-1, and the sound board (which only talks to the main CPU,
   through its own mailbox) in the time it would otherwise wait. */
#define PARTS 4
static volatile int allow, subdone;
static void audio_out(void)
{
    if (!dsp) return;
    int q = 0; for (int i = 0; i < NBUF; i++) q += wb[i].status == NDSP_WBUF_QUEUED || wb[i].status == NDSP_WBUF_PLAYING;
    if (!q) { gaps++; for (int i = 0; i < AHEAD; i++) push(NULL, M->audio_n); }
    if (q < NBUF - 2) push(M->audio, M->audio_n);
    int r = es5505_rate(M->es); if (r != rate) rate = r;
    float k = (q - AHEAD) * 0.004f; if (k > 0.012f) k = 0.012f; if (k < -0.012f) k = -0.012f;
    ndspChnSetRate(0, rate * (1 + k));
}
static void side_frame(void)
{
    int si = 0;
    for (int k = 0; k < PARTS; k++) {
        while (allow < k) { if (si < SC_LINES) sc_snd_slice(M, si++); }
        __sync_synchronize();
        sc_run_sub_part(M, k, PARTS);
        __sync_synchronize(); subdone = k + 1;
    }
    while (si < SC_LINES) sc_snd_slice(M, si++);
    audio_out();
}
static void worker(void *p) { (void)p; for (;;) { LightSemaphore_Acquire(&go, 1); if (stop) return; u64 t = svcGetSystemTick(); side_frame(); side_ticks += svcGetSystemTick() - t; LightSemaphore_Release(&done, 1); } }
static void side_start(void) { allow = 0; subdone = 0; __sync_synchronize(); if (two_cores) { busy = true; LightSemaphore_Release(&go, 1); } }
/* core 0's side of part k: after its main part, wait for the sub's part, merge, let the sub go on */
static void side_meet(int k)
{
    if (!two_cores) { u64 t = svcGetSystemTick(); sc_run_sub_part(M, k, PARTS); if (k == PARTS - 1) { for (int i = 0; i < SC_LINES; i++) sc_snd_slice(M, i); audio_out(); } side_ticks += svcGetSystemTick() - t; }
    else while (subdone < k + 1) { }
    __sync_synchronize(); sc_sync_shared(M); __sync_synchronize(); allow = k + 1;
}
static void side_wait(void) { if (busy) LightSemaphore_Acquire(&done, 1); busy = false; }
static void side_open(void)
{
    if (R_SUCCEEDED(ndspInit())) {
        dsp = true; wdata = linearAlloc(NBUF * BUFLEN * 4); rate = es5505_rate(M->es);
        ndspSetOutputMode(NDSP_OUTPUT_STEREO); ndspChnReset(0); ndspChnSetInterp(0, NDSP_INTERP_LINEAR); ndspChnSetRate(0, rate); ndspChnSetFormat(0, NDSP_FORMAT_STEREO_PCM16);
    } else say("no sound: dspfirm.cdc is missing\n");
    LightSemaphore_Init(&go, 0, 4); LightSemaphore_Init(&done, 0, 4);
    th = threadCreate(worker, NULL, 128 * 1024, 0x28, 2, false);
    two_cores = th != NULL;
    if (!th) say("no thread on core 2: is this a New 3DS? Everything runs on core 0\n");
}

/* ---------------- tests ---------------- */
static u64 tick(void) { return svcGetSystemTick(); }
static struct { bool on, pace, play, prof; int frames, nshots, shots[64], stereo, flip, tex; } test = { .tex = -1 };
static void load_test(void)
{
    FILE *f = fopen(DIR "superchase-test.txt", "r"); if (!f) return; test.on = true; char w[32]; int n;
    while (fscanf(f, "%31s", w) == 1) {
        if (!strcmp(w, "pace")) test.pace = true; else if (!strcmp(w, "play")) test.play = true; else if (!strcmp(w, "prof")) test.prof = true;
        else if (fscanf(f, "%d", &n) == 1) { if (!strcmp(w, "frames")) test.frames = n; else if (!strcmp(w, "flip")) test.flip = n; else if (!strcmp(w, "stereo")) test.stereo = n; else if (!strcmp(w, "tex")) test.tex = n; else if (!strcmp(w, "shot") && test.nshots < 64) test.shots[test.nshots++] = n; }
    }
    fclose(f);
}
static void shot(int n)
{
    for (int i = 0; i < 3; i++) gspWaitForVBlank();
    for (int e = 0; e < (scv.view ? 2 : 1); e++) {         /* the right eye's: shot<n>r.ppm */
        const u8 *fb = gfxGetFramebuffer(GFX_TOP, e ? GFX_RIGHT : GFX_LEFT, NULL, NULL); GSPGPU_InvalidateDataCache(fb, 240 * 400 * 3);
        char b[64]; snprintf(b, sizeof b, DIR "shot%d%s.ppm", n, e ? "r" : ""); FILE *f = fopen(b, "wb"); if (!f) return;
        u8 *o = malloc(400 * 240 * 3);
        for (int y = 0; y < 240; y++) for (int x = 0; x < 400; x++) { const u8 *p = fb + (x * 240 + 239 - y) * 3; u8 *q = o + (y * 400 + x) * 3; q[0] = p[2]; q[1] = p[1]; q[2] = p[0]; }
        fprintf(f, "P6\n400 240\n255\n"); fwrite(o, 1, 400 * 240 * 3, f); fclose(f); free(o);
    }
}
static u32 hash(sc_machine *m)
{
    u32 h = 2166136261u;
    const u8 *p[] = { m->ram_main, m->shared, m->spriteram, m->ram_sub }; const size_t n[] = { sizeof m->ram_main, sizeof m->shared, sizeof m->spriteram, sizeof m->ram_sub };
    for (int k = 0; k < 4; k++) for (size_t i = 0; i < n[k]; i++) h = (h ^ p[k][i]) * 16777619u;
    return h;
}
static void script(sc_controls *c, int f)          /* the same inputs as the Mac host's --play */
{
    memset(c, 0, sizeof *c); c->low_gear = false;
    c->coin = f >= 1200 && f < 1206; c->start = f >= 1300 && f < 1306; c->gas = f >= 1400;
}

/* ---------------- playing ---------------- */
static sc_controls ctl; static bool low_gear = true; static int coin_t = -1;
static void help(void)
{
    printf("\x1b[2J\x1b[2;4HSUPER CHASE\n\n");
    printf("   Circle Pad   steer\n   A or ZR      gas\n   B or ZL      brake\n   L            gear (low / high): %s\n   R, X or Y    nitro\n"
           "   START        coin and start\n   SELECT       coin\n\n   Up / Down    3D depth: %d %%\n   START+SELECT quit\n", low_gear ? "LOW" : "HIGH", (int)(scv_strength * 100 + 0.5f));
}
static void controls(void)
{
    hidScanInput(); u32 k = hidKeysHeld(), d = hidKeysDown(); circlePosition cp; hidCircleRead(&cp);
    memset(&ctl, 0, sizeof ctl);
    int x = cp.dx; if (abs(x) < 12) x = 0; else x -= x > 0 ? 12 : -12;
    float sx = x / 130.0f; if (sx > 1) sx = 1; if (sx < -1) sx = -1;
    ctl.steer = sx * (0.45f + 0.55f * fabsf(sx));          /* finer near the middle */
    if (k & KEY_DLEFT) ctl.steer = -1; if (k & KEY_DRIGHT) ctl.steer = 1;
    ctl.gas = k & (KEY_A | KEY_ZR); ctl.brake = k & (KEY_B | KEY_ZL); ctl.nitro = k & (KEY_R | KEY_X | KEY_Y);
    if (d & KEY_L) { low_gear = !low_gear; help(); }
    ctl.low_gear = low_gear;
    if (d & KEY_START) coin_t = 0;                          /* START: a coin, then start */
    if (coin_t >= 0) { ctl.coin = coin_t < 6; ctl.start = coin_t >= 30 && coin_t < 40; if (++coin_t > 40) coin_t = -1; }
    if (k & KEY_SELECT) ctl.coin = true;
    scv_slider = osGet3DSliderState();
    if (d & (KEY_DUP | KEY_DDOWN)) { scv_strength += d & KEY_DUP ? 0.1f : -0.1f; if (scv_strength < 0.2f) scv_strength = 0.2f; if (scv_strength > 2) scv_strength = 2; help(); }
}

int main(void)
{
    gfxInitDefault(); consoleInit(GFX_BOTTOM, NULL); osSetSpeedupEnable(true);
    log_start(DIR "superchase-log.txt"); load_test();
    printf("\x1b[2;4HSUPER CHASE\n\n   Reading the ROMs...\n");
    static sc_machine Mach; M = &Mach; g_sc = M;
    bool n3 = false; APT_CheckNew3DS(&n3);
    if (!sc_load_roms(M, DIR "superchs.zip;" DIR "superchsu.zip")) {
        say("STOPPED: ROMs missing\n"); printf("\n   Put superchs.zip (the MAME set) in\n   sdmc:/3ds/superchase/\n\n   START: quit\n");
        while (aptMainLoop()) { hidScanInput(); if (hidKeysDown() & KEY_START) break; gspWaitForVBlank(); }
        log_end(); gfxExit(); return 1;
    }
    FILE *df = fopen(DIR "depth.txt", "r"); if (df) { int dd; if (fscanf(df, "%d", &dd) == 1 && dd >= 20 && dd <= 200 && !test.on) scv_strength = dd / 100.0f; fclose(df); }
    scv_open(); sc_reset(M); M->dual = true; side_open();
    if (test.nshots) gfxSetDoubleBuffering(GFX_TOP, false);
    say("new3ds %d, two cores %d, linear free %u KB\nframe | main side picture | worst speed drawn gaps | pieces quads batches built cells lost | hash interp gpu view\n", n3, two_cores, (unsigned)linearSpaceFree() / 1024);
    help();
    scv_slider = test.stereo / 100.0f; scv_show_tex = test.tex;
    if (test.prof) sc_ticks = tick;
    u32 due = C3D_FrameCounter(0); u64 t0 = svcGetSystemTick(), run = 0, worst = 0, side = 0, pic = 0, pic_ticks = 0; int drawn = 0, late = 0, built = 0, cells = 0, maxb = 0, maxq = 0; const int every = 300;
    for (int f = 1; aptMainLoop(); f++) {
        if (test.on && test.play) script(&ctl, f - 1);      /* the Mac host counts from 0: its picture n is ours n + 1 */
        else if (!test.on) { controls(); if ((hidKeysHeld() & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT)) break; }
        else { hidScanInput(); if ((hidKeysHeld() & (KEY_START | KEY_SELECT)) == (KEY_START | KEY_SELECT)) break; }
        if (test.on && test.frames && f > test.frames) break;
        if (test.flip) scv_slider = f / test.flip % 2 ? 1 : 0;
        sc_apply_controls(M, &ctl);
        /* this frame: core 2 runs the sub and the sound while core 0 draws the last frame's picture and runs the main CPU */
        u64 t = svcGetSystemTick();
        scv_skip = late > 0; drawn += !scv_skip;
        side_start();
        { u64 p0 = svcGetSystemTick(); scv_vblank(M); pic_ticks += svcGetSystemTick() - p0; }
        for (int k = 0; k < PARTS; k++) { sc_run_main_part(M, k, PARTS); side_meet(k); }
        side_wait();
        u64 t2 = svcGetSystemTick(); run += t2 - t; if (t2 - t > worst) worst = t2 - t;
        built += scv.built; cells += scv.cells; if (scv.batches > maxb) maxb = scv.batches; if (scv.quads > maxq) maxq = scv.quads;
        for (int i = 0; i < test.nshots; i++) if (test.shots[i] == f) { scv_skip = false; scv_vblank(M); shot(f); }
        if (!test.on || test.pace) {
            due++; s32 ahead = (s32)(due - C3D_FrameCounter(0));
            while (ahead > 0) { gspWaitForVBlank(); ahead = (s32)(due - C3D_FrameCounter(0)); }
            late = ahead < 0 ? -ahead : 0; if (late > 6) { due = C3D_FrameCounter(0); late = 0; }
            if (late && (f & 3) == 0) late = 0;          /* never without any picture */
        }
        if (f % every == 0) {
            u64 now = svcGetSystemTick(); double wall = ms(now - t0);
            say("%5d | %6.2f %6.2f %6.2f | %6.2f %5.1f%% %3d %d | %d %d %d %.1f %.0f %d | %08x %llu %.2f %d\n", f, ms(run - (pic_ticks - pic)) / every, ms(side_ticks - side) / every, ms(pic_ticks - pic) / (drawn ? drawn : 1), ms(worst), 100 * every * 1000 / SCREEN_HZ / wall, drawn, gaps,
                scv.pieces, maxq, maxb, (double)built / every, (double)cells / every, scv.lost, (unsigned)hash(M), (unsigned long long)sc_cpu_interp_count(), C3D_GetDrawingTime(), scv.view);
            if (test.prof) { say("      main %.2f sub %.2f sound %.2f | cells %.2f layers %.2f sprites %.2f submit %.2f wait %.2f build %.2f\n", ms(M->prof[0]) / every, ms(M->prof[1]) / every, ms(M->prof[2]) / every,
                ms(scv_part[0]) / every, ms(scv_part[1]) / every, ms(scv_part[2]) / every, ms(scv_part[3]) / every, ms(scv.wait) / every, ms(scv_part[4]) / every); memset(M->prof, 0, sizeof M->prof); memset(scv_part, 0, sizeof scv_part); scv.wait = 0; }
            t0 = svcGetSystemTick(); run = worst = 0; side = side_ticks; pic = pic_ticks; drawn = built = cells = maxb = maxq = 0;
        }
    }
    say("DONE peak %d\n", peak);
    if (!test.on) { FILE *f = fopen(DIR "depth.txt", "w"); if (f) { fprintf(f, "%d\n", (int)(scv_strength * 100 + 0.5f)); fclose(f); } }
    /* closing: never wait without a limit (when HOME closes a suspended app, things that wait for a vblank never end) */
    stop = true; LightSemaphore_Release(&go, 1); if (th) threadJoin(th, 500000000LL); if (dsp) { ndspChnWaveBufClear(0); ndspExit(); }
    scv_close(); log_end(); gfxExit(); return 0;
}
