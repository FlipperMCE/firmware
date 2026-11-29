#include "gui.h"

#include <debug.h>
#include <game_db/game_db.h>
#include <gc/mmceman/gc_mmceman.h>

#include <gc/card_emu/gc_mc_data_interface.h>
#include <gc/gc_cardman.h>

#include <src/core/lv_disp.h>
#include <src/core/lv_obj.h>
#include <src/core/lv_obj_class.h>
#include <src/core/lv_obj_style.h>
#include <src/core/lv_obj_tree.h>
#include <src/hal/lv_hal_disp.h>
#include <src/misc/lv_anim.h>
#include <src/misc/lv_area.h>
#include <src/misc/lv_style.h>
#include <src/misc/lv_txt.h>
#include <src/widgets/lv_label.h>
#include <stdint.h>
#include <stdio.h>

#include "card_config.h"
#include "config.h"
#include "debug.h"
#include "hardware/timer.h"
#include "input.h"
#include "oled.h"

#include "sd.h"
#include "settings.h"
#include "ui_menu.h"
#include "ui_theme_mono.h"
#include "version/version.h"

#include "splash.h"
#if FLIPPERMCE_USB_MSC
#include "usb_mass.h"
#endif

#if LOG_LEVEL_GUI == 0
    #define log(x...)
#else
    #define log(level, fmt, x...) LOG_PRINT(LOG_LEVEL_GUI, level, fmt, ##x)
#endif


static uint64_t time_screen;

/* Displays the line at the bottom for long pressing buttons */
static lv_obj_t *g_navbar, *g_write_indicator;
static lv_obj_t *g_progress_heading, *g_progress_track, *g_progress_bar, *g_progress_pct, *g_progress_text;

static lv_obj_t *scr_card_switch, *scr_main, *scr_splash, *scr_menu, *menu, *main_page, *scr_sd_mode;
static lv_obj_t *main_capacity;
static lv_style_t style_inv, src_main_label_style;
static lv_anim_t src_main_animation_template;
static lv_obj_t *scr_main_idx_lbl, *scr_main_channel_lbl, *src_main_title_lbl, *lbl_gc_card_restore, *lbl_gc_encoding,
    *lbl_gc_cardsize, *lbl_gc_game_id, *auto_off_lbl, *contrast_lbl, *vcomh_lbl, *lbl_scrn_flip, *lbl_show_info;
static lv_obj_t *dim_lbl, *tap_lbl, *main_left_hint, *main_right_hint;
static lv_obj_t *install_splash_lbl, *reset_splash_lbl;
#if FLIPPERMCE_USB_MSC
static lv_obj_t *usb_storage_lbl;
#endif

static struct {
    uint8_t value;
    lv_obj_t *selection_lbl;
} dim_options[4];

static struct {
    uint8_t value;
    lv_obj_t *selection_lbl;
} auto_off_options[6];

static struct {
    uint8_t value;
    lv_obj_t *selection_lbl;
} cardsize_options[5];

static struct {
    uint8_t value;
    uint8_t label_value;
    lv_obj_t *selection_lbl;
} contrast_options[10];

static struct {
    uint8_t value;
    char label_text[4];
    char selection_text[16];
    lv_obj_t *selection_lbl;
} vcomh_options[3];

static int have_oled;
static enum {
    UI_STATE_SPLASH,
    UI_STATE_MAIN,
    UI_STATE_MENU,
    UI_STATE_SWITCHING,
    UI_STATE_GAME_IMG,
    UI_STATE_SD_MODE,
#if FLIPPERMCE_USB_MSC
    UI_STATE_USB_STORAGE,
    UI_STATE_USB_ERROR,
#endif
} ui_state;
static int current_progress;
static int displayed_progress = -1;
static bool refresh_gui;

#define COLOR_FG lv_color_white()
#define COLOR_BG lv_color_black()

#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define PROGRESS_WIDTH (DISPLAY_WIDTH - 10)

enum { MAIN_HEADER_HEIGHT = 14, STATUS_ICON_HEIGHT = 12 };

/* Large numerals share the normal font for any non-numeric text. */
#define NUMBER(a, b, c, d, e, f, g) {a, a, b, b, c, c, d, d, e, e, f, f, g, g}
static const uint8_t number_glyphs[][14] = {
    NUMBER(0x3c, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3c),
    NUMBER(0x18, 0x38, 0x18, 0x18, 0x18, 0x18, 0x3c),
    NUMBER(0x3c, 0x66, 0x06, 0x0c, 0x30, 0x60, 0x7e),
    NUMBER(0x3c, 0x66, 0x06, 0x1c, 0x06, 0x66, 0x3c),
    NUMBER(0x0c, 0x1c, 0x2c, 0x4c, 0x7e, 0x0c, 0x0c),
    NUMBER(0x7e, 0x60, 0x7c, 0x06, 0x06, 0x66, 0x3c),
    NUMBER(0x1c, 0x30, 0x60, 0x7c, 0x66, 0x66, 0x3c),
    NUMBER(0x7e, 0x06, 0x0c, 0x18, 0x30, 0x30, 0x30),
    NUMBER(0x3c, 0x66, 0x66, 0x3c, 0x66, 0x66, 0x3c),
    NUMBER(0x3c, 0x66, 0x66, 0x3e, 0x06, 0x0c, 0x38),
    NUMBER(0x62, 0x64, 0x08, 0x10, 0x20, 0x46, 0x86),
};
#undef NUMBER

