/**
 * \file            stm32f103rb_fault.h
 * \brief           Explicit Cortex-M3 status capture for F103RB
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_STM32F103RB_FAULT_H
#define NEXUS_STM32F103RB_FAULT_H
#include "nexus/components/fault_record.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * \brief Sample SCB status and publish one immutable first-fault record.
 * \param[in,out] record: Aligned call-owned internal SRAM. Keep writable and
 *           disjoint from the executing stack.
 * \param[in] sequence: Caller-owned identity for acknowledgement.
 * \param[in] reason: Caller-owned raw diagnostic reason.
 * \param[in] exception_return: Raw EXC_RETURN from a trusted entry, or zero.
 * \return SUCCESS, INVALID, CONTEXT or BUSY when publication is unavailable.
 * \note Privileged execution with a usable stack is required. A nested
 *       attempt cannot replace in-progress or committed data. An interrupted
 *       exclusive store may return BUSY before publication. F1 captures
 *       CFSR, HFSR, MMFAR, BFAR, SHCSR and ICSR. Address fields are zero if
 *       invalid. DFSR, AFSR and stack/frame fields remain zero. The function
 *       installs no vectors and never uses EXC_RETURN to dereference memory.
 *       Decode after Platform boot with nx_reset_record_read and
 *       nx_reset_cause. Retention through a specific reset remains a product
 *       memory placement and hardware qualification requirement.
 */
nx_result_t nx_stm32f103rb_fault_capture(volatile nx_fault_record_t* record,
                                         uint32_t sequence, uint32_t reason,
                                         uint32_t exception_return);

/** \brief Numeric evidence from a trusted pre-prologue exception entry. */
typedef struct {
    uintptr_t pointer;
    uintptr_t writable_begin;
    uintptr_t writable_end;
} nx_stm32f103rb_fault_stack_t;

/**
 * \brief Capture SCB status and an independently bounded Cortex-M3 frame.
 * \param[in,out] record: Aligned retained internal SRAM, disjoint from all
 *           executing and interrupted stack storage.
 * \param[in] sequence: Caller-owned identity for acknowledgement.
 * \param[in] reason: Caller-owned raw diagnostic reason.
 * \param[in] exception_return: EXC_RETURN saved before the C prologue.
 * \param[in] stack: Raw pre-prologue SP selected by EXC_RETURN and the exact
 *           writable stack allocation as a half-open SRAM interval.
 * \return Legacy capture results. An overlapping admitted interval is INVALID.
 * \note A frame is optional. Unproved bounds, a non-exception caller, an
 *       unsupported EXC_RETURN or stacking faults preserve only raw status.
 *       A published basic frame contains R0-R3, R12, LR, return PC and xPSR.
 *       Only the selected MSP or PSP field is populated. The handler must
 *       keep the numeric bounds authoritative and the stack readable through
 *       capture. No exception vectors or reset policy are installed.
 */
nx_result_t nx_stm32f103rb_fault_capture_stacked(
    volatile nx_fault_record_t* record, uint32_t sequence, uint32_t reason,
    uint32_t exception_return, nx_stm32f103rb_fault_stack_t stack);

#ifdef __cplusplus
}
#endif
#endif /* NEXUS_STM32F103RB_FAULT_H */
