# Real GD32 SPL with external oscillator, DRDY and analog-error observations.
nexus_google_test(
    gd32f470_entropy_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/entropy_test.cpp"
        "${gd4_soc}/drivers/entropy/entropy.c"
        "${gd4_soc}/drivers/entropy/ack.c"
        "${gd4_spl}/Source/gd32f4xx_trng.c"
        "${gd4_spl}/Source/gd32f4xx_rcu.c"
    LIBRARIES Nexus::CoreTime Nexus::IOEntropy Nexus::Arch
    INCLUDES
        "${gd4_soc}/include"
        "${gd4_soc}/private"
        "${gd4_soc}/drivers/entropy"
        "${NEXUS_SOURCE_DIR}/io/private"
)
nexus_use_cmsis_core(gd32f470_entropy_test)
nexus_gd32_scs(gd32f470_entropy_test)
target_compile_definitions(gd32f470_entropy_test PRIVATE GD32F470)
target_include_directories(
    gd32f470_entropy_test
    SYSTEM
    PRIVATE "${gd4_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd4_spl}/Include"
)
target_link_options(
    gd32f470_entropy_test
    PRIVATE "-Wl,--wrap=trng_get_true_random_data" "-Wl,--wrap=nx_gd32_trng_ack"
)
set_property(
    SOURCE "${gd4_spl}/Source/gd32f4xx_trng.c"
    APPEND
    PROPERTY COMPILE_OPTIONS -Wno-conversion
)
