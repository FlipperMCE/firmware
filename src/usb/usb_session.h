#pragma once

#include <stdbool.h>

/* All session calls and CDC stdio access must run on core 0. */
void usb_session_init(void);
void usb_session_task(void);
void usb_session_set_mass(bool mass);
void usb_session_disconnect(void);
bool usb_session_is_mass(void);
