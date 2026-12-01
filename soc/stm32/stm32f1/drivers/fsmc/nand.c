/**
 * \file            nand.c
 * \brief           Bounded read-only NAND512 access on MB672 D06.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/fsmc/nand.h"
#include "dispatch_checks.h"
#include "private/hardware.h"
#include "stm32f1xx_ll_fsmc.h"
#include "system/platform.h"

#define NAND_DATA    UINT32_C(0x70000000)
#define NAND_COMMAND UINT32_C(0x70010000)
#define NAND_ADDRESS UINT32_C(0x70020000)
#define NAND_READY   (UINT32_C(1) << 6U)
#define NAND_ENABLE  FSMC_PCRx_PBKEN
#define NAND_MODES                                                             \
    (FSMC_PCRx_PWAITEN | FSMC_PCRx_PTYP | FSMC_PCRx_PWID | FSMC_PCRx_ECCEN |   \
     FSMC_PCRx_TCLR | FSMC_PCRx_TAR | FSMC_PCRx_ECCPS)

#ifndef NX_STM32F1_FSMC_NAND_READ8
#define NX_STM32F1_FSMC_NAND_READ8(address)                                    \
    (*(const volatile uint8_t*)(address))
#endif
#ifndef NX_STM32F1_FSMC_NAND_WRITE8
#define NX_STM32F1_FSMC_NAND_WRITE8(address, value)                            \
    (*(volatile uint8_t*)(address) = (uint8_t)(value))
#endif
#ifndef NX_STM32F1_FSMC_IRQ_IDLE
#define NX_STM32F1_FSMC_IRQ_IDLE()                                             \
    (NVIC_GetEnableIRQ(FSMC_IRQn) == 0U && NVIC_GetActive(FSMC_IRQn) == 0U &&  \
     NVIC_GetPendingIRQ(FSMC_IRQn) == 0U)
#endif

enum {
    POWER_GUARD_US = 11U,
    RESET_TIMEOUT_US = 2000U,
    CONTROL_TIMEOUT_US = 100U,
    POLL_LIMIT = 65535U,
    SERVICE_BYTES = 32U,
};

static GPIO_TypeDef* const ports[] = {GPIOG, GPIOD, GPIOE};

static bool hsi8(void) {
    const uint32_t run = RCC_CR_HSION | RCC_CR_HSIRDY;
    return nx_stm32f1_system_live() && (RCC->CR & run) == run &&
           (RCC->CFGR & (RCC_CFGR_SWS | RCC_CFGR_HPRE)) == 0U;
}

static bool ready(void) {
    return (GPIOD->IDR & NAND_READY) != 0U;
}

static bool bus_live(const nx_stm32f1_fsmc_nand_t* nand) {
    const uint32_t control =
        FSMC_PCRx_PTYP | FSMC_NAND_ECC_PAGE_SIZE_512BYTE |
        ((uint32_t)nand->config->tclr << FSMC_PCRx_TCLR_Pos) |
        ((uint32_t)nand->config->tar << FSMC_PCRx_TAR_Pos);
    return hsi8() && (RCC->AHBENR & RCC_AHBENR_FSMCEN) != 0U &&
           (RCC->APB2ENR & RCC_APB2ENR_IOPDEN) != 0U &&
           (FSMC_Bank2_3->PCR2 & (NAND_MODES | NAND_ENABLE)) ==
               (control | NAND_ENABLE);
}

static void command(uint8_t value) {
    NX_STM32F1_FSMC_NAND_WRITE8((uintptr_t)NAND_COMMAND, value);
}

static void address(uint8_t value) {
    NX_STM32F1_FSMC_NAND_WRITE8((uintptr_t)NAND_ADDRESS, value);
}

static uint8_t data_byte(void) {
    return NX_STM32F1_FSMC_NAND_READ8((uintptr_t)NAND_DATA);
}

static nx_time_us_t after(uint32_t delay) {
    nx_time_us_t result;
    return nx_deadline_finite_after(nx_time_now_us(), delay, &result) ==
                   NX_SUCCESS
               ? result
               : NX_DEADLINE_NEVER;
}

/** \brief Observe bounded control timing without stalling the external bus. */
static nx_result_t wait_control(const nx_stm32f1_fsmc_nand_t* nand,
                                nx_time_us_t earliest, nx_time_us_t deadline,
                                bool device_ready) {
    if (earliest == NX_DEADLINE_NEVER || deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_TIMEOUT;
    for (unsigned poll = 0U; poll < POLL_LIMIT; ++poll) {
        const nx_time_us_t now = nx_time_now_us();
        if (now >= deadline)
            return NX_ERROR_TIMEOUT;
        if (!bus_live(nand))
            return NX_ERROR_IO;
        if (now >= earliest && (!device_ready || ready()))
            return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}

static bool config_supported(const nx_stm32f1_fsmc_nand_config_t* config) {
    if (config == NULL || config->pins == NULL || config->pin_count == 0U ||
        config->pin_count > 32U || config->ready_delay_us != 2U ||
        config->tclr != 1U || config->tar != 1U)
        return false;
    const nx_nand_geometry_t* geometry = &config->geometry;
    if (geometry->page_bytes != 512U || geometry->oob_bytes != 16U ||
        geometry->pages_per_block != 32U || geometry->blocks != 4096U ||
        geometry->ecc_bytes != 512U || geometry->width != 8U ||
        geometry->column_cycles != 1U || geometry->row_cycles != 3U)
        return false;
    bool has_ready = false;
    for (size_t index = 0U; index < config->pin_count; ++index) {
        const nx_stm32f1_fsmc_pin_t* pin = &config->pins[index];
        if (pin->pin > 15U ||
            (pin->registers != GPIOG && pin->registers != GPIOD &&
             pin->registers != GPIOE))
            return false;
        if (pin->registers == GPIOD && pin->pin == 6U && !pin->deselect)
            has_ready = true;
    }
    return has_ready;
}

/** \brief Park sibling selects before connecting the NAND strobe and data bus.
 */
static nx_result_t prepare_pads(nx_stm32f1_fsmc_nand_t* nand, size_t group) {
    GPIO_TypeDef* registers = ports[group];
    uint32_t modes[2] = {0U, 0U};
    uint16_t mask = 0U, inactive = 0U;
    for (size_t index = 0U; index < nand->config->pin_count; ++index) {
        const nx_stm32f1_fsmc_pin_t* pin = &nand->config->pins[index];
        if (pin->registers != registers)
            continue;
        const uint16_t bit = (uint16_t)(1U << pin->pin);
        if ((mask & bit) != 0U)
            return NX_ERROR_INVALID;
        mask |= bit;
        if (pin->deselect)
            inactive |= bit;
        const bool ready_pad = registers == GPIOD && pin->pin == 6U;
        const uint32_t mode = pin->deselect ? 3U : ready_pad ? 4U : 11U;
        modes[pin->pin / 8U] |= mode << (4U * (pin->pin % 8U));
    }
    if (mask == 0U)
        return NX_SUCCESS;
    nx_result_t result =
        nx_stm32f1_pads_capture(&nand->pads[group], registers, mask);
    return result == NX_SUCCESS
               ? nx_stm32f1_pads_apply(&nand->pads[group], modes[0], modes[1],
                                       inactive)
               : result;
}

static bool timing_supported(nx_stm32f1_fsmc_nand_timing_t timing) {
    return timing.setup == 1U && timing.wait == 3U && timing.hold == 1U &&
           timing.hiz == 1U;
}

static FSMC_NAND_PCC_TimingTypeDef timing(nx_stm32f1_fsmc_nand_timing_t value) {
    return (FSMC_NAND_PCC_TimingTypeDef){.SetupTime = value.setup,
                                         .WaitSetupTime = value.wait,
                                         .HoldSetupTime = value.hold,
                                         .HiZSetupTime = value.hiz};
}

static bool set_bank_timing(nx_stm32f1_fsmc_nand_t* nand) {
    FSMC_NAND_TypeDef* registers = FSMC_Bank2_3;
    const FSMC_NAND_InitTypeDef mode = {
        .NandBank = FSMC_NAND_BANK2,
        .Waitfeature = FSMC_NAND_PCC_WAIT_FEATURE_DISABLE,
        .MemoryDataWidth = FSMC_NAND_PCC_MEM_BUS_WIDTH_8,
        .EccComputation = FSMC_NAND_ECC_DISABLE,
        .ECCPageSize = FSMC_NAND_ECC_PAGE_SIZE_512BYTE,
        .TCLRSetupTime = nand->config->tclr,
        .TARSetupTime = nand->config->tar,
    };
    const FSMC_NAND_PCC_TimingTypeDef common = timing(nand->config->common);
    const FSMC_NAND_PCC_TimingTypeDef attribute =
        timing(nand->config->attribute);
    if (FSMC_NAND_Init(registers, &mode) != HAL_OK ||
        FSMC_NAND_CommonSpace_Timing_Init(registers, &common,
                                          FSMC_NAND_BANK2) != HAL_OK ||
        FSMC_NAND_AttributeSpace_Timing_Init(registers, &attribute,
                                             FSMC_NAND_BANK2) != HAL_OK)
        return false;
    nx_arch_dsb();
    /* Both spaces use the same audited encoded timings in this HSI8 profile. */
    return registers->PMEM2 == UINT32_C(0x01010301) &&
           registers->PATT2 == UINT32_C(0x01010301) &&
           (registers->PCR2 & NAND_ENABLE) == 0U;
}

static nx_result_t read_id(nx_stm32f1_fsmc_nand_t* nand, uint8_t* bytes,
                           size_t count) {
    if (!ready())
        return NX_ERROR_BUSY;
    const nx_time_us_t deadline = after(CONTROL_TIMEOUT_US);
    command(0x90U);
    address(0U);
    nx_arch_dsb();
    const nx_result_t result = wait_control(
        nand, after(nand->config->ready_delay_us), deadline, false);
    if (result == NX_SUCCESS)
        for (size_t i = 0U; i < count; ++i)
            bytes[i] = data_byte();
    return result;
}

nx_result_t
nx_stm32f1_fsmc_nand_prepare(nx_stm32f1_fsmc_nand_t* nand,
                             const nx_stm32f1_fsmc_nand_config_t* config) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (nand == NULL || !config_supported(config) ||
        !timing_supported(config->common) ||
        !timing_supported(config->attribute))
        return NX_ERROR_INVALID;
    if (nand->config != NULL || (RCC->AHBENR & RCC_AHBENR_FSMCEN) != 0U ||
        !NX_STM32F1_FSMC_IRQ_IDLE())
        return NX_ERROR_BUSY;
    if (!hsi8())
        return NX_ERROR_STATE;
    nand->config = config;
    nand->clock_owned = true;
    if (!nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_FSMCEN,
                                 RCC_AHBENR_FSMCEN))
        return NX_ERROR_IO;
    FSMC_NAND_TypeDef* registers = FSMC_Bank2_3;
    nand->saved_control = registers->PCR2;
    if ((nand->saved_control & NAND_ENABLE) != 0U)
        return NX_ERROR_BUSY;
    nand->saved_common = registers->PMEM2;
    nand->saved_attribute = registers->PATT2;
    nand->bank_touched = true;
    if (!set_bank_timing(nand))
        return NX_ERROR_IO;
    for (size_t group = 0U; group < sizeof(ports) / sizeof(ports[0]); ++group) {
        const nx_result_t result = prepare_pads(nand, group);
        if (result != NX_SUCCESS)
            return result;
    }
    if (!nx_stm32f1_write_masked(&registers->PCR2, NAND_ENABLE, NAND_ENABLE) ||
        !bus_live(nand))
        return NX_ERROR_IO;
    const nx_time_us_t deadline = after(RESET_TIMEOUT_US);
    /* A warm CPU reset need not reset this device. Preserve an earlier pulse.
     */
    nx_result_t result =
        wait_control(nand, after(POWER_GUARD_US), deadline, true);
    if (result != NX_SUCCESS)
        return result;
    command(0xffU);
    nx_arch_dsb();
    nand->reset_pending = true;
    nand->guard = after(config->ready_delay_us);
    result = wait_control(nand, nand->guard, deadline, true);
    if (result != NX_SUCCESS)
        return result;
    nand->reset_pending = false;
    result = wait_control(nand, after(config->ready_delay_us), deadline, true);
    uint8_t id_bytes[2];
    if (result == NX_SUCCESS)
        result = read_id(nand, id_bytes, sizeof(id_bytes));
    if (result != NX_SUCCESS)
        return result;
    if (id_bytes[0] != 0x20U || id_bytes[1] != 0x76U)
        return NX_ERROR_UNSUPPORTED;
    nand->prepared = true;
    nand->closing = false;
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_fsmc_nand_close(nx_stm32f1_fsmc_nand_t* nand) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (nand == NULL)
        return NX_ERROR_INVALID;
    if (nand->request != NULL)
        return NX_ERROR_BUSY;
    if (nand->reset_pending) {
        if (!bus_live(nand))
            return NX_ERROR_IO;
        if (nand->guard == NX_DEADLINE_NEVER ||
            nx_time_now_us() < nand->guard || !ready())
            return NX_ERROR_BUSY;
        nand->reset_pending = false;
    }
    nand->prepared = false;
    if (nand->bank_touched) {
        FSMC_NAND_TypeDef* registers = FSMC_Bank2_3;
        if ((RCC->AHBENR & RCC_AHBENR_FSMCEN) == 0U ||
            !nx_stm32f1_write_masked(&registers->PCR2, NAND_ENABLE, 0U) ||
            !nx_stm32f1_write_masked(&registers->PMEM2, UINT32_MAX,
                                     nand->saved_common) ||
            !nx_stm32f1_write_masked(&registers->PATT2, UINT32_MAX,
                                     nand->saved_attribute) ||
            !nx_stm32f1_write_masked(&registers->PCR2, UINT32_MAX,
                                     nand->saved_control))
            return NX_ERROR_IO;
        nand->bank_touched = false;
    }
    for (size_t group = sizeof(nand->pads) / sizeof(nand->pads[0]); group > 0U;
         --group) {
        const nx_result_t result =
            nx_stm32f1_pads_restore(&nand->pads[group - 1U]);
        if (result != NX_SUCCESS)
            return result;
    }
    if (nand->clock_owned &&
        !nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_FSMCEN, 0U))
        return NX_ERROR_IO;
    nand->clock_owned = false;
    nand->config = NULL;
    return NX_SUCCESS;
}

