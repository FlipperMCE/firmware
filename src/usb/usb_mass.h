#pragma once

#include <stdbool.h>

bool usb_mass_request(void);
bool usb_mass_retry_mount(void);
bool usb_mass_busy(void);
void usb_mass_task(void);
