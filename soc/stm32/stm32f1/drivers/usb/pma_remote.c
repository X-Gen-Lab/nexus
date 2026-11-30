/**
 * \file            pma_remote.c
 * \brief           Clock-retained F103 PMA remote wake pulse ownership.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "pma_remote.h"
#include "nexus/arch/arch.h"
#include "system/platform.h"

enum {
    CLEAR_FEATURE = 1U,
    SET_FEATURE = 3U,
    SET_CONFIGURATION = 9U,
    DEVICE_REMOTE_WAKEUP = 1U,
    SUSPEND_MIN_US = 5001U,
    PULSE_US = 2001U,
    BOUND_MAX_US = 12998U,
    /* ES096 §2.12.2: keep SUSP masked past the early suspend latch. */
    SUSPEND_GUARD_US = 3001U,
    ISTR_W0C = USB_ISTR_ESOF | USB_ISTR_SOF | USB_ISTR_RESET | USB_ISTR_SUSP |
               USB_ISTR_WKUP | USB_ISTR_ERR | USB_ISTR_PMAOVR
};

void nx_stm32f1_usb_remote_ack(nx_stm32f1_ep0_t* endpoint) {
    const nx_usb_setup_t* setup = &endpoint->setup;
    nx_stm32f1_usb_remote_t* remote = &endpoint->remote;
    if (setup->request_type != 0U || setup->index != 0U ||
        setup->length != 0U ||
        (endpoint->config->registers->DADDR & USB_DADDR_ADD) == 0U) {
        return;
    }
    if (setup->request == SET_CONFIGURATION && setup->value <= UINT8_MAX) {
        remote->configured = setup->value != 0U;
        remote->authorized = false;
    } else if (remote->configured && setup->value == DEVICE_REMOTE_WAKEUP &&
               (setup->request == SET_FEATURE ||
                setup->request == CLEAR_FEATURE)) {
        remote->authorized = setup->request == SET_FEATURE;
    }
}

static void fail(nx_stm32f1_usb_remote_t* remote, nx_result_t reason) {
    nx_request_t* request = &remote->request->base;
    if (request->result == NX_SUCCESS ||
        (request->result == NX_ERROR_CANCELLED &&
         reason != NX_ERROR_CANCELLED)) {
        request->result = reason;
    }
    if (nx_request_state(request) == NX_REQUEST_ACTIVE) {
        (void)nx_request_transition(request, NX_REQUEST_DRAINING);
    }
}

void nx_stm32f1_usb_remote_cancel(nx_stm32f1_usb_remote_t* remote) {
    if (remote->request != NULL) {
        fail(remote, NX_ERROR_CANCELLED);
    }
}

/** \brief Represent the two enabled clock domains of the exact profile. */
static bool clock_live(const nx_stm32f1_usb_link_t* link) {
    return nx_stm32f1_system_live() && nx_stm32f1_usb_link_clock_live(link);
}

