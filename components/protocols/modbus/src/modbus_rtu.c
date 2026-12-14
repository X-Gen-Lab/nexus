/**
 * \file            modbus_rtu.c
 * \brief           Bounded Modbus RTU core and explicit RS485 ports
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-09
 *
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/components/modbus_rtu.h"
#include "nexus/core/time.h"
#include "register_pdu.h"

#include <string.h>

/* Private cleanup cursor. A completed port effect must never be retried. */
enum { PORT_SETTLED, PORT_RESTORE_RX, PORT_ABORT };

/** \brief Compute the standard wire CRC without allocations. */
uint16_t nx_modbus_crc16(const uint8_t* bytes, size_t length) {
    uint16_t crc = UINT16_C(0xffff);
    if (bytes == NULL && length != 0) {
        return 0;
    }
    for (size_t i = 0; i < length; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (uint16_t)((crc >> 1) ^ ((crc & 1u) ? 0xa001u : 0u));
        }
    }
    return crc;
}

/** \brief Copy explicit ports and establish receive silence. */
bool nx_modbus_rtu_init(nx_modbus_rtu_t* s, const nx_modbus_config_t* c) {
    if (s == NULL || c == NULL || c == &s->config ||
        s->state == NX_MODBUS_LINK_BUSY ||
        (s->initialized && s->state == NX_MODBUS_LINK_FAULTED) ||
        c->address == 0 || c->address > 247 || c->baudrate < 300 ||
        c->baudrate > 4000000 || c->bits_per_character < 10 ||
        c->bits_per_character > 12 || c->tx_timeout_us == 0 ||
        c->abort_timeout_us == 0 || c->registers.read == NULL ||
        c->registers.authorize_write == NULL ||
        c->registers.write_atomic == NULL || c->port.now_us == NULL ||
        c->port.direction == NULL || c->port.write == NULL ||
        c->port.drain == NULL || c->port.abort_and_settle == NULL) {
        return false;
    }
    memset(s, 0, sizeof(*s));
    s->state = NX_MODBUS_LINK_BUSY;
    s->config = *c;
    if (c->baudrate > 19200) {
        s->t1_5_us = 750;
        s->t3_5_us = 1750;
    } else {
        const uint32_t numerator = (uint32_t)c->bits_per_character * 500000u;
        s->t1_5_us = (numerator * 3u + c->baudrate - 1u) / c->baudrate;
        s->t3_5_us = (numerator * 7u + c->baudrate - 1u) / c->baudrate;
    }
    /* The initial electrical direction is part of initialization. */
    if (!s->config.port.direction(s->config.port.context, false)) {
        s->state = NX_MODBUS_LINK_FAULTED;
        return false;
    }
    s->last_event_us = s->config.port.now_us(s->config.port.context);
    if (s->last_event_us == NX_DEADLINE_NEVER) {
        ++s->counters.clock_errors;
        s->state = NX_MODBUS_LINK_FAULTED;
        return false;
    }
    s->last_byte_us = s->last_event_us;
    s->state = NX_MODBUS_RX_DISCARD; /* Require initial bus silence. */
    s->initialized = true;
    return true;
}

/** \brief Preserve the domain high-water mark across failed reads and retries.
 */
static bool observe(nx_modbus_rtu_t* s, uint64_t now) {
    if (now == NX_DEADLINE_NEVER || now < s->last_event_us) {
        ++s->counters.clock_errors;
        return false;
    }
    s->last_event_us = now;
    return true;
}

enum receive_event { RX_BYTE, RX_POLL, RX_ERROR };

/** \brief Reacquire silence after a byte with unknown arrival time. */
static bool receive_at(nx_modbus_rtu_t* s, uint64_t now,
                       enum receive_event event) {
    if (s == NULL || !s->initialized || s->state == NX_MODBUS_LINK_FAULTED ||
        s->state == NX_MODBUS_LINK_BUSY) {
        return false;
    }
    const bool valid = observe(s, now);
    if (!valid || event == RX_ERROR) {
        if (event == RX_ERROR) {
            ++s->counters.overflows;
        }
        if (event != RX_POLL) {
            s->last_byte_us = valid ? now : NX_DEADLINE_NEVER;
        }
        s->rx_length = 0;
        s->state = NX_MODBUS_RX_DISCARD;
        return false;
    }
    if (s->last_byte_us == NX_DEADLINE_NEVER) {
        /* The first trusted sample starts a new silence interval. */
        s->last_byte_us = now;
    }
    return true;
}

