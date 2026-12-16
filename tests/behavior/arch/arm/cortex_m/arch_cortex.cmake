# The model observes only the ISA macro, mask registers and DWT. CPU-specific
# instruction and ABI checks still build each actual ARM profile separately.
function(nexus_cortex_model isa architecture_macro priority_mask dwt_cyccnt)
    set(name "nexus_arch_cortex_${isa}_test")
    nexus_google_test(${name} SOURCES "${nexus_google_root}/arch/arm/cortex_m/arch_cortex_test.cpp"
        "${NEXUS_SOURCE_DIR}/arch/arm/cortex_m/nx_arch_cortex_m.c"
        "${NEXUS_SOURCE_DIR}/arch/arm/cortex_m/nx_arch_cycle.c"
        INCLUDES "${NEXUS_SOURCE_DIR}/arch/include"
            "${nexus_google_root}/arch/arm/cortex_m"
    )
    target_compile_definitions(
        ${name}
        PRIVATE
            NEXUS_ARCH_CORTEX_M_MODEL
            ${architecture_macro}=1
            NEXUS_ARCH_TEST_PRIORITY_MASK=${priority_mask}
            NEXUS_ARCH_HAS_DWT_CYCCNT=${dwt_cyccnt}
    )
endfunction()

nexus_cortex_model(v6m __ARM_ARCH_6M__ 0 0)
nexus_cortex_model(v7m __ARM_ARCH_7M__ 1 1)
nexus_cortex_model(v7em __ARM_ARCH_7EM__ 1 1)
nexus_cortex_model(v8m_base __ARM_ARCH_8M_BASE__ 0 0)
nexus_cortex_model(v8m_main __ARM_ARCH_8M_MAIN__ 1 0)
nexus_cortex_model(v8_1m_main __ARM_ARCH_8_1M_MAIN__ 1 1)
