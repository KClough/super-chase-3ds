#!/usr/bin/env bash
# n3ds/build.sh [main|bench]   builds n3ds/out/superchase.3dsx (main) or n3ds/out/sc-bench.3dsx
# Needs the recompiled code in build/gen/ (see README: SC_DUMP, coverage run, tools/recomp68k.py).
# devkitARM (GCC 13+), libctru, citro3d, picasso: $DEVKITPRO, else /opt/devkitpro (devkitARM-r16-backup is used
# when present). Never share the outputs: they hold the game's code.
#
# src/cpu.c + Musashi + softfloat are built twice, every global name renamed: _a runs the main CPU (core 0),
# _b the sub and sound CPUs (core 2), so the two cores never share an emulator core. n3ds/cpu_split.c dispatches.
set -euo pipefail
T="${1:-main}"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
ARM="$DEVKITPRO/devkitARM"; [ -d "$DEVKITPRO/devkitARM-r16-backup" ] && ARM="$DEVKITPRO/devkitARM-r16-backup"
export PATH="$ARM/bin:$DEVKITPRO/tools/bin:$PATH"
B="$(cd "$(dirname "$0")" && pwd -P)"; S="$(dirname "$B")"; O="$B/out/obj-$T"; mkdir -p "$O"; cd "$S"
[ -f build/gen/rc_main.c ] || { echo "first: build/gen/rc_*.c (see README)"; exit 1; }
A="-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft -mword-relocations -ffunction-sections -fdata-sections -D__3DS__ -DSC_RECOMP -I$DEVKITPRO/libctru/include"
INC="-Isrc -In3ds -I$O -Ithird_party/musashi -Ithird_party/miniz"
CC="arm-none-eabi-gcc -std=gnu11 $A -O2 -w -Werror=implicit-function-declaration $INC"
M=third_party/musashi
CORE="$M/m68kcpu.c $M/m68kops.c $M/softfloat/softfloat.c src/cpu.c"

# the names to rename: every global the CPU files define, from a plain build of them
if [ ! -f "$O/rename_a.h" ] || [ -n "$(find $CORE src/sc.h -newer "$O/rename_a.h" 2>/dev/null)" ]; then
    mkdir -p "$O/plain"; for f in $CORE; do $CC -c $f -o "$O/plain/$(basename $f).o"; done
    { arm-none-eabi-nm -g --defined-only "$O"/plain/*.o | awk '{print $3}'; echo sc_rc_main_chunks; echo sc_rc_main_size; echo sc_rc_sub_chunks; echo sc_rc_sub_size; echo sc_rc_snd_chunks; echo sc_rc_snd_size; } | sort -u > "$O/names.txt"
    awk '{print "#define " $1 " " $1 "_a"}' "$O/names.txt" > "$O/rename_a.h"
    awk '{print "#define " $1 " " $1 "_b"}' "$O/names.txt" > "$O/rename_b.h"
    echo "$(wc -l < "$O/names.txt") names renamed"
fi

picasso -o "$O/sc.shbin" n3ds/sc.v.pica
(cd "$O" && cp sc.shbin sc_shbin && bin2s -H sc_shbin.h sc_shbin > sc_shbin.s)
HDR=$(ls -t src/*.h n3ds/*.h | head -1)
cat > "$O/cc.sh" <<X
# cc.sh <source> [a|b]
o="$O/\$(echo \$1 | tr / _)\${2:+.\$2}.o"; [ "\$o" -nt "\$1" ] && [ "\$o" -nt "$HDR" ] && exit 0
x=""; [ "\$2" = a ] && x="-include $O/rename_a.h -DSC_CPU_MINE=1"; [ "\$2" = b ] && x="-include $O/rename_b.h -DSC_CPU_MINE=6"
$CC \$x -c \$1 -o \$o || { rm -f \$o; echo FAILED \$1 \$2; exit 1; }
X
{
    for f in $CORE build/gen/rc_main.c; do echo "$f a"; done
    for f in $CORE build/gen/rc_sub.c build/gen/rc_snd.c; do echo "$f b"; done
    for f in "$O/sc_shbin.s" n3ds/cpu_split.c src/machine.c src/roms.c src/video.c src/es5505.c third_party/miniz/miniz.c third_party/miniz/miniz_tdef.c third_party/miniz/miniz_tinfl.c third_party/miniz/miniz_zip.c; do echo "$f"; done
    if [ "$T" = main ]; then echo n3ds/main.c; echo n3ds/video_3ds.c; else echo n3ds/bench.c; fi
} | xargs -P"${JOBS:-8}" -L1 sh "$O/cc.sh"
OUT=$([ "$T" = main ] && echo superchase || echo sc-$T)
LIBS="-lctru -lm"; [ "$T" = main ] && LIBS="-lcitro3d $LIBS"
arm-none-eabi-gcc -specs=3dsx.specs -march=armv6k -mfloat-abi=hard -mtp=soft -Wl,--gc-sections "$O"/*.o -L"$DEVKITPRO/libctru/lib" $LIBS -o "$B/out/$OUT.elf"
smdhtool --create "Super Chase" "Taito 1992, recompiled, stereo 3D" "Taito" "$DEVKITPRO/libctru/default_icon.png" "$B/out/$OUT.smdh" >/dev/null 2>&1 || true
3dsxtool "$B/out/$OUT.elf" "$B/out/$OUT.3dsx" $([ -f "$B/out/$OUT.smdh" ] && echo --smdh="$B/out/$OUT.smdh"); echo "built $B/out/$OUT.3dsx"
