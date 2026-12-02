/**
 * \file model.h
 * \brief USBHS Host register and NVIC access for the native C transport
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_HOST_TEST_H
#define NX_GD_HOST_TEST_H
#include "gd32f4xx.h"
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
uint32_t nx_gd_host_model_read(uintptr_t, uint32_t);
void nx_gd_host_model_write(uintptr_t, uint32_t, uint32_t);
uint32_t nx_gd_host_power_sample(void);
#define NX_GD32_HOST_POWER_LEVELS() nx_gd_host_power_sample()
extern bool gd_host_fs;
extern bool gd_host_irq, gd_host_irq_hold, gd_host_wake, gd_host_pending,
    gd_host_active;
extern uint8_t gd_host_priority;
#ifdef __cplusplus
}
#endif
#define NX_GD32_USBHS_BASE    0x40040000U
#define NX_USB_READ(b, o)     nx_gd_host_model_read((b), (o))
#define NX_USB_WRITE(b, o, v) nx_gd_host_model_write((b), (o), (v))
#define MODEL_PACKET_IRQ      (gd_host_fs ? USBFS_IRQn : USBHS_IRQn)
#define MODEL_WAKE_IRQ        (gd_host_fs ? USBFS_WKUP_IRQn : USBHS_WKUP_IRQn)
#define NX_USB_IRQ_ENABLE(b, i, p, n)                                          \
    ((void)(b), (void)(n), gd_host_priority = (p),                             \
     gd_host_irq = ((i) == MODEL_PACKET_IRQ))
#define NX_USB_IRQ_DISABLE(b, i)                                               \
    ((void)(b), gd_host_irq = ((i) != MODEL_PACKET_IRQ || gd_host_irq_hold))
#define NX_USB_IRQ_ENABLED(b, i)                                               \
    ((void)(b), (i) == MODEL_PACKET_IRQ && gd_host_irq)
#undef NVIC_GetEnableIRQ
#undef NVIC_GetPendingIRQ
#undef NVIC_GetActive
#undef NVIC_GetPriority
#undef NVIC_SetPriority
#undef NVIC_ClearPendingIRQ
#define NVIC_GetEnableIRQ(i)                                                   \
    ((i) == MODEL_PACKET_IRQ ? gd_host_irq                                     \
                             : ((i) == MODEL_WAKE_IRQ && gd_host_wake))
#define NVIC_GetPendingIRQ(i)   ((i) == MODEL_PACKET_IRQ && gd_host_pending)
#define NVIC_GetActive(i)       ((i) == MODEL_PACKET_IRQ && gd_host_active)
#define NVIC_GetPriority(i)     ((void)(i), gd_host_priority)
#define NVIC_SetPriority(i, v)  ((void)(i), gd_host_priority = (uint8_t)(v))
#define NVIC_ClearPendingIRQ(i) ((void)(i), gd_host_pending = false)
#endif
