add_library(flippermce_gui STATIC
    gui.c
    gui_menu.c
    input.c
    oled.c
    splash.c
    ui_menu.c
    ui_theme_mono.c)

target_include_directories(flippermce_gui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
# USB Gecko port state for its screen
target_include_directories(flippermce_gui PRIVATE ${CMAKE_SOURCE_DIR}/src/usb)
target_link_libraries(flippermce_gui
    PUBLIC
        lvgl::lvgl
    PRIVATE
        flippermce_common
        ssd1306
        flippermce_version
        sd_fat
        gc_card
        pico_stdlib
        pico_multicore
        hardware_gpio
        hardware_i2c
        hardware_flash)

if(FLIPPERMCE_OLED_DMA)
    target_compile_definitions(flippermce_gui PRIVATE FLIPPERMCE_OLED_DMA=1)
    target_link_libraries(flippermce_gui PRIVATE hardware_dma)
endif()
