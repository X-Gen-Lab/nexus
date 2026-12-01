/**
 * \file            spi_frames.c
 * \brief           F103 SPI2 word transfers and bounded withdrawal
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "spi_frames.h"
#include "dispatch_checks.h"
#include "private/hardware.h"
#include "stm32f1xx_ll_gpio.h"
#include "stm32f1xx_ll_spi.h"
#include "system/platform.h"

#if !defined(STM32F103xB)
#error "SPI2 frames require the reviewed F103RB routes"
#endif

#ifndef NX_STM32F1_SPI_STATUS
#define NX_STM32F1_SPI_STATUS(reg) ((reg)->SR)
#define NX_STM32F1_SPI_SEND(reg, value, bits)                                  \
    ((bits) == 16U ? LL_SPI_TransmitData16((reg), (value))                     \
                   : LL_SPI_TransmitData8((reg), (uint8_t)(value)))
#define NX_STM32F1_SPI_RECEIVE(reg, bits)                                      \
    ((bits) == 16U ? LL_SPI_ReceiveData16(reg) : LL_SPI_ReceiveData8(reg))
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

#ifndef NX_STM32F1_SPI_FRAMES_CRC
#define NX_STM32F1_SPI_FRAMES_CRC 0
#endif

#define NSS GPIO_IDR_IDR12
#define SCK GPIO_IDR_IDR13
#define SPI_ERRORS                                                             \
    (SPI_SR_OVR | SPI_SR_MODF |                                                \
     (NX_STM32F1_SPI_FRAMES_CRC ? SPI_SR_CRCERR : 0U))
#define SPI_SOURCES                                                            \
    (SPI_CR2_RXNEIE | SPI_CR2_TXEIE | SPI_CR2_ERRIE | SPI_CR2_RXDMAEN |        \
     SPI_CR2_TXDMAEN)
#define SPI_DRAIN_US         700U
#define MASTER_SCK_PERIOD_US 16U

_Static_assert(SPI2_IRQn == 36 && __NVIC_PRIO_BITS >= 3U,
               "Exact F103 SPI2 interrupt identity");

static bool gate_live(void) {
    return (RCC->APB1ENR & RCC_APB1ENR_SPI2EN) != 0U;
}

static bool clock_live(void) {
    const uint32_t hsi = RCC_CR_HSION | RCC_CR_HSIRDY;
    return nx_stm32f1_system_live() && gate_live() && (RCC->CR & hsi) == hsi &&
           (RCC->CFGR & (RCC_CFGR_SWS | RCC_CFGR_HPRE | RCC_CFGR_PPRE1)) == 0U;
}

static bool vector_idle(void) {
    return !NX_STM32F1_IRQ_ENABLED(SPI2_IRQn) &&
           !NX_STM32F1_IRQ_PENDING(SPI2_IRQn) &&
           !NX_STM32F1_IRQ_ACTIVE(SPI2_IRQn);
}

static bool unselected(void) {
    return (RCC->APB2ENR & RCC_APB2ENR_IOPBEN) != 0U &&
           (GPIOB->IDR & NSS) != 0U;
}

static bool master_mode(const nx_stm32f1_spi_frames_t* state) {
    return state->config->wire.role == NX_SPI_FRAMES_MASTER;
}

static inline bool crc_mode(const nx_stm32f1_spi_frames_t* state) {
    return NX_STM32F1_SPI_FRAMES_CRC &&
           state->config->wire.crc_polynomial != 0U;
}

/** \brief ES096 2.10.2 also affects software SPI when either lane is active. */
static bool crc_lanes_idle(void) {
    return (RCC->AHBENR & RCC_AHBENR_DMA1EN) == 0U ||
           ((DMA1_Channel4->CCR | DMA1_Channel5->CCR) & DMA_CCR_EN) == 0U;
}

/** \brief ES096 2.3.5–2.3.6 give PB12 three alternate-function owners. */
static bool master_nss_available(void) {
    const uint32_t clocks = RCC->APB1ENR;
    return (clocks & RCC_APB1ENR_I2C2EN) == 0U &&
           ((clocks & RCC_APB1ENR_USART3EN) == 0U ||
            (USART3->CR2 & USART_CR2_CLKEN) == 0U);
}

