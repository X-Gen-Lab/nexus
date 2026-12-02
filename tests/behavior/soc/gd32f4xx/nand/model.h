/**
 * \file            model.h
 * \brief           NAND x8 external bus register effects
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_TEST_GD_NAND_H
#define NX_TEST_GD_NAND_H
#include "../exmc/model.h"
#ifdef __cplusplus
extern "C" {
#endif
uint8_t nx_test_gd_nand_read(uint32_t address);
void nx_test_gd_nand_write(uint32_t address, uint8_t value);
#ifdef __cplusplus
}
#endif
#define NX_GD_NAND_READ8(a)     nx_test_gd_nand_read(a)
#define NX_GD_NAND_WRITE8(a, v) nx_test_gd_nand_write(a, v)
#endif
