/* Super Chase memory maps, I/O, EEPROM, ADC, interrupts and the frame loop. BSD-3-Clause.
 * Main 68EC020:
 *   000000-0fffff ROM          100000-11ffff RAM        140000-141fff sprite RAM
 *   180000-18ffff TC0480SCP    1b0000-1b002f its registers
 *   200000-20ffff shared RAM (sub 800000)   240002 bit 9: sub CPU runs (0 = held in reset)
 *   280000-287fff palette (xRGB 8:8:8 longs)   2c0000-2c07ff dual-port RAM to the sound board
 *   300000-300007 inputs, EEPROM, coins       340000-340003 ADC (wheel, pedal); a write starts a conversion,
 *                                             which ends with interrupt 3 about 128 us later
 *   interrupt 2 at vblank.
 * Sub 68000: 000000-03ffff ROM, 200000-20ffff RAM, 800000-80ffff shared, a00000-a001ff RAM, interrupt 4 at vblank.
 * Sound 68000 (Taito EN): 000000-03ffff RAM 64 KB mirrored (also ff0000), c00000-c3ffff program ROM,
 *   140000-140fff dual-port RAM (one byte per word), 200000-20001f ES5505, 260000-2601ff ES5510 (reverb, not
 *   emulated: reads give what the program expects), 280000-28001f MC68681 DUART (its timer = interrupt 6),
 *   300000-30003f ES5505 voice banks, 340000-340003 MB87078 volume. */
#include "sc.h"
#include "es5505.h"
#include <string.h>
#include <stdio.h>

sc_machine *g_sc;
u64 (*sc_ticks)(void);
#define T0(c) u64 _t = sc_ticks ? sc_ticks() : 0
#define T1(c) if (sc_ticks) m->prof[c] += sc_ticks() - _t

static inline u16 rd16(const u8 *p, u32 a) { return (u16)(p[a] << 8 | p[a + 1]); }
static inline void wr16(u8 *p, u32 a, u16 d) { p[a] = (u8)(d >> 8); p[a + 1] = (u8)d; }

/* ---------------- 93C46 EEPROM, 64 x 16 bits ---------------- */
static void eeprom_write(sc_eeprom *e, bool cs, bool clk, bool di)
{
    if (!cs) { e->state = 0; e->nbits = 0; e->dout = true; e->cs = false; e->clk = clk; return; }
    if (!e->cs) { e->state = 0; e->nbits = 0; e->shift = 0; }
    e->cs = true;
    bool rise = clk && !e->clk; e->clk = clk;
    if (!rise) return;
    switch (e->state) {
    case 0: if (di) { e->state = 1; e->nbits = 0; e->shift = 0; } break;          /* the start bit */
    case 1:
        e->shift = e->shift << 1 | di; e->nbits++;
        if (e->nbits == 8) {
            e->op = (int)(e->shift >> 6) & 3; e->addr = (int)e->shift & 63; e->nbits = 0; e->shift = 0;
            switch (e->op) {
            case 2: e->state = 3; e->shift = e->data[e->addr]; e->dout = false; break;          /* READ: dummy 0, then 16 bits */
            case 1: e->state = 2; break;                                                        /* WRITE */
            case 3: if (e->ewen) { e->data[e->addr] = 0xffff; e->dirty = true; } e->state = 4; break;   /* ERASE */
            case 0:
                switch (e->addr >> 4) {
                case 3: e->ewen = true; e->state = 4; break;
                case 0: e->ewen = false; e->state = 4; break;
                case 2: if (e->ewen) { memset(e->data, 0xff, sizeof e->data); e->dirty = true; } e->state = 4; break;
                case 1: e->state = 5; break;                                                    /* WRITE ALL */
                }
                break;
            }
        }
        break;
    case 2: case 5:
        e->shift = e->shift << 1 | di;
        if (++e->nbits == 16) {
            if (e->ewen) {
                if (e->state == 2) e->data[e->addr] = (u16)e->shift; else for (int i = 0; i < 64; i++) e->data[i] = (u16)e->shift;
                e->dirty = true;
            }
            e->state = 4;
        }
        break;
    case 3:
        e->dout = (e->shift >> 15) & 1; e->shift = (e->shift << 1) & 0xffff;
        if (++e->nbits == 17) { e->state = 4; e->dout = true; }
        break;
    case 4: e->dout = true; break;                    /* done: ready */
    }
}

