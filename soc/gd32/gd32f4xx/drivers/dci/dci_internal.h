/**
 * \file dci_internal.h
 * \brief Common GD32F470 camera and DMA resource checks
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_DCI_INTERNAL_H
#define NX_GD_DCI_INTERNAL_H
#include "dci.h"
#include "dispatch_checks.h"
#include "gd32f4xx_dci.h"
#include "gd32f4xx_dma.h"
#include "nexus/arch/arch.h"
#ifndef NX_DCI_READ
#define NX_DCI_READ(reg)         (reg)
#define NX_DCI_WRITE(reg, value) ((reg) = (value))
#endif
#define READ(reg)         NX_DCI_READ(reg)
#define WRITE(reg, value) NX_DCI_WRITE(reg, value)
#define CAMERA_EVENTS     (DCI_STAT1_EFF | DCI_STAT1_OVRF | DCI_STAT1_ESEF)
#define DMA_FLAGS                                                              \
    (DMA_INTF_FTFIF | DMA_INTF_HTFIF | DMA_INTF_SDEIF | DMA_INTF_TAEIF |       \
     DMA_INTF_FEEIF)
#define DMA_ERRORS (DMA_INTF_SDEIF | DMA_INTF_TAEIF | DMA_INTF_FEEIF)
#define IRQ_CTL    (DMA_CHXCTL_FTFIE | DMA_CHXCTL_TAEIE | DMA_CHXCTL_SDEIE)
#define DMA_PLAN                                                               \
    ((1U << 25U) | (2U << 16U) | (2U << 13U) | (2U << 11U) |                   \
     DMA_CHXCTL_MNAGA | IRQ_CTL)
#define DMA_ADDR ((uint32_t)(uintptr_t)&DCI_DATA)
#define CHCTL    DMA_CH1CTL(DMA1)
#define CHCNT    DMA_CH1CNT(DMA1)
#define CHM0     DMA_CH1M0ADDR(DMA1)
#define CHM1     DMA_CH1M1ADDR(DMA1)
#define CHP      DMA_CH1PADDR(DMA1)
#define CHF      DMA_CH1FCTL(DMA1)
static inline bool nx_gd_dci_direct_dma(void) {
    return !(READ(CHF) & (DMA_CHXFCTL_FEEIE | DMA_CHXFCTL_MDMEN));
}
bool nx_gd_dci_domains(void);
bool nx_gd_dci_live_pads(void);
bool nx_gd_dci_idle(const nx_gd_dci_t*);
bool nx_gd_dci_detach(void);
bool nx_gd_dci_task(void);
nx_result_t nx_gd_dci_block_storage(nx_gd_dci_blocks_t*, nx_stream_t*);
#endif
