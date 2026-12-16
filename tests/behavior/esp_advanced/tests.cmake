# Author: Nexus Team
set(esp_advanced_includes
    "${CMAKE_CURRENT_LIST_DIR}/model"
    "${NEXUS_SOURCE_DIR}/soc/espressif/advanced/include"
    "${NEXUS_SOURCE_DIR}/core/include"
)
add_library(nexus_esp_wave_model OBJECT)
nexus_google_sources(
    nexus_esp_wave_model
    SOURCES "${NEXUS_SOURCE_DIR}/soc/espressif/advanced/wave.c"
    INCLUDES ${esp_advanced_includes}
)
nexus_google_test(
    nexus_esp_advanced_test
    SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/advanced_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/espressif/advanced/adc.c"
        "${NEXUS_SOURCE_DIR}/soc/espressif/advanced/counter.c"
        "${NEXUS_SOURCE_DIR}/soc/espressif/advanced/twai.c"
        "${NEXUS_SOURCE_DIR}/soc/espressif/advanced/partition.c"
    INCLUDES ${esp_advanced_includes}
    LIBRARIES nexus_esp_wave_model
)

# Quarantine is permanent. Keep its static driver slot in a separate process.
nexus_google_test(
    nexus_esp_dma_teardown_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/dma_teardown_test.cpp"
    INCLUDES ${esp_advanced_includes}
    LIBRARIES nexus_esp_wave_model
)
