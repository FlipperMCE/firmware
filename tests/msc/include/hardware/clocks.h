#pragma once
#include "pico.h"
enum { clk_sys, clk_peri, CLOCKS_CLK_PERI_CTRL_AUXSRC_VALUE_CLK_SYS };
bool clock_configure(int clk, uint32_t src, uint32_t auxsrc, uint32_t src_freq, uint32_t freq);
uint32_t clock_get_hz(int clk);