/** \brief Validate RTU framing, then use the shared register PDU engine. */
static void decode_frame(nx_modbus_rtu_t* s) {
    ++s->counters.frames;
    s->tx_length = 0;
    if (s->rx_length < 4) {
        return;
    }
    const uint16_t payload = (uint16_t)(s->rx_length - 2U);
    const uint16_t expected = nx_modbus_crc16(s->rx, payload);
    const uint16_t received =
        (uint16_t)(s->rx[payload] | ((uint16_t)s->rx[payload + 1] << 8));
    if (expected != received) {
        ++s->counters.crc_errors;
        return;
    }
    const bool broadcast = s->rx[0] == 0;
    if ((!broadcast && s->rx[0] != s->config.address) ||
        (broadcast && s->rx[1] != 6 && s->rx[1] != 16)) {
        return;
    }
    ++s->counters.accepted;
    if (broadcast) {
        ++s->counters.broadcasts;
    }
    s->tx[0] = s->config.address;
    size_t response = nx_modbus_register_pdu(
        &s->config.registers, s->rx + 1, payload - 1U, s->tx + 1, s->values);
    if ((s->tx[1] & 0x80U) != 0) {
        ++s->counters.exceptions;
    }
    if (!broadcast) {
        s->tx_length = (uint16_t)(response + 1U);
        uint16_t crc = nx_modbus_crc16(s->tx, s->tx_length);
        s->tx[s->tx_length++] = (uint8_t)crc;
        s->tx[s->tx_length++] = (uint8_t)(crc >> 8);
    }
}

/** \brief Sample the same domain used for RX captures and both port budgets. */
static bool sample(nx_modbus_rtu_t* s) {
    return observe(s, s->config.port.now_us(s->config.port.context));
}

/** \brief Admit a finite wait only if its end is representable. */
static nx_result_t port_deadline(nx_modbus_rtu_t* s, uint32_t budget,
                                 nx_time_us_t* deadline) {
    if (!sample(s)) {
        return NX_ERROR_STATE;
    }
    return nx_deadline_finite_after(s->last_event_us, budget, deadline);
}

/** \brief Check elapsed time between callbacks, including at completion. */
static nx_result_t check_deadline(nx_modbus_rtu_t* s, nx_time_us_t deadline) {
    if (!sample(s)) {
        return NX_ERROR_STATE;
    }
    return nx_deadline_expired(deadline, s->last_event_us) ? NX_ERROR_TIMEOUT
                                                           : NX_SUCCESS;
}

/** \brief Only a timely drain completes a normal write, even on late success.
 */
static nx_result_t send_reply(nx_modbus_rtu_t* s, nx_time_us_t deadline) {
    nx_modbus_rs485_port_t* p = &s->config.port;
    s->cleanup_step = PORT_RESTORE_RX;
    if (!p->direction(p->context, true)) {
        return NX_ERROR_IO;
    }
    nx_result_t result = check_deadline(s, deadline);
    if (result != NX_SUCCESS) {
        return result;
    }
    s->cleanup_step = PORT_ABORT;
    if (!p->write(p->context, s->tx, s->tx_length, deadline)) {
        return NX_ERROR_IO;
    }
    result = check_deadline(s, deadline);
    if (result != NX_SUCCESS) {
        return result;
    }
    if (!p->drain(p->context, deadline)) {
        return NX_ERROR_IO;
    }
    result = check_deadline(s, deadline);
    if (result == NX_SUCCESS) {
        s->cleanup_step = PORT_RESTORE_RX;
    }
    return result;
}

/** \brief Retry only outstanding effects, with a fresh budget for each abort.
 */
static nx_result_t settle(nx_modbus_rtu_t* s, bool stopping) {
    nx_modbus_rs485_port_t* p = &s->config.port;
    if (s->cleanup_step == PORT_ABORT) {
        nx_time_us_t deadline;
        nx_result_t result =
            port_deadline(s, s->config.abort_timeout_us, &deadline);
        if (result != NX_SUCCESS) {
            return result;
        }
        if (!p->abort_and_settle(p->context, deadline)) {
            return NX_ERROR_IO;
        }
        /* Even a late return proves physical settlement, but must not
         * silently reopen admission or switch DE on this failed attempt. */
        s->cleanup_step = PORT_RESTORE_RX;
        result = check_deadline(s, deadline);
        if (result != NX_SUCCESS) {
            return result;
        }
    }
    if (s->cleanup_step == PORT_RESTORE_RX) {
        if (!p->direction(p->context, false)) {
            return NX_ERROR_IO;
        }
        s->cleanup_step = PORT_SETTLED;
    }
    /* Silence starts after physical turnaround, never at submission. */
    return stopping || sample(s) ? NX_SUCCESS : NX_ERROR_STATE;
}

