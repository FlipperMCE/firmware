# OLED, buttons and the LVGL screens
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
    input.c
    oled.c
    splash.c
    ui_menu.c
    ui_theme_mono.c)

target_include_directories(flippermce_gui INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(flippermce_gui INTERFACE
        lvgl::lvgl
        flippermce_common
        flippermce_version
        flippermce_usb
        gc_card
        gc_sdgecko
        gc_usbgecko
        ssd1306
        sd_fat
        pico_stdlib
        pico_multicore
        hardware_i2c
        hardware_flash)

if (FLIPPERMCE_OLED_DMA)
    target_compile_definitions(flippermce_gui INTERFACE FLIPPERMCE_OLED_DMA=1)
    target_link_libraries(flippermce_gui INTERFACE hardware_dma)
endif()
