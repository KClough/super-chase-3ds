#!/usr/bin/env bash
# bench/run-azahar.sh <tag> <3dsx name in n3ds/out> ["<superchase-test.txt words>"]   own Azahar (separate HOME, frame limit off, CLOCK=% CPU clock)
# ROMs go to the HOME's sdmc/3ds/superchase/; logs there too. Stop it with: kill -9 $(cat bench/home-<tag>/pid)
set -euo pipefail
TAG=$1 X=$2 TW=${3:-}; B="$(cd "$(dirname "$0")" && pwd)"; R="$(dirname "$B")"; H="$B/home-$TAG"; A="$H/Library/Application Support/Azahar"; SD="$A/sdmc/3ds"
mkdir -p "$A/config" "$SD/superchase"
for p in $(pgrep -f "MacOS/azahar $SD/" || true); do kill -9 "$p"; done
L='s/^frame_limit=.*/frame_limit=0/;s/^frame_limit\\default=.*/frame_limit\\default=false/'
sed -e "$L" -e "s/^cpu_clock_percentage=.*/cpu_clock_percentage=${CLOCK:-100}/;s/^cpu_clock_percentage\\\\default=.*/cpu_clock_percentage\\\\default=false/" "$HOME/Library/Application Support/Azahar/config/qt-config.ini" > "$A/config/qt-config.ini"
cp "$R/n3ds/out/$X" "$SD/"; [ -f "$SD/superchase/superchs.zip" ] || cp "$R/roms/superchs.zip" "$SD/superchase/"
rm -f "$SD/superchase/"*-log.txt "$SD/superchase/"shot*.ppm; if [ -n "$TW" ]; then echo "$TW" > "$SD/superchase/superchase-test.txt"; else rm -f "$SD/superchase/superchase-test.txt"; fi
open -n -g -a /Applications/Azahar.app --env HOME="$H" --env CFFIXED_USER_HOME="$H" --args "$SD/$X"
for _ in $(seq 20); do p=$(pgrep -f "MacOS/azahar $SD/$X" || true); [ -n "$p" ] && { echo "$p" > "$H/pid"; echo "$TAG pid $p"; exit 0; }; sleep 0.5; done; echo "no pid"; exit 1
