/**
 * \file            esp_twai.h
 * \brief           Host fault model for TWAI completion
 * \author          Nexus Team
 */
#pragma once
#include "driver/gpio.h"
typedef void* twai_node_handle_t;
typedef struct {
    struct {
        uint32_t id;
        uint16_t dlc;
        bool ide, rtr, fdf;
    } header;
    uint8_t* buffer;
    size_t buffer_len;
} twai_frame_t;
typedef struct {
    const twai_frame_t* done_tx_frame;
    bool is_tx_success;
} twai_tx_done_event_data_t;
typedef int twai_rx_done_event_data_t;
typedef struct {
    bool (*on_rx_done)(void*, const twai_rx_done_event_data_t*, void*);
    bool (*on_tx_done)(void*, const twai_tx_done_event_data_t*, void*);
} twai_event_callbacks_t;
static twai_event_callbacks_t twai_callbacks;
static inline int
twai_node_register_event_callbacks(void* h, const twai_event_callbacks_t* cbs,
                                   void* data) {
    if (!h || data)
        return ESP_ERR_INVALID_ARG;
    twai_callbacks = *cbs;
    return driver_event(__func__);
}
static inline int twai_node_transmit(void* h, const twai_frame_t* f,
                                     int timeout) {
    twai_tx_done_event_data_t event = {.done_tx_frame = f,
                                       .is_tx_success = true};
    if (timeout)
        return ESP_ERR_INVALID_ARG;
    twai_callbacks.on_tx_done(h, &event, NULL);
    if (twai_callbacks.on_rx_done) {
        twai_callbacks.on_rx_done(h, NULL, NULL);
        twai_callbacks.on_rx_done(h, NULL, NULL);
    }
    return driver_event(__func__);
}
#define twai_node_transmit_wait_all_done(h, t)                                 \
    MODEL_CALL2(twai_node_transmit_wait_all_done, h, t)
#define twai_node_enable(h)  MODEL_CALL1(twai_node_enable, h)
#define twai_node_disable(h) MODEL_CALL1(twai_node_disable, h)
#define twai_node_delete(h)  MODEL_CALL1(twai_node_delete, h)
#define twai_node_recover(h) MODEL_CALL1(twai_node_recover, h)
static inline int twai_node_receive_from_isr(void* h, twai_frame_t* rx) {
    if (!h || rx->buffer_len != 8U)
        return ESP_ERR_INVALID_ARG;
    rx->header.id = 123;
    rx->header.dlc = 1;
    rx->buffer[0] = 7;
    return driver_event(__func__);
}
