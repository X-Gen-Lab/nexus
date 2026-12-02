/**
 * \file            main.c
 * \brief           GD32403Z-EVAL public API and lifecycle consumer
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/can.h"
#include "nexus/io/chip_silicon.h"
#include "nexus/io/crc.h"
#include "nexus/io/flash.h"
#include "nexus/io/gpio.h"
#include "nexus/io/i2c.h"
#include "nexus/io/uart.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static nx_result_t exercise_ports(void) {
    nx_result_t result = NX_SUCCESS;
#ifdef NX_GPIO_REF_STATUS
    result =
        nx_gpio_port_write(nx_factory_gpio_ref(NX_GPIO_REF_STATUS), 1U, 0U);
    if (result != NX_SUCCESS)
        return result;
#endif
#ifdef NX_I2C_DEVICE_REF_EEPROM
    /* The first byte sets the EEPROM word pointer; the repeated START reads it.
     */
    const uint8_t word_address = 0;
    uint8_t bytes[2];
    size_t transferred = 0;
    nx_i2c_message_t messages[] = {nx_i2c_message_write(&word_address, 1U),
                                   nx_i2c_message_read(bytes, sizeof(bytes))};
    nx_time_us_t i2c_deadline;
    result = nx_deadline_finite_after(nx_time_now_us(), 3000U, &i2c_deadline);
    if (result != NX_SUCCESS)
        return result;
    const nx_i2c_endpoint_t* eeprom =
        nx_factory_i2c_device_ref(NX_I2C_DEVICE_REF_EEPROM);
    if (!nx_i2c_endpoint_on_port(eeprom, nx_factory_i2c_ref(NX_I2C_REF_BUS)))
        return NX_ERROR_STATE;
    result = nx_i2c_endpoint_transaction(eeprom, messages, 2U, i2c_deadline,
                                         &transferred);
    if (result != NX_SUCCESS || transferred != 3U)
        return result == NX_SUCCESS ? NX_ERROR_IO : result;
#endif
#ifdef NX_CRC_REF_CHECKSUM
    nx_silicon_identity_t silicon;
    if (nx_chip_silicon_source.read(nx_chip_silicon_source.context, &silicon) !=
            NX_SUCCESS ||
        silicon.flash_bytes == 0U || silicon.revision_known)
        return NX_ERROR_IO;
    const uint32_t word = 0U;
    uint32_t signature = 0U;
    nx_time_us_t deadline;
    result = nx_deadline_finite_after(nx_time_now_us(), 1000U, &deadline);
    if (result == NX_SUCCESS) {
        result = nx_crc_port_compute(nx_factory_crc_ref(NX_CRC_REF_CHECKSUM),
                                     &word, 1U, deadline, &signature);
    }
    if (result == NX_SUCCESS && signature != UINT32_C(0xc704dd7b)) {
        result = NX_ERROR_IO;
    }
    if (result != NX_SUCCESS)
        return result;
#endif
#ifdef NX_FLASH_REF_PHYSICAL
    const nx_flash_port_t* flash = nx_factory_flash_ref(NX_FLASH_REF_PHYSICAL);
    uint8_t first;
    if (nx_flash_port_geometry(flash) == NULL)
        return NX_ERROR_STATE;
    result = nx_flash_port_read(flash, 0U, &first, sizeof(first));
    if (result != NX_SUCCESS)
        return result;
#endif
#ifdef NX_UART_REF_CONSOLE
    nx_uart_tx_binding_t console =
        nx_factory_uart_tx_binding_ref(NX_UART_REF_CONSOLE);
    nx_uart_rx_event_t event;
    size_t received = 0U;
    result = nx_uart_port_read_events(console.transport, &event, 1U, &received);
    if (result == NX_ERROR_EMPTY)
        result = NX_SUCCESS;
#endif
#ifdef NX_CAN_REF_DIAGNOSTIC
    nx_can_state_t can_state;
    result = nx_can_port_state(nx_factory_can_ref(NX_CAN_REF_DIAGNOSTIC),
                               &can_state);
    if (result == NX_SUCCESS && (!can_state.started || can_state.bus_off))
        return NX_ERROR_STATE;
#endif
    return result;
}

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_result_t result = exercise_ports();
    return nx_platform_stop() == NX_SUCCESS && result == NX_SUCCESS ? 0 : 2;
}
