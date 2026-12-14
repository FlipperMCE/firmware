#include "gui.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hardware/timer.h"
#include "lvgl.h"

#include "card_config.h"
#include "debug.h"
#include "main.h"
#include "game_db.h"
#include "sd.h"
#include "settings.h"
#include "version.h"

#include "card_emu/gc_mc_data_interface.h"
#include "gc_cardman.h"
#include "mmceman/gc_mmceman.h"
#include "mmceman/gc_mmceman_block_commands.h"
#include "sdgecko.h"
#include "usb_gecko.h"
#include "usbgecko.h"

#include "gui_assets.h"
#include "gui_counters.h"
#include "gui_menu.h"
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
static lv_obj_t *g_navbar, *g_write_indicator;
static lv_obj_t *g_progress_heading, *g_progress_track, *g_progress_bar, *g_progress_pct, *g_progress_text;

static lv_obj_t *scr_card_switch, *scr_main, *scr_splash, *scr_menu;
static lv_obj_t *splash_version;
/* Gecko screen shown before its mode runs, and where mode errors go */
static bool gecko_starting;
static device_mode_t starting_mode;
static lv_obj_t *mode_text;
static lv_obj_t *main_capacity, *main_encoding;
static lv_style_t style_inv, src_main_label_style;
static lv_anim_t src_main_animation_template;
static lv_obj_t *scr_main_idx_lbl, *scr_main_channel_lbl, *src_main_title_lbl;
static lv_obj_t *main_left_hint, *main_right_hint;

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
static int displayed_progress = -1;
static bool refresh_gui;
static bool card_loading;


#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define PROGRESS_WIDTH (DISPLAY_WIDTH - 10)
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

/* Game ID cards live in DL-DOL-<id>-<region>: show <id>-<region>. */
static const char *card_display_name(const char *folder) {
    static const char prefix[] = "DL-DOL-";
    if (strncmp(folder, prefix, sizeof(prefix) - 1) == 0 && folder[sizeof(prefix) - 1])
        return folder + sizeof(prefix) - 1;
    return folder;
}

