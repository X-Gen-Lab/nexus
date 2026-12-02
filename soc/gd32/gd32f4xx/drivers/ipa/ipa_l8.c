/**
 * \file            ipa_l8.c
 * \brief           GD32F470 foreground L8 palette and conversion
 * \author          Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_ipa.h"
#include "gd32f4xx_rcu.h"
#include "graphics_checks.h"
#include "ipa_internal.h"
#include "nexus/arch/arch.h"
#include "nexus/soc/gd32_ipa_l8.h"

#define COLORS      256U
#define TABLE_BYTES (COLORS * sizeof(uint32_t))
#define FG_COLOR(i) REG32(IPA + 0x400U + (uint32_t)(i)*4U)

static nx_result_t owner(const nx_image_port_t* port) {
    if (!nx_graphics_span(port, sizeof(*port), _Alignof(nx_image_port_t)) ||
        !nx_graphics_span(port->context, sizeof(nx_gd_ipa_state_t),
                          _Alignof(nx_gd_ipa_state_t)))
        return NX_ERROR_INVALID;
    return port->ops == &nx_gd_ipa_ops ? NX_SUCCESS : NX_ERROR_UNSUPPORTED;
}
static bool separate(const nx_image_port_t* port, const nx_gd32_ipa_l8_t* job,
                     const nx_request_t* req, const void* data, size_t bytes) {
    return !nx_graphics_overlap(data, bytes, port, sizeof(*port)) &&
           !nx_graphics_overlap(data, bytes, port->ops, sizeof(*port->ops)) &&
           !nx_graphics_overlap(data, bytes, port->context,
                                sizeof(nx_gd_ipa_state_t)) &&
           !nx_graphics_overlap(data, bytes, job, sizeof(*job)) &&
           !nx_graphics_overlap(data, bytes, req, sizeof(*req));
}
static bool in_range(const void* data, size_t bytes, uintptr_t first,
                     uintptr_t end) {
    uintptr_t address = (uintptr_t)data;
    return address >= first && address < end && bytes <= end - address;
}
/* The foreground LUT stores an entire ARGB8888 table in peripheral memory.
 * The CPU slave window is accessible only while its loader and indirect
 * transfers are idle. Manual writes have no LLFIF completion event. */