static nx_external_bus_state_t bus_state(const void* context) {
    const nx_stm32f1_fsmc_nand_t* nand = context;
    if (nand->prepared)
        return NX_EXTERNAL_BUS_PREPARED;
    return nand->config == NULL ? NX_EXTERNAL_BUS_STOPPED
                                : NX_EXTERNAL_BUS_CLEANUP_PENDING;
}

static nx_result_t bus_stop(void* context) {
    return nx_stm32f1_fsmc_nand_close(context);
}

/** \brief Endpoint requests and payloads live in the selected internal SRAM. */
static bool storage(const nx_stm32f1_fsmc_nand_t* nand, const void* bytes,
                    size_t count, size_t alignment) {
    if (!nx_io_dispatch_span(bytes, count, alignment) ||
        nx_io_dispatch_overlap(bytes, count, nand, sizeof(*nand)) ||
        nx_io_dispatch_overlap(bytes, count, nand->config,
                               sizeof(*nand->config)))
        return false;
    const uintptr_t start = (uintptr_t)bytes;
#if UINTPTR_MAX > UINT32_MAX
    if (start > UINT32_MAX)
        return true;
#endif
    return start >= SRAM_BASE && start <= SRAM_BASE + 98304U - count;
}

static const nx_nand_geometry_t* geometry(const void* context) {
    const nx_stm32f1_fsmc_nand_t* nand = context;
    return nand->prepared ? &nand->config->geometry : NULL;
}

