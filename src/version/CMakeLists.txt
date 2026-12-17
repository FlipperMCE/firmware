add_custom_target(flippermce_version_generator ALL
                    COMMAND ${CMAKE_COMMAND}
                        "-DSCRIPT_TEMPLATE=${CMAKE_CURRENT_SOURCE_DIR}/template/version.c"
                        "-DSCRIPT_WORKING_DIR=${PROJECT_SOURCE_DIR}"
                        "-DSCRIPT_OUTPUT_FILE=${CMAKE_CURRENT_BINARY_DIR}/version.c"
                        "-DVARIANT=${VARIANT}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/script.cmake"
                    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/version.c"
                    VERBATIM)

add_library(flippermce_version STATIC ${CMAKE_CURRENT_BINARY_DIR}/version.c)
add_dependencies(flippermce_version flippermce_version_generator)
target_include_directories(flippermce_version PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
