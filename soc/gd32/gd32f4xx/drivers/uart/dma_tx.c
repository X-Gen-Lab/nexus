/**
 * \file            dma_tx.c
 * \brief           GD32F470 finite DMA transmission through USART0
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "gd32f4xx_dma.h"
#include "gd32f4xx_dma_tx.h"
#include "nexus/arch/arch.h"

#define DMA_FLAGS                                                              \
    (DMA_INTF_FTFIF | DMA_INTF_HTFIF | DMA_INTF_TAEIF | DMA_INTF_SDEIF |       \
     DMA_INTF_FEEIF)
#define DMA_ERRORS (DMA_INTF_TAEIF | DMA_INTF_SDEIF | DMA_INTF_FEEIF)
#define DMA_INTERRUPTS                                                         \
    (DMA_CHXCTL_FTFIE | DMA_CHXCTL_HTFIE | DMA_CHXCTL_TAEIE | DMA_CHXCTL_SDEIE)

/** \brief This single executor changes controller configuration in privileged
 * task context. */
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

/** \brief Registers can establish transfer state only in the unchanged
 * clock/reset domain. */
static bool clocks_live(void) {
    return (RCU_CTL & (RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB)) ==
               (RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB) &&
           (RCU_CFG0 & (RCU_CFG0_SCS | RCU_CFG0_SCSS | RCU_CFG0_AHBPSC |
                        RCU_CFG0_APB1PSC | RCU_CFG0_APB2PSC)) == 0U &&
           (RCU_AHB1EN & RCU_AHB1EN_DMA1EN) != 0U &&
           (RCU_APB2EN & RCU_APB2EN_USART0EN) != 0U &&
           (RCU_AHB1RST & RCU_AHB1RST_DMA1RST) == 0U &&
           (RCU_APB2RST & RCU_APB2RST_USART0RST) == 0U;
}

/** \brief Keep a borrow when inaccessible or reassigned registers cannot prove
 * detachment. */
static bool observable(nx_gd32_uart_dma_state_t* state) {
    nx_uart_tx_request_t* request = state->uart.active;
    if (clocks_live() &&
        (USART_CTL0(USART0) & (USART_CTL0_UEN | USART_CTL0_TEN)) ==
            (USART_CTL0_UEN | USART_CTL0_TEN) &&
        (request == NULL ||
         (DMA_CH7PADDR(DMA1) == (uint32_t)(uintptr_t)&USART_DATA(USART0) &&
          DMA_CH7M0ADDR(DMA1) == (uint32_t)(uintptr_t)request->data &&
          (DMA_CH7CTL(DMA1) & DMA_CHXCTL_PERIEN) ==
              ((uint32_t)DMA_SUBPERI4 << 25U)))) {
        return true;
    }
    if (request != NULL) {
        state->uart.draining = true;
        state->uart.terminal = false;
        state->uart.terminal_result = NX_ERROR_IO;
        (void)nx_request_transition(&request->base, NX_REQUEST_QUARANTINED);
    }
    return false;
}

/** \brief Snapshot the high-bank flags of the single reviewed physical lane. */
static uint32_t flags(void) {
    return (DMA_INTF1(DMA1) >> 22U) & DMA_FLAGS;
}

/** \brief W1C only this lane's observed bits, independently of other DMA
 * owners. */
static void ack(uint32_t bits) {
    DMA_INTC1(DMA1) = bits << 22U;
    nx_arch_dsb();
}

/** \brief No descriptor or payload may alias the DMA extension or its immutable
 * metadata. */
