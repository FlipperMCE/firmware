#include "gui_menu.h"
#if USBGECKO_FTDI
#include "usb_ftdi.h"
#endif

#include <stdio.h>

#include "gc/gc_cardman.h"
#include "gc/mmceman/gc_mmceman.h"
#include "input.h"
#include "oled.h"
#include "sd.h"
#include "device_mode.h"
#include "settings.h"
#include "splash.h"
#include "ui_menu.h"
#include "version/version.h"

#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))

static lv_obj_t *menu, *main_page, *menu_screen, *option_page;
static lv_obj_t *lbl_gc_cardsize;
static lv_obj_t *auto_off_lbl, *dim_lbl, *contrast_lbl;
static lv_obj_t *reset_splash_lbl;
static lv_obj_t *mode_lbl;
/* Memory card only rows, hidden in SDGecko Mode */
static lv_obj_t *tap_row, *card_settings_row, *usb_storage_row;
static lv_obj_t *usb_storage_lbl;

static struct {
    uint8_t value;
    lv_obj_t *selection_lbl;
} dim_options[] = {{.value = 0}, {.value = 10}, {.value = 20}, {.value = 60}};

static struct {
    uint8_t value;
    lv_obj_t *selection_lbl;
} auto_off_options[] = {
    {.value = 0}, {.value = 5}, {.value = 15}, {.value = 30}, {.value = 60}, {.value = 120},
};

static struct {
    uint8_t value;
    lv_obj_t *selection_lbl;
} cardsize_options[] = {
    {.value = 4}, {.value = 8}, {.value = 16}, {.value = 32}, {.value = 64},
};

static struct {
    uint8_t value;
    uint8_t label_value;
    lv_obj_t *selection_lbl;
} contrast_options[10];

#ifdef DEBUG_USB_UART
static lv_obj_t *vcomh_lbl;
static struct {
    uint8_t value;
    const char *label_text;
    const char *selection_text;
    lv_obj_t *selection_lbl;
} vcomh_options[] = {
    {.value = 0x00, .label_text = "00h", .selection_text = "0.65 x VCC"},
    {.value = 0x20, .label_text = "20h", .selection_text = "0.77 x VCC"},
    {.value = 0x30, .label_text = "30h", .selection_text = "0.83 x VCC"},
};
#endif

static void evt_menu_page(lv_event_t *event);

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

/* Keep the caption fixed and scroll the value while its row has focus. */
static void create_info_row(lv_obj_t *page, const char *title, const char *value) {
    lv_obj_t *row = ui_menu_cont_create_nav(page);
    ui_label_create(row, title);
    lv_obj_t *label = ui_label_create_grow(row, value);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_RIGHT, 0);
    ui_make_scrollable(row, label);
}

