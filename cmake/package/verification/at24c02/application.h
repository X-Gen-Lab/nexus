/**
 * \file            application.h
 * \brief           One synchronous, read-only AT24C02 application
 * \author          Nexus Team
 */
#ifndef EEPROM_APPLICATION_H
#define EEPROM_APPLICATION_H

#include "nexus/components/at24c02.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * \brief Read page zero through an explicitly bound 0x50 endpoint.
 * \param[in] endpoint Static polling face, live through platform shutdown.
 * \param[out] page Caller-owned page, usable only on success.
 * \return Zero after a settled read and shutdown, nonzero on any failure.
 * \note One executor owns startup, the finite deadline and shutdown.
 */
int read_eeprom(const nx_i2c_endpoint_t* endpoint,
                uint8_t page[NX_AT24C02_PAGE_BYTES]);

#ifdef __cplusplus
}
#endif
#endif
