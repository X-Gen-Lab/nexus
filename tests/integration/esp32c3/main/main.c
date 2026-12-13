/**
 * \file            main.c
 * \brief           Link a scalar Nexus consumer against the IDF clock port.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "nexus/algorithms/crc.h"
#include "nexus/core/time.h"

_Static_assert(CONFIG_IDF_TARGET_ESP32C3 == 1, "ESP32-C3");
_Static_assert(__riscv_xlen == 32, "RV32");
_Static_assert(sizeof(nx_result_t) == 4 && _Alignof(nx_result_t) == 4,
               "ILP32 result");
_Static_assert(sizeof(nx_crc_model_t) == 16 && _Alignof(nx_crc_model_t) == 4,
               "ILP32 CRC model");
_Static_assert(sizeof(nx_clock_t) == 8 && _Alignof(nx_clock_t) == 4,
               "ILP32 clock port");
_Static_assert(configTICK_RATE_HZ == CONFIG_FREERTOS_HZ, "IDF tick ownership");

static volatile uint32_t checksum;

static nx_time_us_t read_time(void* context) {
    (void)context;
    return (nx_time_us_t)esp_timer_get_time();
}

/** \brief Consume a single timestamp. IDF supplies the main task. */
void app_main(void) {
    const nx_clock_t clock = {read_time, NULL};
    const nx_time_us_t sample = clock.read(clock.context);
    uint32_t state = nx_crc32_iso_hdlc.initial;
    uint32_t value;
    if (nx_crc_update(&nx_crc32_iso_hdlc, &sample, sizeof(sample), &state) ==
            NX_SUCCESS &&
        nx_crc_finish(&nx_crc32_iso_hdlc, state, &value) == NX_SUCCESS) {
        checksum = value;
    }
}
