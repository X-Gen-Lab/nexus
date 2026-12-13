/**
 * \file            peripherals.h
 * \brief           ESP-IDF exclusive static bindings and teardown receipts.
 * \author          Nexus Team
 */
#ifndef NEXUS_ESP_PERIPHERALS_H
#define NEXUS_ESP_PERIPHERALS_H
#include "nexus/io/exti.h"
#include "nexus/io/i2c.h"
#include "nexus/io/spi.h"
#include "nexus/io/timer.h"
#include "nexus/io/watchdog.h"
#ifdef __cplusplus
extern "C" {
#endif
/**
 * \note One pinned task owns setup, execution and teardown. Use only
 *       zero-initialized, stable, noncopyable state in internal RAM.
 *       IDF may allocate during setup. After a failed acquisition, if
 *       owned remains set, retry stop before reusing any state or route.
 *       Callers must join consumers before stop and never reclaim a live
 *       receipt. See the provider README for exclusive SDK resources.
 */
/** \brief Static I2C binding with private lifecycle state. */
typedef struct {
    nx_i2c_port_t port;
    nx_i2c_endpoint_t endpoint;
    bool owned;
    void* bus;
    void* device;
    uint64_t pins;
    bool ready;
} nx_esp_i2c_t;

/**
 * \brief Acquire the selected I2C instance.
 * \param[in,out] state: Caller-owned receipt.
 * \param[in] sda: Board-approved GPIO number.
 * \param[in] scl: Board-approved GPIO number.
 * \param[in] address: Seven-bit device address.
 * \return SUCCESS or an explicit context, argument or provider error.
 */
nx_result_t nx_esp_i2c_init(nx_esp_i2c_t* state, int sda, int scl, int address);
/**
 * \brief Release the quiesced I2C instance.
 * \param[in,out] state: Caller-owned receipt.
 * \return SUCCESS or an explicit context, argument or provider error.
 */
nx_result_t nx_esp_i2c_stop(nx_esp_i2c_t* state);
/** \brief Static SPI binding with private lifecycle state. */
typedef struct {
    nx_spi_port_t port;
    nx_spi_endpoint_t endpoint;
    bool owned;
    void* device;
    uint64_t pins;
    bool bus;
    bool acquired;
    bool pending;
    bool ready;
} nx_esp_spi_t;

/**
 * \brief Acquire the selected SPI instance.
 * \param[in,out] state: Caller-owned receipt.
 * \param[in] sclk: Board-approved GPIO number.
 * \param[in] mosi: Board-approved GPIO number.
 * \param[in] miso: Board-approved GPIO number.
 * \param[in] cs: Board-approved GPIO number.
 * \return SUCCESS or an explicit context, argument or provider error.
 */
nx_result_t nx_esp_spi_init(nx_esp_spi_t* state, int sclk, int mosi, int miso,
                            int cs);
/**
 * \brief Release the quiesced SPI instance.
 * \param[in,out] state: Caller-owned receipt.
 * \return SUCCESS or an explicit context, argument or provider error.
 */
nx_result_t nx_esp_spi_stop(nx_esp_spi_t* state);
/** \brief Static PWM binding with private lifecycle state. */
typedef struct {
    nx_pwm_port_t port;
    bool owned;
    int pin;
    nx_pwm_state_t value;
    bool timer;
    bool channel;
    bool ready;
} nx_esp_pwm_t;

/**
 * \brief Acquire the selected PWM instance.
 * \param[in,out] state: Caller-owned receipt.
 * \param[in] pin: Board-approved GPIO number.
 * \return SUCCESS or an explicit context, argument or provider error.
 */
nx_result_t nx_esp_pwm_init(nx_esp_pwm_t* state, int pin);
/**
 * \brief Release the quiesced PWM instance.
 * \param[in,out] state: Caller-owned receipt.
 * \return SUCCESS or an explicit context, argument or provider error.
 */
nx_result_t nx_esp_pwm_stop(nx_esp_pwm_t* state);
/** \brief Static TIMER binding with private lifecycle state. */
typedef struct {

    bool owned;
    void* handle;
    bool enabled;
    bool running;
    bool ready;
} nx_esp_timer_t;

/**
 * \brief Acquire the selected TIMER instance.
 * \param[in,out] state: Caller-owned receipt.
 * \return SUCCESS or an explicit context, argument or provider error.
 */
nx_result_t nx_esp_timer_init(nx_esp_timer_t* state);
/**
 * \brief Release the quiesced TIMER instance.
 * \param[in,out] state: Caller-owned receipt.
 * \return SUCCESS or an explicit context, argument or provider error.
 */
nx_result_t nx_esp_timer_stop(nx_esp_timer_t* state);
/**
 * \brief Sample the 1 MHz GPTimer counter.
 * \param[in] state: Live binding.
 * \param[out] ticks: Raw counter, unchanged on failure.
 * \return SUCCESS or INVALID, CONTEXT, STATE or IO.
 */
nx_result_t nx_esp_timer_read(const nx_esp_timer_t* state, uint64_t* ticks);
/** \brief Static WATCHDOG binding with private lifecycle state. */
typedef struct {
    nx_watchdog_port_t port;
    bool owned;
    void* user;
    bool ready;
} nx_esp_watchdog_t;

/**
 * \brief Acquire the selected WATCHDOG instance.
 * \param[in,out] state: Caller-owned receipt.
 * \return SUCCESS or an explicit context, argument or provider error.
 */
nx_result_t nx_esp_watchdog_init(nx_esp_watchdog_t* state);
/**
 * \brief Release the quiesced WATCHDOG instance.
 * \param[in,out] state: Caller-owned receipt.
 * \return SUCCESS or an explicit context, argument or provider error.
 */
nx_result_t nx_esp_watchdog_stop(nx_esp_watchdog_t* state);
/** \brief Static EXTI binding with private lifecycle state. */
typedef struct {
    nx_exti_port_t port;
    bool owned;
    int pin;
    int cpu;
    bool installed;
    bool attached;
    bool ready;
    nx_exti_event_t queue[8];
    size_t first;
    size_t used;
    nx_time_us_t loss_time;
    bool lost;
} nx_esp_exti_t;

/**
 * \brief Acquire the selected EXTI instance.
 * \param[in,out] state: Caller-owned receipt.
 * \param[in] pin: Board-approved GPIO number.
 * \return SUCCESS or an explicit context, argument or provider error.
 */
nx_result_t nx_esp_exti_init(nx_esp_exti_t* state, int pin);
/**
 * \brief Release the quiesced EXTI instance.
 * \param[in,out] state: Caller-owned receipt.
 * \return SUCCESS or an explicit context, argument or provider error.
 */
nx_result_t nx_esp_exti_stop(nx_esp_exti_t* state);
#ifdef __cplusplus
}
#endif
#endif
