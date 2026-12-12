/**
 * \file model.h
 * \brief Native DCI, DMA1 and interrupt injection points
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_DCI_TEST_H
#define NX_GD_DCI_TEST_H
#include "gd32f4xx.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
uint32_t gd_dci_read(volatile uint32_t*);
void gd_dci_write(volatile uint32_t*, uint32_t);
extern bool dci_ien[96], dci_pending[96], dci_active[96];
extern uint8_t dci_prio[96];
#ifdef __cplusplus
}
#endif
#define NX_DCI_READ(reg)         gd_dci_read(&(reg))
#define NX_DCI_WRITE(reg, value) gd_dci_write(&(reg), (value))
#undef NVIC_EnableIRQ
#undef NVIC_DisableIRQ
#undef NVIC_GetEnableIRQ
#undef NVIC_GetPendingIRQ
#undef NVIC_ClearPendingIRQ
#undef NVIC_GetActive
#undef NVIC_GetPriority
#undef NVIC_SetPriority
#define NVIC_EnableIRQ(v)       (dci_ien[v] = true)
#define NVIC_DisableIRQ(v)      (dci_ien[v] = false)
#define NVIC_GetEnableIRQ(v)    (dci_ien[v])
#define NVIC_GetPendingIRQ(v)   (dci_pending[v])
#define NVIC_ClearPendingIRQ(v) (dci_pending[v] = false)
#define NVIC_GetActive(v)       (dci_active[v])
#define NVIC_GetPriority(v)     (dci_prio[v])
#define NVIC_SetPriority(v, p)  (dci_prio[v] = (uint8_t)(p))
#endif