static bool disjoint(const nx_gd32_uart_dma_state_t* state, const void* p,
                     size_t bytes) {
    const nx_gd32_uart_dma_config_t* cfg = state->config;
    return nx_io_dispatch_span(p, bytes, 1U) &&
           !nx_io_dispatch_overlap(p, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(p, bytes, cfg, sizeof(*cfg)) &&
           !nx_io_dispatch_overlap(p, bytes, cfg->regions,
                                   cfg->region_count * sizeof(*cfg->regions));
}

nx_result_t nx_gd32_uart_dma_admit(nx_gd32_uart_dma_state_t* state,
                                   const nx_gd32_uart_dma_config_t* config) {
    if (state == NULL || config == NULL || config->region_count == 0U ||
        config->region_count > SIZE_MAX / sizeof(*config->regions) ||
        !nx_io_dispatch_span(config->regions,
                             config->region_count * sizeof(*config->regions),
                             _Alignof(nx_dma_memory_region_t)))
        return NX_ERROR_INVALID;
    nx_result_t result = nx_gd32_uart_admit(&state->uart, &config->uart);
    if (result != NX_SUCCESS)
        return result;
    size_t rx_bytes =
        config->uart.rx_capacity * sizeof(*config->uart.rx_storage);
    size_t region_bytes = config->region_count * sizeof(*config->regions);
    if (nx_io_dispatch_overlap(state, sizeof(*state), config,
                               sizeof(*config)) ||
        nx_io_dispatch_overlap(state, sizeof(*state), config->regions,
                               region_bytes) ||
        nx_io_dispatch_overlap(state, sizeof(*state), config->uart.rx_storage,
                               rx_bytes) ||
        nx_io_dispatch_overlap(config->uart.rx_storage, rx_bytes, config,
                               sizeof(*config)) ||
        nx_io_dispatch_overlap(config->uart.rx_storage, rx_bytes,
                               config->regions, region_bytes))
        return NX_ERROR_INVALID;
    if (state->config != NULL || NVIC_GetEnableIRQ(DMA1_Channel7_IRQn) != 0U ||
        NVIC_GetActive(DMA1_Channel7_IRQn) != 0U ||
        NVIC_GetPendingIRQ(DMA1_Channel7_IRQn) != 0U)
        return NX_ERROR_BUSY;
    return NX_SUCCESS;
}

nx_result_t nx_gd32_uart_dma_prepare(nx_gd32_uart_dma_state_t* state,
                                     const nx_gd32_uart_dma_config_t* config) {
    nx_result_t result = nx_gd32_uart_dma_admit(state, config);
    if (result != NX_SUCCESS)
        return result;
    if (!clocks_live())
        return NX_ERROR_STATE;
    if (DMA_CH7CTL(DMA1) != 0U || DMA_CH7CNT(DMA1) != 0U ||
        DMA_CH7PADDR(DMA1) != 0U || DMA_CH7M0ADDR(DMA1) != 0U ||
        DMA_CH7M1ADDR(DMA1) != 0U || flags() != 0U ||
        (DMA_CH7FCTL(DMA1) & (DMA_CHXFCTL_MDMEN | DMA_CHXFCTL_FEEIE)) != 0U)
        return NX_ERROR_BUSY;
    state->config = config;
    state->saved_priority = (uint8_t)NVIC_GetPriority(DMA1_Channel7_IRQn);
    result = nx_gd32_uart_prepare(&state->uart, &config->uart);
    if (result != NX_SUCCESS)
        return result;
    state->owns_vector = true;
    NVIC_SetPriority(DMA1_Channel7_IRQn, config->uart.priority);
    nx_arch_dsb();
    if (NVIC_GetPriority(DMA1_Channel7_IRQn) != config->uart.priority)
        return NX_ERROR_IO;
    NVIC_EnableIRQ(DMA1_Channel7_IRQn);
    nx_arch_dsb();
    return NVIC_GetEnableIRQ(DMA1_Channel7_IRQn) ? NX_SUCCESS : NX_ERROR_IO;
}

nx_result_t nx_gd32_uart_dma_validate(void* context,
                                      const nx_uart_tx_request_t* request) {
    nx_gd32_uart_dma_state_t* state = context;
    if (state == NULL || request == NULL)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (state->config == NULL || !state->owns_vector)
        return NX_ERROR_STATE;
    if (!disjoint(state, request, sizeof(*request)))
        return NX_ERROR_INVALID;
    nx_result_t result = nx_gd32_uart_validate(&state->uart, request);
    if (result != NX_SUCCESS)
        return result;
    if (request->length > UINT16_MAX ||
        !disjoint(state, request->data, request->length))
        return NX_ERROR_INVALID;
    if (!observable(state))
        return NX_ERROR_STATE;
    if ((DMA_CH7CTL(DMA1) & DMA_CHXCTL_CHEN) != 0U)
        return NX_ERROR_BUSY;
    return nx_dma_buffer_validate(state->config->regions,
                                  state->config->region_count, request->data,
                                  request->length, 1U, NX_DMA_TO_DEVICE);
}

/** \brief Withdraw channel and peripheral requests. A write to CHEN needs
 * hardware readback. */
static void detach(void) {
    USART_CTL2(USART0) &= ~(uint32_t)USART_CTL2_DENT;
    dma_interrupt_disable(DMA1, DMA_CH7, DMA_INTERRUPTS);
    dma_channel_disable(DMA1, DMA_CH7);
    nx_arch_dsb();
}

/** \brief Start an upper bound for a full shift register and its pending data
 * byte. */
static void drain(nx_gd32_uart_dma_state_t* state, nx_result_t reason) {
    nx_gd32_uart_state_t* uart = &state->uart;
    if (!uart->draining) {
        uart->draining = true;
        uart->terminal_result = reason;
        state->drain_deadline = nx_deadline_after(
            nx_time_now_us(), 20000000U / uart->config->baud + 100U);
        (void)nx_request_transition(&uart->active->base, NX_REQUEST_DRAINING);
    } else if (reason == NX_ERROR_IO ||
               (reason != NX_SUCCESS && uart->terminal_result == NX_SUCCESS)) {
        uart->terminal_result = reason;
    }
    detach();
    usart_interrupt_enable(USART0, USART_INT_TC);
}

/** \brief Program one ordinary 8-bit memory-to-peripheral transfer before
 * asserting DENT. */
static nx_result_t start(void* context, nx_uart_tx_request_t* request,
                         bool queued) {
    nx_result_t result = nx_gd32_uart_dma_validate(context, request);
    if (result != NX_SUCCESS)
        return result;
    if (nx_request_state(&request->base) !=
        (queued ? NX_REQUEST_QUEUED : NX_REQUEST_READY))
        return NX_ERROR_STATE;
    nx_gd32_uart_dma_state_t* state = context;
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    result = queued ? nx_request_transition(&request->base, NX_REQUEST_ACTIVE)
                    : nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result == NX_SUCCESS) {
        state->uart.active = request;
        state->uart.draining = false;
        state->uart.terminal = false;
        state->uart.terminal_result = NX_SUCCESS;
        state->memory_complete = false;
        ack(flags());
        NVIC_ClearPendingIRQ(DMA1_Channel7_IRQn);
        dma_single_data_parameter_struct transfer = {
            .periph_addr = (uint32_t)(uintptr_t)&USART_DATA(USART0),
            .periph_inc = DMA_PERIPH_INCREASE_DISABLE,
            .memory0_addr = (uint32_t)(uintptr_t)request->data,
            .memory_inc = DMA_MEMORY_INCREASE_ENABLE,
            .periph_memory_width = DMA_PERIPH_WIDTH_8BIT,
            .circular_mode = DMA_CIRCULAR_MODE_DISABLE,
            .direction = DMA_MEMORY_TO_PERIPH,
            .number = (uint32_t)request->length,
            .priority = DMA_PRIORITY_HIGH};
        dma_single_data_mode_init(DMA1, DMA_CH7, &transfer);
        dma_channel_subperipheral_select(DMA1, DMA_CH7, DMA_SUBPERI4);
        dma_interrupt_enable(DMA1, DMA_CH7,
                             DMA_INT_FTF | DMA_INT_TAE | DMA_INT_SDE);
        usart_flag_clear(USART0, USART_FLAG_TC);
        nx_arch_dsb();
        dma_channel_enable(DMA1, DMA_CH7);
        USART_CTL2(USART0) |= USART_CTL2_DENT;
        nx_arch_dsb();
        if ((DMA_CH7CTL(DMA1) & DMA_CHXCTL_CHEN) == 0U &&
            DMA_CH7CNT(DMA1) != 0U)
            drain(state, NX_ERROR_IO);
    }
    nx_arch_irq_restore(saved);
    return result;
}

