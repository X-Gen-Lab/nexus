# The real readers use opposite halves of the documented density word.
foreach(pair IN ITEMS "gd32f403;0" "gd32f4xx;16")
    list(GET pair 0 family)
    list(GET pair 1 shift)
    set(target "nexus_${family}_identity_test")
    set(nexus_behavior_domain "soc;${family};identity")
    nexus_google_test(
        ${target}
        SOURCES
            "${CMAKE_CURRENT_LIST_DIR}/uid_test.cpp"
            "${NEXUS_SOURCE_DIR}/soc/gd32/common/identity/chip.c"
        LIBRARIES Nexus::Silicon Nexus::IOContract
        INCLUDES "${NEXUS_SOURCE_DIR}/arch/include" "${NEXUS_SOURCE_DIR}/io/private"
    )
    target_compile_definitions(
        ${target}
        PRIVATE "NX_GD32_DENSITY_SHIFT=${shift}U"
    )
    target_compile_options(
        ${target}
        PRIVATE "-include${CMAKE_CURRENT_LIST_DIR}/uid_model.h"
    )
endforeach()
