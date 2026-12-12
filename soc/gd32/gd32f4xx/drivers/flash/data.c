/**
 * \file            data.c
 * \brief           Bounded GD32F470 main-array data Flash operations
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "data.h"

#include "dispatch_checks.h"
#include "gd32f4xx_fmc.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"

#if !defined(GD32F470)
#error "FMC data-area mutation requires the reviewed GD32F470 page engine"
#endif

enum { PAGE_BYTES = 4096U, SRAM_IMAGE_BYTES = 256U };
#define FMC_ERRORS                                                             \
    (FMC_STAT_OPERR | FMC_STAT_WPERR | FMC_STAT_PGMERR | FMC_STAT_PGSERR |     \
     FMC_STAT_RDDERR)
#define FMC_FLAGS    (FMC_STAT_END | FMC_ERRORS)
#define FMC_ACTIVE   (FMC_STAT_BUSY | FMC_FLAGS)
#define FMC_MODES    (FMC_CTL_SER | FMC_CTL_PG | CTL_PSZ_WORD)
#define DATA_WP_MASK (UINT32_C(3) << 26U)

#ifndef NX_GD_FMC_MEMORY
extern uint8_t __nx_flash_image_load_end[], __nx_primary_region_start[],
    __nx_primary_region_end[];
extern const uint8_t __start_gd470_fmc_kernel[], __stop_gd470_fmc_kernel[];

#define NX_GD_FMC_MEMORY     ((const volatile uint8_t*)(uintptr_t)FLASH_BASE)
#define NX_GD_FMC_IMAGE_END  ((uintptr_t)__nx_flash_image_load_end)
#define NX_GD_FMC_UNLOCK()   fmc_unlock()
#define NX_GD_FMC_LOCK()     fmc_lock()
#define NX_GD_FMC_CLEAR(v)   (FMC_STAT = (v))
#define NX_GD_FMC_PROGRESS() ((void)0)
#define NX_GD_FMC_PULSE_TICK TIMER_CNT(TIMER1)
#define NX_GD_FMC_PARK()                                                       \
    do {                                                                       \
        for (;;) {                                                             \
            __NOP();                                                           \
        }                                                                      \
    } while (0)
#define SRAM_CODE                                                              \
    __attribute__((noinline, noclone, used, no_stack_protector,                \
                   optimize("Os"), aligned(4), section("gd470_fmc_kernel")))

static _Alignas(4) uint8_t s_pulse_image[SRAM_IMAGE_BYTES];

static bool in_sram(const void* input, size_t bytes) {
    const uintptr_t p = (uintptr_t)input;
    const uintptr_t end = (uintptr_t)__nx_primary_region_end;
    return p >= (uintptr_t)__nx_primary_region_start && p < end &&
           bytes <= end - p &&
           !nx_io_dispatch_overlap(input, bytes, s_pulse_image,
                                   sizeof s_pulse_image);
}

static bool quiet_context(void) {
    const uint32_t bus_masters = RCU_AHB1EN_DMA0EN | RCU_AHB1EN_DMA1EN |
                                 RCU_AHB1EN_IPAEN | RCU_AHB1EN_ENETEN |
                                 RCU_AHB1EN_USBHSEN;
    if ((MPU->CTRL & MPU_CTRL_ENABLE_Msk) != 0U ||
        (RCU_CTL & RCU_CTL_CKMEN) != 0U || SysTick->LOAD != 0U ||
        (SysTick->CTRL &
         (SysTick_CTRL_ENABLE_Msk | SysTick_CTRL_TICKINT_Msk)) != 0U ||
        (RCU_AHB1EN & bus_masters) != 0U ||
        (RCU_AHB2EN & RCU_AHB2EN_USBFSEN) != 0U ||
        (RCU_APB2EN & RCU_APB2EN_TLIEN) != 0U ||
        (SCB->ICSR & (SCB_ICSR_NMIPENDSET_Msk | SCB_ICSR_PENDSVSET_Msk |
                      SCB_ICSR_PENDSTSET_Msk)) != 0U) {
        return false;
    }
    /* Only the 32-bit TIMER1 timebase may be active in this bare-metal mode. */
    for (unsigned bank = 0U; bank < 3U; ++bank) {
        const uint32_t allowed =
            bank == 0U ? UINT32_C(1) << (uint32_t)TIMER1_IRQn : 0U;
        if (((NVIC->ISER[bank] | NVIC->ISPR[bank]) & ~allowed) != 0U) {
            return false;
        }
    }
    return true;
}
#define NX_GD_FMC_QUIET() quiet_context()
#else
#define SRAM_CODE
#define in_sram(p, n) nx_io_dispatch_span((p), (n), 1U)
#endif

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

