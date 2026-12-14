#include "gui_assets.h"

#include <stddef.h>
#include <stdint.h>

/* Fonts and icons of the GUI, drawn for the 128x64 OLED */

#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))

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

const lv_font_t gui_number_font = {
    .get_glyph_dsc = number_metrics,
    .get_glyph_bitmap = number_bitmap,
    .line_height = 16,
    .fallback = LV_FONT_DEFAULT,
};

/* Each glyph is GUI_STATUS_ICON_HEIGHT rows of `width` packed bits, top-left pixel in bit 7. */
static const struct {
    uint8_t width;
    uint8_t bitmap[17];
} card_status_glyphs[] = {
    /* memory card */
    {11, {0xff, 0xff, 0xfe, 0x00, 0xdf, 0xdb, 0xfb, 0x7f, 0x6f, 0xed, 0xfd, 0xbf, 0xb0, 0x07, 0xff, 0xbf, 0xe0}},
    {10, {0xff, 0xff, 0xff, 0x3f, 0xcf, 0xf3, 0xfc, 0xff, 0x3f, 0xff, 0xf3, 0xfc, 0xff, 0xfd, 0xfe}},
    {10, {0x7f, 0xbf, 0xfd, 0xef, 0x7b, 0xde, 0xf7, 0xbd, 0x2f, 0x4b, 0xcc, 0xf7, 0xbf, 0xfd, 0xfe}},
    {10, {0x7f, 0xbf, 0xff, 0x0f, 0xf7, 0xfd, 0xff, 0x7f, 0xdf, 0x77, 0xdd, 0xf8, 0xff, 0xfd, 0xfe}},
    {10, {0xfe, 0x2a, 0xca, 0xba, 0xaf, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xfd, 0xfe}},
};

static const uint8_t *status_bitmap(const lv_font_t *font, uint32_t c) {
    (void)font;
    if (c < 0xe000 || c >= 0xe000 + ARRAY_SIZE(card_status_glyphs))
        return NULL;
    return card_status_glyphs[c - 0xe000].bitmap;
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
    uint8_t width = card_status_glyphs[c - 0xe000].width;
    *dsc = (lv_font_glyph_dsc_t){.adv_w = width + 3, .box_w = width, .box_h = GUI_STATUS_ICON_HEIGHT, .ofs_y = -2, .bpp = 1};
    return true;
}

const lv_font_t gui_status_font = {
    .get_glyph_dsc = status_metrics,
    .get_glyph_bitmap = status_bitmap,
    .line_height = GUI_STATUS_ICON_HEIGHT,
    .base_line = 2,
    .fallback = LV_FONT_DEFAULT,
};

/* 3x5 pixel font for the boot splash version string. Lowercase letters render as
 * capitals; each glyph is 15 packed bits, top-left pixel in bit 7 of the first byte. */