/** \brief Borrow a READY request exactly once. */
static nx_result_t submit(void* context, nx_uart_tx_request_t* request) {
    return start(context, request, false);
}
/** \brief Advance an already QUEUED adapter request. */
static nx_result_t admitted(void* context, nx_uart_tx_request_t* request) {
    return start(context, request, true);
}

void nx_gd32_uart_dma_irq(nx_gd32_uart_dma_state_t* state) {
    if (state == NULL || !state->owns_vector || !observable(state))
        return;
    uint32_t observed = flags();
    if (observed == 0U)
        return;
    if (state->uart.active != NULL) {
        if ((observed & DMA_ERRORS) != 0U)
            drain(state, NX_ERROR_IO);
        else if (!state->uart.draining && (observed & DMA_INTF_FTFIF) != 0U) {
            state->memory_complete = DMA_CH7CNT(DMA1) == 0U;
            drain(state, state->memory_complete ? NX_SUCCESS : NX_ERROR_IO);
        }
    }
    ack(observed);
}

void nx_gd32_uart_dma_usart_irq(nx_gd32_uart_dma_state_t* state) {
    if (state != NULL && state->owns_vector && observable(state))
        nx_gd32_uart_irq(&state->uart);
}

/** \brief Cancel the active borrow, retaining all storage until independent
 * readbacks agree. */
