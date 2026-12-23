# Super Chase: Criminal Termination for the New 3DS

Taito's 1992 arcade game, run from your own MAME set, with the 3D slider.
Own use only: see NOTICE.md (never share builds or anything under `build/`).

## How it runs

- Main CPU (68EC020, 20 MHz): statically recompiled to C (`tools/recomp68k.py`), core 0, with the picture.
- Sub CPU (68000, road geometry) and the sound board (68000 + ES5505): recompiled too, on core 2, a frame at a
  time. The two sides only meet through RAM. `src/cpu.c` + Musashi are built twice with every global renamed
  so the cores never share an emulator core (`n3ds/build.sh`, `n3ds/cpu_split.c`).
- Waiting loops of the main and sub CPUs are skipped whole (`src/cpu.c`, checked to give the same RAM).
- ES5505: own implementation (`src/es5505.c`); the ES5510 reverb is left out (its host side answers the
  program's checks).
- Picture: `n3ds/video_3ds.c` (citro3d); `src/video.c` is the software reference used on the Mac.
- Stereo: sky and mountains far, each road line by its zoom, sprites at the road line they stand on.

## Building

You need your own MAME set `superchs.zip` (or `superchsu.zip`) in `roms/`, SDL2 (Mac host), and devkitPro
(devkitARM, libctru, citro3d, picasso) for the 3DS.

```
./build_mac.sh                                     # build/sc: Mac host (SDL), interpreter
mkdir -p build/gen && cd build/gen && SC_DUMP=1 ../sc ../../roms/superchs.zip && cd ../..   # main.bin, sub.bin, snd.bin
M=third_party/musashi; cc -O1 -shared -fPIC -w -I$M tools/rcinfo.c $M/{m68kcpu,m68kops,m68kdasm}.c $M/softfloat/softfloat.c -o build/rcinfo.so
python3 tools/recomp68k.py build/gen               # rc_main.c, rc_sub.c, rc_snd.c (code found from tools/superchs_coverage.bin)
./build_mac.sh rc                                  # build/sc-rc: Mac host with the recompiled code
n3ds/build.sh                                      # n3ds/out/superchase.3dsx
```

Your own coverage instead: `./build_prof.sh`, then in `build/gen` run `SC_FUZZ=1 ../sc-prof ../../roms/superchs.zip
--headless --frames 30000 --play --prof` (writes `pcprof.bin`, which the recompiler then prefers).

Check: `build/sc-rc ... --headless --frames 6001 --play --hash` must print the same hashes as
`SC_NORC=1 SC_NOSKIP=1 build/sc ...`.

## How close it is

- On the Mac every attract and race picture to frame 6000 equals MAME's (`superchsu`, given the same EEPROM
  wheel centre; `tools/mame_shots.lua`, `tools/cmpref.py`), apart from MAME's own lamp marks. The cockpit's
  4-pixel shake is the arcade's own engine vibration (MAME's hood moves the same way).
- The 3DS picture follows the Mac's; inside zoomed sprites single pixels can differ by one texel (the GPU samples
  pixels differently from the chip, and the sampling is kept away from texel edges so the console shows no seams).
- Speed: about 100 % in Azahar at 160 % CPU clock with the 3D slider up; played on a New 3DS.
- Not done: the ES5510 reverb (its host side only answers the program's checks).

## On the 3DS

- `superchase.3dsx` in `/3ds/`, the MAME set as `/3ds/superchase/superchs.zip`.
- Circle Pad steer, A/ZR gas, B/ZL brake, L gear, R/X/Y nitro, START coin + start, SELECT coin,
  Up/Down 3D depth, START+SELECT quit.
- Test runs and timing: `/3ds/superchase/superchase-test.txt`, see `n3ds/main.c`; Azahar: `bench/run-azahar.sh`.
