/**
 * \file class.c
 * \brief CDC ACM control requests, interrupt notifications and bulk echo
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "class.h"
#include "nexus/components/usb_descriptors.h"
#include <string.h>
/* Shared test VID/PID, CDC communications interface zero and data interface
 * one. */
static const uint8_t device[] = {18,   1, 0, 2, 2, 0, 0, 64, 9,
                                 0x12, 1, 0, 0, 1, 0, 0, 0,  1};
static const uint8_t configuration[] = {
    9, 2,    67, 0, 2, 1,    0,    0x80, 50, 9, 4,    0,    0, 1,
    2, 2,    1,  0, 5, 0x24, 0,    0x10, 1,  5, 0x24, 1,    0, 1,
    4, 0x24, 2,  2, 5, 0x24, 6,    0,    1,  7, 5,    0x82, 3, 16,
    0, 16,   9,  4, 1, 0,    2,    0x0a, 0,  0, 0,    7,    5, 1,
    2, 64,   0,  0, 7, 5,    0x81, 2,    64, 0, 0};
static const uint8_t zero[2] = {0}, settings[] = {0, 1}, self_power[2] = {1, 0};
static const uint8_t qualifier[] = {10, 6, 0, 2, 2, 0, 0, 64, 1, 0};
static nx_result_t descriptions(nx_gd_cdc_t* c,
                                const nx_usb_device_profile_t* fs,
                                const nx_usb_device_profile_t* hs) {
    for (unsigned i = 0; i < (hs ? 4U : 1U); i++) {
        uint8_t* bytes = c->descriptor[i];
        bool high = (i & 1U) != 0U;
        memcpy(bytes, configuration, sizeof(configuration));
        if (hs)
            bytes[7] |= 0x40U;
        for (size_t off = 9; off < sizeof(configuration); off += bytes[off]) {
            if (bytes[off + 1] != 5U)
                continue;
            if (bytes[off + 3] == 2U) {
                bytes[off + 4] = high ? 0U : 64U;
                bytes[off + 5] = high ? 2U : 0U;
            } else
                bytes[off + 6] = high ? 8U : 16U;
        }
        const nx_usb_descriptor_view_t view = {bytes, sizeof(configuration)};
        if (nx_usb_descriptor_validate(high ? hs : fs, &view) != NX_SUCCESS)
            return NX_ERROR_INVALID;
        if (i >= 2U)
            bytes[1] = 7U;
    }
    return NX_SUCCESS;
}
static const uint8_t serial_state[] = {0xa1, 0x20, 0, 0, 0, 0, 2, 0, 0, 0};
static const uint8_t endpoints[] = {1, 0x81, 0x82};

