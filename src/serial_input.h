#pragma once

#include <stdbool.h>

// Consume a bounded amount of CDC input on Core 0 each loop.
void serial_input_task(void);
void serial_input_reset(void);

/* For the USB output path: other output is about to interrupt the prompt.
 * True if a line break has to go first; the prompt is drawn again later. */
bool serial_input_prompt_interrupt(void);
