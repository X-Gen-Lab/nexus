/**
 * \file            main.cpp
 * \brief           C++17 EEPROM application entry through the C ABI
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-12
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "application.h"
#include "nexus_factory_strong.h"
#include <array>

int main() {
    std::array<uint8_t, NX_AT24C02_PAGE_BYTES> page{};
    const auto* device = nx_factory_i2c_device_ref(NX_I2C_DEVICE_REF_EEPROM);
    return read_eeprom(device, page.data());
}
