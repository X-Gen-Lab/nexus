/**
 * \file host.c
 * \brief Poll an explicit external SMBus peer for one command and its PEC
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "nexus/soc/gd32_smbus_host.h"
#include "nexus_bindings.h"
#include "nexus_smbus_factory.h"
int main(void) {
    nx_platform_start_result_t start = nx_platform_start();
    if (start.primary != NX_SUCCESS || start.cleanup != NX_SUCCESS)
        return 1;
    const nx_smbus_binding_t* binding =
        nx_factory_smbus_binding_ref(NX_I2C_DEVICE_REF_SENSOR);
    nx_result_t rc = NX_ERROR_STATE;
    bool alert = false;
    uint8_t command = 0x32U, response[3];
    nx_smbus_pec_state_t integrity = NX_SMBUS_PEC_NOT_CHECKED;
    if (binding && binding->address == 0x52U &&
        binding->controller == nx_factory_i2c_ref(NX_I2C_REF_SENSOR_BUS)) {
        rc = nx_gd32_smbus_alert(binding->controller, &alert);
        nx_time_us_t deadline;
        if (rc == NX_SUCCESS)
            rc = nx_deadline_finite_after(nx_time_now_us(), 50000U, &deadline);
        if (rc == NX_SUCCESS)
            rc = nx_smbus_transaction(
                binding, (nx_smbus_tx_t){&command, 1, NULL},
                (nx_smbus_rx_t){response, 2, sizeof(response)}, deadline,
                &integrity);
    }
    nx_result_t stop = nx_platform_stop();
    return rc == NX_SUCCESS && integrity == NX_SMBUS_PEC_VALID &&
                   stop == NX_SUCCESS
               ? 0
               : 2;
}
