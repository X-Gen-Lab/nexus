/**
 * \file            main.c
 * \brief           Read PA0 and drive the independent PA1 output on F403
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/gpio.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    uint32_t value = 0U;
    const nx_gpio_port_t* input = nx_factory_gpio_ref(NX_GPIO_REF_SENSE);
    const nx_gpio_port_t* output = nx_factory_gpio_ref(NX_GPIO_REF_INDICATOR);
    if (!input || !output || nx_gpio_port_read(input, &value) != NX_SUCCESS)
        return 2;
    const uint32_t high = (value & (1U << 0U)) ? 1U << 1U : 0U;
    if (nx_gpio_port_write(output, high, (1U << 1U) & ~high) != NX_SUCCESS)
        return 3;
    return nx_platform_stop() == NX_SUCCESS ? 0 : 4;
}
