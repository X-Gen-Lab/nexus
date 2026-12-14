# IDF FreeRTOS boundary model with real Nexus adapter and deadline logic.
find_package(Threads REQUIRED)
set(esp_os_model "${nexus_google_root}/esp_os")
nexus_google_test(nexus_esp_os_test
    SOURCES "${esp_os_model}/hosted_test.cpp"
        "${NEXUS_SOURCE_DIR}/os/freertos/freertos.c"
        "${NEXUS_SOURCE_DIR}/os/freertos/task_runtime.c"
        "${NEXUS_SOURCE_DIR}/core/src/lifecycle.c"
        "${NEXUS_SOURCE_DIR}/platform/hosted/src/hosted.c"
        "${NEXUS_SOURCE_DIR}/core/src/time.c"
    LIBRARIES Threads::Threads
    INCLUDES "${esp_os_model}"
        "${NEXUS_SOURCE_DIR}/os/esp_idf/include"
        "${NEXUS_SOURCE_DIR}/os/include"
        "${NEXUS_SOURCE_DIR}/platform/hosted/include"
        "${NEXUS_SOURCE_DIR}/core/include"
        "${NEXUS_SOURCE_DIR}/arch/include"
)
target_compile_definitions(nexus_esp_os_test PRIVATE ESP_PLATFORM)

# Run the reference entry point with one-shot failures at each release.
nexus_google_test(nexus_esp_owner_test
    SOURCES "${esp_os_model}/owner/owner_test.cpp"
        "${NEXUS_SOURCE_DIR}/tests/integration/esp_idf/main/main.c"
    LIBRARIES Nexus::MemoryRegion Nexus::CoreTime
    INCLUDES "${esp_os_model}/owner"
        "${esp_os_model}"
        "${NEXUS_SOURCE_DIR}/arch/include"
        "${NEXUS_SOURCE_DIR}/os/esp_idf/include"
        "${NEXUS_SOURCE_DIR}/os/include"
        "${NEXUS_SOURCE_DIR}/soc/espressif/advanced/include"
        "${NEXUS_SOURCE_DIR}/soc/espressif/memory/include"
        "${NEXUS_SOURCE_DIR}/integrations/esp_idf/nexus/include"
        "${NEXUS_SOURCE_DIR}/components/protocols/network/include"
)
target_compile_definitions(
    nexus_esp_owner_test
    PRIVATE ESP_PLATFORM NX_ARCH_ESP_IDF=1
)
