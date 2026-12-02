/**
 * \file            dma_rx.c
 * \brief           GD32 USART0 normal DMA with idle-framed receive blocks
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dma_rx.h"
#include "dispatch_checks.h"
#include "gd32f4xx_dma.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_usart.h"
#include "nexus/arch/arch.h"

#ifndef NX_GD_UART_RX_STATUS
#define NX_GD_UART_RX_STATUS() USART_STAT0(USART0)
#define NX_GD_UART_RX_DATA()   usart_data_receive(USART0)
#endif
#ifndef NX_GD_UART_RX_RAM_BEGIN
extern const uint8_t __nx_primary_region_start[], __nx_primary_region_end[];
#define NX_GD_UART_RX_RAM_BEGIN ((uintptr_t)__nx_primary_region_start)
#define NX_GD_UART_RX_RAM_END   ((uintptr_t)__nx_primary_region_end)
#endif

enum { RX_IDLE, RX_RECEIVING, RX_DRAINING, RX_CLEARING };
#define DMA_ENABLED DMA_CHXCTL_CHEN
#define DMA_PLAN                                                               \
    ((UINT32_C(4) << 25U) | DMA_CHXCTL_MNAGA | DMA_CHXCTL_FTFIE |              \
     DMA_CHXCTL_TAEIE | DMA_CHXCTL_SDEIE)
#define DMA_ERRORS      (DMA_INTF_FEEIF | DMA_INTF_TAEIF | DMA_INTF_SDEIF)
#define DMA_EVENTS      (DMA_ERRORS | DMA_INTF_HTFIF | DMA_INTF_FTFIF)
#define DMA_EVENT_SHIFT 16U
#define DMA_FIFO_RESET  UINT32_C(0x21)
#define UART_DATA       (USART0 + 4U)
#define UART_ERRORS                                                            \
    (USART_STAT0_ORERR | USART_STAT0_NERR | USART_STAT0_FERR | USART_STAT0_PERR)
#define UART_FACTS  (UART_ERRORS | USART_STAT0_IDLEF | USART_STAT0_RBNE)
#define UART_SOURCE (USART_CTL0_REN | USART_CTL0_IDLEIE)
#define UART_DMA    (USART_CTL2_DENR | USART_CTL2_ERRIE)

_Static_assert(USART0_IRQn == 37 && DMA1_Channel2_IRQn == 58,
               "GD32F470 USART0 and DMA1 channel 2 vector identities");

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

static bool primary_sram(const void* pointer, size_t size, size_t alignment) {
    const uintptr_t address = (uintptr_t)pointer;
    return nx_io_dispatch_span(pointer, size, alignment) &&
           address >= NX_GD_UART_RX_RAM_BEGIN &&
           address < NX_GD_UART_RX_RAM_END &&
           size <= NX_GD_UART_RX_RAM_END - address;
}

static bool valid_state(const nx_gd32_uart_rx_dma_t* state) {
    return primary_sram(state, sizeof(*state), _Alignof(nx_gd32_uart_rx_dma_t));
}

static bool clocks(void) {
    const uint32_t input = RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB;
    return (RCU_CTL & input) == input &&
           !(RCU_CFG0 & (RCU_CFG0_SCS | RCU_CFG0_SCSS | RCU_CFG0_AHBPSC |
                         RCU_CFG0_APB2PSC)) &&
           (RCU_APB2EN & RCU_APB2EN_USART0EN) &&
           (RCU_AHB1EN & RCU_AHB1EN_DMA1EN) &&
           !(RCU_AHB1RST & RCU_AHB1RST_DMA1RST) &&
           !(RCU_APB2RST & RCU_APB2RST_USART0RST);
}

static uint32_t flags(void) {
    return (DMA_INTF0(DMA1) >> DMA_EVENT_SHIFT) & DMA_EVENTS;
}

static bool vector_idle(IRQn_Type vector) {
    return !NVIC_GetEnableIRQ(vector) && !NVIC_GetPendingIRQ(vector) &&
           !NVIC_GetActive(vector);
}

static void mask_vectors(void) {
    NVIC_DisableIRQ(USART0_IRQn);
    NVIC_DisableIRQ(DMA1_Channel2_IRQn);
    nx_arch_dsb();
}

static bool vectors_idle(void) {
    return vector_idle(USART0_IRQn) && vector_idle(DMA1_Channel2_IRQn);
}

static bool lane_idle(void) {
    return DMA_CH2CTL(DMA1) == 0U && DMA_CH2CNT(DMA1) == 0U &&
           DMA_CH2PADDR(DMA1) == 0U && DMA_CH2M0ADDR(DMA1) == 0U &&
           DMA_CH2M1ADDR(DMA1) == 0U && DMA_CH2FCTL(DMA1) == DMA_FIFO_RESET &&
           flags() == 0U;
}

static bool uart_owned(const nx_gd32_uart_rx_dma_t* state) {
    return USART_BAUD(USART0) == (IRC16M_VALUE + state->config->baud / 2U) /
                                     state->config->baud &&
           (USART_CTL0(USART0) & ~(uint32_t)UART_SOURCE) == USART_CTL0_UEN &&
           (USART_CTL2(USART0) & ~(uint32_t)UART_DMA) == 0U &&
           USART_CTL1(USART0) == 0U && USART_CTL3(USART0) == 0U &&
           USART_CHC(USART0) == 0U && USART_GP(USART0) == 0U &&
           USART_RT(USART0) == 0U;
}

static bool lane_owned(const nx_gd32_uart_rx_dma_t* state) {
    const uint32_t control = DMA_CH2CTL(DMA1);
    const uint32_t peripheral = DMA_CH2PADDR(DMA1);
    const uint32_t memory = DMA_CH2M0ADDR(DMA1);
    const uint32_t expected = (uint32_t)(uintptr_t)state->fill.data;
    const bool partial = (!state->verified || state->phase == RX_CLEARING) &&
                         !(control & DMA_ENABLED);
    return (control == DMA_PLAN || control == (DMA_PLAN | DMA_ENABLED) ||
            (partial && control == 0U)) &&
           (peripheral == UART_DATA || (partial && peripheral == 0U)) &&
           (memory == expected || (partial && memory == 0U)) &&
           DMA_CH2M1ADDR(DMA1) == 0U &&
           DMA_CH2CNT(DMA1) <= state->fill.capacity &&
           (DMA_CH2FCTL(DMA1) & ~(uint32_t)DMA_CHXFCTL_FCNT) ==
               (DMA_FIFO_RESET & ~(uint32_t)DMA_CHXFCTL_FCNT);
}

/** \brief Freeze only the owned receiver. DATA is read in task after CHEN=0. */
static bool detach(nx_gd32_uart_rx_dma_t* state) {
    mask_vectors();
    if (state->history_lost)
        return false;
    if (!clocks() || !uart_owned(state)) {
        state->history_lost = true;
        return false;
    }
    USART_CTL2(USART0) &= ~(uint32_t)UART_DMA;
    /* RM 19.4.10: REN withdrawal interrupts a frame still in the shifter.
     * The loss follows the prefix that is already in caller RAM. */
    if ((USART_CTL0(USART0) & USART_CTL0_REN) &&
        (USART_STAT1(USART0) & USART_STAT1_BSY))
        state->gap = true;
    USART_CTL0(USART0) &= ~(uint32_t)UART_SOURCE;
    nx_arch_dsb();
    if (!clocks() || !lane_owned(state)) {
        state->history_lost = true;
        return false;
    }
    if ((USART_CTL2(USART0) & UART_DMA) || (USART_CTL0(USART0) & UART_SOURCE))
        return false;
    dma_channel_disable(DMA1, DMA_CH2);
    nx_arch_dsb();
    return clocks() && !(DMA_CH2CTL(DMA1) & DMA_ENABLED);
}

