cmake_minimum_required(VERSION 3.31)
project(nexus_f103_timer_pulse_fixture LANGUAGES C ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(NEXUS_ASSEMBLY_FILE
    "${CMAKE_CURRENT_LIST_DIR}/f103rb-tim3.toml"
    CACHE FILEPATH
    "Exact F103RB TIM3 one-pulse assembly"
)
if(NEXUS_SOURCE_ROOT)
    set(Nexus_DIR "${NEXUS_SOURCE_ROOT}/cmake")
endif()
find_package(Nexus CONFIG REQUIRED)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")
set(pulse_main main.c)
get_filename_component(pulse_assembly "${NEXUS_ASSEMBLY_FILE}" NAME)
if(pulse_assembly STREQUAL "f103rb-tim1-tim3-itr0.toml")
    set(pulse_main tim1_tim3.c)
endif()
nexus_add_firmware(nexus_f103_timer_pulse_consumer SOURCES "${pulse_main}")
nexus_target_warnings(nexus_f103_timer_pulse_consumer STRICT)

find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
get_target_property(fixture_source Nexus::Config NEXUS_SOURCE_DIR)
get_target_property(fixture_config Nexus::Platform NEXUS_CONFIG_DIR)
set(retention_check "${fixture_source}/tools/measurement/retention.py")
set(retention_report "${CMAKE_CURRENT_BINARY_DIR}/bin/provider-retention.json")
set_property(
    TARGET nexus_f103_timer_pulse_consumer
    APPEND
    PROPERTY LINK_DEPENDS "${retention_check}"
)
add_custom_command(
    TARGET nexus_f103_timer_pulse_consumer
    POST_BUILD
    BYPRODUCTS "${retention_report}"
    COMMAND
        "${Python3_EXECUTABLE}" -B "${retention_check}" --elf
        "$<TARGET_FILE:nexus_f103_timer_pulse_consumer>" --bindings
        "${fixture_config}/bindings.c" --resolved
        "${fixture_config}/resolved.json" --output "${retention_report}"
    VERBATIM
)