static nx_result_t ready_for_call(const nx_stm32f1_fsmc_nand_t* nand) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!nand->prepared || nand->closing)
        return NX_ERROR_STATE;
    if (nand->request != NULL)
        return NX_ERROR_BUSY;
    return bus_live(nand) ? NX_SUCCESS : NX_ERROR_IO;
}

static nx_result_t id(void* context, uint8_t* bytes, size_t count) {
    nx_stm32f1_fsmc_nand_t* nand = context;
    const nx_result_t result = ready_for_call(nand);
    if (result != NX_SUCCESS)
        return result;
    if (count > 2U)
        return NX_ERROR_UNSUPPORTED;
    return count != 0U && storage(nand, bytes, count, 1U)
               ? read_id(nand, bytes, count)
               : NX_ERROR_INVALID;
}

static nx_result_t status(void* context, nx_nand_status_t* output) {
    nx_stm32f1_fsmc_nand_t* nand = context;
    nx_result_t result = ready_for_call(nand);
    if (result != NX_SUCCESS)
        return result;
    if (!storage(nand, output, sizeof(*output), _Alignof(nx_nand_status_t)))
        return NX_ERROR_INVALID;
    const nx_time_us_t deadline = after(CONTROL_TIMEOUT_US);
    command(0x70U);
    nx_arch_dsb();
    result = wait_control(nand, after(nand->config->ready_delay_us), deadline,
                          false);
    if (result == NX_SUCCESS) {
        const uint8_t raw = data_byte();
        *output = (nx_nand_status_t){.ready = (raw & 0x40U) != 0U,
                                     .failed = (raw & 1U) != 0U,
                                     .write_protected = (raw & 0x80U) == 0U};
    }
    return result;
}

