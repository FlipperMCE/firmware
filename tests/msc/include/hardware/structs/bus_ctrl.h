#pragma once
#include "pico.h"
typedef struct { uint32_t priority, priority_ack; } bus_ctrl_hw_t;
extern bus_ctrl_hw_t bus_ctrl_hw_mock;
#define bus_ctrl_hw (&bus_ctrl_hw_mock)
#define BUSCTRL_BUS_PRIORITY_PROC1_BITS 0x10u
