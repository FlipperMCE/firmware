#pragma once

// Consume a bounded amount of CDC input on Core 0 each loop.
void serial_input_task(void);
void serial_input_reset(void);
