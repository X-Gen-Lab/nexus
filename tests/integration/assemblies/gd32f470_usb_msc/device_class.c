/**
 * \file            device_class.c
 * \brief           EP0 coordination of the selected USB MSC interface
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "device_class.h"
#include "nexus/components/usb_descriptors.h"

#define CONTROL_BUDGET_US UINT32_C(200000)
#define COMMAND_BUDGET_US UINT32_C(1000000)

static const uint8_t identity[] = {18,   1, 0, 2, 0, 0, 0, 64, 9,
                                   0x12, 2, 0, 0, 1, 0, 0, 1,  1};
static const uint8_t configuration[] = {
    9,    2, 32, 0, 1,    1, 0,  0x80, 50, 9, 4, 0,    0, 2,  8, 6,
    0x50, 0, 7,  5, 0x01, 2, 64, 0,    0,  7, 5, 0x81, 2, 64, 0, 0};
static const uint8_t language[] = {4, 3, 9, 4};

nx_result_t nx_gd_msc_init(nx_gd_msc_reference_t* d,
                           const nx_usb_device_profile_t* p,
                           const nx_usb_activation_port_t* a,
                           const nx_block_port_t* media, uint8_t sector[512],
                           const uint8_t uid[12]) {
    const nx_usb_descriptor_view_t device = {identity, sizeof(identity)};
    const nx_usb_descriptor_view_t config = {configuration,
                                             sizeof(configuration)};
    if (!d || d->profile || !a || !uid ||
        nx_usb_descriptor_validate(p, &device) != NX_SUCCESS ||
        nx_usb_descriptor_validate(p, &config) != NX_SUCCESS)
        return NX_ERROR_INVALID;
    nx_result_t r = nx_usb_msc_initialize(&d->bot, p, media, sector, 512U,
                                          COMMAND_BUDGET_US);
    if (r != NX_SUCCESS)
        return r;
    r = nx_usb_control_initialize(&d->control, p);
    if (r != NX_SUCCESS)
        return r;
    static const uint8_t hex[] = "0123456789ABCDEF";
    d->serial[0] = sizeof(d->serial);
    d->serial[1] = 3U;
    for (size_t i = 0U; i < 12U; ++i) {
        d->serial[2U + i * 4U] = hex[uid[i] >> 4U];
        d->serial[4U + i * 4U] = hex[uid[i] & 15U];
    }
    nx_request_initialize(&d->reply.base);
    d->profile = p;
    d->activation = a;
    return NX_SUCCESS;
}
static nx_result_t status(nx_gd_msc_reference_t* d) {
    const nx_result_t r =
        nx_usb_control_status_prepare(&d->reply, d->epoch, d->deadline);
    return r == NX_SUCCESS ? nx_usb_control_begin(&d->control, &d->reply) : r;
}
static nx_result_t in(nx_gd_msc_reference_t* d, const uint8_t* bytes,
                      size_t n) {
    const nx_result_t r =
        nx_usb_control_in_prepare(&d->reply, bytes, n, d->epoch, d->deadline);
    return r == NX_SUCCESS ? nx_usb_control_begin(&d->control, &d->reply) : r;
}
static nx_result_t descriptors(nx_gd_msc_reference_t* d,
                               const nx_usb_setup_t* q) {
    if (q->value == 0x0100U && q->index == 0U)
        return in(d, identity, sizeof(identity));
    if (q->value == 0x0200U && q->index == 0U)
        return in(d, configuration, sizeof(configuration));
    if (q->value == 0x0300U && q->index == 0U)
        return in(d, language, sizeof(language));
    if (q->value == 0x0301U && q->index == 0x0409U)
        return in(d, d->serial, sizeof(d->serial));
    return NX_ERROR_UNSUPPORTED;
}
static bool bulk_endpoint(uint16_t index) {
    return index == 1U || index == 0x81U;
}
static nx_result_t begin(nx_gd_msc_reference_t* d,
                         const nx_usb_device_state_t* s) {
    const nx_usb_setup_t* q = &s->setup;
    if (q->request_type == 0x80U && q->request == 6U && q->length)
        return descriptors(d, q);
    if (q->request_type == 0x00U && q->request == 5U && !q->length &&
        !q->index && q->value <= 127U && !d->configured) {
        const nx_result_t r = nx_usb_device_address(d->profile->port, q->epoch,
                                                    (uint8_t)q->value);
        return r == NX_SUCCESS ? status(d) : r;
    }
    if (q->request_type == 0x00U && q->request == 9U && !q->length &&
        !q->index && q->value <= 1U && s->address) {
        d->desired = q->value != 0U;
        d->transition = GD_MSC_SELECT;
        return NX_SUCCESS;
    }
    if (q->request_type == 0x80U && q->request == 8U && q->length == 1U &&
        !q->index && !q->value && s->address) {
        d->value[0] = d->configured ? 1U : 0U;
        return in(d, d->value, 1U);
    }
    if (!q->value && q->length == 2U && q->request == 0U &&
        ((q->request_type == 0x80U && !q->index) ||
         (q->request_type == 0x81U && !q->index && d->configured) ||
         (q->request_type == 0x82U &&
          (q->index == 0U || q->index == 0x80U ||
           (d->configured && bulk_endpoint(q->index)))))) {
        d->value[0] = bulk_endpoint(q->index) &&
                      nx_usb_msc_halted(&d->bot, q->index == 0x81U);
        d->value[1] = 0U;
        return in(d, d->value, 2U);
    }
    if (!d->configured || q->value)
        return NX_ERROR_UNSUPPORTED;
    if (((q->request_type == 0xa1U && q->request == 0xfeU) ||
         (q->request_type == 0x81U && q->request == 10U)) &&
        !q->index && q->length == 1U) {
        d->value[0] = 0U;
        return in(d, d->value, 1U);
    }
    if (q->request_type == 1U && q->request == 11U && !q->index && !q->length) {
        d->desired = true;
        d->transition = GD_MSC_SELECT;
        return NX_SUCCESS;
    }
    if (q->request_type == 0x21U && q->request == 0xffU && !q->index &&
        !q->length) {
        d->transition = GD_MSC_RESET;
        return NX_SUCCESS;
    }
    if (q->request_type == 2U && (q->request == 1U || q->request == 3U) &&
        !q->length && bulk_endpoint(q->index)) {
        d->transition = GD_MSC_HALT;
        d->in = q->index == 0x81U;
        d->halt = q->request == 3U;
        return NX_SUCCESS;
    }
    return NX_ERROR_UNSUPPORTED;
}
static nx_result_t pair(nx_gd_msc_reference_t* d, uint64_t epoch, bool on) {
    nx_result_t r = nx_usb_activation_set(d->activation, epoch, 0x81U, on);
    return r == NX_SUCCESS
               ? nx_usb_activation_set(d->activation, epoch, 0x01U, on)
               : r;
}
static nx_result_t select_endpoints(nx_gd_msc_reference_t* d, uint64_t epoch,
                                    bool on) {
    nx_result_t r = nx_usb_msc_quiesce(&d->bot);
    if (r != NX_SUCCESS)
        return r;
    if (!d->deactivated) {
        r = pair(d, epoch, false);
        if (r != NX_SUCCESS)
            return r;
        d->deactivated = true;
    }
    if (on) {
        r = pair(d, epoch, true);
        if (r != NX_SUCCESS)
            return r;
    }
    return nx_usb_msc_link_reset(&d->bot);
}
static nx_result_t progress_control(nx_gd_msc_reference_t* d,
                                    const nx_usb_device_state_t* s) {
    if (d->submitted) {
        if (nx_request_state(&d->reply.base) != NX_REQUEST_SETTLED)
            return NX_ERROR_BUSY;
        nx_result_t wire;
        size_t bytes;
        if (nx_request_result(&d->reply.base, &wire, &bytes) != NX_SUCCESS)
            return NX_ERROR_STATE;
        d->submitted = false;
        if (wire == NX_SUCCESS) {
            if (d->transition == GD_MSC_SELECT)
                d->configured = d->desired;
            d->transition = GD_MSC_SETUP_IDLE;
        }
    }
    if (d->transition == GD_MSC_SETUP_IDLE)
        return NX_SUCCESS;
    if (s->epoch != d->epoch || !s->control_pending) {
        /* Only SetConfiguration changes active directions. Restore the last
         * ACKed value if its status was superseded. */
        if (d->transition == GD_MSC_SELECT && s->address) {
            d->deactivated = false;
            const nx_result_t r = select_endpoints(d, s->epoch, d->configured);
            if (r != NX_SUCCESS)
                return r;
        }
        d->transition = GD_MSC_SETUP_IDLE;
        return NX_SUCCESS;
    }
    if (nx_deadline_expired(d->deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    nx_result_t r;
    if (d->transition == GD_MSC_SELECT) {
        r = select_endpoints(d, d->epoch, d->desired);
    } else if (d->transition == GD_MSC_RESET) {
        r = nx_usb_msc_reset(&d->bot);
    } else {
        if (!d->in && d->bot.phase == NX_USB_MSC_COMMAND) {
            r = nx_usb_msc_quiesce(&d->bot);
            if (r != NX_SUCCESS)
                return r;
        }
        r = nx_usb_msc_halt(&d->bot, d->in, d->halt);
        if (r == NX_ERROR_STATE) {
            d->transition = GD_MSC_SETUP_IDLE;
            return nx_usb_setup_reject(&d->profile->setup_decision, d->epoch);
        }
    }
    if (r == NX_SUCCESS)
        r = status(d);
    d->submitted = r == NX_SUCCESS;
    return r;
}
nx_result_t nx_gd_msc_step(nx_gd_msc_reference_t* d) {
    if (!d || !d->profile)
        return NX_ERROR_STATE;
    const nx_result_t progress = nx_usb_control_step(&d->control);
    nx_usb_control_snapshot_t c;
    nx_result_t r = nx_usb_control_snapshot(&d->control, &c);
    if (r != NX_SUCCESS || !c.device.started || c.device.closing ||
        c.device.lost_events || c.phase == NX_USB_CONTROL_NEEDS_DEVICE_STOP)
        return NX_ERROR_STATE;
    nx_usb_event_t events[8];
    size_t count = 0U;
    r = nx_usb_device_read_events(d->profile->port, events, 8U, &count);
    if (r != NX_SUCCESS && r != NX_ERROR_EMPTY)
        return r;
    for (size_t i = 0U; i < count && !d->link_reset_pending; ++i) {
        if (events[i].kind == NX_USB_EVENT_RESET) {
            r = nx_deadline_finite_after(events[i].timestamp_us,
                                         CONTROL_BUDGET_US, &d->deadline);
            if (r != NX_SUCCESS)
                return r;
            d->link_reset_pending = true;
        }
    }
    /* The RESET event arrives before the address and all packet loans clear. */
    if (d->link_reset_pending && c.device.address)
        return nx_deadline_expired(d->deadline, nx_time_now_us())
                   ? NX_ERROR_TIMEOUT
                   : NX_SUCCESS;
    if (d->link_reset_pending ||
        (!c.device.address &&
         (d->configured || d->transition != GD_MSC_SETUP_IDLE))) {
        r = nx_usb_msc_link_reset(&d->bot);
        if (r != NX_SUCCESS)
            return r == NX_ERROR_BUSY ? NX_SUCCESS : r;
        d->link_reset_pending = d->configured = d->submitted = false;
        d->transition = GD_MSC_SETUP_IDLE;
        return NX_SUCCESS;
    }
    if (progress != NX_SUCCESS && progress != NX_ERROR_BUSY &&
        progress != NX_ERROR_CANCELLED && progress != NX_ERROR_STATE)
        return progress;
    if (d->transition != GD_MSC_SETUP_IDLE) {
        r = progress_control(d, &c.device);
        if (r != NX_SUCCESS)
            return r == NX_ERROR_BUSY ? NX_SUCCESS : r;
    }
    if (!c.outer_active && d->transition == GD_MSC_SETUP_IDLE &&
        c.device.control_pending && c.device.epoch != d->handled) {
        d->epoch = c.device.epoch;
        d->deactivated = false;
        r = nx_deadline_finite_after(nx_time_now_us(), CONTROL_BUDGET_US,
                                     &d->deadline);
        if (r == NX_SUCCESS)
            r = begin(d, &c.device);
        if (r == NX_ERROR_UNSUPPORTED)
            r = nx_usb_setup_reject(&d->profile->setup_decision, d->epoch);
        if (r == NX_SUCCESS)
            d->handled = d->epoch;
        return r == NX_ERROR_BUSY ? NX_SUCCESS : r;
    }
    if (d->configured && d->transition == GD_MSC_SETUP_IDLE &&
        !c.device.suspended) {
        r = nx_usb_msc_step(&d->bot);
        if (r == NX_ERROR_CANCELLED || r == NX_ERROR_STATE) {
            nx_usb_device_state_t refreshed;
            if (nx_usb_device_state(d->profile->port, &refreshed) ==
                    NX_SUCCESS &&
                !refreshed.closing && refreshed.epoch != c.device.epoch &&
                !refreshed.control_pending)
                return NX_SUCCESS;
        }
        return r == NX_ERROR_BUSY ? NX_SUCCESS : r;
    }
    return NX_SUCCESS;
}
nx_result_t nx_gd_msc_stop(nx_gd_msc_reference_t* d) {
    if (!d || !d->profile)
        return NX_ERROR_STATE;
    nx_result_t r = nx_usb_device_stop(d->profile->port);
    if (r != NX_SUCCESS)
        return r;
    (void)nx_usb_control_step(&d->control);
    nx_usb_control_snapshot_t c;
    if (nx_usb_control_snapshot(&d->control, &c) != NX_SUCCESS ||
        c.outer_active)
        return NX_ERROR_BUSY;
    r = nx_usb_msc_quiesce(&d->bot);
    if (r == NX_SUCCESS)
        *d = (nx_gd_msc_reference_t){0};
    return r;
}
