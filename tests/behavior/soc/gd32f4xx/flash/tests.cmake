# Model main Flash memory and the selected read or data-pulse contract.
function(nexus_gd_fmc_host target selector test_source model)
    set(gd_fmc_root "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
    set(gd_fmc_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
    nexus_google_test(
        ${target}
        SOURCES "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/${test_source}"
            "${gd_fmc_root}/drivers/flash/flash.c" ${ARGN}
        LIBRARIES Nexus::IOFlash
        INCLUDES "${gd_fmc_root}" "${gd_fmc_root}/private"
            "${NEXUS_SOURCE_DIR}/io/private" "${NEXUS_SOURCE_DIR}/arch/include"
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
        PRIVATE "-include${CMAKE_CURRENT_FUNCTION_LIST_DIR}/${model}"
    )
endfunction()

foreach(family IN ITEMS gd32f407 gd32f450 gd32f470)
    string(TOUPPER "${family}" selector)
    nexus_gd_fmc_host(
        "${family}_flash_test"
        "${selector}"
        flash_test.cpp
        model.h
    )
    target_link_libraries(
        "${family}_flash_test"
        PRIVATE Nexus::IOFlashMaintenance
    )
endforeach()
nexus_gd_fmc_host(
    gd32f470_flash_data_test
    GD32F470
    data_test.cpp
    data_model.h
    "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx/drivers/flash/data.c"
)
target_link_libraries(gd32f470_flash_data_test PRIVATE Nexus::Core)
