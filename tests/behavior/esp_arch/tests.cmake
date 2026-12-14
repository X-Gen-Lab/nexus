# Exercise the hosted port through a narrow FreeRTOS model.
find_package(Threads REQUIRED)
nexus_google_test(
    nexus_esp_arch_test
    SOURCES
        "${nexus_google_root}/esp_arch/esp_arch_test.cpp"
        "${NEXUS_SOURCE_DIR}/arch/esp_idf/nx_arch_esp_idf.c"
    INCLUDES
        "${NEXUS_SOURCE_DIR}/arch/include"
        "${nexus_google_root}/esp_arch"
    LIBRARIES Threads::Threads
)
target_compile_definitions(
    nexus_esp_arch_test
    PRIVATE NX_ARCH_ESP_IDF=1 NEXUS_ARCH_ESP_IDF_MODEL=1
)

nexus_google_test(
    nexus_esp_atomic_test
    SOURCES
        "${nexus_google_root}/esp_arch/esp_atomic_test.cpp"
        "${NEXUS_SOURCE_DIR}/core/src/request.c"
        "${NEXUS_SOURCE_DIR}/arch/esp_idf/nx_arch_atomic_storage.c"
    INCLUDES
        "${NEXUS_SOURCE_DIR}/arch/include"
        "${NEXUS_SOURCE_DIR}/core/include"
        "${nexus_google_root}/esp_arch"
    LIBRARIES Threads::Threads
)
target_compile_definitions(
    nexus_esp_atomic_test
    PRIVATE NX_ARCH_ESP_IDF=1 NX_ARCH_IDF_PSRAM=1 NEXUS_ARCH_PSRAM_MODEL=1
)
