/**
 * \file            main.c
 * \brief           Public factory and I2C0 target lifecycle firmware fixture
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static nx_i2c_target_request_t s_request;
#if defined(TX_FIXTURE)
static const uint8_t s_transmit[] = {0x12U, 0xA6U};
#else
static uint8_t s_receive[2];
#endif

int main(void) {
    const nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_i2c_target_port_t* const port =
        nx_factory_i2c_target_ref(NX_I2C_TARGET_REF_BUS);
    if (!port)
        return 2;
    nx_request_initialize(&s_request.base);
    const nx_time_us_t deadline = nx_time_now_us() + 10000U;
#if defined(TX_FIXTURE)
    const nx_result_t prepared = nx_i2c_target_prepare(
        port, &s_request, NULL, 0U, s_transmit, sizeof(s_transmit),
        NX_I2C_TARGET_TRANSMIT, deadline);
#else
    const nx_result_t prepared =
        nx_i2c_target_prepare(port, &s_request, s_receive, sizeof(s_receive),
                              NULL, 0U, NX_I2C_TARGET_RECEIVE, deadline);
#endif
    if (prepared != NX_SUCCESS ||
        nx_i2c_target_submit(port, &s_request) != NX_SUCCESS)
        return 3;
    if (nx_i2c_target_cancel(port, &s_request) != NX_SUCCESS)
        return 4;
    nx_i2c_target_service(port);
    if (nx_request_state(&s_request.base) != NX_REQUEST_SETTLED ||
        nx_i2c_target_recover(port) != NX_SUCCESS)
        return 5;
    return nx_platform_stop() == NX_SUCCESS ? 0 : 6;
}
