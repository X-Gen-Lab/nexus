/**
 * \file            main.c
 * \brief           C11 EEPROM application entry
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-12
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "application.h"
#include "nexus_factory_strong.h"

int main(void) {
    uint8_t page[NX_AT24C02_PAGE_BYTES];
    return read_eeprom(nx_factory_i2c_device_ref(NX_I2C_DEVICE_REF_EEPROM),
                       page);
}
