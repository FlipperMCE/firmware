#include <stdint.h>
#include "config.h"
#include "oled.h"
#include "settings.h"
#include "ssd1306.h"

#define blit16_ARRAY_ONLY
#define blit16_NO_HELPERS
#include "blit16.h"


static ssd1306_t oled_disp = { .external_vcc = 0 };
static bool oled_init_done, powered, dimmed;
static uint64_t last_action_time_us;

void oled_update_last_action_time(void) {
    last_action_time_us = time_us_64();
}

int oled_init(void) {
    if (oled_init_done)
        return oled_disp.buffer != NULL;
    oled_init_done = 1;

    i2c_init(OLED_I2C_PERIPH, OLED_I2C_CLOCK);
    gpio_set_function(OLED_I2C_SDA, GPIO_FUNC_I2C);
    gpio_set_function(OLED_I2C_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(OLED_I2C_SDA);
    gpio_pull_up(OLED_I2C_SCL);
    oled_update_last_action_time();

    powered = ssd1306_init(
        &oled_disp, DISPLAY_WIDTH, DISPLAY_HEIGHT, OLED_I2C_ADDR, OLED_I2C_PERIPH,
        settings_get_display_contrast(), settings_get_display_vcomh(), settings_get_display_flipped()
    );

    return powered;
}

void oled_clear(void) {
    ssd1306_clear(&oled_disp);
}

void oled_write_pixels(int x, int y, int width, int height, const uint8_t *pixels) {
    /* LVGL flush areas are clipped to the display. Preserve bits outside the area. */
    for (int row = y; row < y + height; ++row) {
        uint8_t *dst = oled_disp.buffer + (row / 8) * DISPLAY_WIDTH + x;
        uint8_t mask = (uint8_t)(1u << (row % 8));
        for (int col = 0; col < width; ++col) {
            if (*pixels++)
                dst[col] |= mask;
            else
                dst[col] &= (uint8_t)~mask;
        }
    }
}

void oled_show(void) {
    ssd1306_show(&oled_disp);
}

void oled_set_contrast(uint8_t v) {
    if (oled_disp.buffer && !dimmed)
        ssd1306_contrast(&oled_disp, v);
}

void oled_set_vcomh(uint8_t v) {
    if (oled_disp.buffer && !dimmed)
        ssd1306_set_vcomh(&oled_disp, v);
}

static int text_x, text_y;

static void draw_char(char c) {
    if (c == '\n') {
        text_x = 0;
        text_y += blit16_HEIGHT + 1;
        return;
    }

    if (c < 32 || c >= 32 + blit_NUM_GLYPHS)
        c = ' ';

    blit16_glyph g = blit16_Glyphs[c - 32];
    for (int y = 0; y < blit16_HEIGHT; ++y)
        for (int x = 0; x < blit16_WIDTH; ++x)
            if (g & (1 << (x + y * blit16_WIDTH)))
                ssd1306_draw_pixel(&oled_disp, (uint32_t)(text_x + x), (uint32_t)(text_y + y));

    text_x += blit16_WIDTH + 1;
    if (text_x >= DISPLAY_WIDTH) {
        text_x = 0;
        text_y += blit16_HEIGHT + 1;
    }
}

static void oled_draw_text(const char *s) {
    for (; *s; s++)
        draw_char(*s);
}

void oled_show_error(const char *message) {
    if (!oled_init())
        return;

    ssd1306_contrast(&oled_disp, settings_get_display_contrast());
    ssd1306_set_vcomh(&oled_disp, settings_get_display_vcomh());
    if (!powered)
        ssd1306_poweron(&oled_disp);
    oled_clear();
    text_x = text_y = 0;
    oled_draw_text("FATAL ERROR\n\n");
    oled_draw_text(message);
    oled_show();
}

bool oled_is_powered_on(void) {
    return powered;
}


void oled_flip(bool flip) {
    ssd1306_flip_display(&oled_disp, flip);
}

void oled_task(void) {
    if (!oled_disp.buffer)
        return;

    uint64_t idle_us = time_us_64() - last_action_time_us;
    uint8_t display_timeout = settings_get_display_timeout();
    if (display_timeout && idle_us >= (display_timeout + 1u) * 1000000u) {
        if (powered) {
            ssd1306_poweroff(&oled_disp);
            powered = false;
        }
        return;
    }

    uint8_t dim_timeout = settings_get_display_dim_timeout();
    bool should_dim = dim_timeout && idle_us >= dim_timeout * 1000000u;
    if (dimmed != should_dim) {
        dimmed = should_dim;
        ssd1306_contrast(&oled_disp, dimmed ? settings_get_display_contrast() / 5 : settings_get_display_contrast());
        ssd1306_set_vcomh(&oled_disp, dimmed ? 0x00 : settings_get_display_vcomh());
    }

    if (!powered) {
        ssd1306_poweron(&oled_disp);
        powered = true;
    }
}
