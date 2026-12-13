/**
 * \file            spi.c
 * \brief           Hosted SPI provider.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "driver/spi_master.h"
#include "freertos/FreeRTOS.h"
#include "hosted.h"
#include "pins.h"
#include <string.h>

/* Exclusive SPI2. IDF can retain only these static objects across a timeout. */
static spi_transaction_t s_transfer;
static uint8_t s_tx[64];
static uint8_t s_rx[64];
static bool s_owned;

/** \brief Validate progress, ownership, and exact in-place or separate spans.
 */
static bool valid(nx_esp_spi_t* state, const uint8_t* tx, uint8_t* rx,
                  size_t length, size_t* count) {
    return length > 0U && length <= sizeof(s_tx) && (tx || rx) &&
           (uintptr_t)count % _Alignof(size_t) == 0U &&
           nx_esp_separate(state, sizeof(*state), count, sizeof(*count)) &&
           (!tx || nx_esp_span(state, sizeof(*state), tx, length, count)) &&
           (!rx || nx_esp_span(state, sizeof(*state), rx, length, count)) &&
           (!tx || !rx || tx == rx || nx_esp_separate(tx, length, rx, length));
}

/** \brief Use an exclusive pre-acquired host, one hardware CS interval, no DMA.
 */
static nx_result_t transfer(void* context, const uint8_t* tx, uint8_t* rx,
                            size_t length, nx_time_us_t deadline,
                            size_t* count) {
    nx_esp_spi_t* state = context;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (!state->ready)
        return NX_ERROR_STATE;
    if (!valid(state, tx, rx, length, count))
        return NX_ERROR_INVALID;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    *count = 0;
    if (tx)
        memcpy(s_tx, tx, length);
    else
        memset(s_tx, 0xff, length);
    s_transfer = (spi_transaction_t){.length = length * 8U,
                                     .rxlength = length * 8U,
                                     .tx_buffer = s_tx,
                                     .rx_buffer = s_rx};
    if (spi_device_polling_start(state->device, &s_transfer, portMAX_DELAY) !=
        ESP_OK) {
        state->ready = false;
        return NX_ERROR_IO;
    }
    /* IDF tests elapsed ticks > timeout. One bounds a stalled FIFO to two
     * scheduler ticks plus dispatch latency. A timed-out descriptor stays live.
     */
    esp_err_t status = spi_device_polling_end(state->device, 1);
    if (status != ESP_OK) {
        state->pending = status == ESP_ERR_TIMEOUT;
        state->ready = false;
        return state->pending ? NX_ERROR_TIMEOUT : NX_ERROR_IO;
    }
    if (rx)
        memcpy(rx, s_rx, length);
    *count = length;
    return nx_deadline_expired(deadline, nx_time_now_us()) ? NX_ERROR_TIMEOUT
                                                           : NX_SUCCESS;
}

/** \brief Drain before withdrawing the device and then its exclusive host. */
nx_result_t nx_esp_spi_stop(nx_esp_spi_t* state) {
    if (!state)
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (!state->owned)
        return NX_SUCCESS;
    state->ready = false;
    if (state->pending) {
        esp_err_t status = spi_device_polling_end(state->device, 1);
        if (status == ESP_ERR_TIMEOUT)
            return NX_ERROR_BUSY;
        state->pending = false;
        if (status != ESP_OK)
            return NX_ERROR_IO;
    }
    if (state->acquired) {
        spi_device_release_bus(state->device);
        state->acquired = false;
    }
    if (state->device) {
        if (spi_bus_remove_device(state->device) != ESP_OK)
            return NX_ERROR_IO;
        state->device = NULL;
    }
    if (state->bus) {
        if (spi_bus_free(SPI2_HOST) != ESP_OK)
            return NX_ERROR_IO;
        state->bus = false;
    }
    nx_esp_pins_release(state->pins);
    state->owned = false;
    s_owned = false;
    return NX_SUCCESS;
}

/** \brief Match the static endpoint to this exact port. */
static bool on_port(const void* context, const nx_spi_port_t* port) {
    const nx_esp_spi_t* state = context;
    return &state->port == port;
}

/** \brief Stop via the public port. */
static nx_result_t stop(void* context) {
    return nx_esp_spi_stop(context);
}
static const nx_spi_ops_t s_ops = {.stop = stop};
static const nx_spi_endpoint_ops_t s_endpoint = {.transfer = transfer,
                                                 .on_port = on_port};

/** \brief Set up one fixed mode-0 master, retaining partial acquisitions. */
nx_result_t nx_esp_spi_init(nx_esp_spi_t* state, int sclk, int mosi, int miso,
                            int cs) {
    if (!state || !nx_esp_pin_valid(sclk, true) ||
        !nx_esp_pin_valid(mosi, true) || !nx_esp_pin_valid(miso, false) ||
        !nx_esp_pin_valid(cs, true) || sclk == mosi || sclk == miso ||
        sclk == cs || mosi == miso || mosi == cs || miso == cs)
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    uint64_t pins = nx_esp_pin_bit(sclk) | nx_esp_pin_bit(mosi) |
                    nx_esp_pin_bit(miso) | nx_esp_pin_bit(cs);
    if (state->owned || s_owned || !nx_esp_pins_claim(pins))
        return NX_ERROR_BUSY;
    s_owned = true;
    *state = (nx_esp_spi_t){.owned = true,
                            .pins = pins,
                            .port = {&s_ops, state},
                            .endpoint = {&s_endpoint, state}};
    const spi_bus_config_t config = {.sclk_io_num = sclk,
                                     .mosi_io_num = mosi,
                                     .miso_io_num = miso,
                                     .quadwp_io_num = -1,
                                     .quadhd_io_num = -1,
                                     .max_transfer_sz = 64};
    const spi_device_interface_config_t device = {.clock_speed_hz = 1000000,
                                                  .mode = 0,
                                                  .spics_io_num = cs,
                                                  .queue_size = 1};
    spi_device_handle_t handle = NULL;
    state->bus =
        spi_bus_initialize(SPI2_HOST, &config, SPI_DMA_DISABLED) == ESP_OK;
    if (state->bus &&
        spi_bus_add_device(SPI2_HOST, &device, &handle) == ESP_OK) {
        state->device = handle;
        if (spi_device_acquire_bus(handle, portMAX_DELAY) == ESP_OK) {
            state->acquired = true;
            state->ready = true;
            return NX_SUCCESS;
        }
    }
    (void)nx_esp_spi_stop(state);
    return NX_ERROR_IO;
}
