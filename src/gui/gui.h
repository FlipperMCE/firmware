#pragma once

void gui_init(void);
void gui_task(void);
void gui_request_refresh(void);
void gui_do_gc_card_switch(void);
void gui_activate_sd_mode(void);
#if FLIPPERMCE_USB_MSC
void gui_activate_usb_storage(void);
void gui_usb_storage_denied(void);
void gui_usb_storage_error(void);
void gui_leave_usb_storage(void);
#endif
