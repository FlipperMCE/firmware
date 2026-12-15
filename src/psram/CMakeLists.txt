# PSRAM over PIO1 (QSPI)
add_library(psram INTERFACE)
target_sources(psram INTERFACE psram.c pio_qspi.c)

target_include_directories(psram INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(psram INTERFACE
    flippermce_common
    pico_stdlib
    hardware_pio
    hardware_dma)

pico_generate_pio_header(psram ${CMAKE_CURRENT_LIST_DIR}/qspi.pio)
