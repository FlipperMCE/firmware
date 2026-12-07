#!/usr/bin/env bash
# Render the GUI screenshots. Usage: render.sh [output dir] (default: doc/images/gui)
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$here/../.."
out="${1:-$root/doc/images/gui}"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
mkdir -p "$out"

# Default boot splash and SD Mode images straight from the firmware source.
python3 -I - "$root/src/gui/splash.c" "$work/splash_data.inc" <<'PY'
import re, sys
src = open(sys.argv[1]).read()
def array(name):
    m = re.search(r"\b" + name + r"\[[^\]]*\]\s*=\s*\{(.*?)\};", src, re.S)
    return m.group(1)
with open(sys.argv[2], "w") as f:
    f.write("static const uint8_t default_splash[] = {%s};\n" % array("splash_img"))
    f.write("const uint8_t sd_mode_image[] = {%s};\n" % array("sd_mode_image"))
PY

version="$(git -C "$root" tag --list '[0-9]*' --sort=-v:refname 2>/dev/null | head -n 1)"
version="${version:-1.0.0}"
"$here/build.sh" "$here/sim.c" "$here/stubs.c" "$work/sim" -I"$work" -DSIM_VERSION="\"$version\""
"$work/sim" "$work" > /dev/null
python3 -I "$here/pgm2png.py" 4 "$work"/*.pgm
cp "$work"/*.png "$out"/
echo "Rendered $(ls "$work"/*.png | wc -l | tr -d ' ') screenshots to $out"
