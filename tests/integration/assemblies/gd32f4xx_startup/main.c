/**
 * \file            main.c
 * \brief           Production GD32F470 static factory consumer
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/chip.h"
#include "nexus/io/crc.h"
#include "nexus/io/gpio.h"
#include "nexus/io/uart.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

/** \brief Exercise static identity and lifecycle without product policy. */
int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    nx_result_t result = NX_SUCCESS;
#ifdef NX_GPIO_REF_STATUS
    const nx_gpio_port_t* gpio = nx_factory_gpio_ref(NX_GPIO_REF_STATUS);
    uint32_t observed = 0U;
    result = nx_gpio_port_read(gpio, &observed);
#endif
#ifdef NX_UART_REF_CONSOLE
    nx_uart_tx_binding_t uart =
        nx_factory_uart_tx_binding_ref(NX_UART_REF_CONSOLE);
    if (uart.transport == NULL || uart.validate == NULL)
        return 2;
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
    if (signature != 0xae24e09dU)
        return 4;
#endif
    nx_result_t stopped = nx_platform_stop();
    return result == NX_SUCCESS && stopped == NX_SUCCESS ? 0 : 5;
}
