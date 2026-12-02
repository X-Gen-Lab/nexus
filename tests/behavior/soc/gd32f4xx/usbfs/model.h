/**
 * \file model.h
 * \brief F470 NVIC and FS MMIO leaves in the native packet model
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32_USB_TEST_MODEL_H
#define NX_GD32_USB_TEST_MODEL_H
#include "gd32f4xx.h"
#ifdef __cplusplus
extern "C" {
#endif
#include "usb_device_access.h"

#include "usb_device.h"
extern nx_native_usb_device_t gd_usb_model;
extern bool gd_usb_foreign_irq, gd_usb_irq_active;
#ifdef __cplusplus
}
#endif
#define NX_GD32_USBHS_BASE ((uintptr_t)&gd_usb_model.hardware)
#define NX_GD32_USB_BASE   ((uintptr_t)&gd_usb_model.hardware)
#undef NVIC_GetEnableIRQ
#undef NVIC_GetPendingIRQ
#undef NVIC_GetActive
#undef NVIC_GetPriority
#undef NVIC_SetPriority
#define NVIC_GetPriority(i) ((void)(i), gd_usb_model.hardware.priority)
#define NVIC_SetPriority(i, v)                                                 \
    ((void)(i), gd_usb_model.hardware.priority = (uint8_t)(v))
#undef NVIC_GetPriorityGrouping
#define NVIC_GetEnableIRQ(i)       ((void)(i), gd_usb_model.hardware.irq_enabled)
#define NVIC_GetPendingIRQ(i)      ((void)(i), gd_usb_foreign_irq)
#define NVIC_GetActive(i)          ((void)(i), gd_usb_irq_active)
#define NVIC_GetPriorityGrouping() 3U
#endif
