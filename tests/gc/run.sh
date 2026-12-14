#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

# rp2040_mock.h supplies the SDK surface for the production sources included by the test.
mkdir -p "$tmp/hardware/structs" "$tmp/pico"
for header in hardware/dma.h hardware/pio.h hardware/sync.h hardware/gpio.h \
    hardware/timer.h hardware/clocks.h hardware/structs/iobank0.h pico/multicore.h pico/platform.h \
    pico/time.h pico/critical_section.h gc_mc_spi.pio.h qspi.pio.h pico.h \
    debug.h config.h settings.h bigmem.h sd.h gc_dirty.h gui.h input.h gc.h; do
    : > "$tmp/$header"
done

case "$(uname -s)" in
    Darwin) gc_sections=-Wl,-dead_strip ;;
    *) gc_sections=-Wl,--gc-sections ;;
esac
sanitize=${SANITIZE_FLAGS:--fsanitize=address,undefined}
${CC:-cc} -std=gnu11 -O1 -g $sanitize -ffunction-sections -fdata-sections \
    -I"$tmp" -I"$root/src/gc" -I"$root/src/psram" -I"$root/src" \
    "$root/tests/gc/test_card.c" "$gc_sections" -o "$tmp/test_card"
"$tmp/test_card"

${CC:-cc} -std=gnu11 -O1 -g $sanitize -ffunction-sections -fdata-sections \
    -I"$tmp" -I"$root/src/gc" -I"$root/src/game_db" -I"$root/src/psram" -I"$root/src" \
    "$root/tests/gc/test_persistence.c" "$gc_sections" -o "$tmp/test_persistence"
"$tmp/test_persistence"
