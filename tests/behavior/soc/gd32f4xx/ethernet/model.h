/** \file model.h
 *  \brief External DMA, PHY and NVIC boundaries for the GD32F470 MAC.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_TEST_GD32F470_ENET_MODEL_H
#define NX_TEST_GD32F470_ENET_MODEL_H
#include "gd32f4xx.h"
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
uint32_t nx_gd_eth_test_read(uintptr_t base, unsigned offset);
void nx_gd_eth_test_write(uintptr_t base, unsigned offset, uint32_t value);
void nx_gd_eth_test_tick(void);
#ifdef NX_ETH_HARDWARE_COUNTERS
uint32_t nx_gd_eth_test_msc_read(volatile uint32_t* reg);
#define NX_ETH_MSC_READ(reg) nx_gd_eth_test_msc_read(&(reg))
#define NX_ETH_MSC_POLL()    nx_gd_eth_test_tick()
#endif
#ifdef NX_GD32_ETH_MAGIC_WAKE
uint32_t nx_gd_eth_test_wum_read(void);
void nx_gd_eth_test_wum_write(uint32_t value);
void nx_gd_eth_test_wum_clear_line(void);
#define NX_WUM_READ()       nx_gd_eth_test_wum_read()
#define NX_WUM_WRITE(v)     nx_gd_eth_test_wum_write(v)
#define NX_WUM_CLEAR_LINE() nx_gd_eth_test_wum_clear_line()
#define NX_WUM_STEP()       nx_gd_eth_test_tick()
#endif
uint32_t nx_gd_eth_test_irq(unsigned field);
void nx_gd_eth_test_set_irq(unsigned field, uint32_t value);
#ifdef __cplusplus
}
#endif
#define NX_ETH_READ(base, off) nx_gd_eth_test_read((uintptr_t)(base), (off))
#define NX_ETH_WRITE(base, off, val)                                           \
    nx_gd_eth_test_write((uintptr_t)(base), (off), (val))
#define NX_ETH_POLL(mac)    nx_gd_eth_test_tick()
#define NX_ETH_FRAMES_READ  NX_ETH_READ
#define NX_ETH_FRAMES_WRITE NX_ETH_WRITE
#define NX_ETH_FRAMES_POLL  NX_ETH_POLL
#undef NVIC_GetEnableIRQ
#undef NVIC_EnableIRQ
#undef NVIC_DisableIRQ
#undef NVIC_GetPendingIRQ
#undef NVIC_SetPendingIRQ
#undef NVIC_ClearPendingIRQ
#undef NVIC_GetActive
#undef NVIC_GetPriority
#undef NVIC_SetPriority
#undef NVIC_GetPriorityGrouping
#define NVIC_GetEnableIRQ(irq)                                                 \
    nx_gd_eth_test_irq((irq) == ENET_WKUP_IRQn ? 4U : 0U)
#define NVIC_EnableIRQ(irq)  nx_gd_eth_test_set_irq(0U, 1U)
#define NVIC_DisableIRQ(irq) nx_gd_eth_test_set_irq(0U, 0U)
#define NVIC_GetPendingIRQ(irq)                                                \
    nx_gd_eth_test_irq((irq) == ENET_WKUP_IRQn ? 5U : 1U)
#define NVIC_SetPendingIRQ(irq)   nx_gd_eth_test_set_irq(1U, 1U)
#define NVIC_ClearPendingIRQ(irq) nx_gd_eth_test_set_irq(1U, 0U)
#define NVIC_GetActive(irq)                                                    \
    nx_gd_eth_test_irq((irq) == ENET_WKUP_IRQn ? 6U : 2U)
#define NVIC_GetPriority(irq)           nx_gd_eth_test_irq(3U)
#define NVIC_SetPriority(irq, priority) nx_gd_eth_test_set_irq(3U, (priority))
#define NVIC_GetPriorityGrouping()      0U
#endif
