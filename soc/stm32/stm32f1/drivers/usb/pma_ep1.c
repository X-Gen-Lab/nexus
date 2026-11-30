/**
 * \file            pma_ep1.c
 * \brief           Single-buffer PMA Bulk and Interrupt endpoint loans.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "pma_ep1.h"
#include "lp.h"
#include "nexus/arch/arch.h"

enum {
    DATA_EP = 1U,
    NOTIFICATION_EP = 2U,
    BOTH_CTR = USB_EP_CTR_RX | USB_EP_CTR_TX,
    BOTH_STAT = USB_EPRX_STAT | USB_EPTX_STAT
};

typedef struct {
    uint16_t status;
    uint16_t ctr;
    uint16_t dtog;
    uint16_t nak;
    uint16_t valid;
    uint16_t stall;
} direction_t;

static const direction_t directions[] = {
    {USB_EPRX_STAT, USB_EP_CTR_RX, USB_EP_DTOG_RX, USB_EP_RX_NAK,
     USB_EP_RX_VALID, USB_EP_RX_STALL},
    {USB_EPTX_STAT, USB_EP_CTR_TX, USB_EP_DTOG_TX, USB_EP_TX_NAK,
     USB_EP_TX_VALID, USB_EP_TX_STALL}};

static inline volatile uint16_t*
endpoint_register(const nx_stm32f1_usb_pma_device_t* state, uint8_t number) {
    USB_TypeDef* registers = state->config->link.endpoint.registers;
#if defined(NX_STM32F1_USB_PMA_EP2)
    if (number == NOTIFICATION_EP)
        return &registers->EP2R;
#else
    (void)number;
#endif
    return &registers->EP1R;
}

static inline nx_stm32f1_ep0_loan_t*
endpoint_loan(nx_stm32f1_usb_pma_device_t* state, uint8_t number, bool in) {
#if defined(NX_STM32F1_USB_PMA_EP2)
    if (number == NOTIFICATION_EP)
        return &state->ep2_in;
#else
    (void)number;
#endif
    return &state->ep1[in];
}

static inline const nx_stm32f1_usb_pma_endpoint_t*
endpoint_layout(const nx_stm32f1_usb_pma_device_config_t* config,
                uint8_t number) {
#if defined(NX_STM32F1_USB_PMA_EP2)
    if (number == NOTIFICATION_EP)
        return &config->ep2_layout;
#else
    (void)number;
#endif
    return &config->ep1_layout;
}

static void set_endpoint(volatile uint16_t* reg, uint16_t observed,
                         uint16_t ack, uint16_t changes, uint16_t value) {
    nx_stm32f1_usb_epr_write(
        reg, nx_stm32f1_usb_epr_word(observed, ack, changes, value));
}

/** \brief Select a single buffer and keep both directions disabled. */
static inline bool set_identity(volatile uint16_t* reg, uint16_t observed,
                                uint16_t identity) {
    const uint16_t fields = USB_EP_TYPE_MASK | USB_EP_KIND | USB_EPADDR_FIELD;
    set_endpoint(reg, observed, 0U, fields, identity);
    return (*reg & fields) == identity;
}

nx_result_t nx_stm32f1_usb_ep1_prepare(nx_stm32f1_usb_pma_device_t* state) {
    const uint16_t type = state->config->ep1_type;
    if (type != USB_EP_BULK && type != USB_EP_INTERRUPT) {
        return NX_ERROR_INVALID;
    }
    volatile uint16_t* reg = endpoint_register(state, DATA_EP);
    const uint16_t observed = *reg;
    if ((observed & (BOTH_CTR | BOTH_STAT)) != 0U)
        return NX_ERROR_BUSY;
#if defined(NX_STM32F1_USB_PMA_EP2)
    const bool notification = nx_stm32f1_usb_ep2_selected(state);
    volatile uint16_t* notify = endpoint_register(state, NOTIFICATION_EP);
    const uint16_t notify_observed = notification ? *notify : 0U;
    if ((notify_observed & (BOTH_CTR | BOTH_STAT)) != 0U)
        return NX_ERROR_BUSY;
#endif
    const nx_stm32f1_ep0_config_t* ep0 = &state->config->link.endpoint;
    const nx_stm32f1_usb_pma_endpoint_t* layout = &state->config->ep1_layout;
    nx_result_t result =
        nx_stm32f1_usb_pma_prepare_ep1(ep0->pma, &ep0->layout, layout);
    if (result != NX_SUCCESS)
        return result;
    if (!set_identity(reg, observed, type | DATA_EP))
        return NX_ERROR_IO;
#if defined(NX_STM32F1_USB_PMA_EP2)
    if (notification) {
        result = nx_stm32f1_usb_pma_prepare_ep2(ep0->pma,
                                                &state->config->ep2_layout);
        if (result != NX_SUCCESS)
            return result;
        if (!set_identity(notify, notify_observed,
                          USB_EP_INTERRUPT | NOTIFICATION_EP))
            return NX_ERROR_IO;
    }
#endif
    return NX_SUCCESS;
}

