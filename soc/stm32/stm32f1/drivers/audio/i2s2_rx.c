/**
 * \file            i2s2_rx.c
 * \brief           F103ZE HSI8 finite and staged I2S2 master reception.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "i2s2_rx.h"
#include "dispatch_checks.h"
#include "private/hardware.h"
#include "stm32f1xx_ll_gpio.h"
#include "system/platform.h"
#include <string.h>

#if !defined(STM32F103xE)
#error "This I2S2 receiver is reviewed for STM32F103ZET6"
#endif

#ifndef NX_STM32F1_SPI_STATUS
#define NX_STM32F1_SPI_STATUS(reg) ((reg)->SR)
#endif
#ifndef NX_STM32F1_SPI_RECEIVE
#define NX_STM32F1_SPI_RECEIVE(reg)                                            \
    (*(volatile uint16_t*)(uintptr_t) & (reg)->DR)
#endif
#ifndef NX_STM32F1_IRQ_ENABLED
#define NX_STM32F1_IRQ_ENABLED(irq)             NVIC_GetEnableIRQ(irq)
#define NX_STM32F1_IRQ_PENDING(irq)             NVIC_GetPendingIRQ(irq)
#define NX_STM32F1_IRQ_ACTIVE(irq)              NVIC_GetActive(irq)
#define NX_STM32F1_IRQ_PRIORITY(irq)            NVIC_GetPriority(irq)
#define NX_STM32F1_IRQ_SET_PRIORITY(irq, value) NVIC_SetPriority((irq), (value))
#define NX_STM32F1_IRQ_ENABLE(irq)              NVIC_EnableIRQ(irq)
#define NX_STM32F1_IRQ_DISABLE(irq)             NVIC_DisableIRQ(irq)
#define NX_STM32F1_IRQ_CLEAR(irq)               NVIC_ClearPendingIRQ(irq)
#endif

#define RX_IRQ  DMA1_Channel4_IRQn
#define RX_LANE DMA1_Channel4
#define WS_PIN  12U
#define CK_PIN  13U
#define SD_PIN  15U
#define RX_PINS ((uint16_t)((1U << WS_PIN) | (1U << CK_PIN) | (1U << SD_PIN)))
#define GPIO_AF ((uint32_t)(GPIO_CRL_CNF0_1 | LL_GPIO_SPEED_FREQ_HIGH))
#define RX_PIN_MODES                                                           \
    ((GPIO_AF << (4U * (WS_PIN - 8U))) | (GPIO_AF << (4U * (CK_PIN - 8U))) |   \
     (GPIO_CRH_CNF15_0))
#define RX_FORMAT                                                              \
    ((uint32_t)(SPI_I2SCFGR_I2SMOD | SPI_I2SCFGR_I2SCFG | SPI_I2SCFGR_CHLEN))
#define RX_BCLK_DIVISOR UINT32_C(15)
#define RX_FRAME_CYCLES (64U * RX_BCLK_DIVISOR)
#define RX_DIVIDER                                                             \
    ((RX_BCLK_DIVISOR / 2U) | ((RX_BCLK_DIVISOR & 1U) * SPI_I2SPR_ODD))
#define RX_RATE_NUMERATOR   UINT32_C(25000)
#define RX_RATE_DENOMINATOR UINT32_C(3)
#define RX_FAULTS           ((uint32_t)(SPI_SR_OVR | SPI_SR_UDR))
#define RX_RIGHT            ((uint32_t)(SPI_SR_RXNE | SPI_SR_CHSIDE))
#define DMA_MODE                                                               \
    ((uint32_t)(DMA_CCR_MINC | DMA_CCR_PSIZE_0 | DMA_CCR_MSIZE_0 |             \
                DMA_CCR_PL_1 | DMA_CCR_TCIE | DMA_CCR_TEIE))
#define DMA_ACTIVE                                                             \
    ((uint32_t)(DMA_CCR_EN | DMA_CCR_TCIE | DMA_CCR_HTIE | DMA_CCR_TEIE))
#define DMA_EVENTS ((uint32_t)(DMA_ISR_TCIF4 | DMA_ISR_HTIF4 | DMA_ISR_TEIF4))
#define DMA_ACK                                                                \
    ((uint32_t)(DMA_IFCR_CTCIF4 | DMA_IFCR_CHTIF4 | DMA_IFCR_CTEIF4))
#define TAIL_POLLS   128U
#define MAX_TAIL_US  UINT32_C(80)
#define MAX_STOP_US  UINT32_C(24)
#define MIN_WAIT_US  UINT32_C(3)
#define SLOT_WAIT_US UINT32_C(65)
#define MAX_DRAIN_US UINT32_C(1000)

_Static_assert(UINT32_C(8000000) * RX_RATE_DENOMINATOR ==
                   RX_FRAME_CYCLES * RX_RATE_NUMERATOR,
               "Fixed Philips RX rate must match the programmed prescaler");

static bool vector_idle(IRQn_Type irq) {
    return !NX_STM32F1_IRQ_ENABLED(irq) && !NX_STM32F1_IRQ_PENDING(irq) &&
           !NX_STM32F1_IRQ_ACTIVE(irq);
}

static bool dma_clock(void) {
    return (RCC->AHBENR & RCC_AHBENR_DMA1EN) != 0U;
}

static bool spi_clock(void) {
    return (RCC->APB1ENR & RCC_APB1ENR_SPI2EN) != 0U;
}

static bool hsi8(void) {
    return nx_stm32f1_system_live() && (RCC->CR & RCC_CR_HSIRDY) != 0U &&
           (RCC->CFGR & (RCC_CFGR_SWS | RCC_CFGR_HPRE | RCC_CFGR_PPRE1)) ==
               RCC_CFGR_SWS_HSI;
}

static bool source_clocks(void) {
    return hsi8() && dma_clock() && spi_clock() &&
           (RCC->APB2ENR & RCC_APB2ENR_IOPBEN) != 0U;
}

static bool format_ready(void) {
    return nx_stm32f1_write_masked(&SPI2->I2SPR, UINT16_MAX, RX_DIVIDER) &&
           nx_stm32f1_write_masked(&SPI2->I2SCFGR, UINT16_MAX, RX_FORMAT);
}

nx_result_t
nx_stm32f1_i2s2_rx_admit(const nx_stm32f1_i2s2_rx_t* state,
                         const nx_stm32f1_i2s2_rx_config_t* config) {
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state == NULL || config == NULL || config->regions == NULL ||
        config->region_count == 0U || config->region_count > 16U ||
        config->priority >= (1U << __NVIC_PRIO_BITS))
        return NX_ERROR_INVALID;
    if (state->config != NULL || spi_clock() ||
        (RCC->APB1RSTR & RCC_APB1RSTR_SPI2RST) != 0U || !vector_idle(RX_IRQ) ||
        !vector_idle(SPI2_IRQn))
        return NX_ERROR_BUSY;
    return NX_SUCCESS;
}

nx_result_t
nx_stm32f1_i2s2_rx_prepare(nx_stm32f1_i2s2_rx_t* state,
                           const nx_stm32f1_i2s2_rx_config_t* config) {
    nx_result_t result = nx_stm32f1_i2s2_rx_admit(state, config);
    if (result != NX_SUCCESS)
        return result;
    if (!hsi8())
        return NX_ERROR_STATE;
    state->config = config;
    state->gate_added = !dma_clock();
    if (state->gate_added &&
        !nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_DMA1EN,
                                 RCC_AHBENR_DMA1EN))
        return NX_ERROR_IO;
    if (RX_LANE->CCR != 0U || RX_LANE->CNDTR != 0U || RX_LANE->CPAR != 0U ||
        RX_LANE->CMAR != 0U || (DMA1->ISR & DMA_EVENTS) != 0U)
        return NX_ERROR_BUSY;
    state->lane_owned = true;
    state->spi_gate_added = true;
    if (!nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_SPI2EN,
                                 RCC_APB1ENR_SPI2EN))
        return NX_ERROR_IO;
    if (SPI2->CR1 != 0U || SPI2->CR2 != 0U || SPI2->I2SCFGR != 0U ||
        SPI2->I2SPR != 2U || (NX_STM32F1_SPI_STATUS(SPI2) & SPI_SR_BSY) != 0U)
        return NX_ERROR_BUSY;
    state->spi_owned = true;
    result = nx_stm32f1_pads_capture(&state->pads, GPIOB, RX_PINS);
    if (result != NX_SUCCESS)
        return result;
    result = nx_stm32f1_pads_apply(&state->pads, 0U, RX_PIN_MODES,
                                   state->pads.latch & ~(uint32_t)RX_PINS);
    if (result != NX_SUCCESS)
        return result;
    if (!format_ready())
        return NX_ERROR_IO;
    state->previous_priority = (uint8_t)NX_STM32F1_IRQ_PRIORITY(RX_IRQ);
    state->irq_owned = true;
    NX_STM32F1_IRQ_SET_PRIORITY(RX_IRQ, config->priority);
    if (NX_STM32F1_IRQ_PRIORITY(RX_IRQ) != config->priority)
        return NX_ERROR_IO;
    state->ready = true;
    return NX_SUCCESS;
}

static bool span(const nx_stm32f1_i2s2_rx_t* state, const void* ptr,
                 size_t bytes, size_t alignment) {
    const uintptr_t begin = (uintptr_t)ptr;
    if (!nx_io_dispatch_span(ptr, bytes, alignment))
        return false;
    const uintptr_t end = begin + bytes;
    const nx_stm32f1_i2s2_rx_config_t* config = state->config;
    return !(begin < UINT32_C(0x60000000) && end > UINT32_C(0x40000000)) &&
           !(begin < UINT32_C(0xf0000000) && end > UINT32_C(0xe0000000)) &&
           !nx_io_dispatch_overlap(ptr, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(ptr, bytes, config, sizeof(*config)) &&
           !nx_io_dispatch_overlap(ptr, bytes, config->regions,
                                   config->region_count *
                                       sizeof(*config->regions));
}

static bool disjoint_request(const nx_audio_request_t* request, const void* ptr,
                             size_t bytes) {
    const nx_frame_stream_t* frame = request->rx;
    const nx_stream_t* stream = frame->stream;
    return !nx_io_dispatch_overlap(ptr, bytes, request, sizeof(*request)) &&
           !nx_io_dispatch_overlap(ptr, bytes, frame, sizeof(*frame)) &&
           !nx_io_dispatch_overlap(ptr, bytes, stream, sizeof(*stream)) &&
           !nx_io_dispatch_overlap(ptr, bytes, stream->slots,
                                   stream->count * sizeof(*stream->slots));
}

static nx_result_t receive_buffer(const nx_stm32f1_i2s2_rx_t* state,
                                  const nx_audio_request_t* request) {
    if (!span(state, request, sizeof(*request), _Alignof(nx_audio_request_t)) ||
        request->tx != NULL ||
        !span(state, request->rx, sizeof(*request->rx),
              _Alignof(nx_frame_stream_t)))
        return NX_ERROR_INVALID;
    const nx_frame_stream_t* frame = request->rx;
    const nx_stream_t* stream = frame->stream;
    if (!span(state, stream, sizeof(*stream), _Alignof(nx_stream_t)) ||
        nx_io_dispatch_overlap(request, sizeof(*request), frame,
                               sizeof(*frame)) ||
        nx_io_dispatch_overlap(request, sizeof(*request), stream,
                               sizeof(*stream)) ||
        nx_io_dispatch_overlap(frame, sizeof(*frame), stream,
                               sizeof(*stream)) ||
        stream->count == 0U ||
        stream->count > SIZE_MAX / sizeof(*stream->slots) ||
        stream->producer >= stream->count)
        return NX_ERROR_INVALID;
    const size_t slots_bytes = stream->count * sizeof(*stream->slots);
    if (!span(state, stream->slots, slots_bytes, _Alignof(nx_stream_slot_t)) ||
        nx_io_dispatch_overlap(stream->slots, slots_bytes, request,
                               sizeof(*request)) ||
        nx_io_dispatch_overlap(stream->slots, slots_bytes, frame,
                               sizeof(*frame)) ||
        nx_io_dispatch_overlap(stream->slots, slots_bytes, stream,
                               sizeof(*stream)))
        return NX_ERROR_INVALID;
    const nx_frame_plane_t* plane = &frame->layout.planes[0];
    const size_t bytes = frame->layout.bytes;
    const nx_stream_slot_t* slot = &stream->slots[stream->producer];
    if (frame->layout.plane_count != 1U || plane->offset != 0U ||
        plane->row_bytes == 0U || plane->row_bytes != plane->stride ||
        plane->rows == 0U || plane->rows > SIZE_MAX / plane->row_bytes ||
        plane->rows * plane->row_bytes != bytes || bytes % 4U != 0U ||
        bytes > (size_t)2U * UINT16_MAX || slot->capacity < bytes ||
        !span(state, slot->data, bytes, 2U) ||
        !disjoint_request(request, slot->data, bytes))
        return NX_ERROR_INVALID;
    if (stream->stopping || stream->outstanding != 0U ||
        slot->state != NX_STREAM_SLOT_FREE)
        return NX_ERROR_BUSY;
    return nx_dma_buffer_validate(state->config->regions,
                                  state->config->region_count, slot->data,
                                  bytes, 2U, NX_DMA_FROM_DEVICE);
}

static bool disable_sources(void) {
    NX_STM32F1_IRQ_DISABLE(RX_IRQ);
    const bool request_off =
        nx_stm32f1_write_masked(&SPI2->CR2, SPI_CR2_RXDMAEN, 0U);
    const bool lane_off =
        nx_stm32f1_write_masked(&RX_LANE->CCR, DMA_ACTIVE, 0U);
    nx_arch_dsb();
    return request_off && lane_off && !NX_STM32F1_IRQ_ENABLED(RX_IRQ);
}

static void drain(nx_stm32f1_i2s2_rx_t* state, nx_result_t result,
                  nx_time_us_t now) {
    if (state->draining)
        return;
    state->terminal = result;
    state->draining = true;
    if (nx_deadline_finite_after(now, MAX_DRAIN_US, &state->drain_deadline) !=
        NX_SUCCESS)
        state->drain_deadline = 0U;
    (void)nx_request_transition(&state->active->base, NX_REQUEST_DRAINING);
    NX_STM32F1_IRQ_DISABLE(RX_IRQ);
    if (source_clocks())
        (void)disable_sources();
}

/** \brief Wait at least one BCLK and leave the next word unstarted.
 * \note TIM2 and BCLK share HSI. Three observed TIM2 ticks guarantee at
 * least 16 HSI cycles, covering the 15-cycle BCLK. The timestamp before an
 * empty SR read bounds the checked I2SE write to 24 ticks within the 30-tick
 * padding.
 */
