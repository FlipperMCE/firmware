#!/usr/bin/env bash
# Build the host-side GUI renderer. Usage: build.sh <harness.c> <stubs.c> <output binary> [extra cc flags]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
src="$here/../../src"
lv="$here/../../ext/mce_common/gui/lvgl"
harness="$1" stubs="$2" output="$3"
shift 3
cc -O1 -w -DLV_CONF_INCLUDE_SIMPLE -DWITH_GUI=1 "$@" \
   -I"$here" -I"$here/include" -I"$src/gui" -I"$src" -I"$src/gc" -I"$src/usb" -I"$src/gc/sdgecko" -I"$src/gc/usbgecko" -I"$src/game_db" -I"$src/version" -I"$here/../../ext/mce_common/psram" -I"$here/../../ext/mce_common/gui" -I"$lv" -I"$lv/src" -I"$here/../../ext/ESP8266SdFatWrapper/include" \
   "$harness" "$stubs" "$src/gui/gui_menu.c" "$src/gui/gui_assets.c" "$src/gui/gui_widgets.c" \
   "$src/gui/gui_counters.c" "$src/gui/gui_card_switch.c" "$src/gui/gui_main_screen.c" "$src/gui/gui_splash_screen.c" "$here/../../ext/mce_common/gui/ui_menu.c" "$here/../../ext/mce_common/gui/ui_theme_mono.c" \
   $(find "$lv/src" -name '*.c') -o "$output"