/** \brief RM0008 requires TXE before observing the end of the wire. */
static bool transmit_idle(uint32_t status) {
    return (status & SPI_SR_TXE) != 0U &&
           (NX_STM32F1_SPI_STATUS(SPI2) & SPI_SR_BSY) == 0U;
}

static bool invalid_status(uint32_t status, bool tx_only) {
    return (status & (SPI_ERRORS | (tx_only ? SPI_SR_RXNE : 0U))) != 0U;
}

static bool reset_peripheral(void) {
    const uint32_t reset = RCC_APB1RSTR_SPI2RST;
    return gate_live() &&
           nx_stm32f1_write_masked(&RCC->APB1RSTR, reset, reset) &&
           nx_stm32f1_write_masked(&RCC->APB1RSTR, reset, 0U) &&
           SPI2->CR1 == 0U && SPI2->CR2 == 0U && SPI2->I2SCFGR == 0U &&
           (NX_STM32F1_SPI_STATUS(SPI2) &
            (SPI_SR_TXE | SPI_SR_BSY | SPI_SR_RXNE | SPI_ERRORS)) == SPI_SR_TXE;
}

nx_result_t
nx_stm32f1_spi_frames_admit(const nx_stm32f1_spi_frames_t* state,
                            const nx_stm32f1_spi_frames_config_t* config) {
    if (state == NULL || config == NULL || config->registers != SPI2 ||
        config->gpio != GPIOB || config->clock_hz != 8000000U ||
        config->maximum_hz != 100000U || config->priority != 5U) {
        return NX_ERROR_INVALID;
    }
    const nx_spi_frames_config_t* wire = &config->wire;
    const bool master = wire->role == NX_SPI_FRAMES_MASTER;
    const bool crc = NX_STM32F1_SPI_FRAMES_CRC && wire->crc_polynomial != 0U;
    const bool one_wire = master && !crc;
    if ((one_wire ? wire->lines != NX_SPI_FRAMES_ONE_WIRE
                  : wire->lines != NX_SPI_FRAMES_TWO_LINE) ||
        (!master && wire->role != NX_SPI_FRAMES_SLAVE) ||
        wire->crc_polynomial != (crc ? 7U : 0U) ||
        (crc && (!master || wire->word_bits != 8U)) ||
        wire->format != NX_SPI_FRAMES_MOTOROLA ||
        (wire->word_bits != 8U && wire->word_bits != 16U) || wire->mode > 3U ||
        (wire->word_bits == 8U && wire->dummy > UINT8_MAX)) {
        return NX_ERROR_UNSUPPORTED;
    }
    const uint32_t bits = wire->word_bits - 2U;
    const uint32_t irq_limit =
        master ? bits * MASTER_SCK_PERIOD_US -
                     (one_wire ? MASTER_SCK_PERIOD_US + 3U : 0U)
               : bits * 10U;
    if (wire->irq_latency_us == 0U || wire->irq_latency_us >= irq_limit)
        return NX_ERROR_UNSUPPORTED;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state->config != NULL)
        return NX_ERROR_STATE;
    if (state->generation == UINT64_MAX)
        return NX_ERROR_EXHAUSTED;
    if ((master && !master_nss_available()) || (crc && !crc_lanes_idle()))
        return NX_ERROR_BUSY;
    return !gate_live() && (RCC->APB1RSTR & RCC_APB1RSTR_SPI2RST) == 0U &&
                   vector_idle()
               ? NX_SUCCESS
               : NX_ERROR_BUSY;
}

