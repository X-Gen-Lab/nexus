/**
 * \file            transport.c
 * \brief           Bounded F103ZE SDIO command and single-sector data paths
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "transport.h"

#include "nexus_config.h"
#include "private/hardware.h"
#include "system/platform.h"
#include <string.h>

#if !defined(STM32F103xE) ||                                                   \
    (!defined(NEXUS_CMSIS_HOST_MODEL) &&                                       \
     (NEXUS_CORE_HZ != 8000000U || NEXUS_CLOCK_APB2_HZ != 8000000U))
#error "This SDIO transport requires the reviewed F103xE HSI8 clock plan"
#endif

#ifndef NX_STM32F1_SDIO_FIFO_READ
#define NX_STM32F1_SDIO_FIFO_READ() (SDIO->FIFO)
#endif

enum {
    HOST_CLOSED,
    HOST_GATE,
    HOST_LIVE,
    HOST_DRAIN,
    IDENT_DIV = 20U,
    SECTOR_BYTES = 512U,
    SECTOR_WORDS = SECTOR_BYTES / sizeof(uint32_t),
    CONTROL_US = 2U,
    POLL_LIMIT = 65535U,
    WRITE_TIMEOUT_CYCLES = 363636U,
};

#define IDENT_CLOCK (SDIO_CLKCR_CLKEN | IDENT_DIV)
#if defined(NX_STM32F1_SDIO_4BIT)
#define IDENT_WIDTH_MASK ((uint32_t)SDIO_CLKCR_WIDBUS_0)
#else
#define IDENT_WIDTH_MASK UINT32_C(0)
#endif

#define HOST_ACTIVE (SDIO_STA_CMDACT | SDIO_STA_TXACT | SDIO_STA_RXACT)
#define COMMAND_FLAGS                                                          \
    (SDIO_STA_CTIMEOUT | SDIO_STA_CCRCFAIL | SDIO_STA_CMDREND |                \
     SDIO_STA_CMDSENT)
#define DATA_ERRORS                                                            \
    (SDIO_STA_DCRCFAIL | SDIO_STA_DTIMEOUT | SDIO_STA_TXUNDERR |               \
     SDIO_STA_RXOVERR | SDIO_STA_STBITERR)
#define DATA_FLAGS (DATA_ERRORS | SDIO_STA_DATAEND | SDIO_STA_DBCKEND)
#define RX_CONTROL                                                             \
    (SDIO_DCTRL_DTEN | SDIO_DCTRL_DTDIR | (9U << SDIO_DCTRL_DBLOCKSIZE_Pos))
#define TX_CONTROL (SDIO_DCTRL_DTEN | (9U << SDIO_DCTRL_DBLOCKSIZE_Pos))

#if defined(NX_STM32F1_SDIO_DATA_IRQ)
#define DATA_IRQ_FLAGS ((uint32_t)(DATA_ERRORS | SDIO_STA_DBCKEND))
_Static_assert(SDIO_IRQn == 49, "Reviewed F103ZE SDIO vector");
_Static_assert(DATA_IRQ_FLAGS == (SDIO_MASK_DCRCFAILIE | SDIO_MASK_DTIMEOUTIE |
                                  SDIO_MASK_TXUNDERRIE | SDIO_MASK_RXOVERRIE |
                                  SDIO_MASK_STBITERRIE | SDIO_MASK_DBCKENDIE),
               "SDIO data status and interrupt mask bit positions");
#endif

/* ES0340: six parent cycles must be shorter than one 32-bit wire word. */
_Static_assert(6U < 32U * (IDENT_DIV + 2U), "SDIO one-bit TX underrun window");
#if defined(NX_STM32F1_SDIO_4BIT)
_Static_assert(6U < (32U / 4U) * (IDENT_DIV + 2U),
               "SDIO four-bit TX underrun window");
#endif

typedef struct {
    nx_time_us_t deadline;
    uint32_t remaining;
} sdio_budget_t;

static bool budget_step(sdio_budget_t* budget) {
    if (budget->remaining == 0U ||
        nx_deadline_expired(budget->deadline, nx_time_now_us()))
        return false;
    --budget->remaining;
    return true;
}

/** \brief Space control writes across the HCLK and PCLK2 clock boundaries.
 * \note At HSI8 one full microsecond exceeds seven HCLK cycles. A further
 *       tick accounts for the floor-microsecond timestamp.
 */
