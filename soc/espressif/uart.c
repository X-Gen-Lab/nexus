/**
 * \file            uart.c
 * \brief           UART1 polled FIFO, borrowed TX and explicit wire drain.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "driver/uart.h"
#include "esp_rom_gpio.h"
#include "hal/uart_ll.h"
#include "hal/uart_periph.h"
#include "hosted.h"
#include "nexus/arch/arch.h"
#include "nexus/espressif/io.h"
#include "pins.h"

/* One lifecycle owner serializes this physical controller and GPIO claims.
 * 129 frames at 9600 baud take <135 ms. Allow 250 ms for a full drain. */
#define DRAIN_US UINT64_C(250000)
static bool s_uart_owned;

/** \brief Select only HP UART1. LP UART and console are outside this binding.
 */
static uart_dev_t* hardware(void) {
    return UART_LL_GET_HW(UART_NUM_1);
}

/** \brief Validate before either direct admission or adapter transfer. */
static nx_result_t start(nx_esp_uart_t* state, nx_uart_tx_request_t* request,
                         bool queued) {
    if (!nx_esp_task()) {
        return NX_ERROR_CONTEXT;
    }
    if (!state->ready) {
        return NX_ERROR_STATE;
    }
    if (state->active != NULL) {
        return NX_ERROR_BUSY;
    }
    if (request == NULL || request->data == NULL || request->length == 0U) {
        return NX_ERROR_INVALID;
    }
    if (nx_request_state(&request->base) !=
        (queued ? NX_REQUEST_QUEUED : NX_REQUEST_READY)) {
        return NX_ERROR_STATE;
    }
    if (nx_deadline_expired(request->base.deadline, nx_time_now_us())) {
        return NX_ERROR_TIMEOUT;
    }
    nx_result_t result =
        queued ? nx_request_transition(&request->base, NX_REQUEST_ACTIVE)
               : nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result == NX_SUCCESS) {
        state->active = request;
        state->sent = 0U;
        state->terminal = NX_SUCCESS;
        state->drain_deadline = NX_DEADLINE_NEVER;
    }
    return result;
}

/** \brief Direct admission never touches the FIFO. */
static nx_result_t submit(void* context, nx_uart_tx_request_t* request) {
    return start(context, request, false);
}

/** \brief Take over an adapter-owned descriptor without readmission. */
static nx_result_t admitted(void* context, nx_uart_tx_request_t* request) {
    return start(context, request, true);
}

/** \brief Latch the first terminal result and cease all further FIFO writes. */
static void drain(nx_esp_uart_t* state, nx_result_t result, nx_time_us_t now) {
    if (nx_request_state(&state->active->base) == NX_REQUEST_ACTIVE) {
        state->terminal = result;
        state->drain_deadline = nx_deadline_after(now, DRAIN_US);
        (void)nx_request_transition(&state->active->base, NX_REQUEST_DRAINING);
    }
}

/** \brief Settlement remains the service owner's responsibility. */
static nx_result_t cancel(void* context, nx_uart_tx_request_t* request) {
    nx_esp_uart_t* state = context;
    if (!nx_esp_task()) {
        return NX_ERROR_CONTEXT;
    }
    if (request == NULL) {
        return NX_ERROR_INVALID;
    }
    if (state->active != request) {
        return nx_request_state(&request->base) == NX_REQUEST_SETTLED
                   ? NX_SUCCESS
                   : NX_ERROR_STATE;
    }
    drain(state, NX_ERROR_CANCELLED, nx_time_now_us());
    return NX_SUCCESS;
}

/** \brief Publish only after hardware has dropped its last stop bit. */
static void finish(nx_esp_uart_t* state) {
    nx_uart_tx_request_t* request = state->active;
    state->active = NULL;
    nx_request_settle(&request->base, state->terminal, state->sent);
}

/** \brief Service at most one hardware FIFO per owner invocation. */
static void service(void* context) {
    nx_esp_uart_t* state = context;
    nx_uart_tx_request_t* request = state->active;
    if (request == NULL || !nx_esp_task()) {
        return;
    }
    nx_time_us_t now = nx_time_now_us();
    if (nx_request_state(&request->base) == NX_REQUEST_ACTIVE) {
        if (nx_deadline_expired(request->base.deadline, now)) {
            drain(state, NX_ERROR_TIMEOUT, now);
        } else if (state->sent < request->length) {
            uint32_t room = uart_ll_get_txfifo_len(hardware());
            size_t left = request->length - state->sent;
            uint32_t size = left < room ? (uint32_t)left : room;
            if (size != 0U) {
                uart_ll_write_txfifo(hardware(), request->data + state->sent,
                                     size);
                state->sent += size;
                state->drain_deadline = nx_deadline_after(now, DRAIN_US);
                return;
            }
            if (state->drain_deadline == NX_DEADLINE_NEVER) {
                state->drain_deadline = nx_deadline_after(now, DRAIN_US);
            }
        } else if (uart_ll_is_tx_idle(hardware())) {
            finish(state);
            return;
        }
    }
    if (nx_request_state(&request->base) != NX_REQUEST_ACTIVE &&
        uart_ll_is_tx_idle(hardware())) {
        finish(state);
        return;
    }
    if (nx_deadline_expired(state->drain_deadline, now) &&
        nx_request_state(&request->base) != NX_REQUEST_QUARANTINED) {
        if (state->terminal == NX_SUCCESS) {
            state->terminal = NX_ERROR_IO;
        }
        (void)nx_request_transition(&request->base, NX_REQUEST_QUARANTINED);
    }
}

