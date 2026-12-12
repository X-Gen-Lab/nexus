/**
 * \file            ipa.c
 * \brief           Polled same-format GD32F470 DMA image fill and copy
 * \author          Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_ipa.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_rcu.h"
#include "graphics_checks.h"
#include "ipa_internal.h"
#include "nexus/arch/arch.h"
#ifndef NX_GD_IPA_COMPOSE
#define NX_GD_IPA_COMPOSE 0
#endif
#define IPA_ERRORS                                                             \
    (IPA_INTF_TAEIF | IPA_INTF_WCFIF | IPA_INTF_LACIF | IPA_INTF_LLFIF)
#define IPA_FLAGS (IPA_ERRORS | IPA_INTF_FTFIF | IPA_INTF_TLMIF)
#define IPA_IRQS                                                               \
    (IPA_CTL_TAEIE | IPA_CTL_FTFIE | IPA_CTL_TLMIE | IPA_CTL_LACIE |           \
     IPA_CTL_LLFIE | IPA_CTL_WCFIE)
#define WIDTH_MAX   0x3fffU
#define HEIGHT_MAX  0xffffU
#define SRAM0_BEGIN 0x20000000U
#define SRAM0_END   0x2001c000U
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool foreign_irq(void) {
    return NVIC_GetEnableIRQ(IPA_IRQn) || NVIC_GetPendingIRQ(IPA_IRQn);
}
static bool accessible(void) {
    return (RCU_AHB1EN & RCU_AHB1EN_IPAEN) &&
           !(RCU_AHB1RST & RCU_AHB1RST_IPARST);
}
static bool idle(void) {
    return !(IPA_CTL & (IPA_CTL_TEN | IPA_CTL_TST | IPA_CTL_THU | IPA_IRQS)) &&
           !(IPA_FPCTL & IPA_FPCTL_FLLEN) && !(IPA_BPCTL & IPA_BPCTL_BLLEN);
}
/* Only an idle, unclaimed engine may enter or leave the selected route. */
static bool neutral(void) {
    return idle() && IPA_CTL == 0U && IPA_INTF == 0U && IPA_FMADDR == 0U &&
           IPA_FLOFF == 0U && IPA_FPCTL == 0U && IPA_DMADDR == 0U &&
           IPA_DLOFF == 0U && IPA_DPCTL == 0U && IPA_DPV == 0U &&
           IPA_IMS == 0U && IPA_BMADDR == 0U && IPA_FLMADDR == 0U &&
           IPA_BLMADDR == 0U &&
           (!NX_GD_IPA_COMPOSE || (IPA_BLOFF == 0U && IPA_BPCTL == 0U));
}
static bool clear_job(nx_result_t* result) {
    if (!idle() || foreign_irq())
        return false;
    IPA_CTL = 0U;
    if (NX_GD_IPA_COMPOSE) {
        IPA_BMADDR = 0U;
        IPA_BLOFF = 0U;
        IPA_BPCTL = 0U;
    }
    IPA_FMADDR = 0U;
    IPA_FLOFF = 0U;
    IPA_FPCTL = 0U;
    IPA_DMADDR = 0U;
    IPA_DLOFF = 0U;
    IPA_DPCTL = 0U;
    IPA_DPV = 0U;
    IPA_IMS = 0U;
    /* An error can race the terminal indication. A W1C write clears only the
     * observed events, so a newly raised access error survives to the next
     * poll. */
    const uint32_t seen = IPA_INTF & IPA_FLAGS;
    if (seen & IPA_ERRORS)
        *result = NX_ERROR_IO;
    IPA_INTC = seen;
    nx_arch_dsb();
    return accessible() && neutral();
}
nx_result_t nx_gd_ipa_admit(const nx_gd_ipa_state_t* s) {
    if (!s)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (s->gate || s->open || s->active || foreign_irq() ||
        (RCU_AHB1RST & RCU_AHB1RST_IPARST) || (RCU_AHB1EN & RCU_AHB1EN_IPAEN))
        return NX_ERROR_BUSY;
    return NX_SUCCESS;
}
nx_result_t nx_gd_ipa_prepare(nx_gd_ipa_state_t* s, nx_time_us_t drain_us) {
    if (!drain_us || drain_us == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    nx_result_t result = nx_gd_ipa_admit(s);
    if (result != NX_SUCCESS)
        return result;
    if (!nx_gd32_system_ready())
        return NX_ERROR_STATE;
    nx_arch_irq_state_t mask = nx_arch_irq_save();
    if ((RCU_AHB1EN & RCU_AHB1EN_IPAEN) || (RCU_AHB1RST & RCU_AHB1RST_IPARST) ||
        foreign_irq()) {
        nx_arch_irq_restore(mask);
        return NX_ERROR_BUSY;
    }
    s->gate = true;
    rcu_periph_clock_enable(RCU_IPA);
    nx_arch_dsb();
    nx_arch_irq_restore(mask);
    if (!accessible())
        return NX_ERROR_IO;
    if (!neutral() || foreign_irq())
        return NX_ERROR_BUSY;
    s->open = true;
    s->drain_us = drain_us;
    return NX_SUCCESS;
}
static bool format_ok(nx_image_kind_t kind, nx_image_format_t fg,
                      nx_image_format_t bg, nx_image_format_t dst) {
    if (NX_GD_IPA_COMPOSE &&
        (kind == NX_IMAGE_CONVERT || kind == NX_IMAGE_BLEND))
        return nx_graphics_pixel_bytes(dst) && nx_graphics_pixel_bytes(fg) &&
               (kind != NX_IMAGE_BLEND || nx_graphics_pixel_bytes(bg));
    return nx_graphics_pixel_bytes(dst) &&
           (kind == NX_IMAGE_FILL || (kind == NX_IMAGE_COPY && fg == dst));
}
static nx_result_t query(void* context, nx_image_kind_t kind,
                         nx_image_format_t fg, nx_image_format_t bg,
                         nx_image_format_t dst, nx_image_constraints_t* out) {
    nx_gd_ipa_state_t* s = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s->open)
        return NX_ERROR_STATE;
    if (nx_graphics_overlap(out, sizeof(*out), s, sizeof(*s)) ||
        nx_graphics_overlap(out, sizeof(*out), (const void*)(uintptr_t)IPA,
                            0xc00U) ||
        nx_graphics_overlap(out, sizeof(*out), (const void*)(uintptr_t)RCU_BASE,
                            0x100U))
        return NX_ERROR_INVALID;
    if (!format_ok(kind, fg, bg, dst))
        return NX_ERROR_UNSUPPORTED;
    size_t px = nx_graphics_pixel_bytes(dst);
    /* The common alignment suffices for every buffer in a mixed-format job. */
    if (NX_GD_IPA_COMPOSE &&
        ((kind != NX_IMAGE_FILL && fg == NX_IMAGE_ARGB8888) ||
         (kind == NX_IMAGE_BLEND && bg == NX_IMAGE_ARGB8888)))
        px = 4U;
    *out = (nx_image_constraints_t){px, px, WIDTH_MAX, HEIGHT_MAX, WIDTH_MAX};
    return NX_SUCCESS;
}
bool nx_gd_ipa_bank(const void* data, size_t capacity, size_t stride,
                    size_t width, size_t pixel, const nx_gd_ipa_state_t* s,
                    uint32_t* row_skip) {
    uintptr_t addr = (uintptr_t)data;
    if (!pixel || !nx_graphics_span(data, capacity, pixel) ||
        addr < SRAM0_BEGIN || addr >= SRAM0_END ||
        capacity > SRAM0_END - addr || stride % pixel ||
        nx_graphics_overlap(data, capacity, s, sizeof(*s)))
        return false;
    /* Admit the register value once, before accepting any request loan. */
    size_t pixels = stride / pixel;
    if (pixels < width || pixels - width > WIDTH_MAX)
        return false;
    *row_skip = (uint32_t)(pixels - width);
    return true;
}
static uint32_t format_code(nx_image_format_t format) {
    return format == NX_IMAGE_RGB565 ? IPA_DPF_RGB565 : IPA_DPF_ARGB8888;
}
static bool guaranteed_alpha(const nx_image_source_t* source, uint8_t constant,
                             nx_image_alpha_t mode) {
    return constant && (mode == NX_IMAGE_ALPHA_REPLACE ||
                        source->format == NX_IMAGE_RGB565);
}
static uint32_t alpha_control(nx_image_alpha_t mode, uint8_t constant) {
    /* FAVCA and BAVCA use identical two-bit encodings at [17:16]. */
    return (mode == NX_IMAGE_ALPHA_REPLACE ? IPA_FG_ALPHA_MODE_1
                                           : IPA_FG_ALPHA_MODE_2) |
           ((uint32_t)constant << 24U);
}
static bool program(const nx_image_operation_t* op, uint32_t skip,
                    uint32_t back_skip, uint32_t out_skip) {
    const bool input = op->kind != NX_IMAGE_FILL;
    const uint32_t format = format_code(op->destination.format);
    uint32_t mode = input ? IPA_FGTODE : IPA_FILL_UP_DE;
    uint32_t from = input ? (uint32_t)(uintptr_t)op->foreground.data : 0U;
    uint32_t foreground = input ? format_code(op->foreground.format) : 0U;
    uint32_t behind = 0U, background = 0U;
    if (NX_GD_IPA_COMPOSE && op->kind == NX_IMAGE_CONVERT)
        mode = IPA_FGTODE_PF_CONVERT;
    if (NX_GD_IPA_COMPOSE && op->kind == NX_IMAGE_BLEND) {
        mode = IPA_FGBGTODE;
        foreground |=
            alpha_control(op->foreground_alpha_mode, op->foreground_alpha);
        behind = (uint32_t)(uintptr_t)op->background.data;
        background =
            format_code(op->background.format) |
            alpha_control(op->background_alpha_mode, op->background_alpha);
    }
    if (NX_GD_IPA_COMPOSE) {
        IPA_BMADDR = behind;
        IPA_BLOFF = back_skip;
        IPA_BPCTL = background;
    }
    uint32_t to = (uint32_t)(uintptr_t)op->destination.data;
    uint32_t geometry = ((uint32_t)op->width << 16U) | (uint32_t)op->height;
    ipa_pixel_format_convert_mode_set(mode);
    IPA_DMADDR = to;
    IPA_DLOFF = out_skip;
    IPA_DPCTL = format;
    IPA_DPV = op->fill_value;
    IPA_FMADDR = from;
    IPA_FLOFF = skip;
    IPA_FPCTL = foreground;
    IPA_IMS = geometry;
    nx_arch_dsb();
    if (NX_GD_IPA_COMPOSE && (IPA_BMADDR != behind || IPA_BLOFF != back_skip ||
                              IPA_BPCTL != background))
        return false;
    return IPA_CTL == mode && IPA_DMADDR == to && IPA_DLOFF == out_skip &&
           IPA_DPCTL == format && IPA_DPV == op->fill_value &&
           IPA_FMADDR == from && IPA_FLOFF == skip && IPA_FPCTL == foreground &&
           IPA_IMS == geometry && !IPA_INTF;
}
static void drain(nx_gd_ipa_state_t* s, nx_result_t reason) {
    if (nx_request_state(s->active) == NX_REQUEST_ACTIVE) {
        s->result = reason;
        /* An unrepresentable grace period cannot excuse a retained address. */
        if (nx_deadline_finite_after(nx_time_now_us(), s->drain_us,
                                     &s->stop_deadline) != NX_SUCCESS)
            s->stop_deadline = 0U;
        (void)nx_request_transition(s->active, NX_REQUEST_DRAINING);
    }
}
nx_result_t nx_gd_ipa_accepting(const nx_gd_ipa_state_t* s) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s->open || !nx_gd32_system_ready())
        return NX_ERROR_STATE;
    if (s->active || !accessible() || foreign_irq() || !neutral())
        return NX_ERROR_BUSY;
    return NX_SUCCESS;
}
void nx_gd_ipa_kick(nx_gd_ipa_state_t* s, nx_time_us_t deadline,
                    nx_result_t configuration) {
    if (configuration != NX_SUCCESS) {
        drain(s, configuration);
        return;
    }
    if (!accessible() || !nx_gd32_system_ready() || foreign_irq() || !idle()) {
        drain(s, NX_ERROR_IO);
        return;
    }
    if (nx_deadline_expired(deadline, nx_time_now_us())) {
        drain(s, NX_ERROR_TIMEOUT);
        return;
    }
    ipa_transfer_enable();
    nx_arch_dsb();
    if (!(IPA_CTL & IPA_CTL_TEN) && !(IPA_INTF & (IPA_ERRORS | IPA_INTF_FTFIF)))
        drain(s, NX_ERROR_IO);
}
#if defined(NX_GD_IPA_LOOKUP)
nx_result_t nx_gd_ipa_table_state(void) {
    if (!accessible() || !nx_gd32_system_ready() || foreign_irq())
        return NX_ERROR_STATE;
    return idle() && IPA_INTF == 0U ? NX_SUCCESS : NX_ERROR_IO;
}
#endif
static nx_result_t submit(void* context, nx_image_request_t* req) {
    nx_gd_ipa_state_t* s = context;
    nx_result_t admission = nx_gd_ipa_accepting(s);
    if (admission != NX_SUCCESS)
        return admission;
    if (nx_graphics_overlap(s, sizeof(*s), req, sizeof(*req)))
        return NX_ERROR_INVALID;
    const nx_image_operation_t* op = &req->operation;
    if (!format_ok(op->kind, op->foreground.format, op->background.format,
                   op->destination.format))
        return NX_ERROR_UNSUPPORTED;
    size_t px = nx_graphics_pixel_bytes(op->destination.format);
    uint32_t skip = 0U, back_skip = 0U, out_skip;
    if (op->width > WIDTH_MAX || op->height > HEIGHT_MAX ||
        !nx_gd_ipa_bank(op->destination.data, op->destination.capacity,
                        op->destination.stride_bytes, op->width, px, s,
                        &out_skip) ||
        (op->kind != NX_IMAGE_FILL &&
         !nx_gd_ipa_bank(op->foreground.data, op->foreground.capacity,
                         op->foreground.stride_bytes, op->width,
                         nx_graphics_pixel_bytes(op->foreground.format), s,
                         &skip)) ||
        req->base.deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    if (NX_GD_IPA_COMPOSE && op->kind == NX_IMAGE_BLEND) {
        if (!nx_gd_ipa_bank(op->background.data, op->background.capacity,
                            op->background.stride_bytes, op->width,
                            nx_graphics_pixel_bytes(op->background.format), s,
                            &back_skip))
            return NX_ERROR_INVALID;
        if (op->destination.format == NX_IMAGE_RGB565 &&
            !guaranteed_alpha(&op->foreground, op->foreground_alpha,
                              op->foreground_alpha_mode) &&
            !guaranteed_alpha(&op->background, op->background_alpha,
                              op->background_alpha_mode))
            return NX_ERROR_UNSUPPORTED;
    }
    if (nx_deadline_expired(req->base.deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    nx_result_t rc = nx_request_admit(&req->base, NX_REQUEST_ACTIVE);
    if (rc != NX_SUCCESS)
        return rc;
    s->active = &req->base;
    s->output_bytes = op->width * op->height * px;
    nx_gd_ipa_kick(s, req->base.deadline,
                   program(op, skip, back_skip, out_skip) ? NX_SUCCESS
                                                          : NX_ERROR_IO);
    return NX_SUCCESS;
}
static nx_result_t progress(nx_gd_ipa_state_t* s) {
    nx_request_t* req = s->active;
    if (!req)
        return NX_SUCCESS;
    if (!accessible() || !nx_gd32_system_ready() || foreign_irq() ||
        (IPA_CTL & IPA_IRQS)) {
        drain(s, NX_ERROR_IO);
        (void)nx_request_transition(req, NX_REQUEST_QUARANTINED);
        return NX_ERROR_IO;
    }
    uint32_t flags = IPA_INTF;
    if (flags & IPA_ERRORS) {
        drain(s, NX_ERROR_IO);
        s->result = NX_ERROR_IO;
    }
    if (nx_request_state(req) == NX_REQUEST_ACTIVE) {
        if ((flags & IPA_INTF_FTFIF) && idle())
            drain(s, NX_SUCCESS);
        else if (nx_deadline_expired(req->deadline, nx_time_now_us()))
            drain(s, NX_ERROR_TIMEOUT);
        else if (!(IPA_CTL & IPA_CTL_TEN))
            drain(s, NX_ERROR_IO);
        else
            return NX_ERROR_BUSY;
    }
    if (!idle() && (IPA_CTL & IPA_CTL_TEN)) {
        if (!(IPA_CTL & IPA_CTL_TST))
            ipa_transfer_stop_enable();
        nx_arch_dsb();
    }
    /* Zero address readbacks only prove withdrawal on a live IPA bus. */
    const bool detached = accessible() && idle() && clear_job(&s->result);
    nx_arch_dsb();
    if (!accessible() || !nx_gd32_system_ready() || foreign_irq() ||
        (!detached &&
         nx_deadline_expired(s->stop_deadline, nx_time_now_us()))) {
        (void)nx_request_transition(req, NX_REQUEST_QUARANTINED);
        return NX_ERROR_IO;
    }
    if (!detached)
        return NX_ERROR_BUSY;
    nx_result_t result = s->result;
    size_t bytes = result == NX_SUCCESS ? s->output_bytes : 0U;
    s->output_bytes = 0U;
    s->active = NULL;
    nx_request_settle(req, result, bytes);
    return NX_SUCCESS;
}
static nx_result_t service(void* context) {
    nx_gd_ipa_state_t* s = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    return s->open ? progress(s) : NX_ERROR_STATE;
}
nx_result_t nx_gd_ipa_cancel_receipt(nx_gd_ipa_state_t* s, nx_request_t* req) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!req || !s->open || s->active != req)
        return NX_ERROR_STATE;
    drain(s, NX_ERROR_CANCELLED);
    return NX_SUCCESS;
}
static nx_result_t cancel(void* context, nx_image_request_t* req) {
    return req ? nx_gd_ipa_cancel_receipt(context, &req->base)
               : NX_ERROR_INVALID;
}
nx_result_t nx_gd_ipa_close(nx_gd_ipa_state_t* s) {
    if (!s)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (s->active) {
        drain(s, NX_ERROR_CANCELLED);
        nx_result_t rc = progress(s);
        if (rc != NX_SUCCESS)
            return rc;
    }
    if (s->open && (!accessible() || !neutral() || foreign_irq()))
        return NX_ERROR_BUSY;
#if defined(NX_GD_IPA_LOOKUP)
    if (s->palette_owned) {
        nx_result_t result = nx_gd_ipa_scrub_palette(s);
        if (result != NX_SUCCESS)
            return result;
    }
#endif
    if (s->gate) {
        nx_arch_irq_state_t mask = nx_arch_irq_save();
        rcu_periph_clock_disable(RCU_IPA);
        nx_arch_dsb();
        nx_arch_irq_restore(mask);
        if (RCU_AHB1EN & RCU_AHB1EN_IPAEN)
            return NX_ERROR_IO;
        s->gate = false;
    }
    s->open = false;
    return NX_SUCCESS;
}
static nx_result_t stop(void* context) {
    return nx_gd_ipa_close(context);
}
const nx_image_ops_t nx_gd_ipa_ops = {.query = query,
                                      .submit = submit,
                                      .service = service,
                                      .cancel = cancel,
                                      .stop = stop};
