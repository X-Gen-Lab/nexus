/**
 * \file            rtc_model.h
 * \brief           GD32F470 retained-calendar register model
 * \author          Nexus Team
 */
#ifndef NX_GD470_MODEL_H
#define NX_GD470_MODEL_H
#include "gd32f4xx.h"
#ifdef __cplusplus
extern "C" {
#endif
void nx_test_unselected_sleep(void);
volatile uint32_t* nx_test_rtc_register(uint32_t address);
#ifdef __cplusplus
}
#endif
#undef __SEV
#undef __WFI
#undef __WFE
#define __SEV() nx_test_unselected_sleep()
#define __WFI() nx_test_unselected_sleep()
#define __WFE() nx_test_unselected_sleep()
#undef REG32
#define REG32(address) (*nx_test_rtc_register(address))
#endif
