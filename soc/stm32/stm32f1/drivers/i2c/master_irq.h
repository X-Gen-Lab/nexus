/**
 * \file            master_irq.h
 * \brief           Cold receipt for the shared F103RB I2C1 master IRQ
 * \author          Nexus Team
 */
#ifndef NEXUS_STM32F1_I2C_MASTER_IRQ_H
#define NEXUS_STM32F1_I2C_MASTER_IRQ_H
#include "drivers/i2c/instance.h"
#include "i2c_v1_async.h"

#define NX_STM32F1_I2C_DMA_TX_CONFIG                                           \
    (DMA_CCR_DIR | DMA_CCR_MINC | DMA_CCR_TCIE | DMA_CCR_TEIE)
#define NX_STM32F1_I2C_DMA_RX_CONFIG                                           \
    (DMA_CCR_PL | DMA_CCR_MINC | DMA_CCR_TCIE | DMA_CCR_TEIE)

#if defined(NX_STM32F1_I2C_DMA_WRITE) || defined(NX_STM32F1_I2C_DMA_READ)
#define NX_STM32F1_I2C_DMA 1
#endif

typedef struct {
    nx_stm32f1_i2c_t bus;
    uint8_t before_event;
    uint8_t before_error;
    bool vectors;
#if defined(NX_STM32F1_I2C_DMA)
    uint8_t before_dma;
    bool dma_vector;
    bool dma_gate_added;
#endif
} nx_stm32f1_i2c_irq_cold_t;

#ifdef __cplusplus
extern "C" {
#endif
/** \brief Acquire I2C1 on HSI8 and the one selected fixed DMA channel. */
nx_result_t nx_stm32f1_i2c_irq_open(nx_i2c_v1_state_t* port,
                                    nx_stm32f1_i2c_irq_cold_t* cold,
                                    const nx_i2c_v1_dma_t* dma);
/** \brief Retire local transfers and restore only owned clock/pads/vectors. */
nx_result_t nx_stm32f1_i2c_irq_close(nx_i2c_v1_state_t* port,
                                     nx_stm32f1_i2c_irq_cold_t* cold);
#ifdef __cplusplus
}
#endif
#endif /* NEXUS_STM32F1_I2C_MASTER_IRQ_H */
