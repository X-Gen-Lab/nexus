/**
 * \file            rmt_tx.h
 * \brief           Host fault model for RMT queue
 * \author          Nexus Team
 */
#pragma once
#include "driver/gpio.h"
typedef void* rmt_channel_handle_t;
typedef void* rmt_encoder_handle_t;
typedef struct {
    uint32_t val;
} rmt_symbol_word_t;
typedef struct {
    int gpio_num, clk_src, resolution_hz, mem_block_symbols, trans_queue_depth;
    struct {
        bool with_dma;
    } flags;
} rmt_tx_channel_config_t;
typedef struct {
    int reserved;
} rmt_copy_encoder_config_t;
typedef struct {
    struct {
        int queue_nonblocking;
    } flags;
} rmt_transmit_config_t;
enum { RMT_CLK_SRC_DEFAULT = 1 };
#define rmt_new_tx_channel(c, h)   MODEL_NEW(rmt_new_tx_channel, c, h)
#define rmt_new_copy_encoder(c, h) MODEL_NEW(rmt_new_copy_encoder, c, h)
#define rmt_tx_wait_all_done(h, t) MODEL_CALL2(rmt_tx_wait_all_done, h, t)
static inline int rmt_transmit(void* ch, void* enc, const void* pulse_data,
                               size_t size,
                               const rmt_transmit_config_t* config) {
    if (!ch || !enc || !pulse_data || size != 4 ||
        !config->flags.queue_nonblocking)
        return ESP_ERR_INVALID_ARG;
    return driver_event(__func__);
}
#define rmt_enable(h)      MODEL_CALL1(rmt_enable, h)
#define rmt_disable(h)     MODEL_CALL1(rmt_disable, h)
#define rmt_del_channel(h) MODEL_CALL1(rmt_del_channel, h)
#define rmt_del_encoder(h) MODEL_CALL1(rmt_del_encoder, h)
