# A passing recheck of the existing ELF leaves the link input unchanged.
# Ninja can then prune the link while still enforcing the new budget.
if(EXISTS "${stamp}" AND EXISTS "${image}")
    execute_process(COMMAND ${command} RESULT_VARIABLE status)
    if(manifest_command)
        if(status STREQUAL "0")
            set(expected passed)
        else()
            set(expected failed)
        endif()
        execute_process(
            COMMAND ${manifest_command} --recheck ${expected}
            RESULT_VARIABLE audit
        )
        if(status STREQUAL "0" AND audit STREQUAL "0")
            return()
        elseif(expected STREQUAL "failed" AND audit STREQUAL "3")
            # Only the bound overrun of an unchanged link is conclusive.
            # Keep the failed resource report for diagnosis.
            file(
                REMOVE
                "${image}"
                "${binary}"
                "${map}"
                "${manifest}"
                "${link_receipt}"
            )
            message(FATAL_ERROR "Firmware budget recheck failed: ${status}")
        endif()
    endif()
    file(REMOVE "${manifest}")
endif()

# New objects or a new memory layout can fix an obsolete image. The actual
# link and its post-build budget check decide the result in that case.
file(TOUCH "${stamp}")
