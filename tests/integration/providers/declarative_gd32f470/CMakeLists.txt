# Explicit software-reference package; not part of the production SoC catalogue.
if(NOT NEXUS_TEST_SUPPORT)
    message(FATAL_ERROR "The GD32 reference requires explicit test support")
endif()
# The sidecar remains outside the core SDK identity and must be supplied explicitly.
if(NOT NEXUS_GD32_VENDOR_ROOT OR NOT IS_DIRECTORY "${NEXUS_GD32_VENDOR_ROOT}")
    message(FATAL_ERROR "GD32 supplier root must be supplied explicitly")
endif()
get_filename_component(gd_supplier "${NEXUS_GD32_VENDOR_ROOT}" ABSOLUTE)
file(READ "${CMAKE_CURRENT_LIST_DIR}/references.json" gd_references)
string(JSON gd_lock_name GET "${gd_references}" supplier lock)
string(JSON gd_lock_expected GET "${gd_references}" supplier sha256)
if(
    NOT gd_lock_name STREQUAL "source.lock.json"
    OR NOT EXISTS "${gd_supplier}/${gd_lock_name}"
    OR IS_SYMLINK "${gd_supplier}/${gd_lock_name}"
)
    message(FATAL_ERROR "GD32 supplier lock is missing or invalid")
endif()
file(SHA256 "${gd_supplier}/${gd_lock_name}" gd_lock_actual)
if(NOT gd_lock_actual STREQUAL gd_lock_expected)
    message(
        FATAL_ERROR
        "GD32 supplier lock identity differs from the declared reference"
    )
endif()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
execute_process(
    COMMAND
        "${Python3_EXECUTABLE}" -B
        "${NEXUS_SOURCE_DIR}/tools/nexus_tooling/vendor_source.py" --root
        "${gd_supplier}"
    RESULT_VARIABLE gd_supplier_status
    OUTPUT_VARIABLE gd_supplier_output
    ERROR_VARIABLE gd_supplier_error
)
if(NOT gd_supplier_status EQUAL 0)
    message(
        FATAL_ERROR
        "GD32 supplier payload rejected: ${gd_supplier_output}${gd_supplier_error}"
    )
endif()
file(
    GLOB_RECURSE gd_supplier_files
    CONFIGURE_DEPENDS
    "${gd_supplier}/Firmware/*"
)
set_property(
    DIRECTORY
    APPEND
    PROPERTY
        CMAKE_CONFIGURE_DEPENDS
            "${CMAKE_CURRENT_LIST_DIR}/references.json"
            "${gd_supplier}/${gd_lock_name}"
            ${gd_supplier_files}
)
# Prepared standalone consumers carry the same private implementations.
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/implementation/provider.cmake")
    set(gd_engine "${CMAKE_CURRENT_LIST_DIR}/implementation")
else()
    get_filename_component(
        gd_engine
        "${CMAKE_CURRENT_LIST_DIR}/../../../../soc/gd32/gd32f4xx"
        ABSOLUTE
    )
endif()
if(NEXUS_GD32_VERIFY_ONLY)
    return()
endif()
set(gd_target nexus_soc_gd32f470_reference)
set(gd_define GD32F470)
set(gd_sdk "${gd_supplier}/Firmware")
set(gd_startup "${gd_sdk}/CMSIS/GD/GD32F4xx/Source/GCC/startup_gd32f450_470.S")
include("${gd_engine}/provider.cmake")
