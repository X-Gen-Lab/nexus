# Real GD32 IPA and RCU SPL with external SRAM, terminal flags and stop proof.
foreach(
    ipa_suite
    IN
    ITEMS gd32f470_ipa_test gd32f470_ipa_compose_test gd32f470_ipa_l8_test
)
    nexus_google_test(${ipa_suite}
        SOURCES "${CMAKE_CURRENT_LIST_DIR}/ipa_test.cpp"
            "${gd4_soc}/drivers/ipa/ipa.c"
            "${gd4_spl}/Source/gd32f4xx_ipa.c"
            "${gd4_spl}/Source/gd32f4xx_rcu.c"
        LIBRARIES Nexus::CoreTime Nexus::IOImage Nexus::Arch
        INCLUDES "${gd4_soc}/private" "${gd4_soc}/drivers/ipa" "${NEXUS_SOURCE_DIR}/io/private"
    )
    nexus_use_cmsis_core(${ipa_suite})
    nexus_gd32_scs(${ipa_suite})
    target_compile_definitions(${ipa_suite} PRIVATE GD32F470)
    target_include_directories(
        ${ipa_suite}
        SYSTEM
        PRIVATE "${gd4_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd4_spl}/Include"
    )
endforeach()
target_compile_definitions(
    gd32f470_ipa_compose_test
    PRIVATE NX_GD_IPA_COMPOSE=1
)
target_sources(gd32f470_ipa_l8_test PRIVATE "${gd4_soc}/drivers/ipa/ipa_l8.c")
target_include_directories(gd32f470_ipa_l8_test PRIVATE "${gd4_soc}/include")
target_compile_definitions(
    gd32f470_ipa_l8_test
    PRIVATE NX_GD_IPA_COMPOSE=1 NX_GD_IPA_LOOKUP=1
)
set_property(
    SOURCE "${gd4_spl}/Source/gd32f4xx_ipa.c" "${gd4_spl}/Source/gd32f4xx_rcu.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
