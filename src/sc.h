/* Super Chase (Taito, 1992) for the New 3DS: the machine. BSD-3-Clause, see LICENSE.
 * Main 68EC020 @ 20 MHz, sub 68000 @ 16 MHz (road geometry), sound: Taito EN board (68000 + ES5505).
 * Video: TC0480SCP (4 zooming tile layers + text layer), sprites built from a sprite-map ROM.
 * All memory is kept in 68k byte order (big endian), so a byte address indexes the array directly. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef uint64_t u64;

#define SC_MAIN 0
#define SC_SUB  1
#define SC_SND  2

#define SC_W 320
#define SC_H 240
#define SC_LINES 256            /* time slices per frame (scanline-ish) */
#define SC_MAIN_HZ 20000000
#define SC_SUB_HZ  16000000
#define SC_SND_HZ  15238090     /* 30.47618 MHz / 2 */

typedef struct {
    bool cs, clk, di, dout, ewen;
    int state;                  /* 0 wait start bit, 1 opcode+address, 2 shifting data in, 3 shifting data out */
    int nbits; u32 shift; int addr, op;
    u16 data[64];
    bool dirty;
} sc_eeprom;

typedef struct {
    float steer;                /* -1 .. 1 */
    bool gas, brake, nitro, low_gear, coin, start, service, test;
} sc_controls;

typedef struct es5505 es5505;

typedef struct sc_machine {
    /* ROMs */
    u8 *rom_main;               /* 1 MB */
    u8 *rom_sub;                /* 256 KB */
    u8 *rom_snd;                /* 256 KB, seen at 0xc00000 */
    u8 *tiles;                  /* TC0480SCP tiles: 16x16x4, 128 bytes each, 0x4000 tiles */
    u8 *sprites;                /* 16x16x4, 128 bytes each, 0x10000 tiles */
    u16 *spritemap;             /* 0x40000 entries */
    u8 *samples;                /* ES5505 sample ROM: the high bytes of its 16-bit words */
    u32 samples_words;

    /* RAM */
    u8 ram_main[0x20000];
    u8 spriteram[0x2000];
    u8 scp_ram[0x10000];
    u16 scp_ctrl[0x18];
    u8 shared[0x10000];         /* main 0x200000 == sub 0x800000, same byte addresses */
    /* two cores: the sub works on its own copy; each frame's writes cross over in sc_sync_shared */
    bool dual;
    u8 shared_sub[0x10000];
    u32 wr_main[0x10000 / 64], wr_sub[0x10000 / 64];      /* one bit per written word */
    /* for the 3DS renderer: words of the chip RAM and groups of 16 colours written since it last looked */
    u32 scp_dirty[0x10000 / 64]; u64 pal_dirty[8];
    u8 palette[0x8000];
    u8 dpram[0x800];            /* main 0x2c0000 (bytes) / sound 0x140000 (one byte per word) */
    u8 ram_sub[0x10000];
    u8 ram_sub_a00[0x200];
    u8 ram_snd[0x10000];

    /* I/O */
    u8 in1, in2, coin_word;     /* 0x300001 / 0x300002 / 0x300004 */
    u8 adc_steer, adc_gas;
    int adc_irq_in;             /* main cycles until the ADC interrupt, -1 = none */
    sc_eeprom eeprom;
    bool sub_halted;

    /* interrupts: bit n = level n pending */
    u8 irq[3];
    int snd_vector;

    /* sound board */
    u8 duart_acr, duart_imr, duart_isr, duart_ivr; u16 duart_ctr;
    int duart_mode; double duart_period, duart_left;
    u8 es_bank[32];
    u8 esp_raw[0x100]; u32 esp_latch; u32 esp_gpr[0xc0];      /* ES5510 host side only: its DSP is not run */
    u8 mb87078[2];
    es5505 *es;

    /* CPU bookkeeping */
    void *m68k_ctx[3];
    int cur_cpu;
    s32 debt[3];
    u64 prof[3];                /* time per CPU, in sc_ticks() units (when sc_ticks is set) */
    volatile bool sub_hold, sub_reset_req;   /* written by the main side, acted on by the sub side */
    s16 audio[2 * 1024]; int audio_n;  /* this frame's sound: stereo at es5505_rate() */
    u32 audio_acc;                     /* sample clock, in 1/(60*SC_LINES) of a sample */
    u64 frame;
    sc_controls ctl;
} sc_machine;

extern sc_machine *g_sc;
extern u64 (*sc_ticks)(void);

/* roms.c */
bool sc_load_roms(sc_machine *m, const char *zip_dir);

/* machine.c */
void sc_reset(sc_machine *m);
void sc_run_frame(sc_machine *m);
void sc_run_main_frame(sc_machine *m);      /* the two halves, for two cores */
void sc_run_subsnd_frame(sc_machine *m);
void sc_run_main_part(sc_machine *m, int k, int n);
void sc_run_subsnd_part(sc_machine *m, int k, int n);
void sc_run_sub_part(sc_machine *m, int k, int n);   /* the sub alone; the sound board then by sc_snd_slice, 0..SC_LINES-1 */
void sc_snd_slice(sc_machine *m, int i);
void sc_sync_shared(sc_machine *m);         /* between frames with both halves stopped (dual only) */
void sc_apply_controls(sc_machine *m, const sc_controls *c);
u16 sc_read16(int cpu, u32 a);
u8 sc_read8(int cpu, u32 a);
void sc_write16(int cpu, u32 a, u16 d);
void sc_write8(int cpu, u32 a, u8 d);

/* cpu.c */
void sc_cpu_init(void);
void sc_cpu_reset(int cpu);
int sc_cpu_run(int cpu, int cycles);
void sc_cpu_irq_changed(int cpu);
u32 sc_cpu_pc(int cpu);
void sc_cpu_dump(int cpu);

/* video.c: the sprite list as 16x16 pieces, in the arcade's drawing order (the first piece wins) */
typedef struct { int code, colour, x, y, w, h, prio, level, bottom; float scale; bool fx, fy; } sc_piece;
#define SC_MAX_PIECES 0x4000
#define SC_SPR_XOFF 48
#define SC_SPR_YOFF (-132)
int sc_build_sprites(sc_machine *m, sc_piece *out, int xoff, int yoff);
/* video.c: software picture, 320x240 RGBA (0xAABBGGRR on little-endian hosts) */
void sc_render(sc_machine *m, u32 *out);

/* sound: each frame's output is in m->audio (m->audio_n stereo frames at es5505_rate()) */
