#include "gui_menu.h"

#include <stdio.h>
#include <string.h>

#include "gc/gc_cardman.h"
#include "gc/mmceman/gc_mmceman.h"
#include "input.h"
#include "oled.h"
#include "sd.h"
#include "settings.h"
#include "splash.h"
#include "ui_menu.h"
#include "version/version.h"

#if FLIPPERMCE_USB_MSC
#include "usb_mass.h"
#endif

#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))

static lv_obj_t *menu, *main_page;
static lv_obj_t *lbl_gc_card_restore, *lbl_gc_encoding, *lbl_gc_cardsize, *lbl_gc_game_id;
static lv_obj_t *auto_off_lbl, *dim_lbl, *contrast_lbl, *vcomh_lbl, *lbl_scrn_flip, *tap_lbl;
static lv_obj_t *reset_splash_lbl;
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
        unsigned blocks = default_card_blocks(value);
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

static void evt_screen_flip(lv_event_t *event) {
    bool current = settings_get_display_flipped();
    settings_set_display_flipped(!current);
    oled_flip(!current);
    input_flip();
    lv_label_set_text(lbl_scrn_flip, !current ? "Yes" : "No");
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
    unsigned blocks = default_card_blocks(cardsize);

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
    uint8_t display_timeout = (uint8_t)(intptr_t)event->user_data;
    settings_set_display_timeout(display_timeout);
    ui_set_display_timeout(display_timeout);
}

static void evt_set_display_contrast(lv_event_t *event) {
    uint8_t display_contrast = (uint8_t)(intptr_t)event->user_data;
    settings_set_display_contrast(display_contrast);
    oled_set_contrast(display_contrast);
    ui_set_display_contrast(display_contrast);
}

static void evt_set_display_vcomh(lv_event_t *event) {
    uint8_t display_vcomh = (uint8_t)(intptr_t)event->user_data;
    settings_set_display_vcomh(display_vcomh);
    oled_set_vcomh(display_vcomh);
    ui_set_display_vcomh(display_vcomh);
}

void gui_menu_create(lv_obj_t *screen) {
    menu = ui_menu_create(screen);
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
        ui_label_create_grow(cont, "Reset Splash");
        reset_splash_lbl = ui_label_create(cont, ">");
        ui_menu_set_load_page_event(menu, cont, reset_splash_page);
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
            unsigned blocks = default_card_blocks(settings_get_gc_cardsize());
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

void gui_menu_reset(void) {
    ui_menu_set_page(menu, NULL);
    ui_menu_set_page(menu, main_page);
    lv_group_focus_obj(lv_obj_get_child(main_page, 0));
}

#if FLIPPERMCE_USB_MSC
void gui_menu_set_usb_status(const char *status) {
    lv_label_set_text(usb_storage_lbl, status);
}
#endif
