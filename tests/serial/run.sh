#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
mkdir -p "$tmp/pico" "$tmp/version"
for header in pico/stdlib.h gc_cardman.h sd.h version/version.h; do
    : > "$tmp/$header"
done
${CC:-cc} -std=gnu11 -O1 -g -fsanitize=address,undefined \
    -I"$tmp" -I"$root/src/gc" "$root/tests/serial/test_serial.c" -o "$tmp/test_serial"
"$tmp/test_serial"