/** \brief One bounded observation is safe in both vectors. */
static void observe(nx_gd32_uart_rx_dma_t* state) {
    if (state->phase != RX_RECEIVING)
        return;
    if (!clocks() || !uart_owned(state) || !lane_owned(state)) {
        state->fault = true;
        state->phase = RX_DRAINING;
        (void)detach(state);
        return;
    }
    const uint32_t uart = NX_GD_UART_RX_STATUS();
    const uint32_t dma = flags();
    if (!(uart & (USART_STAT0_IDLEF | UART_ERRORS)) &&
        !(dma & (DMA_ERRORS | DMA_INTF_FTFIF)))
        return;
    state->fault = (uart & UART_ERRORS) || (dma & DMA_ERRORS);
    state->full = (dma & DMA_INTF_FTFIF) != 0U;
    state->boundary = (uart & USART_STAT0_IDLEF) ? NX_STREAM_BOUNDARY_IDLE : 0U;
    state->phase = RX_DRAINING;
    (void)detach(state);
}

void nx_gd32_uart_rx_dma_irq(nx_gd32_uart_rx_dma_t* state) {
    if (!valid_state(state))
        return;
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    observe(state);
    nx_arch_irq_restore(guard);
}

static nx_result_t finish(nx_gd32_uart_rx_dma_t* state) {
    if (!detach(state) || NVIC_GetActive(USART0_IRQn) ||
        NVIC_GetActive(DMA1_Channel2_IRQn) || !lane_owned(state))
        return NX_ERROR_BUSY;

    if (state->phase != RX_CLEARING) {
        const size_t remaining = DMA_CH2CNT(DMA1);
        const uint32_t status = NX_GD_UART_RX_STATUS();
        /* A byte still in DATA cannot be assigned to this finished block.
         * Reading it only now cannot steal a byte from the DMA guest. */
        state->fault =
            state->fault || (status & (UART_ERRORS | USART_STAT0_RBNE)) ||
            (flags() & DMA_ERRORS) || (state->full && remaining != 0U);
        state->length = state->fill.capacity - remaining;
        state->phase = RX_CLEARING;
    }
    const uint32_t status = NX_GD_UART_RX_STATUS();
    state->fault = state->fault ||
                   (status & (UART_ERRORS | USART_STAT0_RBNE)) ||
                   (flags() & DMA_ERRORS);
    if (status & UART_FACTS)
        (void)NX_GD_UART_RX_DATA();
    DMA_CH2CTL(DMA1) = 0U;
    DMA_CH2CNT(DMA1) = 0U;
    DMA_CH2PADDR(DMA1) = 0U;
    DMA_CH2M0ADDR(DMA1) = 0U;
    DMA_INTC0(DMA1) = DMA_EVENTS << DMA_EVENT_SHIFT;
    NVIC_ClearPendingIRQ(USART0_IRQn);
    NVIC_ClearPendingIRQ(DMA1_Channel2_IRQn);
    nx_arch_dsb();
    if (!clocks() || (NX_GD_UART_RX_STATUS() & UART_FACTS) || !lane_idle() ||
        !vectors_idle())
        return NX_ERROR_BUSY;

    nx_result_t result;
    if (state->fault || state->length == 0U || state->stream->stopping) {
        result = nx_stream_abort(state->stream, &state->fill, true);
    } else {
        result = nx_stream_publish(state->stream, &state->fill, state->length,
                                   state->boundary);
    }
    if (result == NX_SUCCESS) {
        if (state->fault || state->gap)
            nx_stream_note_loss(state->stream, 1U);
        state->phase = RX_IDLE;
        state->fill = (nx_stream_fill_t){0};
    }
    return result;
}