/** \brief A quiescent direction is safe to toggle without racing hardware. */
static bool inactive_source(uint16_t observed, const direction_t* dir) {
    return (observed & dir->ctr) == 0U &&
           (observed & dir->status) != dir->valid;
}

/** \brief Recognize the exact standard configuration status phase. */
static bool configuration_pending(const nx_stm32f1_ep0_t* control) {
    return control->phase == NX_STM32F1_EP0_STATUS_IN &&
           control->setup.request_type == 0U && control->setup.request == 9U &&
           control->setup.index == 0U && control->setup.length == 0U &&
           control->setup.value <= UINT8_MAX;
}

static nx_result_t activate(void* context, uint64_t epoch, uint8_t address,
                            bool active) {
    nx_stm32f1_usb_pma_device_t* state = context;
    if (!nx_arch_is_privileged() || nx_arch_in_isr() || nx_arch_irq_is_masked())
        return NX_ERROR_CONTEXT;
    uint8_t number = DATA_EP;
#if defined(NX_STM32F1_USB_PMA_EP2)
    if (address == (0x80U | NOTIFICATION_EP))
        number = NOTIFICATION_EP;
#endif
    if (number == DATA_EP && address != DATA_EP && address != (0x80U | DATA_EP))
        return NX_ERROR_INVALID;
    const nx_stm32f1_ep0_t* control = &state->link.endpoint;
    if (!state->attached || state->closing || epoch != control->setup.epoch ||
        !nx_stm32f1_usb_lp_ready(control)) {
        return NX_ERROR_STATE;
    }
#if defined(NX_STM32F1_USB_PMA_EP2)
    if (number == NOTIFICATION_EP && !nx_stm32f1_usb_ep2_selected(state))
        return NX_ERROR_INVALID;
#endif
    const bool in = (address & 0x80U) != 0U;
    const direction_t* dir = &directions[in];
    const nx_stm32f1_ep0_loan_t* loan = endpoint_loan(state, number, in);
    volatile uint16_t* reg = endpoint_register(state, number);
    const uint16_t observed = *reg;
    const bool already_disabled =
        (observed & (dir->status | dir->ctr)) == 0U && loan->request == NULL;
    if (!active && already_disabled)
        return NX_SUCCESS;
    /* SET_CONFIGURATION may open the endpoints into NAK before its ACK. */
    const bool configuring = configuration_pending(control) &&
                             (!active || control->setup.value != 0U);
    if (!control->observed_full_speed ||
        (control->phase != NX_STM32F1_EP0_IDLE && !configuring))
        return NX_ERROR_STATE;
    if (loan->request != NULL || !inactive_source(observed, dir))
        return NX_ERROR_BUSY;
    if (((observed & dir->status) != 0U) == active)
        return NX_SUCCESS;
    const uint16_t expected = active ? dir->nak : 0U;
    set_endpoint(reg, observed, 0U, (uint16_t)(dir->status | dir->dtog),
                 expected);
    if ((*reg & (dir->status | dir->dtog)) == expected)
        return NX_SUCCESS;
    state->closing = true;
    return NX_ERROR_IO;
}

const nx_usb_activation_ops_t nx_stm32f1_usb_pma_ep1_activation_ops = {
    .set = activate,
};

/** \brief Remove the pointer before the caller can observe SETTLED. */
static void settle(nx_stm32f1_ep0_loan_t* loan, nx_result_t result, size_t n) {
    nx_usb_request_t* request = loan->request;
    loan->request = NULL;
    loan->terminating = NX_SUCCESS;
    if (request != NULL)
        nx_request_settle(&request->base, result, n);
}