static void update_main_capacity(void) {
    unsigned blocks = gc_cardman_size_to_blocks(gc_cardman_get_card_size());
    if (!blocks) {
        lv_label_set_text_static(main_capacity, ICON_CARD_ERR "--");
        lv_obj_add_flag(main_encoding, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text_fmt(main_capacity, ICON_CARD_OK "%u", blocks);
        lv_label_set_text_static(main_encoding, gc_cardman_get_card_enc() ? ICON_ENC_J : ICON_ENC_W);
        lv_obj_clear_flag(main_encoding, LV_OBJ_FLAG_HIDDEN);
    }
}

static void update_bar(void) {
    int progress = LV_CLAMP(0, current_progress, 100);
    if (progress == displayed_progress)
        return;
    displayed_progress = progress;
    lv_obj_set_width(g_progress_bar, (lv_coord_t)(PROGRESS_WIDTH * progress / 100));
    lv_label_set_text_fmt(g_progress_pct, "%d%%", progress);
    lv_label_set_text(g_progress_text, gc_cardman_get_progress_text());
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
    if (event->code == LV_EVENT_SCREEN_LOADED && event->current_target == scr_main) {
        bool tap_card = settings_get_tap_switches_card();
        lv_label_set_text(main_left_hint, tap_card ? "<Card" : "< Ch");
        lv_label_set_text(main_right_hint, tap_card ? "Card>" : "Ch >");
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
                if (event->current_target == scr_main && settings_get_tap_switches_card()) {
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

static void create_main_screen(void) {
    scr_main = ui_scr_create();
    lv_obj_add_event_cb(scr_main, evt_scr_main, LV_EVENT_ALL, NULL);
    ui_header(scr_main, &main_capacity, &main_encoding);
    update_main_capacity();

    lv_obj_t *card = ui_panel(scr_main, 1, MAIN_HEADER_HEIGHT, 85, 28);
    lv_obj_t *channel = ui_panel(scr_main, 88, MAIN_HEADER_HEIGHT, 39, 28);
    ui_panel_label(card, 3, "Card");
    ui_panel_label(channel, 3, "Chan");
    lv_anim_init(&src_main_animation_template);
    lv_anim_set_delay(&src_main_animation_template, 1000);
    lv_style_init(&src_main_label_style);
    lv_style_set_anim(&src_main_label_style, &src_main_animation_template);
    scr_main_idx_lbl = ui_panel_label(card, 14, "");
    lv_label_set_long_mode(scr_main_idx_lbl, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_add_style(scr_main_idx_lbl, &src_main_label_style, 0);
    scr_main_channel_lbl = ui_panel_label(channel, 14, "");
    src_main_title_lbl = ui_label_create_at(scr_main, 2, 44, "");
    lv_label_set_long_mode(src_main_title_lbl, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_width(src_main_title_lbl, DISPLAY_WIDTH - 4);
    lv_obj_add_style(src_main_title_lbl, &src_main_label_style, 0);
    main_left_hint = ui_label_create_at(scr_main, 2, 54, "< Ch");
    ui_label_create_at(scr_main, 48, 54, "Menu");
    main_right_hint = ui_label_create(scr_main, "Ch >");
    lv_obj_align(main_right_hint, LV_ALIGN_TOP_RIGHT, -2, 54);

    g_write_indicator = lv_obj_create(scr_main);
    lv_obj_remove_style_all(g_write_indicator);
    lv_obj_set_pos(g_write_indicator, 79, 18);
    lv_obj_set_size(g_write_indicator, 4, 4);
    lv_obj_set_style_bg_color(g_write_indicator, COLOR_FG, 0);
    lv_obj_set_style_bg_opa(g_write_indicator, LV_OPA_COVER, 0);
    lv_obj_add_flag(g_write_indicator, LV_OBJ_FLAG_HIDDEN);
}

static void create_cardswitch_screen(void) {
    scr_card_switch = ui_scr_create();

    g_progress_heading = ui_label_create_at(scr_card_switch, 0, 0, "Loading card");
    lv_obj_add_style(g_progress_heading, &style_inv, 0);
    lv_obj_set_size(g_progress_heading, DISPLAY_WIDTH, 12);
    lv_obj_set_style_pad_top(g_progress_heading, 2, 0);
    lv_obj_set_style_text_align(g_progress_heading, LV_TEXT_ALIGN_CENTER, 0);

    g_progress_pct = ui_label_create_at(scr_card_switch, 4, 15, "0%");
    lv_obj_set_style_text_font(g_progress_pct, &gui_number_font, 0);

    g_progress_track = ui_panel(scr_card_switch, 3, 36, DISPLAY_WIDTH - 6, 11);
    g_progress_bar = lv_obj_create(scr_card_switch);
    lv_obj_remove_style_all(g_progress_bar);
    lv_obj_clear_flag(g_progress_bar, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(g_progress_bar, 5, 38);
    lv_obj_set_size(g_progress_bar, 0, 7);
    lv_obj_set_style_bg_color(g_progress_bar, COLOR_FG, 0);
    lv_obj_set_style_bg_opa(g_progress_bar, LV_OPA_COVER, 0);

    g_progress_text = ui_label_create_at(scr_card_switch, 4, 51, "");
    lv_obj_set_width(g_progress_text, DISPLAY_WIDTH - 8);
    lv_label_set_long_mode(g_progress_text, LV_LABEL_LONG_CLIP);
}

/* Tiny text on a background box so it stays readable over any splash image. */
static void splash_tag_create(lv_obj_t *parent, const char *text, lv_align_t align) {
    lv_obj_t *label = ui_label_create(parent, text);
    lv_obj_set_style_text_font(label, &gui_tiny_font, 0);
    lv_obj_set_style_text_color(label, COLOR_FG, 0);
    lv_obj_set_style_bg_color(label, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(label, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_left(label, 1, 0);
    lv_obj_set_style_pad_ver(label, 1, 0);
    /* Stay inside the screen: the display wraps pixels past the right edge */
    lv_obj_align(label, align, align == LV_ALIGN_BOTTOM_RIGHT ? -1 : 0, -1);
}

static void create_splash(void) {
    // Create the splash screen object
    scr_splash = ui_scr_create();

    // Create an lv_img_dsc_t for the buffer
    static const lv_img_dsc_t splash_img_dsc = {
        .header.always_zero = 0,
        .header.w = 128,
        .header.h = 64,
        .data_size =  sizeof(splash_img),
        .header.cf = LV_IMG_CF_INDEXED_1BIT,
        .data = splash_img,
    };

    // Add the image to the splash screen
    lv_obj_t *img = lv_img_create(scr_splash);
    lv_img_set_src(img, &splash_img_dsc);

    lv_obj_center(img);

    lv_obj_add_event_cb(scr_splash, evt_scr_main, LV_EVENT_ALL, NULL);

    /* Build info drawn over the boot splash only: the version in the bottom right
     * ("nightly" for builds without a release tag; left out on a custom splash
     * image) and a "D" in the bottom left for debug builds. */
    splash_version = lv_obj_create(scr_splash);
    lv_obj_remove_style_all(splash_version);
    lv_obj_set_size(splash_version, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(splash_version, LV_OBJ_FLAG_SCROLLABLE);

    if (!custom_boot_splash_available)
        splash_tag_create(splash_version, strcmp(flippermce_version, "None") == 0 ? "nightly" : flippermce_version,
                          LV_ALIGN_BOTTOM_RIGHT);
#ifdef DEBUG_USB_UART
    splash_tag_create(splash_version, "D", LV_ALIGN_BOTTOM_LEFT);
#endif
}

/* The splash screen is reused for card images and USB storage; drop the build info
 * once the boot splash is over. */
static void remove_splash_version(void) {
    if (splash_version) {
        lv_obj_del(splash_version);
        splash_version = NULL;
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
    lv_style_init(&style_inv);
    lv_style_set_bg_opa(&style_inv, LV_OPA_COVER);
    lv_style_set_bg_color(&style_inv, COLOR_FG);
    lv_style_set_border_color(&style_inv, COLOR_BG);
    lv_style_set_line_color(&style_inv, COLOR_BG);
    lv_style_set_arc_color(&style_inv, COLOR_BG);
    lv_style_set_text_color(&style_inv, COLOR_BG);
    lv_style_set_outline_color(&style_inv, COLOR_BG);

    create_nav();
    create_main_screen();
    scr_menu = ui_scr_create();
    lv_obj_add_event_cb(scr_menu, evt_scr_menu, LV_EVENT_ALL, NULL);
    gui_menu_create(scr_menu);
    create_cardswitch_screen();
    create_splash();
    gui_counters_create(evt_scr_gecko);

    /* start at the splash screen */
    ui_goto_screen(scr_splash);
    ui_state = UI_STATE_SPLASH;
}

static void update_activity(void) {
    static uint64_t last_update = 0U;
    static bool write_occured = false;
    uint64_t time = time_us_64();

    write_occured |= (gc_mc_data_interface_write_occured());

    if ((time - last_update) > 200 * 1000) {
        bool visible = !lv_obj_has_flag(g_write_indicator, LV_OBJ_FLAG_HIDDEN);
        if (write_occured || visible)
            last_update = time;
        ui_set_visible(g_write_indicator, write_occured);
        write_occured = false;
    }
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

/* The loading screen shows either the bar or an error */
static void progress_show_bar(void) {
    lv_label_set_text_static(g_progress_heading, "Loading card");
    lv_obj_clear_flag(g_progress_pct, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g_progress_track, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g_progress_bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_y(g_progress_text, 51);
    lv_label_set_long_mode(g_progress_text, LV_LABEL_LONG_CLIP);
}

static void progress_show_error(const char *text) {
    lv_label_set_text_static(g_progress_heading, "SD Error");
    lv_obj_add_flag(g_progress_pct, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_progress_track, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_progress_bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_y(g_progress_text, 24);
    lv_label_set_long_mode(g_progress_text, LV_LABEL_LONG_WRAP);
    lv_label_set_text(g_progress_text, text);
}

void gui_do_gc_card_switch(void) {
    gui_menu_set_mode(DEVICE_MODE_MC); /* also when back from a gecko mode */
    gecko_starting = false;
    progress_show_bar();
    card_loading = true;
    current_progress = 0;
    displayed_progress = -1;

    update_bar();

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
        progress_show_bar();
        current_progress = 0;
        displayed_progress = 0;
        lv_obj_set_width(g_progress_bar, 0);
        lv_label_set_text_static(g_progress_pct, "0%");
        lv_label_set_text_static(g_progress_text, "Remounting SD");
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
        progress_show_error(text);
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
            remove_splash_version();
            splash_load_usb();
            lv_obj_invalidate(scr_splash);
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
                remove_splash_version();
                /* fall through */
            case UI_STATE_SPLASH:
                ui_goto_screen(scr_splash);
                break;
            case UI_STATE_MAIN:
                ui_goto_screen(scr_main);
                break;
            case UI_STATE_SWITCHING:
                ui_goto_screen(scr_card_switch);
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

    char card_name[127];
    const char *folder_name = NULL;

    if (ui_state == UI_STATE_SPLASH && time_us_64() - time_screen >= GUI_SCREEN_IMAGE_TIMEOUT_US) {
        ui_state = card_loading ? UI_STATE_SWITCHING : home_state();
        input_flush();
    }
    gui_update_state();

    if (gc_mc_data_interface_write_occured())
        oled_update_last_action_time();

    if (ui_state == UI_STATE_MAIN) {
        static int displayed_card_idx = -1;
        static int displayed_card_channel = -1;
        static gc_cardman_state_t cardman_state = GC_CM_STATE_NORMAL;
        static char card_idx_s[8];
        static char card_channel_s[8];


        if (displayed_card_idx != gc_cardman_get_idx() || displayed_card_channel != gc_cardman_get_channel() || cardman_state != gc_cardman_get_state() ||
            refresh_gui) {
            displayed_card_idx = gc_cardman_get_idx();
            displayed_card_channel = gc_cardman_get_channel();
            folder_name = gc_cardman_get_folder_name();
            cardman_state = gc_cardman_get_state();
            memset(card_name, 0, sizeof(card_name));

            switch (cardman_state) {
                case GC_CM_STATE_NAMED:
                case GC_CM_STATE_GAMEID: lv_label_set_text(scr_main_idx_lbl, card_display_name(folder_name)); break;
                case GC_CM_STATE_NORMAL:
                default:
                    snprintf(card_idx_s, sizeof(card_idx_s), "%d", displayed_card_idx);
                    lv_label_set_text(scr_main_idx_lbl, card_idx_s);
                    break;
            }

            snprintf(card_channel_s, sizeof(card_channel_s), "%d", displayed_card_channel);
            lv_label_set_text(scr_main_channel_lbl, card_channel_s);

            card_config_read_channel_name(folder_name,
                                            folder_name,
                                            card_channel_s,
                                            card_name,
                                            sizeof(card_name));

            if (!card_name[0] && cardman_state == GC_CM_STATE_GAMEID) {
                game_db_get_current_name(card_name, sizeof(card_name));
            }
            if (!card_name[0] && cardman_state == GC_CM_STATE_NAMED) {
                game_db_get_game_name(folder_name, card_name);
            }

            if (card_name[0]) {
                lv_label_set_text(src_main_title_lbl, card_name);
            } else {
                lv_label_set_text(src_main_title_lbl, "");
            }
            update_main_capacity();

            splash_update_current(folder_name, folder_name, gc_cardman_get_channel());

        }

        refresh_gui = false;
        update_activity();
        if (splash_game_image_available
            && (time_us_64() - time_screen > GUI_SCREEN_IMAGE_TIMEOUT_US)) {
                ui_state = UI_STATE_GAME_IMG;
        }
    } else if (UI_STATE_SWITCHING == ui_state) {
        update_bar();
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