static bool isolated(const nx_gd32_uart_rx_dma_t* state, const void* ptr,
                     size_t bytes, size_t alignment) {
    const nx_gd32_uart_rx_dma_config_t* config = state->config;
    return nx_io_dispatch_span(ptr, bytes, alignment) &&
           !nx_io_dispatch_overlap(state, sizeof(*state), ptr, bytes) &&
           !nx_io_dispatch_overlap(config, sizeof(*config), ptr, bytes) &&
           !nx_io_dispatch_overlap(
               config->regions, config->region_count * sizeof(*config->regions),
               ptr, bytes);
}

static nx_result_t validate_stream(const nx_gd32_uart_rx_dma_t* state,
                                   const nx_stream_t* stream) {
    if (!primary_sram(stream, sizeof(*stream), _Alignof(nx_stream_t)) ||
        !isolated(state, stream, sizeof(*stream), _Alignof(nx_stream_t)) ||
        !stream->count || stream->count > SIZE_MAX / sizeof(*stream->slots) ||
        !primary_sram(stream->slots, stream->count * sizeof(*stream->slots),
                      _Alignof(nx_stream_slot_t)) ||
        !isolated(state, stream->slots, stream->count * sizeof(*stream->slots),
                  _Alignof(nx_stream_slot_t)) ||
        stream->producer >= stream->count || stream->consumer >= stream->count)
        return NX_ERROR_INVALID;
    if (stream->stopping || stream->outstanding)
        return NX_ERROR_BUSY;
    const size_t bytes = stream->count * sizeof(*stream->slots);
    if (nx_io_dispatch_overlap(stream, sizeof(*stream), stream->slots, bytes))
        return NX_ERROR_INVALID;
    for (size_t i = 0; i < stream->count; ++i) {
        const nx_stream_slot_t* slot = &stream->slots[i];
        if (slot->capacity > UINT16_MAX || slot->state != NX_STREAM_SLOT_FREE ||
            !isolated(state, slot->data, slot->capacity, 1U) ||
            nx_io_dispatch_overlap(slot->data, slot->capacity, stream,
                                   sizeof(*stream)) ||
            nx_io_dispatch_overlap(slot->data, slot->capacity, stream->slots,
                                   bytes) ||
            (uintptr_t)slot->data > UINT32_MAX ||
            slot->capacity - 1U > UINT32_MAX - (uintptr_t)slot->data)
            return NX_ERROR_INVALID;
        nx_result_t result = nx_dma_buffer_validate(
            state->config->regions, state->config->region_count, slot->data,
            slot->capacity, 1U, NX_DMA_FROM_DEVICE);
        if (result != NX_SUCCESS)
            return result;
        for (size_t j = 0; j < i; ++j)
            if (nx_io_dispatch_overlap(slot->data, slot->capacity,
                                       stream->slots[j].data,
                                       stream->slots[j].capacity))
                return NX_ERROR_INVALID;
    }
    return NX_SUCCESS;
}