static const uint8_t *number_bitmap(const lv_font_t *font, uint32_t c) {
    (void)font;
    if (c >= '0' && c <= '9')
        return number_glyphs[c - '0'];
    return c == '%' ? number_glyphs[10] : NULL;
}

static bool number_metrics(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t c, uint32_t next) {
    (void)next;
    if (!number_bitmap(font, c))
        return false;
    *dsc = (lv_font_glyph_dsc_t){.adv_w = 11, .box_w = 8, .box_h = 14, .bpp = 1};
    return true;
}

static const lv_font_t number_font = {
    .get_glyph_dsc = number_metrics,
    .get_glyph_bitmap = number_bitmap,
    .line_height = 16,
    .fallback = LV_FONT_DEFAULT,
};

/* Private-use glyphs from the GUI-v2 card status header. */
#define ICON_CARD_OK  "\xee\x80\x80"
#define ICON_CARD_ERR "\xee\x80\x81"
static const uint8_t card_status_bitmaps[][15] = {
    {0xff, 0xfc, 0xfe, 0x1f, 0xff, 0xff, 0xe0, 0x1b, 0xf6, 0xfd, 0xbf, 0x60, 0x1f, 0xfd, 0xfe},
    {0xff, 0xff, 0xff, 0x3f, 0xcf, 0xf3, 0xfc, 0xff, 0x3f, 0xff, 0xf3, 0xfc, 0xff, 0xfd, 0xfe},
};

static const uint8_t *status_bitmap(const lv_font_t *font, uint32_t c) {
    (void)font;
    if (c < 0xe000 || c >= 0xe000 + ARRAY_SIZE(card_status_bitmaps))
        return NULL;
    return card_status_bitmaps[c - 0xe000];
}

static bool status_metrics(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t c, uint32_t next) {
    (void)font;
    (void)next;
    if (c == ' ') {
        *dsc = (lv_font_glyph_dsc_t){.adv_w = 4};
        return true;
    }
    if (!status_bitmap(font, c))
        return false;
    *dsc = (lv_font_glyph_dsc_t){.adv_w = 13, .box_w = 10, .box_h = STATUS_ICON_HEIGHT, .ofs_y = -2, .bpp = 1};
    return true;
}

static const lv_font_t status_font = {
    .get_glyph_dsc = status_metrics,
    .get_glyph_bitmap = status_bitmap,
    .line_height = STATUS_ICON_HEIGHT,
    .base_line = 2,
    .fallback = LV_FONT_DEFAULT,
};

static void ui_goto_screen(lv_obj_t *scr) {
    if (lv_scr_act() != scr) {
        lv_scr_load(scr);
        lv_group_focus_obj(scr);
        time_screen = time_us_64();
    }
}

static lv_obj_t *ui_scr_create(void) {
    lv_obj_t *obj = lv_obj_create(NULL);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_group_add_obj(lv_group_get_default(), obj);
    return obj;
}