static bool borrowed(const nx_request_t* q) {
    nx_request_state_t s = nx_request_state(q);
    return s != NX_REQUEST_READY && s != NX_REQUEST_SETTLED;
}
static nx_result_t quiesce(const nx_usb_endpoint_port_t* e,
                           nx_usb_request_t* q) {
    if (!borrowed(&q->base))
        return NX_SUCCESS;
    nx_result_t r = nx_usb_endpoint_cancel(e, q);
    return r == NX_SUCCESS || r == NX_ERROR_BUSY || r == NX_ERROR_STATE
               ? NX_ERROR_BUSY
               : r;
}
static nx_result_t pause_data(nx_gd_cdc_t* c) {
    nx_result_t rx = quiesce(c->data_out, &c->rx),
                tx = quiesce(c->data_in, &c->tx),
                notice = quiesce(c->notification, &c->notify);
    if (rx != NX_SUCCESS)
        return rx;
    if (tx != NX_SUCCESS)
        return tx;
    return notice;
}
static nx_result_t reconcile(nx_gd_cdc_t* c, uint64_t epoch, bool active) {
    for (size_t i = 0; i < sizeof(endpoints); i++) {
        nx_result_t r =
            nx_usb_activation_set(c->activation, epoch, endpoints[i], active);
        if (r != NX_SUCCESS)
            return r;
    }
    return NX_SUCCESS;
}
static nx_result_t standard(nx_gd_cdc_t* c, const nx_usb_device_state_t* s,
                            nx_time_us_t end) {
    const nx_usb_setup_t* q = &s->setup;
    nx_result_t r;
    if (q->request_type == 0x80 && q->request == 6 && !q->index && q->length &&
        !(q->value & 0xffU)) {
        bool high = s->speed == NX_USB_DEVICE_HIGH_SPEED;
        const uint8_t* bytes;
        size_t count;
        switch (q->value >> 8U) {
            case 1:
                bytes = device;
                count = sizeof(device);
                break;
            case 2:
                bytes = c->descriptor[high ? 1U : 0U];
                count = sizeof(configuration);
                break;
            case 6:
                if (!c->dual_speed)
                    return nx_usb_setup_reject(&c->profile->setup_decision,
                                               q->epoch);
                bytes = qualifier;
                count = sizeof(qualifier);
                break;
            case 7:
                if (!c->dual_speed)
                    return nx_usb_setup_reject(&c->profile->setup_decision,
                                               q->epoch);
                bytes = c->descriptor[high ? 2U : 3U];
                count = sizeof(configuration);
                break;
            default:
                return nx_usb_setup_reject(&c->profile->setup_decision,
                                           q->epoch);
        }
        r = nx_usb_control_in_prepare(&c->reply, bytes, count, q->epoch, end);
    } else if (!q->request_type && q->request == 5 && !q->index && !q->length &&
               q->value <= 127U && !c->configured) {
        r = nx_usb_device_address(c->profile->port, q->epoch,
                                  (uint8_t)q->value);
        if (r == NX_SUCCESS)
            r = nx_usb_control_status_prepare(&c->reply, q->epoch, end);
    } else if (!q->request_type && q->request == 9 && !q->index && !q->length &&
               q->value <= 1U && s->address) {
        c->moving = true;
        c->transition = q->epoch;
        c->desired = (uint8_t)q->value;
        c->status_submitted = false;
        return NX_SUCCESS;
    } else if (q->request_type == 0x80 && q->request == 8 && !q->value &&
               !q->index && q->length == 1U && s->address) {
        r = nx_usb_control_in_prepare(&c->reply, &settings[c->configured], 1U,
                                      q->epoch, end);
    } else if ((q->request_type == 0x80 ||
                (q->request_type == 0x81 && c->configured && q->index < 2U)) &&
               !q->request && !q->value && q->length == 2U &&
               (q->request_type != 0x80 || !q->index)) {
        r = nx_usb_control_in_prepare(
            &c->reply,
            c->self_powered && q->request_type == 0x80U ? self_power : zero, 2,
            q->epoch, end);
    } else if (q->request_type == 0x81 && q->request == 10 && !q->value &&
               q->index < 2U && q->length == 1U && c->configured) {
        r = nx_usb_control_in_prepare(&c->reply, zero, 1, q->epoch, end);
    } else if (q->request_type == 1 && q->request == 11 && !q->value &&
               q->index < 2U && !q->length && c->configured) {
        r = nx_usb_control_status_prepare(&c->reply, q->epoch, end);
    } else
        return nx_usb_setup_reject(&c->profile->setup_decision, q->epoch);
    return r == NX_SUCCESS ? nx_usb_control_begin(&c->standard, &c->reply) : r;
}
/* Host-visible configuration commits only after the zero-length STATUS IN ACK.
 */
