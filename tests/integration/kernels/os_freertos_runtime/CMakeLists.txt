# Real kernel POSIX execution; not a native API shim or MCU memory estimate.
set(kernel_root "${NEXUS_SOURCE_DIR}/ext/freertos")
set(posix_source "${kernel_root}/portable/ThirdParty/GCC/Posix/port.c")
set(posix_patch "${CMAKE_CURRENT_SOURCE_DIR}/patches/thread-identity.patch")
file(SHA256 "${posix_patch}" posix_digest)
string(SUBSTRING "${posix_digest}" 0 12 posix_id)
# Keep the /Posix/port.c suffix used by the permanent-task fault observer.
set(posix_directory "${CMAKE_CURRENT_BINARY_DIR}/${posix_id}/Posix")
set(prepare "${CMAKE_CURRENT_SOURCE_DIR}/prepare_posix.py")
set_property(
    DIRECTORY
    APPEND
    PROPERTY
        CMAKE_CONFIGURE_DEPENDS
            "${posix_source}"
            "${prepare}"
            "${NEXUS_SOURCE_DIR}/os/reviewed_patch.py"
            "${posix_patch}"
)
file(MAKE_DIRECTORY "${posix_directory}")
execute_process(
    COMMAND
        "${Python3_EXECUTABLE}" -B "${prepare}" "${posix_source}"
        "${posix_directory}/port.c"
    COMMAND_ERROR_IS_FATAL ANY
)
# Instrument the reviewed host port without changing the upstream kernel objects.
set_property(
    SOURCE "${posix_directory}/port.c"
    APPEND
    PROPERTY
        COMPILE_OPTIONS
            "$<TARGET_PROPERTY:nexus_sanitizer_options,INTERFACE_COMPILE_OPTIONS>"
)
add_library(
    contract_freertos_posix
    STATIC
    "${kernel_root}/tasks.c"
    "${kernel_root}/queue.c"
    "${kernel_root}/list.c"
    "${posix_directory}/port.c"
)
target_include_directories(
    contract_freertos_posix
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${kernel_root}/include"
        "${kernel_root}/portable/ThirdParty/GCC/Posix"
)
# POSIX/legacy usleep declarations without predefining the upstream __USE_GNU.
target_compile_definitions(contract_freertos_posix PRIVATE _DEFAULT_SOURCE)
target_link_libraries(contract_freertos_posix PUBLIC Threads::Threads)

# The real port cancels cond-waiting threads during task reclamation. Its event
# backend must unlock on POSIX cancellation before port.c signals and joins.
add_library(contract_freertos_posix_events OBJECT posix_event.c posix_idle.c)
target_include_directories(
    contract_freertos_posix_events
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${kernel_root}/include"
        "${kernel_root}/portable/ThirdParty/GCC/Posix"
)
target_link_libraries(
    contract_freertos_posix_events
    PRIVATE Threads::Threads nexus_owned_warnings nexus_build_options
)
target_sources(
    contract_freertos_posix
    PRIVATE $<TARGET_OBJECTS:contract_freertos_posix_events>
)

add_library(
    contract_os_freertos_posix
    STATIC
    "${NEXUS_SOURCE_DIR}/os/freertos/freertos.c"
    "${NEXUS_SOURCE_DIR}/os/freertos/task_runtime.c"
)
_nexus_os_backend(contract_os_freertos_posix freertos)
target_include_directories(
    contract_os_freertos_posix
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${NEXUS_SOURCE_DIR}/os/freertos/include"
)
target_link_libraries(
    contract_os_freertos_posix
    PUBLIC contract_freertos_posix nexus_os_wait nexus_io_native
    PRIVATE Nexus::CoreFault Nexus::CoreTime
    PRIVATE nexus_arch nexus_owned_warnings nexus_build_options
)
add_library(
    contract_os_freertos_hooks
    OBJECT
    "${NEXUS_SOURCE_DIR}/os/freertos/hooks.c"
)
target_include_directories(
    contract_os_freertos_hooks
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${NEXUS_SOURCE_DIR}/os/freertos/include"
)
target_link_libraries(
    contract_os_freertos_hooks
    PRIVATE
        contract_freertos_posix
        nexus_os_wait
        nexus_arch
        nexus_sanitizer_options
        nexus_owned_warnings
)
target_sources(
    contract_os_freertos_posix
    INTERFACE $<TARGET_OBJECTS:contract_os_freertos_hooks>
)
add_executable(
    contract_os_freertos
    "${CMAKE_CURRENT_SOURCE_DIR}/../os_freertos.c"
)
target_link_libraries(
    contract_os_freertos
    PRIVATE
        contract_os_freertos_posix
        nexus_sanitizer_options
        nexus_owned_warnings
)
add_test(NAME contract_os_freertos COMMAND contract_os_freertos)
set_tests_properties(
    contract_os_freertos
    PROPERTIES TIMEOUT 30 LABELS "host;integration;kernel;freertos"
)
