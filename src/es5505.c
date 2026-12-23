/* Ensoniq ES5505 (OTIS) sample player: own implementation. BSD-3-Clause.
 *
 * 32 voices, each reading 16-bit sample words from its bank of the sample ROM with an accumulator that has 11
 * fraction bits (linear interpolation between neighbouring words), looping forwards, backwards or both ways
 * between START and END, then through a 4-pole filter (two low-pass poles on K1, two more set by the LP bits)
 * and the left/right volumes (4-bit exponent, 8-bit mantissa). The host sees 16 registers in pages: page
 * 0x00-0x1f are a voice's main registers, 0x20-0x3f its filter state, 0x40+ the global ones.
 * The output rate is the clock / 16 / (active voices + 1). Voice interrupts are kept (IRQV) but not sent. */
#include "es5505.h"
#include <stdlib.h>
#include <string.h>

enum {                       /* control bits, as the chip keeps them */
    STOP0 = 0x0001, STOP1 = 0x0002, LEI = 0x0004, LPE = 0x0008, BLE = 0x0010, IRQE = 0x0020, DIR = 0x0040,
    IRQ = 0x0080, LP3 = 0x0100, LP4 = 0x0200, CA0 = 0x0400, CA1 = 0x0800, BS0 = 0x4000,
    STOPS = STOP0 | STOP1, LOOPS = LPE | BLE, LPS = LP3 | LP4
};
#define ACC_MASK 0x7fffffffu

typedef struct {
    uint32_t ctl, fc, start, end, acc, lvol, rvol, k1, k2, bank;
    int32_t o1n1, o2n1, o2n2, o3n1, o3n2, o4n1;
} voice;

struct es5505 {
    const uint8_t *rom; uint32_t words, wmask; int clock;
    voice v[32];
    int page, active, irqv, mode;
    uint16_t voltab[4096];
};

es5505 *es5505_new(const uint8_t *rom, uint32_t words, int clock)
{
    es5505 *e = calloc(1, sizeof *e);
    e->rom = rom; e->words = words; e->clock = clock;
    uint32_t m = 1; while (m < words) m <<= 1; e->wmask = m - 1;
    for (int i = 0; i < 4096; i++) e->voltab[i] = (uint16_t)((((uint32_t)(i & 0xff) | 0x100) << 11) >> (20 - (i >> 8)));
    es5505_reset(e);
    return e;
}

void es5505_reset(es5505 *e)
{
    memset(e->v, 0, sizeof e->v);
    for (int i = 0; i < 32; i++) e->v[i].ctl = STOPS;
    e->page = 0; e->active = 0x1f; e->irqv = 0x80; e->mode = 0;
}

int es5505_rate(const es5505 *e) { return e->clock / (16 * (e->active + 1)); }

void es5505_voice_bank(es5505 *e, int vn, uint32_t bank) { voice *v = &e->v[vn & 31]; v->ctl = STOPS; v->bank = bank; }

static uint16_t ctl_out(const voice *v)
{
    return (uint16_t)((v->ctl & (STOPS | LOOPS | IRQE | DIR | IRQ)) | ((v->ctl & BS0) >> 12) | ((v->ctl & LPS) << 2) |
                      ((v->ctl & (CA0 | CA1)) >> 2) | 0xf000);
}
static void ctl_in(voice *v, uint16_t d)
{
    v->ctl &= ~(uint32_t)(STOPS | BS0 | LOOPS | IRQE | DIR | IRQ | CA0 | CA1 | LPS);
    v->ctl |= (d & (STOPS | LOOPS | IRQE | DIR | IRQ)) | ((d << 12) & BS0) | ((d >> 2) & LPS) | ((d << 2) & (CA0 | CA1));
}