nx_result_t
nx_stm32f1_spi_frames_prepare(nx_stm32f1_spi_frames_t* state,
                              const nx_stm32f1_spi_frames_config_t* config) {
    nx_result_t result = nx_stm32f1_spi_frames_admit(state, config);
    if (result != NX_SUCCESS)
        return result;
    if (!nx_stm32f1_system_live())
        return NX_ERROR_STATE;
    state->config = config;
    state->gate_owned = true;
    const uint32_t gate = RCC_APB1ENR_SPI2EN;
    if (!nx_stm32f1_write_masked(&RCC->APB1ENR, gate, gate) || !clock_live())
        return NX_ERROR_IO;
    if (SPI2->CR1 != 0U || SPI2->CR2 != 0U || SPI2->I2SCFGR != 0U ||
        (NX_STM32F1_SPI_STATUS(SPI2) &
         (SPI_SR_BSY | SPI_SR_RXNE | SPI_ERRORS)) != 0U)
        return NX_ERROR_BUSY;
    state->peripheral_owned = true;
    const bool master = master_mode(state);
    const bool crc = crc_mode(state);
    result = nx_stm32f1_pads_capture(&state->pads, GPIOB,
                                     master && !crc ? 0xB000U : 0xF000U);
    if (result != NX_SUCCESS)
        return result;
    const uint32_t output = GPIO_CRL_CNF0_1 | LL_GPIO_SPEED_FREQ_LOW;
    const uint32_t high =
        master ? (output << 16U) | (output << 20U) | (output << 28U) |
                     (crc ? LL_GPIO_MODE_FLOATING << 24U : 0U)
               : (GPIO_CRL_CNF0_1 << 16U) | (LL_GPIO_MODE_FLOATING << 20U) |
                     (output << 24U) | (LL_GPIO_MODE_FLOATING << 28U);
    result =
        nx_stm32f1_pads_apply(&state->pads, 0U, high, state->pads.latch | NSS);
    if (result != NX_SUCCESS)
        return result;
    state->previous_priority = (uint8_t)NX_STM32F1_IRQ_PRIORITY(SPI2_IRQn);
    state->vector_owned = true;
    NX_STM32F1_IRQ_SET_PRIORITY(SPI2_IRQn, config->priority);
    if (NX_STM32F1_IRQ_PRIORITY(SPI2_IRQn) != config->priority ||
        !vector_idle())
        return NX_ERROR_IO;

    const nx_spi_frames_config_t* wire = &config->wire;
    state->control = ((wire->mode & 1U) != 0U ? SPI_CR1_CPHA : 0U) |
                     ((wire->mode & 2U) != 0U ? SPI_CR1_CPOL : 0U) |
                     (wire->word_bits == 16U ? SPI_CR1_DFF : 0U) |
                     (wire->lsb_first ? SPI_CR1_LSBFIRST : 0U);
    if (master) {
        /* HSI8 / 128 gives 62.5 kHz, the fastest divisor below 100 kHz. */
        state->control |= SPI_CR1_MSTR | (crc ? 0U : LL_SPI_HALF_DUPLEX_TX) |
                          LL_SPI_BAUDRATEPRESCALER_DIV128;
    }
    ++state->generation;
    state->ready = true;
    return NX_SUCCESS;
}

/** \brief Controller state and hardware spans never become caller storage. */
static bool outside_owner(const nx_stm32f1_spi_frames_t* state,
                          const void* pointer, size_t bytes) {
    return !nx_io_dispatch_overlap(pointer, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(pointer, bytes, state->config,
                                   sizeof(*state->config)) &&
           !nx_io_dispatch_overlap(pointer, bytes, &nx_stm32f1_spi_frames_ops,
                                   sizeof(nx_stm32f1_spi_frames_ops)) &&
           !nx_io_dispatch_overlap(pointer, bytes, SPI2, sizeof(*SPI2)) &&
           !nx_io_dispatch_overlap(pointer, bytes, GPIOB, sizeof(*GPIOB)) &&
           !nx_io_dispatch_overlap(pointer, bytes, RCC, sizeof(*RCC)) &&
           !nx_io_dispatch_overlap(pointer, bytes, NVIC, sizeof(*NVIC)) &&
           !nx_io_dispatch_overlap(pointer, bytes, SCB, sizeof(*SCB));
}

static bool descriptor_valid(const nx_stm32f1_spi_frames_t* state,
                             const nx_spi_frames_request_t* request) {
    return nx_io_dispatch_span(request, sizeof(*request),
                               _Alignof(nx_spi_frames_request_t)) &&
           outside_owner(state, request, sizeof(*request));
}

static bool payload_valid(const nx_stm32f1_spi_frames_t* state,
                          const nx_spi_frames_request_t* request,
                          const void* tx, const void* rx, size_t words) {
    if (words == 0U || words > UINT16_MAX || (tx == NULL && rx == NULL) ||
        (master_mode(state) && !crc_mode(state) && (tx == NULL || rx != NULL)))
        return false;
    const size_t unit = state->config->wire.word_bits / 8U;
    const size_t bytes = words * unit;
    return (tx == NULL ||
            (nx_io_dispatch_span(tx, bytes, unit) &&
             outside_owner(state, tx, bytes) &&
             !nx_io_dispatch_overlap(tx, bytes, request, sizeof(*request)))) &&
           (rx == NULL ||
            (nx_io_dispatch_span(rx, bytes, unit) &&
             outside_owner(state, rx, bytes) &&
             !nx_io_dispatch_overlap(rx, bytes, request, sizeof(*request)))) &&
           (tx == NULL || rx == NULL ||
            !nx_io_dispatch_overlap(tx, bytes, rx, bytes));
}

/** \brief Only cold restart rebinds the deadline domain on this assembly. */
static nx_result_t prepare(void* context, nx_spi_frames_request_t* request,
                           const void* tx, void* rx, size_t words,
                           nx_time_us_t deadline) {
    nx_stm32f1_spi_frames_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!state->ready || state->closing || state->faulted || !clock_live())
        return NX_ERROR_STATE;
    if (state->active != NULL)
        return NX_ERROR_BUSY;
    if (deadline == NX_DEADLINE_NEVER || !descriptor_valid(state, request) ||
        !payload_valid(state, request, tx, rx, words))
        return NX_ERROR_INVALID;
    const nx_result_t result = nx_request_prepare(&request->base, deadline);
    if (result == NX_SUCCESS) {
        request->owner = state;
        request->generation = state->generation;
        request->time_epoch = state->generation;
        request->tx = tx;
        request->rx = rx;
        request->words = words;
    }
    return result;
}