/* ---------------- interrupts ---------------- */
static void irq_set(sc_machine *m, int cpu, int level) { m->irq[cpu] |= (u8)(1u << level); sc_cpu_irq_changed(cpu); }
static void irq_clear(sc_machine *m, int cpu, int level) { m->irq[cpu] &= (u8)~(1u << level); sc_cpu_irq_changed(cpu); }

/* ---------------- main CPU ---------------- */
static u8 main_io_r8(sc_machine *m, u32 a)
{
    switch (a) {
    case 0x300000: return 0xff;
    case 0x300001: return m->in2;
    case 0x300002: return m->in1;
    case 0x300003: return (u8)(0x7f | (m->eeprom.dout ? 0x80 : 0));
    case 0x300004: return m->coin_word;
    case 0x340000: return m->adc_steer;
    case 0x340001: return m->adc_gas;
    case 0x340002: case 0x340003: return 0x7f;
    }
    return 0xff;
}
static void main_io_w8(sc_machine *m, u32 a, u8 d)
{
    switch (a) {
    case 0x300003: eeprom_write(&m->eeprom, d & 0x10, d & 0x20, d & 0x40); break;
    case 0x300004: m->coin_word = d; break;
    case 0x340000: case 0x340001: case 0x340002: case 0x340003: m->adc_irq_in = 2560; break;
    }
}
static void scp_ctrl_w(sc_machine *m, u32 a, u16 d) { int r = (int)(a - 0x1b0000) >> 1; if (r < 0x18) m->scp_ctrl[r] = d; }
static void sub_control_w(sc_machine *m, u16 d)
{
    /* the sub side acts on it at its next slice (it may be running on the other core) */
    bool halt = !(d & 0x200);
    if (halt && !m->sub_hold) m->sub_reset_req = true;
    m->sub_hold = halt;
}

static u8 *main_mem(sc_machine *m, u32 a, u32 *off)
{
    if (a < 0x100000) { *off = a; return m->rom_main; }
    if (a >= 0x100000 && a < 0x120000) { *off = a - 0x100000; return m->ram_main; }
    if (a >= 0x140000 && a < 0x142000) { *off = a - 0x140000; return m->spriteram; }
    if (a >= 0x180000 && a < 0x190000) { *off = a - 0x180000; return m->scp_ram; }
    if (a >= 0x200000 && a < 0x210000) { *off = a - 0x200000; return m->shared; }
    if (a >= 0x280000 && a < 0x288000) { *off = a - 0x280000; return m->palette; }
    if (a >= 0x2c0000 && a < 0x2c0800) { *off = a - 0x2c0000; return m->dpram; }
    return NULL;
}

/* ---------------- sub CPU ---------------- */
static u8 *sub_mem(sc_machine *m, u32 a, u32 *off)
{
    if (a < 0x40000) { *off = a; return m->rom_sub; }
    if (a >= 0x200000 && a < 0x210000) { *off = a - 0x200000; return m->ram_sub; }
    if (a >= 0x800000 && a < 0x810000) { *off = a - 0x800000; return m->dual ? m->shared_sub : m->shared; }
    if (a >= 0xa00000 && a < 0xa00200) { *off = a - 0xa00000; return m->ram_sub_a00; }
    return NULL;
}

