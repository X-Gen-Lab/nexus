/**
 * \file            master.c
 * \brief           GD32 I2C0 standard-mode polling transactions
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "master.h"
#include "dispatch_checks.h"
#include "nexus/arch/arch.h"
#if defined(GD32F470)
#include "gd32f4xx_i2c.h"
#elif defined(GD32F403)
#include "gd32f403_i2c.h"
#else
#error "Review the I2C register semantics before selecting this GD32 family"
#endif

#if defined(NX_GD32_SMBUS_HOST)
#include "nexus/soc/gd32_smbus_host.h"
#define IDLE_CONTROL (I2C_CTL0_I2CEN | I2C_CTL0_SMBEN | I2C_CTL0_SMBSEL)
#else
#define IDLE_CONTROL I2C_CTL0_I2CEN
#endif
static bool role_ready(uint32_t pclk) {
    if (I2C_CTL0(I2C0) != IDLE_CONTROL)
        return false;
#if defined(NX_GD32_SMBUS_HOST)
    return I2C_CTL1(I2C0) == pclk / 1000000U && I2C_SADDR1(I2C0) == 0U &&
           I2C_SADDR0(I2C0) == I2C_ADDFORMAT_7BITS;
#else
    (void)pclk;
    return true;
#endif
}
/** \brief Query errors before ready flags; arbitration loss precludes a STOP.
 */
static nx_result_t error_flags(uint32_t flags) {
    if (flags & I2C_STAT0_LOSTARB)
        return NX_ERROR_ARBITRATION;
#if defined(NX_GD32_SMBUS_HOST)
    if (flags & I2C_STAT0_SMBTO)
        return NX_ERROR_TIMEOUT;
#endif
    if (flags &
        (I2C_STAT0_BERR | I2C_STAT0_OUERR | I2C_STAT0_PECERR | I2C_STAT0_SMBTO))
        return NX_ERROR_IO;
    return (flags & I2C_STAT0_AERR) ? NX_ERROR_NACK : NX_SUCCESS;
}

/** \brief Allow legal clock stretching until the deadline; detect a stopped
 * timebase. */
typedef struct {
    nx_time_us_t previous;
    uint32_t unchanged;
} poll_clock_t;

static nx_result_t poll_time(poll_clock_t* clock, nx_time_us_t deadline) {
    nx_time_us_t now = nx_time_now_us();
    if (nx_deadline_expired(deadline, now))
        return NX_ERROR_TIMEOUT;
    if (now != clock->previous) {
        clock->previous = now;
        clock->unchanged = 0;
    } else if (++clock->unchanged >= 65536U) {
        return NX_ERROR_IO;
    }
    return NX_SUCCESS;
}

static nx_result_t wait_event(uint32_t flag, nx_time_us_t deadline) {
    poll_clock_t clock = {0};
    for (;;) {
#if defined(NX_GD32_SMBUS_HOST)
        if (!nx_gd32_i2c_route_ready())
            return NX_ERROR_IO;
#endif
        uint32_t flags = I2C_STAT0(I2C0);
        nx_result_t result = error_flags(flags);
        if (result == NX_SUCCESS)
            result = poll_time(&clock, deadline);
        if (result != NX_SUCCESS || (flags & flag))
            return result;
    }
}

/** \brief Wait for our STOP even if a NACK remains latched.
 */
static nx_result_t wait_stop(nx_time_us_t deadline, bool aborting) {
    poll_clock_t clock = {0};
    for (;;) {
#if defined(NX_GD32_SMBUS_HOST)
        if (!nx_gd32_i2c_route_ready())
            return NX_ERROR_IO;
#endif
        nx_result_t error = error_flags(I2C_STAT0(I2C0));
        if (error == NX_ERROR_ARBITRATION || (error != NX_SUCCESS && !aborting))
            return error;
        error = poll_time(&clock, deadline);
        if (error != NX_SUCCESS)
            return error;
        if (!(I2C_CTL0(I2C0) & (I2C_CTL0_START | I2C_CTL0_STOP)) &&
            !(I2C_STAT1(I2C0) & I2C_STAT1_MASTER)) {
            /* STOP can retire concurrently with an error. */
            error = error_flags(I2C_STAT0(I2C0));
            return aborting && error == NX_ERROR_NACK ? NX_SUCCESS : error;
        }
    }
}

