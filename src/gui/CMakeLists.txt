# The LVGL screens (OLED, buttons and menus: mce_gui in ext/mce_common)
add_library(flippermce_gui INTERFACE)
target_sources(flippermce_gui INTERFACE
    gui.c
    gui_assets.c
    gui_widgets.c
    gui_counters.c
    gui_card_switch.c
    gui_main_screen.c
    gui_splash_screen.c
    gui_menu.c
    splash.c)

target_include_directories(flippermce_gui INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(flippermce_gui INTERFACE
        mce_gui
        flippermce_common
        flippermce_version
        flippermce_usb
        gc_card
        gc_sdgecko
        gc_usbgecko
        sd_fat
        pico_stdlib
        pico_multicore
        hardware_i2c
        hardware_flash)
