# The linker has written the executable before this rule starts. On rejection,
# withdraw that image so restoring a previous graph must link it again.
file(RENAME "${map}.pending" "${map}" RESULT status)
if(status STREQUAL "0")
    execute_process(COMMAND ${command} RESULT_VARIABLE status)
endif()
if(status STREQUAL "0")
    execute_process(
        COMMAND "${objcopy}" -O binary "${image}" "${binary}"
        RESULT_VARIABLE status
    )
    if(status STREQUAL "0")
        if(manifest_command)
            execute_process(COMMAND ${manifest_command} RESULT_VARIABLE status)
        else()
            set(status "missing manifest producer")
        endif()
    endif()
    if(status STREQUAL "0")
        return()
    endif()
    file(REMOVE "${report}")
endif()
file(
    REMOVE
    "${image}"
    "${binary}"
    "${map}"
    "${map}.pending"
    "${manifest}"
)
message(FATAL_ERROR "Firmware finalization failed: ${status}")