static const struct {
    char c;
    uint8_t bitmap[2];
} tiny_glyphs[] = {
    {'0', {0xf6, 0xde}}, /* ### #.# #.# #.# ### */
    {'1', {0x59, 0x2e}}, /* .#. ##. .#. .#. ### */
    {'2', {0xe7, 0xce}}, /* ### ..# ### #.. ### */
    {'3', {0xe5, 0x9e}}, /* ### ..# .## ..# ### */
    {'4', {0xb7, 0x92}}, /* #.# #.# ### ..# ..# */
    {'5', {0xf3, 0x9e}}, /* ### #.. ### ..# ### */
    {'6', {0xf3, 0xde}}, /* ### #.. ### #.# ### */
    {'7', {0xe4, 0xa4}}, /* ### ..# ..# .#. .#. */
    {'8', {0xf7, 0xde}}, /* ### #.# ### #.# ### */
    {'9', {0xf7, 0x9e}}, /* ### #.# ### ..# ### */
    {'A', {0x57, 0xda}}, /* .#. #.# ### #.# #.# */
    {'B', {0xd7, 0x5c}}, /* ##. #.# ##. #.# ##. */
    {'C', {0x72, 0x46}}, /* .## #.. #.. #.. .## */
    {'D', {0xd6, 0xdc}}, /* ##. #.# #.# #.# ##. */
    {'E', {0xf3, 0x4e}}, /* ### #.. ##. #.. ### */
    {'F', {0xf3, 0x48}}, /* ### #.. ##. #.. #.. */
    {'G', {0x72, 0xd6}}, /* .## #.. #.# #.# .## */
    {'H', {0xb7, 0xda}}, /* #.# #.# ### #.# #.# */
    {'I', {0xe9, 0x2e}}, /* ### .#. .#. .#. ### */
    {'J', {0x24, 0xd4}}, /* ..# ..# ..# #.# .#. */
    {'K', {0xb7, 0x5a}}, /* #.# #.# ##. #.# #.# */
    {'L', {0x92, 0x4e}}, /* #.. #.. #.. #.. ### */
    {'M', {0xbf, 0xda}}, /* #.# ### ### #.# #.# */
    {'N', {0xd6, 0xda}}, /* ##. #.# #.# #.# #.# */
    {'O', {0x56, 0xd4}}, /* .#. #.# #.# #.# .#. */
    {'P', {0xd7, 0x48}}, /* ##. #.# ##. #.. #.. */
    {'Q', {0x56, 0xe6}}, /* .#. #.# #.# ##. .## */
    {'R', {0xd7, 0x5a}}, /* ##. #.# ##. #.# #.# */
    {'S', {0x71, 0x1c}}, /* .## #.. .#. ..# ##. */
    {'T', {0xe9, 0x24}}, /* ### .#. .#. .#. .#. */
    {'U', {0xb6, 0xde}}, /* #.# #.# #.# #.# ### */
    {'V', {0xb6, 0xd4}}, /* #.# #.# #.# #.# .#. */
    {'W', {0xb7, 0xfa}}, /* #.# #.# ### ### #.# */
    {'X', {0xb5, 0x5a}}, /* #.# #.# .#. #.# #.# */
    {'Y', {0xb5, 0x24}}, /* #.# #.# .#. .#. .#. */
    {'Z', {0xe5, 0x4e}}, /* ### ..# .#. #.. ### */
    {'.', {0x00, 0x04}}, /* ... ... ... ... .#. */
    {'-', {0x03, 0x80}}, /* ... ... ### ... ... */
    {'_', {0x00, 0x0e}}, /* ... ... ... ... ### */
    {'+', {0x0b, 0xa0}}, /* ... .#. ### .#. ... */
    {'/', {0x25, 0x48}}, /* ..# ..# .#. #.. #.. */
};

static const uint8_t *tiny_bitmap(const lv_font_t *font, uint32_t c) {
    (void)font;
    if (c >= 'a' && c <= 'z')
        c -= 'a' - 'A';
    for (size_t i = 0; i < ARRAY_SIZE(tiny_glyphs); ++i)
        if ((uint32_t)tiny_glyphs[i].c == c)
            return tiny_glyphs[i].bitmap;
    return NULL;
}

static bool tiny_metrics(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t c, uint32_t next) {
    (void)next;
    if (c == ' ') {
        *dsc = (lv_font_glyph_dsc_t){.adv_w = 3};
        return true;
    }
    if (!tiny_bitmap(font, c))
        return false;
    *dsc = (lv_font_glyph_dsc_t){.adv_w = 4, .box_w = 3, .box_h = 5, .bpp = 1};
    return true;
}

const lv_font_t gui_tiny_font = {
    .get_glyph_dsc = tiny_metrics,
    .get_glyph_bitmap = tiny_bitmap,
    .line_height = 5,
};

/* GameCube mark: a cube cut into a G around a small cube. */
static const uint8_t gc_icon[] = {
    0x00, 0x00, 0x00, 0x00,    /* transparent */
    0xff, 0xff, 0xff, 0xff,    /* white */
    0x04, 0x00,    /* .....#..... */
    0x1f, 0x00,    /* ...#####... */
    0x7b, 0x80,    /* .####.###.. */
    0xe4, 0x60,    /* ###..#...## */
    0xdf, 0xe0,    /* ##.######## */
    0xdf, 0xe0,    /* ##.######## */
    0xdf, 0x60,    /* ##.#####.## */
    0xdf, 0x60,    /* ##.#####.## */
    0xe4, 0xe0,    /* ###..#..### */
    0x7b, 0xc0,    /* .####.####. */
    0x1f, 0x00,    /* ...#####... */
    0x04, 0x00,    /* .....#..... */
};
const lv_img_dsc_t gui_gc_icon = {
    .header.w = 11,
    .header.h = GUI_GC_ICON_HEIGHT,
    .header.cf = LV_IMG_CF_INDEXED_1BIT,
    .data_size = sizeof(gc_icon),
    .data = gc_icon,
};
