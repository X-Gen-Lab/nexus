/**
 * \file            master_irq.c
 * \brief           F103RB clock, pad and vector ownership for I2C master IRQ
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/i2c/master_irq.h"
#include "private/hardware.h"

#if !defined(STM32F103xB) ||                                                   \
    (!defined(NX_I2C_V1_F1_WRITE_ONLY) && !defined(NX_I2C_V1_F1_IRQ_READ))
#error "I2C master IRQ requires the exact reviewed F103RB I2C1 policy"
#endif

#define DMA_TX_IRQS  (DMA_CCR_TCIE | DMA_CCR_HTIE | DMA_CCR_TEIE)
#define DMA_TX_FLAGS (DMA_ISR_TCIF6 | DMA_ISR_HTIF6 | DMA_ISR_TEIF6)

_Static_assert(I2C1_EV_IRQn == 31 && I2C1_ER_IRQn == 32 &&
                   offsetof(I2C_TypeDef, CR2) == 1U * sizeof(uint32_t) &&
                   offsetof(I2C_TypeDef, DR) == 4U * sizeof(uint32_t) &&
                   offsetof(I2C_TypeDef, SR2) == 6U * sizeof(uint32_t) &&
                   offsetof(I2C_TypeDef, TRISE) == 8U * sizeof(uint32_t),
               "Exact shared V1 registers and IRQ vectors");
_Static_assert(DMA1_Channel6_IRQn == 16 && DMA_CCR_EN == 1U &&
                   DMA_TX_IRQS == 0xEU && DMA_ISR_GIF6_Pos == 20U &&
                   DMA_TX_FLAGS == (0xEU << 20U) &&
                   DMA_ISR_TEIF6 == (0x8U << 20U) &&
                   DMA_ISR_TCIF6 == (0x2U << 20U),
               "Exact fixed DMA channel flags and vector");

static const nx_i2c_v1_lines_t lines = {
    .inputs = {&GPIOB->IDR, &GPIOB->IDR},
    .masks = {GPIO_IDR_IDR6, GPIO_IDR_IDR7},
};

static bool gate(void) {
    return (READ_REG(RCC->APB1ENR) & RCC_APB1ENR_I2C1EN) != 0U;
}

static bool quiet(IRQn_Type irq) {
    return NVIC_GetActive(irq) == 0U && NVIC_GetPendingIRQ(irq) == 0U;
}

static bool vectors_quiet(void) {
    return quiet(I2C1_EV_IRQn) && quiet(I2C1_ER_IRQn);
}

static bool vectors_off(void) {
    return NVIC_GetEnableIRQ(I2C1_EV_IRQn) == 0U &&
           NVIC_GetEnableIRQ(I2C1_ER_IRQn) == 0U && vectors_quiet();
}

static void acknowledge(void* context) {
    const nx_i2c_v1_state_t* state = context;
    NVIC_ClearPendingIRQ(I2C1_EV_IRQn);
    NVIC_ClearPendingIRQ(I2C1_ER_IRQn);
    if (state->dma != NULL)
        NVIC_ClearPendingIRQ(DMA1_Channel6_IRQn);
    nx_arch_dsb();
}

static nx_result_t stop_vectors(void* context) {
    const nx_i2c_v1_state_t* state = context;
    NVIC_DisableIRQ(I2C1_EV_IRQn);
    NVIC_DisableIRQ(I2C1_ER_IRQn);
    if (state->dma != NULL)
        NVIC_DisableIRQ(DMA1_Channel6_IRQn);
    nx_arch_dsb();
    nx_arch_isb();
    acknowledge(context);
    return vectors_off() && (state->dma == NULL ||
                             (NVIC_GetEnableIRQ(DMA1_Channel6_IRQn) == 0U &&
                              quiet(DMA1_Channel6_IRQn)))
               ? NX_SUCCESS
               : NX_ERROR_BUSY;
}

/** \brief Clear the selected channel only after it and its publisher quiesce.
 */
static bool retire_dma(const nx_i2c_v1_state_t* state) {
    if (state->dma == NULL)
        return true;
    if ((READ_REG(RCC->AHBENR) & RCC_AHBENR_DMA1EN) == 0U ||
        (READ_REG(DMA1_Channel6->CCR) & (DMA_CCR_EN | DMA_TX_IRQS)) != 0U ||
        (READ_REG(DMA1->ISR) & DMA_TX_FLAGS) != 0U ||
        !quiet(DMA1_Channel6_IRQn))
        return false;
    WRITE_REG(DMA1_Channel6->CCR, 0U);
    WRITE_REG(DMA1_Channel6->CPAR, 0U);
    WRITE_REG(DMA1_Channel6->CMAR, 0U);
    WRITE_REG(DMA1_Channel6->CNDTR, 0U);
    nx_arch_dsb();
    return (READ_REG(DMA1_Channel6->CCR) | READ_REG(DMA1_Channel6->CPAR) |
            READ_REG(DMA1_Channel6->CMAR) | READ_REG(DMA1_Channel6->CNDTR)) ==
           0U;
}

