/**
 * \file            nand.h
 * \brief           F470 EXMC bank1 read-only W29N01HV transport
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_NAND_H
#define NX_GD_NAND_H
#include "exmc.h"
#include "nexus/io/nand.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const nx_gd_exmc_pin_t* pins;
    size_t pin_count;
    uintptr_t address;
    nx_nand_geometry_t geometry;
} nx_gd_nand_config_t;
typedef struct {
    const nx_gd_nand_config_t* config;
    nx_gd_exmc_pad_snapshot_t saved[3];
    nx_nand_request_t* request;
    nx_time_us_t confirmed, last, drain_at;
    nx_result_t reason;
    size_t offset;
    unsigned phase;
    uint32_t saved_edges;
    bool syscfg, exmc, exclusive, pads, programmed, live, closing, ecc;
} nx_gd_nand_t;
nx_result_t nx_gd_nand_open(nx_gd_nand_t* owner,
                            const nx_gd_nand_config_t* config);
nx_result_t nx_gd_nand_close(nx_gd_nand_t* owner);
extern const nx_nand_ops_t nx_gd_nand_ops;
extern const nx_external_bus_ops_t nx_gd_nand_bus_ops;
#ifdef __cplusplus
}
#endif
#endif
