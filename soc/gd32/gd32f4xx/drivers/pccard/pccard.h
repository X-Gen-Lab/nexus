/**
 * \file pccard.h
 * \brief Private GD32 bank3 x16 CompactFlash polling owner
 * \author Nexus Team
 */
#ifndef NX_GD_CF_H
#define NX_GD_CF_H
#include "../exmc/exmc.h"
#include "nexus/io/block.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t poll_budget, stop_timeout_us;
} nx_gd_cf_config_t;
typedef struct {
    const nx_gd_cf_config_t* config;
    nx_gd_exmc_pad_snapshot_t saved[4];
    nx_time_us_t issued;
    uint32_t cold, edges;
    unsigned remaining;
    nx_block_state_t state;
    bool syscfg, clock, exclusive, pads, bank, configured, pending, removed;
} nx_gd_cf_t;
nx_result_t nx_gd_cf_prepare(nx_gd_cf_t* s, const nx_gd_cf_config_t* config);
nx_result_t nx_gd_cf_close(nx_gd_cf_t* s);
extern const nx_block_ops_t nx_gd_cf_ops;
#ifdef __cplusplus
}
#endif
#endif