static nx_result_t stop_at_sample(nx_stm32f1_i2s2_rx_t* state,
                                  nx_time_us_t last_empty) {
    const nx_time_us_t full = nx_time_now_us();
    for (unsigned poll = 0U; poll < TAIL_POLLS; ++poll) {
        const nx_time_us_t now = nx_time_now_us();
        const uint32_t status = NX_STM32F1_SPI_STATUS(SPI2);
        if (now - last_empty >= MAX_STOP_US ||
            (status & (RX_RIGHT | RX_FAULTS)) != RX_RIGHT)
            return NX_ERROR_IO;
        if (now - full < MIN_WAIT_US)
            continue;
        if (!nx_stm32f1_write_masked(&SPI2->I2SCFGR, SPI_I2SCFGR_I2SE, 0U))
            return NX_ERROR_IO;
        state->wire_stopped_at = nx_time_now_us();
        if (state->wire_stopped_at - last_empty >= MAX_STOP_US ||
            !source_clocks() || (DMA1->ISR & DMA_ISR_TEIF4) != 0U ||
            (NX_STM32F1_SPI_STATUS(SPI2) & (RX_RIGHT | RX_FAULTS)) != RX_RIGHT)
            return NX_ERROR_IO;
        const uint16_t tail = NX_STM32F1_SPI_RECEIVE(SPI2);
        if ((NX_STM32F1_SPI_STATUS(SPI2) & (SPI_SR_RXNE | RX_FAULTS)) != 0U)
            return NX_ERROR_IO;
        state->tail = tail;
        return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}

static nx_result_t capture_tail(nx_stm32f1_i2s2_rx_t* state) {
    if (!disable_sources() || RX_LANE->CNDTR != 0U ||
        (DMA1->ISR & (DMA_ISR_TCIF4 | DMA_ISR_TEIF4)) != DMA_ISR_TCIF4 ||
        SPI2->I2SCFGR != (RX_FORMAT | SPI_I2SCFGR_I2SE) ||
        SPI2->I2SPR != RX_DIVIDER || SPI2->CR2 != 0U)
        return NX_ERROR_IO;
    const nx_time_us_t start = nx_time_now_us();
    if ((NX_STM32F1_SPI_STATUS(SPI2) & (SPI_SR_RXNE | RX_FAULTS)) != 0U)
        return NX_ERROR_IO;
    nx_time_us_t last_empty = start;
    for (unsigned poll = 0U; poll < TAIL_POLLS; ++poll) {
        const nx_time_us_t before = nx_time_now_us();
        if (before - start >= MAX_TAIL_US)
            break;
        const uint32_t status = NX_STM32F1_SPI_STATUS(SPI2);
        if ((status & RX_FAULTS) != 0U)
            return NX_ERROR_IO;
        if ((status & SPI_SR_RXNE) != 0U)
            return (status & SPI_SR_CHSIDE) != 0U
                       ? stop_at_sample(state, last_empty)
                       : NX_ERROR_IO;
        last_empty = before;
    }
    return NX_ERROR_TIMEOUT;
}

void nx_stm32f1_i2s2_rx_irq(nx_stm32f1_i2s2_rx_t* state) {
    /* Thread mutations mask this vector. Higher-priority IRQs can preempt
     * the wait; all elapsed time is charged against the witnessed deadline. */
    if (state != NULL && state->active != NULL && !state->draining) {
        const nx_time_us_t now = nx_time_now_us();
        if (!source_clocks() || (DMA1->ISR & DMA_ISR_TEIF4) != 0U) {
            drain(state, NX_ERROR_IO, now);
        } else if (nx_deadline_expired(state->active->base.deadline, now)) {
            drain(state, NX_ERROR_TIMEOUT, now);
        } else if ((DMA1->ISR & DMA_ISR_TCIF4) != 0U) {
            const nx_result_t terminal = capture_tail(state);
            drain(state, terminal, nx_time_now_us());
        }
    }
}

static bool arm_receiver(const volatile void* memory, uint32_t halfwords,
                         uint32_t mode) {
    if (!nx_stm32f1_write_masked(&RX_LANE->CPAR, UINT32_MAX,
                                 (uint32_t)(uintptr_t)&SPI2->DR) ||
        !nx_stm32f1_write_masked(&RX_LANE->CMAR, UINT32_MAX,
                                 (uint32_t)(uintptr_t)memory) ||
        !nx_stm32f1_write_masked(&RX_LANE->CNDTR, UINT16_MAX, halfwords) ||
        !nx_stm32f1_write_masked(&RX_LANE->CCR, UINT16_MAX, mode | DMA_CCR_EN))
        return false;
    NX_STM32F1_IRQ_ENABLE(RX_IRQ);
    nx_arch_dsb();
    return NX_STM32F1_IRQ_ENABLED(RX_IRQ) &&
           nx_stm32f1_write_masked(&SPI2->CR2, SPI_CR2_RXDMAEN,
                                   SPI_CR2_RXDMAEN) &&
           nx_stm32f1_write_masked(&SPI2->I2SCFGR, SPI_I2SCFGR_I2SE,
                                   SPI_I2SCFGR_I2SE);
}

static bool receiver_idle(void) {
    return SPI2->I2SCFGR == RX_FORMAT && SPI2->I2SPR == RX_DIVIDER &&
           SPI2->CR2 == 0U && (RX_LANE->CCR & DMA_ACTIVE) == 0U &&
           (NX_STM32F1_SPI_STATUS(SPI2) & (SPI_SR_RXNE | RX_FAULTS)) == 0U &&
           (DMA1->ISR & DMA_EVENTS) == 0U && vector_idle(RX_IRQ) &&
           vector_idle(SPI2_IRQn);
}

static nx_result_t submit(void* context, nx_audio_request_t* request) {
    nx_stm32f1_i2s2_rx_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!state->ready || state->closing || !source_clocks())
        return NX_ERROR_STATE;
    if (state->active != NULL)
        return NX_ERROR_BUSY;
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_result_t result = receive_buffer(state, request);
    const nx_time_us_t now = nx_time_now_us();
    if (result == NX_SUCCESS && request->base.deadline == NX_DEADLINE_NEVER)
        result = NX_ERROR_UNSUPPORTED;
    if (result == NX_SUCCESS &&
        nx_deadline_expired(request->base.deadline, now))
        result = NX_ERROR_TIMEOUT;
    if (result == NX_SUCCESS && !receiver_idle())
        result = NX_ERROR_BUSY;
    if (result == NX_SUCCESS)
        result = nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result == NX_SUCCESS) {
        state->active = request;
        state->draining = false;
        const nx_result_t reserved =
            nx_stream_reserve(request->rx->stream, &state->fill);
        /* DMA leaves the last right-channel halfword for the finite IRQ. */
        const uint32_t words = (uint32_t)(request->rx->layout.bytes / 2U - 1U);
        if (reserved != NX_SUCCESS ||
            !arm_receiver(state->fill.data, words, DMA_MODE))
            drain(state, reserved != NX_SUCCESS ? reserved : NX_ERROR_IO, now);
    }
    nx_arch_irq_restore(guard);
    return result;
}

