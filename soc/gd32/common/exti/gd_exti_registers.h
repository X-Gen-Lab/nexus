/**
 * \file gd_exti_registers.h
 * \brief Masked GPIO and EXTI readback with partial restoration checks.
 * \author Nexus Team
 */
#ifndef NX_GD_EXTI_REGISTERS_H
#define NX_GD_EXTI_REGISTERS_H
#include "nexus/arch/arch.h"
static bool update_bits(volatile uint32_t* reg, uint32_t mask, uint32_t value) {
    *reg = (*reg & ~mask) | value;
    nx_arch_dsb();
    return (*reg & mask) == value;
}
/* A partial acquisition or prior retry can leave either of these two known
 * values. */
static bool restorable(uint32_t actual, uint32_t configured, uint32_t saved) {
    return actual == configured || actual == saved;
}
#endif
