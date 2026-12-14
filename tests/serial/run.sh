#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
mkdir -p "$tmp/pico" "$tmp/hardware"
for header in pico/stdlib.h pico/bootrom.h hardware/watchdog.h gc_cardman.h sd.h version.h usb_session.h; do
    : > "$tmp/$header"
done
${CC:-cc} -std=gnu11 -O1 -g -fsanitize=address,undefined \
    -I"$tmp" -I"$root/src/gc" -I"$root/src/gc/sdgecko" -I"$root/src/gc/usbgecko" -I"$root/src" "$root/tests/serial/test_serial.c" -o "$tmp/test_serial"
"$tmp/test_serial" > "$tmp/out.txt"
tail -n 1 "$tmp/out.txt"
if [ "${VERBOSE:-0}" = 1 ]; then cat "$tmp/out.txt"; fi