static inline nx_result_t submit_data(nx_stm32f1_usb_pma_device_t* state,
                                      nx_usb_request_t* request, uint8_t number,
                                      bool in, nx_time_us_t now) {
    const nx_stm32f1_usb_pma_device_config_t* config = state->config;
    const nx_stm32f1_usb_pma_endpoint_t* layout =
        endpoint_layout(config, number);
    if (request->stage != NX_USB_DATA || request->control_epoch != 0U ||
        request->base.deadline == NX_DEADLINE_NEVER ||
        request->length > (in ? layout->tx_capacity : layout->rx_capacity) ||
        (in ? request->out != NULL : request->in != NULL))
        return NX_ERROR_INVALID;
    if ((config->link.endpoint.registers->ISTR & USB_ISTR_RESET) != 0U ||
        configuration_pending(&state->link.endpoint)) {
        return NX_ERROR_STATE;
    }
    const direction_t* dir = &directions[in];
    nx_stm32f1_ep0_loan_t* loan = endpoint_loan(state, number, in);
    volatile uint16_t* reg = endpoint_register(state, number);
    const uint16_t observed = *reg;
    if ((observed & dir->status) == 0U)
        return NX_ERROR_STATE;
    if (loan->request != NULL ||
        (observed & (dir->ctr | dir->status)) != dir->nak)
        return NX_ERROR_BUSY;
    if (nx_deadline_expired(request->base.deadline, now))
        return NX_ERROR_TIMEOUT;
    nx_result_t result = nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result != NX_SUCCESS)
        return result;
    loan->request = request;
    if (in) {
        result =
            nx_stm32f1_usb_pma_transmit(config->link.endpoint.pma, number,
                                        layout, request->in, request->length);
        if (result != NX_SUCCESS) {
            settle(loan, result, 0U);
            return NX_SUCCESS;
        }
    }
    const uint16_t latest = *reg;
    if ((config->link.endpoint.registers->ISTR & USB_ISTR_RESET) != 0U ||
        (latest & (dir->ctr | dir->status)) != dir->nak) {
        settle(loan, NX_ERROR_CANCELLED, 0U);
        return NX_SUCCESS;
    }
    set_endpoint(reg, latest, 0U, dir->status, dir->valid);
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_usb_ep1_submit(nx_stm32f1_usb_pma_device_t* state,
                                      nx_usb_request_t* request, bool in,
                                      nx_time_us_t now) {
    return submit_data(state, request, DATA_EP, in, now);
}

#if defined(NX_STM32F1_USB_PMA_EP2)
static inline nx_result_t cancel_data(nx_stm32f1_usb_pma_device_t* state,
                                      nx_usb_request_t* request, uint8_t number,
                                      bool in)
#else
nx_result_t nx_stm32f1_usb_ep1_cancel(nx_stm32f1_usb_pma_device_t* state,
                                      nx_usb_request_t* request, bool in)
#endif
{
    nx_stm32f1_ep0_loan_t* loan = &state->ep1[in];
#if defined(NX_STM32F1_USB_PMA_EP2)
    if (number == NOTIFICATION_EP)
        loan = &state->ep2_in;
#endif
    if (loan->request != request || loan->terminating != NX_SUCCESS)
        return NX_ERROR_STATE;
    /* VALID can transition in hardware. Only CTR or reset revokes this loan. */
    loan->terminating = NX_ERROR_CANCELLED;
    return nx_request_transition(&request->base, NX_REQUEST_DRAINING);
}

#if defined(NX_STM32F1_USB_PMA_EP2)
nx_result_t nx_stm32f1_usb_ep1_cancel(nx_stm32f1_usb_pma_device_t* state,
                                      nx_usb_request_t* request, bool in) {
    return cancel_data(state, request, DATA_EP, in);
}
#endif

static inline nx_result_t stall_data(nx_stm32f1_usb_pma_device_t* state,
                                     uint8_t number, bool in, bool stalled) {
    const direction_t* dir = &directions[in];
    volatile uint16_t* reg = endpoint_register(state, number);
    const uint16_t observed = *reg;
    if ((observed & dir->status) == 0U)
        return NX_ERROR_STATE;
    if (endpoint_loan(state, number, in)->request != NULL ||
        !inactive_source(observed, dir))
        return NX_ERROR_BUSY;
    const uint16_t mask =
        stalled ? dir->status : (uint16_t)(dir->status | dir->dtog);
    const uint16_t expected = stalled ? dir->stall : dir->nak;
    set_endpoint(reg, observed, 0U, mask, expected);
    if ((*reg & mask) == expected)
        return NX_SUCCESS;
    state->closing = true;
    return NX_ERROR_IO;
}

nx_result_t nx_stm32f1_usb_ep1_stall(nx_stm32f1_usb_pma_device_t* state,
                                     bool in, bool stalled) {
    return stall_data(state, DATA_EP, in, stalled);
}

static inline void expire_loan(nx_stm32f1_ep0_loan_t* loan, nx_time_us_t now) {
    nx_usb_request_t* request = loan->request;
    if (request != NULL && nx_deadline_expired(request->base.deadline, now) &&
        nx_request_state(&request->base) != NX_REQUEST_QUARANTINED) {
        if (loan->terminating == NX_SUCCESS)
            loan->terminating = NX_ERROR_TIMEOUT;
        (void)nx_request_transition(&request->base, NX_REQUEST_QUARANTINED);
    }
}

void nx_stm32f1_usb_ep1_expire(nx_stm32f1_usb_pma_device_t* state,
                               nx_time_us_t now) {
    for (size_t i = 0U; i < 2U; ++i)
        expire_loan(&state->ep1[i], now);
#if defined(NX_STM32F1_USB_PMA_EP2)
    expire_loan(&state->ep2_in, now);
#endif
}

