# The production signature reader only substitutes the three read-only words.
nexus_google_test(nexus_gd32_uid_test
    SOURCES "${CMAKE_CURRENT_LIST_DIR}/uid_test.cpp"
        "${NEXUS_SOURCE_DIR}/soc/gd32/common/identity/chip.c"
    LIBRARIES Nexus::IO
    INCLUDES "${NEXUS_SOURCE_DIR}/arch/include" "${NEXUS_SOURCE_DIR}/io/private"
)
target_compile_options(
    nexus_gd32_uid_test
    PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/uid_model.h"
)
