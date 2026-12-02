#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
bin=$(mktemp)
trap 'rm -f "$bin"' EXIT HUP INT TERM
sanitize=${SANITIZE_FLAGS:--fsanitize=address,undefined}
${CC:-cc} -std=c11 -O1 -g $sanitize -Wall -Wextra -Werror \
  -I"$root/tests/msc/include" -I"$root/src/usb" \
  "$root/src/usb/usb_storage.c" "$root/tests/msc/test_usb_storage.c" -o "$bin"
"$bin"
${CC:-cc} -std=c11 -O1 -g $sanitize -Wall -Wextra -Werror \
  -I"$root/tests/msc/include" -I"$root/src/usb" -I"$root/src/gc" -I"$root/src" -I"$root/src/gui" \
  "$root/src/usb/usb_mass.c" "$root/src/device_mode.c" "$root/tests/msc/test_usb_handoff.c" -o "$bin"
"$bin"
