#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

# rp2040_mock.h supplies the SDK surface for the production sources included by the test.
mkdir -p "$tmp/hardware/structs" "$tmp/pico"
for header in hardware/dma.h hardware/pio.h hardware/sync.h hardware/gpio.h \
    hardware/timer.h hardware/clocks.h hardware/structs/iobank0.h hardware/watchdog.h pico/multicore.h pico/platform.h \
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
    -I"$tmp" -I"$root/src/gc" -I"$root/ext/mce_common/psram" -I"$root/src" \
    "$root/tests/gc/test_card.c" "$gc_sections" -o "$tmp/test_card"
"$tmp/test_card"

${CC:-cc} -std=gnu11 -O1 -g $sanitize -ffunction-sections -fdata-sections \
    -I"$tmp" -I"$root/src/gc" -I"$root/src/game_db" -I"$root/ext/mce_common/psram" -I"$root/src" \
    "$root/tests/gc/test_persistence.c" "$gc_sections" -o "$tmp/test_persistence"
"$tmp/test_persistence"

# gc.c with the card and Core 1 stubbed: empty stand-ins for their headers
mkdir -p "$tmp/stop/pico" "$tmp/stop/card_emu" "$tmp/stop/mmceman"
for header in pico/multicore.h pico/time.h gui.h sd.h gc_cardman.h gc_dirty.h \
    card_emu/gc_mc_data_interface.h card_emu/gc_memory_card.h \
    mmceman/gc_mmceman.h mmceman/gc_mmceman_block_commands.h; do
    : > "$tmp/stop/$header"
done
${CC:-cc} -std=gnu11 -O1 -g $sanitize -I"$tmp/stop" -I"$root/src" \
    "$root/tests/gc/test_mode_stop.c" -o "$tmp/test_mode_stop"
"$tmp/test_mode_stop" > /dev/null
echo "Memory card mode stop tests passed"