static bool retire_addresses(void) {
    return nx_stm32f1_write_masked(&RX_LANE->CPAR, UINT32_MAX, 0U) &&
           nx_stm32f1_write_masked(&RX_LANE->CMAR, UINT32_MAX, 0U);
}

/** \brief Acknowledge only this disabled lane before returning its storage. */
static bool retire_dma(void) {
    /* ES0340 2.4.1/2.4.2: independently acknowledge this lane in one word. */
    NX_STM32F1_WRITE(&DMA1->IFCR, DMA_ACK);
    NX_STM32F1_IRQ_CLEAR(RX_IRQ);
    nx_arch_dsb();
    return (DMA1->ISR & DMA_EVENTS) == 0U && vector_idle(RX_IRQ) &&
           retire_addresses();
}

static bool reset_spi2(void) {
    return nx_stm32f1_write_masked(&RCC->APB1RSTR, RCC_APB1RSTR_SPI2RST,
                                   RCC_APB1RSTR_SPI2RST) &&
           nx_stm32f1_write_masked(&RCC->APB1RSTR, RCC_APB1RSTR_SPI2RST, 0U);
}

/** \brief A late/failed stop loses the block and resets the owned serializer.
 */
static bool reset_receiver(void) {
    return reset_spi2() && SPI2->CR2 == 0U && SPI2->I2SCFGR == 0U &&
           SPI2->I2SPR == 2U && format_ready();
}