/* create a navigatable UI menu container, so that the item (label) inside can be selected and clicked */
static lv_obj_t *ui_menu_cont_create_nav(lv_obj_t *parent) {
    lv_obj_t *cont = ui_menu_cont_create(parent);
    lv_obj_add_flag(cont, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_group_add_obj(lv_group_get_default(), cont);
    return cont;
}

static lv_obj_t *ui_menu_subpage_create(lv_obj_t *menu, const char *title) {
    lv_obj_t *page = ui_menu_page_create(menu, title);
    lv_obj_add_flag(page, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_scroll_dir(page, LV_DIR_VER);
    lv_group_add_obj(lv_group_get_default(), page);
    lv_obj_add_event_cb(page, evt_menu_page, LV_EVENT_ALL, page);
    return page;
}

static void ui_menu_focus_on_open(lv_obj_t *row) {
    ((ui_menu_page_t *)lv_obj_get_parent(row))->selected_item = (uint8_t)lv_obj_get_index(row);
}

static lv_obj_t *ui_label_create(lv_obj_t *parent, const char *text) {
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    return label;
}

static lv_obj_t *ui_label_create_at(lv_obj_t *parent, int x, int y, const char *text) {
    lv_obj_t *label = ui_label_create(parent, text);
    lv_obj_set_align(label, LV_ALIGN_TOP_LEFT);
    lv_obj_set_pos(label, x, y);
    return label;
}

static lv_obj_t *ui_label_create_grow(lv_obj_t *parent, const char *text) {
    lv_obj_t *label = ui_label_create(parent, text);
    lv_obj_set_flex_grow(label, 1);
    return label;
}

static void scrollable_label(lv_event_t *event) {
    if (event->code == LV_EVENT_FOCUSED)
        lv_label_set_long_mode(event->user_data, LV_LABEL_LONG_SCROLL);
    else
        lv_label_set_long_mode(event->user_data, LV_LABEL_LONG_CLIP);
}

static void ui_make_scrollable(lv_obj_t *cont, lv_obj_t *label) {
    lv_label_set_long_mode(label, LV_LABEL_LONG_CLIP);
    lv_obj_add_event_cb(cont, scrollable_label, LV_EVENT_FOCUSED, label);
    lv_obj_add_event_cb(cont, scrollable_label, LV_EVENT_DEFOCUSED, label);
}

static lv_obj_t *ui_label_create_grow_scroll(lv_obj_t *parent, const char *text) {
    lv_obj_t *label = ui_label_create_grow(parent, text);
    ui_make_scrollable(parent, label);
    return label;
}

static unsigned card_blocks(uint32_t size_bytes) {
    uint32_t blocks = size_bytes / (8u * 1024u);
    return blocks > 5u ? (unsigned)(blocks - 5u) : 0u;
}

static void update_main_capacity(void) {
    unsigned blocks = card_blocks(gc_cardman_get_card_size());
    if (!blocks)
        lv_label_set_text_static(main_capacity, ICON_CARD_ERR "--");
    else if (settings_get_show_info())
        lv_label_set_text_fmt(main_capacity, ICON_CARD_OK "%u Blocks %c", blocks, gc_cardman_get_card_enc() ? 'J' : 'W');
    else
        lv_label_set_text_fmt(main_capacity, ICON_CARD_OK "%u Blocks", blocks);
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
#if FLIPPERMCE_USB_MSC
    if (usb_mass_busy())
        return;
#endif
    if (!oled_is_powered_on())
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
    } else {
        // log(LOG_TRACE, "%s delay %u not reached\n", __func__, delay);
    }
}

static void reload_card_cb(int progress, bool done) {
    current_progress = progress;

    if (done) {
        gc_cardman_set_progress_cb(NULL);

        ui_state = UI_STATE_MAIN;
        input_flush();
    } else if (time_us_64() > GUI_SCREEN_IMAGE_TIMEOUT_US) {

        ui_state = UI_STATE_SWITCHING;
    }
}

static void ui_set_display_timeout(uint8_t display_timeout) {
    char text[8];

    if (auto_off_options[0].value == display_timeout) {
        lv_label_set_text_static(auto_off_lbl, "Off");
        ui_menu_focus_on_open(lv_obj_get_parent(auto_off_options[0].selection_lbl));

        sprintf(text, "> Off"), lv_label_set_text(auto_off_options[0].selection_lbl, text);
    } else {
        sprintf(text, "  Off"), lv_label_set_text(auto_off_options[0].selection_lbl, text);
    }

    for (size_t i = 1; i < ARRAY_SIZE(auto_off_options); i++) {
        if (auto_off_options[i].value == display_timeout) {
            lv_label_set_text_fmt(auto_off_lbl, "%us", (unsigned)display_timeout);
            ui_menu_focus_on_open(lv_obj_get_parent(auto_off_options[i].selection_lbl));

            sprintf(text, "> %hhus", auto_off_options[i].value), lv_label_set_text(auto_off_options[i].selection_lbl, text);
        } else {
            sprintf(text, "  %hhus", auto_off_options[i].value), lv_label_set_text(auto_off_options[i].selection_lbl, text);
        }
    }
}

static void ui_set_display_dim(uint8_t timeout) {
    char text[12];
    for (size_t i = 0; i < ARRAY_SIZE(dim_options); i++) {
        uint8_t value = dim_options[i].value;
        if (value == timeout) {
            if (value) snprintf(text, sizeof(text), "%us", value);
            else snprintf(text, sizeof(text), "Off");
            lv_label_set_text(dim_lbl, text);
            ui_menu_focus_on_open(lv_obj_get_parent(dim_options[i].selection_lbl));
        }
        if (value) snprintf(text, sizeof(text), "%c %us", value == timeout ? '>' : ' ', value);
        else snprintf(text, sizeof(text), "%c Off", value == timeout ? '>' : ' ');
        lv_label_set_text(dim_options[i].selection_lbl, text);
    }
}

static void ui_set_display_contrast(uint8_t display_contrast) {
    char text[8];

    for (size_t i = 0; i < ARRAY_SIZE(contrast_options); i++) {
        if (contrast_options[i].value == display_contrast) {
            lv_label_set_text_fmt(contrast_lbl, "%u%%", (unsigned)contrast_options[i].label_value);
            ui_menu_focus_on_open(lv_obj_get_parent(contrast_options[i].selection_lbl));

            sprintf(text, "> %hhu%%", contrast_options[i].label_value), lv_label_set_text(contrast_options[i].selection_lbl, text);
        } else {
            sprintf(text, "  %hhu%%", contrast_options[i].label_value), lv_label_set_text(contrast_options[i].selection_lbl, text);
        }
    }
}

static void ui_set_cardsize(void) {
    for (size_t i = 0; i < ARRAY_SIZE(cardsize_options); i++) {

        uint8_t value = cardsize_options[i].value;
        unsigned blocks = card_blocks((uint32_t)value * 128u * 1024u);
        char text[16] = {};
        bool selected = settings_get_gc_cardsize() == value;
        snprintf(text, sizeof(text), "%c %u Blocks", selected ? '>' : ' ', blocks);
        lv_label_set_text(cardsize_options[i].selection_lbl, text);
        if (selected)
            ui_menu_focus_on_open(lv_obj_get_parent(cardsize_options[i].selection_lbl));
    }
}

static void ui_set_display_vcomh(uint8_t display_vcomh) {
    char text[16];

    for (size_t i = 0; i < ARRAY_SIZE(vcomh_options); i++) {
        if (vcomh_options[i].value == display_vcomh) {
            lv_label_set_text_static(vcomh_lbl, vcomh_options[i].label_text);
            ui_menu_focus_on_open(lv_obj_get_parent(vcomh_options[i].selection_lbl));

            sprintf(text, "> %s", vcomh_options[i].selection_text), lv_label_set_text(vcomh_options[i].selection_lbl, text);
        } else {
            sprintf(text, "  %s", vcomh_options[i].selection_text), lv_label_set_text(vcomh_options[i].selection_lbl, text);
        }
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
            ui_menu_set_page(menu, NULL);
            ui_menu_set_page(menu, main_page);
            lv_obj_t *first = lv_obj_get_child(main_page, 0);
            lv_group_focus_obj(first);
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
            ui_state = UI_STATE_MAIN;
            lv_event_stop_bubbling(event);
        }
        time_screen = time_us_64();
    }
}