/** \brief Disable every publisher before allowing a Thread settlement. */
static bool mask_sources(void) {
    NX_STM32F1_IRQ_DISABLE(SPI2_IRQn);
    const bool detached =
        gate_live() && nx_stm32f1_write_masked(&SPI2->CR2, SPI_SOURCES, 0U);
    nx_arch_dsb();
    NX_STM32F1_IRQ_CLEAR(SPI2_IRQn);
    nx_arch_dsb();
    return detached && vector_idle();
}

static void begin_drain(nx_stm32f1_spi_frames_t* state, nx_result_t reason) {
    state->terminal = reason;
    if (!clock_live() ||
        nx_deadline_finite_after(nx_time_now_us(), SPI_DRAIN_US,
                                 &state->drain_deadline) != NX_SUCCESS)
        state->drain_deadline = 0U;
    (void)nx_request_transition(&state->active->base, NX_REQUEST_DRAINING);
    (void)mask_sources();
}

/** \brief TXE opens before RXNE; refill the next word on that earlier edge. */
static void transmit(nx_stm32f1_spi_frames_t* state) {
    const nx_spi_frames_config_t* wire = &state->config->wire;
    const void* tx = state->active->tx;
    uint16_t value = wire->dummy;
    if (tx != NULL)
        value = wire->word_bits == 16U ? ((const uint16_t*)tx)[state->sent]
                                       : ((const uint8_t*)tx)[state->sent];
    if (crc_mode(state) && state->sent + 1U == state->active->words) {
        /* RM0008 25.3.6: no call or other write between DR and CRCNEXT. */
        NX_STM32F1_SPI_SEND(SPI2, value, 8U);
        NX_STM32F1_WRITE(&SPI2->CR1, SPI2->CR1 | SPI_CR1_CRCNEXT);
    } else {
        NX_STM32F1_SPI_SEND(SPI2, value, wire->word_bits);
    }
    ++state->sent;
}

static void receive(nx_stm32f1_spi_frames_t* state) {
    const uint8_t bits = state->config->wire.word_bits;
    const uint16_t value = NX_STM32F1_SPI_RECEIVE(SPI2, bits);
    if (state->received == state->active->words) {
        if (crc_mode(state) && !state->crc_received) {
            state->crc_received = true;
            return;
        }
        begin_drain(state, NX_ERROR_OVERFLOW);
        return;
    }
    void* rx = state->active->rx;
    if (rx != NULL) {
        if (bits == 16U)
            ((uint16_t*)rx)[state->received] = value;
        else
            ((uint8_t*)rx)[state->received] = (uint8_t)value;
    }
    ++state->received;
}

/** \brief Arm one contiguous selection through the final wire word.
 * \note An external master starts only after successful target admission.
 */
