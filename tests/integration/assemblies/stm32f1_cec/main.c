/**
 * \file            main.c
 * \brief           F100RB PB8 CEC exchange through the public factory.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/core/time.h"
#include "nexus/io/cec.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

int main(void) {
    const nx_cec_port_t* cec = nx_factory_cec_ref(NX_CEC_REF_HDMI);
    if (cec == NULL || nx_factory_cec_ref(NX_CEC_REF_COUNT) != NULL)
        return 1;
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    nx_time_us_t deadline;
    nx_result_t result =
        nx_deadline_finite_after(nx_time_now_us(), 500000U, &deadline);
    if (result == NX_SUCCESS)
        result = nx_cec_port_send(cec, 0U, NULL, 0U);
    if (result == NX_SUCCESS) {
        do {
            result = nx_cec_port_transmit_status(cec);
        } while (result == NX_ERROR_BUSY &&
                 !nx_deadline_expired(deadline, nx_time_now_us()));
        uint8_t receive[NX_CEC_FRAME_BYTES];
        size_t bytes;
        (void)nx_cec_port_receive(cec, receive, sizeof(receive), &bytes);
    }
    return nx_platform_stop() == NX_SUCCESS &&
                   (result == NX_SUCCESS || result == NX_ERROR_NACK)
               ? 0
               : 3;
}