/** \brief Reset acknowledgement and the local master, independently of peer
 * BUSY. */
bool nx_gd32_i2c_reset(void) {
    i2c_deinit(I2C0);
    nx_arch_dsb();
    return I2C_CTL0(I2C0) == 0U && I2C_CTL1(I2C0) == 0U &&
           !(I2C_STAT1(I2C0) & I2C_STAT1_MASTER) &&
           error_flags(I2C_STAT0(I2C0)) == NX_SUCCESS;
}

bool nx_gd32_i2c_configure(uint32_t pclk) {
    if (pclk != 8000000U && pclk != 16000000U)
        return false;
    uint32_t mhz = pclk / 1000000U;
    I2C_CTL1(I2C0) = mhz;
    I2C_CKCFG(I2C0) = pclk / 200000U;
    I2C_RT(I2C0) = mhz + 1U;
#if defined(NX_GD32_SMBUS_HOST)
    i2c_mode_addr_config(I2C0, I2C_SMBUSMODE_ENABLE, I2C_ADDFORMAT_7BITS, 0U);
    i2c_smbus_type_config(I2C0, I2C_SMBUS_HOST);
#else
    i2c_mode_addr_config(I2C0, I2C_I2CMODE_ENABLE, I2C_ADDFORMAT_7BITS, 0U);
#endif
    i2c_enable(I2C0);
    nx_arch_dsb();
    return role_ready(pclk) && I2C_CTL1(I2C0) == mhz &&
           I2C_CKCFG(I2C0) == pclk / 200000U && I2C_RT(I2C0) == mhz + 1U;
}

/** \brief POAP for two bytes must be selected BEFORE the corresponding START.
 */
static void start(const nx_i2c_message_t* message) {
    i2c_ackpos_config(I2C0, message->read && message->length == 2U
                                ? I2C_ACKPOS_NEXT
                                : I2C_ACKPOS_CURRENT);
    i2c_start_on_bus(I2C0);
}

/** \brief Final STOP or a repeated START belongs to the current receive tail.
 */
static void finish(const nx_i2c_message_t* next) {
    if (next)
        start(next);
    else
        i2c_stop_on_bus(I2C0);
}

/** \brief Each returned byte has already been copied out of the shift path. */
static void read_one(uint8_t** output, size_t* progress) {
    *(*output)++ = i2c_data_receive(I2C0);
    ++*progress;
}

/** \brief GD32 UM master receive Solution B, including the one- and two-byte
 * cases. */
static nx_result_t receive(const nx_i2c_message_t* message,
                           const nx_i2c_message_t* next, nx_time_us_t deadline,
                           size_t* progress) {
    size_t left = message->length;
    uint8_t* output = message->buffer.rx;
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    if (left <= 2U)
        i2c_ack_config(I2C0, I2C_ACK_DISABLE);
    i2c_flag_clear(I2C0, I2C_FLAG_ADDSEND);
    if (left == 1U)
        finish(next);
    nx_arch_irq_restore(mask);
    if (left == 1U) {
        nx_result_t result = wait_event(I2C_STAT0_RBNE, deadline);
        if (result == NX_SUCCESS)
            read_one(&output, progress);
        return result;
    }
    while (left > 3U) {
        nx_result_t result = wait_event(I2C_STAT0_RBNE, deadline);
        if (result != NX_SUCCESS)
            return result;
        read_one(&output, progress);
        --left;
    }
    if (left == 3U) {
        nx_result_t result = wait_event(I2C_STAT0_BTC, deadline);
        if (result != NX_SUCCESS)
            return result;
        mask = nx_arch_irq_save();
        i2c_ack_config(I2C0, I2C_ACK_DISABLE);
        read_one(&output, progress);
        nx_arch_irq_restore(mask);
    }
    nx_result_t result = wait_event(I2C_STAT0_BTC, deadline);
    if (result != NX_SUCCESS)
        return result;
    mask = nx_arch_irq_save();
    finish(next);
    read_one(&output, progress);
    read_one(&output, progress);
    nx_arch_irq_restore(mask);
    return NX_SUCCESS;
}

