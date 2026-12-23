/* The 3DS has two copies of src/cpu.c + Musashi (names ending _a: the main CPU, core 0; _b: the sub and sound
 * CPUs, core 2). These are the names the rest of the program calls. BSD-3-Clause. */
#include "sc.h"
void sc_cpu_init_a(void), sc_cpu_init_b(void);
void sc_cpu_reset_a(int), sc_cpu_reset_b(int);
int sc_cpu_run_a(int, int), sc_cpu_run_b(int, int);
void sc_cpu_irq_changed_a(int), sc_cpu_irq_changed_b(int);
u32 sc_cpu_pc_a(int), sc_cpu_pc_b(int);
void sc_cpu_dump_a(int), sc_cpu_dump_b(int);
extern u64 sc_recomp_interp_count_a[3], sc_recomp_interp_count_b[3];
void sc_cpu_init(void) { sc_cpu_init_a(); sc_cpu_init_b(); }
void sc_cpu_reset(int c) { if (c == SC_MAIN) sc_cpu_reset_a(c); else sc_cpu_reset_b(c); }
int sc_cpu_run(int c, int n) { return c == SC_MAIN ? sc_cpu_run_a(c, n) : sc_cpu_run_b(c, n); }
void sc_cpu_irq_changed(int c) { if (c == SC_MAIN) sc_cpu_irq_changed_a(c); else sc_cpu_irq_changed_b(c); }
u32 sc_cpu_pc(int c) { return c == SC_MAIN ? sc_cpu_pc_a(c) : sc_cpu_pc_b(c); }
void sc_cpu_dump(int c) { if (c == SC_MAIN) sc_cpu_dump_a(c); else sc_cpu_dump_b(c); }
u64 sc_cpu_interp_count(void) { return sc_recomp_interp_count_a[0] + sc_recomp_interp_count_b[1] + sc_recomp_interp_count_b[2]; }