static nx_result_t submit(void* context, nx_spi_frames_request_t* request) {
    nx_stm32f1_spi_frames_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!state->ready || state->closing || state->faulted || !clock_live())
        return NX_ERROR_STATE;
    if (state->active != NULL)
        return NX_ERROR_BUSY;
    if (!descriptor_valid(state, request))
        return NX_ERROR_INVALID;
    if (request->owner != state || request->generation != state->generation ||
        request->time_epoch != state->generation ||
        nx_request_state(&request->base) != NX_REQUEST_READY)
        return NX_ERROR_STATE;
    if (request->base.deadline == NX_DEADLINE_NEVER ||
        !payload_valid(state, request, request->tx, request->rx,
                       request->words))
        return NX_ERROR_INVALID;
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_result_t result = NX_ERROR_BUSY;
    const bool master = master_mode(state);
    const bool crc = crc_mode(state);
    if (!clock_live()) {
        result = NX_ERROR_STATE;
    } else if (nx_deadline_expired(request->base.deadline, nx_time_now_us())) {
        result = NX_ERROR_TIMEOUT;
    } else if ((!master || master_nss_available()) &&
               (!crc || crc_lanes_idle()) && unselected() &&
               (master || ((GPIOB->IDR & SCK) != 0U) ==
                              ((state->control & SPI_CR1_CPOL) != 0U)) &&
               (SPI2->CR1 & SPI_CR1_SPE) == 0U &&
               (SPI2->CR2 & SPI_SOURCES) == 0U && vector_idle()) {
        result = nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    }
    if (result == NX_SUCCESS) {
        state->active = request;
        state->sent = 0U;
        state->received = 0U;
        if (crc)
            state->crc_received = false;
        state->terminal = NX_SUCCESS;
        if (!reset_peripheral() ||
            !nx_stm32f1_write_masked(&SPI2->CR1, UINT16_MAX, state->control) ||
            (crc &&
             (!nx_stm32f1_write_masked(&SPI2->CRCPR, UINT16_MAX,
                                       state->config->wire.crc_polynomial) ||
              !nx_stm32f1_write_masked(&SPI2->CR1, SPI_CR1_CRCEN,
                                       SPI_CR1_CRCEN))) ||
            (master && !nx_stm32f1_write_masked(&SPI2->CR2, SPI_CR2_SSOE,
                                                SPI_CR2_SSOE)) ||
            !nx_stm32f1_write_masked(&SPI2->CR1, SPI_CR1_SPE, SPI_CR1_SPE)) {
            begin_drain(state, NX_ERROR_IO);
        } else {
            transmit(state);
            const uint32_t sources = SPI_CR2_ERRIE |
                                     (!master || crc ? SPI_CR2_RXNEIE : 0U) |
                                     (request->words > 1U ? SPI_CR2_TXEIE : 0U);
            NX_STM32F1_IRQ_ENABLE(SPI2_IRQn);
            if (!nx_stm32f1_write_masked(&SPI2->CR2, SPI_SOURCES, sources) ||
                !NX_STM32F1_IRQ_ENABLED(SPI2_IRQn))
                begin_drain(state, NX_ERROR_IO);
        }
    }
    nx_arch_irq_restore(saved);
    return result;
}

void nx_stm32f1_spi_frames_irq(nx_stm32f1_spi_frames_t* state) {
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (state != NULL && state->active != NULL &&
        nx_request_state(&state->active->base) == NX_REQUEST_ACTIVE) {
        const bool crc = crc_mode(state);
        if (!clock_live() ||
            (crc && (!crc_lanes_idle() || !master_nss_available()))) {
            begin_drain(state, NX_ERROR_IO);
        } else {
            const uint32_t status = NX_STM32F1_SPI_STATUS(SPI2);
            if (invalid_status(status, master_mode(state) && !crc)) {
                begin_drain(state, NX_ERROR_IO);
            } else if (nx_deadline_expired(state->active->base.deadline,
                                           nx_time_now_us())) {
                begin_drain(state, NX_ERROR_TIMEOUT);
            } else {
                if ((status & SPI_SR_RXNE) != 0U)
                    receive(state);
                if ((status & SPI_SR_TXE) != 0U &&
                    (SPI2->CR2 & SPI_CR2_TXEIE) != 0U &&
                    nx_request_state(&state->active->base) ==
                        NX_REQUEST_ACTIVE) {
                    transmit(state);
                    if (state->sent == state->active->words &&
                        !nx_stm32f1_write_masked(&SPI2->CR2, SPI_CR2_TXEIE, 0U))
                        begin_drain(state, NX_ERROR_IO);
                }
            }
        }
    }
    nx_arch_irq_restore(saved);
}