static bool read_storage(const nx_stm32f1_fsmc_nand_t* nand,
                         const nx_nand_request_t* request) {
    const nx_nand_geometry_t* g = &nand->config->geometry;
    const size_t bytes = request->bytes, oob = request->oob_bytes;
    if (request->page >= g->pages_per_block * g->blocks)
        return false;
    if (request->operation == NX_NAND_READ_PAGE) {
        if (bytes != g->page_bytes || !storage(nand, request->data, bytes, 1U))
            return false;
    } else if (request->data != NULL || bytes != 0U || oob == 0U) {
        return false;
    }
    if (bytes != 0U &&
        nx_io_dispatch_overlap(request, sizeof(*request), request->data, bytes))
        return false;
    if (oob == 0U)
        return request->oob == NULL;
    return oob == g->oob_bytes && storage(nand, request->oob, oob, 1U) &&
           !nx_io_dispatch_overlap(request, sizeof(*request), request->oob,
                                   oob) &&
           (bytes == 0U ||
            !nx_io_dispatch_overlap(request->data, bytes, request->oob, oob));
}

static nx_result_t submit(void* context, nx_nand_request_t* request) {
    nx_stm32f1_fsmc_nand_t* nand = context;
    nx_result_t result = ready_for_call(nand);
    if (result != NX_SUCCESS)
        return result;
    if (!storage(nand, request, sizeof(*request), _Alignof(nx_nand_request_t)))
        return NX_ERROR_INVALID;
    if (request->operation != NX_NAND_READ_PAGE &&
        request->operation != NX_NAND_READ_OOB)
        return NX_ERROR_UNSUPPORTED;
    if (request->ecc != NULL || request->ecc_count != 0U)
        return NX_ERROR_UNSUPPORTED;
    if (!read_storage(nand, request) ||
        request->base.deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    if (nx_time_now_us() >= request->base.deadline)
        return NX_ERROR_TIMEOUT;
    if (!ready())
        return NX_ERROR_BUSY;
    result = nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result != NX_SUCCESS)
        return result;
    nand->request = request;
    nand->terminal = NX_SUCCESS;
    nand->done = 0U;
    /* Read A streams page then OOB. Read C selects OOB byte zero directly. */
    command(request->operation == NX_NAND_READ_PAGE ? 0x00U : 0x50U);
    address(0U);
    for (unsigned row = 0U; row < nand->config->geometry.row_cycles; ++row)
        address((uint8_t)(request->page >> (8U * row)));
    nx_arch_dsb();
    nand->wait_ready = true;
    nand->guard = after(nand->config->ready_delay_us);
    return NX_SUCCESS;
}

