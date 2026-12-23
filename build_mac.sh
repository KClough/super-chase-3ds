#!/usr/bin/env bash
# build_mac.sh [rc]: builds build/sc (Mac host); "rc" builds build/sc-rc with the recompiled code from build/gen/
set -euo pipefail
cd "$(dirname "$0")"
RC=${1:-}; M=third_party/musashi; O=build/obj$RC; mkdir -p "$O"
CF="-O2 -g -w -Isrc -I$M -Ithird_party/miniz $(sdl2-config --cflags) -DSC_SDL"
[ "$RC" = rc ] && CF="$CF -DSC_RECOMP"
SRCS="src/machine.c src/cpu.c src/roms.c src/video.c src/es5505.c src/host.c $M/m68kcpu.c $M/m68kops.c $M/m68kdasm.c $M/softfloat/softfloat.c third_party/miniz/miniz.c third_party/miniz/miniz_tdef.c third_party/miniz/miniz_tinfl.c third_party/miniz/miniz_zip.c"
[ "$RC" = rc ] && SRCS="$SRCS build/gen/rc_main.c build/gen/rc_sub.c build/gen/rc_snd.c"
HDR=$(ls -t src/*.h | head -1)
for s in $SRCS; do
  o="$O/$(echo $s | tr / _).o"
  if [ ! "$o" -nt "$s" ] || [ "$HDR" -nt "$o" ]; then echo "cc $s"; cc $CF -c "$s" -o "$o" & fi
done
wait
cc $O/*.o $(sdl2-config --libs) -o build/sc$([ "$RC" = rc ] && echo -rc)
echo built build/sc$([ "$RC" = rc ] && echo -rc)
