/**
 * \file            nand.h
 * \brief           Private MB672 D06 small-page NAND bank owner.
 * \author          Nexus Team
 */
#ifndef NEXUS_STM32F1_FSMC_NAND_H
#define NEXUS_STM32F1_FSMC_NAND_H

#include "drivers/fsmc/instance.h"
#include "nexus/io/nand.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t setup;
    uint8_t wait;
    uint8_t hold;
    uint8_t hiz;
} nx_stm32f1_fsmc_nand_timing_t;

typedef struct {
    const nx_stm32f1_fsmc_pin_t* pins;
    size_t pin_count;
    nx_nand_geometry_t geometry;
    uint32_t ready_delay_us;
    uint8_t tclr;
    uint8_t tar;
    nx_stm32f1_fsmc_nand_timing_t common;
    nx_stm32f1_fsmc_nand_timing_t attribute;
} nx_stm32f1_fsmc_nand_config_t;

typedef struct {
    const nx_stm32f1_fsmc_nand_config_t* config;
    nx_nand_request_t* request;
    nx_stm32f1_pads_t pads[3];
    nx_time_us_t guard;
    size_t done;
    nx_result_t terminal;
    uint32_t saved_control;
    uint32_t saved_common;
    uint32_t saved_attribute;
    bool clock_owned;
    bool bank_touched;
    bool reset_pending;
    bool wait_ready;
    bool prepared;
    bool closing;
} nx_stm32f1_fsmc_nand_t;

/** \brief Acquire the exact Bank2 pads/decoder, reset and verify its identity.
 */
nx_result_t
nx_stm32f1_fsmc_nand_prepare(nx_stm32f1_fsmc_nand_t* nand,
                             const nx_stm32f1_fsmc_nand_config_t* config);

/** \brief Return the bank and pads after a complete device/request drain. */
nx_result_t nx_stm32f1_fsmc_nand_close(nx_stm32f1_fsmc_nand_t* nand);

extern const nx_external_bus_ops_t nx_stm32f1_fsmc_nand_bus_ops;
extern const nx_nand_ops_t nx_stm32f1_fsmc_nand_ops;

#ifdef __cplusplus
}
#endif
#endif