uint16_t es5505_read(es5505 *e, int r)
{
    voice *v = &e->v[e->page & 31];
    r &= 15;
    if (r == 13) return (uint16_t)e->active;
    if (r == 14) { int x = e->irqv; e->irqv = 0x80; return (uint16_t)x; }
    if (r == 15) return (uint16_t)e->page;
    if (e->page < 0x20) switch (r) {
        case 0: return ctl_out(v);
        case 1: return (uint16_t)(v->fc >> 1);
        case 2: return (uint16_t)(v->start >> 18);
        case 3: return (uint16_t)(v->start >> 2);
        case 4: return (uint16_t)(v->end >> 18);
        case 5: return (uint16_t)(v->end >> 2);
        case 6: return (uint16_t)v->k2;
        case 7: return (uint16_t)v->k1;
        case 8: return (uint16_t)v->lvol;
        case 9: return (uint16_t)v->rvol;
        case 10: return (uint16_t)(v->acc >> 18);
        case 11: return (uint16_t)(v->acc >> 2);
        default: return 0;
    }
    if (e->page < 0x40) switch (r) {
        case 0: return ctl_out(v);
        case 1: return (uint16_t)v->o4n1;
        case 2: return (uint16_t)v->o3n1;
        case 3: return (uint16_t)v->o3n2;
        case 4: return (uint16_t)v->o2n1;
        case 5: return (uint16_t)v->o2n2;
        case 6:
            if (v->ctl & STOPS) v->o1n1 = (int16_t)(e->rom[(v->bank + (v->acc >> 11)) & e->wmask] << 8);   /* raw sample of a stopped voice */
            return (uint16_t)v->o1n1;
        default: return 0;
    }
    return r == 8 ? (uint16_t)e->mode : 0;
}

void es5505_write(es5505 *e, int r, uint16_t d, uint16_t mask)
{
    r &= 15;
    if (r == 15) { if (mask & 0xff) e->page = d & 0x7f; return; }
    if (r == 13) { if (mask & 0xff) e->active = d & 0x1f; return; }
    if (r == 14) return;
    uint16_t old = es5505_read(e, r);
    if (r == 6 && e->page >= 0x20 && e->page < 0x40) old = (uint16_t)e->v[e->page & 31].o1n1;
    d = (uint16_t)((old & ~mask) | (d & mask));
    voice *v = &e->v[e->page & 31];
    if (e->page < 0x20) switch (r) {
        case 0: ctl_in(v, d); break;
        case 1: v->fc = (uint32_t)d << 1 & 0x1fffe; break;
        case 2: v->start = (v->start & 0x0003ffff) | (uint32_t)(d & 0x1fff) << 18; break;
        case 3: v->start = (v->start & 0x7ffc0000) | (uint32_t)(d & 0xffe0) << 2; break;
        case 4: v->end = (v->end & 0x0003ffff) | (uint32_t)(d & 0x1fff) << 18; v->ctl |= STOP0; break;
        case 5: v->end = (v->end & 0x7ffc0000) | (uint32_t)(d & 0xffe0) << 2; v->ctl |= STOP0; break;
        case 6: v->k2 = d & 0xfff0; break;
        case 7: v->k1 = d & 0xfff0; break;
        case 8: v->lvol = d & 0xff00; break;
        case 9: v->rvol = d & 0xff00; break;
        case 10: v->acc = (v->acc & 0x0003ffff) | (uint32_t)(d & 0x1fff) << 18; break;
        case 11: v->acc = (v->acc & 0x7ffc0000) | (uint32_t)d << 2; break;
    }
    else if (e->page < 0x40) switch (r) {
        case 0: ctl_in(v, d); break;
        case 1: v->o4n1 = (int16_t)d; break;
        case 2: v->o3n1 = (int16_t)d; break;
        case 3: v->o3n2 = (int16_t)d; break;
        case 4: v->o2n1 = (int16_t)d; break;
        case 5: v->o2n2 = (int16_t)d; break;
        case 6: v->o1n1 = (int16_t)d; break;
    }
    else if (r == 8) e->mode = d & 7;
}

