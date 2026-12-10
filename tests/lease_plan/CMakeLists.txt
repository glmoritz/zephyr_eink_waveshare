# Unit tests of the kept-DHCP-lease decision (modules/wifi_prov/lease_plan.c):
#   west twister -T tests/lease_plan -p native_sim      (or west build + run)
cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(test_lease_plan)

set(MOD ${CMAKE_CURRENT_SOURCE_DIR}/../../modules/wifi_prov)
target_include_directories(app PRIVATE ${MOD})
target_sources(app PRIVATE src/test_lease_plan.c ${MOD}/lease_plan.c)

# Integer-only: compiled without the FPU registers, any float is an error.
set_source_files_properties(${MOD}/lease_plan.c PROPERTIES COMPILE_OPTIONS
    "-mgeneral-regs-only;-Wconversion;-Wsign-conversion")
