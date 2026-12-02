/**
 * \file            iref_trim.c
 * \brief           Offline raw precision trim for the GD32 current reference
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_iref.h"
#include "gd32f4xx_rcu.h"
#include "iref.h"
#include "nexus/arch/arch.h"
#include "nexus/soc/gd32_iref_trim.h"

static nx_result_t offline(const nx_current_ref_port_t* port) {
    if (!nx_io_dispatch_span(port, sizeof(*port),
                             _Alignof(nx_current_ref_port_t)))
        return NX_ERROR_INVALID;
    if (port->ops != &nx_gd_iref_ops)
        return NX_ERROR_UNSUPPORTED;
    if (!nx_io_dispatch_span(port->context, sizeof(nx_gd_iref_t),
                             _Alignof(nx_gd_iref_t)))
        return NX_ERROR_INVALID;
    const nx_gd_iref_t* state = port->context;
    nx_result_t result = nx_gd_iref_ready(state);
    if (result != NX_SUCCESS)
        return result;
    return (state->expected & IREF_CTL_CREN) ? NX_ERROR_BUSY : NX_SUCCESS;
}

nx_result_t nx_gd32_iref_trim_write(const nx_current_ref_port_t* port,
                                    uint32_t code) {
    if (code > 31U)
        return NX_ERROR_INVALID;
    nx_result_t result = offline(port);
    if (result == NX_ERROR_IO)
        return nx_gd_iref_fault(port->context);
    if (result != NX_SUCCESS)
        return result;
    nx_gd_iref_t* state = port->context;
    const uint32_t target =
        (state->expected & ~(uint32_t)IREF_CTL_CPT) | CTL_CPT(code);
    if (target != state->expected) {
        iref_precision_trim_value_set(CTL_CPT(code));
        nx_arch_dsb();
        if (IREF_CTL != target)
            return nx_gd_iref_fault(state);
        state->expected = target;
    }
    return NX_SUCCESS;
}

nx_result_t nx_gd32_iref_trim_read(const nx_current_ref_port_t* port,
                                   uint32_t* code) {
    nx_result_t result = offline(port);
    if (result != NX_SUCCESS)
        return result;
    const size_t bytes = sizeof(*code);
    if (!nx_io_dispatch_span(code, bytes, _Alignof(uint32_t)) ||
        nx_io_dispatch_overlap(code, bytes, port, sizeof(*port)) ||
        nx_io_dispatch_overlap(code, bytes, port->ops, sizeof(*port->ops)) ||
        nx_io_dispatch_overlap(code, bytes, port->context,
                               sizeof(nx_gd_iref_t)) ||
        nx_io_dispatch_overlap(
            code, bytes, (const void*)(uintptr_t)(IREF_BASE + 0x300U), 4U) ||
        nx_io_dispatch_overlap(code, bytes, (const void*)(uintptr_t)GPIOB,
                               0x2cU) ||
        nx_io_dispatch_overlap(code, bytes, (const void*)(uintptr_t)RCU_BASE,
                               0x100U))
        return NX_ERROR_INVALID;
    const nx_gd_iref_t* state = port->context;
    const uint32_t control = IREF_CTL;
    if (control != state->expected)
        return NX_ERROR_IO;
    *code = (control & IREF_CTL_CPT) >> 8U;
    return NX_SUCCESS;
}
