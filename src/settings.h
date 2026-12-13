#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "device_mode.h"

void settings_load_sd(void);
void settings_init(void);


int settings_get_gc_card(void);
int settings_get_gc_channel(void);
void settings_get_gc_last_card(uint8_t *state, int *card, int *chan, char* folder_name);
uint8_t settings_get_gc_cardsize(void);
uint8_t settings_get_gc_maxchannels(void);
int settings_get_gc_variant(void);
void settings_set_gc_card(int x);
void settings_set_gc_channel(int x);
void settings_set_gc_boot_channel(int x);
void settings_set_gc_last_card(uint8_t state, int card, int chan, char* folder_name);
void settings_set_gc_cardsize(uint8_t size);

bool settings_get_gc_card_restore(void);
void settings_set_gc_card_restore(bool card_restore);
bool settings_get_gc_game_id(void);
void settings_set_gc_game_id(bool enabled);
bool settings_get_gc_encoding(void);
void settings_set_gc_encoding(bool enabled);

#define IDX_MIN 1
#define IDX_BOOT 0
#define CHAN_MIN 1

uint8_t settings_get_display_timeout(void);
uint8_t settings_get_display_dim_timeout(void);
uint8_t settings_get_display_contrast(void);
uint8_t settings_get_display_vcomh(void);
bool    settings_get_display_flipped(void);
bool settings_get_tap_switches_card(void);
/* Mode to start in: memory card, SDGecko Mode or USB Gecko Mode */
device_mode_t settings_get_start_mode(void);
void settings_set_start_mode(device_mode_t mode);
void settings_set_display_timeout(uint8_t display_timeout);
void settings_set_display_dim_timeout(uint8_t display_dim_timeout);
void settings_set_display_contrast(uint8_t display_contrast);
void settings_set_display_vcomh(uint8_t display_vcomh);
void settings_set_display_flipped(bool flipped);
void settings_set_tap_switches_card(bool switches_card);
