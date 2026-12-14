# The hosted port supplies its own IRQ and atomic operations.
set(NX_IDF_ARCH_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/nx_arch_esp_idf.c"
    "${CMAKE_CURRENT_LIST_DIR}/../nx_arch_features.c"
)
if(CONFIG_STDATOMIC_S32C1I_SPIRAM_WORKAROUND)
    list(
        APPEND NX_IDF_ARCH_SOURCES
        "${CMAKE_CURRENT_LIST_DIR}/nx_arch_atomic_storage.c"
    )
endif()
