# Public construction API. Loading definitions never creates an assembly.
include_guard(GLOBAL)
include("${CMAKE_CURRENT_LIST_DIR}/platform/Firmware.cmake")

# Both discovery paths use the current verifier result. A checkout has no SDK.
function(_nexus_find_components admission)
    set(Nexus_FOUND TRUE PARENT_SCOPE)
    if(NOT Nexus_FIND_COMPONENTS)
        return()
    endif()
    if(NOT Nexus_FIND_COMPONENTS STREQUAL "Runtime")
        message(
            FATAL_ERROR
            "The only optional Nexus package component is Runtime"
        )
    endif()
    if(NOT "${admission}" STREQUAL "")
        string(JSON backend GET "${admission}" backend)
        if(backend STREQUAL "idf_freertos")
            set(Nexus_Runtime_FOUND FALSE PARENT_SCOPE)
            if(Nexus_FIND_REQUIRED_Runtime)
                set(Nexus_FOUND FALSE PARENT_SCOPE)
                set(Nexus_NOT_FOUND_MESSAGE
                    "ESP-IDF owns the kernel and has no standalone Runtime"
                    PARENT_SCOPE
                )
            endif()
            return()
        endif()
    endif()
    set(Nexus_Runtime_FOUND TRUE PARENT_SCOPE)
endfunction()

function(_nexus_add_common_targets)
    foreach(
        layer
        core
        arch
        platform/clock_domain
        io
        os
        components
    )
        add_subdirectory(
            "${NEXUS_SOURCE_DIR}/${layer}"
            "${NEXUS_BINARY_DIR}/${layer}"
            EXCLUDE_FROM_ALL
        )
    endforeach()
endfunction()

function(nexus_add_platform)
    set(assembly_count 0)
    set(name_count 0)
    foreach(argument IN LISTS ARGN)
        if(argument STREQUAL "ASSEMBLY")
            math(EXPR assembly_count "${assembly_count} + 1")
        elseif(argument STREQUAL "NAME")
            math(EXPR name_count "${name_count} + 1")
        endif()
    endforeach()
    cmake_parse_arguments(PLATFORM "" "NAME;ASSEMBLY" "" ${ARGN})
    if(
        NOT assembly_count EQUAL 1
        OR name_count GREATER 1
        OR PLATFORM_UNPARSED_ARGUMENTS
        OR PLATFORM_KEYWORDS_MISSING_VALUES
        OR NOT PLATFORM_ASSEMBLY
    )
        message(
            FATAL_ERROR
            "nexus_add_platform requires exactly one ASSEMBLY and known arguments"
        )
    endif()
    if(TARGET Nexus::Config)
        message(
            FATAL_ERROR
            "One build may contain only one resolved Nexus assembly"
        )
    endif()
    if(
        DEFINED PLATFORM_NAME
        AND (
            NOT PLATFORM_NAME MATCHES "^[A-Za-z0-9_.+-]+$"
            OR TARGET "${PLATFORM_NAME}"
        )
    )
        message(FATAL_ERROR "Invalid or occupied Nexus platform NAME")
    endif()
    get_filename_component(
        NEXUS_SOURCE_DIR
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.."
        ABSOLUTE
    )
    find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
    # Discovery and construction are separate consumption boundaries.
    include("${NEXUS_SOURCE_DIR}/cmake/platform/SDK.cmake")
    get_filename_component(
        NEXUS_ASSEMBLY_FILE
        "${PLATFORM_ASSEMBLY}"
        ABSOLUTE
        BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}"
    )
    if(CMAKE_CURRENT_SOURCE_DIR STREQUAL NEXUS_SOURCE_DIR)
        set(NEXUS_BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}")
    else()
        set(NEXUS_BINARY_DIR "${CMAKE_CURRENT_BINARY_DIR}/nexus")
    endif()
    if(
        NEXUS_SOURCE_DIR STREQUAL NEXUS_BINARY_DIR
        OR NEXUS_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR
    )
        message(FATAL_ERROR "Nexus requires an out-of-source build")
    endif()
    add_subdirectory(
        "${NEXUS_SOURCE_DIR}/cmake/platform"
        "${NEXUS_BINARY_DIR}/CMakeFiles/platform-graph"
        EXCLUDE_FROM_ALL
    )
    if(DEFINED PLATFORM_NAME)
        # Both names address one real production target, including its
        # private provider and the unique assembly selected above.
        add_library("${PLATFORM_NAME}" ALIAS nexus_platform)
    endif()
endfunction()

include("${CMAKE_CURRENT_LIST_DIR}/platform/Runtime.cmake")

# Validate a consumer's requirements against the selected implementation.
# This reads build metadata only; callers retain explicit link dependencies.
function(nexus_require_os_capabilities)
    cmake_parse_arguments(OS "" "TARGET" "CAPABILITIES" ${ARGN})
    if(
        OS_UNPARSED_ARGUMENTS
        OR OS_KEYWORDS_MISSING_VALUES
        OR NOT OS_TARGET
        OR NOT OS_CAPABILITIES
        OR NOT TARGET "${OS_TARGET}"
    )
        message(
            FATAL_ERROR
            "nexus_require_os_capabilities requires TARGET and CAPABILITIES"
        )
    endif()
    if(NOT TARGET Nexus::OS)
        message(
            FATAL_ERROR
            "OS capability validation requires an explicit Nexus assembly"
        )
    endif()
    get_target_property(available Nexus::OS NEXUS_OS_CAPABILITIES)
    foreach(capability IN LISTS OS_CAPABILITIES)
        if(NOT capability IN_LIST available)
            message(
                FATAL_ERROR
                "OS capability ${capability} required by ${OS_TARGET} is unavailable"
            )
        endif()
    endforeach()
endfunction()
