#include "gui.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hardware/timer.h"
#include "lvgl.h"

#include "debug.h"
#include "main.h"
#include "sd.h"
#include "settings.h"

#include "card_emu/gc_mc_data_interface.h"
#include "gc_cardman.h"
#include "mmceman/gc_mmceman.h"
#include "mmceman/gc_mmceman_block_commands.h"
#include "sdgecko.h"
#include "usb_gecko.h"
#include "usbgecko.h"

#include "gui_assets.h"
#include "gui_card_switch.h"
#include "gui_counters.h"
#include "gui_main_screen.h"
#include "gui_menu.h"
#include "gui_splash_screen.h"
#include "gui_widgets.h"
#include "input.h"
#include "oled.h"
#include "splash.h"
#include "ui_theme_mono.h"

#if LOG_LEVEL_GUI == 0
    #define log(x...)
#else
    #define log(level, fmt, x...) LOG_PRINT(LOG_LEVEL_GUI, level, fmt, ##x)
#endif


static uint64_t time_screen;

/* Displays the line at the bottom for long pressing buttons */
static lv_obj_t *g_navbar;
static lv_obj_t *scr_menu;
/* Gecko screen shown before its mode runs, and where mode errors go */
static bool gecko_starting;
static device_mode_t starting_mode;
static lv_obj_t *mode_text;

static int have_oled;
static enum {
    UI_STATE_SPLASH,
    UI_STATE_MAIN,
    UI_STATE_MENU,
    UI_STATE_SWITCHING,
    UI_STATE_GAME_IMG,
    UI_STATE_SD_MODE,
    UI_STATE_SDGECKO,
    UI_STATE_USBGECKO,
    UI_STATE_USB_STORAGE,
} ui_state;
static int current_progress;
static bool refresh_gui;
static bool card_loading;


#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define GUI_SCREEN_IMAGE_TIMEOUT_US (3 * 1000 * 1000)


static void ui_goto_screen(lv_obj_t *scr) {
    if (lv_scr_act() != scr) {
        lv_scr_load(scr);
        lv_group_focus_obj(scr);
        time_screen = time_us_64();
    }
}

/* Screen to return to from the menu and the splash */
static int gecko_state(device_mode_t mode) {
    return device_mode_is_usbgecko(mode) ? UI_STATE_USBGECKO : UI_STATE_SDGECKO;
}

static int home_state(void) {
    if (gecko_starting)
        return gecko_state(starting_mode);
    const device_mode_t mode = main_mode_running();
    if (mode == DEVICE_MODE_MMCE_EXCLUSIVE)
        return UI_STATE_SD_MODE;
    if (mode == DEVICE_MODE_USB_STORAGE)
        return UI_STATE_USB_STORAGE;
    return device_mode_is_gecko(mode) ? gecko_state(mode) : UI_STATE_MAIN;
}

static void flush_cb(lv_disp_drv_t *disp_drv, const lv_area_t *area, lv_color_t *color_p) {
    _Static_assert(sizeof(lv_color_t) == 1, "OLED flush expects one byte per pixel");
    if (have_oled) {
        oled_write_pixels(area->x1, area->y1, lv_area_get_width(area), lv_area_get_height(area), (const uint8_t *)color_p);
        if (lv_disp_flush_is_last(disp_drv))
            oled_show();
    }
    lv_disp_flush_ready(disp_drv);
}

static void keypad_read(lv_indev_drv_t *drv, lv_indev_data_t *data) {
    (void)drv;
    int pressed;

    data->state = LV_INDEV_STATE_RELEASED;
    /* USB storage ignores the buttons until the drive is ejected */
    if (main_mode_running() == DEVICE_MODE_USB_STORAGE)
        return;
    if (ui_state == UI_STATE_SPLASH || !oled_is_powered_on())
        return;

    pressed = input_get_pressed();
    if (pressed) {
        data->state = LV_INDEV_STATE_PRESSED;
        data->key = pressed;
    }
}

static void create_nav(void) {
    static lv_style_t style_line;
    lv_style_init(&style_line);
    lv_style_set_line_width(&style_line, 1);
    lv_style_set_line_color(&style_line, COLOR_FG);

    g_navbar = lv_line_create(lv_layer_top());
    lv_obj_add_style(g_navbar, &style_line, 0);
}

