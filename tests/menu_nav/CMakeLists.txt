# Unit tests of the device menu navigation (src/menu_nav.c), as a ztest suite:
#   west twister -T tests/menu_nav -p native_sim      (or west build + run)
cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(test_menu_nav)

set(FW ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_include_directories(app PRIVATE ${FW}/src)
target_sources(app PRIVATE src/test_menu_nav.c ${FW}/src/menu_nav.c)

set_source_files_properties(${FW}/src/menu_nav.c PROPERTIES COMPILE_OPTIONS
    "-mgeneral-regs-only;-Wconversion;-Wsign-conversion")
