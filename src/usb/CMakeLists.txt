# USB device: serial port, picotool reset interface, USB storage and the USB
# Gecko Mode port (CDC, or FTDI-style with FLIPPERMCE_USBGECKO_FTDI)
add_library(flippermce_usb INTERFACE)
target_sources(flippermce_usb INTERFACE
    usb_session.c
    usb_descriptors.c
    usb_reset.c
    usb_gecko.c
    usb_gecko_cdc.c
    usb_storage.c
    # See __wrap_dcd_edpt_clear_stall
    usb_dcd_clear_stall.c)

target_include_directories(flippermce_usb INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(flippermce_usb INTERFACE
        tinyusb_device
        tinyusb_board
        flippermce_common
        gc_usbgecko
        psram
        sd_fat
        pico_stdlib
        pico_unique_id
        pico_usb_reset_interface_headers)
target_link_options(flippermce_usb INTERFACE -Wl,--wrap=dcd_edpt_clear_stall)

if (FLIPPERMCE_USBGECKO_FTDI)
    target_sources(flippermce_usb INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/usb_ftdi.c)
    target_link_libraries(flippermce_usb INTERFACE inih)
endif()
