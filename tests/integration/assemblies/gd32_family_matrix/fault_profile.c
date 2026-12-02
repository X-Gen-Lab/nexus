/**
 * \file            fault_profile.c
 * \brief           Optional M4F exception capture for the GD32 software matrix
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/components/fault_m4_profile.h"

extern const uint32_t __nx_msp_start[];

/* The linker checks the selected profile's 2 KiB MSP before accepting it. */
static _Alignas(8) uint8_t s_emergency_stack[1024];
static volatile nx_fault_record_t s_record
    __attribute__((section(".bss.nx_matrix_fault")));

const uintptr_t nx_fault_m4_emergency_stack_top =
    (uintptr_t)(s_emergency_stack + sizeof(s_emergency_stack));
const nx_fault_m4_profile_t nx_fault_m4_profile = {
    .retained = &s_record,
    .main_stack = {.begin = __nx_msp_start, .words = 2048U / sizeof(uint32_t)},
};