static nx_result_t finish(nx_stm32f1_i2s2_rx_t* state, nx_time_us_t now) {
    if (!source_clocks() || !disable_sources() ||
        NX_STM32F1_IRQ_ACTIVE(RX_IRQ) || !vector_idle(SPI2_IRQn))
        return NX_ERROR_BUSY;
    if (state->terminal == NX_SUCCESS) {
        if ((DMA1->ISR & DMA_ISR_TEIF4) != 0U || RX_LANE->CNDTR != 0U ||
            (SPI2->I2SCFGR & SPI_I2SCFGR_I2SE) != 0U ||
            (NX_STM32F1_SPI_STATUS(SPI2) & (SPI_SR_RXNE | RX_FAULTS)) != 0U)
            state->terminal = NX_ERROR_IO;
        else if (nx_deadline_expired(state->active->base.deadline, now))
            state->terminal = NX_ERROR_TIMEOUT;
        else if (now - state->wire_stopped_at < SLOT_WAIT_US)
            return NX_ERROR_BUSY;
    }
    if (state->terminal != NX_SUCCESS && !reset_receiver())
        return NX_ERROR_BUSY;
    if (!retire_dma())
        return NX_ERROR_BUSY;
    nx_audio_request_t* request = state->active;
    const nx_result_t result = state->terminal;
    const size_t bytes = request->rx->layout.bytes;
    if (state->fill.data != NULL) {
        nx_result_t released;
        if (result == NX_SUCCESS) {
            memcpy(state->fill.data + bytes - 2U, &state->tail,
                   sizeof(state->tail));
            released = nx_frame_stream_publish(request->rx, &state->fill, 0U);
        } else {
            released = nx_stream_abort(request->rx->stream, &state->fill, true);
        }
        if (released != NX_SUCCESS)
            return NX_ERROR_BUSY;
        state->fill = (nx_stream_fill_t){0};
    }
    state->active = NULL;
    nx_request_settle(&request->base, result,
                      result == NX_SUCCESS ? bytes : 0U);
    return result;
}

