# Standalone C11 integration programs retain assertions in every Native mode.
# Author: Nexus Team
include_guard(GLOBAL)

# Discover executable targets independently of add_test, including the real
# kernel and register models in subdirectories. A lost registration must fail.
function(nexus_collect_c_contracts directory)
    get_property(targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(target IN LISTS targets)
        get_target_property(kind "${target}" TYPE)
        if(kind STREQUAL "EXECUTABLE")
            set_property(
                GLOBAL
                APPEND
                PROPERTY NEXUS_C_CONTRACTS "\"$<TARGET_FILE:${target}>\""
            )
        endif()
    endforeach()
    get_property(children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
    foreach(child IN LISTS children)
        nexus_collect_c_contracts("${child}")
    endforeach()
endfunction()
cmake_language(
    DEFER
    CALL nexus_collect_c_contracts
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

function(nexus_c_integration_test name)
    cmake_parse_arguments(
        ARG
        ""
        ""
        "SOURCES;LIBRARIES;INCLUDES;DEFINITIONS"
        ${ARGN}
    )
    add_executable(${name} ${ARG_SOURCES})
    target_compile_features(${name} PRIVATE c_std_11)
    set_target_properties(${name} PROPERTIES C_EXTENSIONS OFF)
    target_link_libraries(
        ${name}
        PRIVATE nexus_build_options nexus_owned_warnings ${ARG_LIBRARIES}
    )
    target_include_directories(${name} PRIVATE ${ARG_INCLUDES})
    target_compile_definitions(${name} PRIVATE ${ARG_DEFINITIONS})
    if(MSVC)
        target_compile_options(${name} PRIVATE /UNDEBUG)
    else()
        target_compile_options(${name} PRIVATE -UNDEBUG)
    endif()
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(
        ${name}
        PROPERTIES TIMEOUT 30 LABELS "host;integration;c-api"
    )
endfunction()
