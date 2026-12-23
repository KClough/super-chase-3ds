# Credits and licences

This project stands on other people's work. Please keep these notices with any copy.

| Part | From | Licence |
|---|---|---|
| Static 68000/68EC020 recompiler (`tools/recomp68k.py`), its runtime in `src/cpu.c`, the 3DS vertex shader (`n3ds/sc.v.pica`) and the citro3d quad/texture scheme | Adapted from the Taito Z port, which adapted them from the Lucky & Wild port by LUCKYnWILD | BSD-3-Clause: `third_party/LICENSE-LuckyWild.txt` |
| 68000 / 68EC020 CPU semantics (`third_party/musashi`): template for each recompiled instruction, and the fallback interpreter | Musashi by Karl Stenerud | MIT: `third_party/musashi/LICENSE.txt` (SoftFloat: `third_party/musashi/softfloat/`) |
| Zip reading and PNG writing (`third_party/miniz`) | miniz by Rich Geldreich and others | MIT: `third_party/miniz/LICENSE` |
| Super Chase hardware behaviour (TC0480SCP layers, sprite format and sprite map, Taito EN sound board, ES5505 registers and voice behaviour, memory maps, ROM file names and layouts) | MAME and FinalBurn Neo (`superchs.cpp`, `tc0480scp.cpp`, `taito_en.cpp`, `es5506.cpp`; David Graves, Bryan McPhail, Aaron Giles and others), used as the reference for the code in `src/` and for the comparison pictures and sound | Their licences (BSD-3-Clause / GPL-2.0+ / FinalBurn Neo licence). No MAME or FinalBurn Neo source is included here: the code was written for this project from the chips' behaviour |
| ES5505 sound chip, Super Chase machine, CPU renderer, citro3d renderer with stereo, two-core split, test tools | Written for this project | BSD-3-Clause: `LICENSE` |

devkitPro (devkitARM, libctru, citro3d, picasso), SDL2 and MAME (for the reference pictures and sound)
are tools used to build or check this project; they are not part of it.

`tools/superchs_coverage.bin` is included: one bit per program address the CPUs were seen to run (no
code or data of the game), so the recompiler covers the same code without a long profiling run, as the
Lucky & Wild port does.

## Not included, on purpose

This project holds **no game data**: no ROMs, no code or data made from them. Everything made
from the ROM set stays on the machine that made it and must never be shared:

- `build/` (the translated game code, program dumps, raw coverage counts),
- `n3ds/out/` and every `.3dsx`, `.elf` or Mac program built with that code,
- `ref*/`, `run/`, `bench/home-*` (pictures, sounds and logs of the game),
- `roms/` (the user's own set, and the blank EEPROM and PAL files made locally for MAME).

To use it you need your own legally obtained MAME set `superchs.zip` (or `superchsu.zip`).

Super Chase belongs to Taito (Square Enix). This project is unofficial and has no connection with
Taito, with LUCKYnWILD, with MAME or with FinalBurn Neo.
