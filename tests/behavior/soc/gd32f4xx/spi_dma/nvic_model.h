/**
 * \file            nvic_model.h
 * \brief           Preserve peer NVIC bits in the Native register model
 * \author          Nexus Team
 */
#ifndef NX_GD470_SPI_DMA_NVIC_MODEL_H
#define NX_GD470_SPI_DMA_NVIC_MODEL_H
#include "gd32f4xx.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif
volatile uint32_t* nx_spi_test_register(uint32_t address);
#ifdef __cplusplus
}
#endif
#undef REG32
#define REG32(address) (*nx_spi_test_register((uint32_t)(address)))

static inline void nx_spi_test_irq(IRQn_Type irq, bool on) {
    uint32_t index = (uint32_t)irq / 32U;
    uint32_t bit = 1U << ((uint32_t)irq % 32U);
    if (on)
        NVIC->ISER[index] |= bit;
    else
        NVIC->ISER[index] &= ~bit;
}

static inline void nx_spi_test_clear(IRQn_Type irq) {
    uint32_t index = (uint32_t)irq / 32U;
    uint32_t bit = 1U << ((uint32_t)irq % 32U);
    NVIC->ISPR[index] &= ~bit;
}

#undef NVIC_EnableIRQ
#undef NVIC_DisableIRQ
#undef NVIC_ClearPendingIRQ
#define NVIC_EnableIRQ(irq)       nx_spi_test_irq((irq), true)
#define NVIC_DisableIRQ(irq)      nx_spi_test_irq((irq), false)
#define NVIC_ClearPendingIRQ(irq) nx_spi_test_clear(irq)
#endif
