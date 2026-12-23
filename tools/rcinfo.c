/* Shared library used by recomp68k.py: Musashi's disassembler. BSD-3-Clause. */
#include "m68k.h"
#include "m68kcpu.h"
#include "m68kops.h"
static const unsigned char *mem; static unsigned memsz, base; static int type = M68K_CPU_TYPE_68000;
static unsigned rd(unsigned a, int n) { unsigned v = 0; for (int i = 0; i < n; i++) { unsigned o = a + i - base; v = v << 8 | (o < memsz ? mem[o] : 0); } return v; }
unsigned int m68k_read_memory_8(unsigned int a) { return rd(a, 1); }
unsigned int m68k_read_memory_16(unsigned int a) { return rd(a, 2); }
unsigned int m68k_read_memory_32(unsigned int a) { return rd(a, 4); }
void m68k_write_memory_8(unsigned int a, unsigned int d) { (void)a; (void)d; }
void m68k_write_memory_16(unsigned int a, unsigned int d) { (void)a; (void)d; }
void m68k_write_memory_32(unsigned int a, unsigned int d) { (void)a; (void)d; }
unsigned int m68k_read_disassembler_8(unsigned int a) { return rd(a, 1); }
unsigned int m68k_read_disassembler_16(unsigned int a) { return rd(a, 2); }
unsigned int m68k_read_disassembler_32(unsigned int a) { return rd(a, 4); }
int tz_m68k_int_ack(int l) { (void)l; return 0; }
static int inited;
void rc_set_rom(const unsigned char *p, unsigned n, unsigned b, int t)
{
    mem = p; memsz = n; base = b; type = t;
    if (!inited) { m68k_init(); m68k_set_cpu_type(M68K_CPU_TYPE_68000); inited = 1; }
}
int rc_disasm(unsigned pc, char *out) { return (int)m68k_disassemble(out, pc, type); }
int rc_valid(unsigned opcode) { return m68ki_instruction_jump_table[opcode & 0xffff] != m68ki_instruction_jump_table[0x4afc]; }
