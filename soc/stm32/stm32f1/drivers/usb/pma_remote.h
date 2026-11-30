/**
 * \file            pma_remote.h
 * \brief           Clock-retained F103 PMA remote wake pulse ownership.
 * \author          Nexus Team
 */
#ifndef NEXUS_STM32F1_USB_PMA_REMOTE_H
#define NEXUS_STM32F1_USB_PMA_REMOTE_H

#include "link.h"

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Record only a successfully acknowledged wire status-IN. */
void nx_stm32f1_usb_remote_ack(nx_stm32f1_ep0_t* endpoint);

/** \brief Admit the profile's bounded pulse with the LP ISR excluded. */
nx_result_t
nx_stm32f1_usb_remote_begin(nx_stm32f1_usb_link_t* link,
                            nx_usb_remote_wakeup_request_t* request);

/** \brief Mark an accepted request draining without withdrawing the pulse. */
void nx_stm32f1_usb_remote_cancel(nx_stm32f1_usb_remote_t* remote);

/** \brief Progress withdrawal with LP excluded. Bus loss may end it early. */
nx_result_t nx_stm32f1_usb_remote_progress(nx_stm32f1_usb_link_t* link,
                                           bool bus_lost);

#ifdef __cplusplus
}
#endif
#endif