/** \brief Count transmitted data only after the byte and its ACK complete. */
static nx_result_t transmit(const nx_i2c_message_t* message,
                            const nx_i2c_message_t* next, nx_time_us_t deadline,
                            size_t* progress) {
    i2c_flag_clear(I2C0, I2C_FLAG_ADDSEND);
    for (size_t i = 0; i < message->length; ++i) {
        nx_result_t result = wait_event(I2C_STAT0_TBE, deadline);
        if (result != NX_SUCCESS)
            return result;
        i2c_data_transmit(I2C0, message->buffer.tx[i]);
        result = wait_event(I2C_STAT0_BTC, deadline);
        if (result != NX_SUCCESS)
            return result;
        ++*progress;
    }
    /* A completed data byte alone does not authorize a STOP or restart. */
    if (!(I2C_STAT1(I2C0) & I2C_STAT1_MASTER))
        return NX_ERROR_IO;
    finish(next);
    return NX_SUCCESS;
}

/** \brief Protect all owner, descriptor and peripheral storage before
 * admission. */
static bool allowed(const nx_gd32_i2c_endpoint_t* endpoint, const void* data,
                    size_t bytes, size_t alignment) {
    return nx_io_dispatch_span(data, bytes, alignment) &&
           !nx_io_dispatch_overlap(data, bytes, endpoint, sizeof(*endpoint)) &&
           !nx_io_dispatch_overlap(data, bytes, endpoint->port,
                                   sizeof(*endpoint->port)) &&
           !nx_io_dispatch_overlap(data, bytes, (const void*)(uintptr_t)I2C0,
                                   0x400U) &&
           nx_gd32_i2c_outside_mmio(data, bytes);
}

/** \brief Apply the public bounded message contract after protecting the
 * descriptor array. */
static nx_result_t validate(const nx_gd32_i2c_endpoint_t* endpoint,
                            nx_i2c_message_t* messages, size_t count,
                            size_t* progress) {
    if (!count || count > SIZE_MAX / sizeof(*messages))
        return NX_ERROR_INVALID;
    if (count > nx_i2c_bounded_limits.max_messages)
        return NX_ERROR_UNSUPPORTED;
    size_t span = count * sizeof(*messages);
    if (!allowed(endpoint, messages, span, _Alignof(nx_i2c_message_t)) ||
        !allowed(endpoint, progress, sizeof(*progress), _Alignof(size_t)) ||
        nx_io_dispatch_overlap(messages, span, progress, sizeof(*progress)))
        return NX_ERROR_INVALID;
    nx_i2c_request_t request = {.messages = messages, .count = count};
    nx_result_t result =
        nx_i2c_request_validate_limits(&request, &nx_i2c_bounded_limits);
    if (result != NX_SUCCESS)
        return result;
    for (size_t i = 0; i < count; ++i) {
        const void* p = nx_i2c_message_data(messages + i);
        if (!allowed(endpoint, p, messages[i].length, 1U) ||
            nx_io_dispatch_overlap(p, messages[i].length, progress,
                                   sizeof(*progress)))
            return NX_ERROR_INVALID;
    }
    return NX_SUCCESS;
}

/** \brief Retry local timing and observe pads before reopening a failed bus. */
static nx_result_t recover(void* context) {
    nx_gd32_i2c_t* port = context;
    if (!port || !port->ready)
        return NX_ERROR_STATE;
    if (nx_arch_in_isr() || nx_arch_irq_is_masked() || !nx_arch_is_privileged())
        return NX_ERROR_CONTEXT;
    if (port->active)
        return NX_ERROR_BUSY;
    port->fault = true;
    if (!nx_gd32_i2c_route_ready() || !nx_gd32_i2c_reset() ||
        !nx_gd32_i2c_configure(port->pclk_hz))
        return NX_ERROR_IO;
    if ((I2C_STAT1(I2C0) & I2C_STAT1_I2CBSY) || !nx_gd32_i2c_lines_high())
        return NX_ERROR_BUSY;
    port->fault = false;
    return NX_SUCCESS;
}

