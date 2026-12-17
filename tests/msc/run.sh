#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
bin=$(mktemp)
trap 'rm -f "$bin" "$bin.main.o"' EXIT HUP INT TERM
sanitize=${SANITIZE_FLAGS:--fsanitize=address,undefined}
${CC:-cc} -std=c11 -O1 -g $sanitize -Wall -Wextra -Werror \
  -I"$root/tests/msc/include" -I"$root/src/usb" \
  "$root/src/usb/usb_storage.c" "$root/tests/msc/test_usb_storage.c" -o "$bin"
"$bin"
# main.c's loop, with main() renamed: the test drives it
inc="-I$root/tests/msc/include -I$root/src/usb -I$root/src/gc -I$root/src -I$root/src/gui -I$root/ext/mce_common/gui -I$root/src/game_db -I$root/ext/mce_common/psram -I$root/src/version"
${CC:-cc} -std=c11 -O1 -g $sanitize -Wall -Wextra -Werror $inc -DDEBUG_USB_UART=1 -DFLIPPER=0 -Dmain=firmware_main \
  -c "$root/src/main.c" -o "$bin.main.o"
${CC:-cc} -std=c11 -O1 -g $sanitize -Wall -Wextra -Werror $inc \
  "$bin.main.o" "$root/src/usb_mass.c" "$root/tests/msc/test_usb_handoff.c" -o "$bin"
"$bin"
# usb_session.c with empty stand-ins for the SDK and TinyUSB headers
tmp=$(mktemp -d)
trap 'rm -rf "$bin" "$bin.main.o" "$tmp"' EXIT HUP INT TERM
mkdir -p "$tmp/device" "$tmp/hardware/structs" "$tmp/pico/stdio"
for header in device/usbd_pvt.h hardware/structs/usb.h pico/stdio/driver.h pico/stdlib.h pico/multicore.h tusb.h; do
  : > "$tmp/$header"
done
${CC:-cc} -std=gnu11 -O1 -g $sanitize -Wall -Wextra -Werror -Wno-unused-function \
  -I"$tmp" -I"$root/src/usb" -I"$root/src" "$root/tests/msc/test_usb_session.c" -o "$bin"
"$bin"