static bool available(void) {
    return (FMC_STAT & FMC_ACTIVE) == 0U && FMC_CTL == FMC_CTL_LK &&
           (FMC_PECFG & FMC_PE_EN) == 0U;
}

static bool normal_options(void) {
    const uint32_t options = FMC_OBCTL0;
    /* This profile is admitted only in the default, open single-bank map.
     * RM §2.3.11: WP0 bits 10 and 11 protect the 768–1024 KiB data range.
     */
    return (options & (FMC_OBCTL0_DBS | FMC_OBCTL0_DRP | FMC_OBCTL0_BB |
                       FMC_OBCTL0_OB_START)) == 0U &&
           ((options & FMC_OBCTL0_SPC) >> 8U) == 0xaaU &&
           (options & (DATA_WP_MASK | FMC_OBCTL0_OB_LK)) ==
               (DATA_WP_MASK | FMC_OBCTL0_OB_LK);
}

static bool init_pulse(void) {
#ifndef NX_GD_FMC_LAUNCH
    const uintptr_t lo = (uintptr_t)__start_gd470_fmc_kernel;
    const uintptr_t hi = (uintptr_t)__stop_gd470_fmc_kernel;
    const uintptr_t address = (uintptr_t)s_pulse_image;
    const uintptr_t end = (uintptr_t)__nx_primary_region_end;
    if (hi <= lo || hi - lo > sizeof s_pulse_image ||
        address < (uintptr_t)__nx_primary_region_start || address >= end ||
        sizeof s_pulse_image > end - address ||
        (MPU->CTRL & MPU_CTRL_ENABLE_Msk) != 0U) {
        return false;
    }
    for (size_t i = 0; i < hi - lo; ++i) {
        s_pulse_image[i] = __start_gd470_fmc_kernel[i];
    }
    nx_arch_dsb();
    nx_arch_isb();
    for (size_t i = 0; i < hi - lo; ++i) {
        if (((const volatile uint8_t*)s_pulse_image)[i] !=
            __start_gd470_fmc_kernel[i]) {
            return false;
        }
    }
#endif
    return true;
}

nx_result_t nx_gd_fmc_data_prepare(nx_gd_fmc_data_t* state,
                                   const nx_flash_geometry_t* geometry,
                                   uint32_t code_bytes, uint32_t supply_mv) {
    if (state == NULL || geometry == NULL || supply_mv < 2600U ||
        supply_mv > 3600U || geometry->size != 1024U * 1024U ||
        code_bytes != 768U * 1024U || geometry->erase_span_count != 1U ||
        geometry->erase_spans == NULL ||
        geometry->erase_spans[0].erase_bytes != PAGE_BYTES ||
        NX_GD_FMC_IMAGE_END > (uintptr_t)FLASH_BASE + code_bytes) {
        return NX_ERROR_INVALID;
    }
    if (!task()) {
        return NX_ERROR_CONTEXT;
    }
    if (state->view.geometry != NULL) {
        return NX_ERROR_BUSY;
    }
    if (!normal_options()) {
        return NX_ERROR_PERMISSION;
    }
    if (!available()) {
        return NX_ERROR_BUSY;
    }
    if (!init_pulse()) {
        return NX_ERROR_UNSUPPORTED;
    }
    const nx_result_t result = nx_gd_fmc_read_prepare(&state->view, geometry);
    if (result == NX_SUCCESS) {
        state->data_from = code_bytes;
    }
    return result;
}

/* Use only registers, arguments and this position-independent SRAM image
 * until FMC releases the instruction and data Flash bus. The page timing
 * table gives a typical value only. If BUSY outlives the maintenance budget,
 * staying in SRAM leaves recovery to the product's reset/watchdog policy.
 */