static nx_result_t arm(nx_gd32_uart_rx_dma_t* state) {
    if (!clocks() || !uart_owned(state) || (USART_CTL0(USART0) & UART_SOURCE) ||
        (USART_CTL2(USART0) & UART_DMA) || !lane_idle() || !vectors_idle() ||
        (NX_GD_UART_RX_STATUS() & UART_FACTS))
        return NX_ERROR_BUSY;
    nx_result_t result = nx_stream_reserve(state->stream, &state->fill);
    if (result != NX_SUCCESS)
        return result;

    state->phase = RX_RECEIVING;
    state->verified = state->fault = state->full = state->gap = false;
    state->boundary = 0U;
    DMA_CH2PADDR(DMA1) = UART_DATA;
    DMA_CH2M0ADDR(DMA1) = (uint32_t)(uintptr_t)state->fill.data;
    DMA_CH2CNT(DMA1) = (uint32_t)state->fill.capacity;
    DMA_CH2CTL(DMA1) = DMA_PLAN;
    nx_arch_dsb();
    if (!clocks() || DMA_CH2CTL(DMA1) != DMA_PLAN ||
        DMA_CH2PADDR(DMA1) != UART_DATA ||
        DMA_CH2M0ADDR(DMA1) != (uint32_t)(uintptr_t)state->fill.data ||
        DMA_CH2CNT(DMA1) != state->fill.capacity || !lane_owned(state))
        goto failed;
    state->verified = true;
    dma_channel_enable(DMA1, DMA_CH2);
    nx_arch_dsb();
    if (!clocks() || DMA_CH2CTL(DMA1) != (DMA_PLAN | DMA_ENABLED))
        goto failed;
    USART_CTL2(USART0) = UART_DMA;
    USART_CTL0(USART0) = USART_CTL0_UEN | UART_SOURCE;
    NVIC_EnableIRQ(DMA1_Channel2_IRQn);
    NVIC_EnableIRQ(USART0_IRQn);
    nx_arch_dsb();
    if (clocks() && USART_CTL0(USART0) == (USART_CTL0_UEN | UART_SOURCE) &&
        USART_CTL2(USART0) == UART_DMA && NVIC_GetEnableIRQ(USART0_IRQn) &&
        NVIC_GetEnableIRQ(DMA1_Channel2_IRQn))
        return NX_SUCCESS;

failed:
    /* Reserve succeeded, so report a retained fault through stream lifecycle.
     */
    state->fault = true;
    state->phase = RX_DRAINING;
    (void)detach(state);
    return NX_SUCCESS;
}

