set(gd403_audio_soc "${NEXUS_SOURCE_DIR}/soc/gd32/gd32f403")
set(gd403_audio_sdk "${NEXUS_SOURCE_DIR}/vendors/gigadevice/gd32f403/Firmware")
set(gd403_audio_spl "${gd403_audio_sdk}/GD32F403_standard_peripheral")
nexus_google_test(gd32f403_audio_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/audio_test.cpp"
        "${gd403_audio_soc}/drivers/audio/tx.c" "${gd403_audio_soc}/drivers/audio/hardware.c"
        "${gd403_audio_spl}/Source/gd32f403_dma.c" "${gd403_audio_spl}/Source/gd32f403_spi.c" "${gd403_audio_spl}/Source/gd32f403_gpio.c"
        "${gd403_audio_spl}/Source/gd32f403_rcu.c"
    LIBRARIES Nexus::CoreRequest Nexus::CoreTime Nexus::IOAudio Nexus::Arch
    INCLUDES "${gd403_audio_soc}" "${NEXUS_SOURCE_DIR}/io/private"
)
include("${NEXUS_SOURCE_DIR}/cmake/platform/CMSISCore.cmake")
nexus_use_cmsis_core(gd32f403_audio_test)
target_compile_definitions(gd32f403_audio_test PRIVATE GD32F403)
target_include_directories(
    gd32f403_audio_test
    SYSTEM
    PRIVATE
        "${gd403_audio_sdk}/CMSIS/GD/GD32F403/Include"
        "${gd403_audio_spl}/Include"
)
target_compile_options(
    gd32f403_audio_test
    PRIVATE
        -ffunction-sections
        -fdata-sections
        "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
        "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
)
target_link_options(
    gd32f403_audio_test
    PRIVATE -Wl,--gc-sections,--wrap=spi_i2s_deinit
)
set_property(
    SOURCE
        "${gd403_audio_spl}/Source/gd32f403_dma.c"
        "${gd403_audio_spl}/Source/gd32f403_spi.c"
        "${gd403_audio_spl}/Source/gd32f403_gpio.c"
        "${gd403_audio_spl}/Source/gd32f403_rcu.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
