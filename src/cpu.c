/* Three CPUs on one Musashi core (MIT, Karl Stenerud) by context switching: the main 68EC020, the sub 68000 and
 * the sound 68000. Musashi keeps one opcode table for every CPU type and the type in the context, so switching
 * contexts also switches the type. Pattern from the Taito Z port. BSD-3-Clause.
 * On the 3DS this file and Musashi are built twice with every global name renamed (n3ds/build.sh): one copy
 * runs the main CPU (SC_CPU_MINE 1) on core 0, the other the sub and the sound CPU (SC_CPU_MINE 6) on core 2. */
#include "sc.h"
#include "m68k.h"
#include "m68kcpu.h"
#include "m68kops.h"
#include <stdio.h>
extern int m68ki_initial_cycles;
#include <stdlib.h>

#ifndef SC_CPU_MINE
#define SC_CPU_MINE 7           /* the CPUs this copy runs, a bit each */
#endif
static int running = -1, loaded = -1;
#ifdef SC_PCPROF
u32 *sc_pc_count[3];
void sc_pc_hook(unsigned pc) { int c = running;
  if (c >= 0) { u32 i = c == SC_SND ? (pc - 0xc00000) >> 1 : pc >> 1; if (sc_pc_count[c] && i < 0x80000) sc_pc_count[c][i]++; } }
#endif
static void ctx_switch(int cpu)
{
    if (loaded == cpu) return;
    if (loaded >= 0) m68k_get_context(g_sc->m68k_ctx[loaded]);
    m68k_set_context(g_sc->m68k_ctx[cpu]);
    loaded = cpu;
}
#define CUR (running < 0 ? loaded : running)

unsigned int m68k_read_memory_8(unsigned int a)  { return sc_read8(CUR, a); }
unsigned int m68k_read_memory_16(unsigned int a) { return sc_read16(CUR, a); }
unsigned int m68k_read_memory_32(unsigned int a) { int c = CUR; return ((u32)sc_read16(c, a) << 16) | sc_read16(c, a + 2); }
void m68k_write_memory_8(unsigned int a, unsigned int d)  { sc_write8(CUR, a, (u8)d); }
void m68k_write_memory_16(unsigned int a, unsigned int d) { sc_write16(CUR, a, (u16)d); }
void m68k_write_memory_32(unsigned int a, unsigned int d) { int c = CUR; sc_write16(c, a, (u16)(d >> 16)); sc_write16(c, a + 2, (u16)d); }
unsigned int m68k_read_disassembler_8(unsigned int a)  { return m68k_read_memory_8(a); }
unsigned int m68k_read_disassembler_16(unsigned int a) { return m68k_read_memory_16(a); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return m68k_read_memory_32(a); }

static int irq_level(int cpu) { u8 p = g_sc->irq[cpu]; int l = 0; while (p >> (l + 1)) l++; return p ? l : 0; }

/* interrupt acknowledge: main and sub use autovectors and the line drops when taken (HOLD_LINE);
   the sound CPU's level 6 comes from the DUART with its vector register, and stays until the program clears it */
int tz_m68k_int_ack(int level)
{
    int c = CUR;
    if (c == SC_SND) { CPU_INT_LEVEL = (u32)irq_level(c) << 8; return g_sc->snd_vector; }
    g_sc->irq[c] &= (u8)~(1u << level);
    CPU_INT_LEVEL = (u32)irq_level(c) << 8;
    return M68K_INT_ACK_AUTOVECTOR;
}
void sc_cpu_irq_changed(int cpu) { if (cpu == running) m68k_set_irq((unsigned)irq_level(cpu)); }

void sc_cpu_init(void)
{
    static bool done;
    if (!done) { m68k_init(); done = true; }
    for (int i = 0; i < 3; i++) {
        if (!(SC_CPU_MINE >> i & 1)) continue;
        if (!g_sc->m68k_ctx[i]) g_sc->m68k_ctx[i] = calloc(1, m68k_context_size());
        m68k_set_cpu_type(i == SC_MAIN ? M68K_CPU_TYPE_68EC020 : M68K_CPU_TYPE_68000);
        m68k_get_context(g_sc->m68k_ctx[i]);
    }
    loaded = -1;
}

void sc_cpu_reset(int cpu)
{
    int pr = running;
    ctx_switch(cpu); running = cpu;
    m68k_pulse_reset();
    running = pr;
    if (pr >= 0 && pr != cpu) ctx_switch(pr);
}

/* Waiting loops that only count up a long word until an interrupt. Whole rounds are skipped: the counter goes
 * up by their number and their cycles are used. Interrupts only arrive between calls here, so the result is the
 * same as running them (checked: RAM hashes equal over 6000 frames with SC_NOSKIP).
 *   main: 0006f6 addq.l #1,(-$8000,A5) / 0006fa cmpi.l #$103920,(-$8000,A5) / 000702 bcs $6f6
 *   sub:  00044e addq.l #1,$80000a / 000454 bra $44e      (its vblank handler copies the count and clears it) */
