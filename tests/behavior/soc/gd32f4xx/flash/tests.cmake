# Model the real array and read-only protection/geometry registers.
set(gd_fmc_root "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_fmc_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
foreach(family IN ITEMS gd32f407 gd32f450 gd32f470)
    string(TOUPPER "${family}" selector)
    set(target "${family}_flash_test")
    nexus_google_test(${target}
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/flash_test.cpp"
        "${gd_fmc_root}/drivers/flash/flash.c"
    LIBRARIES Nexus::IOFlash
    INCLUDES "${gd_fmc_root}" "${gd_fmc_root}/private" "${NEXUS_SOURCE_DIR}/io/private"
        "${NEXUS_SOURCE_DIR}/arch/include"
    )
    nexus_use_cmsis_core(${target})
    target_compile_definitions(${target} PRIVATE "${selector}")
    target_include_directories(
        ${target}
        SYSTEM
        PRIVATE
            "${gd_fmc_sdk}/CMSIS/GD/GD32F4xx/Include"
            "${gd_fmc_sdk}/GD32F4xx_standard_peripheral/Include"
    )
    target_compile_options(
        ${target}
        PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
    )
endforeach()
