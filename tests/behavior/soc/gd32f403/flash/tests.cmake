# Compile the production owner against the test-controlled F403 bus.
set(gd403_fmc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f403")
set(gd403_fmc_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f403/Firmware")
nexus_google_test(nexus_gd403_flash_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/flash_test.cpp" "${gd403_fmc}/drivers/flash/flash.c"
    LIBRARIES Nexus::CoreTime Nexus::IOFlash Nexus::Arch
    INCLUDES "${gd403_fmc}"
)
nexus_use_cmsis_core(nexus_gd403_flash_test)
target_include_directories(
    nexus_gd403_flash_test
    SYSTEM
    PRIVATE
        "${gd403_fmc_sdk}/CMSIS/GD/GD32F403/Include"
        "${gd403_fmc_sdk}/GD32F403_standard_peripheral/Include"
)
target_compile_options(
    nexus_gd403_flash_test
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
)