/* ---------------- sound CPU ---------------- */
static u8 *snd_mem(sc_machine *m, u32 a, u32 *off)
{
    if (a < 0x40000) { *off = a & 0xffff; return m->ram_snd; }
    if (a >= 0xff0000) { *off = a & 0xffff; return m->ram_snd; }
    if (a >= 0xc00000 && a < 0xc40000) { *off = a - 0xc00000; return m->rom_snd; }
    return NULL;
}
static u8 duart_r(sc_machine *m, int r)
{
    switch (r) {
    case 0x05: { u8 v = m->duart_isr; m->duart_isr = 0; return v; }
    case 0x0e: return 0x01;
    case 0x0f: irq_clear(m, SC_SND, 6); return 0;
    }
    return 0xff;
}
static void duart_w(sc_machine *m, int r, u8 d)
{
    switch (r) {
    case 0x04:
        m->duart_acr = d;
        switch ((d >> 4) & 7) {
        case 3: m->duart_mode = 1; m->duart_period = m->duart_left = m->duart_ctr * 16.0 / 2000000.0; break;
        case 6: m->duart_mode = 2; m->duart_period = m->duart_left = m->duart_ctr / 2000000.0; break;
        default: m->duart_mode = 0; break;
        }
        break;
    case 0x05: m->duart_imr = d; break;
    case 0x06: m->duart_ctr = (u16)(d << 8 | (m->duart_ctr & 0xff)); break;
    case 0x07: m->duart_ctr = (u16)((m->duart_ctr & 0xff00) | d); break;
    case 0x0c: m->duart_ivr = d; m->snd_vector = d; break;
    }
}
static void duart_advance(sc_machine *m, double seconds)
{
    if (!m->duart_mode || m->duart_period <= 0) return;
    m->duart_left -= seconds;
    while (m->duart_left <= 0) {
        if (m->duart_imr & 0x08) { m->duart_isr |= 0x08; irq_set(m, SC_SND, 6); }
        if (m->duart_mode == 1) { m->duart_mode = 0; break; }
        m->duart_left += m->duart_period;
    }
}
static u8 snd_io_r8(sc_machine *m, u32 a)
{
    if (a >= 0x140000 && a < 0x141000) return m->dpram[(a & 0xfff) >> 1];
    if (a >= 0x200000 && a < 0x200020) { u16 v = es5505_read(m->es, (int)(a & 0x1f) >> 1); return (a & 1) ? (u8)v : (u8)(v >> 8); }
    if (a >= 0x260000 && a < 0x260200) {           /* ES5510 host interface: the GPR latch and registers */
        int r = (int)(a & 0x1ff) >> 1;
        switch (r) {
        case 0x00: return (u8)(m->esp_latch >> 16); case 0x01: return (u8)(m->esp_latch >> 8); case 0x02: return (u8)m->esp_latch;
        case 0x09: case 0x0a: case 0x0b: return 0;   /* DRAM data in */
        case 0x12: return 0;                         /* host control: not busy */
        case 0x16: return 0x27;                      /* program counter, far from its end */
        }
        return m->esp_raw[r & 0xff];
    }
    if (a >= 0x280000 && a < 0x280020) return duart_r(m, (int)(a & 0x1f) >> 1);
    return 0xff;
}
static void snd_io_w8(sc_machine *m, u32 a, u8 d)
{
    if (a >= 0x140000 && a < 0x141000) { m->dpram[(a & 0xfff) >> 1] = d; return; }
    if (a >= 0x260000 && a < 0x260200) {
        int r = (int)(a & 0x1ff) >> 1; m->esp_raw[r & 0xff] = d;
        switch (r) {
        case 0x00: m->esp_latch = (m->esp_latch & 0x00ffff) | (u32)d << 16; break;
        case 0x01: m->esp_latch = (m->esp_latch & 0xff00ff) | (u32)d << 8; break;
        case 0x02: m->esp_latch = (m->esp_latch & 0xffff00) | d; break;
        case 0x80: if (d < 0xc0) m->esp_latch = m->esp_gpr[d]; break;
        case 0xa0: if (d < 0xc0) m->esp_gpr[d] = m->esp_latch; break;
        }
        return;
    }
    if (a >= 0x280000 && a < 0x280020) { duart_w(m, (int)(a & 0x1f) >> 1, d); return; }
    if (a >= 0x200000 && a < 0x200020) { if (a & 1) es5505_write(m->es, (int)(a & 0x1f) >> 1, d, 0x00ff); else es5505_write(m->es, (int)(a & 0x1f) >> 1, (u16)(d << 8), 0xff00); return; }
    if (a >= 0x300000 && a < 0x300040) { int v = (int)(a & 0x3f) >> 1; m->es_bank[v] = d; es5505_voice_bank(m->es, v, (u32)(d & 15) << 20); return; }
    if (a >= 0x340000 && a < 0x340004) { m->mb87078[(a & 3) >> 1] = d; return; }
}

