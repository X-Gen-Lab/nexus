cmake_minimum_required(VERSION 3.31)
project(robot_node LANGUAGES C CXX ASM)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
find_package(Nexus CONFIG REQUIRED PATHS "${Nexus_DIR}" NO_DEFAULT_PATH)
nexus_add_platform(ASSEMBLY "${NEXUS_ASSEMBLY_FILE}")

if(ROBOT_NODE STREQUAL "uart_only")
    nexus_add_firmware(uart_only SOURCES uart_only.c)
elseif(ROBOT_NODE MATCHES "^(power|chassis)$")
    set(entry run.c)
    if(NEXUS_TEST_SUPPORT)
        set(entry scenario.c)
        get_target_property(sdk Nexus::Config NEXUS_SOURCE_DIR)
        set_source_files_properties(
            scenario.c
            PROPERTIES INCLUDE_DIRECTORIES "${sdk}/tests/support/native/include"
        )
    endif()
    nexus_add_firmware(
        ${ROBOT_NODE} SOURCES ${entry} node.c ${ROBOT_NODE}.c
    )
else()
    message(FATAL_ERROR "Select a single robot node")
endif()
nexus_target_warnings(${ROBOT_NODE} STRICT)
