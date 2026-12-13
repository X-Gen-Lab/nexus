# Explicit selected middleware; unselected Device Core remains unprepared.
function(nexus_add_st_usb_device)
    get_target_property(family Nexus::Config NEXUS_SOC_FAMILY)
    if(family MATCHES "^gd32")
        message(
            FATAL_ERROR
            "ST USB middleware SLA0044 section 4 excludes execution on a GD32 target"
        )
    endif()
    if(TARGET nexus_st_usb_device)
        return()
    endif()
    get_filename_component(
        source
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../../.."
        ABSOLUTE
    )
    find_package(Python3 3.11 REQUIRED COMPONENTS Interpreter)
    execute_process(
        COMMAND
            "${Python3_EXECUTABLE}" -B
            "${source}/tools/maintenance/st_usb_lock.py" --root "${source}"
            --role device
        RESULT_VARIABLE result
        OUTPUT_VARIABLE identity
        ERROR_VARIABLE error
    )
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Selected ST Device identity failed: ${error}")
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
    set(private "${source}/components/protocols/st_usb_device/private")
    set(vendor "${source}/vendors/st/usb_device/Core")
    add_library(
        nexus_st_usb_device_core
        STATIC
        "${vendor}/Src/usbd_core.c"
        "${vendor}/Src/usbd_ctlreq.c"
        "${vendor}/Src/usbd_ioreq.c"
    )
    nexus_apply_target_policy(nexus_st_usb_device_core)
    target_include_directories(nexus_st_usb_device_core PRIVATE "${private}")
    target_include_directories(
        nexus_st_usb_device_core
        SYSTEM
        PRIVATE "${vendor}/Inc"
    )
    target_link_libraries(nexus_st_usb_device_core PRIVATE nexus_build_options)
    add_library(
        nexus_st_usb_device
        STATIC
        "${source}/components/protocols/st_usb_device/src/usb_device_stack.c"
    )
    nexus_apply_target_policy(nexus_st_usb_device)
    target_include_directories(nexus_st_usb_device PRIVATE "${private}")
    target_include_directories(
        nexus_st_usb_device
        SYSTEM
        PRIVATE "${vendor}/Inc"
    )
    target_link_libraries(
        nexus_st_usb_device
        PUBLIC Nexus::IOUSBDevice
        PRIVATE
            Nexus::CoreTime
            nexus_st_usb_device_core
            Nexus::Arch
            nexus_owned_warnings
            nexus_build_options
    )
    add_library(Nexus::STUSBDevice ALIAS nexus_st_usb_device)
endfunction()
