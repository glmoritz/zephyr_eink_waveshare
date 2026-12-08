# Unit tests of the battery policy (src/power_policy.c) and the power plan
# (src/power_plan.c), as a ztest suite:
#   west twister -T tests/power_policy -p native_sim      (or west build + run)
cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(test_power_policy)

set(FW ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_include_directories(app PRIVATE ${FW}/src)
target_sources(app PRIVATE src/test_power_policy.c src/test_power_plan.c
    ${FW}/src/power_policy.c ${FW}/src/power_plan.c)

# Both are integer-only: compiled without the FPU registers, any float
# in it is a compile error.
set_source_files_properties(${FW}/src/power_policy.c ${FW}/src/power_plan.c PROPERTIES COMPILE_OPTIONS
    "-mgeneral-regs-only;-Wconversion;-Wsign-conversion")
