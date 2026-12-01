/**
 * \file            main.c
 * \brief           GD32403Z-EVAL public API and lifecycle consumer
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/crc.h"
#include "nexus/io/gpio.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    if (nx_platform_start().primary != NX_SUCCESS) {
        return 1;
    }
    nx_result_t result = NX_SUCCESS;
#ifdef NX_GPIO_REF_STATUS
    result =
        nx_gpio_port_write(nx_factory_gpio_ref(NX_GPIO_REF_STATUS), 1U, 0U);
#endif
#ifdef NX_CRC_REF_CHECKSUM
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
#endif
    return nx_platform_stop() == NX_SUCCESS && result == NX_SUCCESS ? 0 : 2;
}