static nx_result_t service(void* context) {
    nx_stm32f1_i2s2_rx_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state->active == NULL)
        return NX_SUCCESS;
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    const nx_time_us_t now = nx_time_now_us();
    if (!source_clocks())
        drain(state, NX_ERROR_IO, now);
    else if (nx_deadline_expired(state->active->base.deadline, now))
        drain(state, NX_ERROR_TIMEOUT, now);
    const nx_result_t result =
        state->draining ? finish(state, now) : NX_ERROR_BUSY;
    if (state->active != NULL && state->draining &&
        nx_deadline_expired(state->drain_deadline, now) &&
        nx_request_state(&state->active->base) != NX_REQUEST_QUARANTINED)
        (void)nx_request_transition(&state->active->base,
                                    NX_REQUEST_QUARANTINED);
    nx_arch_irq_restore(guard);
    return result;
}

static nx_result_t cancel(void* context, nx_audio_request_t* request) {
    nx_stm32f1_i2s2_rx_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (request == NULL)
        return NX_ERROR_INVALID;
    if (state->active != request)
        return nx_request_state(&request->base) == NX_REQUEST_SETTLED
                   ? NX_SUCCESS
                   : NX_ERROR_STATE;
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    drain(state, NX_ERROR_CANCELLED, nx_time_now_us());
    if (state->terminal == NX_SUCCESS)
        state->terminal = NX_ERROR_CANCELLED;
    nx_arch_irq_restore(guard);
    return NX_SUCCESS;
}

static nx_result_t join(nx_stm32f1_i2s2_rx_t* state) {
    if (state->active != NULL) {
        (void)cancel(state, state->active);
        (void)service(state);
    }
    return state->active == NULL ? NX_SUCCESS : NX_ERROR_BUSY;
}

static nx_result_t stop(void* context) {
    nx_stm32f1_i2s2_rx_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    return state->ready ? join(state) : NX_ERROR_STATE;
}

static bool query_output(const nx_stm32f1_i2s2_rx_t* state, const void* output,
                         size_t bytes, size_t alignment) {
    return span(state, output, bytes, alignment) &&
           (state->active == NULL ||
            (disjoint_request(state->active, output, bytes) &&
             !nx_io_dispatch_overlap(output, bytes, state->fill.data,
                                     state->fill.capacity)));
}

static nx_result_t rate(void* context, nx_audio_rate_t* output) {
    const nx_stm32f1_i2s2_rx_t* state = context;
    if (!state->ready || !source_clocks() || SPI2->I2SPR != RX_DIVIDER)
        return NX_ERROR_STATE;
    if (!query_output(state, output, sizeof(*output),
                      _Alignof(nx_audio_rate_t)))
        return NX_ERROR_INVALID;
    *output = (nx_audio_rate_t){RX_RATE_NUMERATOR, RX_RATE_DENOMINATOR};
    return NX_SUCCESS;
}

static nx_result_t layout(void* context, nx_audio_layout_t* output) {
    const nx_stm32f1_i2s2_rx_t* state = context;
    if (!state->ready)
        return NX_ERROR_STATE;
    if (!query_output(state, output, sizeof(*output),
                      _Alignof(nx_audio_layout_t)))
        return NX_ERROR_INVALID;
    *output = (nx_audio_layout_t){
        NX_AUDIO_STORAGE_LITTLE_ENDIAN, NX_FRAME_SAMPLE_LSB, 3U, 16U, 16U, 2U};
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_i2s2_rx_close(nx_stm32f1_i2s2_rx_t* state) {
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state->config == NULL)
        return NX_SUCCESS;
    state->closing = true;
    if (join(state) != NX_SUCCESS)
        return NX_ERROR_BUSY;
    if (state->irq_owned) {
        NX_STM32F1_IRQ_DISABLE(RX_IRQ);
        NX_STM32F1_IRQ_SET_PRIORITY(RX_IRQ, state->previous_priority);
        nx_arch_dsb();
        if (!vector_idle(RX_IRQ) ||
            NX_STM32F1_IRQ_PRIORITY(RX_IRQ) != state->previous_priority)
            return NX_ERROR_BUSY;
        state->irq_owned = false;
    }
    if (state->lane_owned) {
        if (!dma_clock() || (RX_LANE->CCR & DMA_ACTIVE) != 0U ||
            !retire_addresses() ||
            !nx_stm32f1_write_masked(&RX_LANE->CCR, UINT16_MAX, 0U) ||
            !nx_stm32f1_write_masked(&RX_LANE->CNDTR, UINT16_MAX, 0U))
            return NX_ERROR_BUSY;
        state->lane_owned = false;
    } else if (state->gate_added && dma_clock() &&
               (RX_LANE->CCR & DMA_CCR_EN) != 0U) {
        return NX_ERROR_BUSY;
    }
    if (state->spi_owned) {
        /* ES0340 2.3.12: first gate SPI2, then reset it before releasing PB12.
         */
        if (!nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_SPI2EN, 0U) ||
            !reset_spi2())
            return NX_ERROR_BUSY;
        state->spi_owned = false;
        state->spi_gate_added = false;
    } else if (state->spi_gate_added && spi_clock() &&
               (SPI2->I2SCFGR & SPI_I2SCFGR_I2SE) != 0U) {
        return NX_ERROR_BUSY;
    }
    const nx_result_t restored = nx_stm32f1_pads_restore(&state->pads);
    if (restored != NX_SUCCESS)
        return restored;
    if (state->spi_gate_added &&
        !nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_SPI2EN, 0U))
        return NX_ERROR_IO;
    if (state->gate_added &&
        !nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_DMA1EN, 0U))
        return NX_ERROR_IO;
    *state = (nx_stm32f1_i2s2_rx_t){0};
    return NX_SUCCESS;
}

