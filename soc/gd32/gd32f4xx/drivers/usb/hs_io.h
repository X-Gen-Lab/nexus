/**
 * \file hs_io.h
 * \brief GD32F470 USBFS/USBHS shared pad, wake and clock receipts
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32_USBHS_IO_H
#define NX_GD32_USBHS_IO_H
#include "hs_device.h"
nx_result_t nx_gd32_otg_pins_claim(nx_gd32_usbhs_owner_t*);
nx_result_t nx_gd32_otg_pins_release(nx_gd32_usbhs_owner_t*);
bool nx_gd32_otg_pins_live(const nx_gd32_usbhs_owner_t*);
bool nx_gd32_otg_clock_ok(uint8_t core);
bool nx_gd32_otg_gates(uint8_t core);
bool nx_gd32_otg_wake_used(uint8_t core);
bool nx_gd32_otg_irq_used(uint8_t core);
#endif
