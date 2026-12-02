# Exact F470 MAC cold code, common descriptor engine and real PHY component.
set(nexus_behavior_domain "soc;gd32f4xx;ethernet")
set(gd_dwmac "${NEXUS_SOURCE_DIR}/io/private/dwmac")
foreach(
    gd_eth_target
    IN
    ITEMS
        gd32f470_ethernet_test
        gd32f470_eth_counters_test
        gd32f470_eth_magic_test
)
    nexus_google_test(
        ${gd_eth_target}
        SOURCES
            "${CMAKE_CURRENT_LIST_DIR}/ethernet_test.cpp"
            "${gd4_soc}/drivers/ethernet/raw.c"
            "${gd_dwmac}/eth_mac.c"
        INCLUDES
            "${gd4_soc}" "${gd4_soc}/private" "${gd_dwmac}"
            "${NEXUS_SOURCE_DIR}/io/private"
        LIBRARIES Nexus::DP83848 Nexus::IO Nexus::Arch
    )
    nexus_use_cmsis_core(${gd_eth_target})
    target_include_directories(
        ${gd_eth_target}
        SYSTEM
        PRIVATE "${gd4_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd4_spl}/Include"
    )
    target_compile_definitions(
        ${gd_eth_target}
        PRIVATE GD32F470 NX_ETH_SINGLE_FRAME=1 NX_ETH_STANDARD_IFG=1
    )
    target_compile_options(
        ${gd_eth_target}
        PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
    )
endforeach()
target_sources(
    gd32f470_eth_magic_test
    PRIVATE "${gd4_soc}/drivers/ethernet/wake.c"
)
target_compile_definitions(
    gd32f470_eth_magic_test
    PRIVATE NX_GD32_ETH_MAGIC_WAKE=1
)
target_include_directories(gd32f470_eth_magic_test PRIVATE "${gd4_soc}/include")
target_sources(
    gd32f470_eth_counters_test
    PRIVATE "${gd4_soc}/drivers/ethernet/msc.c"
)
target_compile_definitions(
    gd32f470_eth_counters_test
    PRIVATE NX_ETH_HARDWARE_COUNTERS=1
)

nexus_google_test(
    gd32f470_eth_ptp_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/timestamp_test.cpp"
        "${gd4_soc}/drivers/ethernet/raw.c"
        "${gd_dwmac}/eth_frames_mac.c"
    INCLUDES
        "${gd4_soc}" "${gd4_soc}/private" "${gd_dwmac}"
        "${NEXUS_SOURCE_DIR}/io/private"
    LIBRARIES Nexus::IO Nexus::Arch
)
nexus_use_cmsis_core(gd32f470_eth_ptp_test)
target_include_directories(
    gd32f470_eth_ptp_test
    SYSTEM
    PRIVATE "${gd4_sdk}/CMSIS/GD/GD32F4xx/Include" "${gd4_spl}/Include"
)
target_compile_definitions(
    gd32f470_eth_ptp_test
    PRIVATE
        GD32F470
        NX_ETH_SINGLE_FRAME=1
        NX_ETH_STANDARD_IFG=1
        NX_GD32_ETH_PTP=1
        NX_ETH_FRAMES_VERIFY_CLOCK=nx_gd32_eth_ptp_clock_ready
)
target_compile_options(
    gd32f470_eth_ptp_test
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/model.h"
)
