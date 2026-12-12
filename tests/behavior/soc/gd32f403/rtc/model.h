/**
 * \file            model.h
 * \brief           Register adapters for the hosted GD32F403 RTC tests
 * \author          Nexus Team
 */
#ifndef NX_TESTS_GD32F403_RTC_MODEL_H
#define NX_TESTS_GD32F403_RTC_MODEL_H

#include "drivers/rtc/instance.h"
#include "gd32f403.h"

#ifdef __cplusplus
extern "C" {
#endif

volatile uint32_t* gd403_rtc_model_reg(uint32_t address);
volatile uint16_t* gd403_rtc_model_word(uint32_t address);

typedef struct {
    nx_gd403_rtc_t rtc;
    uint32_t output;
} gd403_rtc_ram_t;

extern gd403_rtc_ram_t gd403_rtc_ram;

#define NX_GD403_RTC_RAM_START ((uintptr_t)&gd403_rtc_ram)
#define NX_GD403_RTC_RAM_END   (NX_GD403_RTC_RAM_START + sizeof(gd403_rtc_ram))

#ifdef __cplusplus
}
#endif

#undef REG32
#define REG32(address) (*gd403_rtc_model_reg(address))
#undef REG16
#define REG16(address) (*gd403_rtc_model_word(address))

#endif /* NX_TESTS_GD32F403_RTC_MODEL_H */
