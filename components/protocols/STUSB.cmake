# ST middleware is optional. Only the selected role admits its locked supplier.
include_guard(GLOBAL)

function(_nexus_add_st_usb role adapter)
    get_target_property(allowed Nexus::Config NEXUS_ST_USB_ALLOWED)
    if(NOT allowed STREQUAL "ON")
        message(
            FATAL_ERROR
            "ST USB middleware requires an ST target (SLA0044 section 4)"
        )
    endif()
    string(TOLOWER "${role}" key)
    set(target nexus_st_usb_${key})
    if(TARGET ${target})
        return()
    endif()
    get_target_property(source Nexus::Config NEXUS_SOURCE_DIR)
    find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
    execute_process(
        COMMAND
            "${Python3_EXECUTABLE}" -B
            "${source}/tools/maintenance/st_usb_lock.py" --root "${source}"
            --role "${key}"
        RESULT_VARIABLE result
        OUTPUT_VARIABLE identity
        ERROR_VARIABLE error
    )
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Selected ST ${role} identity failed: ${error}")
    endif()
    string(JSON count LENGTH "${identity}" configure_inputs)
    math(EXPR last "${count} - 1")
    foreach(index RANGE 0 ${last})
        string(JSON path GET "${identity}" configure_inputs ${index})
        set_property(
            DIRECTORY
            APPEND
            PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}"
        )
    endforeach()
    set(vendor "${source}/vendors/st/usb_${key}/Core")
    list(TRANSFORM ARGN PREPEND "${vendor}/Src/")
    add_library(${target}_core STATIC ${ARGN})
    add_library(${target} STATIC "${adapter}/src/usb_${key}_stack.c")
    foreach(library IN ITEMS ${target}_core ${target})
        nexus_apply_target_policy(${library})
        target_include_directories(${library} PRIVATE "${adapter}/private")
        target_include_directories(${library} SYSTEM PRIVATE "${vendor}/Inc")
        target_link_libraries(${library} PRIVATE nexus_build_options)
    endforeach()
    target_link_libraries(
        ${target}
        PUBLIC Nexus::IOUSB${role}
        PRIVATE Nexus::CoreTime ${target}_core Nexus::Arch nexus_owned_warnings
    )
    add_library(Nexus::STUSB${role} ALIAS ${target})
endfunction()
