set(gd_dci_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f4xx")
set(gd_dci_fw "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f4xx/Firmware")
set(gd_dci_spl "${gd_dci_fw}/GD32F4xx_standard_peripheral")
nexus_google_test(gd32f470_dci_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/dci_test.cpp" "${gd_dci_soc}/drivers/dci/dci.c" "${gd_dci_soc}/drivers/dci/blocks.c" "${gd_dci_spl}/Source/gd32f4xx_rcu.c"
    INCLUDES "${gd_dci_soc}" "${gd_dci_soc}/private" "${NEXUS_SOURCE_DIR}/io/private" "${NEXUS_SOURCE_DIR}/tests/support/native/include"
    LIBRARIES Nexus::CoreRequest Nexus::CoreTime Nexus::IOCapture Nexus::IODMA Nexus::Arch
)
nexus_use_cmsis_core(gd32f470_dci_test)
target_include_directories(
    gd32f470_dci_test
    SYSTEM
    PRIVATE "${gd_dci_fw}/CMSIS/GD/GD32F4xx/Include" "${gd_dci_spl}/Include"
)
target_compile_definitions(gd32f470_dci_test PRIVATE GD32F470)
target_compile_options(
    gd32f470_dci_test
    PRIVATE
        -ffunction-sections
        -fdata-sections
        "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
        "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
)
target_link_options(gd32f470_dci_test PRIVATE -Wl,--gc-sections)
set_property(
    SOURCE "${gd_dci_spl}/Source/gd32f4xx_rcu.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
