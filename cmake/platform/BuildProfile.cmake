# The resolver owns CPU policy. Probe only already enabled compiler drivers.
include_guard(GLOBAL)

function(_nexus_record_build backend assembly resolved)
    set(profile "${NEXUS_BINARY_DIR}/build-policy/profile.json")
    set_target_properties(
        nexus_build_options
        PROPERTIES
            NEXUS_BUILD_PROFILE "${profile}"
            NEXUS_BUILD_BACKEND "${backend}"
            NEXUS_BUILD_ASSEMBLY "${assembly}"
            NEXUS_BUILD_RESOLVED "${NEXUS_CONFIG_DIR}/${resolved}"
            NEXUS_BUILD_PYTHON "${Python3_EXECUTABLE}"
            NEXUS_BUILD_WORD "${CMAKE_C_SIZEOF_DATA_PTR}"
            NEXUS_BUILD_ORDER "${CMAKE_C_BYTE_ORDER}"
    )
    # A consumer can enable CXX in a later child directory. Complete the
    # probes only once all languages of this build tree are known.
    cmake_language(
        DEFER DIRECTORY "${CMAKE_SOURCE_DIR}"
        CALL _nexus_finish_build_profile
    )
endfunction()

function(_nexus_finish_build_profile)
    get_target_property(root Nexus::Config NEXUS_SOURCE_DIR)
    set(driver "${root}/tools/measurement/build_profile.py")
    foreach(
        key
        PROFILE
        BACKEND
        ASSEMBLY
        RESOLVED
        PYTHON
        WORD
        ORDER
    )
        get_target_property(${key} Nexus::Config NEXUS_BUILD_${key})
    endforeach()
    set(arguments)
    get_target_property(warnings nexus_owned_warnings INTERFACE_COMPILE_OPTIONS)
    get_target_property(lto Nexus::Config NEXUS_LTO_REQUIRED)
    if(lto)
        list(APPEND arguments --lto)
    endif()
    get_property(enabled GLOBAL PROPERTY ENABLED_LANGUAGES)
    string(TOUPPER "${CMAKE_BUILD_TYPE}" config)
    foreach(language C CXX ASM)
        if(language IN_LIST enabled)
            set(family "${CMAKE_${language}_COMPILER_ID}")
            if(NOT family)
                # A child can enable a language without exporting its ID.
                set(family unknown)
            endif()
            set(flags
                "${CMAKE_${language}_FLAGS} ${CMAKE_${language}_FLAGS_${config}}"
            )
            list(
                APPEND arguments
                --language
                "${language}"
                "${CMAKE_${language}_COMPILER}"
                "${family}"
                "--flags=${flags}"
            )
        endif()
    endforeach()
    foreach(
        tool
        COMMAND
        MAKE_PROGRAM
        TOOLCHAIN_FILE
        AR
        RANLIB
        LINKER
        C_COMPILER_AR
        C_COMPILER_RANLIB
        OBJCOPY
        READELF
    )
        if(CMAKE_${tool} AND EXISTS "${CMAKE_${tool}}")
            list(APPEND arguments --tool "CMAKE_${tool}" "${CMAKE_${tool}}")
        endif()
    endforeach()
    if(NEXUS_ENABLE_SANITIZERS)
        list(APPEND arguments --sanitizer address,undefined)
    elseif(NEXUS_ENABLE_THREAD_SANITIZER)
        list(APPEND arguments --sanitizer thread)
    endif()
    if(NEXUS_COMPILER_CACHE)
        list(APPEND arguments --tool CCACHE "${nexus_ccache}")
    endif()
    execute_process(
        COMMAND
            "${PYTHON}" -B "${driver}" --backend "${BACKEND}" --assembly
            "${ASSEMBLY}" --tree "${CMAKE_BINARY_DIR}" --resolved "${RESOLVED}"
            --pointer-bytes "${WORD}" --byte-order "${ORDER}"
            "--diagnostics=${warnings}" --output "${PROFILE}" ${arguments}
        WORKING_DIRECTORY "${CMAKE_BINARY_DIR}"
        RESULT_VARIABLE status
        OUTPUT_VARIABLE inputs
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_VARIABLE diagnostic
    )
    if(NOT status EQUAL 0)
        _nexus_withdraw_images()
        message(FATAL_ERROR "Nexus build profile rejected:\n${diagnostic}")
    endif()
    set_property(
        DIRECTORY
        APPEND
        PROPERTY
            CMAKE_CONFIGURE_DEPENDS
                "${driver}"
                "${root}/tools/evidence/common.py"
                ${inputs}
    )
    file(SHA256 "${PROFILE}" profile_hash)
    file(
        CONFIGURE
        OUTPUT "${CMAKE_BINARY_DIR}/CMakeFiles/nexus-profile.sha256"
        CONTENT "@profile_hash@"
        @ONLY
    )
endfunction()