/** \brief Keep the original error and all storage until cleanup succeeds. */
static bool finish_port(nx_modbus_rtu_t* s, bool stopping) {
    s->cleanup = settle(s, stopping);
    if (s->cleanup != NX_SUCCESS) {
        s->state = NX_MODBUS_LINK_FAULTED;
        return false;
    }
    s->tx_length = 0;
    s->rx_length = 0;
    s->last_byte_us = s->last_event_us;
    s->state = stopping ? NX_MODBUS_RX_IDLE : NX_MODBUS_RX_DISCARD;
    s->initialized = !stopping;
    return true;
}

/** \brief Reject an unrepresentable deadline before acquiring DE or TX. */
static bool finish_frame(nx_modbus_rtu_t* s) {
    s->state = NX_MODBUS_LINK_BUSY;
    decode_frame(s);
    s->rx_length = 0;
    if (s->tx_length == 0) {
        s->state = NX_MODBUS_RX_IDLE;
        return true;
    }
    nx_time_us_t deadline;
    s->primary = port_deadline(s, s->config.tx_timeout_us, &deadline);
    if (s->primary != NX_SUCCESS) {
        s->state = NX_MODBUS_LINK_FAULTED;
    } else {
        s->primary = send_reply(s, deadline);
        if (finish_port(s, false) && s->primary == NX_SUCCESS) {
            return true;
        }
    }
    ++s->counters.tx_errors;
    return false;
}

/** \brief Feed one captured byte and enforce RTU framing. */
bool nx_modbus_rtu_feed(nx_modbus_rtu_t* s, uint8_t byte, uint64_t arrival) {
    if (!receive_at(s, arrival, RX_BYTE)) {
        return false;
    }
    if (s->state != NX_MODBUS_RX_IDLE) {
        const uint64_t gap = arrival - s->last_byte_us;
        if (gap >= s->t3_5_us) {
            if (s->state == NX_MODBUS_RX_FRAME) {
                /* Silence must be serviced by poll before the next request.
                 * Starting a reply after receiving a new byte would collide
                 * on a half-duplex wire. Drop the unserviced old frame. */
                ++s->counters.timing_errors;
                s->rx_length = 0;
            }
            s->state = NX_MODBUS_RX_IDLE;
        } else if (s->state == NX_MODBUS_RX_DISCARD || gap > s->t1_5_us) {
            if (s->state != NX_MODBUS_RX_DISCARD) {
                ++s->counters.timing_errors;
            }
            s->state = NX_MODBUS_RX_DISCARD;
            s->rx_length = 0;
            s->last_byte_us = arrival;
            return false;
        }
    }
    s->last_byte_us = arrival;
    if (s->rx_length == NX_MODBUS_ADU_MAX) {
        ++s->counters.overflows;
        s->state = NX_MODBUS_RX_DISCARD;
        s->rx_length = 0;
        return false;
    }
    s->rx[s->rx_length++] = byte;
    s->state = NX_MODBUS_RX_FRAME;
    return true;
}

/** \brief Service explicit frame timing and response transport. */
bool nx_modbus_rtu_poll(nx_modbus_rtu_t* s, uint64_t now) {
    if (!receive_at(s, now, RX_POLL)) {
        return false;
    }
    if (s->state != NX_MODBUS_RX_IDLE && now - s->last_byte_us >= s->t3_5_us) {
        if (s->state == NX_MODBUS_RX_FRAME) {
            return finish_frame(s);
        }
        s->state = NX_MODBUS_RX_IDLE;
    }
    return true;
}

/** \brief Drop an invalid receive frame without releasing TX. */
void nx_modbus_rtu_rx_error(nx_modbus_rtu_t* s, uint64_t now) {
    (void)receive_at(s, now, RX_ERROR);
}

/** \brief Check a live port explicitly or resume its unfinished cleanup. */
static bool maintain(nx_modbus_rtu_t* s, bool stopping) {
    if (s == NULL || !s->initialized || s->state == NX_MODBUS_LINK_BUSY) {
        return false;
    }
    if (s->state != NX_MODBUS_LINK_FAULTED) {
        s->cleanup_step = PORT_ABORT;
    }
    s->state = NX_MODBUS_LINK_BUSY;
    return finish_port(s, stopping);
}

/** \brief Settle the real port before returning to receive. */
bool nx_modbus_rtu_recover(nx_modbus_rtu_t* s) {
    return maintain(s, false);
}

/** \brief Settle retained transport use before dropping protocol storage. */
bool nx_modbus_rtu_stop(nx_modbus_rtu_t* server) {
    return maintain(server, true);
}