static void start_drain(nx_stm32f1_fsmc_nand_t* nand, nx_result_t result) {
    if (nand->terminal == NX_SUCCESS)
        nand->terminal = result;
    if (nx_request_state(&nand->request->base) == NX_REQUEST_ACTIVE)
        (void)nx_request_transition(&nand->request->base, NX_REQUEST_DRAINING);
}

static nx_result_t cancel(void* context, nx_nand_request_t* request) {
    nx_stm32f1_fsmc_nand_t* nand = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (request == NULL || nand->request != request)
        return NX_ERROR_STATE;
    start_drain(nand, NX_ERROR_CANCELLED);
    return NX_SUCCESS;
}

static nx_result_t service(void* context) {
    nx_stm32f1_fsmc_nand_t* nand = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!nand->prepared)
        return NX_ERROR_STATE;
    nx_nand_request_t* request = nand->request;
    if (request == NULL)
        return NX_SUCCESS;
    if (!bus_live(nand)) {
        start_drain(nand, NX_ERROR_IO);
        (void)nx_request_transition(&request->base, NX_REQUEST_QUARANTINED);
        return NX_ERROR_IO;
    }
    const nx_time_us_t now = nx_time_now_us();
    if (now >= request->base.deadline)
        start_drain(nand, NX_ERROR_TIMEOUT);
    if (nand->guard == NX_DEADLINE_NEVER || now < nand->guard || !ready())
        return NX_ERROR_BUSY;
    if (nand->wait_ready) {
        nand->wait_ready = false;
        if (nand->terminal == NX_SUCCESS) {
            /* tRR follows the observation of R/B high, not the command. */
            nand->guard = after(nand->config->ready_delay_us);
            return NX_ERROR_BUSY;
        }
    }
    if (nand->terminal == NX_SUCCESS) {
        const size_t total = request->bytes + request->oob_bytes;
        for (size_t n = 0U; n < SERVICE_BYTES && nand->done < total; ++n) {
            const size_t at = nand->done++;
            uint8_t* target = at < request->bytes ? (uint8_t*)request->data + at
                                                  : (uint8_t*)request->oob +
                                                        at - request->bytes;
            *target = data_byte();
        }
        if (nx_time_now_us() >= request->base.deadline)
            start_drain(nand, NX_ERROR_TIMEOUT);
        else if (nand->done < total)
            return NX_SUCCESS;
    }
    nx_arch_dsb();
    nand->request = NULL;
    nx_request_settle(&request->base, nand->terminal,
                      nand->terminal == NX_SUCCESS ? nand->done : 0U);
    return NX_SUCCESS;
}

static nx_result_t stop(void* context) {
    nx_stm32f1_fsmc_nand_t* nand = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!nand->prepared)
        return NX_ERROR_STATE;
    nand->closing = true;
    if (nand->request != NULL)
        start_drain(nand, NX_ERROR_CANCELLED);
    return service(nand);
}

const nx_external_bus_ops_t nx_stm32f1_fsmc_nand_bus_ops = {
    .state = bus_state,
    .stop = bus_stop,
};

const nx_nand_ops_t nx_stm32f1_fsmc_nand_ops = {
    .geometry = geometry,
    .id = id,
    .status = status,
    .submit = submit,
    .cancel = cancel,
    .service = service,
    .stop = stop,
};
