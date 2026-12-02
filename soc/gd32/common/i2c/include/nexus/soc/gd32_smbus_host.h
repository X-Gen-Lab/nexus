/**
 * \file gd32_smbus_host.h
 * \brief Sample the selected I2C0 host alert on the owned PB5 route
 * \author Nexus Team
 */
#ifndef NEXUS_GD32_SMBUS_HOST_H
#define NEXUS_GD32_SMBUS_HOST_H
#include "nexus/io/i2c.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief Sample active-low PB5 or a latched host alert with IRQs disabled.
 * An asserted line remains observable. A latched alert observed after the
 * line rises is acknowledged. BUSY means the flag persisted or relatched.
 * Failed calls preserve the output; other status flags remain pending. The host
 * may issue an explicit Alert Response Address transaction while PB5 is low.
 */
nx_result_t nx_gd32_smbus_alert(const nx_i2c_port_t* host, bool* asserted);
#ifdef __cplusplus
}
#endif
#endif
