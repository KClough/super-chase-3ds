#!/usr/bin/env bash
# build_mac.sh: builds build/sc (Mac host)
set -euo pipefail
cd "$(dirname "$0")"
M=third_party/musashi; O=build/obj-prof; mkdir -p "$O"
CF="-O2 -g -w -Isrc -I$M -Ithird_party/miniz $(sdl2-config --cflags) -DSC_SDL -DSC_PCPROF -DM68K_INSTRUCTION_HOOK=2 -DM68K_INSTRUCTION_CALLBACK(pc)=sc_pc_hook(pc) -include src/pchook.h"
SRCS="src/machine.c src/cpu.c src/roms.c src/video.c src/es5505.c src/host.c $M/m68kcpu.c $M/m68kops.c $M/m68kdasm.c $M/softfloat/softfloat.c third_party/miniz/miniz.c third_party/miniz/miniz_tdef.c third_party/miniz/miniz_tinfl.c third_party/miniz/miniz_zip.c"
HDR=$(ls -t src/*.h | head -1)
for s in $SRCS; do
  o="$O/$(echo $s | tr / _).o"
  if [ ! "$o" -nt "$s" ] || [ "$HDR" -nt "$o" ]; then echo "cc $s"; cc $CF -c "$s" -o "$o" & fi
done
wait
cc $O/*.o $(sdl2-config --libs) -o build/sc-prof
echo built build/sc