static void gui_tick(void) {
    static uint64_t prev_time;
    static uint32_t delay = 0;

    if (!prev_time)
        prev_time = time_us_64();
    uint64_t now_time = time_us_64();
    uint64_t diff_ms = (now_time - prev_time) / 1000;

    if (diff_ms > delay) {
        prev_time = now_time;
        lv_tick_inc(diff_ms);
        delay = lv_timer_handler();
        gui_menu_collect();
    } else {
        // log(LOG_TRACE, "%s delay %u not reached\n", __func__, delay);
    }
}

static void reload_card_cb(int progress, bool done) {
    current_progress = progress;

    if (done) {
        card_loading = false;
        gc_cardman_set_progress_cb(NULL);

        refresh_gui = true;
        if (ui_state != UI_STATE_SPLASH) {
            ui_state = UI_STATE_MAIN;
            input_flush();
        }
    } else if (ui_state != UI_STATE_SPLASH || time_us_64() - time_screen >= GUI_SCREEN_IMAGE_TIMEOUT_US) {
        ui_state = UI_STATE_SWITCHING;
    }
}

static void evt_scr_main(lv_event_t *event) {
    if (event->code == LV_EVENT_SCREEN_LOADED && event->current_target == gui_main_scr) {
        gui_main_screen_update_hints();
    } else if (event->code == LV_EVENT_KEY) {
        uint32_t key = lv_indev_get_key(lv_indev_get_act());
        log(LOG_INFO, "main screen got key %d\n", (int)key);
        if (key == INPUT_KEY_MENU) {
            log(LOG_INFO, "activate menu!\n");
            lv_scr_load(scr_menu);
            gui_menu_reset();
            lv_event_stop_bubbling(event);
            ui_state = UI_STATE_MENU;
        } else if (key == INPUT_KEY_PREV || key == INPUT_KEY_NEXT || key == INPUT_KEY_BACK || key == INPUT_KEY_ENTER) {
            if (ui_state == UI_STATE_GAME_IMG) {
                ui_state = UI_STATE_MAIN;
            } else {
                if (event->current_target == gui_main_scr && settings_get_tap_switches_card()) {
                    switch (key) {
                        case INPUT_KEY_PREV: key = INPUT_KEY_BACK; break;
                        case INPUT_KEY_NEXT: key = INPUT_KEY_ENTER; break;
                        case INPUT_KEY_BACK: key = INPUT_KEY_PREV; break;
                        case INPUT_KEY_ENTER: key = INPUT_KEY_NEXT; break;
                    }
                }
                switch (key) {
                    case INPUT_KEY_PREV: gc_mmceman_prev_ch(true); break;
                    case INPUT_KEY_NEXT: gc_mmceman_next_ch(true); break;
                    case INPUT_KEY_BACK: gc_mmceman_prev_idx(true); break;
                    case INPUT_KEY_ENTER: gc_mmceman_next_idx(true); break;
                }
                ui_state = UI_STATE_MAIN;
            }
        }
        time_screen = time_us_64();
    }
}

static void evt_scr_menu(lv_event_t *event) {
    if (event->code == LV_EVENT_KEY) {
        uint32_t key = lv_indev_get_key(lv_indev_get_act());
        log(LOG_INFO, "menu screen got key %d\n", (int)key);
        if (key == INPUT_KEY_BACK || key == INPUT_KEY_MENU) {
            ui_state = home_state();
            lv_event_stop_bubbling(event);
        }
        time_screen = time_us_64();
    }
}

/* SD Gecko and USB Gecko screens: the menu button opens the menu once the
 * mode runs */
static void evt_scr_gecko(lv_event_t *event) {
    if (event->code == LV_EVENT_KEY) {
        if (lv_indev_get_key(lv_indev_get_act()) == INPUT_KEY_MENU && !gecko_starting) {
            lv_scr_load(scr_menu);
            gui_menu_reset();
            lv_event_stop_bubbling(event);
            ui_state = UI_STATE_MENU;
        }
        time_screen = time_us_64();
    }
}

static void create_ui(void) {
    create_nav();
    gui_main_screen_create(evt_scr_main);
    scr_menu = ui_scr_create();
    lv_obj_add_event_cb(scr_menu, evt_scr_menu, LV_EVENT_ALL, NULL);
    gui_menu_create(scr_menu);
    gui_card_switch_create();
    gui_splash_screen_create(evt_scr_main);
    gui_counters_create(evt_scr_gecko);

    /* start at the splash screen */
    ui_goto_screen(gui_splash_scr);
    ui_state = UI_STATE_SPLASH;
}

