/**
 * \file            esp_twai_onchip.h
 * \brief           Host fault model for TWAI controller
 * \author          Nexus Team
 */
#pragma once
#include "driver/gpio.h"
typedef struct {
    struct {
        int tx, rx, quanta_clk_out, bus_off_indicator;
    } io_cfg;
    struct {
        uint32_t bitrate;
    } bit_timing;
    int tx_queue_depth, fail_retry_cnt;
} twai_onchip_node_config_t;
#define twai_new_node_onchip(c, h) MODEL_NEW(twai_new_node_onchip, c, h)