nx_result_t nx_stm32f1_sdio_startup_clocks(nx_time_us_t deadline) {
    nx_time_us_t ready;
    if (nx_deadline_finite_after(nx_time_now_us(), 2001U, &ready) !=
            NX_SUCCESS ||
        ready >= deadline)
        return NX_ERROR_TIMEOUT;
    /* At about 364 kHz even 74 clocks fit within this bounded window. */
    for (unsigned i = 0U; i < POLL_LIMIT; ++i) {
        nx_time_us_t now = nx_time_now_us();
        if (now >= deadline)
            return NX_ERROR_TIMEOUT;
        if (now >= ready)
            return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}

static nx_result_t control_wait(sdio_budget_t* budget) {
    const nx_time_us_t start = nx_time_now_us();
    nx_time_us_t settled;
    if (nx_deadline_finite_after(start, CONTROL_US, &settled) != NX_SUCCESS)
        return NX_ERROR_TIMEOUT;
    do {
        if (!budget_step(budget))
            return NX_ERROR_TIMEOUT;
    } while (nx_time_now_us() < settled);
    return NX_SUCCESS;
}

static nx_result_t valid_call(const nx_stm32f1_sdio_t* host,
                              nx_time_us_t deadline) {
    if (host == NULL || host->phase > HOST_DRAIN ||
        deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    return nx_deadline_expired(deadline, nx_time_now_us()) ? NX_ERROR_TIMEOUT
                                                           : NX_SUCCESS;
}

static bool clear_status(uint32_t flags) {
    NX_STM32F1_WRITE(&SDIO->ICR, flags);
    nx_arch_dsb();
    return (SDIO->STA & flags) == 0U;
}

static bool host_idle(void) {
    return (SDIO->STA & HOST_ACTIVE) == 0U;
}

#if defined(NX_STM32F1_SDIO_DATA_IRQ)
nx_result_t nx_stm32f1_sdio_data_irq_prepare(nx_stm32f1_sdio_t* host,
                                             uint8_t priority) {
    if (priority >= (1U << __NVIC_PRIO_BITS))
        return NX_ERROR_INVALID;
    if (host->irq_owned || NVIC_GetEnableIRQ(SDIO_IRQn) ||
        NVIC_GetPendingIRQ(SDIO_IRQn) || NVIC_GetActive(SDIO_IRQn))
        return NX_ERROR_BUSY;

    host->previous_priority = (uint8_t)NVIC_GetPriority(SDIO_IRQn);
    host->irq_owned = true;
    NVIC_SetPriority(SDIO_IRQn, priority);
    return NVIC_GetPriority(SDIO_IRQn) == priority ? NX_SUCCESS : NX_ERROR_IO;
}

static bool data_irq_start(nx_stm32f1_sdio_t* host) {
    const nx_arch_irq_state_t saved = nx_arch_irq_save();
    bool ready = false;
    if (SDIO->MASK == 0U && !NVIC_GetEnableIRQ(SDIO_IRQn) &&
        !NVIC_GetPendingIRQ(SDIO_IRQn) && !NVIC_GetActive(SDIO_IRQn)) {
        host->data_irq_seen = false;
        NX_STM32F1_WRITE(&SDIO->MASK, DATA_IRQ_FLAGS);
        nx_arch_dsb();
        if (SDIO->MASK == DATA_IRQ_FLAGS) {
            NVIC_EnableIRQ(SDIO_IRQn);
            ready = NVIC_GetEnableIRQ(SDIO_IRQn) != 0U;
        }
    }
    nx_arch_irq_restore(saved);
    return ready;
}

void nx_stm32f1_sdio_data_irq(nx_stm32f1_sdio_t* host) {
    if (!host->irq_owned || (RCC->AHBENR & RCC_AHBENR_SDIOEN) == 0U ||
        (SDIO->STA & SDIO->MASK & DATA_IRQ_FLAGS) == 0U)
        return;
    /* DBCKEND follows the CRC; DATAEND only observes the byte counter. */
    NX_STM32F1_WRITE(&SDIO->MASK, 0U);
    nx_arch_dsb();
    if (SDIO->MASK != 0U)
        NVIC_DisableIRQ(SDIO_IRQn);
    host->data_irq_seen = true;
}

static bool data_irq_stop(nx_stm32f1_sdio_t* host) {
    if (!host->irq_owned)
        return true;

    NVIC_DisableIRQ(SDIO_IRQn);
    const bool clocked = (RCC->AHBENR & RCC_AHBENR_SDIOEN) != 0U;
    if (clocked && SDIO->MASK != 0U)
        NX_STM32F1_WRITE(&SDIO->MASK, 0U);
    nx_arch_dsb();
    if ((clocked && SDIO->MASK != 0U) || NVIC_GetEnableIRQ(SDIO_IRQn) ||
        NVIC_GetActive(SDIO_IRQn))
        return false;
    NVIC_ClearPendingIRQ(SDIO_IRQn);
    nx_arch_dsb();
    if (NVIC_GetPendingIRQ(SDIO_IRQn))
        return false;
    host->data_irq_seen = false;
    return true;
}

nx_result_t nx_stm32f1_sdio_data_irq_release(nx_stm32f1_sdio_t* host) {
    if (!host->irq_owned)
        return NX_SUCCESS;
    if (host->phase != HOST_CLOSED || !data_irq_stop(host))
        return NX_ERROR_IO;
    NVIC_SetPriority(SDIO_IRQn, host->previous_priority);
    if (NVIC_GetPriority(SDIO_IRQn) != host->previous_priority)
        return NX_ERROR_IO;
    host->irq_owned = false;
    return NX_SUCCESS;
}
#endif

static nx_result_t release_gate(nx_stm32f1_sdio_t* host) {
    if (!nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_SDIOEN, 0U))
        return NX_ERROR_IO;
    host->phase = HOST_CLOSED;
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_sdio_open(nx_stm32f1_sdio_t* host,
                                 nx_time_us_t deadline) {
    nx_result_t result = valid_call(host, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (host->phase != HOST_CLOSED || !nx_stm32f1_system_live())
        return NX_ERROR_STATE;
    if ((RCC->AHBENR & RCC_AHBENR_SDIOEN) != 0U)
        return NX_ERROR_BUSY;

    host->phase = HOST_GATE;
    if (!nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_SDIOEN,
                                 RCC_AHBENR_SDIOEN))
        return NX_ERROR_IO;
    if (!host_idle() || SDIO->POWER != 0U || SDIO->CLKCR != 0U ||
        SDIO->CMD != 0U || SDIO->DCTRL != 0U || SDIO->MASK != 0U ||
        (SDIO->STA & SDIO_STA_RXDAVL) != 0U) {
        result = release_gate(host);
        return result == NX_SUCCESS ? NX_ERROR_BUSY : result;
    }

    sdio_budget_t budget = {deadline, POLL_LIMIT};
    host->phase = HOST_DRAIN;
    if (!nx_stm32f1_write_masked(&SDIO->POWER, SDIO_POWER_PWRCTRL,
                                 SDIO_POWER_PWRCTRL))
        return NX_ERROR_IO;
    result = control_wait(&budget);
    if (result != NX_SUCCESS)
        return result;
    NX_STM32F1_WRITE(&SDIO->CLKCR, SDIO_CLKCR_CLKEN | IDENT_DIV);
    nx_arch_dsb();
    if (SDIO->CLKCR != (SDIO_CLKCR_CLKEN | IDENT_DIV))
        return NX_ERROR_IO;
    result = control_wait(&budget);
    if (result == NX_SUCCESS)
        host->phase = HOST_LIVE;
    return result;
}

static nx_result_t command(uint8_t index, uint32_t argument,
                           nx_stm32f1_sdio_response_t response,
                           nx_stm32f1_sdio_reply_t* reply,
                           sdio_budget_t* budget) {
    nx_result_t result = control_wait(budget);
    if (result != NX_SUCCESS)
        return result;
    if (!clear_status(COMMAND_FLAGS))
        return NX_ERROR_IO;
    NX_STM32F1_WRITE(&SDIO->ARG, argument);
    const uint32_t wait_response = response == NX_STM32F1_SDIO_NONE ? 0U
                                   : response == NX_STM32F1_SDIO_LONG
                                       ? SDIO_CMD_WAITRESP
                                       : SDIO_CMD_WAITRESP_0;
    NX_STM32F1_WRITE(&SDIO->CMD,
                     (uint32_t)index | wait_response | SDIO_CMD_CPSMEN);

    uint32_t status;
    do {
        if (!budget_step(budget))
            return NX_ERROR_TIMEOUT;
        status = SDIO->STA;
    } while ((status & COMMAND_FLAGS) == 0U ||
             (status & SDIO_STA_CMDACT) != 0U);
    if (!clear_status(status & COMMAND_FLAGS))
        return NX_ERROR_IO;
    if ((status & SDIO_STA_CTIMEOUT) != 0U)
        return NX_ERROR_TIMEOUT;

    if (response == NX_STM32F1_SDIO_NONE)
        return (status & SDIO_STA_CMDSENT) != 0U ? NX_SUCCESS : NX_ERROR_IO;

    const uint32_t expected = response == NX_STM32F1_SDIO_OCR
                                  ? SDIO_STA_CMDREND | SDIO_STA_CCRCFAIL
                                  : SDIO_STA_CMDREND;
    if ((status & expected) == 0U ||
        ((status & SDIO_STA_CCRCFAIL) != 0U &&
         response != NX_STM32F1_SDIO_OCR) ||
        (response == NX_STM32F1_SDIO_SHORT &&
         (SDIO->RESPCMD & SDIO_RESPCMD_RESPCMD) != index))
        return NX_ERROR_IO;
    const bool long_reply = response == NX_STM32F1_SDIO_LONG;
    *reply = (nx_stm32f1_sdio_reply_t){
        {SDIO->RESP1, long_reply ? SDIO->RESP2 : 0U,
         long_reply ? SDIO->RESP3 : 0U, long_reply ? SDIO->RESP4 : 0U}};
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_sdio_command(nx_stm32f1_sdio_t* host, uint8_t index,
                                    uint32_t argument,
                                    nx_stm32f1_sdio_response_t response,
                                    nx_stm32f1_sdio_reply_t* reply,
                                    nx_time_us_t deadline) {
    nx_result_t result = valid_call(host, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (index > 63U || (unsigned)response > NX_STM32F1_SDIO_LONG ||
        (response != NX_STM32F1_SDIO_NONE && reply == NULL))
        return NX_ERROR_INVALID;
    if (host->phase != HOST_LIVE || !nx_stm32f1_system_live())
        return NX_ERROR_STATE;
    if ((RCC->AHBENR & RCC_AHBENR_SDIOEN) == 0U)
        return NX_ERROR_IO;
    if (!host_idle() || SDIO->DCTRL != 0U)
        return NX_ERROR_BUSY;
    sdio_budget_t budget = {deadline, POLL_LIMIT};
    result = command(index, argument, response, reply, &budget);
    if (!host_idle())
        host->phase = HOST_DRAIN;
    return result;
}

static nx_result_t receive_words(uint8_t* data, sdio_budget_t* budget) {
    size_t count = 0U;
    do {
        if (!budget_step(budget))
            return NX_ERROR_TIMEOUT;
        const uint32_t status = SDIO->STA;
        if ((status & DATA_ERRORS) != 0U)
            return (status & SDIO_STA_DTIMEOUT) != 0U ? NX_ERROR_TIMEOUT
                                                      : NX_ERROR_IO;
        if ((status & SDIO_STA_RXDAVL) != 0U) {
            if (count == SECTOR_WORDS)
                return NX_ERROR_IO;
            uint32_t word = NX_STM32F1_SDIO_FIFO_READ();
            memcpy(data + count * sizeof(word), &word, sizeof(word));
            ++count;
        } else if ((status & (SDIO_STA_DATAEND | SDIO_STA_RXACT)) ==
                   SDIO_STA_DATAEND) {
            if (count != SECTOR_WORDS || SDIO->DCOUNT != 0U)
                return NX_ERROR_IO;
            /* DATAEND is only the counter; DBCKEND proves the block CRC. */
            if ((status & SDIO_STA_DBCKEND) != 0U)
                return NX_SUCCESS;
        }
    } while (true);
}

#if defined(NX_STM32F1_SDIO_DMA)
#define DMA_FLAGS ((uint32_t)(DMA_ISR_TCIF4 | DMA_ISR_HTIF4 | DMA_ISR_TEIF4))
#define DMA_ACK                                                                \
    ((uint32_t)(DMA_IFCR_CTCIF4 | DMA_IFCR_CHTIF4 | DMA_IFCR_CTEIF4))
#define DMA_MODE ((uint32_t)(DMA_CCR_MINC | DMA_CCR_PSIZE_1 | DMA_CCR_MSIZE_1))

static bool dma_clocked(void) {
    return (RCC->AHBENR & RCC_AHBENR_DMA2EN) != 0U;
}

static bool dma_lane_idle(void) {
    return DMA2_Channel4->CCR == 0U && DMA2_Channel4->CNDTR == 0U &&
           DMA2_Channel4->CPAR == 0U && DMA2_Channel4->CMAR == 0U &&
           (DMA2->ISR & DMA_FLAGS) == 0U;
}

nx_result_t nx_stm32f1_sdio_dma_prepare(nx_stm32f1_sdio_t* host,
                                        nx_stm32f1_sdio_dma_mode_t mode) {
    if (!dma_clocked()) {
        host->dma_gate_owned = true;
        if (!nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_DMA2EN,
                                     RCC_AHBENR_DMA2EN))
            return NX_ERROR_IO;
    }
    if (!dma_lane_idle())
        return NX_ERROR_BUSY;
    host->dma_mode = (uint8_t)mode;
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_sdio_dma_release(nx_stm32f1_sdio_t* host) {
    if (host->dma_armed || (host->dma_mode != NX_STM32F1_SDIO_DMA_OFF &&
                            (!dma_clocked() || !dma_lane_idle())))
        return NX_ERROR_IO;
    if (host->dma_gate_owned &&
        !nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_DMA2EN, 0U))
        return NX_ERROR_IO;
    host->dma_mode = NX_STM32F1_SDIO_DMA_OFF;
    host->dma_gate_owned = false;
    return NX_SUCCESS;
}

static bool dma_arm(nx_stm32f1_sdio_t* host, const void* data,
                    uint32_t direction) {
    const uintptr_t address = (uintptr_t)data;
#if !defined(NEXUS_CMSIS_HOST_MODEL)
    /* F103ZE's one SRAM bank is reachable by DMA2. */
    if (address < UINT32_C(0x20000000) ||
        address > UINT32_C(0x20010000) - SECTOR_BYTES)
        return false;
#endif
    if (!dma_clocked() || !dma_lane_idle() || host->dma_armed)
        return false;
    host->dma_armed = true;
    const uint32_t peripheral = (uint32_t)(uintptr_t)&SDIO->FIFO;
    const uint32_t memory = (uint32_t)address;
    const uint32_t mode = DMA_MODE | direction;
    NX_STM32F1_WRITE(&DMA2_Channel4->CPAR, peripheral);
    NX_STM32F1_WRITE(&DMA2_Channel4->CMAR, memory);
    NX_STM32F1_WRITE(&DMA2_Channel4->CNDTR, SECTOR_WORDS);
    NX_STM32F1_WRITE(&DMA2_Channel4->CCR, mode);
    nx_arch_dsb();
    return DMA2_Channel4->CPAR == peripheral && DMA2_Channel4->CMAR == memory &&
           DMA2_Channel4->CNDTR == SECTOR_WORDS && DMA2_Channel4->CCR == mode &&
           nx_stm32f1_write_masked(&DMA2_Channel4->CCR, DMA_CCR_EN, DMA_CCR_EN);
}

/** \brief Observe the DMA lane and the independent SDIO block boundary. */
static nx_result_t dma_progress(const nx_stm32f1_sdio_t* host,
                                uint32_t active) {
    if (!dma_clocked())
        return NX_ERROR_IO;
    const uint32_t status = SDIO->STA;
    const uint32_t dma = DMA2->ISR;
    if ((status & SDIO_STA_DTIMEOUT) != 0U)
        return NX_ERROR_TIMEOUT;
    if ((status & DATA_ERRORS) != 0U || (dma & DMA_ISR_TEIF4) != 0U)
        return NX_ERROR_IO;
    const uint32_t complete = SDIO_STA_DATAEND | SDIO_STA_DBCKEND;
    if ((status & (complete | active)) != complete || SDIO->DCOUNT != 0U ||
        (dma & DMA_ISR_TCIF4) == 0U || DMA2_Channel4->CNDTR != 0U)
        return NX_ERROR_BUSY;
#if defined(NX_STM32F1_SDIO_DATA_IRQ)
    /* A DMA fault can terminate before the SDIO vector. Gate only success. */
    if (host->irq_owned && !host->data_irq_seen)
        return NX_ERROR_BUSY;
#else
    (void)host;
#endif
    return NX_SUCCESS;
}

#if defined(NX_STM32F1_SDIO_RX_DMA) || defined(NX_STM32F1_SDIO_TX_DMA)
static nx_result_t dma_complete(const nx_stm32f1_sdio_t* host,
                                sdio_budget_t* budget, uint32_t active) {
    while (budget_step(budget)) {
        const nx_result_t result = dma_progress(host, active);
        if (result != NX_ERROR_BUSY)
            return result;
    }
    return NX_ERROR_TIMEOUT;
}
#endif

/** \brief Withdraw channel 4 after the peripheral DMA source is off. */
static bool dma_disarm(nx_stm32f1_sdio_t* host, bool completed) {
    if (!host->dma_armed)
        return true;
    if (!dma_clocked() || SDIO->DCTRL != 0U ||
        !nx_stm32f1_write_masked(&DMA2_Channel4->CCR, DMA_CCR_EN, 0U))
        return false;
    const bool clean = !completed || (DMA2->ISR & DMA_ISR_TEIF4) == 0U;
    /* ES0340 §2.4.1: clear only channel-specific events, never CGIF. */
    NX_STM32F1_WRITE(&DMA2->IFCR, DMA_ACK);
    NX_STM32F1_WRITE(&DMA2_Channel4->CCR, 0U);
    NX_STM32F1_WRITE(&DMA2_Channel4->CNDTR, 0U);
    NX_STM32F1_WRITE(&DMA2_Channel4->CPAR, 0U);
    NX_STM32F1_WRITE(&DMA2_Channel4->CMAR, 0U);
    nx_arch_dsb();
    if (!dma_lane_idle())
        return false;
    host->dma_armed = false;
    return clean;
}
#endif

static nx_result_t finish_data(nx_stm32f1_sdio_t* host, sdio_budget_t* budget) {
#if defined(NX_STM32F1_SDIO_DATA_IRQ)
    if (!data_irq_stop(host))
        return NX_ERROR_IO;
#endif
    nx_result_t result = control_wait(budget);
    if (result != NX_SUCCESS)
        return result;
    NX_STM32F1_WRITE(&SDIO->DCTRL, 0U);
    nx_arch_dsb();
    const uint32_t status = SDIO->STA;
    if ((status & SDIO_STA_DTIMEOUT) != 0U)
        return NX_ERROR_TIMEOUT;
    if (SDIO->DCTRL != 0U || (status & (HOST_ACTIVE | DATA_ERRORS)) != 0U ||
        !clear_status(DATA_FLAGS))
        return NX_ERROR_IO;
#if defined(NX_STM32F1_SDIO_DMA)
    if (!dma_disarm(host, true))
        return NX_ERROR_IO;
#endif
    host->phase = HOST_LIVE;
    return NX_SUCCESS;
}

#if defined(NX_STM32F1_SDIO_FUNCTION_PAYLOAD)
bool nx_stm32f1_sdio_function_idle(const nx_stm32f1_sdio_t* host) {
#if defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA)
    if (host->dma_mode == NX_STM32F1_SDIO_DMA_READ &&
        (!dma_clocked() || !dma_lane_idle() || host->dma_armed))
        return false;
#endif
    return host->phase == HOST_LIVE && nx_stm32f1_system_live() &&
           (RCC->AHBENR & RCC_AHBENR_SDIOEN) != 0U &&
           SDIO->CLKCR == IDENT_CLOCK && SDIO->MASK == 0U &&
           SDIO->DCTRL == 0U &&
           (SDIO->STA & (HOST_ACTIVE | SDIO_STA_RXDAVL | SDIO_STA_TXDAVL)) ==
               0U;
}

static uint32_t function_data_control(uint16_t unit_bytes) {
    uint32_t block_bits = 2U;
    while ((UINT32_C(1) << block_bits) < unit_bytes)
        ++block_bits;
    return SDIO_DCTRL_SDIOEN | SDIO_DCTRL_DTEN |
           (block_bits << SDIO_DCTRL_DBLOCKSIZE_Pos);
}

static nx_result_t function_command(uint32_t argument, bool* abort_pending,
                                    sdio_budget_t* budget) {
    *abort_pending = true;
    nx_stm32f1_sdio_reply_t reply;
    const nx_result_t result =
        command(53U, argument, NX_STM32F1_SDIO_SHORT, &reply, budget);
    if (result != NX_SUCCESS)
        return result;
    return (reply.words[0] & NX_STM32F1_SDIO_R5_ERRORS) == 0U ? NX_SUCCESS
                                                              : NX_ERROR_IO;
}
#endif

#if defined(NX_STM32F1_SDIO_FUNCTION_READ)
nx_result_t
nx_stm32f1_sdio_function_begin_read(nx_stm32f1_sdio_t* host, uint32_t argument,
                                    uint16_t unit_bytes, uint32_t bytes,
                                    uint32_t* dma_buffer, bool* abort_pending,
                                    nx_time_us_t deadline) {
    if (!nx_stm32f1_sdio_function_idle(host))
        return NX_ERROR_BUSY;
    sdio_budget_t budget = {deadline, POLL_LIMIT};
    const nx_result_t result = control_wait(&budget);
    if (result != NX_SUCCESS)
        return result;
    if (!clear_status(DATA_FLAGS))
        return NX_ERROR_IO;

    uint32_t control = function_data_control(unit_bytes) | SDIO_DCTRL_DTDIR;
    host->phase = HOST_DRAIN;
    NX_STM32F1_WRITE(&SDIO->DTIMER, 65535U);
    NX_STM32F1_WRITE(&SDIO->DLEN, bytes);
#if defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA)
    if (host->dma_mode == NX_STM32F1_SDIO_DMA_READ) {
        if (bytes != SECTOR_BYTES || unit_bytes != SECTOR_BYTES ||
            dma_buffer == NULL || !dma_arm(host, dma_buffer, 0U))
            return NX_ERROR_IO;
        control |= SDIO_DCTRL_DMAEN;
    }
#else
    (void)dma_buffer;
#endif
    NX_STM32F1_WRITE(&SDIO->DCTRL, control);
    nx_arch_dsb();
    if (SDIO->DCTRL != control || SDIO->DLEN != bytes)
        return NX_ERROR_IO;

#if defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA_IRQ)
    if (host->irq_owned && !data_irq_start(host))
        return NX_ERROR_IO;
#endif
    return function_command(argument, abort_pending, &budget);
}

nx_result_t nx_stm32f1_sdio_function_read_step(nx_stm32f1_sdio_t* host,
                                               uint8_t* buffer, uint32_t bytes,
                                               uint32_t* copied,
                                               nx_time_us_t deadline) {
    if (host->phase != HOST_DRAIN || !nx_stm32f1_system_live() ||
        (RCC->AHBENR & RCC_AHBENR_SDIOEN) == 0U)
        return NX_ERROR_STATE;
#if defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA)
    if (host->dma_mode == NX_STM32F1_SDIO_DMA_READ) {
        if (!host->dma_armed)
            return NX_ERROR_IO;
        const nx_result_t result =
            dma_progress(host, HOST_ACTIVE | SDIO_STA_RXDAVL);
        sdio_budget_t budget = {deadline, POLL_LIMIT};
        return result == NX_SUCCESS ? finish_data(host, &budget) : result;
    }
#endif
    for (unsigned step = 0U; step < 8U; ++step) {
        const uint32_t status = SDIO->STA;
        if ((status & DATA_ERRORS) != 0U)
            return (status & SDIO_STA_DTIMEOUT) != 0U ? NX_ERROR_TIMEOUT
                                                      : NX_ERROR_IO;
        if ((status & SDIO_STA_RXDAVL) != 0U) {
            if (*copied == bytes)
                return NX_ERROR_IO;
            const uint32_t word = NX_STM32F1_SDIO_FIFO_READ();
            memcpy(buffer + *copied, &word, sizeof(word));
            *copied += (uint32_t)sizeof(word);
        } else {
            /* DATAEND may precede the last CRC. DBCKEND is sticky, so
             * also require that the DPSM has left its final receive phase. */
            if ((status & (SDIO_STA_DATAEND | HOST_ACTIVE)) != SDIO_STA_DATAEND)
                return NX_ERROR_BUSY;
            if (SDIO->DCOUNT != 0U || *copied != bytes)
                return NX_ERROR_IO;
            if ((status & SDIO_STA_DBCKEND) == 0U)
                return NX_ERROR_BUSY;
            sdio_budget_t budget = {deadline, POLL_LIMIT};
            return finish_data(host, &budget);
        }
    }
    return NX_ERROR_BUSY;
}
#endif

#if defined(NX_STM32F1_SDIO_FUNCTION_WRITE)
_Static_assert(NX_STM32F1_SDIO_FUNCTION_WRITE_MAX == 8U * sizeof(uint32_t),
               "F1 SDIO TXFIFOHE must cover the complete write");

bool nx_stm32f1_sdio_function_data_idle(void) {
    return (GPIOC->IDR & (UINT32_C(1) << 8U)) != 0U;
}

bool nx_stm32f1_sdio_function_write_withdrawable(void) {
    if ((RCC->AHBENR & RCC_AHBENR_SDIOEN) == 0U)
        return false;
    if ((SDIO->DCTRL & SDIO_DCTRL_DTEN) == 0U)
        return true;
    const uint32_t status = SDIO->STA;
    if ((status & (SDIO_STA_TXACT | SDIO_STA_TXDAVL)) != 0U ||
        !nx_stm32f1_sdio_function_data_idle())
        return false;
    /* A gap between blocks is also idle on DAT0. Observe the end of the
     * finite group or a CRC rejection that stopped the write DPSM. */
    return (status & SDIO_STA_DCRCFAIL) != 0U ||
           ((status & SDIO_STA_DATAEND) != 0U && SDIO->DCOUNT == 0U);
}

nx_result_t
nx_stm32f1_sdio_function_begin_write(nx_stm32f1_sdio_t* host, uint32_t argument,
                                     const uint8_t* data, uint16_t unit_bytes,
                                     uint32_t bytes, bool* abort_pending,
                                     nx_time_us_t deadline) {
    if (bytes > NX_STM32F1_SDIO_FUNCTION_WRITE_MAX)
        return NX_ERROR_INVALID;
    if (!nx_stm32f1_sdio_function_idle(host) ||
        !nx_stm32f1_sdio_function_data_idle())
        return NX_ERROR_BUSY;
    if ((RCC->CFGR & (RCC_CFGR_SWS | RCC_CFGR_HPRE | RCC_CFGR_PPRE2)) != 0U ||
        SDIO->POWER != SDIO_POWER_PWRCTRL)
        return NX_ERROR_IO;

    sdio_budget_t budget = {deadline, POLL_LIMIT};
    nx_result_t result = control_wait(&budget);
    if (result != NX_SUCCESS)
        return result;
    if (!clear_status(DATA_FLAGS))
        return NX_ERROR_IO;

    host->phase = HOST_DRAIN;
    NX_STM32F1_WRITE(&SDIO->DTIMER, WRITE_TIMEOUT_CYCLES);
    NX_STM32F1_WRITE(&SDIO->DLEN, bytes);
    nx_arch_dsb();
    if (SDIO->DLEN != bytes)
        return NX_ERROR_IO;
    result = function_command(argument, abort_pending, &budget);
    if (result != NX_SUCCESS)
        return result;
    result = control_wait(&budget);
    if (result != NX_SUCCESS)
        return result;

    const uint32_t control = function_data_control(unit_bytes);
    NX_STM32F1_WRITE(&SDIO->DCTRL, control);
    nx_arch_dsb();
    if (SDIO->DCTRL != control)
        return NX_ERROR_IO;

    uint32_t status;
    do {
        if (!budget_step(&budget))
            return NX_ERROR_TIMEOUT;
        status = SDIO->STA;
        if ((status & DATA_ERRORS) != 0U)
            return (status & SDIO_STA_DTIMEOUT) != 0U ? NX_ERROR_TIMEOUT
                                                      : NX_ERROR_IO;
    } while ((status & SDIO_STA_TXFIFOHE) == 0U);

    /* TXFIFOHE certifies space for the entire request. The DPSM may send
     * as soon as the first word is visible, so mask IRQs across this burst. */
    const nx_arch_irq_state_t irq = nx_arch_irq_save();
    for (size_t offset = 0U; offset < bytes; offset += sizeof(uint32_t)) {
        uint32_t word;
        memcpy(&word, data + offset, sizeof(word));
        NX_STM32F1_WRITE(&SDIO->FIFO, word);
    }
    nx_arch_dsb();
    nx_arch_irq_restore(irq);
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_sdio_function_write_step(nx_stm32f1_sdio_t* host,
                                                nx_time_us_t deadline) {
    if (host->phase != HOST_DRAIN || !nx_stm32f1_system_live() ||
        (RCC->AHBENR & RCC_AHBENR_SDIOEN) == 0U)
        return NX_ERROR_STATE;
    const uint32_t status = SDIO->STA;
    if ((status & DATA_ERRORS) != 0U)
        return (status & SDIO_STA_DTIMEOUT) != 0U ? NX_ERROR_TIMEOUT
                                                  : NX_ERROR_IO;
    if ((status & (SDIO_STA_DATAEND | SDIO_STA_DBCKEND | HOST_ACTIVE)) !=
            (SDIO_STA_DATAEND | SDIO_STA_DBCKEND) ||
        !nx_stm32f1_sdio_function_data_idle())
        return NX_ERROR_BUSY;
    if (SDIO->DCOUNT != 0U || (status & SDIO_STA_TXDAVL) != 0U)
        return NX_ERROR_IO;
    sdio_budget_t budget = {deadline, POLL_LIMIT};
    return finish_data(host, &budget);
}
#endif

static nx_result_t read_data(nx_stm32f1_sdio_t* host, uint8_t index,
                             uint32_t argument, void* data, size_t word_count,
                             nx_time_us_t deadline) {
    nx_result_t result = valid_call(host, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (data == NULL || word_count != SECTOR_WORDS ||
        (uintptr_t)data % _Alignof(uint32_t) != 0U)
        return NX_ERROR_INVALID;
    if (host->phase != HOST_LIVE || !nx_stm32f1_system_live())
        return NX_ERROR_STATE;
    if ((RCC->AHBENR & RCC_AHBENR_SDIOEN) == 0U)
        return NX_ERROR_IO;
    if (!host_idle() || SDIO->DCTRL != 0U ||
        (SDIO->STA & SDIO_STA_RXDAVL) != 0U)
        return NX_ERROR_BUSY;

    sdio_budget_t budget = {deadline, POLL_LIMIT};
    result = control_wait(&budget);
    if (result != NX_SUCCESS)
        return result;
    host->phase = HOST_DRAIN;
    if (!clear_status(DATA_FLAGS))
        return NX_ERROR_IO;
    /* A finite number of SDIO_CK cycles supplements the software deadline. */
    NX_STM32F1_WRITE(&SDIO->DTIMER, 65535U);
    NX_STM32F1_WRITE(&SDIO->DLEN, SECTOR_BYTES);
    uint32_t control = RX_CONTROL;
#if defined(NX_STM32F1_SDIO_RX_DMA)
    if (host->dma_mode == NX_STM32F1_SDIO_DMA_READ) {
        if (!nx_stm32f1_sdio_four_bit_ready() || !dma_arm(host, data, 0U))
            return NX_ERROR_IO;
        control |= SDIO_DCTRL_DMAEN;
    }
#endif
    NX_STM32F1_WRITE(&SDIO->DCTRL, control);
    nx_arch_dsb();
    if (SDIO->DCTRL != control)
        return NX_ERROR_IO;

#if defined(NX_STM32F1_SDIO_DATA_IRQ) && defined(NX_STM32F1_SDIO_RX_DMA)
    if (host->dma_armed && host->irq_owned && !data_irq_start(host))
        return NX_ERROR_IO;
#endif
    nx_stm32f1_sdio_reply_t reply;
    result = command(index, argument, NX_STM32F1_SDIO_SHORT, &reply, &budget);
    if (result != NX_SUCCESS)
        return result;
    if ((reply.words[0] & NX_STM32F1_SDIO_R1_ERRORS) != 0U)
        return NX_ERROR_IO;
#if defined(NX_STM32F1_SDIO_RX_DMA)
    if (host->dma_mode == NX_STM32F1_SDIO_DMA_READ)
        result = dma_complete(host, &budget, SDIO_STA_RXACT | SDIO_STA_RXDAVL);
    else
#endif
        result = receive_words(data, &budget);
    return result == NX_SUCCESS ? finish_data(host, &budget) : result;
}

nx_result_t nx_stm32f1_sdio_read_sector(nx_stm32f1_sdio_t* host,
                                        uint32_t argument, void* data,
                                        size_t word_count,
                                        nx_time_us_t deadline) {
    return read_data(host, 17U, argument, data, word_count, deadline);
}

#if defined(NX_STM32F1_SDIO_MMC)
nx_result_t nx_stm32f1_sdio_read_ext_csd(nx_stm32f1_sdio_t* host, void* data,
                                         nx_time_us_t deadline) {
    return read_data(host, 8U, 0U, data, SECTOR_WORDS, deadline);
}
#endif

static nx_result_t transmit_words(const uint8_t* data, sdio_budget_t* budget) {
    size_t count = 0U;
    do {
        if (!budget_step(budget))
            return NX_ERROR_TIMEOUT;
        const uint32_t status = SDIO->STA;
        if ((status & DATA_ERRORS) != 0U)
            return (status & SDIO_STA_DTIMEOUT) != 0U ? NX_ERROR_TIMEOUT
                                                      : NX_ERROR_IO;
        if ((status & (SDIO_STA_DATAEND | SDIO_STA_TXACT)) ==
            SDIO_STA_DATAEND) {
            if (count != SECTOR_WORDS || SDIO->DCOUNT != 0U ||
                (status & SDIO_STA_TXDAVL) != 0U)
                return NX_ERROR_IO;
            /* DATAEND alone does not acknowledge the card's CRC token. */
            if ((status & SDIO_STA_DBCKEND) != 0U)
                return NX_SUCCESS;
        } else if (count < SECTOR_WORDS && (status & SDIO_STA_TXFIFOHE) != 0U) {
            uint32_t word;
            memcpy(&word, data + count * sizeof(word), sizeof(word));
            NX_STM32F1_WRITE(&SDIO->FIFO, word);
            ++count;
        }
    } while (true);
}

nx_result_t nx_stm32f1_sdio_write_sector(nx_stm32f1_sdio_t* host,
                                         uint32_t argument, const void* data,
                                         size_t word_count,
                                         nx_time_us_t deadline) {
    nx_result_t result = valid_call(host, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (data == NULL || word_count != SECTOR_WORDS ||
        (uintptr_t)data % _Alignof(uint32_t) != 0U)
        return NX_ERROR_INVALID;
    if (host->phase != HOST_LIVE || !nx_stm32f1_system_live())
        return NX_ERROR_STATE;
    if ((RCC->AHBENR & RCC_AHBENR_SDIOEN) == 0U ||
        (RCC->CFGR & (RCC_CFGR_SWS | RCC_CFGR_HPRE | RCC_CFGR_PPRE2)) != 0U ||
        (SDIO->CLKCR & ~IDENT_WIDTH_MASK) != IDENT_CLOCK || SDIO->MASK != 0U ||
        SDIO->POWER != SDIO_POWER_PWRCTRL)
        return NX_ERROR_IO;
    if (!host_idle() || SDIO->DCTRL != 0U ||
        (SDIO->STA & (SDIO_STA_RXDAVL | SDIO_STA_TXDAVL)) != 0U)
        return NX_ERROR_BUSY;

    sdio_budget_t budget = {deadline, POLL_LIMIT};
    result = control_wait(&budget);
    if (result != NX_SUCCESS)
        return result;
    host->phase = HOST_DRAIN;
    if (!clear_status(DATA_FLAGS))
        return NX_ERROR_IO;
    NX_STM32F1_WRITE(&SDIO->DTIMER, WRITE_TIMEOUT_CYCLES);
    NX_STM32F1_WRITE(&SDIO->DLEN, SECTOR_BYTES);
    nx_arch_dsb();
    if (SDIO->DLEN != SECTOR_BYTES)
        return NX_ERROR_IO;

    nx_stm32f1_sdio_reply_t reply;
    result = command(24U, argument, NX_STM32F1_SDIO_SHORT, &reply, &budget);
    if (result != NX_SUCCESS)
        return result;
    if ((reply.words[0] & NX_STM32F1_SDIO_R1_ERRORS) != 0U)
        return NX_ERROR_IO;
    result = control_wait(&budget);
    if (result != NX_SUCCESS)
        return result;
    uint32_t control = TX_CONTROL;
#if defined(NX_STM32F1_SDIO_TX_DMA)
    const bool dma = host->dma_mode == NX_STM32F1_SDIO_DMA_WRITE;
    if (dma) {
        if (!nx_stm32f1_sdio_four_bit_ready() ||
            !dma_arm(host, data, DMA_CCR_DIR))
            return NX_ERROR_IO;
        control |= SDIO_DCTRL_DMAEN;
#if defined(NX_STM32F1_SDIO_DATA_IRQ)
        if (host->irq_owned && !data_irq_start(host))
            return NX_ERROR_IO;
#endif
    }
#endif
    /* The accepted CMD24 and an armed channel precede the DMA requests. */
    NX_STM32F1_WRITE(&SDIO->DCTRL, control);
    nx_arch_dsb();
    if (SDIO->DCTRL != control)
        return NX_ERROR_IO;
#if defined(NX_STM32F1_SDIO_TX_DMA)
    if (dma)
        result = dma_complete(host, &budget, SDIO_STA_TXACT | SDIO_STA_TXDAVL);
    else
#endif
        result = transmit_words(data, &budget);
    return result == NX_SUCCESS ? finish_data(host, &budget) : result;
}

static nx_result_t withdraw(nx_stm32f1_sdio_t* host, sdio_budget_t* budget) {
#if !defined(NX_STM32F1_SDIO_DMA)
    (void)host;
#endif
    nx_result_t result = control_wait(budget);
    if (result != NX_SUCCESS)
        return result;
    NX_STM32F1_WRITE(&SDIO->DCTRL, 0U);
    NX_STM32F1_WRITE(&SDIO->CMD, 0U);
    nx_arch_dsb();
#if defined(NX_STM32F1_SDIO_DMA)
    if (!dma_disarm(host, false))
        return NX_ERROR_IO;
#endif
    do {
        if (!budget_step(budget))
            return NX_ERROR_TIMEOUT;
        if ((SDIO->STA & SDIO_STA_RXDAVL) != 0U)
            (void)NX_STM32F1_SDIO_FIFO_READ();
    } while (!host_idle() || (SDIO->STA & SDIO_STA_RXDAVL) != 0U);
    if (SDIO->DCTRL != 0U || SDIO->CMD != 0U ||
        (SDIO->STA & SDIO_STA_TXDAVL) != 0U ||
        !clear_status(COMMAND_FLAGS | DATA_FLAGS))
        return NX_ERROR_IO;
    return NX_SUCCESS;
}

#if defined(NX_STM32F1_SDIO_4BIT)
bool nx_stm32f1_sdio_four_bit_ready(void) {
    return (RCC->AHBENR & RCC_AHBENR_SDIOEN) != 0U &&
           SDIO->CLKCR == (IDENT_CLOCK | SDIO_CLKCR_WIDBUS_0);
}

nx_result_t nx_stm32f1_sdio_set_width(nx_stm32f1_sdio_t* host, bool wide,
                                      nx_time_us_t deadline) {
    nx_result_t result = valid_call(host, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (host->phase != HOST_LIVE || !nx_stm32f1_system_live())
        return NX_ERROR_STATE;
    if ((RCC->AHBENR & RCC_AHBENR_SDIOEN) == 0U ||
        (SDIO->CLKCR & ~(uint32_t)SDIO_CLKCR_WIDBUS_0) != IDENT_CLOCK ||
        SDIO->POWER != SDIO_POWER_PWRCTRL || SDIO->MASK != 0U)
        return NX_ERROR_IO;
    if (!host_idle() || SDIO->DCTRL != 0U ||
        (SDIO->STA & (SDIO_STA_RXDAVL | SDIO_STA_TXDAVL)) != 0U)
        return NX_ERROR_BUSY;

    sdio_budget_t budget = {deadline, POLL_LIMIT};
    result = control_wait(&budget);
    if (result != NX_SUCCESS)
        return result;
    const uint32_t clock = IDENT_CLOCK | (wide ? SDIO_CLKCR_WIDBUS_0 : 0U);
    NX_STM32F1_WRITE(&SDIO->CLKCR, clock);
    nx_arch_dsb();
    result = control_wait(&budget);
    if (result != NX_SUCCESS)
        return result;
    return SDIO->CLKCR == clock ? NX_SUCCESS : NX_ERROR_IO;
}
#endif

nx_result_t nx_stm32f1_sdio_quiesce(nx_stm32f1_sdio_t* host,
                                    nx_time_us_t deadline) {
    nx_result_t result = valid_call(host, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (host->phase != HOST_LIVE && host->phase != HOST_DRAIN)
        return NX_ERROR_STATE;
#if defined(NX_STM32F1_SDIO_DATA_IRQ)
    if (!data_irq_stop(host))
        return NX_ERROR_IO;
#endif
    if ((RCC->AHBENR & RCC_AHBENR_SDIOEN) == 0U ||
        (SDIO->CLKCR & ~IDENT_WIDTH_MASK) != IDENT_CLOCK ||
        SDIO->POWER != SDIO_POWER_PWRCTRL || SDIO->MASK != 0U)
        return NX_ERROR_IO;
    sdio_budget_t budget = {deadline, POLL_LIMIT};
    host->phase = HOST_DRAIN;
    result = withdraw(host, &budget);
    if (result == NX_SUCCESS)
        host->phase = HOST_LIVE;
    return result;
}

nx_result_t nx_stm32f1_sdio_close(nx_stm32f1_sdio_t* host,
                                  nx_time_us_t deadline) {
    nx_result_t result = valid_call(host, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (host->phase == HOST_CLOSED)
        return NX_SUCCESS;
    if (host->phase == HOST_GATE)
        return release_gate(host);
#if defined(NX_STM32F1_SDIO_DATA_IRQ)
    if (!data_irq_stop(host))
        return NX_ERROR_IO;
#endif
    if ((RCC->AHBENR & RCC_AHBENR_SDIOEN) == 0U || SDIO->MASK != 0U)
        return NX_ERROR_IO;

    sdio_budget_t budget = {deadline, POLL_LIMIT};
    host->phase = HOST_DRAIN;
    result = withdraw(host, &budget);
    if (result != NX_SUCCESS)
        return result;
    NX_STM32F1_WRITE(&SDIO->CLKCR, 0U);
    result = control_wait(&budget);
    if (result != NX_SUCCESS)
        return result;
    NX_STM32F1_WRITE(&SDIO->POWER, 0U);
    result = control_wait(&budget);
    if (result != NX_SUCCESS)
        return result;
    if (SDIO->CLKCR != 0U || SDIO->POWER != 0U || !host_idle())
        return NX_ERROR_IO;
    host->phase = HOST_GATE;
    return release_gate(host);
}
