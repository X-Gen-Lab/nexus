/**
 * \file            usb_msc.c
 * \brief           Serialized USB BOT and a read-only SCSI block device
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/components/usb_msc.h"
#include "nexus/arch/arch.h"
#include <string.h>

enum {
    MSC_BLOCK_BYTES = 512U,
    MSC_CBW_BYTES = 31U,
    MSC_CSW_BYTES = 13U,
    MSC_IN = 1U,
    MSC_OUT = 2U,
    MSC_BOTH = MSC_IN | MSC_OUT,
    MSC_PASS = 0U,
    MSC_FAIL = 1U,
    MSC_PHASE_ERROR = 2U
};

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static uint32_t little32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8U | (uint32_t)p[2] << 16U |
           (uint32_t)p[3] << 24U;
}
static uint32_t big32(const uint8_t* p) {
    return (uint32_t)p[3] | (uint32_t)p[2] << 8U | (uint32_t)p[1] << 16U |
           (uint32_t)p[0] << 24U;
}
static void put32(uint8_t* p, uint32_t value, bool big) {
    for (unsigned i = 0U; i < 4U; ++i)
        p[big ? 3U - i : i] = (uint8_t)(value >> (i * 8U));
}
static const nx_block_geometry_t* geometry(const nx_block_port_t* medium) {
    if (nx_block_port_state(medium) != NX_BLOCK_READY || !medium->ops->read)
        return NULL;
    const nx_block_geometry_t* g = nx_block_port_geometry(medium);
    return g && g->block_bytes == MSC_BLOCK_BYTES && g->block_count &&
                   g->block_count <= UINT32_MAX && g->buffer_alignment &&
                   (g->buffer_alignment & (g->buffer_alignment - 1U)) == 0U
               ? g
               : NULL;
}
static bool overlaps(const void* a, size_t an, const void* b, size_t bn) {
    const uintptr_t x = (uintptr_t)a, y = (uintptr_t)b;
    return x <= UINTPTR_MAX - an && y <= UINTPTR_MAX - bn
               ? x < y + bn && y < x + an
               : true;
}
static bool distinct(const void* data, size_t bytes,
                     const nx_usb_device_profile_t* profile,
                     const nx_block_port_t* medium,
                     const nx_block_geometry_t* g) {
    if (overlaps(data, bytes, profile, sizeof(*profile)) ||
        overlaps(data, bytes, profile->endpoints,
                 profile->endpoint_count * sizeof(*profile->endpoints)) ||
        overlaps(data, bytes, profile->port, sizeof(*profile->port)) ||
        overlaps(data, bytes, profile->port->ops,
                 sizeof(*profile->port->ops)) ||
        overlaps(data, bytes, medium, sizeof(*medium)) ||
        overlaps(data, bytes, medium->ops, sizeof(*medium->ops)) ||
        overlaps(data, bytes, g, sizeof(*g)))
        return false;
    for (size_t i = 0U; i < profile->endpoint_count; ++i) {
        const nx_usb_endpoint_port_t* ep = profile->endpoints[i].port;
        if (overlaps(data, bytes, ep, sizeof(*ep)) ||
            overlaps(data, bytes, ep->ops, sizeof(*ep->ops)))
            return false;
    }
    return true;
}
nx_result_t nx_usb_msc_initialize(nx_usb_msc_t* m,
                                  const nx_usb_device_profile_t* p,
                                  const nx_block_port_t* media, uint8_t* sector,
                                  size_t capacity, uint32_t timeout_us) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!m || (uintptr_t)m % _Alignof(nx_usb_msc_t) || !sector ||
        capacity < MSC_BLOCK_BYTES || !timeout_us ||
        overlaps(m, sizeof(*m), sector, MSC_BLOCK_BYTES) ||
        nx_usb_profile_validate(p) != NX_SUCCESS ||
        p->speed != NX_USB_PROFILE_FULL_SPEED || p->endpoint_count != 4U)
        return NX_ERROR_INVALID;
    if (m->in)
        return NX_ERROR_BUSY;
    const nx_usb_endpoint_profile_t *in = nx_usb_profile_endpoint(p, 1U, true),
                                    *out =
                                        nx_usb_profile_endpoint(p, 1U, false);
    const nx_block_geometry_t* g = geometry(media);
    if (!in || !out || in->transfer != NX_USB_PROFILE_BULK ||
        out->transfer != NX_USB_PROFILE_BULK || in->max_packet != 64U ||
        out->max_packet != 64U || !g ||
        (uintptr_t)sector % g->buffer_alignment ||
        !distinct(m, sizeof(*m), p, media, g) ||
        !distinct(sector, MSC_BLOCK_BYTES, p, media, g))
        return NX_ERROR_INVALID;
    *m = (nx_usb_msc_t){.in = in->port,
                        .out = out->port,
                        .media = media,
                        .sector = sector,
                        .timeout_us = timeout_us};
    nx_request_initialize(&m->packet.base);
    return NX_SUCCESS;
}
static void sense(nx_usb_msc_t* m, uint8_t key, uint8_t code) {
    m->sense_key = key;
    m->sense_code = code;
    m->status = MSC_FAIL;
}
/* Return the device-intended IN byte count. Failed commands have no data. */
static uint32_t command(nx_usb_msc_t* m, const uint8_t* cdb, uint8_t size) {
    static const uint8_t inquiry[36] = {
        0,   0x80, 4,   2,   31,  0,   0,   0,   'N', 'e', 'x', 'u',
        's', ' ',  ' ', ' ', 'R', 'e', 'a', 'd', '-', 'o', 'n', 'l',
        'y', ' ',  'D', 'i', 's', 'k', ' ', ' ', '0', '0', '0', '1'};
    const nx_block_geometry_t* g;
    uint32_t count;
    switch (cdb[0]) {
        case 0x12U: /* INQUIRY */
            if (size != 6U || cdb[1] || cdb[2] || cdb[3])
                break;
            memcpy(m->wire, inquiry, sizeof(inquiry));
            return cdb[4] < sizeof(inquiry) ? cdb[4] : sizeof(inquiry);
        case 0x03U: /* REQUEST SENSE */
            if (size != 6U || cdb[1] || cdb[2] || cdb[3])
                break;
            memset(m->wire, 0, 18U);
            m->wire[0] = 0x70U;
            m->wire[2] = m->sense_key;
            m->wire[7] = 10U;
            m->wire[12] = m->sense_code;
            m->clear_sense = true;
            return cdb[4] < 18U ? cdb[4] : 18U;
        case 0x00U: /* TEST UNIT READY */
            if (size != 6U || cdb[1] || cdb[2] || cdb[3] || cdb[4])
                break;
            if (!geometry(m->media))
                sense(m, 2U, 0x3aU);
            return 0U;
        case 0x1aU: /* MODE SENSE(6), current values, all pages, no descriptors
                     */
            if (size != 6U || (cdb[1] & ~0x08U) || cdb[2] != 0x3fU || cdb[3])
                break;
            memcpy(m->wire, (const uint8_t[]){3U, 0U, 0x80U, 0U}, 4U);
            return cdb[4] < 4U ? cdb[4] : 4U;
        case 0x25U: /* READ CAPACITY(10), no PMI */
            if (size != 10U || cdb[1] || big32(cdb + 2U) || cdb[6] || cdb[7] ||
                cdb[8])
                break;
            g = geometry(m->media);
            if (!g) {
                sense(m, 2U, 0x3aU);
                return 0U;
            }
            put32(m->wire, (uint32_t)(g->block_count - 1U), true);
            put32(m->wire + 4U, MSC_BLOCK_BYTES, true);
            return 8U;
        case 0x28U: /* READ(10), one sector of staging for the entire command */
            if (size != 10U || cdb[1] || cdb[6])
                break;
            count = (uint32_t)cdb[7] * 256U + cdb[8];
            if (!count)
                return 0U;
            g = geometry(m->media);
            if (!g) {
                sense(m, 2U, 0x3aU);
                return 0U;
            }
            m->lba = big32(cdb + 2U);
            if ((uint64_t)m->lba >= g->block_count ||
                count > g->block_count - m->lba) {
                sense(m, 5U, 0x21U);
                return 0U;
            }
            m->sectors = true;
            return count * MSC_BLOCK_BYTES;
        case 0x2aU: /* WRITE(10) */
            if (size != 10U)
                break;
            sense(m, 7U, 0x27U);
            return 0U;
        default:
            sense(m, 5U, 0x20U);
            return 0U;
    }
    sense(m, 5U, 0x24U);
    return 0U;
}
static void require_reset(nx_usb_msc_t* m) {
    m->halt_pending = MSC_BOTH;
    m->phase = NX_USB_MSC_RECOVERY;
    m->clear_needed = 0U;
    m->reset_seen = false;
}
static nx_result_t reset_command(nx_usb_msc_t* m, size_t count) {
    if (count != MSC_CBW_BYTES || little32(m->wire) != UINT32_C(0x43425355) ||
        (m->wire[12] & 0x7fU) || m->wire[13] != 0U || m->wire[14] == 0U ||
        m->wire[14] > 16U) {
        require_reset(m);
        return NX_SUCCESS;
    }
    m->tag = little32(m->wire + 4U);
    m->residue = little32(m->wire + 8U);
    const bool host_in = m->wire[12] == 0x80U;
    const uint8_t size = m->wire[14];
    uint8_t cdb[16];
    memcpy(cdb, m->wire + 15U, sizeof(cdb));
    m->status = MSC_PASS;
    m->offset = 0U;
    m->sectors = m->clear_sense = m->loaded = false;
    nx_result_t r =
        nx_deadline_finite_after(nx_time_now_us(), m->timeout_us, &m->deadline);
    if (r != NX_SUCCESS)
        return r;
    const uint32_t device_in = command(m, cdb, size);
    /* BOT cases cover Dn/Di. A rejected write has no device data stage. */
    m->phase_error = device_in != 0U && (!host_in || m->residue < device_in);
    m->bytes_left = m->phase_error ? 0U : device_in;
    m->terminate = host_in && m->residue > m->bytes_left;
    if (!m->bytes_left) {
        if (m->residue)
            m->halt_pending = host_in ? MSC_IN : MSC_OUT;
        m->phase = NX_USB_MSC_STATUS;
    } else
        m->phase = NX_USB_MSC_DATA_IN;
    return NX_SUCCESS;
}
static nx_result_t stall(nx_usb_msc_t* m, bool in, bool enabled) {
    nx_result_t r = nx_usb_endpoint_stall(in ? m->in : m->out, enabled);
    if (r == NX_SUCCESS) {
        const uint8_t bit = in ? MSC_IN : MSC_OUT;
        if (enabled)
            m->halted |= bit;
        else
            m->halted &= (uint8_t)~bit;
    }
    return r;
}
static nx_result_t queue(nx_usb_msc_t* m, bool in, const uint8_t* bytes,
                         size_t length, nx_time_us_t end) {
    nx_result_t r =
        in ? nx_usb_in_prepare(&m->packet, bytes, length, NX_USB_DATA, 0U, end)
           : nx_usb_out_prepare(&m->packet, m->wire, length, NX_USB_DATA, 0U,
                                end);
    if (r == NX_SUCCESS)
        r = nx_usb_endpoint_submit(in ? m->in : m->out, &m->packet);
    if (r == NX_SUCCESS) {
        m->pending = true;
        m->length = (uint16_t)length;
    } else if (in && r != NX_ERROR_BUSY) {
        require_reset(m);
    }
    return r;
}
static nx_result_t settled(nx_usb_msc_t* m) {
    nx_result_t wire;
    size_t bytes;
    nx_result_t r = nx_request_result(&m->packet.base, &wire, &bytes);
    if (r != NX_SUCCESS)
        return r;
    m->pending = false;
    if (wire != NX_SUCCESS) {
        require_reset(m);
        return wire;
    }
    if (m->phase == NX_USB_MSC_COMMAND)
        return reset_command(m, bytes);
    if (bytes != m->length) {
        require_reset(m);
        return NX_ERROR_IO;
    }
    if (m->phase == NX_USB_MSC_DATA_IN) {
        m->residue -= (uint32_t)bytes;
        m->bytes_left -= (uint32_t)bytes;
        m->offset += (uint16_t)bytes;
        if (m->sectors && m->offset == MSC_BLOCK_BYTES) {
            ++m->lba;
            m->offset = 0U;
            m->loaded = false;
        }
        if (m->bytes_left == 0U) {
            m->phase = NX_USB_MSC_STATUS;
            m->halt_pending = m->terminate ? MSC_IN : 0U;
        }
        return NX_SUCCESS;
    }
    if (m->clear_sense && !m->phase_error && m->status == MSC_PASS)
        m->sense_key = m->sense_code = 0U;
    m->phase = m->phase_error ? NX_USB_MSC_RECOVERY : NX_USB_MSC_COMMAND;
    m->reset_seen = false;
    return NX_SUCCESS;
}
nx_result_t nx_usb_msc_step(nx_usb_msc_t* m) {
    if (!m || !m->in)
        return NX_ERROR_STATE;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (m->pending)
        return nx_request_state(&m->packet.base) == NX_REQUEST_SETTLED
                   ? settled(m)
                   : NX_SUCCESS;
    if (m->halt_pending) {
        const bool in = (m->halt_pending & MSC_IN) != 0U;
        const nx_result_t r = stall(m, in, true);
        if (r == NX_SUCCESS)
            m->halt_pending &= (uint8_t) ~(in ? MSC_IN : MSC_OUT);
        return r;
    }
    if (m->phase == NX_USB_MSC_RECOVERY)
        return NX_SUCCESS;
    if (m->phase != NX_USB_MSC_COMMAND &&
        nx_deadline_expired(m->deadline, nx_time_now_us())) {
        require_reset(m);
        return NX_ERROR_TIMEOUT;
    }
    if (m->phase == NX_USB_MSC_COMMAND)
        return m->halted & MSC_OUT
                   ? NX_SUCCESS
                   : queue(m, false, NULL, sizeof(m->wire), NX_DEADLINE_NEVER);
    if (m->halted & MSC_IN)
        return NX_SUCCESS;
    if (m->phase == NX_USB_MSC_STATUS) {
        put32(m->wire, UINT32_C(0x53425355), false);
        put32(m->wire + 4U, m->tag, false);
        put32(m->wire + 8U, m->residue, false);
        m->wire[12] = m->phase_error ? MSC_PHASE_ERROR : m->status;
        return queue(m, true, m->wire, MSC_CSW_BYTES, m->deadline);
    }
    if (m->sectors && !m->loaded) {
        const nx_block_io_result_t r = nx_block_port_read(
            m->media, m->lba, m->sector, MSC_BLOCK_BYTES, 1U, m->deadline);
        if (r.result != NX_SUCCESS || r.completed_blocks != 1U) {
            sense(m, 3U, 0x11U);
            m->halt_pending = MSC_IN;
            m->phase = NX_USB_MSC_STATUS;
            return NX_SUCCESS;
        }
        m->loaded = true;
    }
    const uint8_t* p = (m->sectors ? m->sector : m->wire) + m->offset;
    const size_t n =
        m->bytes_left < sizeof(m->wire) ? m->bytes_left : sizeof(m->wire);
    return queue(m, true, p, n, m->deadline);
}
nx_result_t nx_usb_msc_quiesce(nx_usb_msc_t* m) {
    if (!m || !m->in)
        return NX_ERROR_STATE;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!m->pending)
        return NX_SUCCESS;
    if (nx_request_state(&m->packet.base) == NX_REQUEST_SETTLED) {
        m->pending = false;
        return NX_SUCCESS;
    }
    const nx_usb_endpoint_port_t* p =
        m->phase == NX_USB_MSC_COMMAND ? m->out : m->in;
    nx_result_t r = nx_usb_endpoint_cancel(p, &m->packet);
    return r == NX_SUCCESS || r == NX_ERROR_BUSY || r == NX_ERROR_STATE
               ? NX_ERROR_BUSY
               : r;
}
nx_result_t nx_usb_msc_link_reset(nx_usb_msc_t* m) {
    const nx_result_t r = nx_usb_msc_quiesce(m);
    if (r == NX_SUCCESS) {
        m->phase = NX_USB_MSC_COMMAND;
        m->halted = m->clear_needed = m->halt_pending = 0U;
        m->reset_seen = false;
        m->sense_key = m->sense_code = 0U;
    }
    return r;
}
nx_result_t nx_usb_msc_reset(nx_usb_msc_t* m) {
    const nx_result_t r = nx_usb_msc_quiesce(m);
    if (r == NX_SUCCESS) {
        m->phase = NX_USB_MSC_RECOVERY;
        m->halt_pending = 0U;
        m->reset_seen = true;
        m->clear_needed = MSC_BOTH;
    }
    return r;
}
nx_result_t nx_usb_msc_halt(nx_usb_msc_t* m, bool in, bool value) {
    if (!m || !m->in)
        return NX_ERROR_STATE;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!value && m->phase == NX_USB_MSC_RECOVERY && !m->reset_seen)
        return NX_ERROR_STATE;
    const nx_result_t r = stall(m, in, value);
    if (r == NX_SUCCESS && !value && m->reset_seen) {
        m->clear_needed &= (uint8_t) ~(in ? MSC_IN : MSC_OUT);
        if (!m->clear_needed) {
            m->reset_seen = false;
            m->phase = NX_USB_MSC_COMMAND;
        }
    }
    return r;
}
bool nx_usb_msc_halted(const nx_usb_msc_t* m, bool in) {
    return m && (m->halted & (in ? MSC_IN : MSC_OUT)) != 0U;
}