static nx_result_t rx_start(void* context, nx_stream_t* stream) {
    nx_gd32_uart_rx_dma_t* state = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!valid_state(state))
        return NX_ERROR_INVALID;
    if (!state->open)
        return NX_ERROR_STATE;
    if (state->stream)
        return NX_ERROR_BUSY;
    nx_result_t result = validate_stream(state, stream);
    if (result != NX_SUCCESS)
        return result;
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    state->stream = stream;
    result = arm(state);
    if (result != NX_SUCCESS)
        state->stream = NULL;
    nx_arch_irq_restore(guard);
    return result;
}

static void service(void* context) {
    nx_gd32_uart_rx_dma_t* state = context;
    if (!task() || !valid_state(state) || !state->stream ||
        state->stream->stopping)
        return;
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    observe(state);
    if (state->phase == RX_DRAINING || state->phase == RX_CLEARING)
        (void)finish(state);
    if (state->phase == RX_IDLE && nx_stream_can_reserve(state->stream))
        (void)arm(state);
    nx_arch_irq_restore(guard);
}

static nx_result_t rx_stop(void* context) {
    nx_gd32_uart_rx_dma_t* state = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!valid_state(state))
        return NX_ERROR_INVALID;
    if (!state->stream)
        return NX_SUCCESS;
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    (void)nx_stream_stop(state->stream);
    if (state->phase == RX_RECEIVING)
        state->phase = RX_DRAINING;
    nx_result_t result = state->phase == RX_IDLE ? NX_SUCCESS : finish(state);
    if (result == NX_SUCCESS) {
        result = nx_stream_stop(state->stream);
        if (result == NX_SUCCESS)
            state->stream = NULL;
    }
    nx_arch_irq_restore(guard);
    return result;
}

nx_result_t
nx_gd32_uart_rx_dma_admit(nx_gd32_uart_rx_dma_t* state,
                          const nx_gd32_uart_rx_dma_config_t* config) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!valid_state(state) ||
        !nx_io_dispatch_span(config, sizeof(*config),
                             _Alignof(nx_gd32_uart_rx_dma_config_t)) ||
        !config->region_count || config->region_count > 16U ||
        !nx_io_dispatch_span(config->regions,
                             config->region_count * sizeof(*config->regions),
                             _Alignof(nx_dma_memory_region_t)) ||
        nx_io_dispatch_overlap(state, sizeof(*state), config,
                               sizeof(*config)) ||
        nx_io_dispatch_overlap(state, sizeof(*state), config->regions,
                               config->region_count *
                                   sizeof(*config->regions)) ||
        config->baud < 1200U || config->baud > 115200U ||
        config->priority >= (1U << __NVIC_PRIO_BITS))
        return NX_ERROR_INVALID;
    return state->config || !vectors_idle() ? NX_ERROR_BUSY : NX_SUCCESS;
}