/** \brief Reopen only a retired address phase with no residual error. */
static nx_result_t release_address_nack(uint32_t pclk) {
    if (!nx_gd32_i2c_route_ready())
        return NX_ERROR_IO;
    /* STAT0 is W0C. An SPL read-modify-write could erase a concurrent
     * bus error, arbitration loss or SMBus alert along with AERR. */
    I2C_STAT0(I2C0) = I2C_STAT0_BERR | I2C_STAT0_LOSTARB | I2C_STAT0_OUERR |
                      I2C_STAT0_PECERR | I2C_STAT0_SMBTO | I2C_STAT0_SMBALT;
    i2c_ack_config(I2C0, I2C_ACK_DISABLE);
    i2c_ackpos_config(I2C0, I2C_ACKPOS_CURRENT);
    nx_arch_dsb();
    if (!nx_gd32_i2c_route_ready() || !role_ready(pclk) ||
        (I2C_STAT1(I2C0) & I2C_STAT1_MASTER))
        return NX_ERROR_IO;
    nx_result_t result = error_flags(I2C_STAT0(I2C0));
    return result == NX_ERROR_NACK ? NX_ERROR_IO : result;
}

/** \brief Only the owner can send STOP. A data abort can retain pipeline
 * state, so it still requires explicit local recovery. Never replay data. */
static nx_result_t abort_message(nx_gd32_i2c_t* port, nx_result_t result,
                                 bool address_nack, nx_time_us_t deadline) {
    if (nx_gd32_i2c_route_ready()) {
        if (I2C_STAT0(I2C0) & I2C_STAT0_LOSTARB)
            result = NX_ERROR_ARBITRATION;
        if (result != NX_ERROR_ARBITRATION &&
            !(I2C_CTL0(I2C0) & (I2C_CTL0_START | I2C_CTL0_STOP)) &&
            (I2C_STAT1(I2C0) & I2C_STAT1_MASTER)) {
            i2c_stop_on_bus(I2C0);
            nx_result_t drained = wait_stop(deadline, true);
            if (drained == NX_ERROR_ARBITRATION || drained == NX_ERROR_IO)
                result = drained;
            if (address_nack && drained == NX_SUCCESS) {
                result = release_address_nack(port->pclk_hz);
                if (result == NX_SUCCESS)
                    return NX_ERROR_NACK;
            }
        }
    }
    port->fault = true;
    if (nx_gd32_i2c_route_ready())
        (void)nx_gd32_i2c_reset();
    return result;
}

