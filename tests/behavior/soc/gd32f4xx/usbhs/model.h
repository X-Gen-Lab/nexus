/**
 * \file model.h
 * \brief USBHS model of independent wake IRQ and EN/ULPI gate loss
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32_USBHS_TEST_H
#define NX_GD32_USBHS_TEST_H
#include "../usbfs/model.h"
#ifdef __cplusplus
extern "C" {
#endif
extern bool gd_wake_enabled, gd_wake_pending, gd_wake_active;
uint32_t nx_gd_usbhs_test_read(uintptr_t base, uint32_t offset);
void nx_gd_usbhs_test_write(uintptr_t base, uint32_t offset, uint32_t value);
#ifdef __cplusplus
}
#endif
#undef NX_USB_READ
#undef NX_USB_WRITE
#define NX_USB_READ(b, o)     nx_gd_usbhs_test_read((b), (o))
#define NX_USB_WRITE(b, o, v) nx_gd_usbhs_test_write((b), (o), (v))
#undef NVIC_GetEnableIRQ
#undef NVIC_GetPendingIRQ
#undef NVIC_GetActive
#define NVIC_GetEnableIRQ(i)                                                   \
    ((i) == USBHS_WKUP_IRQn                                                    \
         ? gd_wake_enabled                                                     \
         : ((i) == USBHS_IRQn && gd_usb_model.hardware.irq_enabled))
#define NVIC_GetPendingIRQ(i)                                                  \
    ((i) == USBHS_WKUP_IRQn ? gd_wake_pending : gd_usb_foreign_irq)
#define NVIC_GetActive(i)                                                      \
    ((i) == USBHS_WKUP_IRQn ? gd_wake_active : gd_usb_irq_active)
#endif
