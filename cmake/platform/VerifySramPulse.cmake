# Check the provider's copied single-function FMC SRAM image.
if(NOT NEXUS_FMC_SECTION MATCHES "^[a-zA-Z_][a-zA-Z0-9_]*$")
    message(FATAL_ERROR "FMC SRAM pulse verification requires its section")
endif()
# The code is copied to SRAM before the FMC launches a pulse. Reject any
# toolchain output that requires relocation or calls back into Flash.
execute_process(
    COMMAND "${NM}" -S --defined-only "${ARCHIVE}"
    OUTPUT_VARIABLE symbols
    COMMAND_ERROR_IS_FATAL ANY
)
string(REGEX MATCH "[0-9A-Fa-f]+ ([0-9A-Fa-f]+) t run_pulse" found "${symbols}")
if(NOT found)
    message(FATAL_ERROR "SRAM pulse has no sized entry")
endif()
math(EXPR body_bytes "0x${CMAKE_MATCH_1}")
execute_process(
    COMMAND "${OBJDUMP}" -h "${ARCHIVE}"
    OUTPUT_VARIABLE sections
    COMMAND_ERROR_IS_FATAL ANY
)
string(
    REGEX MATCH "${NEXUS_FMC_SECTION}[ \t]+([0-9A-Fa-f]+)"
    found
    "${sections}"
)
if(NOT found)
    message(FATAL_ERROR "SRAM pulse section is absent")
endif()
math(EXPR image_bytes "0x${CMAKE_MATCH_1}")
if(
    NOT body_bytes EQUAL image_bytes
    OR image_bytes GREATER 256
    OR image_bytes LESS 2
)
    message(FATAL_ERROR "SRAM pulse must fit as one complete function")
endif()
execute_process(
    COMMAND "${OBJDUMP}" -dr -j ${NEXUS_FMC_SECTION} "${ARCHIVE}"
    OUTPUT_VARIABLE code
    COMMAND_ERROR_IS_FATAL ANY
)
if(
    code
        MATCHES
        "R_ARM_|[ \t](mov|ldr)([a-z]*)(\\.w)?[ \t]+pc|[ \t]bl(x|[. \t])|[ \t]bx[. \t]|[ \t]tbb|[ \t]tbh"
)
    message(
        FATAL_ERROR
        "SRAM pulse may not relocate, call, or branch indirectly"
    )
endif()
# GNU objdump labels the destinations of direct branches and PC-relative
# literal loads. Only addresses within this self-contained function are valid.
string(REGEX MATCHALL "<[^>]+>" targets "${code}")
foreach(target IN LISTS targets)
    if(target STREQUAL "<run_pulse>")
        continue()
    endif()
    if(NOT target MATCHES "^<run_pulse\\+0x([0-9A-Fa-f]+)>$")
        message(
            FATAL_ERROR
            "SRAM pulse references an external target: ${target}"
        )
    endif()
    math(EXPR offset "0x${CMAKE_MATCH_1}")
    if(offset GREATER_EQUAL image_bytes)
        message(
            FATAL_ERROR
            "SRAM pulse references an address outside its image"
        )
    endif()
endforeach()