static nx_result_t cancel(void* context, nx_uart_tx_request_t* request) {
    nx_gd32_uart_dma_state_t* state = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (state == NULL || request == NULL)
        return NX_ERROR_INVALID;
    if (state->uart.active != request) {
        return state->last_settled_address == (uintptr_t)request &&
                       nx_request_state(&request->base) == NX_REQUEST_SETTLED
                   ? NX_SUCCESS
                   : NX_ERROR_STATE;
    }
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (observable(state) &&
        !(state->memory_complete && state->uart.terminal)) {
        drain(state, NX_ERROR_CANCELLED);
    }
    nx_arch_irq_restore(saved);
    return NX_SUCCESS;
}

/** \brief Only the task executor publishes a terminal result after DMA and wire
 * detach. */
static void service(void* context) {
    nx_gd32_uart_dma_state_t* state = context;
    if (state == NULL || !task() || state->uart.active == NULL)
        return;
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_uart_tx_request_t* request = state->uart.active;
    if (!observable(state)) {
        nx_arch_irq_restore(saved);
        return;
    }
    nx_gd32_uart_dma_irq(state);
    if (!observable(state)) {
        nx_arch_irq_restore(saved);
        return;
    }
    nx_time_us_t now = nx_time_now_us();
    if (!state->uart.terminal && state->uart.terminal_result == NX_SUCCESS &&
        nx_deadline_expired(request->base.deadline, now))
        drain(state, NX_ERROR_TIMEOUT);
    if (state->uart.draining) {
        detach();
        const uint32_t remaining = DMA_CH7CNT(DMA1);
        const bool disabled = (DMA_CH7CTL(DMA1) & DMA_CHXCTL_CHEN) == 0U;
        const bool wire = state->uart.terminal ||
                          (USART_STAT0(USART0) & USART_STAT0_TC) != 0U ||
                          (disabled && remaining == request->length &&
                           !state->memory_complete);
        nx_dma_drain_facts_t facts = {
            .length = request->length,
            .remaining = remaining,
            .engine_disabled = disabled,
            .irq_detached = (DMA_CH7CTL(DMA1) & DMA_INTERRUPTS) == 0U &&
                            (USART_CTL2(USART0) & USART_CTL2_DENT) == 0U,
            .peripheral_idle = wire};
        if (observable(state) && nx_dma_drain_check(&facts) == NX_SUCCESS) {
            uint32_t terminal = flags();
            if ((terminal & DMA_ERRORS) != 0U)
                state->uart.terminal_result = NX_ERROR_IO;
            ack(terminal);
            usart_interrupt_disable(USART0, USART_INT_TC);
            NVIC_ClearPendingIRQ(DMA1_Channel7_IRQn);
            nx_arch_dsb();
            if (!observable(state) || (flags() & DMA_ERRORS) != 0U ||
                NVIC_GetPendingIRQ(DMA1_Channel7_IRQn)) {
                state->uart.terminal_result = NX_ERROR_IO;
                nx_arch_irq_restore(saved);
                return;
            }
            const nx_result_t result = state->uart.terminal_result;
            const size_t done = result == NX_SUCCESS && state->memory_complete
                                    ? request->length
                                    : 0U;
            state->last_settled_address = (uintptr_t)request;
            state->uart.active = NULL;
            state->uart.draining = false;
            nx_request_settle(&request->base, result, done);
        } else if (nx_deadline_expired(state->drain_deadline, now)) {
            if (state->uart.terminal_result == NX_SUCCESS)
                state->uart.terminal_result = NX_ERROR_IO;
            (void)nx_request_transition(&request->base, NX_REQUEST_QUARANTINED);
        }
    }
    nx_arch_irq_restore(saved);
}

