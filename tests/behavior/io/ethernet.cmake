# Production public contracts, common MAC, two SDK leaves and explicit PHY.
nexus_google_test(nexus_ethernet_api_test SOURCES "${nexus_google_root}/soc/stm32/stm32f4/ethernet/ethernet_api_test.cpp"
    LIBRARIES Nexus::IOEthernet
)
# Errata probes replace the external latch behavior in a separate process.
# Both probes exercise identical objects within a given MAC register model.
set(eth_fixture "${nexus_google_root}/soc/stm32/stm32f4/ethernet")
foreach(model nexus_eth_mac_model nexus_eth_stm32_model)
    add_library(${model} OBJECT)
    nexus_google_sources(
        ${model}
        LIBRARIES nexus_ip_dwmac Nexus::CoreTime Nexus::IOEthernet Nexus::Arch
    )
    target_compile_options(
        ${model}
        PRIVATE "-include${eth_fixture}/ethernet_model.h"
    )
endforeach()
target_sources(
    nexus_eth_stm32_model
    PRIVATE "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4/drivers/ethernet/ethernet.c"
)
function(nexus_eth_probe name model source)
    nexus_google_test(${name}
        SOURCES "${eth_fixture}/${source}.cpp"
        LIBRARIES nexus_ip_dwmac_headers Nexus::CoreTime Nexus::IOEthernet
            Nexus::Arch ${model}
    )
    target_compile_options(
        ${name}
        PRIVATE "-include${eth_fixture}/ethernet_model.h"
    )
endfunction()

nexus_eth_probe(nexus_ethernet_mac_test nexus_eth_mac_model ethernet_mac_test)
nexus_eth_probe(nexus_stm32_ethernet_test nexus_eth_stm32_model ethernet_mac_test)
block()
    set(nexus_behavior_domain "soc;stm32f4;ethernet")
    nexus_eth_probe(nexus_ethernet_raw_errata_test
        nexus_eth_mac_model ethernet_raw_errata_test
    )
    nexus_eth_probe(nexus_stm32_ethernet_raw_errata_test
        nexus_eth_stm32_model ethernet_raw_errata_test
    )
endblock()

foreach(
    unit
    nexus_eth_stm32_model
    nexus_stm32_ethernet_test
    nexus_stm32_ethernet_raw_errata_test
)
    target_include_directories(
        ${unit}
        PRIVATE "${NEXUS_SOURCE_DIR}/soc/stm32/stm32f4"
    )
    target_include_directories(
        ${unit}
        SYSTEM
        PRIVATE
            "${NEXUS_SOURCE_DIR}/vendors/st/cmsis_device_f4/Include"
            "${NEXUS_CMSIS_CORE_INCLUDE_DIR}"
    )
    nexus_use_cmsis_core(${unit})
    target_compile_definitions(${unit} PRIVATE NX_ETH_TEST_STM32 STM32F407xx)
endforeach()

nexus_google_test(nexus_ethernet_native_test SOURCES "${nexus_google_root}/soc/stm32/stm32f4/ethernet/ethernet_native_test.cpp"
    LIBRARIES nexus_ip_dwmac_headers Nexus::NativeModel Nexus::Arch
    INCLUDES
        "${NEXUS_SOURCE_DIR}/tests/support/native/drivers"
)
nexus_google_test(nexus_dp83848_test SOURCES "${nexus_google_root}/components/devices/dp83848_test.cpp"
    LIBRARIES Nexus::DP83848 Nexus::IOContract
)
