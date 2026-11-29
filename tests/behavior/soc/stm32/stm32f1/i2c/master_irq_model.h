/**
 * \file            master_irq_model.h
 * \brief           Record I2C address and data windows in the F103 model
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_F1_I2C_MASTER_IRQ_MODEL_H
#define NEXUS_TEST_F1_I2C_MASTER_IRQ_MODEL_H
#include "target_model.h"

#ifdef __cplusplus
extern "C" {
#endif
void nx_test_f103_i2c_address_cleared(void);
uint8_t nx_test_f103_i2c_read_data(void);
#ifdef __cplusplus
}
#endif

#define NX_I2C_V1_ADDRESS_CLEARED(state) nx_test_f103_i2c_address_cleared()
#define NX_I2C_V1_READ_DATA(state)       nx_test_f103_i2c_read_data()
#endif
