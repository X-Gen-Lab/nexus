/**
 * \file            nand_model.h
 * \brief           STM32F103ZG NAND MMIO and asynchronous bus boundary.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_F1_NAND_MODEL_H
#define NEXUS_TEST_F1_NAND_MODEL_H
#include "model.h"

#ifdef __cplusplus
extern "C" {
#endif

extern FSMC_Bank2_3_TypeDef f1_nand_registers;
void f1_nand_write8(uintptr_t address, uint8_t value);
uint8_t f1_nand_read8(uintptr_t address);

#ifdef __cplusplus
}
#endif

#undef FSMC_Bank2_3
#define FSMC_Bank2_3                           (&f1_nand_registers)
#define NX_STM32F1_FSMC_NAND_WRITE8(addr, val) f1_nand_write8((addr), (val))
#define NX_STM32F1_FSMC_NAND_READ8(addr)       f1_nand_read8(addr)

#endif /* NEXUS_TEST_F1_NAND_MODEL_H */
