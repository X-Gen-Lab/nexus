/**
 * \file            layout.h
 * \brief           Actual GD32F470 SDK layout and RMII lifecycle facts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-11
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32F470_ENET_LAYOUT_H
#define NX_GD32F470_ENET_LAYOUT_H
#include "gd32f4xx_enet.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_syscfg.h"
#include <stddef.h>
#include <stdint.h>
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_MAC_CFG)
                   ? (uintptr_t)&ENET_MAC_CFG == ENET_BASE + 0x0U
                   : 0,
               "ENET MAC_CFG offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_MAC_FRMF)
                   ? (uintptr_t)&ENET_MAC_FRMF == ENET_BASE + 0x4U
                   : 0,
               "ENET MAC_FRMF offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_MAC_PHY_CTL)
                   ? (uintptr_t)&ENET_MAC_PHY_CTL == ENET_BASE + 0x10U
                   : 0,
               "ENET MAC_PHY_CTL offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_MAC_PHY_DATA)
                   ? (uintptr_t)&ENET_MAC_PHY_DATA == ENET_BASE + 0x14U
                   : 0,
               "ENET MAC_PHY_DATA offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_MAC_DBG)
                   ? (uintptr_t)&ENET_MAC_DBG == ENET_BASE + 0x34U
                   : 0,
               "ENET MAC_DBG offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_MAC_INTMSK)
                   ? (uintptr_t)&ENET_MAC_INTMSK == ENET_BASE + 0x3CU
                   : 0,
               "ENET MAC_INTMSK offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_MAC_ADDR0H)
                   ? (uintptr_t)&ENET_MAC_ADDR0H == ENET_BASE + 0x40U
                   : 0,
               "ENET MAC_ADDR0H offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_MAC_ADDR0L)
                   ? (uintptr_t)&ENET_MAC_ADDR0L == ENET_BASE + 0x44U
                   : 0,
               "ENET MAC_ADDR0L offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_DMA_BCTL)
                   ? (uintptr_t)&ENET_DMA_BCTL == ENET_BASE + 0x1000U
                   : 0,
               "ENET DMA_BCTL offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_DMA_TPEN)
                   ? (uintptr_t)&ENET_DMA_TPEN == ENET_BASE + 0x1004U
                   : 0,
               "ENET DMA_TPEN offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_DMA_RPEN)
                   ? (uintptr_t)&ENET_DMA_RPEN == ENET_BASE + 0x1008U
                   : 0,
               "ENET DMA_RPEN offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_DMA_RDTADDR)
                   ? (uintptr_t)&ENET_DMA_RDTADDR == ENET_BASE + 0x100CU
                   : 0,
               "ENET DMA_RDTADDR offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_DMA_TDTADDR)
                   ? (uintptr_t)&ENET_DMA_TDTADDR == ENET_BASE + 0x1010U
                   : 0,
               "ENET DMA_TDTADDR offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_DMA_STAT)
                   ? (uintptr_t)&ENET_DMA_STAT == ENET_BASE + 0x1014U
                   : 0,
               "ENET DMA_STAT offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_DMA_CTL)
                   ? (uintptr_t)&ENET_DMA_CTL == ENET_BASE + 0x1018U
                   : 0,
               "ENET DMA_CTL offset");
_Static_assert(__builtin_constant_p((uintptr_t)&ENET_DMA_INTEN)
                   ? (uintptr_t)&ENET_DMA_INTEN == ENET_BASE + 0x101CU
                   : 0,
               "ENET DMA_INTEN offset");
_Static_assert(ENET_DMA_BCTL_SWR == UINT32_C(0x00000001),
               "ENET_DMA_BCTL_SWR contract");
_Static_assert(ENET_DMA_BCTL_DFM == UINT32_C(0x00000080),
               "ENET_DMA_BCTL_DFM contract");
_Static_assert(ENET_MAC_CFG_REN == UINT32_C(0x00000004),
               "ENET_MAC_CFG_REN contract");
_Static_assert(ENET_MAC_CFG_TEN == UINT32_C(0x00000008),
               "ENET_MAC_CFG_TEN contract");
_Static_assert(ENET_MAC_CFG_DPM == UINT32_C(0x00000800),
               "ENET_MAC_CFG_DPM contract");
_Static_assert(ENET_MAC_CFG_SPD == UINT32_C(0x00004000),
               "ENET_MAC_CFG_SPD contract");
_Static_assert(ENET_MAC_CFG_APCD == UINT32_C(0x00000080),
               "ENET_MAC_CFG_APCD contract");
_Static_assert(ENET_MAC_CFG_TFCD == UINT32_C(0x02000000),
               "ENET_MAC_CFG_TFCD contract");
_Static_assert(ENET_MAC_PHY_CTL_PB == UINT32_C(0x00000001),
               "ENET_MAC_PHY_CTL_PB contract");
_Static_assert(ENET_MAC_PHY_CTL_PW == UINT32_C(0x00000002),
               "ENET_MAC_PHY_CTL_PW contract");
_Static_assert(ENET_MAC_PHY_CTL_CLR == UINT32_C(0x0000001C),
               "ENET_MAC_PHY_CTL_CLR contract");
_Static_assert(ENET_MAC_PHY_CTL_PA == UINT32_C(0x0000F800),
               "ENET_MAC_PHY_CTL_PA contract");
_Static_assert(ENET_MAC_PHY_CTL_PR == UINT32_C(0x000007C0),
               "ENET_MAC_PHY_CTL_PR contract");
_Static_assert(ENET_DMA_CTL_SRE == UINT32_C(0x00000002),
               "ENET_DMA_CTL_SRE contract");
_Static_assert(ENET_DMA_CTL_STE == UINT32_C(0x00002000),
               "ENET_DMA_CTL_STE contract");
_Static_assert(ENET_DMA_CTL_FTF == UINT32_C(0x00100000),
               "ENET_DMA_CTL_FTF contract");
_Static_assert(ENET_DMA_CTL_TSFD == UINT32_C(0x00200000),
               "ENET_DMA_CTL_TSFD contract");
_Static_assert(ENET_DMA_CTL_RSFD == UINT32_C(0x02000000),
               "ENET_DMA_CTL_RSFD contract");
_Static_assert(ENET_DMA_CTL_FERF == UINT32_C(0x00000080),
               "ENET_DMA_CTL_FERF contract");
_Static_assert(ENET_DMA_STAT_FBE == UINT32_C(0x00002000),
               "ENET_DMA_STAT_FBE contract");
_Static_assert(ENET_DMA_STAT_TP == UINT32_C(0x00700000),
               "ENET_DMA_STAT_TP contract");
_Static_assert(ENET_DMA_STAT_RP == UINT32_C(0x000E0000),
               "ENET_DMA_STAT_RP contract");
_Static_assert(ENET_MAC_DBG_MTNI == UINT32_C(0x00010000),
               "ENET_MAC_DBG_MTNI contract");
_Static_assert(ENET_MAC_DBG_SOMT == UINT32_C(0x00060000),
               "ENET_MAC_DBG_SOMT contract");
_Static_assert(ENET_MAC_DBG_TXFRS == UINT32_C(0x00300000),
               "ENET_MAC_DBG_TXFRS contract");
_Static_assert(ENET_MAC_DBG_TXFW == UINT32_C(0x00400000),
               "ENET_MAC_DBG_TXFW contract");
_Static_assert(ENET_MAC_DBG_TXFNE == UINT32_C(0x01000000),
               "ENET_MAC_DBG_TXFNE contract");
_Static_assert(ENET_MAC_DBG_MRNI == UINT32_C(0x00000001),
               "ENET_MAC_DBG_MRNI contract");
_Static_assert(ENET_MAC_DBG_RXAFS == UINT32_C(0x00000006),
               "ENET_MAC_DBG_RXAFS contract");
_Static_assert(ENET_MAC_DBG_RXFW == UINT32_C(0x00000010),
               "ENET_MAC_DBG_RXFW contract");
_Static_assert(ENET_MAC_DBG_RXFRS == UINT32_C(0x00000060),
               "ENET_MAC_DBG_RXFRS contract");
_Static_assert(ENET_TDES0_DAV == UINT32_C(0x80000000),
               "ENET_TDES0_DAV contract");
_Static_assert(ENET_TDES0_INTC == UINT32_C(0x40000000),
               "ENET_TDES0_INTC contract");
_Static_assert(ENET_TDES0_LSG == UINT32_C(0x20000000),
               "ENET_TDES0_LSG contract");
_Static_assert(ENET_TDES0_FSG == UINT32_C(0x10000000),
               "ENET_TDES0_FSG contract");
_Static_assert(ENET_TDES0_TCHM == UINT32_C(0x00100000),
               "ENET_TDES0_TCHM contract");
_Static_assert(ENET_TDES0_ES == UINT32_C(0x00008000), "ENET_TDES0_ES contract");
_Static_assert(ENET_TDES1_TB1S == UINT32_C(0x00001FFF),
               "ENET_TDES1_TB1S contract");
_Static_assert(ENET_RDES0_DAV == UINT32_C(0x80000000),
               "ENET_RDES0_DAV contract");
_Static_assert(ENET_RDES0_FRML == UINT32_C(0x3FFF0000),
               "ENET_RDES0_FRML contract");
_Static_assert(ENET_RDES0_FDES == UINT32_C(0x00000200),
               "ENET_RDES0_FDES contract");
_Static_assert(ENET_RDES0_LDES == UINT32_C(0x00000100),
               "ENET_RDES0_LDES contract");
_Static_assert(ENET_RDES0_ERRS == UINT32_C(0x00008000),
               "ENET_RDES0_ERRS contract");
_Static_assert(ENET_RDES0_CERR == UINT32_C(0x00000002),
               "ENET_RDES0_CERR contract");
_Static_assert(ENET_RDES0_VTAG == UINT32_C(0x00000400),
               "ENET_RDES0_VTAG contract");
_Static_assert(ENET_RDES0_LERR == UINT32_C(0x00001000),
               "ENET_RDES0_LERR contract");
_Static_assert(ENET_RDES1_RCHM == UINT32_C(0x00004000),
               "ENET_RDES1_RCHM contract");
_Static_assert(ENET_RDES1_RB1S == UINT32_C(0x00001FFF),
               "ENET_RDES1_RB1S contract");
_Static_assert(ENET_MAC_CFG_IGBS == UINT32_C(0x000e0000) &&
                   ENET_INTERFRAMEGAP_96BIT == 0U &&
                   ENET_INTERFRAMEGAP_88BIT == UINT32_C(0x00020000) &&
                   ENET_INTERFRAMEGAP_40BIT == UINT32_C(0x000e0000),
               "Rev3.5 interframe gap selection bits 19:17");
_Static_assert(ENET_DMA_CTL_OSF == 4U, "second-frame erratum bit");
#ifdef NX_GD32_ETH_PTP
_Static_assert(ENET_TDES0_TTSEN == 0x02000000U,
               "first TX segment timestamp request");
_Static_assert(ENET_TDES0_TTMSS == 0x00020000U,
               "last TX segment timestamp status");
_Static_assert(ENET_RDES0_TSV == 0x80U,
               "last RX descriptor timestamp validity");
_Static_assert(ENET_DMA_BCTL_DFM == 0x80U, "eight-word descriptor format");
_Static_assert(ENET_PTP_TSCTL_SCROM == 0x200U, "digital subsecond rollover");
_Static_assert(ENET_PTP_TSCTL_TMSEN == 1U && ENET_PTP_TSCTL_TMSFCU == 2U &&
                   ENET_PTP_TSCTL_TMSSTI == 4U && ENET_PTP_TSCTL_TMSARU == 32U,
               "fine time, addend and init handshakes");
_Static_assert(RCU_AHB1EN_ENETPTPEN == (1U << 28U), "separate PTP gate");
_Static_assert(offsetof(nx_eth_frames_descriptor_t, timestamp_low) == 24U &&
                   offsetof(nx_eth_frames_descriptor_t, timestamp_high) == 28U,
               "enhanced descriptor timestamp words");
#endif
_Static_assert(ENET_IRQn == 61, "exact Ethernet vector");
#endif
