/* Renders FlipperMCE GUI screens on the host for previews and documentation.
 * gui.c is included directly so the harness can reach its static screens and state. */
#include "gui.c"

#include <stdlib.h>
#include "sim.h"

static const char *out_dir;

/* Run the GUI loop for the given time in 5 ms steps, like the firmware main loop. */
static void step(int ms) {
    for (int t = 0; t < ms; t += 5) {
        sim_clock_us += 5000;
        gui_task();
    }
}

static void key(int k) {
    sim_push_key(k);
    step(120);
}

static void shot(const char *name) {
    step(50);
    lv_obj_invalidate(lv_scr_act());
    lv_refr_now(NULL);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.pgm", out_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    fprintf(f, "P5\n128 64\n255\n");
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 128; ++x)
            fputc(sim_fb[y][x] ? 255 : 0, f);
    fclose(f);
    printf("%s\n", path);
}

/* Back to the main screen with the current fake state shown. */
static void main_screen(void) {
    ui_state = UI_STATE_MAIN;
    gui_request_refresh();
    step(100);
}

static void keys(int k, int count) {
    while (count--)
        key(k);
}

static void open_menu(void) {
    main_screen();
    key(INPUT_KEY_MENU);
}

int main(int argc, char **argv) {
    out_dir = argc > 1 ? argv[1] : ".";
    sim = (sim_state_t){
        .card_size = 2u << 20, .card_idx = 1, .channel = 1, .card_state = GC_CM_STATE_NORMAL,
        .folder = "Card1", .title = "",
        .sd_sectors = 62333952u, /* 29.7 GB */
        .cardsize = 16, .contrast = 255, .dim_timeout = 20, .game_id = true,
    };
    gui_init();

    step(500);
    shot("splash");
    step(GUI_SCREEN_IMAGE_TIMEOUT_US / 1000);

    main_screen();
    shot("main");

    sim.card_state = GC_CM_STATE_GAMEID;
    sim.folder = "DL-DOL-GALE-USA";
    sim.title = "Super Smash Bros. Melee";
    sim.card_size = 8u << 20;
    main_screen();
    shot("main-gameid");

    sim.folder = "DL-DOL-GKYJ-JPN";
    sim.title = "Kirby Air Ride";
    sim.card_enc = 1;
    main_screen();
    shot("main-gameid-jp");

    ui_state = UI_STATE_SWITCHING;
    current_progress = 42;
    step(50);
    shot("card-loading");
    current_progress = 100;

    /* Menus: reached with the real key handling. */
    open_menu();
    shot("menu-main");
    keys(INPUT_KEY_NEXT, 5);
    shot("menu-main-scrolled");

    open_menu();
    key(INPUT_KEY_ENTER);
    shot("menu-mode");
    key(INPUT_KEY_NEXT);
    key(INPUT_KEY_ENTER);
    shot("menu-sdgecko-confirm");

    open_menu();
    key(INPUT_KEY_ENTER); /* the mode page keeps its focus on SD Gecko */
    key(INPUT_KEY_NEXT);
    key(INPUT_KEY_ENTER);
    shot("menu-usbgecko-confirm");

    open_menu();
    keys(INPUT_KEY_NEXT, 2);
    key(INPUT_KEY_ENTER);
    shot("menu-card-settings");
    keys(INPUT_KEY_NEXT, 2);
    key(INPUT_KEY_ENTER);
    shot("menu-card-size");

    open_menu();
    keys(INPUT_KEY_NEXT, 3);
    key(INPUT_KEY_ENTER);
    shot("menu-display");
    keys(INPUT_KEY_NEXT, 2);
    key(INPUT_KEY_ENTER);
    shot("menu-display-contrast");

    open_menu();
    keys(INPUT_KEY_NEXT, 5);
    key(INPUT_KEY_ENTER);
    shot("menu-info");

    /* MMCE exclusive mode: a loader such as Swiss owns the microSD */
    sim.mode = DEVICE_MODE_MMCE_EXCLUSIVE;
    gui_mode_started(DEVICE_MODE_MMCE_EXCLUSIVE);
    step(300);
    shot("exclusive-idle");
    sim.mmce_read = 2048u * 1184u + 700u;
    sim.mmce_written = 2048u * 2u + 64u;
    step(300);
    shot("exclusive-active");
    sim.mmce_errors = 2;
    step(600);
    shot("exclusive-errors");

    /* Switching to SDGecko Mode: its screen shows while the device reads as removed */
    gui_mode_switching(DEVICE_MODE_SDGECKO);
    step(100);
    shot("sdgecko-starting");

    sim.mode = DEVICE_MODE_SDGECKO;
    gui_mode_started(DEVICE_MODE_SDGECKO);
    step(300);
    shot("sdgecko-idle");
    sim.sd_read = 2048u * 734u + 900u;
    sim.sd_written = 2048u * 12u + 300u;
    step(300);
    shot("sdgecko-active");
    sim.sd_write_errors = 3;
    step(600);
    shot("sdgecko-errors");

    /* USB Gecko Mode */
    sim.mode = DEVICE_MODE_USBGECKO;
    gui_mode_started(DEVICE_MODE_USBGECKO);
    step(300);
    shot("usbgecko-idle");
    sim.gecko_from_gc = 12u * 1024u + 300u;
    sim.gecko_backlog = sim.gecko_from_gc;
    step(300);
    shot("usbgecko-kept");
    sim.gecko_backlog = 0;
    sim.gecko_port_open = true;
    sim.gecko_from_gc = 48u * 1024u + 512u;
    sim.gecko_to_gc = 1024u * 1024u * 3u + 300u * 1024u;
    step(300);
    shot("usbgecko-active");

    /* Back to memory card mode: the loading screen waits for the remount */
    gui_mode_switching(DEVICE_MODE_MC);
    step(100);
    shot("mode-remount");
    gui_mode_error("SD remount failed");
    step(100);
    shot("mode-remount-error");
    return 0;
}