void gui_init(void) {
    if (!lv_is_initialized()) {
        if ((have_oled = oled_init())) {
            oled_clear();
            oled_show();
        }
        if (settings_get_display_flipped())
            input_flip();

        lv_init();

        log(LOG_INFO, "lv_init done \n");

        static lv_disp_draw_buf_t disp_buf;
        static lv_color_t buf_1[DISPLAY_WIDTH * 16];
        lv_disp_draw_buf_init(&disp_buf, buf_1, NULL, DISPLAY_WIDTH * 16);

        static lv_disp_drv_t disp_drv;
        lv_disp_drv_init(&disp_drv);
        disp_drv.draw_buf = &disp_buf;
        disp_drv.flush_cb = flush_cb;
        disp_drv.hor_res = DISPLAY_WIDTH;
        disp_drv.ver_res = DISPLAY_HEIGHT;

        lv_disp_t *disp;
        disp = lv_disp_drv_register(&disp_drv);

        static lv_indev_drv_t indev_drv;
        lv_indev_drv_init(&indev_drv);
        indev_drv.type = LV_INDEV_TYPE_KEYPAD;
        indev_drv.read_cb = keypad_read;

        lv_indev_t *indev = lv_indev_drv_register(&indev_drv);
        lv_group_t *g = lv_group_create();
        lv_group_set_default(g);
        lv_indev_set_group(indev, g);

        lv_theme_t *th = ui_theme_mono_init(disp, 1, LV_FONT_DEFAULT);
        lv_disp_set_theme(disp, th);

        splash_init();
        create_ui();
        time_screen = time_us_64();

        refresh_gui = false;
        ui_state = UI_STATE_SPLASH;
    }
}

void gui_request_refresh(void) {
    refresh_gui = true;
    oled_update_last_action_time();
}


/* The boot splash stays until its timeout; home_state() decides what follows it */
static void show(int state) {
    if (ui_state != UI_STATE_SPLASH)
        ui_state = state;
}

void gui_do_gc_card_switch(void) {
    gui_menu_set_mode(DEVICE_MODE_MC); /* also when back from a gecko mode */
    gecko_starting = false;
    card_loading = true;
    current_progress = 0;
    gui_card_switch_show(NULL);

    oled_update_last_action_time();

    gc_cardman_set_progress_cb(reload_card_cb);

    show(UI_STATE_SWITCHING);
}

/* The target's own screen while the device reads as removed: a gecko
 * screen without figures yet, or the loading screen before the card loads.
 * Exclusive access and USB storage show theirs once they run. */
void gui_mode_switching(device_mode_t target) {
    if (main_mode_running() == DEVICE_MODE_USB_STORAGE) {
        input_wait_button_release();
        gui_menu_set_usb_status("");
    }
    if (target == DEVICE_MODE_MMCE_EXCLUSIVE || target == DEVICE_MODE_USB_STORAGE)
        return;
    if (device_mode_is_gecko(target)) {
        counter_screen_t *cs = device_mode_is_usbgecko(target) ? &gui_usbgecko_screen : &gui_sdgecko_screen;
        lv_label_set_text_static(cs->status, "");
        lv_label_set_text_static(cs->left, "-");
        lv_label_set_text_static(cs->right, "-");
        ui_set_visible(cs->left_dot, false);
        ui_set_visible(cs->right_dot, false);
        lv_label_set_text_static(cs->text, "Starting...");
        ui_set_visible(cs->menu, false);
        mode_text = cs->text;
        starting_mode = target;
        gecko_starting = true;
        show(gecko_state(target));
    } else {
        gecko_starting = false;
        current_progress = 0;
        gui_card_switch_show("Remounting SD");
        mode_text = NULL;
        show(UI_STATE_SWITCHING);
    }
    oled_update_last_action_time();
}

/* On the screen gui_mode_switching() put up */
void gui_mode_error(const char *text) {
    if (mode_text)
        lv_label_set_text(mode_text, text);
    else
        gui_card_switch_error(text);
    oled_update_last_action_time();
}