/** \brief A failed call never retains a payload pointer. */
static nx_result_t transaction(void* context, nx_i2c_message_t* messages,
                               size_t count, nx_time_us_t deadline,
                               size_t* progress) {
    const nx_gd32_i2c_endpoint_t* endpoint = context;
    if (!endpoint || !endpoint->port || endpoint->address < 8U ||
        endpoint->address > 0x77U || endpoint->address_bits != 7U ||
        deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    nx_gd32_i2c_t* port = endpoint->port;
    if (!port->ready || port->fault)
        return NX_ERROR_STATE;
    if (nx_arch_in_isr() || nx_arch_irq_is_masked() || !nx_arch_is_privileged())
        return NX_ERROR_CONTEXT;
    nx_result_t result = validate(endpoint, messages, count, progress);
    if (result != NX_SUCCESS)
        return result;
    if (port->active)
        return NX_ERROR_BUSY;
    if (!nx_gd32_i2c_route_ready()) {
        port->fault = true;
        return NX_ERROR_IO;
    }
    result = error_flags(I2C_STAT0(I2C0));
    if (result != NX_SUCCESS || !role_ready(port->pclk_hz)) {
        port->fault = true;
#if defined(NX_GD32_SMBUS_HOST)
        if (result != NX_SUCCESS)
            return result;
#endif
        return NX_ERROR_IO;
    }
    if ((I2C_STAT1(I2C0) & I2C_STAT1_I2CBSY) || !nx_gd32_i2c_lines_high())
        return NX_ERROR_BUSY;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    port->active = true;
    *progress = 0U;
    bool address_nack = false;
    start(messages);
    for (size_t i = 0; i < count && result == NX_SUCCESS; ++i) {
        result = wait_event(I2C_STAT0_SBSEND, deadline);
        if (result != NX_SUCCESS)
            break;
        /* SBSEND proves START cleared. Set ACK before starting the address. */
        i2c_ack_config(I2C0, I2C_ACK_ENABLE);
        i2c_master_addressing(I2C0, endpoint->address << 1U,
                              messages[i].read ? I2C_RECEIVER
                                               : I2C_TRANSMITTER);
        result = wait_event(I2C_STAT0_ADDSEND, deadline);
        if (result != NX_SUCCESS) {
            address_nack = result == NX_ERROR_NACK;
            break;
        }
        const nx_i2c_message_t* next =
            i + 1U < count ? &messages[i + 1U] : NULL;
        result = messages[i].read
                     ? receive(&messages[i], next, deadline, progress)
                     : transmit(&messages[i], next, deadline, progress);
    }
    if (result == NX_SUCCESS)
        result = wait_stop(deadline, false);
    if (result == NX_SUCCESS) {
        i2c_ack_config(I2C0, I2C_ACK_DISABLE);
        i2c_ackpos_config(I2C0, I2C_ACKPOS_CURRENT);
    } else {
        result = abort_message(port, result, address_nack, deadline);
    }
    port->active = false;
    return result;
}
/** \brief A child is permanently paired with one cold controller object. */
static bool on_port(const void* context, const nx_i2c_port_t* bus) {
    const nx_gd32_i2c_endpoint_t* endpoint = context;
    return endpoint && bus && bus->ops == &nx_gd32_i2c_ops &&
           bus->context == endpoint->port;
}
const nx_i2c_ops_t nx_gd32_i2c_ops = {.recover = recover};
const nx_i2c_endpoint_ops_t nx_gd32_i2c_endpoint_ops = {
    .transaction = transaction, .on_port = on_port};

#if defined(NX_GD32_SMBUS_HOST)
static bool alert_domain(const nx_gd32_i2c_t* owner) {
    return nx_gd32_i2c_route_ready() && role_ready(owner->pclk_hz);
}
nx_result_t nx_gd32_smbus_alert(const nx_i2c_port_t* face, bool* asserted) {
    if (!nx_io_dispatch_span(face, sizeof(*face), _Alignof(nx_i2c_port_t)) ||
        !nx_io_dispatch_span(asserted, sizeof(*asserted), _Alignof(bool)) ||
        face->ops != &nx_gd32_i2c_ops ||
        !nx_io_dispatch_span(face->context, sizeof(nx_gd32_i2c_t),
                             _Alignof(nx_gd32_i2c_t)) ||
        nx_io_dispatch_overlap(asserted, sizeof(*asserted), face,
                               sizeof(*face)) ||
        nx_io_dispatch_overlap(asserted, sizeof(*asserted), face->ops,
                               sizeof(*face->ops)) ||
        nx_io_dispatch_overlap(asserted, sizeof(*asserted), face->context,
                               sizeof(nx_gd32_i2c_t)) ||
        nx_io_dispatch_overlap(asserted, sizeof(*asserted),
                               (const void*)(uintptr_t)I2C0, 0x400U) ||
        !nx_gd32_i2c_outside_mmio(asserted, sizeof(*asserted)))
        return NX_ERROR_INVALID;
    if (nx_arch_in_isr() || nx_arch_irq_is_masked() || !nx_arch_is_privileged())
        return NX_ERROR_CONTEXT;
    const nx_gd32_i2c_t* owner = face->context;
    if (!owner->ready || owner->fault || !alert_domain(owner))
        return NX_ERROR_STATE;
    if (owner->active)
        return NX_ERROR_BUSY;
    bool low = nx_gd32_smbus_alert_low();
    if (!alert_domain(owner))
        return NX_ERROR_STATE;
    bool pending = (I2C_STAT0(I2C0) & I2C_STAT0_SMBALT) != 0U;
    if (pending && !low) {
        if (!alert_domain(owner))
            return NX_ERROR_STATE;
        /* STAT0 errors are W0C. Preserve even errors raised after the read. */
        I2C_STAT0(I2C0) = I2C_STAT0_BERR | I2C_STAT0_LOSTARB | I2C_STAT0_AERR |
                          I2C_STAT0_OUERR | I2C_STAT0_PECERR | I2C_STAT0_SMBTO;
        nx_arch_dsb();
        if (!alert_domain(owner))
            return NX_ERROR_STATE;
        if (I2C_STAT0(I2C0) & I2C_STAT0_SMBALT)
            return NX_ERROR_BUSY;
    }
    if (!alert_domain(owner))
        return NX_ERROR_STATE;
    *asserted = low || pending;
    return NX_SUCCESS;
}
#endif