/** \brief Prove the wire and return hardware NSS before releasing storage. */
static bool withdraw(nx_stm32f1_spi_frames_t* state) {
    if (!mask_sources())
        return false;
    const bool master = master_mode(state);
    const bool crc = crc_mode(state);
    const bool tx_only = master && !crc;
    const uint32_t before = NX_STM32F1_SPI_STATUS(SPI2);
    if (tx_only && (invalid_status(before, true) || !master_nss_available()))
        state->sent = 0U;
    if (master ? !transmit_idle(before)
               : !unselected() || (before & SPI_SR_BSY) != 0U)
        return false;
    if (!nx_stm32f1_write_masked(&SPI2->CR1, SPI_CR1_SPE, 0U) ||
        !unselected() ||
        (master && !nx_stm32f1_write_masked(&SPI2->CR2, SPI_CR2_SSOE, 0U)))
        return false;
    const uint32_t status = NX_STM32F1_SPI_STATUS(SPI2);
    if (state->terminal == NX_SUCCESS) {
        if (invalid_status(status, tx_only) || (crc && !crc_lanes_idle()))
            state->terminal = NX_ERROR_IO;
        else if ((status & SPI_SR_RXNE) != 0U)
            state->terminal = NX_ERROR_OVERFLOW;
    }
    if (tx_only && invalid_status(status, true))
        state->sent = 0U;
    if ((status & (SPI_SR_RXNE | SPI_SR_OVR)) != 0U) {
        /* RM0008 clears OVR with a DR read followed by an SR read. */
        (void)NX_STM32F1_SPI_RECEIVE(SPI2, state->config->wire.word_bits);
        (void)NX_STM32F1_SPI_STATUS(SPI2);
    }
    if (crc) {
        if (!nx_stm32f1_write_masked(&SPI2->CR1,
                                     SPI_CR1_CRCEN | SPI_CR1_CRCNEXT, 0U))
            return false;
        if ((status & SPI_SR_CRCERR) != 0U) {
            /* RM0008 25.5.3: CRCERR is cleared by writing zero. */
            NX_STM32F1_WRITE(&SPI2->SR, SPI2->SR & ~(uint32_t)SPI_SR_CRCERR);
            nx_arch_dsb();
        }
    }
    return (NX_STM32F1_SPI_STATUS(SPI2) & (SPI_SR_RXNE | SPI_ERRORS)) == 0U &&
           unselected() && vector_idle();
}

