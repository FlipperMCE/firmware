#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

mkdir -p "$tmp/pico" "$tmp/hardware" "$tmp/sd"
touch "$tmp/pico.h" "$tmp/pico/platform.h" "$tmp/hardware/flash.h" "$tmp/flashmap.h"
cat > "$tmp/pico/multicore.h" <<'HEADER'
#include <stdbool.h>
bool multicore_lockout_victim_is_initialized(unsigned core);
void multicore_lockout_start_blocking(void);
void multicore_lockout_end_blocking(void);
HEADER
cat > "$tmp/compat.h" <<'HEADER'
#include <stddef.h>
size_t strlcpy(char *dest, const char *src, size_t size);
HEADER
${CC:-cc} -std=gnu11 -O1 -g -fsanitize=address,undefined \
    -include "$tmp/compat.h" -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast \
    -I"$tmp" -I"$root/src" -I"$root/ext/mce_common/wear_leveling" -I"$root/src/gc" -I"$root/ext/inih" -I"$root/ext/ESP8266SdFatWrapper/include" \
    "$root/tests/settings/test_settings.c" "$root/src/settings.c" \
    "$root/src/card_config.c" "$root/ext/inih/ini.c" -o "$tmp/test_settings"
cd "$tmp/sd"
"$tmp/test_settings"
