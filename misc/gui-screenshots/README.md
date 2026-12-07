# GUI screenshots

Host-side renderer for the OLED GUI, adapted from sd2psXtd's `misc/gui-screenshots`.
`sim.c` includes `src/gui/gui.c`, `stubs.c` stands in for the hardware, settings and card
manager, and each scenario in `sim.c` writes one 128x64 frame.

    misc/gui-screenshots/render.sh [output dir]   # default: doc/images/gui

Needs a host C compiler and Python 3 (stdlib only). Frames are written as PNG at 4x scale.
