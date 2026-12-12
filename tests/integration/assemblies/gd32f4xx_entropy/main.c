/**
 * \file            main.c
 * \brief           Read entropy through the assembled factory port
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/entropy.h"
#include "nexus/soc/gd32_trng_recovery.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

/** \brief Use the assembly's monotonic microsecond clock. */
static nx_time_us_t read_clock(void* context) {
    (void)context;
    return nx_time_now_us();
}

/** \brief A failed or timed-out fill erases the complete caller buffer. */
int main(void) {
    nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_clock_t clock = {.read = read_clock};
    uint8_t bytes[4];
    nx_time_us_t end;
    nx_result_t result =
        nx_deadline_finite_after(nx_time_now_us(), 10000U, &end);
    const nx_entropy_port_t* source =
        nx_factory_entropy_ref(NX_ENTROPY_REF_RANDOM);
    if (result == NX_SUCCESS)
        result = nx_entropy_fill(source, bytes, sizeof(bytes), &clock, end);
    if (result == NX_ERROR_IO && nx_gd32_trng_recover(source) == NX_SUCCESS)
        result = nx_entropy_fill(source, bytes, sizeof(bytes), &clock, end);
    nx_result_t stopped = nx_platform_stop();
    return result == NX_SUCCESS && stopped == NX_SUCCESS ? 0 : 2;
}
