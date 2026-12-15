# USB Gecko Mode: the USB Gecko's EXI side (Core 1, PIO0)
add_library(gc_usbgecko INTERFACE)
target_sources(gc_usbgecko INTERFACE usbgecko.c)

target_include_directories(gc_usbgecko INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(gc_usbgecko INTERFACE
    flippermce_common
    pico_stdlib
    pico_multicore
    hardware_sync
    hardware_pio)

configure_file(usbgecko_exi.pio ${CMAKE_CURRENT_BINARY_DIR}/usbgecko_exi.pio)
pico_generate_pio_header(gc_usbgecko ${CMAKE_CURRENT_BINARY_DIR}/usbgecko_exi.pio)
