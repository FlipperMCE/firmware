target_sources(flippermce_common PRIVATE
    gui.c
    gui_menu.c
    input.c
    oled.c
    splash.c
    ui_menu.c
    ui_theme_mono.c)

target_include_directories(flippermce_common PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(flippermce_common PUBLIC lvgl::lvgl PRIVATE ssd1306)

if(FLIPPERMCE_OLED_DMA)
    target_compile_definitions(flippermce_common PRIVATE FLIPPERMCE_OLED_DMA=1)
    target_link_libraries(flippermce_common PRIVATE hardware_dma)
endif()
