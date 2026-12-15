# Game names and IDs from the database linked into the firmware
add_library(game_db INTERFACE)
target_sources(game_db INTERFACE game_db.c)
target_include_directories(game_db INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(game_db INTERFACE gamedb flippermce_common sd_fat pico_stdlib)
