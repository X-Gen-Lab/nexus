# Hosted CPU primitives plus the same optional mechanisms as Native.
# Zero reviewed Arm capabilities exclude target instructions and MMIO.
set(NX_IDF_ARCH_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/nx_arch_esp_idf.c"
    "${CMAKE_CURRENT_LIST_DIR}/../arm/cortex_m/nx_arch_cache.c"
    "${CMAKE_CURRENT_LIST_DIR}/../arm/cortex_m/nx_arch_cache_control.c"
    "${CMAKE_CURRENT_LIST_DIR}/../arm/cortex_m/nx_arch_mpu.c"
    "${CMAKE_CURRENT_LIST_DIR}/../arm/cortex_m/nx_arch_security.c"
    "${CMAKE_CURRENT_LIST_DIR}/../arm/cortex_m/nx_arch_nonsecure.c"
    "${CMAKE_CURRENT_LIST_DIR}/../arm/cortex_m/nx_arch_sleep.c"
)
if(CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND)
    list(
        APPEND NX_IDF_ARCH_SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/nx_arch_atomic_storage.c"
    )
endif()