static unsigned default_card_blocks(uint8_t size_mbit) {
    return gc_cardman_size_to_blocks((uint32_t)size_mbit * 128u * 1024u);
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

static uint8_t contrast_value(size_t index) {
    return (uint8_t)(255 * (index + 1) / ARRAY_SIZE(contrast_options));
}

static void update_contrast_summary(uint8_t value) {
    for (size_t i = 0; i < ARRAY_SIZE(contrast_options); i++) {
        if (contrast_value(i) == value) {
            lv_label_set_text_fmt(contrast_lbl, "%u%%", (unsigned)(i + 1) * 10);
            break;
        }
    }
}

static void ui_set_display_contrast(uint8_t display_contrast) {
    char text[8];
    update_contrast_summary(display_contrast);

    for (size_t i = 0; i < ARRAY_SIZE(contrast_options); i++) {
        if (contrast_options[i].value == display_contrast) {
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
        unsigned blocks = default_card_blocks(value);
        char text[16] = {};
        bool selected = settings_get_gc_cardsize() == value;
        snprintf(text, sizeof(text), "%c %u Blocks", selected ? '>' : ' ', blocks);
        lv_label_set_text(cardsize_options[i].selection_lbl, text);
        if (selected)
            ui_menu_focus_on_open(lv_obj_get_parent(cardsize_options[i].selection_lbl));
    }
}

#ifdef DEBUG_USB_UART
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
#endif

static void evt_menu_page(lv_event_t *event) {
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

/* A setting with two values; holding right on its row flips it */
typedef struct {
    bool (*get)(void);
    void (*set)(bool value);
    const char *on, *off;
    lv_obj_t *label;
} toggle_t;

static void evt_toggle(lv_event_t *event) {
    toggle_t *toggle = event->user_data;
    bool value = !toggle->get();
    toggle->set(value);
    lv_label_set_text(toggle->label, value ? toggle->on : toggle->off);
    lv_event_stop_bubbling(event);
}

/* The value label at the end of the row, and the row's click */
static void toggle_attach(lv_obj_t *row, toggle_t *toggle) {
    toggle->label = ui_label_create(row, toggle->get() ? toggle->on : toggle->off);
    lv_obj_add_event_cb(row, evt_toggle, LV_EVENT_CLICKED, toggle);
}

static void set_display_flipped(bool flipped) {
    settings_set_display_flipped(flipped);
    oled_flip(flipped);
    input_flip();
}

static toggle_t flip_toggle = {settings_get_display_flipped, set_display_flipped, "Yes", "No"};
static toggle_t card_restore_toggle = {settings_get_gc_card_restore, settings_set_gc_card_restore, "Yes", "No"};
static toggle_t game_id_toggle = {settings_get_gc_game_id, settings_set_gc_game_id, "Yes", "No"};
static toggle_t encoding_toggle = {settings_get_gc_encoding, settings_set_gc_encoding, "Japan", "World"};
static toggle_t tap_toggle = {settings_get_tap_switches_card, settings_set_tap_switches_card, "Card", "Chan"};

static void evt_reset_splash(lv_event_t *event) {
    const char *status = "Busy";
    if (gc_mmceman_storage_idle())
        status = splash_reset_default() ? "Done" : "Failed";
    lv_label_set_text(reset_splash_lbl, status);
    ui_menu_go_back(menu);
    lv_event_stop_bubbling(event);
}

static void evt_set_gc_cardsize(lv_event_t *event) {
    uint8_t cardsize = (uint8_t)(intptr_t)event->user_data;
    unsigned blocks = default_card_blocks(cardsize);

    settings_set_gc_cardsize(cardsize);
    char text[16];
    snprintf(text, sizeof(text), "%u Blocks", blocks);
    lv_label_set_text(lbl_gc_cardsize, text);
    ui_set_cardsize();
    ui_menu_go_back(menu);
}

static void evt_usb_storage(lv_event_t *event) {
    lv_label_set_text(usb_storage_lbl, device_mode_request(DEVICE_MODE_USB_STORAGE) ? "Wait" : "Busy");
    lv_event_stop_bubbling(event);
}

static void evt_switch_mode(lv_event_t *event) {
    const device_mode_t target = (device_mode_t)(intptr_t)event->user_data;
    ui_menu_set_page(menu, NULL);
    ui_menu_set_page(menu, main_page);
    if (target != device_mode_get() && !device_mode_request(target))
        lv_label_set_text(mode_lbl, "Busy");
    lv_event_stop_bubbling(event);
}

static void set_row_visible(lv_obj_t *row, bool visible) {
    if (!row)
        return;
    if (visible) {
        lv_obj_clear_flag(row, LV_OBJ_FLAG_HIDDEN);
        if (!lv_obj_get_group(row))
            lv_group_add_obj(lv_group_get_default(), row);
    } else {
        lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
        lv_group_remove_obj(row);
    }
}

static const char *mode_name(device_mode_t mode) {
    switch (mode) {
        case DEVICE_MODE_SDGECKO: return "SD Gecko";
        case DEVICE_MODE_USBGECKO: return "USB Gecko";
        case DEVICE_MODE_USBGECKO_FTDI: return "USB FTDI";
        default: return "Card";
    }
}

void gui_menu_set_mode(device_mode_t mode) {
    const bool card = !device_mode_is_gecko(mode);
    lv_label_set_text(mode_lbl, mode_name(mode));
    set_row_visible(tap_row, card);
    set_row_visible(card_settings_row, card);
    set_row_visible(usb_storage_row, card);
}

/* Confirmation before a gecko mode stops the card emulation */
static lv_obj_t *create_mode_warning(const char *title, const char *const *lines, unsigned count,
                                     device_mode_t target) {
    lv_obj_t *page = ui_menu_subpage_create(menu, title);
    lv_obj_t *cont;
    for (unsigned i = 0; i < count; ++i) {
        cont = ui_menu_cont_create(page);
        ui_label_create(cont, lines[i]);
    }
    cont = ui_menu_cont_create_nav(page);
    ui_label_create_grow(cont, "Switch");
    lv_obj_add_event_cb(cont, evt_switch_mode, LV_EVENT_CLICKED, (void *)(intptr_t)target);
    cont = ui_menu_cont_create_nav(page);
    ui_label_create_grow(cont, "Back");
    lv_obj_add_event_cb(cont, evt_go_back, LV_EVENT_CLICKED, NULL);
    return page;
}

static void evt_set_display_dim(lv_event_t *event) {
    uint8_t timeout = (uint8_t)(intptr_t)event->user_data;
    settings_set_display_dim_timeout(timeout);
    ui_set_display_dim(timeout);
    ui_menu_go_back(menu);
}

static void evt_set_display_timeout(lv_event_t *event) {
    uint8_t display_timeout = (uint8_t)(intptr_t)event->user_data;
    settings_set_display_timeout(display_timeout);
    ui_set_display_timeout(display_timeout);
    ui_menu_go_back(menu);
}

static void evt_set_display_contrast(lv_event_t *event) {
    uint8_t display_contrast = (uint8_t)(intptr_t)event->user_data;
    settings_set_display_contrast(display_contrast);
    oled_set_contrast(display_contrast);
    ui_set_display_contrast(display_contrast);
}

#ifdef DEBUG_USB_UART
static void evt_set_display_vcomh(lv_event_t *event) {
    uint8_t display_vcomh = (uint8_t)(intptr_t)event->user_data;
    settings_set_display_vcomh(display_vcomh);
    oled_set_vcomh(display_vcomh);
    ui_set_display_vcomh(display_vcomh);
}
#endif

typedef struct {
    lv_obj_t *page;
    void (*build)(lv_obj_t *page);
} option_menu_t;

static void build_auto_off(lv_obj_t *page) {
    for (size_t i = 0; i < ARRAY_SIZE(auto_off_options); i++) {
        uint8_t value = auto_off_options[i].value;

        lv_obj_t *cont = ui_menu_cont_create_nav(page);
        auto_off_options[i].selection_lbl = ui_label_create_grow(cont, NULL);
        lv_obj_add_event_cb(cont, evt_set_display_timeout, LV_EVENT_CLICKED, (void *)(intptr_t)value);
    }
    ui_set_display_timeout(settings_get_display_timeout());
}

static option_menu_t auto_off_menu = {.build = build_auto_off};

static void build_contrast(lv_obj_t *page) {
    for (size_t i = 0; i < ARRAY_SIZE(contrast_options); i++) {
        uint8_t percentage = (i + 1) * 10;
        uint8_t value = contrast_value(i);
        contrast_options[i].value = value;
        contrast_options[i].label_value = percentage;

        lv_obj_t *cont = ui_menu_cont_create_nav(page);
        contrast_options[i].selection_lbl = ui_label_create_grow(cont, NULL);
        lv_obj_add_event_cb(cont, evt_set_display_contrast, LV_EVENT_CLICKED, (void *)(intptr_t)value);
    }
    ui_set_display_contrast(settings_get_display_contrast());
}

static option_menu_t contrast_menu = {.build = build_contrast};

#ifdef DEBUG_USB_UART
static void build_vcomh(lv_obj_t *page) {
    for (size_t i = 0; i < ARRAY_SIZE(vcomh_options); i++) {
        lv_obj_t *cont = ui_menu_cont_create_nav(page);
        vcomh_options[i].selection_lbl = ui_label_create_grow(cont, vcomh_options[i].label_text);
        lv_obj_add_event_cb(cont, evt_set_display_vcomh, LV_EVENT_CLICKED, (void *)(intptr_t)vcomh_options[i].value);
    }
    ui_set_display_vcomh(settings_get_display_vcomh());
}

static option_menu_t vcomh_menu = {.build = build_vcomh};
#endif

static void build_dim(lv_obj_t *page) {
    for (size_t i = 0; i < ARRAY_SIZE(dim_options); i++) {
        lv_obj_t *cont = ui_menu_cont_create_nav(page);
        dim_options[i].selection_lbl = ui_label_create_grow(cont, NULL);
        lv_obj_add_event_cb(cont, evt_set_display_dim, LV_EVENT_CLICKED, (void *)(intptr_t)dim_options[i].value);
    }
    ui_set_display_dim(settings_get_display_dim_timeout());
}

static option_menu_t dim_menu = {.build = build_dim};

static void build_cardsize(lv_obj_t *page) {
    for (size_t i = 0; i < ARRAY_SIZE(cardsize_options); i++) {
        uint8_t value = cardsize_options[i].value;
        lv_obj_t *cont = ui_menu_cont_create_nav(page);
        cardsize_options[i].selection_lbl = ui_label_create_grow(cont, "");
        lv_obj_add_event_cb(cont, evt_set_gc_cardsize, LV_EVENT_CLICKED, (void *)(intptr_t)value);
    }
    ui_set_cardsize();
}

static option_menu_t cardsize_menu = {.build = build_cardsize};

void gui_menu_collect(void) {
    /* The current LVGL event can still refer to an outgoing row. */
    if (option_page && (lv_scr_act() != menu_screen || ui_menu_get_cur_main_page(menu) != option_page)) {
        lv_obj_clean(option_page);
        ((ui_menu_page_t *)option_page)->selected_item = 0;
        option_page = NULL;
    }
}

static void prepare_option_page(lv_event_t *event) {
    const option_menu_t *option = lv_event_get_user_data(event);
    if (option_page == option->page)
        return;

    gui_menu_collect();
    option_page = option->page;
    option->build(option_page);
}

static void link_option_page(lv_obj_t *row, option_menu_t *option, const char *title) {
    option->page = ui_menu_subpage_create(menu, title);
    lv_obj_add_event_cb(row, prepare_option_page, LV_EVENT_CLICKED, option);
    ui_menu_set_load_page_event(menu, row, option->page);
}

void gui_menu_create(lv_obj_t *screen) {
    menu_screen = screen;
    menu = ui_menu_create(screen);
    lv_obj_add_flag(menu, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_size(menu, lv_disp_get_hor_res(NULL), lv_disp_get_ver_res(NULL) - 2);
    lv_obj_set_style_pad_bottom(ui_menu_get_main_header(menu), 3, 0);

    lv_obj_t *cont;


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
        link_option_page(cont, &auto_off_menu, "Auto off");
        uint8_t timeout = settings_get_display_timeout();
        if (timeout)
            lv_label_set_text_fmt(auto_off_lbl, "%us", timeout);
        else
            lv_label_set_text_static(auto_off_lbl, "Off");

        cont = ui_menu_cont_create_nav(display_page);
        ui_label_create_grow(cont, "Dim after");
        dim_lbl = ui_label_create(cont, NULL);
        link_option_page(cont, &dim_menu, "Dim after");
        uint8_t dim = settings_get_display_dim_timeout();
        if (dim)
            lv_label_set_text_fmt(dim_lbl, "%us", dim);
        else
            lv_label_set_text_static(dim_lbl, "Off");

        cont = ui_menu_cont_create_nav(display_page);
        ui_label_create_grow(cont, "Contrast");
        contrast_lbl = ui_label_create(cont, NULL);
        link_option_page(cont, &contrast_menu, "Contrast");
        update_contrast_summary(settings_get_display_contrast());

#ifdef DEBUG_USB_UART
        cont = ui_menu_cont_create_nav(display_page);
        ui_label_create_grow(cont, "VCOMH");
        vcomh_lbl = ui_label_create(cont, NULL);
        link_option_page(cont, &vcomh_menu, "VCOMH");
        lv_label_set_text_fmt(vcomh_lbl, "%02Xh", settings_get_display_vcomh());
#endif

        cont = ui_menu_cont_create_nav(display_page);
        ui_label_create_grow(cont, "Flip");
        toggle_attach(cont, &flip_toggle);

        cont = ui_menu_cont_create_nav(display_page);
        ui_label_create_grow(cont, "Reset Splash");
        reset_splash_lbl = ui_label_create(cont, ">");
        ui_menu_set_load_page_event(menu, cont, reset_splash_page);
    }

    /* gc */
    lv_obj_t *gc_page = ui_menu_subpage_create(menu, "Card Settings");
    {
        cont = ui_menu_cont_create_nav(gc_page);
        lv_obj_set_style_pad_column(cont, 2, 0);
        ui_label_create_grow_scroll(cont, "Card Restore");
        toggle_attach(cont, &card_restore_toggle);

        cont = ui_menu_cont_create_nav(gc_page);
        ui_label_create_grow_scroll(cont, "Game ID");
        toggle_attach(cont, &game_id_toggle);

        {
            char text[16];
            unsigned blocks = default_card_blocks(settings_get_gc_cardsize());
            snprintf(text, sizeof(text), "%u Blocks", blocks);
            cont = ui_menu_cont_create_nav(gc_page);
            lv_obj_set_style_pad_column(cont, 2, 0);
            ui_label_create_grow(cont, "Size");
            lbl_gc_cardsize = ui_label_create(cont, text);
            link_option_page(cont, &cardsize_menu, "Default Size");
        }

        cont = ui_menu_cont_create_nav(gc_page);
        ui_label_create_grow_scroll(cont, "Encoding");
        toggle_attach(cont, &encoding_toggle);
    }

    /* Info submenu */
    lv_obj_t *info_page = ui_menu_subpage_create(menu, "Info");
    {
        sd_cid_t cid = sd_get_CID();
        char text[32];

        create_info_row(info_page, "Version", flippermce_version);
        create_info_row(info_page, "Commit", flippermce_commit);
#ifdef DEBUG_USB_UART
        create_info_row(info_page, "Debug", "Yes");
#else
        create_info_row(info_page, "Debug", "No");
#endif
        snprintf(text, sizeof(text), "%04X", cid.mid);
        create_info_row(info_page, "SD MID", text);

        snprintf(text, sizeof(text), "%02X%02X", cid.oid[0], cid.oid[1]);
        create_info_row(info_page, "SD OID", text);

        snprintf(text, sizeof(text), "%02d/%04d",
            cid.mdt_month, 2000 + ((cid.mdt_year_high << 4) | cid.mdt_year_low));
        create_info_row(info_page, "SD Date", text);
    }

    /* Mode: memory card, SD Gecko or USB Gecko */
    static const char *const sdgecko_lines[] = {"Raw microSD for", "the GameCube.", "Card emulation", "stops."};
    static const char *const usbgecko_lines[] = {"GameCube data", "over USB.", "Card emulation", "stops."};
    lv_obj_t *sdgecko_warn_page = create_mode_warning("SD Gecko?", sdgecko_lines, ARRAY_SIZE(sdgecko_lines),
                                                      DEVICE_MODE_SDGECKO);
    lv_obj_t *usbgecko_warn_page = create_mode_warning("USB Gecko?", usbgecko_lines, ARRAY_SIZE(usbgecko_lines),
                                                       DEVICE_MODE_USBGECKO);
    lv_obj_t *mode_page = ui_menu_subpage_create(menu, "Mode");
    {
        cont = ui_menu_cont_create_nav(mode_page);
        ui_label_create_grow(cont, "Memory Card");
        lv_obj_add_event_cb(cont, evt_switch_mode, LV_EVENT_CLICKED, (void *)(intptr_t)DEVICE_MODE_MC);
        cont = ui_menu_cont_create_nav(mode_page);
        ui_label_create_grow(cont, "SD Gecko");
        ui_menu_set_load_page_event(menu, cont, sdgecko_warn_page);
        cont = ui_menu_cont_create_nav(mode_page);
        ui_label_create_grow(cont, "USB Gecko");
        ui_menu_set_load_page_event(menu, cont, usbgecko_warn_page);
#if USBGECKO_FTDI
        /* Only with the user's descriptor file (usb_ftdi.h) */
        if (usb_ftdi_available()) {
            static const char *const ftdi_lines[] = {"USB Gecko as", "FTDI device.", "Card emulation", "stops."};
            lv_obj_t *ftdi_warn_page = create_mode_warning("USB FTDI?", ftdi_lines, ARRAY_SIZE(ftdi_lines),
                                                           DEVICE_MODE_USBGECKO_FTDI);
            cont = ui_menu_cont_create_nav(mode_page);
            ui_label_create_grow(cont, "USB Gecko FTDI");
            ui_menu_set_load_page_event(menu, cont, ftdi_warn_page);
        }
#endif
    }

    /* Main menu */
    main_page = ui_menu_subpage_create(menu, "Main Menu");
    {
        cont = ui_menu_cont_create_nav(main_page);
        ui_label_create_grow(cont, "Mode");
        mode_lbl = ui_label_create(cont, mode_name(settings_get_start_mode()));
        ui_menu_set_load_page_event(menu, cont, mode_page);

        tap_row = cont = ui_menu_cont_create_nav(main_page);
        ui_label_create_grow(cont, "Tap action");
        toggle_attach(cont, &tap_toggle);

        card_settings_row = cont = ui_menu_cont_create_nav(main_page);
        ui_label_create_grow(cont, "Card Settings");
        ui_label_create(cont, ">");
        ui_menu_set_load_page_event(menu, cont, gc_page);

        cont = ui_menu_cont_create_nav(main_page);
        ui_label_create_grow(cont, "Display");
        ui_label_create(cont, ">");
        ui_menu_set_load_page_event(menu, cont, display_page);

        usb_storage_row = cont = ui_menu_cont_create_nav(main_page);
        ui_label_create_grow_scroll(cont, "USB Storage");
        usb_storage_lbl = ui_label_create(cont, "");
        lv_obj_add_event_cb(cont, evt_usb_storage, LV_EVENT_CLICKED, NULL);

        cont = ui_menu_cont_create_nav(main_page);
        ui_label_create_grow_scroll(cont, "Info");
        ui_label_create(cont, ">");
        ui_menu_set_load_page_event(menu, cont, info_page);
    }

    ui_menu_set_page(menu, main_page);
}

void gui_menu_reset(void) {
    ui_menu_set_page(menu, NULL);
    ui_menu_set_page(menu, main_page);
    lv_group_focus_obj(lv_obj_get_child(main_page, 0));
}

void gui_menu_set_usb_status(const char *status) {
    lv_label_set_text(usb_storage_lbl, status);
}
