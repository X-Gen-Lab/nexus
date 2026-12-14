set(nexus_behavior_domain "soc;gd32f4xx;timer_inputs")
nexus_google_test(
    gd32f4xx_timer_inputs_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/timer_inputs_test.cpp"
        "${gd4_soc}/drivers/timer_input/timer_input.c"
        "${gd4_soc}/drivers/timer_capture/capture.c"
        "${gd4_soc}/drivers/encoder/encoder.c"
        "${gd4_spl}/Source/gd32f4xx_gpio.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
        "${gd4_spl}/Source/gd32f4xx_timer.c"
    LIBRARIES nexus_ip_timer_headers Nexus::IOContract Nexus::Arch
    INCLUDES "${gd4_soc}" "${gd4_soc}/private" "${gd4_models}" "${NEXUS_SOURCE_DIR}/io/private"
)
nexus_use_cmsis_core(gd32f4xx_timer_inputs_test)
target_compile_definitions(gd32f4xx_timer_inputs_test PRIVATE GD32F470)
target_include_directories(
    gd32f4xx_timer_inputs_test
    SYSTEM
    PRIVATE "${gd4_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd4_spl}/Include"
)
target_compile_options(
    gd32f4xx_timer_inputs_test
    PRIVATE
        -ffunction-sections
        -fdata-sections
        "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
        "$<$<COMPILE_LANGUAGE:C>:-Wno-int-to-pointer-cast>"
)
target_link_options(gd32f4xx_timer_inputs_test PRIVATE -Wl,--gc-sections)
