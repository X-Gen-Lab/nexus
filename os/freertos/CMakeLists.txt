# CMakeLists.txt
# Explicit static-only maintained FreeRTOS CPU port source targets.
# Author: Nexus Team
set(kernel_root "${CMAKE_CURRENT_SOURCE_DIR}/../../ext/freertos")
get_filename_component(
    reviewed_patch
    "${CMAKE_CURRENT_SOURCE_DIR}/../reviewed_patch.py"
    ABSOLUTE
)
set(mpu_patch_root "${CMAKE_CURRENT_SOURCE_DIR}/mpu/patches")
set(mpu_patches
    "${mpu_patch_root}/arm_cm3_mpu-port.patch"
    "${mpu_patch_root}/arm_cm4_mpu-port.patch"
    "${mpu_patch_root}/v8-port.patch"
    "${mpu_patch_root}/v8-baseline-assembly.patch"
    "${mpu_patch_root}/v8-mainline-assembly.patch"
    "${mpu_patch_root}/v7-veneers.patch"
    "${mpu_patch_root}/v8-baseline-veneers.patch"
    "${mpu_patch_root}/v8-mainline-veneers.patch"
)
set(maintained_ports
    GCC/ARM_CM0
    GCC/ARM_CM3
    GCC/ARM_CM4F
    GCC/ARM_CM7/r0p1
    GCC/ARM_CM3_MPU
    GCC/ARM_CM4_MPU
    GCC/ARM_CM23_NTZ/non_secure
    GCC/ARM_CM33_NTZ/non_secure
    GCC/ARM_CM55_NTZ/non_secure
    GCC/ARM_CM85_NTZ/non_secure
    GCC/ARM_CM23/non_secure
    GCC/ARM_CM33/non_secure
    GCC/ARM_CM55/non_secure
    GCC/ARM_CM85/non_secure
    nexus/ARM_CM7_integer
)
if(NOT NEXUS_FREERTOS_PORT IN_LIST maintained_ports)
    message(FATAL_ERROR "Unsupported maintained FreeRTOS port contract")
endif()
if(NEXUS_FREERTOS_PORT STREQUAL "nexus/ARM_CM7_integer")
    set(port_root "${CMAKE_CURRENT_BINARY_DIR}/m7-integer-port")
    set(overlay "${CMAKE_CURRENT_SOURCE_DIR}/prepare_m7_integer.py")
    set_property(
        DIRECTORY
        APPEND
        PROPERTY
            CMAKE_CONFIGURE_DEPENDS
                "${overlay}"
                "${kernel_root}/portable/GCC/ARM_CM3/port.c"
                "${kernel_root}/portable/GCC/ARM_CM3/portmacro.h"
                "${reviewed_patch}"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/m7-integer-port.c.patch"
                "${CMAKE_CURRENT_SOURCE_DIR}/patches/m7-integer-portmacro.h.patch"
    )
    execute_process(
        COMMAND
            "${Python3_EXECUTABLE}" -B "${overlay}" --kernel-root
            "${kernel_root}" --output "${port_root}"
        RESULT_VARIABLE overlay_result
        OUTPUT_VARIABLE overlay_output
        ERROR_VARIABLE overlay_error
    )
    if(NOT overlay_result EQUAL 0)
        message(
            FATAL_ERROR
            "Integer M7 port overlay rejected: "
            "${overlay_output}${overlay_error}"
        )
    endif()
else()
    set(port_root "${kernel_root}/portable/${NEXUS_FREERTOS_PORT}")
endif()
set(port_sources "${port_root}/port.c")
set(ports_with_assembly
    GCC/ARM_CM0
    GCC/ARM_CM23_NTZ/non_secure
    GCC/ARM_CM33_NTZ/non_secure
    GCC/ARM_CM55_NTZ/non_secure
    GCC/ARM_CM85_NTZ/non_secure
)
list(
    APPEND ports_with_assembly
    GCC/ARM_CM23/non_secure
    GCC/ARM_CM33/non_secure
    GCC/ARM_CM55/non_secure
    GCC/ARM_CM85/non_secure
)
if(NEXUS_FREERTOS_PORT IN_LIST ports_with_assembly)
    list(APPEND port_sources "${port_root}/portasm.c")
