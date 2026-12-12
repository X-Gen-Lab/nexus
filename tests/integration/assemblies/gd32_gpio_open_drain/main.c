/**
 * \file            main.c
 * \brief           Use the typed PE2 open-drain fixture.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_gpio_port_t* const gpio = nx_factory_gpio_ref(NX_GPIO_REF_LINE);
    const uint32_t line = UINT32_C(1) << 2U;
    uint32_t level;
    if (!gpio || nx_gpio_port_write(gpio, 0U, line) != NX_SUCCESS ||
        nx_gpio_port_write(gpio, line, 0U) != NX_SUCCESS ||
        nx_gpio_port_read(gpio, &level) != NX_SUCCESS)
        return 2;
    return nx_platform_stop() == NX_SUCCESS ? 0 : 3;
}