const nx_audio_ops_t nx_stm32f1_i2s2_rx_ops = {.submit = submit,
                                               .service = service,
                                               .cancel = cancel,
                                               .stop = stop,
                                               .rate = rate,
                                               .layout = layout};

#if defined(NX_STM32F1_I2S2_RX_BLOCKS)
#define BLOCK_HALFWORDS NX_STM32F1_I2S2_RX_HALFWORDS
#define BLOCK_BYTES     (BLOCK_HALFWORDS * sizeof(uint16_t))
#define BLOCK_SLOTS     3U
#define CIRCULAR_MODE   (DMA_MODE | DMA_CCR_CIRC | DMA_CCR_HTIE)

nx_result_t nx_stm32f1_i2s2_rx_blocks_admit(
    const nx_stm32f1_i2s2_rx_blocks_t* state,
    const nx_stm32f1_i2s2_rx_blocks_config_t* config) {
    if (state == NULL || config == NULL)
        return NX_ERROR_INVALID;
    const uint32_t rate_hz = config->max_sample_rate_hz;
    const uint32_t gap_us = config->max_service_gap_us;
    /* DS5792 Table 25, factory HSI at 3.3 V reaches 8.2 MHz. */
    const uint32_t fastest_rate_hz =
        (UINT32_C(8200000) + RX_FRAME_CYCLES - 1U) / RX_FRAME_CYCLES;
    if (rate_hz < fastest_rate_hz || rate_hz > 48000U || gap_us == 0U ||
        gap_us > 1000000U ||
        (2U * (uint64_t)gap_us + 2U) * rate_hz >=
            (BLOCK_HALFWORDS / 2U) * UINT64_C(1000000))
        return NX_ERROR_UNSUPPORTED;
    if (state->config != NULL)
        return NX_ERROR_BUSY;
    const nx_result_t result =
        nx_stm32f1_i2s2_rx_admit(&state->receiver, &config->receiver);
    if (result != NX_SUCCESS)
        return result;
    return nx_dma_buffer_validate(
        config->receiver.regions, config->receiver.region_count,
        (const void*)(uintptr_t)state->staging, sizeof(state->staging), 2U,
        NX_DMA_FROM_DEVICE);
}

nx_result_t nx_stm32f1_i2s2_rx_blocks_prepare(
    nx_stm32f1_i2s2_rx_blocks_t* state,
    const nx_stm32f1_i2s2_rx_blocks_config_t* config) {
    const nx_result_t result = nx_stm32f1_i2s2_rx_blocks_admit(state, config);
    if (result != NX_SUCCESS)
        return result;
    state->config = config;
    return nx_stm32f1_i2s2_rx_prepare(&state->receiver, &config->receiver);
}

static bool blocks_span(const nx_stm32f1_i2s2_rx_blocks_t* state,
                        const void* data, size_t bytes, size_t alignment) {
    return span(&state->receiver, data, bytes, alignment) &&
           !nx_io_dispatch_overlap(data, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(data, bytes, state->config,
                                   sizeof(*state->config)) &&
           !nx_io_dispatch_overlap(data, bytes, &nx_stm32f1_i2s2_rx_blocks_ops,
                                   sizeof(nx_stm32f1_i2s2_rx_blocks_ops));
}

static bool outside_stream(const nx_audio_blocks_request_t* request,
                           const void* data, size_t bytes) {
    const nx_stream_t* stream = request->rx;
    return !nx_io_dispatch_overlap(data, bytes, request, sizeof(*request)) &&
           !nx_io_dispatch_overlap(data, bytes, stream, sizeof(*stream)) &&
           !nx_io_dispatch_overlap(data, bytes, stream->slots,
                                   BLOCK_SLOTS * sizeof(*stream->slots));
}

/** \brief Check the whole fixed pool before lending it to the producer. */
static nx_result_t blocks_buffer(const nx_stm32f1_i2s2_rx_blocks_t* state,
                                 const nx_audio_blocks_request_t* request) {
    if (!blocks_span(state, request, sizeof(*request),
                     _Alignof(nx_audio_blocks_request_t)) ||
        request->tx != NULL || request->block_bytes != BLOCK_BYTES ||
        !blocks_span(state, request->rx, sizeof(*request->rx),
                     _Alignof(nx_stream_t)))
        return NX_ERROR_INVALID;
    const nx_stream_t* stream = request->rx;
    const size_t bytes = BLOCK_SLOTS * sizeof(*stream->slots);
    if (nx_io_dispatch_overlap(stream, sizeof(*stream), request,
                               sizeof(*request)) ||
        stream->count != BLOCK_SLOTS || stream->producer >= BLOCK_SLOTS ||
        stream->consumer >= BLOCK_SLOTS ||
        !blocks_span(state, stream->slots, bytes, _Alignof(nx_stream_slot_t)) ||
        nx_io_dispatch_overlap(stream->slots, bytes, request,
                               sizeof(*request)) ||
        nx_io_dispatch_overlap(stream->slots, bytes, stream, sizeof(*stream)))
        return NX_ERROR_INVALID;
    if (stream->stopping || stream->outstanding != 0U)
        return NX_ERROR_BUSY;
    for (size_t i = 0U; i < BLOCK_SLOTS; ++i) {
        const nx_stream_slot_t* slot = &stream->slots[i];
        if (slot->capacity < BLOCK_BYTES ||
            !blocks_span(state, slot->data, slot->capacity, 2U) ||
            !outside_stream(request, slot->data, slot->capacity))
            return NX_ERROR_INVALID;
        const nx_result_t writable = nx_dma_buffer_validate(
            state->config->receiver.regions,
            state->config->receiver.region_count, slot->data, BLOCK_BYTES, 2U,
            NX_DMA_FROM_DEVICE);
        if (writable != NX_SUCCESS)
            return writable;
        if (slot->state != NX_STREAM_SLOT_FREE)
            return NX_ERROR_BUSY;
        for (size_t j = 0U; j < i; ++j)
            if (nx_io_dispatch_overlap(slot->data, slot->capacity,
                                       stream->slots[j].data,
                                       stream->slots[j].capacity))
                return NX_ERROR_INVALID;
    }
    return NX_SUCCESS;
}

static void blocks_drain(nx_stm32f1_i2s2_rx_blocks_t* state, nx_result_t result,
                         bool loss) {
    const nx_request_state_t phase = nx_request_state(&state->active->base);
    if (phase != NX_REQUEST_ACTIVE && phase != NX_REQUEST_QUEUED)
        return;
    if (loss)
        nx_stream_note_loss(state->active->rx, 1U);
    state->terminal = result;
    if (nx_deadline_finite_after(nx_time_now_us(), MAX_DRAIN_US,
                                 &state->drain_deadline) != NX_SUCCESS)
        state->drain_deadline = 0U;
    (void)nx_request_transition(&state->active->base, NX_REQUEST_DRAINING);
    NX_STM32F1_IRQ_DISABLE(RX_IRQ);
    if (source_clocks())
        (void)disable_sources();
}

static nx_result_t start_blocks(void* context,
                                nx_audio_blocks_request_t* request) {
    nx_stm32f1_i2s2_rx_blocks_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!state->receiver.ready || state->receiver.closing || !source_clocks())
        return NX_ERROR_STATE;
    if (state->active != NULL)
        return NX_ERROR_BUSY;
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_result_t result = blocks_buffer(state, request);
    if (result == NX_SUCCESS &&
        nx_deadline_expired(request->base.deadline, nx_time_now_us()))
        result = NX_ERROR_TIMEOUT;
    if (result == NX_SUCCESS && !receiver_idle())
        result = NX_ERROR_BUSY;
    if (result == NX_SUCCESS)
        result = nx_request_admit(&request->base, NX_REQUEST_QUEUED);
    if (result == NX_SUCCESS) {
        state->active = request;
        state->transferred = 0U;
        state->boundary = DMA_ISR_HTIF4;
        state->observed_at = nx_time_now_us();
        state->boundary_at = state->observed_at;
        if (arm_receiver(state->staging, 2U * BLOCK_HALFWORDS, CIRCULAR_MODE))
            (void)nx_request_transition(&request->base, NX_REQUEST_ACTIVE);
        else
            blocks_drain(state, NX_ERROR_IO, false);
    }
    nx_arch_irq_restore(guard);
    return result;
}

