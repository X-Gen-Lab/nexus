/**
 * \file            main.c
 * \brief           Production GD32F470 static factory consumer
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/adc.h"
#include "nexus/io/can.h"
#include "nexus/io/chip.h"
#include "nexus/io/chip_silicon.h"
#include "nexus/io/crc.h"
#include "nexus/io/current_ref.h"
#include "nexus/io/dac.h"
#include "nexus/io/entropy.h"
#include "nexus/io/flash.h"
#include "nexus/io/gpio.h"
#include "nexus/io/i2c.h"
#include "nexus/io/rtc.h"
#include "nexus/io/spi.h"
#include "nexus/io/timer.h"
#include "nexus/io/uart.h"
#include "nexus/io/uart_wire.h"
#include "nexus/io/watchdog.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

#ifdef NX_ENTROPY_REF_RANDOM
static nx_time_us_t entropy_clock(void* context) {
    (void)context;
    return nx_time_now_us();
}
#endif

#if defined(NX_UART_REF_DMA_CONSOLE) || defined(NX_UART_REF_LIN)
/** \brief Retain both static borrows through hardware completion or quarantine.
 */
static nx_result_t send_signature(void) {
    static nx_uart_tx_request_t request;
#ifdef NX_UART_REF_LIN
    nx_uart_tx_binding_t channel =
        nx_factory_uart_tx_binding_ref(NX_UART_REF_LIN);
#else
    static const uint8_t bytes[] = {0x47U, 0x44U, 0x33U, 0x32U};
    nx_uart_tx_binding_t channel =
        nx_factory_uart_tx_binding_ref(NX_UART_REF_DMA_CONSOLE);
#endif
    nx_time_us_t deadline;
    nx_result_t result =
        nx_deadline_finite_after(nx_time_now_us(), 10000U, &deadline);
    if (result == NX_SUCCESS) {
#ifdef NX_UART_REF_LIN
        result = nx_uart_lin_break_prepare(&request, deadline);
#else
        result = nx_uart_tx_prepare(&request, bytes, sizeof(bytes), deadline);
#endif
    }
    if (result == NX_SUCCESS)
        result = channel.validate(channel.transport->context, &request);
    if (result == NX_SUCCESS)
        result = nx_uart_port_submit(channel.transport, &request);
    if (result != NX_SUCCESS)
        return result;
    nx_request_state_t phase;
    do {
        nx_uart_port_service(channel.transport);
        phase = nx_request_state(&request.base);
    } while (phase != NX_REQUEST_SETTLED && phase != NX_REQUEST_QUARANTINED);
    return phase == NX_REQUEST_SETTLED ? request.base.result : NX_ERROR_IO;
}
#endif

