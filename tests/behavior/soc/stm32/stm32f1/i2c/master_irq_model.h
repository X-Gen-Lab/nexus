/**
 * \file            master_irq_model.h
 * \brief           Record F103 I2C address windows and DMA channel ownership
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_F1_I2C_MASTER_IRQ_MODEL_H
#define NEXUS_TEST_F1_I2C_MASTER_IRQ_MODEL_H
#include "target_model.h"

#ifdef __cplusplus
extern "C" {
#endif
extern DMA_TypeDef f103_i2c_dma;
extern DMA_Channel_TypeDef f103_i2c_dma_tx;
extern DMA_Channel_TypeDef f103_i2c_dma_neighbor;
void nx_test_f103_i2c_address_cleared(void);
uint8_t nx_test_f103_i2c_read_data(void);
void nx_test_f103_i2c_dma_ack(volatile uint32_t* field, uint32_t mask);
void nx_test_f103_i2c_dma_disable(volatile uint32_t* field, uint32_t mask);
#ifdef __cplusplus
}
#endif

#undef DMA1
#undef DMA1_Channel6
#undef DMA1_Channel7
#define DMA1                             (&f103_i2c_dma)
#define DMA1_Channel6                    (&f103_i2c_dma_tx)
#define DMA1_Channel7                    (&f103_i2c_dma_neighbor)
#define NX_I2C_V1_ADDRESS_CLEARED(state) nx_test_f103_i2c_address_cleared()
#define NX_I2C_V1_READ_DATA(state)       nx_test_f103_i2c_read_data()
#define NX_I2C_V1_DMA_ACK(field, mask)   nx_test_f103_i2c_dma_ack((field), (mask))
#define NX_I2C_V1_DMA_DISABLE(field, mask)                                     \
    nx_test_f103_i2c_dma_disable((field), (mask))
#endif