/* ---------------- the bus ---------------- */
u8 sc_read8(int cpu, u32 a)
{
    sc_machine *m = g_sc; u32 o; u8 *p;
    if (cpu == SC_MAIN) { a &= 0xffffff; if ((p = main_mem(m, a, &o))) return p[o]; return main_io_r8(m, a); }
    if (cpu == SC_SUB) { a &= 0xffffff; if ((p = sub_mem(m, a, &o))) return p[o]; return 0xff; }
    a &= 0xffffff; if ((p = snd_mem(m, a, &o))) return p[o]; return snd_io_r8(m, a);
}
u16 sc_read16(int cpu, u32 a)
{
    sc_machine *m = g_sc; u32 o; u8 *p;
    a &= 0xffffff;
    if (cpu == SC_MAIN) { if ((p = main_mem(m, a, &o))) return rd16(p, o); return (u16)(main_io_r8(m, a) << 8 | main_io_r8(m, a + 1)); }
    if (cpu == SC_SUB) { if ((p = sub_mem(m, a, &o))) return rd16(p, o); return 0xffff; }
    if ((p = snd_mem(m, a, &o))) return rd16(p, o);
    if (a >= 0x200000 && a < 0x200020) return es5505_read(m->es, (int)(a & 0x1f) >> 1);
    return (u16)(snd_io_r8(m, a) << 8 | snd_io_r8(m, a + 1));
}
static inline void mark(sc_machine *m, const u8 *p, u32 o)
{
    if (p == m->shared) m->wr_main[o >> 6] |= 1u << (o >> 1 & 31);
    else if (p == m->scp_ram) m->scp_dirty[o >> 6] |= 1u << (o >> 1 & 31);
    else if (p == m->palette) m->pal_dirty[o >> 12] |= 1ull << (o >> 6 & 63);
}
void sc_write8(int cpu, u32 a, u8 d)
{
    sc_machine *m = g_sc; u32 o; u8 *p;
    a &= 0xffffff;
    if (cpu == SC_MAIN) {
        if (a < 0x100000) return;
        if ((p = main_mem(m, a, &o))) { p[o] = d; mark(m, p, o); return; }
        if (a >= 0x1b0000 && a < 0x1b0030) { u16 w = m->scp_ctrl[(a - 0x1b0000) >> 1]; w = (a & 1) ? (u16)((w & 0xff00) | d) : (u16)((w & 0xff) | d << 8); scp_ctrl_w(m, a & ~1u, w); return; }
        main_io_w8(m, a, d); return;
    }
    if (cpu == SC_SUB) { if (a >= 0x40000 && (p = sub_mem(m, a, &o))) { p[o] = d; if (p == m->shared_sub) m->wr_sub[o >> 6] |= 1u << (o >> 1 & 31); } return; }
    if (a >= 0xc00000 && a < 0xc40000) return;
    if ((p = snd_mem(m, a, &o))) { p[o] = d; return; }
    snd_io_w8(m, a, d);
}
void sc_write16(int cpu, u32 a, u16 d)
{
    sc_machine *m = g_sc; u32 o; u8 *p;
    a &= 0xffffff;
    if (cpu == SC_MAIN) {
        if (a < 0x100000) return;
        if ((p = main_mem(m, a, &o))) { wr16(p, o, d); mark(m, p, o); return; }
        if (a >= 0x1b0000 && a < 0x1b0030) { scp_ctrl_w(m, a, d); return; }
        if (a == 0x240002) { sub_control_w(m, d); return; }
        if (a >= 0x240000 && a < 0x240004) return;
        main_io_w8(m, a, (u8)(d >> 8)); main_io_w8(m, a + 1, (u8)d); return;
    }
    if (cpu == SC_SUB) { if (a >= 0x40000 && (p = sub_mem(m, a, &o))) { wr16(p, o, d); if (p == m->shared_sub) m->wr_sub[o >> 6] |= 1u << (o >> 1 & 31); } return; }
    if (a >= 0xc00000 && a < 0xc40000) return;
    if ((p = snd_mem(m, a, &o))) { wr16(p, o, d); return; }
    if (a >= 0x200000 && a < 0x200020) { es5505_write(m->es, (int)(a & 0x1f) >> 1, d, 0xffff); return; }
    snd_io_w8(m, a, (u8)(d >> 8)); snd_io_w8(m, a + 1, (u8)d);
}