static inline int32_t filter(voice *v, int32_t s)
{
    int32_t k1 = (int32_t)(v->k1 >> 2), k2 = (int32_t)(v->k2 >> 2);
    s = k1 * (s - v->o1n1) / 16384 + v->o1n1; v->o1n1 = s;                       /* pole 1: low-pass, K1 */
    s = k1 * (s - v->o2n1) / 16384 + v->o2n1; v->o2n2 = v->o2n1; v->o2n1 = s;     /* pole 2: low-pass, K1 */
    switch (v->ctl & LPS) {
    case 0:                                                                     /* poles 3 and 4: high-pass, K2 */
        s = s - v->o2n2 + k2 * v->o3n1 / 32768 + v->o3n1 / 2; v->o3n2 = v->o3n1; v->o3n1 = s;
        s = s - v->o3n2 + k2 * v->o4n1 / 32768 + v->o4n1 / 2; v->o4n1 = s;
        break;
    case LP3:                                                                   /* 3: low-pass K1, 4: high-pass K2 */
        s = k1 * (s - v->o3n1) / 16384 + v->o3n1; v->o3n2 = v->o3n1; v->o3n1 = s;
        s = s - v->o3n2 + k2 * v->o4n1 / 32768 + v->o4n1 / 2; v->o4n1 = s;
        break;
    case LP4:                                                                   /* 3 and 4: low-pass, K2 */
        s = k2 * (s - v->o3n1) / 16384 + v->o3n1; v->o3n2 = v->o3n1; v->o3n1 = s;
        s = k2 * (s - v->o4n1) / 16384 + v->o4n1; v->o4n1 = s;
        break;
    default:                                                                    /* 3: low-pass K1, 4: low-pass K2 */
        s = k1 * (s - v->o3n1) / 16384 + v->o3n1; v->o3n2 = v->o3n1; v->o3n1 = s;
        s = k2 * (s - v->o4n1) / 16384 + v->o4n1; v->o4n1 = s;
        break;
    }
    return s;
}

/* past an end: loop, turn round or stop. Returns 0 when the voice stopped. */
static int at_end(voice *v, uint32_t *acc, int fwd)
{
    if (v->ctl & IRQE) v->ctl |= IRQ;
    uint32_t a = *acc;
    switch (v->ctl & LOOPS) {
    case 0: v->ctl |= STOP0; return 0;
    case LPE: a = fwd ? v->start + (a - v->end) : v->end - (v->start - a); break;
    case BLE: a = fwd ? v->start + (a - v->end) : v->end - (v->start - a); v->ctl = (v->ctl & ~(uint32_t)LOOPS) | LEI; break;
    default: a = fwd ? v->end - (a - v->end) : v->start + (v->start - a); v->ctl ^= DIR; break;
    }
    *acc = a & ACC_MASK;
    return 1;
}

static void run_voice(es5505 *e, voice *v, int vn, int32_t *mix, int n)
{
    if (v->start == v->end) v->ctl |= STOP0;
    if (v->ctl & STOPS) return;
    const uint8_t *rom = e->rom; uint32_t wm = e->wmask, bank = v->bank;
    int32_t lv = e->voltab[v->lvol >> 4], rv = e->voltab[v->rvol >> 4];
    uint32_t acc = v->acc & ACC_MASK, fc = v->fc;
    for (int i = 0; i < n; i++) {
        int32_t s1 = (int8_t)rom[(bank + (acc >> 11)) & wm] << 8;
        int32_t s2 = (int8_t)rom[(bank + (((acc + 0x800) & ACC_MASK) >> 11)) & wm] << 8;
        int32_t f = (int32_t)(acc & 0x7ff);
        int32_t s = (s1 * (0x800 - f) + s2 * f) >> 11;
        s = filter(v, s);
        mix[2 * i] += (s * lv) >> 12; mix[2 * i + 1] += (s * rv) >> 12;
        if (!(v->ctl & DIR)) {
            acc = (acc + fc) & ACC_MASK;
            if (acc > v->end && !(v->ctl & LEI) && !at_end(v, &acc, 1)) break;
        } else {
            acc = (acc - fc) & ACC_MASK;
            if (acc < v->start && !(v->ctl & LEI) && !at_end(v, &acc, 0)) break;
        }
    }
    v->acc = acc;
    if ((v->ctl & IRQ) && (e->irqv & 0x80)) { e->irqv = vn & 0x7f; v->ctl &= ~(uint32_t)IRQ; }
}

void es5505_render(es5505 *e, int16_t *out, int n)
{
    static int32_t mix[2 * 4096];
    while (n > 0) {
        int k = n > 4096 ? 4096 : n;
        memset(mix, 0, (size_t)k * 2 * sizeof mix[0]);
        for (int vn = 0; vn <= e->active; vn++) run_voice(e, &e->v[vn], vn, mix, k);
        for (int i = 0; i < 2 * k; i++) { int32_t s = mix[i] >> 4; out[i] = (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : s); }
        out += 2 * k; n -= k;
    }
}
