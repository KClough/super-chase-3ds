/* Super Chase on the New 3DS: CPU bench (no picture, no sound output). Runs the three CPUs with the same script
 * as the Mac host's --play and logs the time each CPU takes per frame to sdmc:/3ds/superchase/bench-log.txt.
 * ROMs: sdmc:/3ds/superchase/superchs.zip. BSD-3-Clause. */
#include "sc.h"
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DIR "sdmc:/3ds/superchase/"
static u64 ticks(void) { return svcGetSystemTick(); }
static double ms(u64 t) { return t * 1000.0 / SYSCLOCK_ARM11; }

int main(void)
{
    gfxInitDefault(); consoleInit(GFX_TOP, NULL);
    osSetSpeedupEnable(true);
    FILE *lg = fopen(DIR "bench-log.txt", "w");
    #define LOG(...) do { printf(__VA_ARGS__); if (lg) fprintf(lg, __VA_ARGS__); } while (0)
    static sc_machine M; sc_machine *m = &M; g_sc = m;
    LOG("loading ROMs\n");
    if (!sc_load_roms(m, DIR "superchs.zip")) { LOG("ROMs missing\n"); if (lg) fclose(lg); while (aptMainLoop()) { hidScanInput(); if (hidKeysDown() & KEY_START) break; gspWaitForVBlank(); } gfxExit(); return 0; }
    sc_reset(m); sc_ticks = ticks;
    int frames = 4200; u64 w0 = svcGetSystemTick(), worst = 0;
    LOG("frame |  main   sub  sound | total worst (ms per frame)\n");
    for (int f = 0; f < frames && aptMainLoop(); f++) {
        hidScanInput(); if (hidKeysDown() & KEY_START) break;
        sc_controls c = { 0 }; c.low_gear = true;
        c.coin = f >= 1200 && f < 1206; c.start = f >= 1300 && f < 1306; c.gas = f >= 1400;
        sc_apply_controls(m, &c);
        u64 t = svcGetSystemTick(); sc_run_frame(m); t = svcGetSystemTick() - t; if (t > worst) worst = t;
        if (f % 300 == 299) {
            u64 w = svcGetSystemTick() - w0;
            LOG("%5d | %5.2f %5.2f %5.2f | %5.2f %5.2f\n", f + 1, ms(m->prof[0]) / 300, ms(m->prof[1]) / 300, ms(m->prof[2]) / 300, ms(w) / 300, ms(worst));
            if (lg) fflush(lg);
            memset(m->prof, 0, sizeof m->prof); worst = 0; w0 = svcGetSystemTick();
        }
    }
    LOG("DONE\n"); if (lg) fclose(lg);
    gfxExit(); return 0;
}
