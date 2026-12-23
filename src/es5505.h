/* Ensoniq ES5505 (OTIS) sample player: own implementation, written from the chip's documented behaviour.
 * BSD-3-Clause. The sample ROM is 8-bit: the high bytes of the chip's 16-bit sample words. */
#pragma once
#include <stdint.h>
typedef struct es5505 es5505;
es5505 *es5505_new(const uint8_t *rom, uint32_t words, int clock);
void es5505_reset(es5505 *e);
uint16_t es5505_read(es5505 *e, int reg);
void es5505_write(es5505 *e, int reg, uint16_t d, uint16_t mask);     /* mask: the byte lanes written */
void es5505_voice_bank(es5505 *e, int voice, uint32_t bank);         /* bank: a word offset */
int es5505_rate(const es5505 *e);                                    /* output samples per second, now */
/* renders n stereo frames at es5505_rate() (int16 L,R pairs) */
void es5505_render(es5505 *e, int16_t *out, int n);
