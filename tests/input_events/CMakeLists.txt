# Unit tests of the key contract (src/input_events.c): positional names,
# keycodes and LLSS wire names, as a ztest suite:
#   west twister -T tests/input_events -p native_sim      (or west build + run)
cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(test_input_events)

set(FW ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_include_directories(app PRIVATE ${FW}/src)
target_sources(app PRIVATE src/test_input_events.c src/test_keymap.c
    ${FW}/src/input_events.c ${FW}/src/keymap.c)
