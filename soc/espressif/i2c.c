/**
 * \file            i2c.c
 * \brief           Hosted I2C provider.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "driver/i2c_master.h"
#include "hosted.h"
#include "pins.h"
#include <string.h>

/* The single lifecycle executor reserves I2C0 independently of its pins. */
static bool s_owned;

/** \brief Validate descriptors and every alias before touching progress. */
static nx_result_t validate(nx_esp_i2c_t* state, nx_i2c_message_t* messages,
                            size_t count, size_t* result) {
    const nx_i2c_limits_t limits = {2U, 64U, 128U};
    const nx_i2c_request_t request = {.messages = messages, .count = count};
    if (!nx_esp_separate(state, sizeof(*state), result, sizeof(*result)) ||
        (uintptr_t)result % _Alignof(size_t) != 0U || count > 2U ||
        !nx_esp_span(state, sizeof(*state), messages, count * sizeof(*messages),
                     result))
        return NX_ERROR_INVALID;
    nx_result_t status = nx_i2c_request_validate_limits(&request, &limits);
    if (status != NX_SUCCESS)
        return status;
    for (size_t i = 0; i < count; ++i) {
        if (!nx_esp_span(state, sizeof(*state),
                         nx_i2c_message_data(&messages[i]), messages[i].length,
                         result))
            return NX_ERROR_INVALID;
    }
    return count == 2U && (messages[0].read || !messages[1].read)
               ? NX_ERROR_UNSUPPORTED
               : NX_SUCCESS;
}

/** \brief Synchronous SDK transfer with one repeated START for write/read. */
static nx_result_t transaction(void* context, nx_i2c_message_t* messages,
                               size_t count, nx_time_us_t deadline,
                               size_t* result) {
    nx_esp_i2c_t* state = context;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (!state->ready)
        return NX_ERROR_STATE;
    if (deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    nx_result_t check = validate(state, messages, count, result);
    if (check != NX_SUCCESS)
        return check;
    nx_time_us_t now = nx_time_now_us();
    if (deadline <= now)
        return NX_ERROR_TIMEOUT;
    uint64_t remaining = deadline - now;
    *result = 0;
    if (remaining < (1000000U + configTICK_RATE_HZ - 1U) / configTICK_RATE_HZ)
        return NX_ERROR_TIMEOUT;
    int timeout =
        remaining > 1000000U ? 1000 : (int)((remaining + 999U) / 1000U);
    TickType_t start = xTaskGetTickCount();
    nx_i2c_message_t* last = &messages[count - 1U];
    uint8_t data[64];
    esp_err_t status;
    if (count == 2U) {
        status = i2c_master_transmit_receive(
            state->device, messages[0].buffer.tx, messages[0].length, data,
            last->length, timeout);
    } else if (last->read) {
        status = i2c_master_receive(state->device, data, last->length, timeout);
    } else {
        status = i2c_master_transmit(state->device, last->buffer.tx,
                                     last->length, timeout);
    }
    if (status == ESP_ERR_INVALID_RESPONSE) {
        /* IDF 6.0 also uses this result when the completion wait expires. */
        TickType_t elapsed = xTaskGetTickCount() - start;
        if (elapsed >= pdMS_TO_TICKS(timeout) ||
            nx_deadline_expired(deadline, nx_time_now_us()))
            return NX_ERROR_TIMEOUT;
        return NX_ERROR_NACK;
    }
    if (status == ESP_ERR_TIMEOUT)
        return NX_ERROR_TIMEOUT;
    if (status != ESP_OK)
        return NX_ERROR_IO;
    if (last->read)
        memcpy(last->buffer.rx, data, last->length);
    *result = last->length + (count == 2U ? messages[0].length : 0U);
    return nx_deadline_expired(deadline, nx_time_now_us()) ? NX_ERROR_TIMEOUT
                                                           : NX_SUCCESS;
}

/** \brief Revoke device before deleting its controller. */
nx_result_t nx_esp_i2c_stop(nx_esp_i2c_t* state) {
    if (!state)
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
    if (!state->owned)
        return NX_SUCCESS;
    state->ready = false;
    if (state->device) {
        if (i2c_master_bus_rm_device(state->device) != ESP_OK)
            return NX_ERROR_IO;
        state->device = NULL;
    }
    if (state->bus) {
        if (i2c_del_master_bus(state->bus) != ESP_OK)
            return NX_ERROR_IO;
        state->bus = NULL;
    }
    nx_esp_pins_release(state->pins);
    s_owned = false;
    state->owned = false;
    return NX_SUCCESS;
}

/** \brief Match the original static endpoint and controller. */
static bool on_port(const void* context, const nx_i2c_port_t* port) {
    const nx_esp_i2c_t* state = context;
    return &state->port == port;
}

/** \brief Stop via the port face. */
static nx_result_t stop(void* context) {
    return nx_esp_i2c_stop(context);
}
static const nx_i2c_ops_t s_ops = {.stop = stop};
static const nx_i2c_endpoint_ops_t s_endpoint = {.transaction = transaction,
                                                 .on_port = on_port};

/** \brief Reserve I2C0 with board-provided external pull-ups. */
nx_result_t nx_esp_i2c_init(nx_esp_i2c_t* state, int sda, int scl,
                            int address) {
    if (!state || !nx_esp_pin_valid(sda, true) ||
        !nx_esp_pin_valid(scl, true) || sda == scl || address < 8 ||
        address > 119)
        return NX_ERROR_INVALID;
    if (!nx_esp_task())
        return NX_ERROR_CONTEXT;
#if defined(CONFIG_IDF_TARGET_ESP32) && CONFIG_IDF_TARGET_ESP32
    /* The classic IDF driver implicitly toggles GPIO on a busy bus. */
    return NX_ERROR_UNSUPPORTED;
#endif
    uint64_t pins = nx_esp_pin_bit(sda) | nx_esp_pin_bit(scl);
    if (s_owned || state->owned || !nx_esp_pins_claim(pins))
        return NX_ERROR_BUSY;
    s_owned = true;
    *state = (nx_esp_i2c_t){.owned = true,
                            .pins = pins,
                            .port = {&s_ops, state},
                            .endpoint = {&s_endpoint, state}};
    const i2c_master_bus_config_t config = {.i2c_port = 0,
                                            .sda_io_num = sda,
                                            .scl_io_num = scl,
                                            .clk_source = I2C_CLK_SRC_DEFAULT,
                                            .glitch_ignore_cnt = 7};
    const i2c_device_config_t device = {.dev_addr_length = I2C_ADDR_BIT_LEN_7,
                                        .device_address = (uint16_t)address,
                                        .scl_speed_hz = 100000};
    i2c_master_bus_handle_t bus = NULL;
    i2c_master_dev_handle_t handle = NULL;
    if (i2c_new_master_bus(&config, &bus) == ESP_OK) {
        state->bus = bus;
        if (i2c_master_bus_add_device(bus, &device, &handle) == ESP_OK) {
            state->device = handle;
            state->ready = true;
            return NX_SUCCESS;
        }
    }
    (void)nx_esp_i2c_stop(state);
    return NX_ERROR_IO;
}