nx_result_t
nx_gd32_uart_rx_dma_prepare(nx_gd32_uart_rx_dma_t* state,
                            const nx_gd32_uart_rx_dma_config_t* config) {
    nx_result_t result = nx_gd32_uart_rx_dma_admit(state, config);
    if (result != NX_SUCCESS)
        return result;
    if (!clocks())
        return NX_ERROR_STATE;
    if (!lane_idle() || USART_CTL0(USART0) || USART_CTL1(USART0) ||
        USART_CTL2(USART0) || USART_CTL3(USART0) || USART_BAUD(USART0) ||
        USART_CHC(USART0) || USART_GP(USART0) || USART_RT(USART0) ||
        (NX_GD_UART_RX_STATUS() & UART_FACTS))
        return NX_ERROR_BUSY;

    state->config = config;
    state->uart_priority = (uint8_t)NVIC_GetPriority(USART0_IRQn);
    state->dma_priority = (uint8_t)NVIC_GetPriority(DMA1_Channel2_IRQn);
    usart_baudrate_set(USART0, config->baud);
    usart_enable(USART0);
    NVIC_SetPriority(USART0_IRQn, config->priority);
    NVIC_SetPriority(DMA1_Channel2_IRQn, config->priority);
    nx_arch_dsb();
    if (!clocks() || !uart_owned(state) ||
        NVIC_GetPriority(USART0_IRQn) != config->priority ||
        NVIC_GetPriority(DMA1_Channel2_IRQn) != config->priority)
        return NX_ERROR_IO;
    state->open = true;
    return NX_SUCCESS;
}

nx_result_t nx_gd32_uart_rx_dma_close(nx_gd32_uart_rx_dma_t* state) {
    nx_result_t result = rx_stop(state);
    if (result != NX_SUCCESS || !state->config)
        return result;
    if (!clocks() || !lane_idle() || !vectors_idle())
        return NX_ERROR_BUSY;
    const uint32_t control = USART_CTL0(USART0);
    const uint32_t baud = USART_BAUD(USART0);
    const uint32_t expected_baud =
        (IRC16M_VALUE + state->config->baud / 2U) / state->config->baud;
    if ((control && control != USART_CTL0_UEN) ||
        (baud && baud != expected_baud) || USART_CTL1(USART0) ||
        USART_CTL2(USART0) || USART_CTL3(USART0) || USART_CHC(USART0) ||
        USART_GP(USART0) || USART_RT(USART0))
        return NX_ERROR_BUSY;
    state->open = false;
    usart_disable(USART0);
    USART_BAUD(USART0) = 0U;
    NVIC_SetPriority(USART0_IRQn, state->uart_priority);
    NVIC_SetPriority(DMA1_Channel2_IRQn, state->dma_priority);
    nx_arch_dsb();
    if (!clocks() || USART_CTL0(USART0) || USART_BAUD(USART0) ||
        NVIC_GetPriority(USART0_IRQn) != state->uart_priority ||
        NVIC_GetPriority(DMA1_Channel2_IRQn) != state->dma_priority)
        return NX_ERROR_BUSY;
    *state = (nx_gd32_uart_rx_dma_t){0};
    return NX_SUCCESS;
}

static nx_result_t stop(void* context) {
    return nx_gd32_uart_rx_dma_close(context);
}

const nx_uart_ops_t nx_gd32_uart_rx_dma_ops = {
    .service = service, .stop = stop, .rx_start = rx_start, .rx_stop = rx_stop};
