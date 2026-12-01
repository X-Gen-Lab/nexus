/**
 * \file            main.c
 * \brief           Minimal public GD32 platform and optional GPIO consumer
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#if defined(NX_GD32_MATRIX_GPIO)
#include "nexus/io/gpio.h"
#include "nexus_factory_strong.h"
#endif

#if defined(NX_GD32_MATRIX_BSS_BYTES)
static volatile uint8_t s_matrix_ram[NX_GD32_MATRIX_BSS_BYTES];
#endif
#if defined(NX_GD32_MATRIX_ROM_BYTES)
static const uint8_t s_matrix_rom[NX_GD32_MATRIX_ROM_BYTES] = {1U};
static volatile uint8_t s_matrix_sink;
#endif

/** \brief Retain actual startup, lifecycle and the selected public GPIO face.
 */
int main(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
#if defined(NX_GD32_MATRIX_BSS_BYTES)
    s_matrix_ram[0] = 1U;
    s_matrix_ram[NX_GD32_MATRIX_BSS_BYTES - 1U] = 2U;
#endif
#if defined(NX_GD32_MATRIX_ROM_BYTES)
    const volatile uint8_t* bytes = s_matrix_rom;
    s_matrix_sink = bytes[0];
    s_matrix_sink = bytes[NX_GD32_MATRIX_ROM_BYTES - 1U];
#endif
#if defined(NX_GD32_MATRIX_GPIO)
    const nx_gpio_port_t* gpio = nx_factory_gpio_ref(NX_GPIO_REF_STATUS);
    if (gpio == NULL)
        return 2;
    nx_result_t written = nx_gpio_port_write(gpio, 16U, 0U);
    uint32_t value = 0U;
    nx_result_t observed = nx_gpio_port_read(gpio, &value);
    if (written != NX_SUCCESS || observed != NX_SUCCESS)
        return 3;
#endif
    return nx_platform_stop() == NX_SUCCESS ? 0 : 4;
}
