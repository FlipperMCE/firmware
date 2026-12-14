#pragma once
#include "pico.h"
void sleep_ms(uint32_t ms);
bool set_sys_clock_khz(uint32_t freq_khz, bool required);