static inline nx_result_t packet_data(nx_stm32f1_usb_pma_device_t* state,
                                      uint8_t number) {
    volatile uint16_t* reg = endpoint_register(state, number);
    const uint16_t observed = *reg;
    const bool in = (observed & USB_EP_CTR_RX) == 0U;
#if defined(NX_STM32F1_USB_PMA_EP2)
    if (number == NOTIFICATION_EP && !in)
        return NX_ERROR_IO;
#endif
    const direction_t* dir = &directions[in];
    if ((observed & (dir->status | dir->ctr)) != (dir->nak | dir->ctr))
        return NX_ERROR_BUSY;
    nx_stm32f1_ep0_loan_t* loan = endpoint_loan(state, number, in);
    nx_usb_request_t* request = loan->request;
    if (request == NULL)
        return NX_ERROR_IO;
    nx_result_t result = loan->terminating;
    size_t count = 0U;
    if (result == NX_SUCCESS) {
        if (in) {
            count = request->length;
        } else {
            const nx_stm32f1_usb_pma_device_config_t* config = state->config;
            result = nx_stm32f1_usb_pma_receive(
                config->link.endpoint.pma, number,
                endpoint_layout(config, number), request->out, request->length,
                &count);
        }
    }
    set_endpoint(reg, observed, dir->ctr, 0U, 0U);
    if ((*reg & dir->ctr) != 0U)
        return NX_ERROR_BUSY;
    settle(loan, result, count);
    return NX_SUCCESS;
}

nx_result_t nx_stm32f1_usb_ep1_packet(nx_stm32f1_usb_pma_device_t* state) {
    return packet_data(state, DATA_EP);
}

/** \brief Retire only the preserved CTR flags of the selected endpoint. */
static inline bool drain_endpoint(volatile uint16_t* reg, bool bus_reset) {
    const uint16_t observed = *reg;
    if ((observed & BOTH_STAT) != 0U && !bus_reset)
        return false;
    /*
     * RM0008 USB_ISTR.RESET blocks transfers until acknowledged. A late
     * pre-reset CPU write can leave STAT set after the hardware reset.
     */
    if ((observed & (BOTH_STAT | BOTH_CTR)) != 0U)
        set_endpoint(reg, observed, BOTH_CTR, BOTH_STAT, 0U);
    return (*reg & (BOTH_STAT | BOTH_CTR)) == 0U;
}

nx_result_t nx_stm32f1_usb_ep1_drain_reset(nx_stm32f1_usb_pma_device_t* state) {
    USB_TypeDef* regs = state->config->link.endpoint.registers;
    const bool bus_reset = (regs->ISTR & USB_ISTR_RESET) != 0U;
    if ((regs->CNTR & USB_CNTR_FRES) == 0U && !bus_reset)
        return NX_ERROR_STATE;
    if (!drain_endpoint(&regs->EP1R, bus_reset))
        return NX_ERROR_BUSY;
#if defined(NX_STM32F1_USB_PMA_EP2)
    if (nx_stm32f1_usb_ep2_selected(state) &&
        !drain_endpoint(&regs->EP2R, bus_reset))
        return NX_ERROR_BUSY;
#endif
    return NX_SUCCESS;
}

static inline void revoke_loan(nx_stm32f1_ep0_loan_t* loan) {
    settle(loan,
           loan->terminating == NX_SUCCESS ? NX_ERROR_CANCELLED
                                           : loan->terminating,
           0U);
}

void nx_stm32f1_usb_ep1_revoke(nx_stm32f1_usb_pma_device_t* state) {
    for (size_t i = 0U; i < 2U; ++i)
        revoke_loan(&state->ep1[i]);
#if defined(NX_STM32F1_USB_PMA_EP2)
    revoke_loan(&state->ep2_in);
#endif
}

#if defined(NX_STM32F1_USB_PMA_EP2)
nx_result_t nx_stm32f1_usb_ep2_submit(nx_stm32f1_usb_pma_device_t* state,
                                      nx_usb_request_t* request,
                                      nx_time_us_t now) {
    return submit_data(state, request, NOTIFICATION_EP, true, now);
}

nx_result_t nx_stm32f1_usb_ep2_cancel(nx_stm32f1_usb_pma_device_t* state,
                                      nx_usb_request_t* request) {
    return cancel_data(state, request, NOTIFICATION_EP, true);
}

nx_result_t nx_stm32f1_usb_ep2_stall(nx_stm32f1_usb_pma_device_t* state,
                                     bool stalled) {
    return stall_data(state, NOTIFICATION_EP, true, stalled);
}

nx_result_t nx_stm32f1_usb_ep2_packet(nx_stm32f1_usb_pma_device_t* state) {
    return packet_data(state, NOTIFICATION_EP);
}
#endif
