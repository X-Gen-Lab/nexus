# The same cold policy must preserve unrelated bits on both hardware layouts.
foreach(family IN ITEMS gd32f403 gd32f4xx)
    if(family STREQUAL "gd32f403")
        set(selector GD32F403)
        set(prefix GD32F403)
        set(private_headers "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f403")
    else()
        set(selector GD32F470)
        set(prefix GD32F4xx)
        set(private_headers "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx/private")
    endif()
    set(target "${family}_debug_hold_test")
    set(sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/${family}/Firmware")
    set(nexus_behavior_domain "soc;${family};debug_hold")
    nexus_google_test(${target}
        SOURCES "${CMAKE_CURRENT_LIST_DIR}/debug_test.cpp"
            "${NEXUS_SOURCE_DIR}/soc/gd32/common/debug/debug_hold.c"
        LIBRARIES Nexus::CoreTypes
        INCLUDES "${NEXUS_SOURCE_DIR}/arch/include"
            "${NEXUS_SOURCE_DIR}/soc/gd32/common/debug/include" "${private_headers}"
    )
    target_include_directories(
        ${target}
        SYSTEM
        PRIVATE
            "${sdk}/CMSIS/GD/${prefix}/Include"
            "${sdk}/${prefix}_standard_peripheral/Include"
    )
    target_compile_definitions(${target} PRIVATE ${selector})
    target_compile_options(
        ${target}
        PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
    )
    nexus_use_cmsis_core(${target})
endforeach()