/** \brief Raw sticky flags report aggregate loss even with IRQs masked. */
static nx_result_t read_bytes(void* context, uint8_t* data, size_t capacity,
                              size_t* count) {
    nx_esp_uart_t* state = context;
    if (!nx_esp_task()) {
        return NX_ERROR_CONTEXT;
    }
    if (!state->ready) {
        return NX_ERROR_STATE;
    }
    if (data == NULL || capacity == 0U || count == NULL) {
        return NX_ERROR_INVALID;
    }
    uint32_t available = uart_ll_get_rxfifo_len(hardware());
    uint32_t size = capacity < available ? (uint32_t)capacity : available;
    if (size != 0U) {
        uart_ll_read_rxfifo(hardware(), data, size);
    }
    *count = size;
    uint32_t faults = uart_ll_get_intraw_mask(hardware()) &
                      (UART_INTR_RXFIFO_OVF | UART_INTR_PARITY_ERR |
                       UART_INTR_FRAM_ERR | UART_INTR_BRK_DET);
    if (faults != 0U) {
        uart_ll_clr_intsts_mask(hardware(), faults);
        return NX_ERROR_OVERFLOW;
    }
    return size == 0U ? NX_ERROR_EMPTY : NX_SUCCESS;
}

/** \brief Retain both pins and controller until detach and reset succeed. */
static nx_result_t stop(void* context) {
    nx_esp_uart_t* state = context;
    if (!nx_esp_task()) {
        return NX_ERROR_CONTEXT;
    }
    if (!state->owned) {
        return NX_SUCCESS;
    }
    state->ready = false;
    if (state->active != NULL) {
        drain(state, NX_ERROR_CANCELLED, nx_time_now_us());
        return NX_ERROR_BUSY;
    }
    /* NO_CHANGE keeps the old route in IDF 6. Disconnect this signal
     * explicitly before handing either pin back. */
    esp_rom_gpio_connect_in_signal(
        GPIO_MATRIX_CONST_ONE_INPUT,
        UART_PERIPH_SIGNAL(UART_NUM_1, SOC_UART_PERIPH_SIGNAL_RX), false);
    if (gpio_reset_pin(state->tx) != ESP_OK ||
        gpio_reset_pin(state->rx) != ESP_OK) {
        return NX_ERROR_IO;
    }
    nx_esp_pins_release(nx_esp_pin_bit(state->tx) | nx_esp_pin_bit(state->rx));
    s_uart_owned = false;
    state->owned = false;
    return NX_SUCCESS;
}

static const nx_uart_ops_t s_uart = {
    .submit = submit,
    .start_admitted = admitted,
    .cancel = cancel,
    .service = service,
    .read_bytes = read_bytes,
    .stop = stop,
};

/** \brief IDF configures clock and routes. No interrupt driver is installed. */
nx_result_t nx_esp_uart_init(nx_esp_uart_t* state, int port, int tx, int rx,
                             int baud) {
    if (state == NULL || port != UART_NUM_1 || tx == rx ||
        !nx_esp_pin_valid(tx, true) || !nx_esp_pin_valid(rx, false) ||
        baud < 9600 || baud > 115200) {
        return NX_ERROR_INVALID;
    }
    if (!nx_esp_task()) {
        return NX_ERROR_CONTEXT;
    }
    if (port == CONFIG_ESP_CONSOLE_UART_NUM) {
        return NX_ERROR_PERMISSION;
    }
    if (s_uart_owned || state->owned || uart_is_driver_installed(UART_NUM_1) ||
        !nx_esp_pins_claim(nx_esp_pin_bit(tx) | nx_esp_pin_bit(rx))) {
        return NX_ERROR_BUSY;
    }
    s_uart_owned = true;
    *state = (nx_esp_uart_t){
        .port = {&s_uart, state}, .tx = tx, .rx = rx, .owned = true};
    const uart_config_t config = {
        .baud_rate = baud,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    if (uart_param_config(UART_NUM_1, &config) != ESP_OK) {
        (void)stop(state);
        return NX_ERROR_IO;
    }
    uart_ll_disable_intr_mask(hardware(), UART_LL_INTR_MASK);
    uart_ll_clr_intsts_mask(hardware(), UART_LL_INTR_MASK);
    const gpio_config_t tx_pin = {.pin_bit_mask = nx_esp_pin_bit(tx),
                                  .mode = GPIO_MODE_OUTPUT};
    const gpio_config_t rx_pin = {.pin_bit_mask = nx_esp_pin_bit(rx),
                                  .mode = GPIO_MODE_INPUT};
    if (gpio_set_level(tx, 1U) != ESP_OK || gpio_config(&tx_pin) != ESP_OK ||
        gpio_config(&rx_pin) != ESP_OK) {
        (void)stop(state);
        return NX_ERROR_IO;
    }
    esp_rom_gpio_connect_out_signal(
        (uint32_t)tx, UART_PERIPH_SIGNAL(UART_NUM_1, SOC_UART_PERIPH_SIGNAL_TX),
        false, false);
    esp_rom_gpio_connect_in_signal(
        (uint32_t)rx, UART_PERIPH_SIGNAL(UART_NUM_1, SOC_UART_PERIPH_SIGNAL_RX),
        false);
    state->ready = true;
    return NX_SUCCESS;
}
