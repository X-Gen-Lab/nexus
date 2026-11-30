/**
 * \file            fault_model.h
 * \brief           Inject exact Cortex-M3 fault register and storage state
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_STM32F103_FAULT_MODEL_H
#define NEXUS_STM32F103_FAULT_MODEL_H
#include "nexus/components/fault_record.h"
#include "stm32f1xx.h"

#ifdef __cplusplus
extern "C" {
#endif
extern SCB_Type f103_fault_scb;
typedef struct {
    nx_fault_record_t record;
    uint32_t frame[10];
} f103_fault_memory_t;
extern f103_fault_memory_t f103_fault_memory;
uint32_t f103_fault_read_word(const volatile uint32_t* frame, size_t index);
bool f103_fault_privileged(void);
#ifdef __cplusplus
}
#endif

#define NX_F1_FAULT_SCB        (&f103_fault_scb)
#define NX_F1_FAULT_SRAM_START ((uintptr_t)&f103_fault_memory)
#define NX_F1_FAULT_SRAM_END                                                   \
    (NX_F1_FAULT_SRAM_START + sizeof(f103_fault_memory))
#define NX_F1_FAULT_READ_WORD(frame, index)                                    \
    f103_fault_read_word((frame), (index))
#define f103_fault_storage    f103_fault_memory.record
#define nx_arch_is_privileged f103_fault_privileged
#endif /* NEXUS_STM32F103_FAULT_MODEL_H */
