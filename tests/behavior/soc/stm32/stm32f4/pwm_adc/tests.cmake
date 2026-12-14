# The full owner sees the waveform model. Converter-only probes have a
# distinct MMIO prelude, even where their production sources coincide.
set(pwm_f4 "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4")
set(pwm_drivers "${pwm_f4}/drivers/pwm_adc")
set(pwm_includes "${pwm_f4}" "${CMAKE_CURRENT_LIST_DIR}")
add_library(nexus_f407_waveform_model OBJECT)
nexus_google_sources(nexus_f407_waveform_model STM32F4_LL
    SOURCES "${pwm_drivers}/analog.c" "${pwm_f4}/drivers/ip/av/av.c"
        "${pwm_f4}/drivers/timer/timer_waveform.c"
    LIBRARIES Nexus::CoreTime Nexus::IOFrameStream Nexus::Arch
    INCLUDES ${pwm_includes}
)
nexus_google_test(nexus_f407_pwm_adc_test STM32F4_LL
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/f407_pwm_adc_test.cpp"
        "${nexus_google_root}/io/pwm_adc_loop_test.cpp"
        "${pwm_drivers}/pwm_adc.c" "${pwm_drivers}/loop.c"
    LIBRARIES Nexus::CoreTime Nexus::IOPWMADC Nexus::IOPWMADCLoop
        Nexus::IOStream Nexus::Arch nexus_f407_waveform_model
    INCLUDES ${pwm_includes}
)
nexus_google_test(nexus_f407_power_stage_test STM32F4_LL
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/power_stage_test.cpp"
        "${pwm_drivers}/power_stage.c" "${pwm_drivers}/adc_pair.c"
        "${pwm_drivers}/single_shunt.c" "${pwm_drivers}/power_stage_dc.c"
    LIBRARIES Nexus::CoreTime Nexus::IOPowerStage Nexus::IOStream Nexus::Arch
        nexus_f407_waveform_model
    INCLUDES ${pwm_includes}
)
add_library(nexus_f407_shunt_model OBJECT)
nexus_google_sources(nexus_f407_shunt_model STM32F4_LL
    SOURCES "${pwm_drivers}/single_shunt.c"
    LIBRARIES Nexus::IOPowerStage Nexus::Arch
    INCLUDES ${pwm_includes}
)
nexus_google_test(nexus_f407_single_shunt_test STM32F4_LL
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/single_shunt_test.cpp"
    LIBRARIES Nexus::IOPowerStage Nexus::Arch nexus_f407_shunt_model
    INCLUDES ${pwm_includes}
)
nexus_google_test(nexus_f407_power_stage_dc_test STM32F4_LL
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/power_stage_dc_test.cpp"
        "${pwm_drivers}/power_stage_dc.c"
    LIBRARIES Nexus::IOPowerStage Nexus::Arch nexus_f407_shunt_model
    INCLUDES ${pwm_includes}
)
nexus_google_test(nexus_f407_adc_pair_test STM32F4_LL
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/adc_pair_test.cpp"
        "${pwm_drivers}/adc_pair.c"
    LIBRARIES Nexus::IOPowerStage Nexus::Arch
    INCLUDES ${pwm_includes}
)

set(waveform_units
    nexus_f407_pwm_adc_test
    nexus_f407_power_stage_test
    nexus_f407_waveform_model
)
foreach(
    unit
    ${waveform_units}
    nexus_f407_shunt_model
    nexus_f407_single_shunt_test
    nexus_f407_power_stage_dc_test
    nexus_f407_adc_pair_test
)
    target_include_directories(
        ${unit}
        SYSTEM
        PRIVATE "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
    )
    nexus_use_cmsis_core(${unit})
    target_compile_definitions(${unit} PRIVATE STM32F407xx NEXUS_STM32_MODEL=1)
    if(unit IN_LIST waveform_units)
        target_compile_options(
            ${unit}
            PRIVATE
                "-include${nexus_google_root}/soc/stm32/stm32f4/timer/f407_timer_waveform_model.h"
                -ffunction-sections
                -fdata-sections
        )
    else()
        target_compile_options(
            ${unit}
            PRIVATE
                "-include${nexus_google_root}/soc/stm32/stm32f4/audio_video/f407_capture_audio_model.h"
        )
    endif()
endforeach()
target_link_options(nexus_f407_pwm_adc_test PRIVATE -Wl,--gc-sections)
target_link_options(nexus_f407_power_stage_test PRIVATE -Wl,--gc-sections)