endif()
if(NEXUS_OS_MEMORY_PROTECTION)
    # A reviewed derived TU grants no default unprivileged MMIO. Narrow SVC
    # veneers retain the exact two pinned implementations and no object pool.
    set(mpu_prepare "${CMAKE_CURRENT_SOURCE_DIR}/mpu/prepare_port.py")
    set(mpu_output "${CMAKE_CURRENT_BINARY_DIR}/mpu-port")
    set(mpu_veneers "${port_root}/mpu_wrappers_v2_asm.c")
    # Derive the exact pinned 70-slot header on every configuration.
    set(mpu_numbers "${kernel_root}/include/mpu_syscall_numbers.h")
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS "${mpu_numbers}"
    )
    execute_process(
        COMMAND
            "${Python3_EXECUTABLE}" -B "${mpu_prepare}" --source
            "${mpu_numbers}" --output "${mpu_output}/mpu_syscall_numbers.h"
            --numbers
        RESULT_VARIABLE mpu_result
        OUTPUT_VARIABLE mpu_stdout
        ERROR_VARIABLE mpu_stderr
    )
    if(NOT mpu_result EQUAL 0)
        message(
            FATAL_ERROR
            "MPU syscall number derivation rejected: "
            "${mpu_stdout}${mpu_stderr}"
        )
    endif()
    set_property(
        DIRECTORY
        APPEND
        PROPERTY
            CMAKE_CONFIGURE_DEPENDS
                "${mpu_prepare}"
                "${mpu_veneers}"
                "${reviewed_patch}"
                ${mpu_patches}
    )
    execute_process(
        COMMAND
            "${Python3_EXECUTABLE}" -B "${mpu_prepare}" --source
            "${mpu_veneers}" --output "${mpu_output}/veneers.c" --veneers
        RESULT_VARIABLE mpu_result
        OUTPUT_VARIABLE mpu_stdout
        ERROR_VARIABLE mpu_stderr
    )
    if(NOT mpu_result EQUAL 0)
        message(
            FATAL_ERROR
            "Narrow MPU veneer derivation rejected: "
            "${mpu_stdout}${mpu_stderr}"
        )
    endif()
    list(APPEND port_sources "${mpu_output}/veneers.c")
    set_property(
        DIRECTORY
        APPEND
        PROPERTY CMAKE_CONFIGURE_DEPENDS "${port_root}/port.c"
    )
    execute_process(
        COMMAND
            "${Python3_EXECUTABLE}" -B "${mpu_prepare}" --source
            "${port_root}/port.c" --output "${mpu_output}/port.c"
        RESULT_VARIABLE mpu_result
        OUTPUT_VARIABLE mpu_stdout
        ERROR_VARIABLE mpu_stderr
    )
    if(NOT mpu_result EQUAL 0)
        message(
            FATAL_ERROR
            "MPU bootstrap/peripheral derivation rejected: "
            "${mpu_stdout}${mpu_stderr}"
        )
    endif()
    list(REMOVE_ITEM port_sources "${port_root}/port.c")
    list(APPEND port_sources "${mpu_output}/port.c")
    if(NEXUS_FREERTOS_PORT IN_LIST ports_with_assembly)
        set_property(
            DIRECTORY
            APPEND
            PROPERTY CMAKE_CONFIGURE_DEPENDS "${port_root}/portasm.c"
        )
        execute_process(
            COMMAND
                "${Python3_EXECUTABLE}" -B "${mpu_prepare}" --source
                "${port_root}/portasm.c" --output "${mpu_output}/portasm.c"
                --assembly
            RESULT_VARIABLE mpu_result
            OUTPUT_VARIABLE mpu_stdout
            ERROR_VARIABLE mpu_stderr
        )
        if(NOT mpu_result EQUAL 0)
            message(
                FATAL_ERROR
                "MPU bootstrap assembly derivation rejected: "
                "${mpu_stdout}${mpu_stderr}"
            )
        endif()
        list(REMOVE_ITEM port_sources "${port_root}/portasm.c")
        list(APPEND port_sources "${mpu_output}/portasm.c")
    endif()
endif()
add_library(
    nx_freertos_kernel
    STATIC
    "${kernel_root}/tasks.c"
    "${kernel_root}/queue.c"
    "${kernel_root}/list.c"
    ${port_sources}
)
# The reviewed overlay lives under the consumer's binary tree. Keep the
# assertion source readable in Flash without baking in that absolute tree.
if(NEXUS_FREERTOS_PORT STREQUAL "nexus/ARM_CM7_integer")
    # Compile this source after the general source-tree prefix map, including
    # when the caller's binary directory is nested under the source checkout.
    set_property(
        SOURCE "${port_root}/port.c"
        APPEND
        PROPERTY
            COMPILE_OPTIONS
                "-fmacro-prefix-map=${port_root}/=nexus/os/freertos/m7-integer-port/"
    )
endif()
set(kernel_headers
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${kernel_root}/include"
    "${port_root}"
)
target_include_directories(nx_freertos_kernel PUBLIC ${kernel_headers})
target_link_libraries(
    nx_freertos_kernel
    PRIVATE Nexus::CoreTypes nexus_build_options
)
# Some locked CPU ports spell the exception name directly instead of using
# xPortSysTickHandler. Keep their implementation behind the same owned entry.
target_compile_definitions(
    nx_freertos_kernel
    PRIVATE SysTick_Handler=nx_freertos_kernel_tick_handler
)
if(NEXUS_OS_MEMORY_PROTECTION)
    target_include_directories(
        nx_freertos_kernel
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/mpu"
    )