static nx_result_t blocks_health(const nx_stm32f1_i2s2_rx_blocks_t* state,
                                 nx_time_us_t now) {
    if (!source_clocks() || SPI2->I2SCFGR != (RX_FORMAT | SPI_I2SCFGR_I2SE) ||
        SPI2->I2SPR != RX_DIVIDER || SPI2->CR2 != SPI_CR2_RXDMAEN ||
        RX_LANE->CCR != (CIRCULAR_MODE | DMA_CCR_EN) ||
        RX_LANE->CPAR != (uint32_t)(uintptr_t)&SPI2->DR ||
        RX_LANE->CMAR != (uint32_t)(uintptr_t)state->staging ||
        (NX_STM32F1_SPI_STATUS(SPI2) & RX_FAULTS) != 0U ||
        (DMA1->ISR & DMA_ISR_TEIF4) != 0U)
        return NX_ERROR_IO;
    if (nx_deadline_expired(state->active->base.deadline, now))
        return NX_ERROR_TIMEOUT;
    return now >= state->observed_at &&
                   now - state->observed_at <= state->config->max_service_gap_us
               ? NX_SUCCESS
               : NX_ERROR_OVERFLOW;
}

/** \brief An opposite flag detects a wrap even if CNDTR repeats. */
static nx_result_t blocks_half(const nx_stm32f1_i2s2_rx_blocks_t* state,
                               uint32_t event) {
    const nx_result_t healthy = blocks_health(state, nx_time_now_us());
    if (healthy != NX_SUCCESS)
        return healthy;
    const uint32_t remaining = RX_LANE->CNDTR;
    const uint32_t flags = DMA1->ISR & DMA_EVENTS;
    if ((flags & DMA_ISR_TEIF4) != 0U)
        return NX_ERROR_IO;
    const bool opposite =
        event == DMA_ISR_HTIF4
            ? remaining > 0U && remaining <= BLOCK_HALFWORDS
            : remaining > BLOCK_HALFWORDS && remaining <= 2U * BLOCK_HALFWORDS;
    return flags == event && opposite ? NX_SUCCESS : NX_ERROR_OVERFLOW;
}

/** \brief Copy one proved inactive half into one unpublished application loan.
 */
static nx_result_t blocks_publish(nx_stm32f1_i2s2_rx_blocks_t* state,
                                  uint32_t event) {
    nx_result_t result = blocks_half(state, event);
    if (result != NX_SUCCESS)
        return result;
    nx_stream_t* stream = state->active->rx;
    if (!nx_stream_can_reserve(stream) ||
        state->transferred > SIZE_MAX - BLOCK_BYTES)
        return NX_ERROR_OVERFLOW;
    result = nx_stream_reserve(stream, &state->fill);
    if (result != NX_SUCCESS)
        return result;
    const volatile uint16_t* source =
        state->staging + (event == DMA_ISR_HTIF4 ? 0U : BLOCK_HALFWORDS);
    nx_arch_dmb();
    uint8_t* destination = state->fill.data;
    for (size_t i = 0U; i < BLOCK_HALFWORDS; ++i) {
        const uint16_t sample = source[i];
        *destination++ = (uint8_t)sample;
        *destination++ = (uint8_t)(sample >> 8U);
    }
    nx_arch_dmb();
    result = blocks_half(state, event);
    if (result != NX_SUCCESS)
        return result;
    NX_STM32F1_WRITE(&DMA1->IFCR, event);
    nx_arch_dsb();
    const uint32_t flags = DMA1->ISR & DMA_EVENTS;
    if (flags != 0U)
        return (flags & DMA_ISR_TEIF4) != 0U ? NX_ERROR_IO : NX_ERROR_OVERFLOW;
    result = nx_stream_publish(stream, &state->fill, BLOCK_BYTES, 0U);
    if (result == NX_SUCCESS) {
        state->fill = (nx_stream_fill_t){0};
        state->transferred += BLOCK_BYTES;
        state->boundary =
            event == DMA_ISR_HTIF4 ? DMA_ISR_TCIF4 : DMA_ISR_HTIF4;
    }
    return result;
}