/** \brief Sample wire tail and publish only from the serialized executor. */
static void service(void* context) {
    nx_stm32f1_spi_frames_t* state = context;
    if (!nx_stm32f1_cold_context() || state->active == NULL)
        return;
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_spi_frames_request_t* request = state->active;
    const bool master = master_mode(state);
    const bool crc = crc_mode(state);
    if (nx_request_state(&request->base) == NX_REQUEST_ACTIVE) {
        if (!clock_live() || (master && !master_nss_available()) ||
            (crc && !crc_lanes_idle())) {
            begin_drain(state, NX_ERROR_IO);
        } else {
            const uint32_t status = NX_STM32F1_SPI_STATUS(SPI2);
            if (invalid_status(status, master && !crc)) {
                begin_drain(state, NX_ERROR_IO);
            } else if (nx_deadline_expired(request->base.deadline,
                                           nx_time_now_us())) {
                begin_drain(state, NX_ERROR_TIMEOUT);
            } else if (master) {
                if (crc && (status & SPI_SR_RXNE) != 0U)
                    receive(state);
                if (state->sent == request->words &&
                    (!crc ||
                     (state->crc_received &&
                      nx_request_state(&request->base) == NX_REQUEST_ACTIVE)) &&
                    transmit_idle(status))
                    begin_drain(state, NX_SUCCESS);
            } else if (unselected() &&
                       (status & (SPI_SR_TXE | SPI_SR_BSY)) == SPI_SR_TXE) {
                if ((status & SPI_SR_RXNE) != 0U)
                    receive(state);
                if (nx_request_state(&request->base) == NX_REQUEST_ACTIVE &&
                    state->received == request->words &&
                    state->sent == request->words)
                    begin_drain(state, NX_SUCCESS);
            }
        }
    }
    if (nx_request_state(&request->base) != NX_REQUEST_ACTIVE) {
        if (withdraw(state)) {
            state->faulted |= state->terminal != NX_SUCCESS &&
                              state->terminal != NX_ERROR_CANCELLED;
            state->active = NULL;
            size_t words = state->received;
            if (crc) {
                words = state->terminal == NX_SUCCESS ? words : 0U;
            } else if (master) {
                words = state->terminal == NX_SUCCESS ||
                                state->terminal == NX_ERROR_CANCELLED
                            ? state->sent
                            : 0U;
            }
            nx_request_settle(&request->base, state->terminal, words);
        } else if ((!master && unselected()) || !clock_live() ||
                   nx_deadline_expired(state->drain_deadline,
                                       nx_time_now_us())) {
            if (state->terminal == NX_SUCCESS)
                state->terminal = NX_ERROR_IO;
            state->faulted = true;
            (void)nx_request_transition(&request->base, NX_REQUEST_QUARANTINED);
        }
    }
    nx_arch_irq_restore(saved);
}

static nx_result_t cancel(void* context, nx_spi_frames_request_t* request) {
    nx_stm32f1_spi_frames_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!descriptor_valid(state, request))
        return NX_ERROR_INVALID;
    if (state->active != request)
        return request->owner == state &&
                       nx_request_state(&request->base) == NX_REQUEST_SETTLED
                   ? NX_SUCCESS
                   : NX_ERROR_STATE;
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (nx_request_state(&request->base) == NX_REQUEST_ACTIVE)
        begin_drain(state, NX_ERROR_CANCELLED);
    nx_arch_irq_restore(saved);
    return NX_SUCCESS;
}

static nx_result_t stop(void* context) {
    nx_stm32f1_spi_frames_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state->config == NULL)
        return NX_SUCCESS;
    state->closing = true;
    if (state->active != NULL) {
        (void)cancel(state, state->active);
        return NX_ERROR_BUSY;
    }
    if (state->vector_owned && !mask_sources())
        return NX_ERROR_BUSY;
    state->ready = false;
    return NX_SUCCESS;
}

static nx_result_t recover(void* context) {
    nx_stm32f1_spi_frames_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (!state->ready || state->closing || !clock_live())
        return NX_ERROR_STATE;
    if (state->active != NULL || !unselected() || !vector_idle())
        return NX_ERROR_BUSY;
    state->faulted = !reset_peripheral();
    return state->faulted ? NX_ERROR_IO : NX_SUCCESS;
}

nx_result_t nx_stm32f1_spi_frames_close(nx_stm32f1_spi_frames_t* state) {
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state->config == NULL)
        return NX_SUCCESS;
    nx_result_t result = stop(state);
    if (result != NX_SUCCESS)
        return result;
    if (state->vector_owned) {
        NX_STM32F1_IRQ_SET_PRIORITY(SPI2_IRQn, state->previous_priority);
        if (NX_STM32F1_IRQ_PRIORITY(SPI2_IRQn) != state->previous_priority)
            return NX_ERROR_IO;
        state->vector_owned = false;
    }
    if (state->peripheral_owned) {
        if (!reset_peripheral())
            return NX_ERROR_IO;
        state->peripheral_owned = false;
    }
    result = nx_stm32f1_pads_restore(&state->pads);
    if (result != NX_SUCCESS)
        return result;
    if (state->gate_owned &&
        !nx_stm32f1_write_masked(&RCC->APB1ENR, RCC_APB1ENR_SPI2EN, 0U))
        return NX_ERROR_IO;
    *state = (nx_stm32f1_spi_frames_t){.generation = state->generation};
    return NX_SUCCESS;
}

const nx_spi_frames_ops_t nx_stm32f1_spi_frames_ops = {
    .prepare = prepare,
    .submit = submit,
    .cancel = cancel,
    .service = service,
    .stop = stop,
    .recover = recover,
};
