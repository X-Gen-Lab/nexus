# Exact production SDK providers execute against explicit external CPU/MMIO
# boundaries. Firmware stays C11 and never depends on GoogleTest.
foreach(timer_family stm32f4)
    set(timer_target "nexus_${timer_family}_timer_advanced_test")
    nexus_google_test(${timer_target} STM32F4_LL SOURCES "${nexus_google_root}/soc/stm32/stm32f4/timer/timer_advanced_test.cpp"
        "${NEXUS_SOC_SOURCE_${timer_family}}/drivers/timer/timer_capture.c"
        "${NEXUS_SOC_SOURCE_${timer_family}}/drivers/timer/timer_capture_tim3.c"
        "${NEXUS_SOC_SOURCE_${timer_family}}/drivers/timer/timer_capture_tim5.c"
        "${NEXUS_SOC_SOURCE_${timer_family}}/drivers/timer/timer_capture_tim1.c"
        "${NEXUS_SOC_SOURCE_${timer_family}}/drivers/timer/timer_capture_tim8.c"
        "${NEXUS_SOC_SOURCE_${timer_family}}/drivers/gpio/gpio.c"
        "${NEXUS_SOC_SOURCE_${timer_family}}/drivers/timer/advanced_pwm.c"
        "${NEXUS_SOC_SOURCE_${timer_family}}/drivers/timer/advanced_pwm_tim8.c"
        "${NEXUS_SOURCE_DIR}/io/src/api/timer_capture.c"
        "${NEXUS_SOURCE_DIR}/io/src/api/advanced_pwm.c"
        LIBRARIES nexus_ip_timer_headers Nexus::CoreTypes
        INCLUDES
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/ip/advanced_timer" "${NEXUS_SOC_SOURCE_${timer_family}}"
            "${NEXUS_SOURCE_DIR}/arch/include"
            "${NEXUS_SOURCE_DIR}/io/include"
            "${NEXUS_SOURCE_DIR}/io/private"
    )
    target_compile_options(
        ${timer_target}
        PRIVATE
            "-include${nexus_google_root}/soc/stm32/stm32f4/timer/timer_advanced_model.h"
    )
    target_include_directories(
        ${timer_target}
        SYSTEM
        PRIVATE
            "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
            "${NEXUS_CMSIS_CORE_INCLUDE_DIR}"
    )
    nexus_use_cmsis_core(${timer_target})
    target_compile_definitions(${timer_target} PRIVATE STM32F407xx)
    foreach(
        small_timer
        9
        10
        11
        12
        13
        14
    )
        target_sources(
            ${timer_target}
            PRIVATE
                "${NEXUS_SOC_SOURCE_${timer_family}}/drivers/timer/timer_capture_tim${small_timer}.c"
        )
    endforeach()
endforeach()

# Selected alternate pads exercise the same production cold and hot paths.
nexus_google_test(nexus_stm32f4_timer_route_test STM32F4_LL
    SOURCES "${nexus_google_root}/soc/stm32/stm32f4/timer/stm32_timer_route_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/timer/timer_capture.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/timer/advanced_pwm.c"
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/gpio/gpio.c"
    LIBRARIES nexus_ip_timer_headers Nexus::IOAdvancedPWM Nexus::IOTimerCapture
    INCLUDES
        "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/ip/advanced_timer" "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
        "${NEXUS_SOURCE_DIR}/arch/include" "${NEXUS_SOURCE_DIR}/io/private"
)
target_compile_options(
    nexus_stm32f4_timer_route_test
    PRIVATE
        "-include${nexus_google_root}/soc/stm32/stm32f4/timer/stm32_timer_route_model.h"
)
target_include_directories(
    nexus_stm32f4_timer_route_test
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
        "${NEXUS_CMSIS_CORE_INCLUDE_DIR}"
)
nexus_use_cmsis_core(nexus_stm32f4_timer_route_test)
target_compile_definitions(nexus_stm32f4_timer_route_test PRIVATE STM32F407xx)
