#pragma once

#include <stdint.h>
#include <config.h>
#include <stdbool.h>

extern uint8_t splash_img[(DISPLAY_HEIGHT * DISPLAY_WIDTH / 8) + 8];
extern const uint8_t sd_mode_image[(DISPLAY_HEIGHT * DISPLAY_WIDTH / 8) + 8];
extern bool splash_game_image_available;
/* A custom boot splash from splash.bin is installed (set by splash_init) */
extern bool custom_boot_splash_available;

extern void splash_init(void);
extern bool splash_reset_default(void);
#if FLIPPERMCE_USB_MSC
void splash_load_usb(void);
#endif
extern void splash_update_current(const char* card_folder, const char* card_base, int chan_idx);