bool nx_i2c_v1_f1_drain_sources(nx_i2c_v1_state_t* state) {
    if (state->registers != &I2C1->CR1 || !gate()) {
        return false;
    }
    acknowledge(state);
    return (READ_REG(I2C1->CR2) &
            (I2C_CR2_ITERREN | I2C_CR2_ITEVTEN | I2C_CR2_ITBUFEN |
             I2C_CR2_DMAEN | I2C_CR2_LAST)) == 0U &&
           vectors_quiet() && retire_dma(state);
}

bool nx_i2c_v1_f1_retire_local(nx_i2c_v1_state_t* state) {
    if (state->registers != &I2C1->CR1 || !gate()) {
        return false;
    }
    /* Hold local reset. External BUSY and pin levels belong to recovery. */
    WRITE_REG(I2C1->CR2, 0U);
    WRITE_REG(I2C1->CR1, I2C_CR1_SWRST);
    nx_arch_dsb();
    acknowledge(state);
    const bool retired = gate() && READ_REG(I2C1->CR1) == I2C_CR1_SWRST &&
                         READ_REG(I2C1->CR2) == 0U &&
                         (READ_REG(I2C1->SR2) & I2C_SR2_MSL) == 0U &&
                         vectors_quiet() && retire_dma(state);
#if defined(NX_I2C_V1_F1_IRQ_READ)
    if (retired && state->scl_held) {
        if (!nx_stm32f1_i2c_scl_release()) {
            return false;
        }
        state->scl_held = false;
    }
#endif
    return retired;
}

#if defined(NX_STM32F1_I2C_DMA_WRITE)
/** \brief Check the authored lane against the actual fixed I2C1 TX route. */
static bool exact_dma(const nx_i2c_v1_dma_t* dma) {
    const nx_i2c_v1_dma_engine_t* tx = &dma->tx;
    return tx->control == &DMA1_Channel6->CCR &&
           tx->count == &DMA1_Channel6->CNDTR &&
           tx->peripheral == &DMA1_Channel6->CPAR &&
           tx->memory == &DMA1_Channel6->CMAR && tx->flags == &DMA1->ISR &&
           tx->clear == &DMA1->IFCR && tx->fifo == NULL &&
           tx->configuration == NX_STM32F1_I2C_DMA_TX_CONFIG &&
           tx->flag_shift == DMA_ISR_GIF6_Pos &&
           tx->publisher == DMA1_Channel6_IRQn;
}

/** \brief Capture only the DMA gate increment and verify the lane is free. */
static nx_result_t open_dma(nx_stm32f1_i2c_irq_cold_t* cold) {
    cold->dma_gate_added = (READ_REG(RCC->AHBENR) & RCC_AHBENR_DMA1EN) == 0U;
    if (cold->dma_gate_added &&
        !nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_DMA1EN,
                                 RCC_AHBENR_DMA1EN))
        return NX_ERROR_IO;
    return (READ_REG(DMA1_Channel6->CCR) | READ_REG(DMA1_Channel6->CNDTR) |
            READ_REG(DMA1_Channel6->CPAR) | READ_REG(DMA1_Channel6->CMAR) |
            (READ_REG(DMA1->ISR) & DMA_TX_FLAGS)) == 0U
               ? NX_SUCCESS
               : NX_ERROR_BUSY;
}
#endif