void evt_menu_page(lv_event_t *event) {
    if (event->code == LV_EVENT_KEY) {
        lv_obj_t *page = event->user_data;
        uint32_t key = lv_indev_get_key(lv_indev_get_act());
        lv_obj_t *cur = lv_group_get_focused(lv_group_get_default());
        if (!cur || lv_obj_get_parent(cur) != page)
            return;
        int idx = (int)lv_obj_get_index(cur);
        int count = (int)lv_obj_get_child_cnt(page);
        if (key == INPUT_KEY_NEXT || key == INPUT_KEY_PREV) {
            lv_obj_t *row = key == INPUT_KEY_NEXT
                ? ui_menu_find_next_focusable(page, (idx + 1) % count)
                : ui_menu_find_prev_focusable(page, (idx + count - 1) % count);
            lv_group_focus_obj(row);
            if (key == INPUT_KEY_NEXT && (int)lv_obj_get_index(row) <= idx)
                lv_obj_scroll_to_y(page, 0, LV_ANIM_OFF);
            lv_obj_scroll_to_view(row, LV_ANIM_OFF);
            lv_event_stop_bubbling(event);
        } else if (key == INPUT_KEY_ENTER) {
            lv_event_send(cur, LV_EVENT_CLICKED, NULL);
            lv_event_stop_bubbling(event);
        } else if (key == INPUT_KEY_BACK) {
            /* going back from the root page - let it handle in evt_scr_menu */
            if (ui_menu_get_cur_main_page(menu) == main_page)
                return;
            ui_menu_go_back(menu);
            lv_obj_scroll_to_y(page, 0, false);  // reset scroll on the way out
            lv_event_stop_bubbling(event);
        } else if (key == INPUT_KEY_MENU) {
            lv_obj_scroll_to_y(page, 0, false);  // reset scroll on the way out
        }
    }
}

static void evt_go_back(lv_event_t *event) {
    ui_menu_go_back(menu);
    lv_event_stop_bubbling(event);
}

static void evt_screen_flip(lv_event_t *event) {
    bool current = settings_get_display_flipped();
    settings_set_display_flipped(!current);
    oled_flip(!current);
    input_flip();
    lv_label_set_text(lbl_scrn_flip, !current ? "Yes" : "No");
    lv_event_stop_bubbling(event);
}
static void evt_do_splash_install(lv_event_t *event) {
    const char *status = "Busy";
    if (gc_mmceman_storage_idle())
        status = splash_install() ? "Done" : "Failed";
    lv_label_set_text(install_splash_lbl, status);
    lv_event_stop_bubbling(event);
}

static void evt_reset_splash(lv_event_t *event) {
    const char *status = "Busy";
    if (gc_mmceman_storage_idle())
        status = splash_reset_default() ? "Done" : "Failed";
    lv_label_set_text(reset_splash_lbl, status);
    ui_menu_go_back(menu);
    lv_event_stop_bubbling(event);
}

static void evt_show_info(lv_event_t *event) {
    bool current = settings_get_show_info();
    settings_set_show_info(!current);
    lv_label_set_text(lbl_show_info, !current ? "Yes" : "No");
    refresh_gui = true;
    lv_event_stop_bubbling(event);
}


static void evt_gc_card_restore(lv_event_t *event) {
    bool current = settings_get_gc_card_restore();
    settings_set_gc_card_restore(!current);
    lv_label_set_text(lbl_gc_card_restore, !current ? "Yes" : "No");
    lv_event_stop_bubbling(event);
}

static void evt_gc_gameid(lv_event_t *event) {
    bool current = settings_get_gc_game_id();
    settings_set_gc_game_id(!current);
    lv_label_set_text(lbl_gc_game_id, !current ? "Yes" : "No");
    lv_event_stop_bubbling(event);
}

static void evt_gc_encoding(lv_event_t *event) {
    bool current = settings_get_gc_encoding();
    settings_set_gc_encoding(!current);
    lv_label_set_text(lbl_gc_encoding, !current ? "Japan" : "World");
    lv_event_stop_bubbling(event);
}

static void evt_set_gc_cardsize(lv_event_t *event) {
    uint8_t cardsize = (uint8_t)(intptr_t)event->user_data;
    unsigned blocks = card_blocks((uint32_t)cardsize * 128u * 1024u);

    settings_set_gc_cardsize(cardsize);
    char text[16];
    snprintf(text, sizeof(text), "%u Blocks", blocks);
    lv_label_set_text(lbl_gc_cardsize, text);
    ui_set_cardsize();
    ui_menu_go_back(menu);
}

static void evt_tap_action(lv_event_t *event) {
    bool card = !settings_get_tap_switches_card();
    settings_set_tap_switches_card(card);
    lv_label_set_text(tap_lbl, card ? "Card" : "Chan");
    lv_event_stop_bubbling(event);
}

#if FLIPPERMCE_USB_MSC
static void evt_usb_storage(lv_event_t *event) {
    lv_label_set_text(usb_storage_lbl, usb_mass_request() ? "Wait" : "Busy");
    lv_event_stop_bubbling(event);
}
#endif

