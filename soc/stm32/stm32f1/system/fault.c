/**
 * \file            fault.c
 * \brief           Explicit F103RB fault sampling
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/arch/arch.h"
#include "nexus/soc/stm32f103rb_fault.h"
#include "stm32f1xx.h"

#if !defined(STM32F103xB)
#error "Fault snapshot requires the reviewed STM32F103RB register map"
#endif

_Static_assert(
    __MPU_PRESENT == 0U,
    "SRAM frame admission assumes the exact unprotected F103RB memory map");

#ifndef NX_F1_FAULT_SCB
#define NX_F1_FAULT_SCB        SCB
#define NX_F1_FAULT_SRAM_START SRAM_BASE
#define NX_F1_FAULT_SRAM_END   (SRAM_BASE + UINT32_C(0x5000))
#endif

#ifndef NX_F1_FAULT_READ_WORD
#define NX_F1_FAULT_READ_WORD(frame, index) ((frame)[(index)])
#endif

#define XPSR_STACK_PAD (UINT32_C(1) << 9U)
#define STACKING_ERRORS                                                        \
    (SCB_CFSR_MSTKERR_Msk | SCB_CFSR_MUNSTKERR_Msk | SCB_CFSR_STKERR_Msk |     \
     SCB_CFSR_UNSTKERR_Msk)

/** \brief Keep record admission inline for a status-only linked image. */
static inline __attribute__((always_inline)) nx_result_t
record_ready(const volatile nx_fault_record_t* record) {
    if (!nx_arch_is_privileged())
        return NX_ERROR_CONTEXT;
    const uintptr_t begin = (uintptr_t)record;
    return begin < NX_F1_FAULT_SRAM_START ||
                   begin > NX_F1_FAULT_SRAM_END - sizeof(*record) ||
                   begin % _Alignof(nx_fault_record_t) != 0U
               ? NX_ERROR_INVALID
               : NX_SUCCESS;
}

/** \brief Preserve the portable layout and read validity-sensitive addresses.
 */
static inline nx_fault_capture_t
sample_status(uint32_t sequence, uint32_t reason, uint32_t exception_return) {
    const SCB_Type* const scb = NX_F1_FAULT_SCB;
    /* PM0056 requires saving the addresses before reading the validity bits. */
    const uint32_t mmfar = scb->MMFAR;
    const uint32_t bfar = scb->BFAR;
    const uint32_t cfsr = scb->CFSR;
    const uint32_t icsr = scb->ICSR;
    return (nx_fault_capture_t){
        .sequence = sequence,
        .domain = NX_FAULT_PLATFORM,
        .reason = reason,
        .flags = NX_FAULT_STATUS_VALID,
        .exception = icsr & SCB_ICSR_VECTACTIVE_Msk,
        .exception_return = exception_return,
        .status =
            {
                [0] = cfsr,
                [1] = scb->HFSR,
                [4] = (cfsr & SCB_CFSR_MMARVALID_Msk) != 0U ? mmfar : 0U,
                [5] = (cfsr & SCB_CFSR_BFARVALID_Msk) != 0U ? bfar : 0U,
                [6] = scb->SHCSR,
                [7] = icsr,
            },
    };
}

nx_result_t nx_stm32f103rb_fault_capture(volatile nx_fault_record_t* record,
                                         uint32_t sequence, uint32_t reason,
                                         uint32_t exception_return) {
    const nx_result_t ready = record_ready(record);
    if (ready != NX_SUCCESS)
        return ready;
    const nx_fault_capture_t facts =
        sample_status(sequence, reason, exception_return);
    return nx_fault_record_capture(record, &facts);
}

static bool writable_sram(nx_stm32f103rb_fault_stack_t stack) {
    return stack.writable_begin >= NX_F1_FAULT_SRAM_START &&
           stack.writable_end <= NX_F1_FAULT_SRAM_END &&
           stack.writable_begin < stack.writable_end &&
           stack.writable_begin % sizeof(uint32_t) == 0U &&
           stack.writable_end % sizeof(uint32_t) == 0U;
}

/** \brief Admit one PM0056 basic frame only after checking the fault status. */
static void copy_basic_frame(nx_fault_capture_t* facts,
                             nx_stm32f103rb_fault_stack_t stack) {
    const uint32_t exc_return = facts->exception_return;
    if (facts->exception == 0U || (facts->status[0] & STACKING_ERRORS) != 0U ||
        (facts->status[1] & SCB_HFSR_VECTTBL_Msk) != 0U ||
        (exc_return != EXC_RETURN_HANDLER &&
         exc_return != EXC_RETURN_THREAD_MSP &&
         exc_return != EXC_RETURN_THREAD_PSP) ||
        stack.pointer % sizeof(uint32_t) != 0U ||
        stack.pointer < stack.writable_begin ||
        stack.pointer > stack.writable_end)
        return;
    const size_t available =
        (stack.writable_end - stack.pointer) / sizeof(uint32_t);
    if (available < 8U)
        return;
    const volatile uint32_t* frame = (const volatile uint32_t*)stack.pointer;
    const uint32_t xpsr = NX_F1_FAULT_READ_WORD(frame, 7U);
    const bool stacked_handler = (xpsr & xPSR_ISR_Msk) != 0U;
    if ((xpsr & xPSR_T_Msk) == 0U ||
        stacked_handler != (exc_return == EXC_RETURN_HANDLER) ||
        ((xpsr & XPSR_STACK_PAD) != 0U &&
         (available < 9U || stack.pointer % (2U * sizeof(uint32_t)) != 0U)))
        return;

    for (size_t i = 0U; i < 7U; ++i)
        facts->core[i] = NX_F1_FAULT_READ_WORD(frame, i);
    facts->core[7] = xpsr;
    facts->stack_begin = (uint32_t)stack.writable_begin;
    facts->stack_end = (uint32_t)stack.writable_end;
    if (exc_return == EXC_RETURN_THREAD_PSP)
        facts->psp = (uint32_t)stack.pointer;
    else
        facts->msp = (uint32_t)stack.pointer;
    facts->flags |= NX_FAULT_CORE_VALID | NX_FAULT_STACK_VALID;
}

nx_result_t nx_stm32f103rb_fault_capture_stacked(
    volatile nx_fault_record_t* record, uint32_t sequence, uint32_t reason,
    uint32_t exception_return, nx_stm32f103rb_fault_stack_t stack) {
    const nx_result_t ready = record_ready(record);
    if (ready != NX_SUCCESS)
        return ready;
    const bool bounded = writable_sram(stack);
    const uintptr_t begin = (uintptr_t)record;
    if (bounded && begin < stack.writable_end &&
        stack.writable_begin < begin + sizeof(*record))
        return NX_ERROR_INVALID;
    nx_fault_capture_t facts =
        sample_status(sequence, reason, exception_return);
    if (bounded)
        copy_basic_frame(&facts, stack);
    return nx_fault_record_capture(record, &facts);
}