nx_result_t nx_stm32f1_i2c_irq_open(nx_i2c_v1_state_t* port,
                                    nx_stm32f1_i2c_irq_cold_t* cold,
                                    const nx_i2c_v1_dma_t* dma) {
    if (port == NULL || cold == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!nx_stm32f1_cold_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (port->registers != NULL || cold->vectors || !vectors_off()) {
        return NX_ERROR_BUSY;
    }
#if defined(NX_STM32F1_I2C_DMA_WRITE)
    if (dma != NULL && !exact_dma(dma))
        return NX_ERROR_INVALID;
    if (dma != NULL && (cold->dma_vector || cold->dma_gate_added ||
                        NVIC_GetEnableIRQ(DMA1_Channel6_IRQn) != 0U ||
                        !quiet(DMA1_Channel6_IRQn)))
        return NX_ERROR_BUSY;
#else
    if (dma != NULL)
        return NX_ERROR_UNSUPPORTED;
#endif
    const nx_result_t ready =
        nx_stm32f1_i2c_prepare(&cold->bus, 8000000U, 80000U);
    if (ready != NX_SUCCESS) {
        return ready;
    }
    if (!nx_i2c_v1_lines_high(&lines)) {
        return NX_ERROR_BUSY;
    }
#if defined(NX_STM32F1_I2C_DMA_WRITE)
    if (dma != NULL) {
        const nx_result_t opened = open_dma(cold);
        if (opened != NX_SUCCESS)
            return opened;
    }
#endif
    *port = (nx_i2c_v1_state_t){.registers = &I2C1->CR1,
                                .lines = &lines,
                                .dma = dma,
                                .peripheral_mhz = 8U,
                                .timing_ccr = 50U,
                                .ack_irqs = acknowledge,
                                .stop_irqs = stop_vectors};
    const nx_result_t initialized = nx_i2c_v1_initialize(port);
    if (initialized != NX_SUCCESS) {
        return initialized;
    }
    cold->before_event = (uint8_t)NVIC_GetPriority(I2C1_EV_IRQn);
    cold->before_error = (uint8_t)NVIC_GetPriority(I2C1_ER_IRQn);
    cold->vectors = true;
    NVIC_SetPriority(I2C1_EV_IRQn, 0U);
    NVIC_SetPriority(I2C1_ER_IRQn, 0U);
    if (NVIC_GetPriority(I2C1_EV_IRQn) != 0U ||
        NVIC_GetPriority(I2C1_ER_IRQn) != 0U) {
        return NX_ERROR_IO;
    }
    NVIC_EnableIRQ(I2C1_EV_IRQn);
    NVIC_EnableIRQ(I2C1_ER_IRQn);
#if defined(NX_STM32F1_I2C_DMA_WRITE)
    if (dma != NULL) {
        cold->before_dma = (uint8_t)NVIC_GetPriority(DMA1_Channel6_IRQn);
        cold->dma_vector = true;
        NVIC_SetPriority(DMA1_Channel6_IRQn, 0U);
        if (NVIC_GetPriority(DMA1_Channel6_IRQn) != 0U)
            return NX_ERROR_IO;
        NVIC_EnableIRQ(DMA1_Channel6_IRQn);
        if (NVIC_GetEnableIRQ(DMA1_Channel6_IRQn) == 0U)
            return NX_ERROR_IO;
    }
#endif
    return NVIC_GetEnableIRQ(I2C1_EV_IRQn) != 0U &&
                   NVIC_GetEnableIRQ(I2C1_ER_IRQn) != 0U
               ? NX_SUCCESS
               : NX_ERROR_IO;
}

nx_result_t nx_stm32f1_i2c_irq_close(nx_i2c_v1_state_t* port,
                                     nx_stm32f1_i2c_irq_cold_t* cold) {
    if (port == NULL || cold == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!nx_stm32f1_cold_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (port->initialized) {
        if (!gate()) {
            return NX_ERROR_IO;
        }
        const nx_result_t stopped = nx_i2c_v1_async_ops.stop(port);
        if (stopped != NX_SUCCESS) {
            return stopped;
        }
    }
    if (cold->vectors) {
        if (!vectors_off()) {
            return NX_ERROR_BUSY;
        }
        NVIC_SetPriority(I2C1_EV_IRQn, cold->before_event);
        NVIC_SetPriority(I2C1_ER_IRQn, cold->before_error);
        if (NVIC_GetPriority(I2C1_EV_IRQn) != cold->before_event ||
            NVIC_GetPriority(I2C1_ER_IRQn) != cold->before_error) {
            return NX_ERROR_IO;
        }
        cold->vectors = false;
    }
#if defined(NX_STM32F1_I2C_DMA_WRITE)
    if (cold->dma_vector) {
        if (NVIC_GetEnableIRQ(DMA1_Channel6_IRQn) != 0U ||
            !quiet(DMA1_Channel6_IRQn))
            return NX_ERROR_BUSY;
        NVIC_SetPriority(DMA1_Channel6_IRQn, cold->before_dma);
        if (NVIC_GetPriority(DMA1_Channel6_IRQn) != cold->before_dma)
            return NX_ERROR_IO;
        cold->dma_vector = false;
    }
    if (cold->dma_gate_added) {
        if (!nx_stm32f1_write_masked(&RCC->AHBENR, RCC_AHBENR_DMA1EN, 0U))
            return NX_ERROR_IO;
        cold->dma_gate_added = false;
    }
#endif
    const nx_result_t closed = nx_stm32f1_i2c_close(&cold->bus);
    if (closed == NX_SUCCESS) {
        port->registers = NULL;
        port->dma = NULL;
    }
    return closed;
}
