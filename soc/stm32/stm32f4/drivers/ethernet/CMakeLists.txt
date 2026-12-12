# Selected ethernet sources and private dependencies.
nexus_controller_modes(eth_modes eth)
nexus_controller_modes(eth_frames_modes eth_frames)
if(eth_modes)
    nexus_stm32f4_gpio(nexus_soc_stm32f4)
    target_sources(
        nexus_soc_stm32f4
        PRIVATE "${CMAKE_CURRENT_LIST_DIR}/ethernet.c"
    )
    target_link_libraries(nexus_soc_stm32f4 PRIVATE nexus_ip_dwmac)
    target_link_libraries(
        nexus_stm32f4_startup_usage
        INTERFACE nexus_ip_dwmac_headers
    )
endif()
if(eth_frames_modes)
    nexus_stm32f4_gpio(nexus_soc_stm32f4)
    target_sources(
        nexus_soc_stm32f4
        PRIVATE "${CMAKE_CURRENT_LIST_DIR}/ethernet_frames.c"
    )
    target_link_libraries(nexus_soc_stm32f4 PRIVATE nexus_ip_dwmac_frames)
    target_link_libraries(
        nexus_stm32f4_startup_usage
        INTERFACE nexus_ip_dwmac_headers
    )
endif()
