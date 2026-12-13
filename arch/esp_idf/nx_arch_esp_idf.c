/**
 * \file            nx_arch_esp_idf.c
 * \brief           Hosted IDF task and kernel-callable ISR primitives.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "freertos/FreeRTOS.h"
#include "nexus/arch/arch.h"
#include "nexus/arch/critical.h"

#ifndef NEXUS_ARCH_ESP_IDF_MODEL
#if defined(CONFIG_FREERTOS_SMP)
#error "Nexus requires the IDF FreeRTOS port, not experimental upstream SMP"
#endif
#if defined(CONFIG_IDF_TARGET_ESP32C3) || defined(CONFIG_IDF_TARGET_ESP32C6)
#if !defined(__riscv) || __riscv_xlen != 32 || configNUM_CORES != 1
#error "Nexus C3/C6 require a single RV32 application CPU"
#endif
#elif defined(CONFIG_IDF_TARGET_ESP32) || defined(CONFIG_IDF_TARGET_ESP32S3)
#if !defined(__XTENSA__) || (configNUM_CORES != 1 && configNUM_CORES != 2)
#error "Nexus ESP32/S3 require one or two Xtensa application CPUs"
#endif
#else
#error "Missing reviewed Nexus IDF CPU profile"
#endif
_Static_assert(sizeof(UBaseType_t) == sizeof(uint32_t),
               "IDF interrupt token must fit its storage");
#endif

static portMUX_TYPE s_metadata = portMUX_INITIALIZER_UNLOCKED;

void nx_arch_critical_enter(void) {
    portENTER_CRITICAL_SAFE(&s_metadata);
}

void nx_arch_critical_exit(void) {
    portEXIT_CRITICAL_SAFE(&s_metadata);
}

nx_arch_irq_state_t nx_arch_irq_save(void) {
    const nx_arch_irq_state_t previous = {portSET_INTERRUPT_MASK_FROM_ISR()};
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
    return previous;
}

void nx_arch_irq_restore(nx_arch_irq_state_t previous) {
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
    portCLEAR_INTERRUPT_MASK_FROM_ISR(previous.value);
}

bool nx_arch_irq_is_masked(void) {
    return !xPortCanYield();
}

nx_arch_irq_masks_t nx_arch_irq_masks(void) {
    const nx_arch_irq_masks_t masks = {nx_arch_irq_is_masked() ? 1u : 0u, 0, 0};
    return masks;
}

bool nx_arch_in_isr(void) {
    return xPortInIsrContext() != 0;
}

uint32_t nx_arch_exception_number(void) {
    return nx_arch_in_isr() ? UINT32_MAX : 0u;
}

bool nx_arch_is_privileged(void) {
    /* Only the IDF kernel's flat privileged execution domain is admitted. */
    return true;
}

void nx_arch_dmb(void) {
#if defined(NEXUS_ARCH_ESP_IDF_MODEL)
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#elif defined(__riscv)
    __asm__ volatile("fence iorw, iorw" ::: "memory");
#else
    __asm__ volatile("memw" ::: "memory");
#endif
}

void nx_arch_dsb(void) {
    nx_arch_dmb();
#if defined(__XTENSA__)
    __asm__ volatile("dsync" ::: "memory");
#endif
}

void nx_arch_isb(void) {
#if defined(NEXUS_ARCH_ESP_IDF_MODEL)
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#elif defined(__riscv)
    __asm__ volatile("fence.i" ::: "memory");
#else
    __asm__ volatile("isync" ::: "memory");
#endif
}

bool nx_arch_cycle_snapshot(uint32_t* cycles) {
    (void)cycles;
    return false;
}