nx_result_t nx_gd32_uart_dma_close(nx_gd32_uart_dma_state_t* state) {
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (state->config == NULL)
        return NX_SUCCESS;
    if (state->uart.active != NULL) {
        state->uart.closing = true;
        (void)cancel(state, state->uart.active);
        return NX_ERROR_BUSY;
    }
    if (state->owns_vector) {
        if (!observable(state))
            return NX_ERROR_IO;
        detach();
        if ((DMA_CH7CTL(DMA1) & (DMA_CHXCTL_CHEN | DMA_INTERRUPTS)) != 0U)
            return NX_ERROR_BUSY;
        NVIC_DisableIRQ(DMA1_Channel7_IRQn);
        ack(flags());
        NVIC_ClearPendingIRQ(DMA1_Channel7_IRQn);
        nx_arch_dsb();
        nx_arch_isb();
        if (NVIC_GetEnableIRQ(DMA1_Channel7_IRQn) ||
            NVIC_GetActive(DMA1_Channel7_IRQn) ||
            NVIC_GetPendingIRQ(DMA1_Channel7_IRQn))
            return NX_ERROR_IO;
        NVIC_SetPriority(DMA1_Channel7_IRQn, state->saved_priority);
        DMA_CH7CTL(DMA1) = 0U;
        DMA_CH7CNT(DMA1) = 0U;
        DMA_CH7PADDR(DMA1) = 0U;
        DMA_CH7M0ADDR(DMA1) = 0U;
        nx_arch_dsb();
        state->owns_vector = false;
    }
    nx_result_t result = nx_gd32_uart_close(&state->uart);
    if (result == NX_SUCCESS)
        state->config = NULL;
    return result;
}

/** \brief Exclude the full DMA owner and its immutable regions from writable RX
 * output. */
static bool rx_independent(const nx_gd32_uart_dma_state_t* state,
                           const void* out, size_t bytes, const size_t* count) {
    return state != NULL && state->config != NULL &&
           disjoint(state, out, bytes) &&
           disjoint(state, count, sizeof(*count));
}

/** \brief RX retains its independently owned IRQ ring in the common UART
 * prefix. */
static nx_result_t read_bytes(void* context, uint8_t* out, size_t cap,
                              size_t* count) {
    if (!rx_independent(context, out, cap, count))
        return NX_ERROR_INVALID;
    return nx_gd32_uart_ops.read_bytes(context, out, cap, count);
}
/** \brief Preserve timestamped receive events during finite TX DMA. */
static nx_result_t read_events(void* context, nx_uart_rx_event_t* out,
                               size_t cap, size_t* count) {
    if (cap > SIZE_MAX / sizeof(*out) ||
        !rx_independent(context, out, cap * sizeof(*out), count))
        return NX_ERROR_INVALID;
    return nx_gd32_uart_ops.read_events(context, out, cap, count);
}
/** \brief Never stop a DMA owner's UART before its borrowed transfer has
 * drained. */
static nx_result_t stop(void* context) {
    return nx_gd32_uart_dma_close(context);
}
const nx_uart_ops_t nx_gd32_uart_dma_ops = {.submit = submit,
                                            .start_admitted = admitted,
                                            .cancel = cancel,
                                            .service = service,
                                            .read_events = read_events,
                                            .read_bytes = read_bytes,
                                            .stop = stop};
