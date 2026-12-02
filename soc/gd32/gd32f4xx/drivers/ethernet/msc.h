/**
 * \file            msc.h
 * \brief           GD32F470 management statistics counter session
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32_ETH_MSC_H
#define NX_GD32_ETH_MSC_H
#include "eth_mac.h"
#include "nexus/io/eth_counters.h"
#ifdef __cplusplus
extern "C" {
#endif
nx_result_t nx_gd32_eth_msc_begin(nx_eth_mac_t* mac, nx_time_us_t deadline);
nx_result_t nx_gd32_eth_msc_read(void* context, nx_eth_counters_t* output);
#ifdef __cplusplus
}
#endif
#endif
