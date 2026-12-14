#pragma once
#include "settings.h"
void gui_init(void);
void gui_task(void);
void gui_mode_switching(device_mode_t target);
void gui_mode_started(device_mode_t mode);
void gui_mode_error(const char *text);
void gui_mode_refused(device_mode_t target);
