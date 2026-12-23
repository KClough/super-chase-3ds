/* Super Chase video on the New 3DS (citro3d). BSD-3-Clause. */
#pragma once
#include "sc.h"
typedef struct { int quads, batches, pieces, built, cells, lost, view; u64 decode, wait; } scv_stats;
extern scv_stats scv;
extern u64 scv_part[5];                            /* colours+cells, layers, sprites, submit */
void scv_open(void);
void scv_close(void);
void scv_vblank(sc_machine *m);                    /* makes and sends the picture of the machine as it is now */
extern bool scv_skip;
extern int scv_show_tex;                           /* (test) a texture instead of the picture */                              /* do not draw the next picture */
extern float scv_slider, scv_strength;             /* 3D: 0-1 from the slider; how deep, 1 = 7 pixels an eye */
