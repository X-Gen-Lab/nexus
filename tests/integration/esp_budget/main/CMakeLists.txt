if(NX_PROFILE STREQUAL "hosted_idle")
    idf_component_register(SRCS "baseline.c")
else()
    idf_component_register(SRCS "${NX_PROFILE}.c")
endif()
if(NX_PROFILE STREQUAL "scalar")
    target_sources(
        ${COMPONENT_LIB}
        PRIVATE "${NEXUS_ROOT}/components/algorithms/src/crc.c"
    )
    target_include_directories(
        ${COMPONENT_LIB}
        PRIVATE
            "${NEXUS_ROOT}/components/algorithms/include"
            "${NEXUS_ROOT}/core/include"
    )
endif()