static void evt_set_display_dim(lv_event_t *event) {
    uint8_t timeout = (uint8_t)(intptr_t)event->user_data;
    settings_set_display_dim_timeout(timeout);
    ui_set_display_dim(timeout);
}

static void evt_set_display_timeout(lv_event_t *event) {
    uint8_t display_timeout = (uint8_t)event->user_data;
    settings_set_display_timeout(display_timeout);
    ui_set_display_timeout(display_timeout);
}

static void evt_set_display_contrast(lv_event_t *event) {
    uint8_t display_contrast = (uint8_t)event->user_data;
    settings_set_display_contrast(display_contrast);
    oled_set_contrast(display_contrast);
    ui_set_display_contrast(display_contrast);
}

static void evt_set_display_vcomh(lv_event_t *event) {
    uint8_t display_vcomh = (uint8_t)event->user_data;
    settings_set_display_vcomh(display_vcomh);
    oled_set_vcomh(display_vcomh);
    ui_set_display_vcomh(display_vcomh);
}

static lv_obj_t *ui_panel(lv_obj_t *parent, lv_coord_t x, lv_coord_t y, lv_coord_t width, lv_coord_t height) {
    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_remove_style_all(panel);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(panel, x, y);
    lv_obj_set_size(panel, width, height);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_border_color(panel, COLOR_FG, 0);
    return panel;
}

static lv_obj_t *ui_panel_label(lv_obj_t *panel, lv_coord_t y, const char *text) {
    lv_obj_t *label = ui_label_create(panel, text);
    lv_obj_set_width(label, LV_PCT(100));
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y);
    return label;
}