nx_result_t
nx_stm32f1_usb_remote_begin(nx_stm32f1_usb_link_t* link,
                            nx_usb_remote_wakeup_request_t* request) {
    nx_stm32f1_ep0_t* endpoint = &link->endpoint;
    nx_stm32f1_usb_remote_t* remote = &endpoint->remote;
    if (remote->request != NULL) {
        return NX_ERROR_BUSY;
    }
    if (!remote->authorized) {
        return NX_ERROR_PERMISSION;
    }
    if (request->max_service_delay_us == 0U ||
        request->max_service_delay_us > BOUND_MAX_US ||
        request->base.deadline == NX_DEADLINE_NEVER) {
        return NX_ERROR_INVALID;
    }
    USB_TypeDef* registers = endpoint->config->registers;
    const uint16_t control = registers->CNTR;
    if (remote->waiting_host || remote->suspend_us == 0U ||
        endpoint->reset_candidate || !clock_live(link) ||
        (control & (USB_CNTR_FSUSP | USB_CNTR_LP_MODE | USB_CNTR_RESUME |
                    USB_CNTR_FRES | USB_CNTR_PDWN)) != USB_CNTR_FSUSP ||
        (registers->FNR & (USB_FNR_RXDP | USB_FNR_RXDM)) != USB_FNR_RXDP ||
        (registers->ISTR & (USB_ISTR_RESET | USB_ISTR_WKUP | USB_ISTR_CTR)) !=
            0U) {
        return NX_ERROR_STATE;
    }
    const nx_time_us_t now = nx_time_now_us();
    if (now < remote->suspend_us || now == NX_DEADLINE_NEVER) {
        return NX_ERROR_STATE;
    }
    if (now - remote->suspend_us < SUSPEND_MIN_US) {
        return NX_ERROR_BUSY;
    }
    nx_time_us_t end;
    if (nx_deadline_finite_after(now, PULSE_US + request->max_service_delay_us,
                                 &end) != NX_SUCCESS ||
        request->base.deadline <= end) {
        return NX_ERROR_TIMEOUT;
    }
    const nx_result_t result =
        nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result != NX_SUCCESS) {
        return result;
    }
    remote->request = request;
    remote->before_us = now;
    remote->waiting_host = true;
    nx_stm32f1_usb_istr_write(&registers->ISTR,
                              (uint16_t)(ISTR_W0C & ~USB_ISTR_SOF));
    registers->CNTR = (uint16_t)(control & ~(USB_CNTR_FSUSP | USB_CNTR_SUSPM |
                                             USB_CNTR_WKUPM));
    registers->CNTR = (uint16_t)(registers->CNTR | USB_CNTR_RESUME);
    nx_arch_dsb();
    remote->asserted_us = nx_time_now_us();
    if ((registers->CNTR & (USB_CNTR_FSUSP | USB_CNTR_RESUME)) !=
        USB_CNTR_RESUME) {
        fail(remote, NX_ERROR_IO);
    }
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_usb_remote_progress(nx_stm32f1_usb_link_t* link,
                                           bool bus_lost) {
    nx_stm32f1_ep0_t* endpoint = &link->endpoint;
    nx_stm32f1_usb_remote_t* remote = &endpoint->remote;
    nx_usb_remote_wakeup_request_t* request = remote->request;
    if (request == NULL) {
        return NX_SUCCESS;
    }
    if (!clock_live(link)) {
        /* Register readback is not a proof after loss of the owning clocks. */
        fail(remote, NX_ERROR_STATE);
        (void)nx_request_transition(&request->base, NX_REQUEST_QUARANTINED);
        return NX_ERROR_STATE;
    }
    USB_TypeDef* registers = endpoint->config->registers;
    const nx_time_us_t now = nx_time_now_us();
    const nx_time_us_t max = PULSE_US + request->max_service_delay_us;
    bus_lost |= (registers->ISTR & USB_ISTR_RESET) != 0U;
    if (bus_lost) {
        fail(remote, NX_ERROR_CANCELLED);
    } else if (now < remote->asserted_us ||
               remote->asserted_us < remote->before_us ||
               now == NX_DEADLINE_NEVER) {
        fail(remote, NX_ERROR_STATE);
    } else if (now >= request->base.deadline || now - remote->before_us > max) {
        fail(remote, NX_ERROR_TIMEOUT);
    }
    if (!bus_lost && now >= remote->asserted_us &&
        now - remote->asserted_us < PULSE_US &&
        (request->base.result == NX_SUCCESS ||
         request->base.result == NX_ERROR_CANCELLED)) {
        return NX_SUCCESS;
    }
    nx_stm32f1_usb_istr_write(&registers->ISTR,
                              (uint16_t)(ISTR_W0C & ~USB_ISTR_SOF));
    registers->CNTR = (uint16_t)(registers->CNTR & ~USB_CNTR_RESUME);
    nx_arch_dsb();
    if (!clock_live(link) || (registers->CNTR & USB_CNTR_RESUME) != 0U) {
        fail(remote, NX_ERROR_IO);
        (void)nx_request_transition(&request->base, NX_REQUEST_QUARANTINED);
        return NX_ERROR_IO;
    }
    const nx_time_us_t removed = nx_time_now_us();
    if (!bus_lost &&
        (removed < now ||
         nx_deadline_finite_after(removed, SUSPEND_GUARD_US,
                                  &remote->guard_until_us) != NX_SUCCESS)) {
        fail(remote, NX_ERROR_STATE);
    } else if (!bus_lost && (removed >= request->base.deadline ||
                             removed - remote->before_us > max)) {
        fail(remote, NX_ERROR_TIMEOUT);
    }
    remote->request = NULL;
    nx_request_settle(&request->base, request->base.result, 0U);
    return NX_SUCCESS;
}