typedef struct { u32 head, pc2, pc3; int a5_rel; u32 addr, limit; } idle_loop;
static const idle_loop loops[2] = {
    { 0x6f6, 0x6fa, 0x702, 1, (u32)-0x8000, 0x103920 },
    { 0x44e, 0x454, 0x454, 0, 0x80000a, 0 },
};
int sc_idle_skip = 1;
u64 sc_idle_skipped[2];
static int period[2];
static int idle(int cpu, int cycles)
{
    const idle_loop *L = &loops[cpu];
    int used = 0;
    u32 pc = m68k_get_reg(NULL, M68K_REG_PC);
    if (pc != L->head && pc != L->pc2 && pc != L->pc3) return 0;
    if (irq_level(cpu) > (int)((m68k_get_reg(NULL, M68K_REG_SR) >> 8) & 7)) return 0;
    while (m68k_get_reg(NULL, M68K_REG_PC) != L->head && used < cycles) used += m68k_execute(1);     /* to the loop's head */
    if (m68k_get_reg(NULL, M68K_REG_PC) != L->head) return used;
    if (!period[cpu]) {
        int p = 0; do p += m68k_execute(1); while (m68k_get_reg(NULL, M68K_REG_PC) != L->head && p < 1000);
        period[cpu] = p; used += p; return used;
    }
    u32 at = (L->a5_rel ? m68k_get_reg(NULL, M68K_REG_A5) : 0) + L->addr;
    u32 cnt = (u32)sc_read16(cpu, at) << 16 | sc_read16(cpu, at + 2);
    u32 k = (u32)((cycles - used) / period[cpu]);
    if (L->limit) { if (cnt + 2 >= L->limit) return used; if (k > L->limit - cnt - 2) k = L->limit - cnt - 2; }
    if (!k) return used;
    cnt += k; sc_write16(cpu, at, (u16)(cnt >> 16)); sc_write16(cpu, at + 2, (u16)cnt);
    sc_idle_skipped[cpu] += (u64)k * period[cpu];
    return used + (int)k * period[cpu];
}

/* ---------------- recompiled code (build/gen/rc_*.c from tools/recomp68k.py) ---------------- */
int sc_recomp_enabled = 1;
u64 sc_recomp_interp_count[3];
#ifdef SC_RECOMP
#if SC_CPU_MINE & 1
extern int (*const sc_rc_main_chunks[])(void); extern const u32 sc_rc_main_size;
#define RC_MAIN sc_rc_main_chunks
#define RC_MAIN_SIZE sc_rc_main_size
#else
#define RC_MAIN NULL
#define RC_MAIN_SIZE 0
#endif
#if SC_CPU_MINE & 6
extern int (*const sc_rc_sub_chunks[])(void), (*const sc_rc_snd_chunks[])(void); extern const u32 sc_rc_sub_size, sc_rc_snd_size;
#define RC_SUB sc_rc_sub_chunks
#define RC_SND sc_rc_snd_chunks
#define RC_SUB_SIZE sc_rc_sub_size
#define RC_SND_SIZE sc_rc_snd_size
#else
#define RC_SUB NULL
#define RC_SND NULL
#define RC_SUB_SIZE 0
#define RC_SND_SIZE 0
#endif
static int (*const *const rc_tab[3])(void) = { RC_MAIN, RC_SUB, RC_SND };
static const u32 rc_base[3] = { 0, 0, 0xc00000 };
static u32 rc_size(int cpu) { return cpu == SC_MAIN ? RC_MAIN_SIZE : cpu == SC_SUB ? RC_SUB_SIZE : RC_SND_SIZE; }

static int execute(int cpu, int num_cycles)
{
    if (!sc_recomp_enabled) return m68k_execute(num_cycles);
    int (*const *tab)(void) = rc_tab[cpu];
    u32 base = rc_base[cpu], size = rc_size(cpu);
    if (RESET_CYCLES) {
        int rc = RESET_CYCLES; RESET_CYCLES = 0;
        num_cycles -= rc;
        if (num_cycles <= 0) return rc;
    }
    SET_CYCLES(num_cycles);
    m68ki_initial_cycles = num_cycles;
    m68ki_check_interrupts();
    if (!CPU_STOPPED) {
        do {
            uint pc = REG_PC, o = pc - base;
            int (*fn)(void) = o < size ? tab[o >> 12] : NULL;
            int before = GET_CYCLES();
            if (fn) fn();
            if (!fn || (REG_PC == pc && GET_CYCLES() == before)) {
                sc_recomp_interp_count[cpu]++;
                REG_PPC = REG_PC;
                REG_IR = m68ki_read_imm_16();
                m68ki_instruction_jump_table[REG_IR]();
                USE_CYCLES(CYC_INSTRUCTION[REG_IR]);
            }
        } while (GET_CYCLES() > 0);
        REG_PPC = REG_PC;
    } else
        SET_CYCLES(0);
    return m68ki_initial_cycles - GET_CYCLES();
}
#else
static int execute(int cpu, int num_cycles) { (void)cpu; return m68k_execute(num_cycles); }
#endif

int sc_cpu_run(int cpu, int cycles)
{
    ctx_switch(cpu);
    running = cpu; g_sc->cur_cpu = cpu;
    m68k_set_irq((unsigned)irq_level(cpu));
    int done = 0;
    if (cpu != SC_SND && sc_idle_skip) done = idle(cpu, cycles);
    if (done < cycles) done += execute(cpu, cycles - done);
    running = -1;
    return done;
}

u32 sc_cpu_pc(int cpu) { ctx_switch(cpu); return m68k_get_reg(NULL, M68K_REG_PC); }

void sc_cpu_dump(int cpu)
{
    ctx_switch(cpu);
    printf("cpu%d PC=%06x SR=%04x D:", cpu, m68k_get_reg(NULL, M68K_REG_PC), m68k_get_reg(NULL, M68K_REG_SR));
    for (int i = 0; i < 8; i++) printf(" %08x", m68k_get_reg(NULL, M68K_REG_D0 + i));
    printf("\n     A:");
    for (int i = 0; i < 8; i++) printf(" %08x", m68k_get_reg(NULL, M68K_REG_A0 + i));
    printf("\n");
}