static SRAM_CODE uint32_t run_pulse(uint32_t offset, uint32_t value,
                                    bool erase) {
    const uint32_t start = NX_GD_FMC_PULSE_TICK;
    const uint32_t limit_us = erase ? UINT32_C(1000000) : UINT32_C(1000);
    uint32_t spins = erase ? UINT32_C(16000000) : UINT32_C(32768);
#ifdef NX_GD_FMC_LAUNCH
    NX_GD_FMC_LAUNCH(offset, value, erase);
#else
    if (erase) {
        FMC_CTL = FMC_CTL_SER | FMC_CTL_START;
    } else {
        *(volatile uint32_t*)(uintptr_t)(FLASH_BASE + offset) = value;
    }
    __DSB();
#endif
    for (;;) {
        NX_GD_FMC_PROGRESS();
        const uint32_t status = FMC_STAT;
        if ((status & FMC_STAT_BUSY) == 0U && (status & FMC_FLAGS) != 0U) {
            return status;
        }
        if ((uint32_t)(NX_GD_FMC_PULSE_TICK - start) >= limit_us ||
            --spins == 0U) {
            if ((status & FMC_STAT_BUSY) == 0U) {
                return status;
            }
            NX_GD_FMC_PARK();
        }
    }
}

static nx_result_t withdraw(nx_gd_fmc_data_t* state) {
    if ((FMC_STAT & FMC_STAT_BUSY) != 0U) {
        return NX_ERROR_BUSY;
    }
    const uint32_t ctl = FMC_CTL;
    if ((ctl & ~(uint32_t)(FMC_CTL_LK | FMC_MODES)) != 0U) {
        return NX_ERROR_IO;
    }
    if ((ctl & FMC_CTL_LK) == 0U) {
        FMC_PECFG &= ~(uint32_t)FMC_PE_EN;
        FMC_CTL = 0U;
        NX_GD_FMC_CLEAR(FMC_FLAGS);
        NX_GD_FMC_LOCK();
        nx_arch_dsb();
    }
    if (!available()) {
        return NX_ERROR_IO;
    }
    state->owned = false;
    return NX_SUCCESS;
}

static nx_result_t recover(void* context) {
    nx_gd_fmc_data_t* state = context;
    if (!task()) {
        return NX_ERROR_CONTEXT;
    }
    if (state == NULL || state->view.geometry == NULL) {
        return NX_ERROR_STATE;
    }
    const nx_arch_irq_state_t irq = nx_arch_irq_save();
    const nx_result_t result = state->owned  ? withdraw(state)
                               : available() ? NX_SUCCESS
                                             : NX_ERROR_BUSY;
    nx_arch_irq_restore(irq);
    return result;
}

nx_result_t nx_gd_fmc_data_close(nx_gd_fmc_data_t* state) {
    if (!task()) {
        return NX_ERROR_CONTEXT;
    }
    if (state == NULL) {
        return NX_ERROR_INVALID;
    }
    if (state->view.geometry == NULL) {
        return NX_SUCCESS;
    }
    const nx_result_t result = recover(state);
    return result == NX_SUCCESS ? nx_gd_fmc_read_close(&state->view) : result;
}

static uint32_t load_word(uint32_t offset) {
    return *(const volatile uint32_t*)(NX_GD_FMC_MEMORY + offset);
}

static nx_result_t one_pulse(nx_gd_fmc_data_t* state, uint32_t offset,
                             uint32_t value, bool erase,
                             nx_time_us_t deadline) {
    const nx_arch_irq_state_t irq = nx_arch_irq_save();
    nx_result_t result = NX_SUCCESS;
    if (!nx_gd32_system_ready()) {
        result = NX_ERROR_STATE;
    } else if (nx_deadline_expired(deadline, nx_time_now_us())) {
        result = NX_ERROR_TIMEOUT;
    } else if (!normal_options()) {
        result = NX_ERROR_PERMISSION;
    } else if (!available() || !NX_GD_FMC_QUIET() || state->owned) {
        result = NX_ERROR_BUSY;
    } else {
        const uint32_t current = erase ? UINT32_MAX : load_word(offset);
        if (!erase && current != UINT32_MAX && current != value) {
            result = NX_ERROR_IO;
        } else if (erase || value != current) {
            state->owned = true;
            NX_GD_FMC_UNLOCK();
            nx_arch_dsb();
            if (FMC_CTL != 0U) {
                result = NX_ERROR_IO;
            } else {
                uint32_t page = 0U;
                if (erase) {
                    FMC_PEKEY = UNLOCK_PE_KEY;
                    page = FMC_PE_EN | (FLASH_BASE + offset);
                    FMC_PECFG = page;
                }
                const uint32_t mode =
                    erase ? FMC_CTL_SER : FMC_CTL_PG | CTL_PSZ_WORD;
                FMC_CTL = mode;
                nx_arch_dsb();
                if (FMC_CTL != mode ||
                    (FMC_PECFG & (FMC_PE_EN | (erase ? FMC_PE_ADDR : 0U))) !=
                        page ||
                    (FMC_STAT & FMC_ACTIVE) != 0U) {
                    result = NX_ERROR_IO;
                } else {
#ifdef NX_GD_FMC_LAUNCH
                    const uint32_t status = run_pulse(offset, value, erase);
#else
                    typedef uint32_t (*pulse_entry_t)(uint32_t, uint32_t, bool);
                    const pulse_entry_t pulse =
                        (pulse_entry_t)((uintptr_t)s_pulse_image | 1U);
                    const uint32_t status = pulse(offset, value, erase);
#endif
                    if ((status & FMC_ACTIVE) != FMC_STAT_END) {
                        result = (status & FMC_STAT_WPERR) != 0U
                                     ? NX_ERROR_PERMISSION
                                     : NX_ERROR_IO;
                    }
                }
            }
            const nx_result_t settled = withdraw(state);
            if (settled != NX_SUCCESS) {
                result = settled;
            }
        }
    }
    nx_arch_irq_restore(irq);
    return result;
}