static nx_result_t table(const uint32_t* colors, nx_time_us_t deadline) {
    for (unsigned pass = 0; pass < 2U; ++pass) {
        for (unsigned first = 0; first < COLORS; first += 16U) {
            nx_result_t rc = nx_gd_ipa_table_state();
            if (rc != NX_SUCCESS)
                return rc;
            if (nx_deadline_expired(deadline, nx_time_now_us()))
                return NX_ERROR_TIMEOUT;
            for (unsigned i = first; i < first + 16U; ++i) {
                uint32_t value = colors ? colors[i] : 0U;
                if (!pass)
                    FG_COLOR(i) = value;
                else if (FG_COLOR(i) != value)
                    return NX_ERROR_IO;
            }
        }
        nx_arch_dsb();
    }
    return nx_gd_ipa_table_state();
}
nx_result_t nx_gd_ipa_scrub_palette(nx_gd_ipa_state_t* state) {
    nx_result_t rc = table(NULL, NX_DEADLINE_NEVER);
    if (rc == NX_SUCCESS)
        state->palette_owned = false;
    return rc;
}
static nx_result_t validate(const nx_image_port_t* port,
                            const nx_gd32_ipa_l8_t* op, nx_request_t* req,
                            nx_time_us_t deadline) {
    if (!nx_graphics_span(req, sizeof(*req), _Alignof(nx_request_t)) ||
        !nx_graphics_span(op, sizeof(*op), _Alignof(nx_gd32_ipa_l8_t)) ||
        nx_graphics_overlap(op, sizeof(*op), port, sizeof(*port)) ||
        nx_graphics_overlap(op, sizeof(*op), port->ops, sizeof(*port->ops)) ||
        nx_graphics_overlap(op, sizeof(*op), port->context,
                            sizeof(nx_gd_ipa_state_t)) ||
        nx_graphics_overlap(op, sizeof(*op), (const void*)(uintptr_t)IPA,
                            0xc00U) ||
        nx_graphics_overlap(op, sizeof(*op), (const void*)(uintptr_t)RCU_BASE,
                            0x100U) ||
        nx_graphics_overlap(req, sizeof(*req), op, sizeof(*op)) ||
        nx_graphics_overlap(req, sizeof(*req),
                            (const void*)(uintptr_t)0x08000000U, 0x00100000U) ||
        nx_graphics_overlap(req, sizeof(*req), port, sizeof(*port)) ||
        nx_graphics_overlap(req, sizeof(*req), port->ops, sizeof(*port->ops)) ||
        nx_graphics_overlap(req, sizeof(*req), port->context,
                            sizeof(nx_gd_ipa_state_t)) ||
        nx_graphics_overlap(req, sizeof(*req), (const void*)(uintptr_t)IPA,
                            0xc00U) ||
        nx_graphics_overlap(req, sizeof(*req), (const void*)(uintptr_t)RCU_BASE,
                            0x100U) ||
        deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    size_t pixel = nx_graphics_pixel_bytes(op->destination.format);
    if (op->palette_entries != COLORS || !op->width || op->width > 0x3fffU ||
        !op->height || op->height > 0xffffU || !pixel ||
        !nx_graphics_span(op->palette, TABLE_BYTES, _Alignof(uint32_t)) ||
        !(in_range(op->palette, TABLE_BYTES, 0x08000000U, 0x08100000U) ||
          in_range(op->palette, TABLE_BYTES, 0x20000000U, 0x2001c000U)))
        return NX_ERROR_INVALID;
    nx_result_t rc = nx_graphics_extent(
        op->width, op->height, 1U, op->index_stride_bytes, op->index_capacity);
    if (rc != NX_SUCCESS)
        return rc;
    rc = nx_graphics_extent(op->width, op->height, pixel,
                            op->destination.stride_bytes,
                            op->destination.capacity);
    if (rc != NX_SUCCESS)
        return rc;
    const nx_gd_ipa_state_t* state = port->context;
    if (!nx_gd_ipa_bank(op->indices, op->index_capacity, op->index_stride_bytes,
                        op->width, 1U, state) ||
        !nx_gd_ipa_bank(op->destination.data, op->destination.capacity,
                        op->destination.stride_bytes, op->width, pixel,
                        state) ||
        !separate(port, op, req, op->indices, op->index_capacity) ||
        !separate(port, op, req, op->destination.data,
                  op->destination.capacity) ||
        !separate(port, op, req, op->palette, TABLE_BYTES) ||
        nx_graphics_overlap(op->destination.data, op->destination.capacity,
                            op->palette, TABLE_BYTES) ||
        nx_graphics_overlap(op->destination.data, op->destination.capacity,
                            op->indices, op->index_capacity))
        return NX_ERROR_INVALID;
    return nx_deadline_expired(deadline, nx_time_now_us()) ? NX_ERROR_TIMEOUT
                                                           : NX_SUCCESS;
}
static nx_result_t indexed(const nx_gd32_ipa_l8_t* op) {
    uint32_t geometry = ((uint32_t)op->width << 16U) | (uint32_t)op->height;
    uint32_t from = (uint32_t)(uintptr_t)op->indices,
             to = (uint32_t)(uintptr_t)op->destination.data;
    uint32_t src_skip = (uint32_t)(op->index_stride_bytes - op->width);
    size_t px = nx_graphics_pixel_bytes(op->destination.format);
    uint32_t dst_skip =
        (uint32_t)(op->destination.stride_bytes / px - op->width);
    uint32_t fmt = op->destination.format == NX_IMAGE_RGB565 ? IPA_DPF_RGB565
                                                             : IPA_DPF_ARGB8888;
    ipa_pixel_format_convert_mode_set(IPA_FGTODE_PF_CONVERT);
    IPA_FMADDR = from;
    IPA_FLOFF = src_skip;
    IPA_FPCTL = FOREGROUND_PPF_L8;
    IPA_DMADDR = to;
    IPA_DLOFF = dst_skip;
    IPA_DPCTL = fmt;
    IPA_IMS = geometry;
    nx_arch_dsb();
    return nx_gd_ipa_table_state() == NX_SUCCESS &&
                   IPA_CTL == IPA_FGTODE_PF_CONVERT && IPA_FMADDR == from &&
                   IPA_FLOFF == src_skip && IPA_FPCTL == FOREGROUND_PPF_L8 &&
                   IPA_DMADDR == to && IPA_DLOFF == dst_skip &&
                   IPA_DPCTL == fmt && IPA_IMS == geometry
               ? NX_SUCCESS
               : NX_ERROR_IO;
}
nx_result_t nx_gd32_ipa_l8_submit(const nx_image_port_t* port,
                                  nx_request_t* req,
                                  const nx_gd32_ipa_l8_t* job,
                                  nx_time_us_t deadline) {
    nx_result_t rc = owner(port);
    if (rc != NX_SUCCESS)
        return rc;
    nx_gd_ipa_state_t* state = port->context;
    rc = nx_gd_ipa_accepting(state);
    if (rc != NX_SUCCESS)
        return rc;
    rc = validate(port, job, req, deadline);
    if (rc != NX_SUCCESS)
        return rc;
    rc = nx_request_prepare(req, deadline);
    if (rc == NX_SUCCESS)
        rc = nx_request_admit(req, NX_REQUEST_ACTIVE);
    if (rc != NX_SUCCESS)
        return rc;
    state->active = req;
    state->output_bytes = job->width * job->height *
                          nx_graphics_pixel_bytes(job->destination.format);
    state->palette_owned = true;
    rc = table(job->palette, deadline);
    if (rc == NX_SUCCESS)
        rc = indexed(job);
    nx_gd_ipa_kick(state, deadline, rc);
    return NX_SUCCESS;
}
nx_result_t nx_gd32_ipa_l8_cancel(const nx_image_port_t* port,
                                  nx_request_t* req) {
    nx_result_t rc = owner(port);
    if (rc != NX_SUCCESS)
        return rc;
    if (!nx_graphics_span(req, sizeof(*req), _Alignof(nx_request_t)))
        return NX_ERROR_INVALID;
    return nx_gd_ipa_cancel_receipt(port->context, req);
}