static void create_main_screen(void) {
    /* GameCube artwork reduced to a 1-bit silhouette for the OLED. */
    static const uint8_t gc_icon[] = {
        0x00, 0x00, 0x00, 0x00,    /* transparent */
        0xff, 0xff, 0xff, 0xff,    /* white */
        0x04, 0x00,
        0x1f, 0x00,
        0x7b, 0x80,
        0xe4, 0x20,
        0xdf, 0xe0,
        0xdf, 0xe0,
        0xdf, 0x60,
        0xdf, 0x60,
        0xe4, 0xe0,
        0x7b, 0xc0,
        0x1f, 0x00,
        0x04, 0x00,
    };
    static const lv_img_dsc_t gc_icon_dsc = {
        .header.w = 11,
        .header.h = STATUS_ICON_HEIGHT,
        .header.cf = LV_IMG_CF_INDEXED_1BIT,
        .data_size = sizeof(gc_icon),
        .data = gc_icon,
    };

    scr_main = ui_scr_create();
    lv_obj_add_event_cb(scr_main, evt_scr_main, LV_EVENT_ALL, NULL);
    main_capacity = ui_label_create_at(scr_main, 3, (MAIN_HEADER_HEIGHT - STATUS_ICON_HEIGHT) / 2, "");
    lv_obj_set_style_text_font(main_capacity, &status_font, 0);
    update_main_capacity();

    lv_obj_t *icon = lv_img_create(scr_main);
    lv_img_set_src(icon, &gc_icon_dsc);
    lv_obj_align(icon, LV_ALIGN_TOP_RIGHT, -2, (MAIN_HEADER_HEIGHT - STATUS_ICON_HEIGHT) / 2);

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
    lv_obj_set_style_text_font(g_progress_pct, &number_font, 0);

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

static void create_menu_screen(void) {
    /* Menu screen accessible by pressing the menu button at main */
    scr_menu = ui_scr_create();
    lv_obj_add_event_cb(scr_menu, evt_scr_menu, LV_EVENT_ALL, NULL);

    menu = ui_menu_create(scr_menu);
    lv_obj_add_flag(menu, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_size(menu, lv_disp_get_hor_res(NULL), lv_disp_get_ver_res(NULL) - 2);
    lv_obj_set_style_pad_bottom(ui_menu_get_main_header(menu), 3, 0);

    lv_obj_t *cont;


    /* display / auto off submenu */
    lv_obj_t *auto_off_page = ui_menu_subpage_create(menu, "Auto off");
    {
        auto_off_options[0].value = 0;
        auto_off_options[1].value = 5;
        auto_off_options[2].value = 15;
        auto_off_options[3].value = 30;
        auto_off_options[4].value = 60;
        auto_off_options[5].value = 120;

        for (size_t i = 0; i < ARRAY_SIZE(auto_off_options); i++) {
            uint8_t value = auto_off_options[i].value;

            cont = ui_menu_cont_create_nav(auto_off_page);
            auto_off_options[i].selection_lbl = ui_label_create_grow(cont, NULL);
            lv_obj_add_event_cb(cont, evt_set_display_timeout, LV_EVENT_CLICKED, (void *)(intptr_t)value);
        }
    }

    /* display / contrast submenu */
    lv_obj_t *contrast_page = ui_menu_subpage_create(menu, "Contrast");
    {
        char text[8];

        for (size_t i = 0; i < ARRAY_SIZE(contrast_options); i++) {
            uint8_t percentage = (i + 1) * 10;
            uint8_t value = (uint16_t)(255 * percentage) / 100;
            contrast_options[i].value = value;
            contrast_options[i].label_value = percentage;
            sprintf(text, " %hhu%%", percentage);

            cont = ui_menu_cont_create_nav(contrast_page);
            contrast_options[i].selection_lbl = ui_label_create_grow(cont, text);
            lv_obj_add_event_cb(cont, evt_set_display_contrast, LV_EVENT_CLICKED, (void *)(intptr_t)value);
        }
    }
    /* display / vcomh submenu */
    lv_obj_t *vcomh_page = ui_menu_subpage_create(menu, "VCOMH");
    {
        vcomh_options[0].value = 0x00;
        vcomh_options[1].value = 0x20;
        vcomh_options[2].value = 0x30;

        strcpy(vcomh_options[0].label_text, "00h");
        strcpy(vcomh_options[1].label_text, "20h");
        strcpy(vcomh_options[2].label_text, "30h");

        strcpy(vcomh_options[0].selection_text, "0.65 x VCC");
        strcpy(vcomh_options[1].selection_text, "0.77 x VCC");
        strcpy(vcomh_options[2].selection_text, "0.83 x VCC");

        for (size_t i = 0; i < ARRAY_SIZE(vcomh_options); i++) {
            cont = ui_menu_cont_create_nav(vcomh_page);
            vcomh_options[i].selection_lbl = ui_label_create_grow(cont, vcomh_options[i].label_text);
            lv_obj_add_event_cb(cont, evt_set_display_vcomh, LV_EVENT_CLICKED, (void *)(intptr_t)vcomh_options[i].value);
        }
    }

    lv_obj_t *dim_page = ui_menu_subpage_create(menu, "Dim after");
    {
        const uint8_t values[] = {0, 10, 20, 60};
        for (size_t i = 0; i < ARRAY_SIZE(dim_options); i++) {
            dim_options[i].value = values[i];
            cont = ui_menu_cont_create_nav(dim_page);
            dim_options[i].selection_lbl = ui_label_create_grow(cont, NULL);
            lv_obj_add_event_cb(cont, evt_set_display_dim, LV_EVENT_CLICKED, (void *)(intptr_t)values[i]);
        }
    }

    lv_obj_t *reset_splash_page = ui_menu_subpage_create(menu, "Reset Splash?");
    {
        cont = ui_menu_cont_create_nav(reset_splash_page);
        ui_label_create_grow(cont, "Cancel");
        lv_obj_add_event_cb(cont, evt_go_back, LV_EVENT_CLICKED, NULL);
        cont = ui_menu_cont_create_nav(reset_splash_page);
        ui_label_create_grow(cont, "Yes, reset");
        lv_obj_add_event_cb(cont, evt_reset_splash, LV_EVENT_CLICKED, NULL);
    }

    /* display config */
    lv_obj_t *display_page = ui_menu_subpage_create(menu, "Display");
    {
        cont = ui_menu_cont_create_nav(display_page);
        ui_label_create_grow(cont, "Auto off");
        auto_off_lbl = ui_label_create(cont, NULL);
        ui_menu_set_load_page_event(menu, cont, auto_off_page);
        ui_set_display_timeout(settings_get_display_timeout());

        cont = ui_menu_cont_create_nav(display_page);
        ui_label_create_grow(cont, "Dim after");
        dim_lbl = ui_label_create(cont, NULL);
        ui_menu_set_load_page_event(menu, cont, dim_page);
        ui_set_display_dim(settings_get_display_dim_timeout());

        cont = ui_menu_cont_create_nav(display_page);
        ui_label_create_grow(cont, "Contrast");
        contrast_lbl = ui_label_create(cont, NULL);
        ui_menu_set_load_page_event(menu, cont, contrast_page);
        ui_set_display_contrast(settings_get_display_contrast());

        cont = ui_menu_cont_create_nav(display_page);
        ui_label_create_grow(cont, "VCOMH");
        vcomh_lbl = ui_label_create(cont, NULL);
        ui_menu_set_load_page_event(menu, cont, vcomh_page);
        ui_set_display_vcomh(settings_get_display_vcomh());

        cont = ui_menu_cont_create_nav(display_page);
        ui_label_create_grow(cont, "Flip");
        lbl_scrn_flip = ui_label_create(cont, settings_get_display_flipped() ? "Yes" : "No");
        lv_obj_add_event_cb(cont, evt_screen_flip, LV_EVENT_CLICKED, NULL);

        cont = ui_menu_cont_create_nav(display_page);
        ui_label_create_grow(cont, "Install Splash");
        install_splash_lbl = ui_label_create(cont, "");
        lv_obj_add_event_cb(cont, evt_do_splash_install, LV_EVENT_CLICKED, NULL);

        cont = ui_menu_cont_create_nav(display_page);
        ui_label_create_grow(cont, "Reset Splash");
        reset_splash_lbl = ui_label_create(cont, ">");
        ui_menu_set_load_page_event(menu, cont, reset_splash_page);

        cont = ui_menu_cont_create_nav(display_page);
        ui_label_create_grow(cont, "Show Info");
        lbl_show_info = ui_label_create(cont, settings_get_show_info() ? "Yes" : "No");
        lv_obj_add_event_cb(cont, evt_show_info, LV_EVENT_CLICKED, NULL);
    }

    /* gc */
    lv_obj_t *gc_page = ui_menu_subpage_create(menu, "Card Settings");
    {
        /* cardsize submenu */
        lv_obj_t *cardsize_page = ui_menu_subpage_create(menu, "Default Size");
        {
            cardsize_options[0].value = 4;
            cardsize_options[1].value = 8;
            cardsize_options[2].value = 16;
            cardsize_options[3].value = 32;
            cardsize_options[4].value = 64;

            for (size_t i = 0; i < ARRAY_SIZE(cardsize_options); i++) {
                uint8_t value = cardsize_options[i].value;
                cont = ui_menu_cont_create_nav(cardsize_page);
                cardsize_options[i].selection_lbl = ui_label_create_grow(cont, "");
                lv_obj_add_event_cb(cont, evt_set_gc_cardsize, LV_EVENT_CLICKED, (void *)(intptr_t)value);
            }
            ui_set_cardsize();
        }

        cont = ui_menu_cont_create_nav(gc_page);
        lv_obj_set_style_pad_column(cont, 2, 0);
        ui_label_create_grow_scroll(cont, "Card Restore");
        lbl_gc_card_restore = ui_label_create(cont, settings_get_gc_card_restore() ? "Yes" : "No");
        lv_obj_add_event_cb(cont, evt_gc_card_restore, LV_EVENT_CLICKED, NULL);

        cont = ui_menu_cont_create_nav(gc_page);
        ui_label_create_grow_scroll(cont, "Game ID");
        lbl_gc_game_id = ui_label_create(cont, settings_get_gc_game_id() ? "Yes" : "No");
        lv_obj_add_event_cb(cont, evt_gc_gameid, LV_EVENT_CLICKED, NULL);

        {
            char text[16];
            unsigned blocks = card_blocks((uint32_t)settings_get_gc_cardsize() * 128u * 1024u);
            snprintf(text, sizeof(text), "%u Blocks", blocks);
            cont = ui_menu_cont_create_nav(gc_page);
            lv_obj_set_style_pad_column(cont, 2, 0);
            ui_label_create_grow(cont, "Size");
            lbl_gc_cardsize = ui_label_create(cont, text);
            ui_menu_set_load_page_event(menu, cont, cardsize_page);
        }

        cont = ui_menu_cont_create_nav(gc_page);
        ui_label_create_grow_scroll(cont, "Encoding");
        lbl_gc_encoding = ui_label_create(cont, settings_get_gc_encoding() ? "Japan" : "World");
        lv_obj_add_event_cb(cont, evt_gc_encoding, LV_EVENT_CLICKED, NULL);
    }

    /* Info submenu */
    lv_obj_t *info_page = ui_menu_subpage_create(menu, "Info");
    {
        sd_cid_t cid = sd_get_CID();
        char text[32];

        cont = ui_menu_cont_create_nav(info_page);
        ui_label_create_grow_scroll(cont, "Version");
        ui_label_create(cont, flippermce_version);

        cont = ui_menu_cont_create_nav(info_page);
        ui_label_create_grow_scroll(cont, "Commit");
        ui_label_create(cont, flippermce_commit);

        cont = ui_menu_cont_create_nav(info_page);
        ui_label_create_grow_scroll(cont, "Debug");
#ifdef DEBUG_USB_UART
        ui_label_create(cont, "Yes");
#else
        ui_label_create(cont, "No");
#endif

        snprintf(text, sizeof(text), "%04X", cid.mid);
        cont = ui_menu_cont_create_nav(info_page);
        ui_label_create_grow_scroll(cont, "SD MID");
        ui_label_create(cont, text);
        memset(text, 0, sizeof(text));

        snprintf(text, sizeof(text), "%02X%02X", cid.oid[0], cid.oid[1]);
        cont = ui_menu_cont_create_nav(info_page);
        ui_label_create_grow_scroll(cont, "SD OID");
        ui_label_create(cont, text);
        memset(text, 0, sizeof(text));

        snprintf(text, sizeof(text), "%02d/%04d",
            cid.mdt_month, 2000 + ((cid.mdt_year_high << 4) | cid.mdt_year_low));
        cont = ui_menu_cont_create_nav(info_page);
        ui_label_create_grow_scroll(cont, "SD Date");
        ui_label_create(cont, text);
    }

    /* Main menu */
    main_page = ui_menu_subpage_create(menu, "Main Menu");
    {
        cont = ui_menu_cont_create_nav(main_page);
        ui_label_create_grow(cont, "Tap action");
        tap_lbl = ui_label_create(cont, settings_get_tap_switches_card() ? "Card" : "Chan");
        lv_obj_add_event_cb(cont, evt_tap_action, LV_EVENT_CLICKED, NULL);

        cont = ui_menu_cont_create_nav(main_page);
        ui_label_create_grow(cont, "Card Settings");
        ui_label_create(cont, ">");
        ui_menu_set_load_page_event(menu, cont, gc_page);

        cont = ui_menu_cont_create_nav(main_page);
        ui_label_create_grow(cont, "Display");
        ui_label_create(cont, ">");
        ui_menu_set_load_page_event(menu, cont, display_page);

#if FLIPPERMCE_USB_MSC
        cont = ui_menu_cont_create_nav(main_page);
        ui_label_create_grow(cont, "USB Storage");
        usb_storage_lbl = ui_label_create(cont, "");
        lv_obj_add_event_cb(cont, evt_usb_storage, LV_EVENT_CLICKED, NULL);
#endif

        cont = ui_menu_cont_create_nav(main_page);
        ui_label_create_grow_scroll(cont, "Info");
        ui_label_create(cont, ">");
        ui_menu_set_load_page_event(menu, cont, info_page);
    }

    ui_menu_set_page(menu, main_page);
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
}

static void create_sd_mode(void) {
        // Create the splash screen object
    scr_sd_mode = ui_scr_create();

    // Create an lv_img_dsc_t for the buffer
    static const lv_img_dsc_t splash_img_dsc = {
        .header.always_zero = 0,
        .header.w = 128,
        .header.h = 64,
        .data_size =  sizeof(sd_mode_image),
        .header.cf = LV_IMG_CF_INDEXED_1BIT,
        .data = sd_mode_image,
    };

    // Add the image to the splash screen
    lv_obj_t *img = lv_img_create(scr_sd_mode);
    lv_img_set_src(img, &splash_img_dsc);

    lv_obj_center(img);

    // Add event for manually returning to normal ops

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
    create_menu_screen();
    create_cardswitch_screen();
    create_splash();
    create_sd_mode();

    /* start at the splash screen */
    ui_goto_screen(scr_splash);
    ui_state = UI_STATE_SPLASH;
}

static void update_activity(void) {
    static uint64_t last_update = 0U;
    static bool write_occured = false;
    static bool visible = false;
    uint64_t time = time_us_64();

    write_occured |= (gc_mc_data_interface_write_occured());

    if ((time - last_update) > 200 * 1000) {
        // TODO: Causes a 31ms delay that causes issues with mmce fs
        if (write_occured) {
            input_flush();
            if (!visible) {
                lv_obj_clear_flag(g_write_indicator, LV_OBJ_FLAG_HIDDEN);
                visible = true;
            }
            last_update = time;
        } else if (visible) {
            lv_obj_add_flag(g_write_indicator, LV_OBJ_FLAG_HIDDEN);
            last_update = time;
            visible = false;
        }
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

        create_ui();
        splash_init();
        time_screen = time_us_64();

        refresh_gui = false;
        ui_state = UI_STATE_SPLASH;
    }
}

void gui_request_refresh(void) {
    refresh_gui = true;
    oled_update_last_action_time();
}


void gui_do_gc_card_switch(void) {
    current_progress = 0;
    displayed_progress = -1;

    update_bar();

    oled_update_last_action_time();

    gc_cardman_set_progress_cb(reload_card_cb);

    if (time_us_64() > GUI_SCREEN_IMAGE_TIMEOUT_US) {
        ui_state = UI_STATE_SWITCHING;
    }
}

void gui_activate_sd_mode(void) {
    ui_state = UI_STATE_SD_MODE;
}

#if FLIPPERMCE_USB_MSC
void gui_activate_usb_storage(void) {
    lv_label_set_text(usb_storage_lbl, "");
    input_flush();
    lv_obj_add_flag(g_navbar, LV_OBJ_FLAG_HIDDEN);
    splash_load_usb();
    lv_obj_invalidate(scr_splash);
    ui_state = UI_STATE_USB_STORAGE;
}

void gui_usb_storage_denied(void) {
    lv_label_set_text(usb_storage_lbl, "Busy");
}

void gui_usb_storage_error(void) {
    lv_label_set_text_static(g_progress_heading, "SD Error");
    lv_obj_add_flag(g_progress_pct, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_progress_track, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(g_progress_bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_y(g_progress_text, 24);
    lv_label_set_long_mode(g_progress_text, LV_LABEL_LONG_WRAP);
    lv_label_set_text_static(g_progress_text, "SD remount failed");
    ui_state = UI_STATE_USB_ERROR;
}

void gui_leave_usb_storage(void) {
    lv_label_set_text(usb_storage_lbl, "");
    lv_label_set_text_static(g_progress_heading, "Loading card");
    lv_obj_clear_flag(g_progress_pct, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g_progress_track, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(g_progress_bar, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_y(g_progress_text, 51);
    lv_label_set_long_mode(g_progress_text, LV_LABEL_LONG_CLIP);
    gui_do_gc_card_switch();
    gui_request_refresh();
    ui_state = UI_STATE_SWITCHING;
}
#endif


static void gui_update_state() {
    static uint32_t prev_state = UI_STATE_SPLASH;
    if (prev_state != ui_state) {
        switch (ui_state) {
            case UI_STATE_SPLASH:
            case UI_STATE_GAME_IMG:
#if FLIPPERMCE_USB_MSC
            case UI_STATE_USB_STORAGE:
#endif
                ui_goto_screen(scr_splash);
                break;
            case UI_STATE_MAIN:
                ui_goto_screen(scr_main);
                break;
            case UI_STATE_SWITCHING:
#if FLIPPERMCE_USB_MSC
            case UI_STATE_USB_ERROR:
#endif
                ui_goto_screen(scr_card_switch);
                break;
            case UI_STATE_MENU:
                ui_goto_screen(scr_menu);
                break;
            case UI_STATE_SD_MODE:
                ui_goto_screen(scr_sd_mode);
                break;
            default:
                break;
        }
        prev_state = ui_state;
    }
}

void gui_task(void) {
#if FLIPPERMCE_USB_MSC
    if (ui_state == UI_STATE_USB_STORAGE || ui_state == UI_STATE_USB_ERROR) {
        gui_update_state();
        oled_update_last_action_time();
        gui_tick();
        return;
    }
#endif
    input_update_display(g_navbar);

    char card_name[127];
    const char *folder_name = NULL;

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
                case GC_CM_STATE_GAMEID: lv_label_set_text(scr_main_idx_lbl, folder_name); break;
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
            if (!card_name[0] || cardman_state == GC_CM_STATE_NAMED) {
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
    }

    gui_tick();
}