void gui_mode_refused(device_mode_t target) {
    gecko_starting = false;
    gui_menu_set_mode(main_mode_running());
    if (target == DEVICE_MODE_USB_STORAGE) {
        gui_menu_set_usb_status("Busy"); /* stays on the menu */
        return;
    }
    gui_request_refresh();
    show(home_state());
}

void gui_mode_started(device_mode_t mode) {
    gecko_starting = false;
    gui_menu_set_mode(mode);
    oled_update_last_action_time();
    switch (mode) {
        case DEVICE_MODE_MC:
            /* The card's loading screen leads to the main screen */
            gui_request_refresh();
            return;
        case DEVICE_MODE_MMCE_EXCLUSIVE:
            ui_label_set_size(gui_exclusive_screen.status, ICON_SD " ", sd_sector_count());
            gui_exclusive_screen_update(true);
            ui_state = UI_STATE_SD_MODE;
            return;
        case DEVICE_MODE_USB_STORAGE:
            gui_menu_set_usb_status("");
            input_flush();
            lv_obj_add_flag(g_navbar, LV_OBJ_FLAG_HIDDEN);
            gui_splash_screen_remove_version();
            splash_load_usb();
            lv_obj_invalidate(gui_splash_scr);
            ui_state = UI_STATE_USB_STORAGE;
            return;
        default:
            input_flush();
            ui_set_visible(gui_sdgecko_screen.menu, true);
            ui_set_visible(gui_usbgecko_screen.menu, true);
            if (device_mode_is_usbgecko(mode))
                gui_usbgecko_screen_update(true);
            else
                gui_sdgecko_screen_update(true);
            show(home_state());
            return;
    }
}


static void gui_update_state() {
    static uint32_t prev_state = UI_STATE_SPLASH;
    if (prev_state != ui_state) {
        switch (ui_state) {
            case UI_STATE_GAME_IMG:
            case UI_STATE_USB_STORAGE:
                gui_splash_screen_remove_version();
                /* fall through */
            case UI_STATE_SPLASH:
                ui_goto_screen(gui_splash_scr);
                break;
            case UI_STATE_MAIN:
                ui_goto_screen(gui_main_scr);
                break;
            case UI_STATE_SWITCHING:
                ui_goto_screen(gui_card_switch_scr);
                break;
            case UI_STATE_MENU:
                ui_goto_screen(scr_menu);
                break;
            case UI_STATE_SD_MODE:
                ui_goto_screen(gui_exclusive_screen.scr);
                break;
            case UI_STATE_SDGECKO:
                ui_goto_screen(gui_sdgecko_screen.scr);
                break;
            case UI_STATE_USBGECKO:
                ui_goto_screen(gui_usbgecko_screen.scr);
                break;
            default:
                break;
        }
        prev_state = ui_state;
    }
}

void gui_task(void) {
    if (ui_state == UI_STATE_USB_STORAGE) {
        gui_update_state();
        oled_update_last_action_time();
        gui_tick();
        return;
    }
    input_update_display(g_navbar);

    if (ui_state == UI_STATE_SPLASH && time_us_64() - time_screen >= GUI_SCREEN_IMAGE_TIMEOUT_US) {
        ui_state = card_loading ? UI_STATE_SWITCHING : home_state();
        input_flush();
    }
    gui_update_state();

    if (gc_mc_data_interface_write_occured())
        oled_update_last_action_time();

    if (ui_state == UI_STATE_MAIN) {
        gui_main_screen_update(refresh_gui);
        refresh_gui = false;
        if (splash_game_image_available
            && (time_us_64() - time_screen > GUI_SCREEN_IMAGE_TIMEOUT_US)) {
                ui_state = UI_STATE_GAME_IMG;
        }
    } else if (UI_STATE_SWITCHING == ui_state) {
        gui_card_switch_progress(current_progress);
        oled_update_last_action_time();
    } else if (gecko_starting && (UI_STATE_SDGECKO == ui_state || UI_STATE_USBGECKO == ui_state)) {
        oled_update_last_action_time();
    } else if (UI_STATE_SDGECKO == ui_state) {
        gui_sdgecko_screen_update(false);
    } else if (UI_STATE_USBGECKO == ui_state) {
        gui_usbgecko_screen_update(false);
    } else if (UI_STATE_SD_MODE == ui_state) {
        gui_exclusive_screen_update(false);
    }

    gui_tick();
}