/* ---------------- controls ---------------- */
void sc_apply_controls(sc_machine *m, const sc_controls *c)
{
    m->ctl = *c;
    u8 in1 = 0xff, in2 = 0xf7;                        /* in2 bit 3: freeze, off */
    if (c->start) in1 &= ~0x80;
    if (c->brake) in1 &= ~0x40;
    if (c->nitro) in1 &= ~0x10;
    if (c->low_gear) in1 &= ~0x20;                    /* shifter: bit 5 clear = low gear (released = high, as in MAME) */
    if (c->coin) in2 &= ~0x80;
    if (c->service) in2 &= ~0x20;
    if (c->test) in2 &= ~0x10;
    m->in1 = in1; m->in2 = in2;
    int st = (int)(0x80 - c->steer * 0x60);          /* the wheel reads less to the right */ if (st < 0x20) st = 0x20; if (st > 0xe0) st = 0xe0;
    m->adc_steer = (u8)st;
    m->adc_gas = c->gas ? 0x00 : 0xff;
}

/* ---------------- frame ---------------- */
void sc_reset(sc_machine *m)
{
    memcpy(m->ram_snd, m->rom_snd, 8);                /* the sound board's reset vectors come from its ROM */
    memcpy(m->shared_sub, m->shared, sizeof m->shared); memset(m->wr_main, 0, sizeof m->wr_main); memset(m->wr_sub, 0, sizeof m->wr_sub);
    sc_cpu_init();
    sc_cpu_reset(SC_MAIN); sc_cpu_reset(SC_SUB); sc_cpu_reset(SC_SND);
    m->sub_halted = m->sub_hold = true; m->sub_reset_req = false;
    m->adc_irq_in = -1;
    m->eeprom.dout = true;
    sc_controls c = {0}; sc_apply_controls(m, &c);
    if (!m->es) m->es = es5505_new(m->samples, m->samples_words, SC_SND_HZ);
    es5505_reset(m->es);
}

/* One frame is SC_LINES slices; in each the main CPU runs, then the sub, then the sound board. The main CPU's
 * side and the sub + sound side only meet through RAM, so the 3DS runs them on two cores (sc_run_main_frame,
 * sc_run_subsnd_frame); sc_run_frame interleaves them slice by slice. */
