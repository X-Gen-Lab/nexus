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
uintptr_t nx_test_alarm_ram_start(void);
uintptr_t nx_test_alarm_ram_end(void);
uintptr_t nx_test_smooth_ram_start(void);
uintptr_t nx_test_smooth_ram_end(void);
void nx_test_smooth_program(uint32_t value);
#ifdef __cplusplus
}
#endif
#undef __SEV
#undef __WFI
#undef __WFE
#define __SEV()                      nx_test_unselected_sleep()
#define __WFI()                      nx_test_unselected_sleep()
#define __WFE()                      nx_test_unselected_sleep()
#define NX_GD470_ALARM_RAM_START     nx_test_alarm_ram_start()
#define NX_GD470_ALARM_RAM_END       nx_test_alarm_ram_end()
#define NX_GD470_SMOOTH_RAM_START    nx_test_smooth_ram_start()
#define NX_GD470_SMOOTH_RAM_END      nx_test_smooth_ram_end()
#define NX_GD470_SMOOTH_FLASH_START  nx_test_smooth_ram_end()
#define NX_GD470_SMOOTH_FLASH_END    nx_test_smooth_ram_end()
#define NX_GD470_SMOOTH_WRITE(value) nx_test_smooth_program(value)
#undef REG32
#define REG32(address) (*nx_test_rtc_register(address))
#endif