endif()
if(
    NEXUS_OS_MEMORY_PROTECTION
    AND NEXUS_FREERTOS_PORT STREQUAL "GCC/ARM_CM23_NTZ/non_secure"
)
    # The locked baseline MPU SVC implementation uses unified Thumb syntax.
    target_compile_options(nx_freertos_kernel PRIVATE -masm-syntax-unified)
endif()
if(NEXUS_OS_TRUSTZONE)
    string(REGEX REPLACE "^cortex-m" "" secure_core "${NEXUS_CPU_ARCH}")
    # Matching Secure port declarations are implementation details of the
    # Nonsecure kernel; the public consumer receives no Secure config path.
    target_include_directories(
        nx_freertos_kernel
        SYSTEM
        PRIVATE "${kernel_root}/portable/GCC/ARM_CM${secure_core}/secure"
    )
endif()

add_library(nx_freertos_hooks OBJECT hooks.c)
if(NOT NEXUS_OS_TIMEBASE_LOWPOWER)
    target_sources(nx_freertos_hooks PRIVATE systick.c)
endif()
target_include_directories(nx_freertos_hooks PRIVATE ${kernel_headers})
target_link_libraries(
    nx_freertos_hooks
    PRIVATE nexus_os_wait nexus_arch nexus_owned_warnings nexus_build_options
)

add_library(nexus_os_freertos STATIC freertos.c task_runtime.c)
if(NEXUS_OS_MEMORY_PROTECTION)
    target_sources(nexus_os_freertos PRIVATE mpu/task.c mpu/layout.c)
    # Port SVC code can require this table after scanning the adapter archive.
    # Enter it directly before all static archives, without an object pool.
    add_library(
        nx_freertos_mpu_syscalls
        OBJECT
        mpu/syscalls.c
        mpu/guard.c
        mpu/guard_arm.c
    )
    target_include_directories(
        nx_freertos_mpu_syscalls
        PRIVATE ${kernel_headers}
    )
    target_link_libraries(
        nx_freertos_mpu_syscalls
        PRIVATE
            Nexus::CoreTypes
            nexus_arch
            nexus_owned_warnings
            nexus_build_options
    )
    target_include_directories(
        nx_freertos_mpu_syscalls
        BEFORE
        PRIVATE "${mpu_output}"
    )
    target_include_directories(
        nx_freertos_kernel
        BEFORE
        PRIVATE "${mpu_output}"
    )
    target_sources(
        nexus_os_freertos
        INTERFACE $<TARGET_OBJECTS:nx_freertos_mpu_syscalls>
    )
endif()
# Kernel-owned callbacks must precede static archives at the consumer link.
# Otherwise the adapter archive is scanned before tasks.c requires its hooks.
# Unreferenced default-profile sections are still removed by --gc-sections.
add_library(nx_freertos_optional_hooks OBJECT lowpower.c diagnostics.c)
target_include_directories(nx_freertos_optional_hooks PRIVATE ${kernel_headers})
target_link_libraries(
    nx_freertos_optional_hooks
    PRIVATE nexus_os_wait nexus_arch nexus_owned_warnings nexus_build_options
)
if(NEXUS_OS_MEMORY_PROTECTION)
    target_compile_definitions(
        nx_freertos_optional_hooks
        PRIVATE MPU_WRAPPERS_INCLUDED_FROM_API_FILE
    )
endif()
target_sources(
    nexus_os_freertos
    INTERFACE $<TARGET_OBJECTS:nx_freertos_optional_hooks>
)
if(NEXUS_OS_EXTERNAL_TICK)
    add_library(nx_freertos_tick OBJECT tick.c)
    target_include_directories(nx_freertos_tick PRIVATE ${kernel_headers})
    target_link_libraries(
        nx_freertos_tick
        PRIVATE Nexus::CoreTypes nexus_owned_warnings nexus_build_options
    )
    target_sources(
        nexus_os_freertos
        INTERFACE $<TARGET_OBJECTS:nx_freertos_tick>
    )
endif()
target_sources(nexus_os_freertos INTERFACE $<TARGET_OBJECTS:nx_freertos_hooks>)
target_include_directories(
    nexus_os_freertos
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(
    nexus_os_freertos
    PUBLIC nexus_os_wait nx_freertos_kernel
    PRIVATE
        Nexus::CoreTime
        Nexus::CoreFault
        nexus_arch
        nexus_owned_warnings
        nexus_build_options
)

if(NEXUS_OS_TRACE)
    target_sources(nexus_os_freertos PRIVATE stack_snapshot.c)
    target_link_libraries(nexus_os_freertos PRIVATE Nexus::StackObservation)
endif()

if(NEXUS_OS_TIMEBASE_LOWPOWER)
    target_sources(nexus_os_freertos PRIVATE timebase_lowpower.c)
    # Selected bridges need the timer ABI and port headers, not kernel objects,
    # scheduler hooks or the backend's private context and deadline helpers.
    add_library(nexus_freertos_timebase_port INTERFACE)
    target_include_directories(
        nexus_freertos_timebase_port
        INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/private/ports" ${kernel_headers}
    )
endif()