static void main_slice(sc_machine *m, int i)
{
    const int cm = SC_MAIN_HZ / 60;
    int want = cm * (i + 1) / SC_LINES - cm * i / SC_LINES;
    if (i == 0) irq_set(m, SC_MAIN, 2);              /* vblank: after the picture of the frame before */
    T0(SC_MAIN);
    int left = want - m->debt[SC_MAIN];
    while (left > 0) {
        int step = left;
        if (m->adc_irq_in >= 0 && m->adc_irq_in < step) step = m->adc_irq_in > 0 ? m->adc_irq_in : 1;
        int done = sc_cpu_run(SC_MAIN, step);
        left -= done;
        if (m->adc_irq_in >= 0) { m->adc_irq_in -= done; if (m->adc_irq_in <= 0) { m->adc_irq_in = -1; irq_set(m, SC_MAIN, 3); } }
    }
    m->debt[SC_MAIN] = -left; T1(SC_MAIN);
}
static void sub_slice(sc_machine *m, int i)
{
    const int cs = SC_SUB_HZ / 60;
    if (m->sub_reset_req) { m->sub_reset_req = false; sc_cpu_reset(SC_SUB); }
    m->sub_halted = m->sub_hold;
    int want = cs * (i + 1) / SC_LINES - cs * i / SC_LINES;
    if (!m->sub_halted) {
        if (i == 0) irq_set(m, SC_SUB, 4);
        T0(SC_SUB); int got = sc_cpu_run(SC_SUB, want - m->debt[SC_SUB]); T1(SC_SUB);
        m->debt[SC_SUB] = got - (want - m->debt[SC_SUB]);
    }
}
void sc_snd_slice(sc_machine *m, int i)
{
    const int cd = SC_SND_HZ / 60;
    if (i == 0) m->audio_n = 0;
    int want = cd * (i + 1) / SC_LINES - cd * i / SC_LINES;
    int got; { T0(SC_SND); got = sc_cpu_run(SC_SND, want - m->debt[SC_SND]); T1(SC_SND); }
    m->debt[SC_SND] = got - (want - m->debt[SC_SND]);
    duart_advance(m, (double)want / SC_SND_HZ);
    /* the chip's output up to the end of this slice */
    m->audio_acc += (u32)es5505_rate(m->es);
    int n = (int)(m->audio_acc / (60 * SC_LINES)); m->audio_acc -= (u32)n * 60 * SC_LINES;
    if (n > 0 && m->audio_n + n <= 1024) { es5505_render(m->es, m->audio + 2 * m->audio_n, n); m->audio_n += n; }
}
static void subsnd_slice(sc_machine *m, int i) { sub_slice(m, i); sc_snd_slice(m, i); }
void sc_run_frame(sc_machine *m)
{
    for (int i = 0; i < SC_LINES; i++) { main_slice(m, i); subsnd_slice(m, i); }
    m->frame++;
}
void sc_run_main_frame(sc_machine *m) { for (int i = 0; i < SC_LINES; i++) main_slice(m, i); m->frame++; }
void sc_run_subsnd_frame(sc_machine *m) { for (int i = 0; i < SC_LINES; i++) subsnd_slice(m, i); }
/* part k of n of a frame (two cores: both halves run part k at once, then sc_sync_shared) */
void sc_run_main_part(sc_machine *m, int k, int n) { for (int i = SC_LINES * k / n; i < SC_LINES * (k + 1) / n; i++) main_slice(m, i); if (k == n - 1) m->frame++; }
void sc_run_sub_part(sc_machine *m, int k, int n) { for (int i = SC_LINES * k / n; i < SC_LINES * (k + 1) / n; i++) sub_slice(m, i); }
void sc_run_subsnd_part(sc_machine *m, int k, int n) { for (int i = SC_LINES * k / n; i < SC_LINES * (k + 1) / n; i++) subsnd_slice(m, i); }
/* Each side saw only its own writes during the frame; now each gets the other's (the main's win where both wrote). */
void sc_sync_shared(sc_machine *m)
{
    if (!m->dual) return;
    for (int i = 0; i < 0x10000 / 64; i++) {
        u32 s = m->wr_sub[i] & ~m->wr_main[i], w = m->wr_main[i];
        while (s) { int b = __builtin_ctz(s); s &= s - 1; u32 o = (u32)i * 64 + (u32)b * 2; m->shared[o] = m->shared_sub[o]; m->shared[o + 1] = m->shared_sub[o + 1]; }
        while (w) { int b = __builtin_ctz(w); w &= w - 1; u32 o = (u32)i * 64 + (u32)b * 2; m->shared_sub[o] = m->shared[o]; m->shared_sub[o + 1] = m->shared[o + 1]; }
        m->wr_main[i] = m->wr_sub[i] = 0;
    }
}
