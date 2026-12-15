#include "gui_splash_screen.h"

#include <string.h>

#include "gui_assets.h"
#include "gui_widgets.h"
#include "splash.h"
#include "version.h"

lv_obj_t *gui_splash_scr;

static lv_obj_t *version;

/* Tiny text on a background box so it stays readable over any splash image. */
static void tag_create(lv_obj_t *parent, const char *text, lv_align_t align) {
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

void gui_splash_screen_create(lv_event_cb_t evt) {
    gui_splash_scr = ui_scr_create();

    /* The image buffer splash.c fills */
    static const lv_img_dsc_t splash_img_dsc = {
        .header.always_zero = 0,
        .header.w = 128,
        .header.h = 64,
        .data_size = sizeof(splash_img),
        .header.cf = LV_IMG_CF_INDEXED_1BIT,
        .data = splash_img,
    };
    lv_obj_t *img = lv_img_create(gui_splash_scr);
    lv_img_set_src(img, &splash_img_dsc);
    lv_obj_center(img);

    lv_obj_add_event_cb(gui_splash_scr, evt, LV_EVENT_ALL, NULL);

    /* Build info drawn over the boot splash only: the version in the bottom right
     * ("nightly" for builds without a release tag; left out on a custom splash
     * image) and a "D" in the bottom left for debug builds. */
    version = lv_obj_create(gui_splash_scr);
    lv_obj_remove_style_all(version);
    lv_obj_set_size(version, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(version, LV_OBJ_FLAG_SCROLLABLE);

    if (!custom_boot_splash_available)
        tag_create(version, strcmp(flippermce_version, "None") == 0 ? "nightly" : flippermce_version,
                   LV_ALIGN_BOTTOM_RIGHT);
#ifdef DEBUG_USB_UART
    tag_create(version, "D", LV_ALIGN_BOTTOM_LEFT);
#endif
}

void gui_splash_screen_remove_version(void) {
    if (version) {
        lv_obj_del(version);
        version = NULL;
    }
}