/** \brief Exercise each selected port and report the first failure. */
static int exercise_ports(void) {
    nx_result_t result = NX_SUCCESS;
#ifdef NX_CURRENT_REF_REF_BIAS
    const nx_current_ref_port_t* bias =
        nx_factory_current_ref_ref(NX_CURRENT_REF_REF_BIAS);
    nx_current_ref_setting_t setting;
    result = nx_current_ref_port_setting(bias, &setting);
    if (result != NX_SUCCESS || setting.setpoint_ua != 0)
        return 5;
#endif
#ifdef NX_DAC_REF_ANALOG
    const nx_dac_port_t* dac = nx_factory_dac_ref(NX_DAC_REF_ANALOG);
    nx_dac_info_t dac_info;
    result = nx_dac_port_info(dac, &dac_info);
    if (result != NX_SUCCESS || dac_info.channel_mask == 0U)
        return 5;
#endif
#ifdef NX_ADC_REF_SENSOR
    const nx_adc_port_t* adc = nx_factory_adc_ref(NX_ADC_REF_SENSOR);
    uint16_t sample;
    size_t count;
    result = nx_adc_port_sample(
        adc, &sample, 1U, nx_deadline_after(nx_time_now_us(), 1000U), &count);
    if (result != NX_SUCCESS || count != 1U || sample > 4095U)
        return 5;
#endif
#ifdef NX_PWM_REF_PULSE
    const nx_pwm_port_t* pwm = nx_factory_pwm_ref(NX_PWM_REF_PULSE);
    nx_pwm_state_t pwm_state;
    result = nx_pwm_port_start(pwm);
    if (result != NX_SUCCESS)
        return 5;
    result = nx_pwm_port_state(pwm, &pwm_state);
    const nx_result_t parked = nx_pwm_port_stop(pwm);
    if (result != NX_SUCCESS || parked != NX_SUCCESS || !pwm_state.running ||
        pwm_state.tick_hz != 1000000U)
        return 5;
#endif
#ifdef NX_FLASH_REF_INSPECTION
    const nx_flash_port_t* physical =
        nx_factory_flash_ref(NX_FLASH_REF_INSPECTION);
    const nx_flash_maintenance_port_t* inspection =
        nx_factory_flash_maintenance_ref(NX_FLASH_REF_INSPECTION);
    nx_flash_maintenance_snapshot_t options;
    uint8_t last_otp_byte;
    if (!nx_flash_port_geometry(physical) ||
        nx_flash_maintenance_snapshot(inspection, &options) != NX_SUCCESS ||
        options.otp_bytes != 512U ||
        nx_flash_maintenance_otp_read(inspection, options.otp_bytes - 1U,
                                      &last_otp_byte, 1U) != NX_SUCCESS)
        return 5;
#endif
#ifdef NX_FLASH_REF_PHYSICAL
    const nx_flash_port_t* flash = nx_factory_flash_ref(NX_FLASH_REF_PHYSICAL);
    const nx_flash_geometry_t* physical = nx_flash_port_geometry(flash);
    uint8_t vectors[4];
    if (!physical ||
        nx_flash_port_read(flash, 0U, vectors, sizeof(vectors)) != NX_SUCCESS)
        return 5;
#endif
#ifdef NX_GPIO_REF_SENSE
    uint32_t value;
    result = nx_gpio_port_read(nx_factory_gpio_ref(NX_GPIO_REF_SENSE), &value);
    if (result != NX_SUCCESS)
        return 5;
#endif
#ifdef NX_GPIO_REF_STATUS
    const nx_gpio_port_t* gpio = nx_factory_gpio_ref(NX_GPIO_REF_STATUS);
    uint32_t observed = 0U;
    result = nx_gpio_port_read(gpio, &observed);
    if (result != NX_SUCCESS)
        return 5;
#endif
#ifdef NX_UART_REF_CONSOLE
    nx_uart_tx_binding_t uart =
        nx_factory_uart_tx_binding_ref(NX_UART_REF_CONSOLE);
    if (uart.transport == NULL || uart.validate == NULL)
        return 2;
#endif
#if defined(NX_UART_REF_DMA_CONSOLE) || defined(NX_UART_REF_LIN)
    result = send_signature();
    if (result != NX_SUCCESS)
        return 5;
#endif
#if defined(NX_CRC_REF_SIGNATURE) || defined(NX_CRC_REF_CHECKSUM)
    nx_silicon_identity_t silicon;
    if (nx_chip_silicon_source.read(nx_chip_silicon_source.context, &silicon) !=
            NX_SUCCESS ||
        silicon.flash_bytes == 0U || silicon.revision_known)
        return 3;
#endif
#ifdef NX_CRC_REF_SIGNATURE
    nx_chip_info_t info;
    uint8_t uid[12];
    size_t bytes = 0U;
    if (nx_chip_info_read(&info) != NX_ERROR_UNSUPPORTED ||
        nx_chip_uid_read(uid, sizeof(uid), &bytes) != NX_SUCCESS ||
        bytes != sizeof(uid))
        return 3;
    const nx_crc_port_t* crc = nx_factory_crc_ref(NX_CRC_REF_SIGNATURE);
    const uint32_t words[] = {0x31323334U, 0x35363738U, 0x39000000U};
    uint32_t signature = 0U;
    nx_time_us_t deadline;
    result = nx_deadline_finite_after(nx_time_now_us(), 1000U, &deadline);
    if (result == NX_SUCCESS)
        result = nx_crc_port_compute(crc, words, 3U, deadline, &signature);
    if (result != NX_SUCCESS || signature != 0xae24e09dU)
        return 4;
#endif
#ifdef NX_SPI_DEVICE_REF_PEER
    const nx_spi_endpoint_t* endpoint =
        nx_factory_spi_device_ref(NX_SPI_DEVICE_REF_PEER);
    const nx_spi_port_t* bus = nx_factory_spi_ref(NX_SPI_REF_BUS);
    uint8_t data = 0x5aU;
    size_t transferred = 0U;
    if (!nx_spi_endpoint_on_port(endpoint, bus))
        return 6;
    result = nx_spi_endpoint_transfer(
        endpoint, &data, &data, 1U, nx_deadline_after(nx_time_now_us(), 1000U),
        &transferred);
    if (result != NX_SUCCESS || transferred != 1U)
        return 7;
#endif
#ifdef NX_I2C_DEVICE_REF_SENSOR
    const nx_i2c_endpoint_t* i2c_endpoint =
        nx_factory_i2c_device_ref(NX_I2C_DEVICE_REF_SENSOR);
    const nx_i2c_port_t* i2c_bus = nx_factory_i2c_ref(NX_I2C_REF_SENSOR_BUS);
    uint8_t command = 0x01U, reply[2];
    size_t i2c_progress = 0U;
    nx_i2c_message_t messages[] = {nx_i2c_message_write(&command, 1U),
                                   nx_i2c_message_read(reply, 2U)};
    if (!nx_i2c_endpoint_on_port(i2c_endpoint, i2c_bus))
        return 8;
    result = nx_i2c_endpoint_transaction(
        i2c_endpoint, messages, 2U, nx_deadline_after(nx_time_now_us(), 3000U),
        &i2c_progress);
    if (result != NX_SUCCESS || i2c_progress != 3U)
        return 9;
#endif
#ifdef NX_RTC_REF_CALENDAR
    nx_rtc_snapshot_t snapshot;
    result =
        nx_rtc_port_read(nx_factory_rtc_ref(NX_RTC_REF_CALENDAR), &snapshot);
    if (result != NX_SUCCESS)
        return 5;
#endif
#ifdef NX_WATCHDOG_REF_SUPERVISOR
    const nx_watchdog_port_t* watchdog =
        nx_factory_watchdog_ref(NX_WATCHDOG_REF_SUPERVISOR);
    nx_watchdog_state_t observation;
    result = nx_watchdog_port_state(watchdog, &observation);
    if (result != NX_SUCCESS)
        return 5;
#endif
#ifdef NX_ENTROPY_REF_RANDOM
    const nx_clock_t clock = {.read = entropy_clock};
    uint8_t entropy_word[4];
    result = nx_entropy_fill(nx_factory_entropy_ref(NX_ENTROPY_REF_RANDOM),
                             entropy_word, sizeof(entropy_word), &clock,
                             nx_deadline_after(nx_time_now_us(), 10000U));
    if (result != NX_SUCCESS)
        return 5;
#endif
#ifdef NX_CAN_REF_DIAGNOSTIC
    const nx_can_port_t* can_bus = nx_factory_can_ref(NX_CAN_REF_DIAGNOSTIC);
    nx_can_state_t state;
    result = nx_can_port_state(can_bus, &state);
    if (result != NX_SUCCESS || !state.started || state.bus_off)
        return 7;
#endif
    return result == NX_SUCCESS ? 0 : 5;
}

/** \brief Start all selected owners, exercise their public APIs, then stop. */
int main(void) {
    const uint32_t causes = nx_reset_cause();
    const uint32_t known_causes =
        NX_RESET_POWER_ON | NX_RESET_PIN | NX_RESET_SOFTWARE | NX_RESET_IWDG |
        NX_RESET_WWDG | NX_RESET_LOW_POWER | NX_RESET_BROWNOUT;
    if ((causes & ~known_causes) != 0U)
        return 6;
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const int result = exercise_ports();
    const nx_result_t stopped = nx_platform_stop();
    return result != 0 ? result : (stopped == NX_SUCCESS ? 0 : 5);
}