static nx_result_t mutate(nx_gd_fmc_data_t* state, uint32_t offset,
                          const uint8_t* data, size_t bytes,
                          nx_time_us_t deadline, bool erase) {
    if (!task()) {
        return NX_ERROR_CONTEXT;
    }
    if (state == NULL || state->view.geometry == NULL) {
        return NX_ERROR_STATE;
    }
    const uint32_t step = erase ? PAGE_BYTES : sizeof(uint32_t);
    const uint32_t size = state->view.geometry->size;
    if (bytes == 0U || offset > size || bytes > size - offset ||
        offset % step != 0U || bytes % step != 0U) {
        return NX_ERROR_INVALID;
    }
    if (offset < state->data_from) {
        return NX_ERROR_PERMISSION;
    }
    if (deadline == NX_DEADLINE_NEVER) {
        return NX_ERROR_UNSUPPORTED;
    }
    if (!erase &&
        (!in_sram(data, bytes) ||
         nx_io_dispatch_overlap(data, bytes, state, sizeof(*state)))) {
        return NX_ERROR_INVALID;
    }
    for (size_t i = 0U; i < bytes; i += step) {
        const uint32_t address = offset + (uint32_t)i;
        const uint32_t value = erase ? UINT32_MAX
                                     : (uint32_t)data[i] |
                                           (uint32_t)data[i + 1U] << 8U |
                                           (uint32_t)data[i + 2U] << 16U |
                                           (uint32_t)data[i + 3U] << 24U;
        nx_result_t result = one_pulse(state, address, value, erase, deadline);
        if (result != NX_SUCCESS) {
            return result;
        }
        for (uint32_t j = 0U; j < step; j += sizeof(uint32_t)) {
            if (load_word(address + j) != value) {
                return NX_ERROR_IO;
            }
        }
        if (nx_deadline_expired(deadline, nx_time_now_us())) {
            return NX_ERROR_TIMEOUT;
        }
    }
    return NX_SUCCESS;
}

static const nx_flash_geometry_t* geometry(const void* context) {
    const nx_gd_fmc_data_t* state = context;
    return state == NULL ? NULL : state->view.geometry;
}

static nx_result_t read(const void* context, uint32_t offset, void* data,
                        size_t bytes) {
    const nx_gd_fmc_data_t* state = context;
    if (state == NULL || state->view.geometry == NULL) {
        return NX_ERROR_STATE;
    }
    if (state->owned) {
        return NX_ERROR_BUSY;
    }
    if (bytes != 0U &&
        (!in_sram(data, bytes) ||
         nx_io_dispatch_overlap(data, bytes, state, sizeof(*state)))) {
        return NX_ERROR_INVALID;
    }
    return nx_gd_fmc_read_ops.read(&state->view, offset, data, bytes);
}

static nx_result_t program(void* context, uint32_t offset, const void* data,
                           size_t bytes, nx_time_us_t deadline) {
    return mutate(context, offset, data, bytes, deadline, false);
}

static nx_result_t erase(void* context, uint32_t offset, size_t bytes,
                         nx_time_us_t deadline) {
    return mutate(context, offset, NULL, bytes, deadline, true);
}

const nx_flash_ops_t nx_gd_fmc_data_ops = {
    .geometry = geometry,
    .read = read,
    .program = program,
    .erase = erase,
    .recover = recover,
};
