/**
 * \file            spi_model.h
 * \brief           F103 SPI and GPIO latch external register model.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_F1_SPI_MODEL_H
#define NEXUS_TEST_F1_SPI_MODEL_H
#include "stm32f1xx.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
void nx_spi_model_write(volatile uint32_t* reg, uint32_t value);
void nx_spi_model_bsrr(GPIO_TypeDef* reg, uint32_t value);
uint32_t nx_spi_model_status(SPI_TypeDef* reg);
void nx_spi_model_send(SPI_TypeDef* reg, uint16_t value, uint8_t bits);
uint16_t nx_spi_model_receive(SPI_TypeDef* reg, uint8_t bits);
#if defined(STM32F103xB)
bool nx_spi_model_irq_enabled(IRQn_Type irq);
bool nx_spi_model_irq_pending(IRQn_Type irq);
bool nx_spi_model_irq_active(IRQn_Type irq);
uint32_t nx_spi_model_irq_priority(IRQn_Type irq);
void nx_spi_model_irq_priority_set(IRQn_Type irq, uint32_t priority);
void nx_spi_model_irq_enable(IRQn_Type irq);
void nx_spi_model_irq_disable(IRQn_Type irq);
void nx_spi_model_irq_clear(IRQn_Type irq);
#endif
#ifdef __cplusplus
}
#endif
#define NX_STM32F1_WRITE(reg, value)     nx_spi_model_write((reg), (value))
#define NX_STM32F1_GPIO_BSRR(reg, value) nx_spi_model_bsrr((reg), (value))
#define NX_STM32F1_SPI_CS(reg, mask, active)                                   \
    nx_spi_model_bsrr((reg), (active) ? ((mask) << 16U) : (mask))
#define NX_STM32F1_SPI_STATUS(reg) nx_spi_model_status(reg)
#define NX_STM32F1_SPI_SEND(reg, value, bits)                                  \
    nx_spi_model_send((reg), (value), (bits))
#define NX_STM32F1_SPI_RECEIVE(reg, bits) nx_spi_model_receive((reg), (bits))
#if defined(STM32F103xB)
#define NX_STM32F1_IRQ_ENABLED      nx_spi_model_irq_enabled
#define NX_STM32F1_IRQ_PENDING      nx_spi_model_irq_pending
#define NX_STM32F1_IRQ_ACTIVE       nx_spi_model_irq_active
#define NX_STM32F1_IRQ_PRIORITY     nx_spi_model_irq_priority
#define NX_STM32F1_IRQ_SET_PRIORITY nx_spi_model_irq_priority_set
#define NX_STM32F1_IRQ_ENABLE       nx_spi_model_irq_enable
#define NX_STM32F1_IRQ_DISABLE      nx_spi_model_irq_disable
#define NX_STM32F1_IRQ_CLEAR        nx_spi_model_irq_clear
#endif
#endif
