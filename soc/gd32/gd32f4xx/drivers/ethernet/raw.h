/**
 * \file            raw.h
 * \brief           Exact F470 RMII cold ownership and selected descriptor
 * layout. \author          Nexus Team \version         1.0.0 \date 2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_GD32F470_ETH_RAW_H
#define NEXUS_GD32F470_ETH_RAW_H

#ifdef NX_GD32_ETH_PTP
#include "eth_frames_mac.h"
typedef nx_eth_frames_mac_t nx_gd32_eth_mac_t;
typedef nx_eth_frames_descriptor_t nx_gd32_eth_descriptor_t;
typedef nx_eth_frames_rx_slot_t nx_gd32_eth_rx_slot_t;
typedef nx_eth_frames_tx_slot_t nx_gd32_eth_tx_slot_t;
#else
#include "eth_mac.h"
typedef nx_eth_mac_t nx_gd32_eth_mac_t;
typedef nx_eth_descriptor_t nx_gd32_eth_descriptor_t;
typedef nx_eth_rx_slot_t nx_gd32_eth_rx_slot_t;
typedef nx_eth_tx_slot_t nx_gd32_eth_tx_slot_t;
#endif
#ifdef NX_ETH_HARDWARE_COUNTERS
#include "drivers/ethernet/msc.h"
#endif

/** \brief Const storage and policy for one selected MAC session. */
typedef struct {
    const nx_dma_memory_region_t* regions;
    nx_gd32_eth_descriptor_t* tx_descriptors;
    nx_gd32_eth_descriptor_t* rx_descriptors;
    nx_gd32_eth_tx_slot_t* tx_slots;
    nx_gd32_eth_rx_slot_t* rx_slots;
    uint8_t* storage;
    size_t rx_storage_bytes;
    size_t tx_count;
    size_t rx_count;
    uint32_t init_timeout_us;
    uint32_t drain_timeout_us;
    nx_irq_policy_t irq_policy;
    uint8_t priority;
    bool mii;
    bool checksum_offload;
    uint8_t address[6];
    uint8_t clock_domain;
} nx_gd32_eth_config_t;

/** \brief Retained peripheral, remap and pad effects during retryable close. */
typedef struct {
    uint32_t ctl, type, speed, pull, af[2];
    bool captured;
} nx_gd32_eth_pad_t;

typedef struct {
    nx_gd32_eth_pad_t pads[3];
    uint32_t added_gates, prior_interface;
    uint8_t prior_irq_priority;
    uint8_t effects;
} nx_gd32_eth_receipt_t;

#ifdef __cplusplus
extern "C" {
#endif
#ifdef NX_GD32_ETH_PTP
bool nx_gd32_eth_ptp_clock_ready(void);
#endif
nx_result_t nx_gd32_eth_prepare(nx_gd32_eth_mac_t* mac,
                                const nx_gd32_eth_config_t* config,
                                nx_gd32_eth_receipt_t* receipt);
nx_result_t nx_gd32_eth_close(nx_gd32_eth_mac_t* mac,
                              const nx_gd32_eth_config_t* config,
                              nx_gd32_eth_receipt_t* receipt);
#ifdef __cplusplus
}
#endif
#endif
