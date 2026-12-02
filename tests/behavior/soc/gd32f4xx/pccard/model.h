/** \file model.h
 * \brief GD32 x16 CF socket CPU bus cycles
 * \author Nexus Team
 */
#ifndef NX_TEST_GD_CF_H
#define NX_TEST_GD_CF_H
#include "../exmc/model.h"
#ifdef __cplusplus
extern "C" {
#endif
uint8_t nx_test_cf_r8(uint32_t address);
uint16_t nx_test_cf_r16(uint32_t address);
void nx_test_cf_w8(uint32_t address, uint8_t value);
#ifdef __cplusplus
}
#endif
#define NX_GD_CF_READ8(a)     nx_test_cf_r8(a)
#define NX_GD_CF_READ16(a)    nx_test_cf_r16(a)
#define NX_GD_CF_WRITE8(a, v) nx_test_cf_w8(a, v)
#endif
