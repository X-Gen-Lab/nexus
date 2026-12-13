# Author: Nexus Team
nexus_google_test(nexus_esp_memory_test
    SOURCES "${nexus_google_root}/esp_memory/memory_region_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/espressif/memory/nx_esp_memory.c"
    LIBRARIES Nexus::MemoryRegion
    INCLUDES "${nexus_google_root}/esp_memory/model"
        "${NEXUS_SOURCE_DIR}/soc/espressif/memory/include"
)
