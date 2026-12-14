#include "gui_counters.h"

#include "config.h"
#include "hardware/timer.h"
#include "device_mode.h"
#include "gui_assets.h"
#include "gui_widgets.h"
#include "oled.h"
#include "sdgecko.h"
#include "usb_gecko.h"
#include "usbgecko.h"
#include "mmceman/gc_mmceman_block_commands.h"

counter_screen_t gui_sdgecko_screen, gui_usbgecko_screen, gui_exclusive_screen;

/* Same layout as the main screen: header, two panels, a text line, hints.
 * Only the gecko modes have a menu: in exclusive mode the console owns the
 * SD card. */
static void create_counter_screen(counter_screen_t *cs, const char *left, const char *right, lv_event_cb_t menu) {
    cs->scr = ui_scr_create();
    if (menu)
        lv_obj_add_event_cb(cs->scr, menu, LV_EVENT_ALL, NULL);
    ui_header(cs->scr, &cs->status, NULL);

    lv_obj_t *left_panel = ui_panel(cs->scr, 1, MAIN_HEADER_HEIGHT, 62, 28);
    lv_obj_t *right_panel = ui_panel(cs->scr, 65, MAIN_HEADER_HEIGHT, 62, 28);
    ui_panel_label(left_panel, 3, left);
    ui_panel_label(right_panel, 3, right);
    cs->left = ui_panel_label(left_panel, 14, "");
    cs->right = ui_panel_label(right_panel, 14, "");
    cs->left_dot = ui_indicator(cs->scr, 56, 18);
    cs->right_dot = ui_indicator(cs->scr, 120, 18);

    cs->text = ui_label_create_at(cs->scr, 2, 44, "");
    lv_label_set_long_mode(cs->text, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_width(cs->text, DISPLAY_WIDTH - 4);
    if (menu)
        cs->menu = ui_label_create_at(cs->scr, 48, 54, "Menu");
}

/* Counters change constantly while the GameCube reads; a few updates a
 * second are enough and keep the display awake during activity. Returns
 * whether the labels need an update. */
static bool update_counter_screen(counter_screen_t *cs, bool force, uint64_t *last_update, bool left, bool right) {
    const uint64_t now = time_us_64();
    if (!force && now - *last_update < 250 * 1000)
        return false;
    *last_update = now;

    ui_set_visible(cs->left_dot, left && !force);
    ui_set_visible(cs->right_dot, right && !force);
    if (!force && (left || right))
        oled_update_last_action_time();
    return true;
}

void gui_sdgecko_screen_update(bool force) {
    static uint64_t last_update;
    static sdgecko_status_t shown;
    sdgecko_status_t st;
    sdgecko_get_status(&st);
    const bool reading = st.blocks_read != shown.blocks_read;
    const bool writing = st.blocks_written != shown.blocks_written;
    if (!update_counter_screen(&gui_sdgecko_screen, force, &last_update, reading, writing))
        return;
    if (!force && !reading && !writing && st.write_errors == shown.write_errors)
        return;

    ui_label_set_size(gui_sdgecko_screen.status, ICON_SD " ", st.sectors);
    ui_label_set_size(gui_sdgecko_screen.left, "", st.blocks_read);
    ui_label_set_size(gui_sdgecko_screen.right, "", st.blocks_written);
    if (st.write_errors)
        lv_label_set_text_fmt(gui_sdgecko_screen.text, "Write errors: %lu", (unsigned long)st.write_errors);
    else
        lv_label_set_text_static(gui_sdgecko_screen.text, "SD Gecko Mode");
    shown = st;
}

void gui_exclusive_screen_update(bool force) {
    static uint64_t last_update;
    static gc_mmceman_block_status_t shown;
    gc_mmceman_block_status_t st;
    gc_mmceman_block_get_status(&st);
    const bool reading = st.blocks_read != shown.blocks_read;
    const bool writing = st.blocks_written != shown.blocks_written;
    if (!update_counter_screen(&gui_exclusive_screen, force, &last_update, reading, writing))
        return;
    if (!force && !reading && !writing && st.errors == shown.errors)
        return;

    ui_label_set_size(gui_exclusive_screen.left, "", st.blocks_read);
    ui_label_set_size(gui_exclusive_screen.right, "", st.blocks_written);
    if (st.errors)
        lv_label_set_text_fmt(gui_exclusive_screen.text, "SD errors: %lu", (unsigned long)st.errors);
    else
        lv_label_set_text_static(gui_exclusive_screen.text, "MMCE Exclusive");
    shown = st;
}

void gui_usbgecko_screen_update(bool force) {
    static uint64_t last_update;
    static usbgecko_status_t shown;
    static bool shown_connected;
    static uint32_t shown_backlog;
    usbgecko_status_t st;
    usbgecko_get_status(&st);
    const bool connected = usb_gecko_connected();
    const uint32_t backlog = usb_gecko_backlog();
    const bool out = st.bytes_from_gc != shown.bytes_from_gc;
    const bool in = st.bytes_to_gc != shown.bytes_to_gc;
    if (!update_counter_screen(&gui_usbgecko_screen, force, &last_update, out, in))
        return;
    if (!force && !out && !in && connected == shown_connected && backlog == shown_backlog)
        return;

    lv_label_set_text_static(gui_usbgecko_screen.status, connected ? "Port open" : "Port closed");
    ui_label_set_bytes(gui_usbgecko_screen.left, st.bytes_from_gc);
    ui_label_set_bytes(gui_usbgecko_screen.right, st.bytes_to_gc);
    if (backlog) {
        /* Output kept until a terminal opens the port */
        ui_label_set_bytes(gui_usbgecko_screen.text, backlog);
        lv_label_ins_text(gui_usbgecko_screen.text, 0, "Kept ");
    } else {
        lv_label_set_text_static(gui_usbgecko_screen.text, device_mode_get() == DEVICE_MODE_USBGECKO_FTDI
                                                        ? "USB Gecko FTDI" : "USB Gecko Mode");
    }
    shown = st;
    shown_connected = connected;
    shown_backlog = backlog;
}

void gui_counters_create(lv_event_cb_t gecko_menu) {
    create_counter_screen(&gui_sdgecko_screen, "Read", "Write", gecko_menu);
    create_counter_screen(&gui_usbgecko_screen, "To PC", "To GC", gecko_menu);
    create_counter_screen(&gui_exclusive_screen, "Read", "Write", NULL);
}