static nx_result_t configure(nx_gd_cdc_t* c, const nx_usb_device_state_t* s,
                             nx_time_us_t end) {
    nx_result_t r = pause_data(c);
    if (r != NX_SUCCESS)
        return r;
    if (c->status_submitted &&
        nx_request_state(&c->reply.base) == NX_REQUEST_SETTLED) {
        size_t bytes;
        nx_result_t wire;
        if (nx_request_result(&c->reply.base, &wire, &bytes) != NX_SUCCESS)
            return NX_ERROR_STATE;
        if (wire == NX_SUCCESS && s->address)
            c->configured = c->desired;
        c->status_submitted = false;
        c->transition = 0;
    }
    if (s->epoch != c->transition) {
        if (c->status_submitted)
            return NX_ERROR_BUSY;
        r = s->address ? reconcile(c, s->epoch, c->configured != 0)
                       : NX_SUCCESS;
        if (r == NX_SUCCESS) {
            nx_request_t* packets[] = {&c->rx.base, &c->tx.base,
                                       &c->notify.base};
            for (size_t i = 0; i < 3; i++) {
                r = nx_request_prepare(packets[i], NX_DEADLINE_NEVER);
                if (r != NX_SUCCESS)
                    return r;
            }
            c->moving = false;
            c->echo_ready = false;
            c->announced = false;
        }
        return r;
    }
    if (!c->status_submitted) {
        r = reconcile(c, c->transition, c->desired != 0);
        if (r != NX_SUCCESS)
            return r;
        r = nx_usb_control_status_prepare(&c->reply, c->transition, end);
        if (r == NX_SUCCESS)
            r = nx_usb_control_begin(&c->standard, &c->reply);
        if (r == NX_SUCCESS)
            c->status_submitted = true;
        return r;
    }
    return NX_ERROR_BUSY;
}
static nx_result_t echo(nx_gd_cdc_t* c) {
    if (borrowed(&c->rx.base) || borrowed(&c->tx.base))
        return NX_SUCCESS;
    if (nx_request_state(&c->rx.base) == NX_REQUEST_SETTLED) {
        size_t n;
        nx_result_t result;
        if (nx_request_result(&c->rx.base, &result, &n) != NX_SUCCESS)
            return NX_ERROR_STATE;
        if (nx_request_prepare(&c->rx.base, NX_DEADLINE_NEVER) != NX_SUCCESS)
            return NX_ERROR_BUSY;
        if (result != NX_SUCCESS)
            return result;
        c->echo_ready = true;
        c->echo_bytes = n;
    }
    if (nx_request_state(&c->tx.base) == NX_REQUEST_SETTLED) {
        size_t n;
        nx_result_t result;
        if (nx_request_result(&c->tx.base, &result, &n) != NX_SUCCESS ||
            result != NX_SUCCESS)
            return NX_ERROR_IO;
        if (nx_request_prepare(&c->tx.base, NX_DEADLINE_NEVER) != NX_SUCCESS)
            return NX_ERROR_BUSY;
    }
    if (c->echo_ready) {
        nx_result_t r = nx_usb_in_prepare(&c->tx, c->data, c->echo_bytes,
                                          NX_USB_DATA, 0, NX_DEADLINE_NEVER);
        if (r == NX_SUCCESS)
            r = nx_usb_endpoint_submit(c->data_in, &c->tx);
        if (r == NX_SUCCESS)
            c->echo_ready = false;
        return r;
    }
    nx_result_t r = nx_usb_out_prepare(&c->rx, c->data, c->packet_bytes,
                                       NX_USB_DATA, 0, NX_DEADLINE_NEVER);
    return r == NX_SUCCESS ? nx_usb_endpoint_submit(c->data_out, &c->rx) : r;
}
static nx_result_t notice(nx_gd_cdc_t* c) {
    if (c->announced) {
        if (nx_request_state(&c->notify.base) == NX_REQUEST_SETTLED) {
            size_t bytes;
            nx_result_t result;
            if (nx_request_result(&c->notify.base, &result, &bytes) !=
                NX_SUCCESS)
                return NX_ERROR_STATE;
            if (result != NX_SUCCESS || bytes != sizeof(serial_state))
                return NX_ERROR_IO;
        }
        return NX_SUCCESS;
    }
    if (borrowed(&c->notify.base))
        return NX_ERROR_BUSY;
    nx_result_t r =
        nx_usb_in_prepare(&c->notify, serial_state, sizeof(serial_state),
                          NX_USB_DATA, 0, NX_DEADLINE_NEVER);
    if (r == NX_SUCCESS)
        r = nx_usb_endpoint_submit(c->notification, &c->notify);
    if (r == NX_SUCCESS)
        c->announced = true;
    return r;
}
nx_result_t nx_gd_cdc_init_dual(nx_gd_cdc_t* c,
                                const nx_usb_device_profile_t* p,
                                const nx_usb_device_profile_t* fallback,
                                const nx_usb_activation_port_t* a) {
    if (!c || !a || !p || c->profile || p->endpoint_count != 5)
        return NX_ERROR_INVALID;
    bool high = p->speed == NX_USB_PROFILE_HIGH_SPEED;
    if (high != (fallback != NULL) ||
        (high && (p->phy != NX_USB_PROFILE_EXTERNAL_ULPI ||
                  fallback->speed != NX_USB_PROFILE_FULL_SPEED ||
                  fallback->phy != p->phy || fallback->port != p->port)))
        return NX_ERROR_INVALID;
    const nx_usb_endpoint_profile_t *in = nx_usb_profile_endpoint(p, 1, true),
                                    *out = nx_usb_profile_endpoint(p, 1, false),
                                    *n = nx_usb_profile_endpoint(p, 2, true);
    if (!in || !out || !n || in->max_packet != (high ? 512U : 64U) ||
        out->max_packet != in->max_packet || n->max_packet != 16)
        return NX_ERROR_INVALID;
    if (descriptions(c, high ? fallback : p, high ? p : NULL) != NX_SUCCESS)
        return NX_ERROR_INVALID;
    nx_result_t r = nx_usb_control_initialize(&c->standard, p);
    const nx_usb_acm_state_t initial = {{115200, 0, 0, 8}, 0, 0};
    if (r == NX_SUCCESS)
        r = nx_usb_acm_initialize(&c->acm, p, 0, &initial);
    if (r != NX_SUCCESS)
        return r;
    c->packet_bytes = 64U;
    c->dual_speed = high;
    c->self_powered = high;
    c->profile = p;
    c->activation = a;
    c->data_in = in->port;
    c->data_out = out->port;
    c->notification = n->port;
    nx_request_initialize(&c->rx.base);
    nx_request_initialize(&c->tx.base);
    nx_request_initialize(&c->notify.base);
    nx_request_initialize(&c->reply.base);
    return NX_SUCCESS;
}
nx_result_t nx_gd_cdc_init(nx_gd_cdc_t* c, const nx_usb_device_profile_t* p,
                           const nx_usb_activation_port_t* a) {
    return nx_gd_cdc_init_dual(c, p, NULL, a);
}
nx_result_t nx_gd_cdc_step(nx_gd_cdc_t* c) {
    if (!c || !c->profile)
        return NX_ERROR_STATE;
    nx_result_t r = nx_usb_device_service(c->profile->port);
    if (r != NX_SUCCESS)
        return r;
    nx_usb_device_state_t s;
    r = nx_usb_device_state(c->profile->port, &s);
    if (r != NX_SUCCESS || s.closing || !s.started)
        return NX_ERROR_STATE;
    nx_time_us_t end;
    if (nx_deadline_finite_after(nx_time_now_us(), 200000, &end) != NX_SUCCESS)
        return NX_ERROR_TIMEOUT;
    if (!s.address && c->configured) {
        c->configured = 0;
        c->desired = 0;
        c->transition = 0;
        c->moving = true;
    }
    if (c->dual_speed) {
        if (s.speed == NX_USB_DEVICE_SPEED_UNKNOWN && !c->moving)
            return NX_SUCCESS;
        c->packet_bytes = s.speed == NX_USB_DEVICE_HIGH_SPEED ? 512U : 64U;
    }
    if (c->class_active) {
        (void)nx_usb_acm_step(&c->acm);
        nx_usb_acm_snapshot_t acm;
        if (nx_usb_acm_snapshot(&c->acm, &acm) != NX_SUCCESS)
            return NX_ERROR_STATE;
        c->class_active = acm.active;
        if (acm.active) {
            nx_usb_acm_pending_t pending;
            if (nx_usb_acm_pending(&c->acm, &pending) == NX_SUCCESS) {
                r = nx_usb_acm_approve(&c->acm, pending.epoch, true);
                if (r != NX_SUCCESS && r != NX_ERROR_BUSY &&
                    r != NX_ERROR_STATE)
                    return r;
            }
        }
    } else {
        (void)nx_usb_control_step(&c->standard);
        nx_usb_control_snapshot_t snap;
        if (nx_usb_control_snapshot(&c->standard, &snap) != NX_SUCCESS ||
            snap.phase == NX_USB_CONTROL_NEEDS_DEVICE_STOP)
            return NX_ERROR_STATE;
        if (c->moving) {
            r = configure(c, &s, end);
            if (r != NX_SUCCESS && r != NX_ERROR_BUSY && r != NX_ERROR_STATE)
                return r;
        }
        if (!c->moving && !snap.outer_active && s.control_pending &&
            s.epoch != c->handled) {
            c->handled = s.epoch;
            if ((s.setup.request_type & 0x60U) == 0x20U && c->configured) {
                r = nx_usb_acm_begin(&c->acm, s.epoch, end);
                c->class_active = r == NX_SUCCESS;
                if (r == NX_ERROR_UNSUPPORTED || r == NX_ERROR_INVALID)
                    r = NX_SUCCESS;
            } else
                r = standard(c, &s, end);
            if (r != NX_SUCCESS && r != NX_ERROR_STATE)
                return r;
        }
    }
    if (c->configured && !c->moving && !s.suspended) {
        r = notice(c);
        if (r == NX_SUCCESS)
            r = echo(c);
    }
    return r == NX_ERROR_BUSY ? NX_SUCCESS : r;
}
nx_result_t nx_gd_cdc_stop(nx_gd_cdc_t* c) {
    if (!c || !c->profile)
        return NX_ERROR_STATE;
    nx_result_t r = nx_usb_device_stop(c->profile->port);
    if (r != NX_SUCCESS)
        return r;
    (void)nx_usb_acm_step(&c->acm);
    (void)nx_usb_control_step(&c->standard);
    if (borrowed(&c->rx.base) || borrowed(&c->tx.base) ||
        borrowed(&c->notify.base) || borrowed(&c->reply.base))
        return NX_ERROR_BUSY;
    nx_usb_acm_snapshot_t state;
    if (nx_usb_acm_snapshot(&c->acm, &state) != NX_SUCCESS || state.active)
        return NX_ERROR_BUSY;
    *c = (nx_gd_cdc_t){0};
    return NX_SUCCESS;
}
