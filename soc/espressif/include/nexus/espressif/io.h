/**
 * \file            io.h
 * \brief           Static ESP-IDF pin and UART1 bindings.
 * \author          Nexus Team
 */
#ifndef NEXUS_ESPRESSIF_IO_H
#define NEXUS_ESPRESSIF_IO_H
#include "nexus/io/gpio.h"
#include "nexus/io/uart.h"
#ifdef __cplusplus
extern "C" {
#endif

/** \brief Zero-initialized, noncopyable pin state. Use only port after init. */
typedef struct {
    nx_gpio_port_t port;
    int pin;
    bool output;
    bool high;
    bool ready;
    bool owned;
} nx_esp_gpio_t;

/** \brief Zero-initialized, noncopyable UART1 state. Use port after init. */
typedef struct {
    nx_uart_port_t port;
    nx_uart_tx_request_t* active;
    nx_time_us_t drain_deadline;
    nx_result_t terminal;
    size_t sent;
    int tx;
    int rx;
    bool ready;
    bool owned;
} nx_esp_uart_t;

/**
 * \brief           Configure a single-pin port with logical mask 1.
 * \param[in,out]   state: Stable storage for this binding.
 * \param[in]       pin: Board-authorized physical GPIO number.
 * \param[in]       output: Enable drive in addition to sampling.
 * \param[in]       initial_high: Preload output latch before enabling drive.
 * \return          SUCCESS, INVALID, BUSY, CONTEXT or IO.
 * \note            One task serializes all pin/UART init and stop. After IO
 *                  retry stop until successful before reusing state or pins.
 */
nx_result_t nx_esp_gpio_init(nx_esp_gpio_t* state, int pin, bool output,
                             bool initial_high);

/**
 * \brief           Disconnect a quiesced pin. Idempotent on idle state.
 * \param[in,out]   state: Original stable storage with all users joined.
 * \return          SUCCESS, INVALID, CONTEXT or IO with ownership retained.
 */
nx_result_t nx_esp_gpio_stop(nx_esp_gpio_t* state);

/**
 * \brief           Configure exclusive UART1 for polled 8N1 FIFO service.
 * \param[in,out]   state: Stable storage for this binding.
 * \param[in]       port: UART number 1, separate from console and SDK users.
 * \param[in]       tx: Board-authorized output.
 * \param[in]       rx: Distinct board-authorized input.
 * \param[in]       baud: Bits per second in [9600, 115200].
 * \return          SUCCESS, INVALID, BUSY, CONTEXT, PERMISSION or IO.
 * \note            Same lifecycle owner as GPIO. On IO retry port stop.
 *                  Single task services TX and reads RX before FIFO fills.
 *                  Keep peer quiet during setup. No sleep or clock changes.
 */
nx_result_t nx_esp_uart_init(nx_esp_uart_t* state, int port, int tx, int rx,
                             int baud);
#ifdef __cplusplus
}
#endif
#endif
