/**
 * \file            watchdog_model.h
 * \brief           External GD470 register and write-refusal model boundary
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD470_WATCHDOG_MODEL_H
#define NX_GD470_WATCHDOG_MODEL_H
#include "gd32f4xx.h"
#ifdef __cplusplus
extern "C" {
#endif
volatile uint32_t* nx_gd32_test_watchdog_address(uint32_t address);
void nx_gd32_test_watchdog_write(volatile uint32_t* address, uint32_t value);
void nx_gd32_test_watchdog_poll(void* port);
#ifdef __cplusplus
}
#endif
#undef REG32
#define REG32(address) (*nx_gd32_test_watchdog_address((uint32_t)(address)))
#define NX_GD32_WATCHDOG_WRITE(address, value)                                 \
    nx_gd32_test_watchdog_write((address), (uint32_t)(value))
#define NX_GD32_WATCHDOG_POLL(port) nx_gd32_test_watchdog_poll(port)
#define NX_GD32_WATCHDOG_POLL_LIMIT 3U
#endif
