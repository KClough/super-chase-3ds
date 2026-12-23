/* ROM loading for Super Chase (US set). Files are found by CRC, so MAME's and other sets' file names both work.
 * Layouts as in MAME's superchs.cpp ROM definitions. BSD-3-Clause. */
#include "sc.h"
#include "miniz.h"
#include "miniz_zip.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { u32 crc; u32 size; const char *what; } romdef;
enum { R35, R34, R33, R31, R24, R23, R37, R36, R05, R06, R04, R03, R02, R01, R07, R10, R12, R11, NROMS };
static const romdef roms[NROMS] = {
    { 0x1575c9a7, 0x40000, "main d46-35" }, { 0xc72a4d2b, 0x40000, "main d46-34" }, { 0x3094bcd0, 0x40000, "main d46-33" },
    { 0x38b983a3, 0x40000, "main d46-31 (US)" },
    { 0xa006baa1, 0x20000, "sub d46-24" }, { 0x9a69dbd0, 0x20000, "sub d46-23" },
    { 0x60b51b91, 0x20000, "sound d46-37" }, { 0x8f7aa276, 0x20000, "sound d46-36" },
    { 0x150d0e4c, 0x100000, "tiles d46-05" }, { 0x321308be, 0x100000, "tiles d46-06" },
    { 0x832769a9, 0x200000, "sprites d46-04" }, { 0xe0e9cbfd, 0x200000, "sprites d46-03" },
    { 0xa83ca82e, 0x200000, "sprites d46-02" }, { 0x5c2ae92d, 0x200000, "sprites d46-01" },
    { 0xc3b8b093, 0x80000, "sprite map d46-07" },
    { 0x306256be, 0x200000, "samples d46-10" }, { 0xa24a53a8, 0x200000, "samples d46-12" }, { 0xd4ea0f56, 0x200000, "samples d46-11" },
};

static u8 *find(mz_zip_archive *z, int nz, int r)
{
    for (int k = 0; k < nz; k++) {
        int n = (int)mz_zip_reader_get_num_files(&z[k]);
        for (int i = 0; i < n; i++) {
            mz_zip_archive_file_stat st;
            if (!mz_zip_reader_file_stat(&z[k], (mz_uint)i, &st)) continue;
            if (st.m_crc32 == roms[r].crc && st.m_uncomp_size == roms[r].size) {
                size_t sz; void *p = mz_zip_reader_extract_to_heap(&z[k], (mz_uint)i, &sz, 0);
                if (p && sz == roms[r].size) return p;
                free(p);
            }
        }
    }
    fprintf(stderr, "missing ROM: %s (crc %08x)\n", roms[r].what, (unsigned)roms[r].crc);
    return NULL;
}

/* paths: one or more zip files separated by ';' (e.g. superchs.zip) */
bool sc_load_roms(sc_machine *m, const char *paths)
{
    mz_zip_archive z[4]; int nz = 0;
    char buf[1024]; snprintf(buf, sizeof buf, "%s", paths);
    for (char *t = strtok(buf, ";"); t && nz < 4; t = strtok(NULL, ";")) {
        memset(&z[nz], 0, sizeof z[nz]);
        if (mz_zip_reader_init_file(&z[nz], t, 0)) nz++; else fprintf(stderr, "cannot open %s\n", t);
    }
    u8 *f[NROMS]; bool ok = true;
    for (int r = 0; r < NROMS; r++) { f[r] = find(z, nz, r); if (!f[r]) ok = false; }
    for (int k = 0; k < nz; k++) mz_zip_reader_end(&z[k]);
    if (!ok) { for (int r = 0; r < NROMS; r++) free(f[r]); return false; }

    m->rom_main = malloc(0x100000);
    for (u32 i = 0; i < 0x40000; i++) { m->rom_main[4 * i] = f[R35][i]; m->rom_main[4 * i + 1] = f[R34][i]; m->rom_main[4 * i + 2] = f[R33][i]; m->rom_main[4 * i + 3] = f[R31][i]; }
    m->rom_sub = malloc(0x40000);
    for (u32 i = 0; i < 0x20000; i++) { m->rom_sub[2 * i] = f[R24][i]; m->rom_sub[2 * i + 1] = f[R23][i]; }
    m->rom_snd = malloc(0x40000);
    for (u32 i = 0; i < 0x20000; i++) { m->rom_snd[2 * i] = f[R37][i]; m->rom_snd[2 * i + 1] = f[R36][i]; }
    m->tiles = malloc(0x200000);
    { const char *e = getenv("SC_TILEVAR"); int v = e ? atoi(e) : 0; int sw = v & 1; const u8 *A = (v & 2) ? f[R06] : f[R05], *B = (v & 2) ? f[R05] : f[R06];
    for (u32 i = 0; i < 0x80000; i++) { m->tiles[4 * i] = A[2 * i + sw]; m->tiles[4 * i + 1] = A[2 * i + 1 - sw]; m->tiles[4 * i + 2] = B[2 * i + sw]; m->tiles[4 * i + 3] = B[2 * i + 1 - sw]; } }
    m->sprites = malloc(0x800000);
    for (u32 i = 0; i < 0x200000; i++) {          /* one byte from each ROM in turn */
        u8 *o = m->sprites + 4 * i;
        o[0] = f[R04][i]; o[1] = f[R03][i]; o[2] = f[R02][i]; o[3] = f[R01][i];
    }
    m->spritemap = malloc(0x80000);
    for (u32 i = 0; i < 0x40000; i++) m->spritemap[i] = (u16)(f[R07][2 * i] | f[R07][2 * i + 1] << 8);
    /* samples: 8-bit ROMs (the high byte of the chip's 16-bit words), 0x800000 of them; d46-12 also at 0x200000 */
    m->samples_words = 0x800000;
    m->samples = malloc(m->samples_words);
    memcpy(m->samples, f[R12], 0x200000); memcpy(m->samples + 0x200000, f[R12], 0x200000);
    memcpy(m->samples + 0x400000, f[R11], 0x200000); memcpy(m->samples + 0x600000, f[R10], 0x200000);
    for (int r = 0; r < NROMS; r++) free(f[r]);
    for (int i = 0; i < 64; i++) m->eeprom.data[i] = 0xffff;
    /* The game writes its own defaults into a blank EEPROM, but not the wheel calibration that an operator
       sets in test mode: item 0x35 is the wheel's reading at rest (blank 0xff = hard lock one way). */
    m->eeprom.data[0x35] = 0x0080;
    return true;
}
