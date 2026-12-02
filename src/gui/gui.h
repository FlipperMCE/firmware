#pragma once

void gui_init(void);
void gui_task(void);
void gui_request_refresh(void);
void gui_do_gc_card_switch(void);
void gui_activate_sd_mode(void);
/* SDGecko Mode switch (sdgecko_mode.c) */
void gui_sdgecko_switching(void);
void gui_sdgecko_error(const char *text);
void gui_sdgecko_refused(void);
void gui_sdgecko_activate(void);
/* USB storage (usb_mass.c) */
void gui_usb_storage_activate(void);
void gui_usb_storage_denied(void);
void gui_usb_storage_error(void);
void gui_usb_storage_leave(void);
