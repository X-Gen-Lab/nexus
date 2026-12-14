nexus_google_test(nexus_stack_observation_test
    SOURCES "${nexus_google_root}/io/stack_observation_test.cpp" LIBRARIES Nexus::StackObservation
)
nexus_google_test(nexus_freertos_stack_test SOURCES "${nexus_google_root}/os/freertos_stack_test.cpp"
    "${NEXUS_SOURCE_DIR}/os/freertos/stack_snapshot.c" LIBRARIES Nexus::StackObservation
    INCLUDES "${NEXUS_SOURCE_DIR}/tests/integration/kernels/os_freertos_runtime"
        "${NEXUS_SOURCE_DIR}/os/freertos/include"
        "${NEXUS_SOURCE_DIR}/os/include" "${NEXUS_SOURCE_DIR}/arch/include"
)
target_include_directories(
    nexus_freertos_stack_test
    SYSTEM
    PRIVATE
        "${NEXUS_SOURCE_DIR}/ext/freertos/include"
        "${NEXUS_SOURCE_DIR}/ext/freertos/portable/ThirdParty/GCC/Posix"
)