static void observe_blocks(nx_stm32f1_i2s2_rx_blocks_t* state) {
    const nx_time_us_t now = nx_time_now_us();
    nx_result_t result = blocks_health(state, now);
    if (result == NX_SUCCESS) {
        const uint32_t event = DMA1->ISR & DMA_EVENTS;
        if ((event & DMA_ISR_TEIF4) != 0U)
            result = NX_ERROR_IO;
        else if (event != 0U) {
            /* At least one timer tick must separate real half boundaries. */
            result = event == state->boundary && now > state->boundary_at
                         ? blocks_publish(state, event)
                         : NX_ERROR_OVERFLOW;
            if (result == NX_SUCCESS)
                state->boundary_at = now;
        }
    }
    if (result != NX_SUCCESS)
        blocks_drain(state, result, true);
    else
        state->observed_at = now;
}

void nx_stm32f1_i2s2_rx_blocks_irq(nx_stm32f1_i2s2_rx_blocks_t* state) {
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    if (state != NULL && state->active != NULL &&
        nx_request_state(&state->active->base) == NX_REQUEST_ACTIVE)
        observe_blocks(state);
    nx_arch_irq_restore(guard);
}

/** \brief Abandon the partial target and positively join every source. */
static nx_result_t finish_blocks(nx_stm32f1_i2s2_rx_blocks_t* state) {
    if (!source_clocks() || !disable_sources() ||
        NX_STM32F1_IRQ_ACTIVE(RX_IRQ) || !vector_idle(SPI2_IRQn))
        return NX_ERROR_BUSY;
    nx_audio_blocks_request_t* request = state->active;
    /* TEIF can arrive while the channel is being disabled. Read it before
     * retire_dma acknowledges the disabled lane. Earlier faults record loss
     * when they begin withdrawal. */
    if ((DMA1->ISR & DMA_ISR_TEIF4) != 0U) {
        if (state->terminal == NX_ERROR_CANCELLED)
            nx_stream_note_loss(request->rx, 1U);
        state->terminal = NX_ERROR_IO;
    }
    if (!reset_receiver() || !retire_dma() ||
        !nx_stm32f1_write_masked(&RX_LANE->CNDTR, UINT16_MAX, 0U))
        return NX_ERROR_BUSY;
    if (state->fill.data != NULL) {
        if (nx_stream_abort(request->rx, &state->fill, true) != NX_SUCCESS)
            return NX_ERROR_BUSY;
        state->fill = (nx_stream_fill_t){0};
    }
    const nx_result_t result = state->terminal;
    const size_t transferred = state->transferred;
    state->active = NULL;
    nx_request_settle(&request->base, result, transferred);
    return result;
}

static nx_result_t service_blocks(void* context) {
    nx_stm32f1_i2s2_rx_blocks_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state->active == NULL)
        return NX_SUCCESS;
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    if (nx_request_state(&state->active->base) == NX_REQUEST_ACTIVE)
        observe_blocks(state);
    nx_result_t result = NX_ERROR_BUSY;
    if (nx_request_state(&state->active->base) != NX_REQUEST_ACTIVE) {
        result = finish_blocks(state);
        if (state->active != NULL &&
            nx_deadline_expired(state->drain_deadline, nx_time_now_us()))
            (void)nx_request_transition(&state->active->base,
                                        NX_REQUEST_QUARANTINED);
    }
    nx_arch_irq_restore(guard);
    return result;
}

static nx_result_t stop_blocks(void* context) {
    nx_stm32f1_i2s2_rx_blocks_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!state->receiver.ready)
        return NX_ERROR_STATE;
    if (state->active != NULL) {
        const nx_arch_irq_state_t guard = nx_arch_irq_save();
        const bool fault = !source_clocks() ||
                           (DMA1->ISR & DMA_ISR_TEIF4) != 0U ||
                           (NX_STM32F1_SPI_STATUS(SPI2) & RX_FAULTS) != 0U;
        blocks_drain(state, fault ? NX_ERROR_IO : NX_ERROR_CANCELLED, fault);
        nx_arch_irq_restore(guard);
        (void)service_blocks(state);
    }
    return state->active == NULL ? NX_SUCCESS : NX_ERROR_BUSY;
}

static bool blocks_output(const nx_stm32f1_i2s2_rx_blocks_t* state,
                          const void* data, size_t bytes, size_t alignment) {
    if (!blocks_span(state, data, bytes, alignment))
        return false;
    if (state->active == NULL)
        return true;
    if (!outside_stream(state->active, data, bytes))
        return false;
    const nx_stream_slot_t* slots = state->active->rx->slots;
    for (size_t i = 0U; i < BLOCK_SLOTS; ++i)
        if (nx_io_dispatch_overlap(data, bytes, slots[i].data,
                                   slots[i].capacity))
            return false;
    return true;
}

static nx_result_t blocks_rate(void* context, nx_audio_rate_t* output) {
    nx_stm32f1_i2s2_rx_blocks_t* state = context;
    if (!state->receiver.ready)
        return NX_ERROR_STATE;
    return blocks_output(state, output, sizeof(*output),
                         _Alignof(nx_audio_rate_t))
               ? rate(&state->receiver, output)
               : NX_ERROR_INVALID;
}

static nx_result_t blocks_layout(void* context, nx_audio_layout_t* output) {
    nx_stm32f1_i2s2_rx_blocks_t* state = context;
    if (!state->receiver.ready)
        return NX_ERROR_STATE;
    return blocks_output(state, output, sizeof(*output),
                         _Alignof(nx_audio_layout_t))
               ? layout(&state->receiver, output)
               : NX_ERROR_INVALID;
}

nx_result_t
nx_stm32f1_i2s2_rx_blocks_close(nx_stm32f1_i2s2_rx_blocks_t* state) {
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state->config == NULL)
        return NX_SUCCESS;
    state->receiver.closing = true;
    if (state->active != NULL && stop_blocks(state) != NX_SUCCESS)
        return NX_ERROR_BUSY;
    const nx_result_t result = nx_stm32f1_i2s2_rx_close(&state->receiver);
    if (result == NX_SUCCESS) {
        state->receiver.closing = false;
        state->config = NULL;
    }
    return result;
}

const nx_audio_ops_t nx_stm32f1_i2s2_rx_blocks_ops = {
    .service = service_blocks,
    .stop = stop_blocks,
    .rate = blocks_rate,
    .start_blocks = start_blocks,
    .layout = blocks_layout,
};
#endif
