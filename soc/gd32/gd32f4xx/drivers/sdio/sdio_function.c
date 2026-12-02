/**
 * \file            sdio_function.c
 * \brief           Explicit one-bit SDIO function sessions on the same host
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "sdio_function.h"
#include "dispatch_checks.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_sdio.h"
#include "nexus/arch/arch.h"
#include "sdio_transport.h"
#include <string.h>
#define IO_ADDRESS_MAX UINT32_C(0x1ffff)
#define IO_WRITE       UINT32_C(0x80000000)
#define IO_RAW         UINT32_C(0x08000000)
#define R5_ERRORS      UINT32_C(0xcb00)
#define R1_ERRORS      UINT32_C(0xffffe008)
#define OCR_VOLTAGE    UINT32_C(0x00300000)

static void begin_drain(nx_gd32_sdio_function_t* owner, nx_result_t result);

static bool output(const nx_gd32_sdio_function_t* s, const void* p, size_t n,
                   size_t align) {
    return nx_io_dispatch_span(p, n, align) && nx_gd32_sdio_external(p, n) &&
           !nx_io_dispatch_overlap(p, n, s, sizeof(*s)) &&
           (s->config == NULL ||
            (!nx_io_dispatch_overlap(p, n, s->config, sizeof(*s->config)) &&
             (s->config->payload == NULL ||
              !nx_io_dispatch_overlap(p, n, s->config->payload,
                                      sizeof(*s->config->payload)))));
}
static uint8_t mask(const nx_gd32_sdio_function_t* s) {
    return (uint8_t)((1U << (s->functions + 1U)) - 2U);
}
static nx_result_t outcome(nx_gd32_sdio_function_t* s, nx_result_t result) {
    if (result != NX_SUCCESS)
        s->host.state = NX_BLOCK_UNCERTAIN;
    return result;
}
static nx_result_t ready(nx_gd32_sdio_function_t* s, nx_time_us_t end,
                         bool repair) {
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s->config || !s->established || s->host.removed ||
        (s->host.state != NX_BLOCK_READY &&
         !(repair && s->host.state == NX_BLOCK_UNCERTAIN)))
        return NX_ERROR_STATE;
    if (s->config->payload && s->config->payload->active)
        return NX_ERROR_BUSY;
    if (end == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    nx_result_t r = nx_gd32_sdio_delay(end, 0U);
    if (r != NX_SUCCESS)
        return r;
    return nx_gd32_sdio_transport_live(&s->host) ? NX_SUCCESS
                                                 : outcome(s, NX_ERROR_IO);
}
/** \brief CMD52 carries one exact function/address/direction; R5 is not R1. */
static nx_result_t direct(nx_gd32_sdio_function_t* s, uint8_t function,
                          uint32_t address, uint32_t flags, uint8_t* value,
                          nx_time_us_t end) {
    uint32_t argument = ((uint32_t)function << 28U) | (address << 9U) | flags;
    if (flags & IO_WRITE)
        argument |= *value;
    uint32_t words[4];
    nx_result_t r = nx_gd32_sdio_command(
        &s->host, 52U, argument, SDIO_RESPONSETYPE_SHORT, false, words, end);
    if (r != NX_SUCCESS)
        return r;
    if (words[0] & R5_ERRORS)
        return NX_ERROR_IO;
    if (!(flags & IO_WRITE) || (flags & IO_RAW))
        *value = (uint8_t)words[0];
    return NX_SUCCESS;
}
static nx_result_t set_control(nx_gd32_sdio_function_t* s, uint32_t address,
                               uint8_t value, nx_time_us_t end) {
    uint8_t observed = value;
    nx_result_t r = direct(s, 0U, address, IO_WRITE | IO_RAW, &observed, end);
    return r == NX_SUCCESS && observed != value ? NX_ERROR_IO : r;
}
static nx_result_t io_ready(nx_gd32_sdio_function_t* s, uint8_t expected,
                            nx_time_us_t end) {
    for (unsigned n = 0U; n < 2048U; ++n) {
        uint8_t observed;
        nx_result_t r = direct(s, 0U, 3U, 0U, &observed, end);
        if (r != NX_SUCCESS)
            return r;
        if ((observed & mask(s)) == expected)
            return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}
static nx_result_t negotiate(nx_gd32_sdio_function_t* s, uint8_t* functions,
                             nx_time_us_t end) {
    for (unsigned n = 0U; n < 4096U; ++n) {
        uint32_t words[4];
        nx_result_t r =
            nx_gd32_sdio_command(&s->host, 5U, OCR_VOLTAGE,
                                 SDIO_RESPONSETYPE_SHORT, true, words, end);
        if (r != NX_SUCCESS)
            return r;
        if (words[0] & (1U << 27U))
            return NX_ERROR_UNSUPPORTED;
        const uint8_t count = (uint8_t)((words[0] >> 28U) & 7U);
        if (words[0] & (1U << 31U)) {
            if (!count || !(words[0] & OCR_VOLTAGE))
                return NX_ERROR_UNSUPPORTED;
            *functions = count;
            return NX_SUCCESS;
        }
    }
    return NX_ERROR_TIMEOUT;
}
static nx_result_t activate(void* context, nx_time_us_t end) {
    nx_gd32_sdio_function_t* s = context;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s->config || s->host.state != NX_BLOCK_STOPPED || s->host.removed)
        return NX_ERROR_STATE;
    if (end == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    if (s->config->payload) {
        memset(s->config->payload->block_bytes, 0,
               sizeof(s->config->payload->block_bytes));
        s->config->payload->block_capable = false;
    }
    s->host.state = NX_BLOCK_ACTIVE;
    nx_result_t r = nx_gd32_sdio_delay(end, 1000U);
    uint8_t before = 0U, after;
    if (r == NX_SUCCESS)
        r = negotiate(s, &before, end);
    if (r == NX_SUCCESS) {
        s->functions = before;
        /* RM24.6.1: CMD0 alone does not reset the I/O portion. */
        uint8_t reset = 8U;
        r = direct(s, 0U, 6U, IO_WRITE, &reset, end);
    }
    if (r == NX_SUCCESS)
        r = nx_gd32_sdio_command(&s->host, 0U, 0U, SDIO_RESPONSETYPE_NO, false,
                                 NULL, end);
    if (r == NX_SUCCESS)
        r = nx_gd32_sdio_delay(end, 1000U);
    if (r == NX_SUCCESS)
        r = negotiate(s, &after, end);
    if (r == NX_SUCCESS && after != before)
        r = NX_ERROR_IO;
    uint32_t words[4];
    if (r == NX_SUCCESS)
        r = nx_gd32_sdio_command(&s->host, 3U, 0U, SDIO_RESPONSETYPE_SHORT,
                                 false, words, end);
    if (r == NX_SUCCESS) {
        if (!(words[0] >> 16U) || (words[0] & 0xe000U))
            r = NX_ERROR_IO;
        else
            s->host.rca = (uint16_t)(words[0] >> 16U);
    }
    if (r == NX_SUCCESS)
        r = nx_gd32_sdio_command(&s->host, 7U, (uint32_t)s->host.rca << 16U,
                                 SDIO_RESPONSETYPE_SHORT, false, words, end);
    if (r == NX_SUCCESS && (words[0] & R1_ERRORS))
        r = NX_ERROR_IO;
    if (r == NX_SUCCESS) {
        s->selected = true;
        r = set_control(s, 4U, 0U, end);
    }
    if (r == NX_SUCCESS)
        r = set_control(s, 2U, 0U, end);
    if (r == NX_SUCCESS)
        r = io_ready(s, 0U, end);
    if (r == NX_SUCCESS && s->config->payload)
        r = set_control(s, 7U, 0x80U, end);
    if (r == NX_SUCCESS && s->config->payload) {
        uint8_t capabilities;
        r = direct(s, 0U, 8U, 0U, &capabilities, end);
        if (r == NX_SUCCESS)
            s->config->payload->block_capable = (capabilities & 2U) != 0U;
    }
    if (r == NX_SUCCESS) {
        s->enabled = 0U;
        s->established = true;
        s->host.state = NX_BLOCK_READY;
    }
    return outcome(s, r);
}
static nx_result_t enable(void* context, uint8_t function, bool enabled,
                          nx_time_us_t end) {
    nx_gd32_sdio_function_t* s = context;
    if (!function || function > s->functions)
        return NX_ERROR_INVALID;
    nx_result_t r = ready(s, end, false);
    if (r != NX_SUCCESS)
        return r;
    const uint8_t bit = (uint8_t)(1U << function);
    const uint8_t desired =
        enabled ? (uint8_t)(s->enabled | bit) : (uint8_t)(s->enabled & ~bit);
    /* A lost R5 response cannot undo the requested IOEx side effect. */
    s->enabled = desired;
    r = set_control(s, 2U, desired, end);
    if (r == NX_SUCCESS)
        r = io_ready(s, desired, end);
    return outcome(s, r);
}
static nx_result_t read_byte(void* context, uint8_t function, uint32_t address,
                             uint8_t* value, nx_time_us_t end) {
    nx_gd32_sdio_function_t* s = context;
    if (function > s->functions || address > IO_ADDRESS_MAX ||
        !output(s, value, 1U, 1U))
        return NX_ERROR_INVALID;
    nx_result_t r = ready(s, end, false);
    if (r != NX_SUCCESS)
        return r;
    if (function && !(s->enabled & (1U << function)))
        return NX_ERROR_STATE;
    uint8_t byte;
    r = direct(s, function, address, 0U, &byte, end);
    if (r == NX_SUCCESS)
        *value = byte;
    return outcome(s, r);
}
static nx_result_t write_byte(void* context, uint8_t function, uint32_t address,
                              uint8_t value, nx_time_us_t end) {
    nx_gd32_sdio_function_t* s = context;
    if (!function)
        return NX_ERROR_PERMISSION;
    if (function > s->functions || address > IO_ADDRESS_MAX)
        return NX_ERROR_INVALID;
    nx_result_t r = ready(s, end, false);
    if (r != NX_SUCCESS)
        return r;
    if (!(s->enabled & (1U << function)))
        return NX_ERROR_STATE;
    return outcome(s, direct(s, function, address, IO_WRITE, &value, end));
}
static nx_result_t cis(nx_gd32_sdio_function_t* s, uint32_t address,
                       uint32_t* pointer, nx_time_us_t end) {
    uint32_t found = 0U;
    for (unsigned i = 0U; i < 3U; ++i) {
        uint8_t byte;
        nx_result_t r = direct(s, 0U, address + i, 0U, &byte, end);
        if (r != NX_SUCCESS)
            return r;
        found |= (uint32_t)byte << (8U * i);
    }
    if (found > IO_ADDRESS_MAX)
        return NX_ERROR_IO;
    *pointer = found;
    return NX_SUCCESS;
}
static nx_result_t inspect(void* context, nx_sdio_io_info_t* info,
                           nx_time_us_t end) {
    nx_gd32_sdio_function_t* s = context;
    if (!output(s, info, sizeof(*info), _Alignof(nx_sdio_io_info_t)))
        return NX_ERROR_INVALID;
    nx_result_t r = ready(s, end, false);
    if (r != NX_SUCCESS)
        return r;
    nx_sdio_io_info_t copy = {.function_count = s->functions};
    r = direct(s, 0U, 2U, 0U, &copy.enabled_functions, end);
    if (r == NX_SUCCESS)
        r = direct(s, 0U, 4U, 0U, &copy.interrupt_functions, end);
    if (r == NX_SUCCESS)
        r = cis(s, 9U, &copy.common_cis_address, end);
    for (uint8_t i = 0U; r == NX_SUCCESS && i < s->functions; ++i) {
        uint32_t base = ((uint32_t)i + 1U) << 8U;
        uint8_t code = 0U;
        r = direct(s, 0U, base, 0U, &code, end);
        if (r == NX_SUCCESS && (code & 15U) == 15U)
            r = direct(s, 0U, base + 1U, 0U, &code, end);
        else
            code &= 15U;
        copy.functions[i].interface_code = code;
        if (r == NX_SUCCESS)
            r = cis(s, base + 9U, &copy.functions[i].cis_address, end);
        uint8_t lo = 0U, hi = 0U;
        if (r == NX_SUCCESS)
            r = direct(s, 0U, base + 0x10U, 0U, &lo, end);
        if (r == NX_SUCCESS)
            r = direct(s, 0U, base + 0x11U, 0U, &hi, end);
        copy.functions[i].block_bytes =
            (uint16_t)((uint16_t)lo | ((uint16_t)hi << 8U));
    }
    if (r == NX_SUCCESS) {
        copy.enabled_functions &= mask(s);
        copy.interrupt_functions &= mask(s);
        *info = copy;
    }
    return outcome(s, r);
}
static nx_result_t pending(void* context, uint8_t* functions,
                           nx_time_us_t end) {
    nx_gd32_sdio_function_t* s = context;
    if (!output(s, functions, 1U, 1U))
        return NX_ERROR_INVALID;
    nx_result_t r = ready(s, end, false);
    if (r != NX_SUCCESS)
        return r;
    uint8_t found;
    r = direct(s, 0U, 5U, 0U, &found, end);
    if (r == NX_SUCCESS)
        *functions = found & mask(s);
    return outcome(s, r);
}
static nx_result_t sync(void* context, nx_time_us_t end) {
    nx_gd32_sdio_function_t* s = context;
    nx_result_t r = ready(s, end, true);
    if (r != NX_SUCCESS)
        return r;
    r = nx_gd32_sdio_quiesce(&s->host, end);
    uint8_t enabled;
    if (r == NX_SUCCESS)
        r = direct(s, 0U, 2U, 0U, &enabled, end);
    if (r == NX_SUCCESS && (enabled & mask(s)) != s->enabled)
        r = NX_ERROR_IO;
    if (r == NX_SUCCESS)
        r = io_ready(s, s->enabled, end);
    if (r == NX_SUCCESS)
        s->host.state = NX_BLOCK_READY;
    return outcome(s, r);
}
static nx_result_t stop(void* context, nx_time_us_t end) {
    nx_gd32_sdio_function_t* s = context;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s->config || !s->host.config)
        return NX_ERROR_STATE;
    if (s->config->payload && s->config->payload->active)
        return NX_ERROR_BUSY;
    if (end == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    nx_result_t r = nx_gd32_sdio_quiesce(&s->host, end);
    if (r == NX_SUCCESS && !s->host.removed && s->functions && !s->selected) {
        /* An RCA or a lost CMD7 response does not prove TRANS. The RM permits
         * CCCR.RES before selection; ordinary CCCR access cannot repair this
         * state. A failed reset response keeps the partial session owned. */
        uint8_t reset = 8U;
        r = direct(s, 0U, 6U, IO_WRITE, &reset, end);
        if (r == NX_SUCCESS)
            r = nx_gd32_sdio_delay(end, 1000U);
        uint8_t count;
        if (r == NX_SUCCESS)
            r = negotiate(s, &count, end);
        if (r == NX_SUCCESS && count != s->functions)
            r = NX_ERROR_IO;
    } else if (r == NX_SUCCESS && !s->host.removed && s->selected) {
        r = set_control(s, 4U, 0U, end);
        if (r == NX_SUCCESS)
            r = set_control(s, 2U, 0U, end);
        if (r == NX_SUCCESS)
            r = io_ready(s, 0U, end);
        if (r == NX_SUCCESS && s->host.rca) {
            /* A lost deselection response must not authorize future ordinary
             * CCCR writes. A retry uses the preselection reset path above. */
            s->selected = false;
            r = nx_gd32_sdio_command(&s->host, 7U, 0U, SDIO_RESPONSETYPE_NO,
                                     false, NULL, end);
        }
    }
    if (r == NX_SUCCESS) {
        s->host.protocol_started = false;
        s->host.rca = 0U;
        s->host.removed = false;
        s->host.state = NX_BLOCK_STOPPED;
        s->functions = s->enabled = 0U;
        s->selected = false;
        s->established = false;
    }
    return outcome(s, r);
}
static nx_block_state_t state(const void* context) {
    return ((const nx_gd32_sdio_function_t*)context)->host.state;
}
static nx_result_t removed(void* context) {
    nx_gd32_sdio_function_t* s = context;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s->config || !s->host.config)
        return NX_ERROR_STATE;
    s->host.removed = true;
    s->host.state = NX_BLOCK_UNCERTAIN;
    s->established = false;
    return NX_SUCCESS;
}
/** \brief The data profile retains its request before media invalidation. */
static nx_result_t removed_payload(void* context) {
    nx_gd32_sdio_function_t* s = context;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s->config || !s->host.config)
        return NX_ERROR_STATE;
    if (s->config->payload && s->config->payload->active)
        begin_drain(s, NX_ERROR_IO);
    return removed(context);
}
nx_result_t
nx_gd32_sdio_function_prepare(nx_gd32_sdio_function_t* s,
                              const nx_gd32_sdio_function_config_t* c) {
    if (!nx_io_dispatch_span(s, sizeof(*s),
                             _Alignof(nx_gd32_sdio_function_t)) ||
        !nx_io_dispatch_span(c, sizeof(*c),
                             _Alignof(nx_gd32_sdio_function_config_t)) ||
        !nx_gd32_sdio_external(s, sizeof(*s)) ||
        !nx_gd32_sdio_external(c, sizeof(*c)) ||
        nx_io_dispatch_overlap(s, sizeof(*s), c, sizeof(*c)))
        return NX_ERROR_INVALID;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (s->config || s->host.config || s->host.effects || s->functions ||
        s->enabled || s->selected || s->established)
        return NX_ERROR_BUSY;
    if (c->host.max_blocks != 1U || c->host.bus_width != 1U || c->host.writable)
        return NX_ERROR_INVALID;
    if (c->payload) {
        if (!output(s, c->payload, sizeof(*c->payload),
                    _Alignof(nx_gd32_sdio_payload_t)) ||
            nx_io_dispatch_overlap(c->payload, sizeof(*c->payload), c,
                                   sizeof(*c)) ||
            c->max_blocks != 1U || c->max_unit_bytes < 4U ||
            c->max_unit_bytes > 512U ||
            (c->max_unit_bytes & (c->max_unit_bytes - 1U)) ||
            (c->write && c->max_unit_bytes > 32U))
            return NX_ERROR_INVALID;
        if (c->payload->active || c->payload->history_lost)
            return NX_ERROR_BUSY;
    } else if (c->max_blocks || c->max_unit_bytes || c->write)
        return NX_ERROR_INVALID;
    s->config = c;
    return nx_gd32_sdio_prepare(&s->host, &c->host);
}
nx_result_t nx_gd32_sdio_function_close(nx_gd32_sdio_function_t* s) {
    if (!nx_io_dispatch_span(s, sizeof(*s),
                             _Alignof(nx_gd32_sdio_function_t)) ||
        !nx_gd32_sdio_external(s, sizeof(*s)))
        return NX_ERROR_INVALID;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s->config)
        return NX_SUCCESS;
    if (s->config->payload && s->config->payload->active)
        return NX_ERROR_BUSY;
    nx_result_t r = NX_SUCCESS;
    if (s->host.protocol_started) {
        nx_time_us_t end;
        r = nx_deadline_finite_after(nx_time_now_us(),
                                     s->config->host.stop_timeout_us, &end);
        if (r == NX_SUCCESS)
            r = stop(s, end);
    }
    if (r == NX_SUCCESS)
        r = nx_gd32_sdio_close(&s->host);
    if (r == NX_SUCCESS) {
        if (s->config->payload)
            memset(s->config->payload, 0, sizeof(*s->config->payload));
        s->config = NULL;
        s->functions = s->enabled = 0U;
        s->selected = false;
        s->established = false;
    }
    return r;
}
/** \brief Profile facts require no card discovery, MMIO or time access. */
static nx_result_t limits(const void* context, nx_sdio_io_limits_t* out) {
    const nx_gd32_sdio_function_t* s = context;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s->config || !s->host.config)
        return NX_ERROR_STATE;
    if (!s->config->payload)
        return NX_ERROR_UNSUPPORTED;
    if (s->config->payload->active)
        return NX_ERROR_BUSY;
    if (!output(s, out, sizeof(*out), _Alignof(nx_sdio_io_limits_t)))
        return NX_ERROR_INVALID;
    *out = (nx_sdio_io_limits_t){.max_blocks = s->config->max_blocks,
                                 .max_block_bytes = s->config->max_unit_bytes,
                                 .buffer_alignment = 4U,
                                 .unit_bytes_multiple = 4U,
                                 .power_of_two_block_bytes = true,
                                 .power_of_two_byte_bytes = true};
    return NX_SUCCESS;
}
static nx_result_t block_size(void* context, uint8_t function, uint16_t bytes,
                              nx_time_us_t end) {
    nx_gd32_sdio_function_t* s = context;
    if (!s->config || !s->config->payload)
        return NX_ERROR_UNSUPPORTED;
    if (!function || function > s->functions || bytes < 4U ||
        bytes > s->config->max_unit_bytes || (bytes & (bytes - 1U)))
        return NX_ERROR_INVALID;
    nx_result_t r = ready(s, end, false);
    if (r != NX_SUCCESS)
        return r;
    nx_gd32_sdio_payload_t* p = s->config->payload;
    if (!p->block_capable)
        return NX_ERROR_UNSUPPORTED;
    p->block_bytes[function - 1U] = 0U;
    const uint32_t address = ((uint32_t)function << 8U) + 0x10U;
    r = set_control(s, address, (uint8_t)bytes, end);
    if (r == NX_SUCCESS)
        r = set_control(s, address + 1U, (uint8_t)(bytes >> 8U), end);
    if (r == NX_SUCCESS)
        p->block_bytes[function - 1U] = bytes;
    return outcome(s, r);
}
static nx_result_t submit(void* context, nx_sdio_io_request_t* request) {
    nx_gd32_sdio_function_t* s = context;
    if (!s->config || !s->config->payload)
        return NX_ERROR_UNSUPPORTED;
    if (!output(s, request, sizeof(*request), _Alignof(nx_sdio_io_request_t)))
        return NX_ERROR_INVALID;
    nx_gd32_sdio_payload_t* p = s->config->payload;
    nx_result_t r = ready(s, request->base.deadline, false);
    if (r != NX_SUCCESS)
        return r;
    if (p->history_lost)
        return NX_ERROR_STATE;
    if (request->write != s->config->write)
        return NX_ERROR_UNSUPPORTED;
    if (!request->function || request->function > s->functions ||
        request->blocks != 1U || request->unit_bytes < 4U ||
        request->unit_bytes > s->config->max_unit_bytes ||
        (request->unit_bytes & (request->unit_bytes - 1U)) ||
        request->address > IO_ADDRESS_MAX)
        return NX_ERROR_INVALID;
    const uint32_t bytes = request->unit_bytes;
    if (request->data_bytes < bytes ||
        !output(s, request->data, request->data_bytes, 4U) ||
        nx_io_dispatch_overlap(request->data, request->data_bytes, request,
                               sizeof(*request)) ||
        (request->increment && bytes > IO_ADDRESS_MAX + 1U - request->address))
        return NX_ERROR_INVALID;
#if !defined(NEXUS_CMSIS_HOST_MODEL)
    if ((uintptr_t)request->data < 0x20000000U ||
        (uintptr_t)request->data > 0x20030000U ||
        request->data_bytes > 0x20030000U - (uintptr_t)request->data)
        return NX_ERROR_INVALID;
#endif
    if (!(s->enabled & (1U << request->function)) ||
        (request->block_mode &&
         p->block_bytes[request->function - 1U] != request->unit_bytes))
        return NX_ERROR_STATE;
    if (!nx_gd32_sdio_transport_live(&s->host))
        return NX_ERROR_IO;
    r = nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (r != NX_SUCCESS)
        return r;
    p->active = request;
    p->copied = 0U;
    p->total = bytes;
    p->terminal = NX_SUCCESS;
    p->started = false;
    p->tx_queued = false;
    p->abort_pending = false;
    s->host.state = NX_BLOCK_ACTIVE;
    return NX_SUCCESS;
}
static void begin_drain(nx_gd32_sdio_function_t* s, nx_result_t result) {
    nx_gd32_sdio_payload_t* p = s->config->payload;
    if (p->terminal == NX_SUCCESS)
        p->terminal = result;
    if (nx_request_state(&p->active->base) == NX_REQUEST_ACTIVE)
        (void)nx_request_transition(&p->active->base, NX_REQUEST_DRAINING);
}
static nx_result_t cancel(void* context, nx_sdio_io_request_t* request) {
    nx_gd32_sdio_function_t* s = context;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s->config || !s->config->payload || !request ||
        s->config->payload->active != request)
        return NX_ERROR_STATE;
    begin_drain(s, NX_ERROR_CANCELLED);
    return NX_SUCCESS;
}
/** \brief Only the selected GPIO input is a DAT0 busy observation. */
static bool data_idle(void) {
    return (GPIO_ISTAT(GPIOC) & GPIO_PIN_8) != 0U;
}
/** \brief An observed lost domain permanently invalidates this borrow. */
static bool payload_live(nx_gd32_sdio_function_t* s) {
    nx_gd32_sdio_payload_t* p = s->config->payload;
    if (p->history_lost || s->host.history_lost) {
        p->history_lost = true;
        return false;
    }
    if (!(RCU_APB2EN & RCU_APB2EN_SDIOEN) ||
        (RCU_APB2RST & RCU_APB2RST_SDIORST)) {
        p->history_lost = true;
        return false;
    }
    if (nx_gd32_sdio_transport_live(&s->host))
        return true;
    /* live() can itself be the first observer of a lost gate/reset. */
    if (!(RCU_APB2EN & RCU_APB2EN_SDIOEN) ||
        (RCU_APB2RST & RCU_APB2RST_SDIORST))
        p->history_lost = true;
    return false;
}
static nx_result_t start_payload(nx_gd32_sdio_function_t* s) {
    nx_gd32_sdio_payload_t* p = s->config->payload;
    nx_sdio_io_request_t* q = p->active;
    const nx_time_us_t end = q->base.deadline;
    if (!payload_live(s) ||
        (SDIO_STAT & (SDIO_STAT_CMDRUN | SDIO_STAT_RXRUN | SDIO_STAT_TXRUN |
                      SDIO_STAT_RXDTVAL | SDIO_STAT_TXDTVAL)))
        return NX_ERROR_IO;
    if (q->write && !data_idle())
        return NX_ERROR_BUSY;
    sdio_flag_clear(UINT32_C(0x7ff));
    if ((SDIO_STAT & UINT32_C(0x7ff)) != 0U)
        return NX_ERROR_IO;
    p->started = true;
    unsigned bits = 0U;
    for (uint16_t size = q->unit_bytes; size > 1U; size >>= 1U)
        ++bits;
    sdio_data_config(UINT32_MAX, p->total, (uint32_t)bits << 4U);
    nx_result_t r = nx_gd32_sdio_delay(end, 1U);
    if (r != NX_SUCCESS)
        return r;
    sdio_data_transfer_config(SDIO_TRANSMODE_BLOCK,
                              q->write ? SDIO_TRANSDIRECTION_TOCARD
                                       : SDIO_TRANSDIRECTION_TOSDIO);
    r = nx_gd32_sdio_delay(end, 1U);
    if (r != NX_SUCCESS)
        return r;
    sdio_operation_enable();
    r = nx_gd32_sdio_delay(end, 1U);
    if (r != NX_SUCCESS)
        return r;
    const uint32_t direction = q->write ? 0U : SDIO_DATACTL_DATADIR;
    if (SDIO_DATALEN != p->total ||
        (SDIO_DATACTL &
         (SDIO_DATACTL_BLKSZ | SDIO_DATACTL_DATADIR | SDIO_DATACTL_DMAEN |
          SDIO_DATACTL_IOEN | SDIO_DATACTL_DATAEN)) !=
            (((uint32_t)bits << 4U) | direction | SDIO_DATACTL_IOEN))
        return NX_ERROR_IO;
    if (!q->write) {
        sdio_dsm_enable();
        nx_arch_dsb();
        r = nx_gd32_sdio_delay(end, 1U);
        if (r != NX_SUCCESS)
            return r;
    }
    const uint32_t count =
        q->block_mode ? (1U << 27U) | q->blocks : p->total & 511U;
    const uint32_t arg =
        ((uint32_t)q->function << 28U) | (q->write ? IO_WRITE : 0U) |
        (q->increment ? 1U << 26U : 0U) | (q->address << 9U) | count;
    uint32_t reply[4];
    p->abort_pending = true;
    r = nx_gd32_sdio_command(&s->host, 53U, arg, SDIO_RESPONSETYPE_SHORT, false,
                             reply, end);
    if (r != NX_SUCCESS)
        return r;
    if (reply[0] & R5_ERRORS)
        return NX_ERROR_IO;
    if (q->write) {
        sdio_dsm_enable();
        nx_arch_dsb();
        r = nx_gd32_sdio_delay(end, 1U);
        if (r != NX_SUCCESS)
            return r;
        bool space = false;
        for (unsigned n = 0U; n < 2048U; ++n) {
            r = nx_gd32_sdio_delay(end, 0U);
            if (r != NX_SUCCESS)
                return r;
            const uint32_t status = SDIO_STAT;
            if (status & (SDIO_STAT_DTCRCERR | SDIO_STAT_DTTMOUT |
                          SDIO_STAT_TXURE | SDIO_STAT_RXORE | SDIO_STAT_STBITE))
                return NX_ERROR_IO;
            if (status & SDIO_STAT_TFH) {
                space = true;
                break;
            }
        }
        if (!space)
            return NX_ERROR_TIMEOUT;
        /* TFH guarantees room for all <=8 selected words. Queue the entire
         * active write block without an interrupt gap; cancellation thereafter
         * waits for CRC/busy completion rather than truncating that block. */
        nx_arch_irq_state_t saved = nx_arch_irq_save();
        for (uint32_t offset = 0U; offset < p->total; offset += 4U) {
            uint32_t word;
            memcpy(&word, (const uint8_t*)q->data + offset, 4U);
            sdio_data_write(word);
        }
        nx_arch_dsb();
        nx_arch_irq_restore(saved);
        p->copied = p->total;
        p->tx_queued = true;
    }
    return NX_SUCCESS;
}
static nx_result_t progress(nx_gd32_sdio_function_t* s) {
    nx_gd32_sdio_payload_t* p = s->config->payload;
    nx_sdio_io_request_t* q = p->active;
    if (!p->started) {
        nx_result_t r = start_payload(s);
        if (r != NX_SUCCESS)
            return r;
    }
    for (unsigned n = 0U; n < 8U; ++n) {
        if (!payload_live(s))
            return NX_ERROR_IO;
        const uint32_t status = SDIO_STAT;
        if (status & (SDIO_STAT_DTCRCERR | SDIO_STAT_RXORE | SDIO_STAT_TXURE |
                      SDIO_STAT_STBITE))
            return NX_ERROR_IO;
        if (status & SDIO_STAT_DTTMOUT)
            return NX_ERROR_TIMEOUT;
        if (!q->write && (status & SDIO_STAT_RXDTVAL)) {
            if (p->copied >= p->total)
                return NX_ERROR_IO;
            const uint32_t word = sdio_data_read();
            memcpy((uint8_t*)q->data + p->copied, &word, 4U);
            p->copied += 4U;
            continue;
        }
        if ((status & (SDIO_STAT_DTEND | SDIO_STAT_DTBLKEND | SDIO_STAT_CMDRUN |
                       SDIO_STAT_RXRUN | SDIO_STAT_TXRUN)) !=
            (SDIO_STAT_DTEND | SDIO_STAT_DTBLKEND))
            return NX_ERROR_BUSY;
        if (SDIO_DATACNT || p->copied != p->total ||
            (status & (SDIO_STAT_RXDTVAL | SDIO_STAT_TXDTVAL)))
            return NX_ERROR_IO;
        if (q->write && !data_idle())
            return NX_ERROR_BUSY;
        nx_result_t r = nx_gd32_sdio_finish_data(&s->host, q->base.deadline);
        if (r != NX_SUCCESS)
            return r;
        r = io_ready(s, s->enabled, q->base.deadline);
        if (r == NX_SUCCESS && !payload_live(s))
            r = NX_ERROR_IO;
        if (r == NX_SUCCESS)
            r = nx_gd32_sdio_delay(q->base.deadline, 0U);
        if (r == NX_SUCCESS)
            p->abort_pending = false;
        return r;
    }
    return NX_ERROR_BUSY;
}
static void settle(nx_gd32_sdio_function_t* s, nx_result_t result,
                   size_t bytes) {
    nx_gd32_sdio_payload_t* p = s->config->payload;
    nx_request_t* request = &p->active->base;
    p->active = NULL;
    p->started = false;
    p->tx_queued = false;
    p->abort_pending = false;
    p->copied = p->total = 0U;
    s->host.state = s->host.removed || !s->established ? NX_BLOCK_UNCERTAIN
                                                       : NX_BLOCK_READY;
    nx_request_settle(request, result, bytes);
}
static void withdraw(nx_gd32_sdio_function_t* s) {
    nx_gd32_sdio_payload_t* p = s->config->payload;
    nx_sdio_io_request_t* q = p->active;
    if (!payload_live(s)) {
        (void)nx_request_transition(&q->base, NX_REQUEST_QUARANTINED);
        return;
    }
    if (q->write && p->tx_queued && !s->host.removed) {
        const uint32_t status = SDIO_STAT;
        /* DAT0 high / TXRUN low alone do not prove a queued block left FIFO.
         * Keep the source until its fresh end/CRC (including a CRC failure),
         * zero remaining count and empty FIFO prove hardware termination. */
        if (!(status & SDIO_STAT_DTEND) ||
            !(status & (SDIO_STAT_DTBLKEND | SDIO_STAT_DTCRCERR)) ||
            (status & (SDIO_STAT_TXRUN | SDIO_STAT_TXDTVAL)) ||
            SDIO_DATACNT != 0U || !data_idle()) {
            (void)nx_request_transition(&q->base, NX_REQUEST_QUARANTINED);
            return;
        }
    }
    nx_time_us_t end;
    nx_result_t r = nx_deadline_finite_after(nx_time_now_us(), 2000U, &end);
    if (r == NX_SUCCESS)
        r = nx_gd32_sdio_quiesce(&s->host, end);
    if (r == NX_SUCCESS && !s->host.removed && p->abort_pending) {
        uint8_t function = q->function;
        r = direct(s, 0U, 6U, IO_WRITE, &function, end);
        if (r == NX_SUCCESS)
            p->abort_pending = false;
    }
    if (r == NX_SUCCESS && !s->host.removed)
        r = io_ready(s, s->enabled, end);
    if (r == NX_SUCCESS && !payload_live(s))
        r = NX_ERROR_IO;
    if (r == NX_SUCCESS)
        r = nx_gd32_sdio_delay(end, 0U);
    if (r == NX_SUCCESS && (!q->write || s->host.removed || data_idle()))
        settle(s, p->terminal, 0U);
    else
        (void)nx_request_transition(&q->base, NX_REQUEST_QUARANTINED);
}
static void service(void* context) {
    nx_gd32_sdio_function_t* s = context;
    if (!nx_gd32_sdio_task_context() || !s->config || !s->config->payload ||
        !s->config->payload->active)
        return;
    nx_gd32_sdio_payload_t* p = s->config->payload;
    nx_sdio_io_request_t* q = p->active;
    /* Observed domain loss destroys transfer history. Later reset-value
     * registers are not an authorization to release this old borrow. */
    if (!payload_live(s)) {
        begin_drain(s, NX_ERROR_IO);
        (void)nx_request_transition(&q->base, NX_REQUEST_QUARANTINED);
        return;
    }
    if (nx_request_state(&q->base) == NX_REQUEST_ACTIVE) {
        nx_result_t r;
        if (s->host.removed)
            r = NX_ERROR_IO;
        else if (nx_deadline_expired(q->base.deadline, nx_time_now_us()))
            r = NX_ERROR_TIMEOUT;
        else
            r = progress(s);
        if (r == NX_ERROR_BUSY)
            return;
        if (r == NX_SUCCESS) {
            settle(s, NX_SUCCESS, p->total);
            return;
        }
        begin_drain(s, r);
    }
    withdraw(s);
}

const nx_sdio_io_ops_t nx_gd32_sdio_function_ops = {.inspect = inspect,
                                                    .enable = enable,
                                                    .read_byte = read_byte,
                                                    .write_byte = write_byte,
                                                    .pending = pending,
                                                    .sync = sync,
                                                    .activate = activate,
                                                    .stop = stop};
const nx_sdio_io_ops_t nx_gd32_sdio_function_payload_ops = {
    .inspect = inspect,
    .limits = limits,
    .block_size = block_size,
    .submit = submit,
    .cancel = cancel,
    .service = service,
    .enable = enable,
    .read_byte = read_byte,
    .write_byte = write_byte,
    .pending = pending,
    .sync = sync,
    .activate = activate,
    .stop = stop};
const nx_block_ops_t nx_gd32_sdio_function_block_ops = {
    .state = state, .sync = sync, .stop = stop, .media_removed = removed};

const nx_block_ops_t nx_gd32_sdio_function_payload_block_ops = {
    .state = state,
    .sync = sync,
    .stop = stop,
    .media_removed = removed_payload};
