/**
 * \file            usb_device_controller.c
 * \brief           Bounded FS/HS PIO/DMA packet ownership and control epochs
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-10-11
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "usb_device_controller.h"
#include "nexus/arch/arch.h"
#include <string.h>

/** \brief RM0090 Rev22 tables203/213, with the actual core clock floor. */
uint8_t nx_usb_turnaround(uint8_t core, uint32_t ahb_hz) {
    if (core > NX_USB_CORE_HS_ULPI ||
        ahb_hz <= (core == NX_USB_CORE_FS ? 14200000U : 30000000U)) {
        return 0U;
    }
    if (core == NX_USB_CORE_HS_ULPI) {
        return 9U;
    }
    static const uint32_t upper[] = {15000000U, 16000000U, 17200000U,
                                     18500000U, 20000000U, 21800000U,
                                     24000000U, 27500000U, 32000000U};
    for (size_t i = 0U; i < sizeof(upper) / sizeof(upper[0]); ++i) {
        if (ahb_hz < upper[i]) {
            return (uint8_t)(15U - i);
        }
    }
    return 6U;
}

enum {
    AHB = 0x008U,
    USB = 0x00CU,
    CORE_RESET = 0x010U,
    INTERRUPT = 0x014U,
    MASK = 0x018U,
    RX_STATUS = 0x020U,
    RX_SIZE = 0x024U,
    TX0_SIZE = 0x028U,
    PHY = 0x038U,
    TX_SIZE = 0x100U,
    CONFIG = 0x800U,
    CONTROL = 0x804U,
    IN_MASK = 0x810U,
    OUT_MASK = 0x814U,
    EP_MASK = 0x81CU,
    TX_EMPTY_MASK = 0x834U,
    IN_EP = 0x900U,
    OUT_EP = 0xB00U,
    FIFO = 0x1000U
};
#define ENABLE         (UINT32_C(1) << 31U)
#define DISABLE        (UINT32_C(1) << 30U)
#define SNAK           (UINT32_C(1) << 27U)
#define CNAK           (UINT32_C(1) << 26U)
#define STALL          (UINT32_C(1) << 21U)
#define ACTIVE         (UINT32_C(1) << 15U)
#define DATA_PID       (UINT32_C(1) << 16U)
#define NAK_STATUS     (UINT32_C(1) << 17U)
#define DATA0          (UINT32_C(1) << 28U)
#define DMA_REQUEST    (UINT32_C(1) << 30U)
#define SETUP_DONE     UINT32_C(8)
#define SETUP_LOST     UINT32_C(64)
#define ISO_OUT_DROP   (UINT32_C(1) << 14U)
#define ISO_INCOMP_IN  (UINT32_C(1) << 20U)
#define ISO_INCOMP_OUT (UINT32_C(1) << 21U)
#define GEOMETRY_MASK  (0x7FFU | (3U << 18U) | (15U << 22U))
#define GLOBAL_MASK                                                            \
    ((1U << 4U) | (1U << 11U) | (1U << 12U) | (1U << 13U) | (1U << 18U) |      \
     (1U << 19U) | (1U << 31U))
/** \brief DMA drains RX internally, without software FIFO status pops. */
static uint32_t global_mask(const nx_usb_controller_t* c) {
    uint32_t mask = c->dma ? GLOBAL_MASK & ~(1U << 4U) : GLOBAL_MASK;
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        if (c->endpoints[i].transfer == NX_USB_PROFILE_ISOCHRONOUS)
            mask |= c->endpoints[i].in ? ISO_INCOMP_IN
                                       : ISO_INCOMP_OUT | ISO_OUT_DROP;
    }
    return mask;
}
#ifndef NX_USB_IRQ_ENABLE
/** \brief Direct NVIC configuration, without a hot access table. */
static void irq_enable(uintptr_t base, int irq, uint8_t priority,
                       uint8_t bits) {
    (void)base;
    unsigned number = (unsigned)irq;
    uintptr_t offset = (uintptr_t)(number / 32U) * 4U;
    *(volatile uint8_t*)(UINT32_C(0xE000E400) + number) =
        (uint8_t)(priority << (8U - bits));
    *(volatile uint32_t*)(UINT32_C(0xE000E280) + offset) = 1U << (number % 32U);
    *(volatile uint32_t*)(UINT32_C(0xE000E100) + offset) = 1U << (number % 32U);
}
#define NX_USB_IRQ_ENABLE(base, irq, priority, bits)                           \
    irq_enable((base), (irq), (priority), (bits))
#endif
#ifndef NX_USB_IRQ_DISABLE
/** \brief Disable and clear only the selected device vector. */
static void irq_disable(uintptr_t base, int irq) {
    (void)base;
    unsigned number = (unsigned)irq;
    uintptr_t offset = (uintptr_t)(number / 32U) * 4U;
    *(volatile uint32_t*)(UINT32_C(0xE000E180) + offset) = 1U << (number % 32U);
    *(volatile uint32_t*)(UINT32_C(0xE000E280) + offset) = 1U << (number % 32U);
}
#define NX_USB_IRQ_DISABLE(base, irq) irq_disable((base), (irq))
#endif
#ifndef NX_USB_IRQ_ENABLED
#define NX_USB_IRQ_ENABLED(base, irq)                                          \
    ((void)(base),                                                             \
     ((*(volatile uint32_t*)(UINT32_C(0xE000E100) +                            \
                             (uintptr_t)((unsigned)(irq) / 32U) * 4U) &        \
       (1U << ((unsigned)(irq) % 32U))) != 0U))
#endif
#ifndef NX_USB_IRQ_PRIORITY
#define NX_USB_IRQ_PRIORITY(base, irq, bits)                                   \
    ((void)(base),                                                             \
     (uint8_t)(*(volatile uint8_t*)(UINT32_C(0xE000E400) +                     \
                                    (uintptr_t)(uint16_t)(irq)) >>             \
               (8U - (bits))))
#endif
#ifndef NX_USB_IRQ_GROUP
#define NX_USB_IRQ_GROUP(base)                                                 \
    ((void)(base),                                                             \
     (uint8_t)((*(volatile uint32_t*)UINT32_C(0xE000ED0C) >> 8U) & 7U))
#endif

/** \brief Task methods cannot rely on masked/unprivileged peripheral progress.
 */
static bool task_context(void) {
    return !nx_arch_in_isr() && !nx_arch_irq_is_masked() &&
           nx_arch_is_privileged();
}
/** \brief Integer half-open spans reject arithmetic wrap conservatively. */
static bool overlap(const void* a, size_t an, const void* b, size_t bn) {
    uintptr_t av = (uintptr_t)a, bv = (uintptr_t)b;
    if (an > UINTPTR_MAX - av || bn > UINTPTR_MAX - bv) {
        return true;
    }
    return an != 0U && bn != 0U && av < bv + bn && bv < av + an;
}
enum {
    REMOTE_CONFIGURED = 1U,
    REMOTE_AUTHORIZED = 2U,
    REMOTE_SUSPEND_TIME = 4U,
    REMOTE_ISSUED = 8U,
    REMOTE_SUSPEND_ACKED = 16U,
    REMOTE_PULSE_US = 2001U,
    REMOTE_BOUND_MAX_US = 12998U
};
/** \brief New clock history is never substituted for an old suspend receipt. */
static uint64_t remote_epoch(const nx_usb_controller_t* c) {
    return c->clock.ops->epoch == NULL ? 0U
                                       : c->clock.ops->epoch(c->clock.context);
}
/** \brief The caller request carries the retained first terminal cause. */
static void remote_fail(nx_usb_remote_runtime_t* r, nx_result_t reason) {
    if (r->request == NULL)
        return;
    if (r->request->base.result == NX_SUCCESS ||
        (r->request->base.result == NX_ERROR_CANCELLED &&
         reason != NX_ERROR_CANCELLED))
        r->request->base.result = reason;
    if (nx_request_state(&r->request->base) == NX_REQUEST_ACTIVE)
        (void)nx_request_transition(&r->request->base, NX_REQUEST_DRAINING);
}
/** \brief Explicit service withdraws a pulse; no background timer is created.
 * A declared delay bound is an external proof obligation. Actual late service
 * remains a fault even when a later RWUSIG clear succeeds.
 */
static void remote_progress(nx_usb_controller_t* c) {
    if (!NEXUS_STM32F4_USB_REMOTE_WAKEUP)
        return;
    nx_usb_remote_runtime_t* r = c->remote;
    if (r == NULL || r->request == NULL)
        return;
    nx_usb_remote_wakeup_request_t* request = r->request;
    bool live = r->time_epoch != 0U && remote_epoch(c) == r->time_epoch;
    nx_time_us_t now = live ? nx_time_now_us() : 0U;
    live = live && remote_epoch(c) == r->time_epoch && now >= r->time_us &&
           now >= r->before_us && now != NX_DEADLINE_NEVER;
    const uint64_t limit =
        REMOTE_PULSE_US + (uint64_t)request->max_service_delay_us;
    if (!live) {
        remote_fail(r, NX_ERROR_STATE);
        c->snapshot.closing = true;
    } else if (now - r->before_us > limit || now >= request->base.deadline) {
        remote_fail(r, NX_ERROR_TIMEOUT);
        c->snapshot.closing = true;
    }
    const nx_result_t reason = request->base.result;
    if (live && now - r->time_us < REMOTE_PULSE_US &&
        reason != NX_ERROR_STATE && reason != NX_ERROR_IO)
        return;
    NX_USB_WRITE(c->registers, CONTROL,
                 NX_USB_READ(c->registers, CONTROL) & ~1U);
    nx_arch_dsb();
    if ((NX_USB_READ(c->registers, CONTROL) & 1U) != 0U) {
        remote_fail(r, NX_ERROR_IO);
        c->snapshot.closing = true;
        (void)nx_request_transition(&request->base, NX_REQUEST_QUARANTINED);
        return;
    }
    /* Observe actual withdrawal before publishing any successful timing. */
    live = live && remote_epoch(c) == r->time_epoch;
    now = live ? nx_time_now_us() : 0U;
    live = live && remote_epoch(c) == r->time_epoch && now >= r->time_us &&
           now >= r->before_us && now != NX_DEADLINE_NEVER;
    if (!live) {
        remote_fail(r, NX_ERROR_STATE);
        c->snapshot.closing = true;
    } else if (now - r->before_us > limit || now >= request->base.deadline) {
        remote_fail(r, NX_ERROR_TIMEOUT);
        c->snapshot.closing = true;
    }
    const nx_result_t result = request->base.result;
    r->request = NULL;
    if (!c->snapshot.suspended)
        r->flags &= (uint8_t) ~(REMOTE_SUSPEND_TIME | REMOTE_ISSUED |
                                REMOTE_SUSPEND_ACKED);
    nx_request_settle(&request->base, result, 0U);
}
/** \brief Optional runtime belongs to the same static controller lifetime. */
static bool remote_plan_valid(const nx_usb_controller_t* c) {
    if (!NEXUS_STM32F4_USB_REMOTE_WAKEUP)
        return c->remote == NULL;
    const nx_usb_remote_runtime_t* r = c->remote;
    if (r == NULL)
        return true;
    if (c->clock.ops->epoch == NULL || overlap(r, sizeof(*r), c, sizeof(*c)) ||
        overlap(r, sizeof(*r), c->endpoints,
                c->endpoint_count * sizeof(*c->endpoints)) ||
        overlap(r, sizeof(*r), c->events, c->capacity * sizeof(*c->events)) ||
        overlap(r, sizeof(*r), c->clock.context, c->clock.context_size) ||
        overlap(r, sizeof(*r), c->clock.ops, sizeof(*c->clock.ops)) ||
        (c->wake != NULL && overlap(r, sizeof(*r), c->wake, sizeof(*c->wake))))
        return false;
    if (c->dma) {
        if (overlap(r, sizeof(*r), c->dma_storage,
                    c->endpoint_count * sizeof(*c->dma_storage)) ||
            overlap(r, sizeof(*r), c->dma_regions,
                    c->dma_region_count * sizeof(*c->dma_regions)))
            return false;
        for (size_t i = 0U; i < c->endpoint_count; ++i)
            if (overlap(r, sizeof(*r), c->dma_storage[i].bytes,
                        c->dma_storage[i].capacity))
                return false;
    }
    return r->request == NULL;
}
/** \brief Core geometry never infers the negotiated PHY from the name HS. */
static uint8_t endpoint_numbers(const nx_usb_controller_t* c) {
    return c->core == NX_USB_CORE_FS ? 4U : 6U;
}
/** \brief Use the physical FIFO depth of the selected controller. */
static uint16_t fifo_words(const nx_usb_controller_t* c) {
#ifdef NX_DWC_GD32F470_HS
    if (c->core != NX_USB_CORE_FS)
        return 1280U;
#endif
    return c->core == NX_USB_CORE_FS ? 320U : 1024U;
}
/** \brief Only external ULPI selects high-speed packet geometry. */
static uint16_t packet_limit(const nx_usb_controller_t* c) {
    return c->core == NX_USB_CORE_HS_ULPI ? 1024U : 64U;
}
/** \brief ULPI full-speed fallback changes active MPS, not selected maxima. */
static uint16_t effective_mps(const nx_usb_endpoint_t* ep) {
    const uint16_t fs_limit =
        ep->transfer == NX_USB_PROFILE_ISOCHRONOUS ? 1023U : 64U;
    if (ep->controller->core == NX_USB_CORE_HS_ULPI && ep->number != 0U &&
        ep->controller->snapshot.speed == NX_USB_DEVICE_FULL_SPEED &&
        ep->max_packet > fs_limit) {
        return fs_limit;
    }
    return ep->max_packet;
}
/** \brief Exact selected direction, bounded by the actual eight directions. */
static nx_usb_endpoint_t* endpoint(nx_usb_controller_t* c, uint8_t number,
                                   bool in) {
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        nx_usb_endpoint_t* ep = &c->endpoints[i];
        if (ep->number == number && ep->in == in) {
            return ep;
        }
    }
    return NULL;
}
/** \brief Endpoint register stride is asserted against both locked SDKs. */
static uint32_t ep_offset(const nx_usb_endpoint_t* ep) {
    return (ep->in ? IN_EP : OUT_EP) + (uint32_t)ep->number * 32U;
}
/** \brief Defined FS W1C events exclude the read-only IN TXFE status bit. */
static uint32_t ep_flags(const nx_usb_endpoint_t* ep) {
    return NX_USB_READ(ep->controller->registers, ep_offset(ep) + 8U) &
           (ep->controller->dma ? 0x5FU : 0x5BU);
}
/** \brief OUT0 SETUP belongs to its controller epoch, not an old packet. */
static uint32_t packet_flags(const nx_usb_endpoint_t* ep) {
    uint32_t flags = ep_flags(ep);
    if (ep->controller->dma && !ep->in && ep->number == 0U)
        flags &= ~(SETUP_DONE | SETUP_LOST);
    return flags;
}
/** \brief Selected bulk/interrupt DATA PID commands never apply to EP0. */
static bool uses_data_toggle(const nx_usb_endpoint_t* ep) {
    return ep->number != 0U && (ep->transfer == NX_USB_PROFILE_BULK ||
                                ep->transfer == NX_USB_PROFILE_INTERRUPT);
}
#ifdef NX_DWC_GD32F470_HS
#define NX_DWC_CLOCKED(c) nx_gd32_usbhs_clocked(c)
#else
#define NX_DWC_CLOCKED(c) true
#endif
/** \brief Cold polls have a finite work budget and never depend on USB frames.
 */
static bool wait_bits(nx_usb_controller_t* c, uint32_t offset, uint32_t mask,
                      uint32_t value) {
    for (uint32_t i = 0U; i < c->poll_limit; ++i) {
        NX_USB_POLL(c->registers);
        if (!NX_DWC_CLOCKED(c))
            return false;
        uint32_t observed = NX_USB_READ(c->registers, offset);
        if (!NX_DWC_CLOCKED(c))
            return false;
        if ((observed & mask) == value) {
            return true;
        }
    }
    return false;
}
/** \brief Cold FIFO flush excludes all packet admission. */
static bool cold_flush(nx_usb_controller_t* c, uint32_t command) {
    if (!NX_DWC_CLOCKED(c))
        return false;
    NX_USB_WRITE(c->registers, CORE_RESET, command);
    if (!wait_bits(c, CORE_RESET, command & 0x31U, 0U)) {
        return false;
    }
    /* At <=200MHz, sixteen ordered AHB reads exceed three 48MHz PHY cycles. */
    for (unsigned i = 0U; i < 16U; ++i) {
        if (!NX_DWC_CLOCKED(c))
            return false;
        (void)NX_USB_READ(c->registers, CORE_RESET);
    }
    nx_arch_dsb();
    return NX_DWC_CLOCKED(c);
}
/** \brief ES0182 Rev19 section2.14.6 excludes immediate DAD/PFIVL reads. */
static uint32_t configuration_write(nx_usb_controller_t* c, uint32_t value) {
    NX_USB_WRITE(c->registers, CONFIG, value);
    /* Sixteen ordered AHB reads exceed three 48 MHz PHY cycles at <=200 MHz.
     * Read the global reset register, outside endpoint/FIFO write sequences. */
    for (unsigned i = 0U; i < 16U; ++i) {
        (void)NX_USB_READ(c->registers, CORE_RESET);
    }
    nx_arch_dsb();
    return NX_USB_READ(c->registers, CONFIG);
}
/** \brief Hot flush is one command/readback, never the cold poll budget. */
static bool hot_flush(nx_usb_controller_t* c, uint32_t command) {
    if (!NX_DWC_CLOCKED(c))
        return false;
    if ((NX_USB_READ(c->registers, CORE_RESET) & 0x31U) != 0U) {
        return false;
    }
    NX_USB_WRITE(c->registers, CORE_RESET, command);
    nx_arch_dsb();
    if (!NX_DWC_CLOCKED(c))
        return false;
    if ((NX_USB_READ(c->registers, CORE_RESET) & 0x31U) != 0U) {
        return false;
    }
    for (unsigned i = 0U; i < 16U; ++i) {
        if (!NX_DWC_CLOCKED(c))
            return false;
        (void)NX_USB_READ(c->registers, CORE_RESET);
    }
    return NX_DWC_CLOCKED(c);
}
/** \brief Validate every immutable plan before retaining clock or touching
 * MMIO. */
static bool plan_valid(nx_usb_controller_t* c) {
#if defined(NX_DWC_GD32F470_HS)
    if (!c || c->core == NX_USB_CORE_FS ||
        c->turnaround != (c->core == NX_USB_CORE_HS_ULPI ? 9U : 5U) ||
        c->vbus_sensing != (c->core == NX_USB_CORE_HS_ULPI) || c->dma ||
        c->remote || (c->endpoint_count != 2U && c->endpoint_count != 5U))
        return false;
    const uint8_t minimum_turnaround = 5U;
#elif defined(NX_DWC_GD32F470_FS)
    if (c == NULL || c->core != NX_USB_CORE_FS || c->turnaround != 5U ||
        (c->endpoint_count != 2U && c->endpoint_count != 4U &&
         c->endpoint_count != 5U) ||
        c->dma || c->vbus_sensing || c->remote != NULL)
        return false;
    const uint8_t minimum_turnaround = 5U;
#else
    const uint8_t minimum_turnaround = 6U;
#endif
    if (c == NULL || c->registers == 0U || c->endpoints == NULL ||
        c->core > NX_USB_CORE_HS_ULPI || c->turnaround < minimum_turnaround ||
        c->turnaround > 15U || c->endpoint_count < 2U ||
        c->endpoint_count > (size_t)endpoint_numbers(c) * 2U ||
        c->events == NULL || c->capacity == 0U ||
        c->capacity > SIZE_MAX / sizeof(*c->events) || c->poll_limit == 0U ||
        c->drain_timeout_us == 0U || c->snapshot.started || c->clock_retained ||
        c->clock.ops == NULL || c->clock.ops->retain == NULL ||
        c->clock.ops->release == NULL || c->clock.ops->validate == NULL ||
        c->clock.context == NULL || c->clock.context_size == 0U ||
        c->snapshot.epoch == UINT64_MAX ||
        overlap(c, sizeof(*c), c->clock.ops, sizeof(*c->clock.ops)) ||
        overlap(c->endpoints, c->endpoint_count * sizeof(*c->endpoints),
                c->clock.ops, sizeof(*c->clock.ops)) ||
        overlap(c->events, c->capacity * sizeof(*c->events), c->clock.ops,
                sizeof(*c->clock.ops)) ||
        overlap(c->clock.context, c->clock.context_size, c->clock.ops,
                sizeof(*c->clock.ops)) ||
        overlap(c, sizeof(*c), c->clock.context, c->clock.context_size) ||
        overlap(c->endpoints, c->endpoint_count * sizeof(*c->endpoints),
                c->clock.context, c->clock.context_size) ||
        overlap(c->events, c->capacity * sizeof(*c->events), c->clock.context,
                c->clock.context_size) ||
        c->rx_fifo_words < 48U ||
        c->rx_fifo_words > (c->core == NX_USB_CORE_FS ? 256U : fifo_words(c)) ||
        nx_irq_wake_validate(NULL, &c->irq_policy, &c->irq) != NX_SUCCESS ||
        overlap(c, sizeof(*c), c->endpoints,
                c->endpoint_count * sizeof(*c->endpoints)) ||
        overlap(c, sizeof(*c), c->events, c->capacity * sizeof(*c->events)) ||
        overlap(c->endpoints, c->endpoint_count * sizeof(*c->endpoints),
                c->events, c->capacity * sizeof(*c->events))) {
        return false;
    }
    bool in0 = false, out0 = false;
    uint8_t in_used = 0U, highest_in = 0U;
    uint16_t largest_out = 64U;
    uint32_t fifo_end = c->rx_fifo_words;
    size_t out_count = 0U;
    size_t iso_out_count = 0U;
    if (c->dma) {
        if (c->core == NX_USB_CORE_FS || c->dma_storage == NULL ||
            c->dma_regions == NULL || c->dma_region_count == 0U ||
            c->dma_region_count > SIZE_MAX / sizeof(*c->dma_regions) ||
            overlap(c, sizeof(*c), c->dma_storage,
                    c->endpoint_count * sizeof(*c->dma_storage)))
            return false;
        for (size_t i = 0U; i < c->endpoint_count; ++i) {
            const nx_usb_dma_storage_t* storage = &c->dma_storage[i];
            size_t minimum =
                ((size_t)c->endpoints[i].max_packet + 3U) & ~(size_t)3U;
            /* A control OUT packet and up to three SETUPs use one advancing
             * DMA address (RM0090 35.12.4, DOEPDMA0). Keep their entire tail.
             */
            if (!c->endpoints[i].in && c->endpoints[i].number == 0U)
                minimum += 24U;
            else if (minimum < 24U)
                minimum = 24U;
            if (storage->capacity < minimum || storage->capacity > UINT32_MAX ||
                (uintptr_t)storage->bytes >
                    UINT32_MAX - (storage->capacity - 1U) ||
                nx_dma_buffer_validate(
                    c->dma_regions, c->dma_region_count, storage->bytes,
                    storage->capacity, 4U,
                    c->endpoints[i].in ? NX_DMA_TO_DEVICE
                                       : NX_DMA_FROM_DEVICE) != NX_SUCCESS ||
                overlap(storage->bytes, storage->capacity, c, sizeof(*c)) ||
                overlap(storage->bytes, storage->capacity, c->endpoints,
                        c->endpoint_count * sizeof(*c->endpoints)) ||
                overlap(storage->bytes, storage->capacity, c->events,
                        c->capacity * sizeof(*c->events)) ||
                overlap(storage->bytes, storage->capacity, c->clock.context,
                        c->clock.context_size) ||
                overlap(storage->bytes, storage->capacity, c->dma_storage,
                        c->endpoint_count * sizeof(*c->dma_storage)) ||
                overlap(storage->bytes, storage->capacity, c->dma_regions,
                        c->dma_region_count * sizeof(*c->dma_regions)))
                return false;
            for (size_t j = 0U; j < i; ++j) {
                if (overlap(storage->bytes, storage->capacity,
                            c->dma_storage[j].bytes,
                            c->dma_storage[j].capacity))
                    return false;
            }
        }
    } else if (c->dma_storage != NULL || c->dma_regions != NULL ||
               c->dma_region_count != 0U) {
        return false;
    }
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        nx_usb_endpoint_t* ep = &c->endpoints[i];
        if (ep->number >= endpoint_numbers(c) || ep->request != NULL) {
            return false;
        }
        if (ep->number == 0U) {
            if (ep->transfer != NX_USB_PROFILE_CONTROL ||
                ep->max_packet != 64U) {
                return false;
            }
            if (ep->in) {
                in0 = true;
            } else {
                out0 = true;
            }
        } else if (ep->transfer == NX_USB_PROFILE_BULK) {
            bool valid = c->core == NX_USB_CORE_HS_ULPI
                             ? ep->max_packet == 512U
                             : ep->max_packet == 8U || ep->max_packet == 16U ||
                                   ep->max_packet == 32U ||
                                   ep->max_packet == 64U;
            if (!valid) {
                return false;
            }
        } else if (ep->transfer == NX_USB_PROFILE_ISOCHRONOUS) {
            if (ep->max_packet == 0U ||
                ep->max_packet >
                    (c->core == NX_USB_CORE_HS_ULPI ? 1024U : 1023U))
                return false;
        } else if (ep->transfer != NX_USB_PROFILE_INTERRUPT ||
                   ep->max_packet == 0U || ep->max_packet > packet_limit(c)) {
            return false;
        }
        if (ep->in &&
            (ep->fifo_words < 16U ||
             (ep->number == 0U && ep->fifo_words > 256U) ||
             ep->fifo_words < (uint16_t)((ep->max_packet + 3U) / 4U) ||
             ep->fifo_start < c->rx_fifo_words ||
             (uint32_t)ep->fifo_start + ep->fifo_words > fifo_words(c))) {
            return false;
        }
        if (!ep->in && (ep->fifo_start != 0U || ep->fifo_words != 0U)) {
            return false;
        }
        if (ep->in) {
            in_used |= (uint8_t)(1U << ep->number);
            if (ep->number > highest_in)
                highest_in = ep->number;
            uint32_t end = (uint32_t)ep->fifo_start + ep->fifo_words;
            if (end > fifo_end)
                fifo_end = end;
        } else {
            ++out_count;
            if (ep->transfer == NX_USB_PROFILE_ISOCHRONOUS)
                ++iso_out_count;
            if (ep->max_packet > largest_out)
                largest_out = ep->max_packet;
        }
        for (size_t j = 0U; j < i; ++j) {
            const nx_usb_endpoint_t* other = &c->endpoints[j];
            if (ep->number == other->number && ep->in == other->in) {
                return false;
            }
            if (ep->in && other->in &&
                ep->fifo_start < other->fifo_start + other->fifo_words &&
                other->fifo_start < ep->fifo_start + ep->fifo_words) {
                return false;
            }
        }
    }
    /* RM35.10.1: SETUP10 + global NAK1 + packet/status + OUT completion.
     * The pinned PCDEx requires 16 words for every lower unused IN FIFO.
     * Reserve 32 words in DMA mode, covering the six numbered DMA banks. */
    for (uint8_t number = 1U; number < highest_in; ++number) {
        if ((in_used & (1U << number)) == 0U)
            fifo_end += 16U;
    }
    if (c->dma)
        fifo_end += 32U;
    size_t packet_words = ((size_t)largest_out + 3U) / 4U + 1U;
    size_t minimum_rx =
        11U + packet_words * (iso_out_count > 1U ? 2U : 1U) + out_count;
    return in0 && out0 && c->rx_fifo_words >= minimum_rx &&
           fifo_end <= fifo_words(c) && remote_plan_valid(c);
}
/** \brief Pure validation also admits cold plans before their pin effects. */
nx_result_t nx_usb_controller_plan_validate(nx_usb_controller_t* c) {
    return plan_valid(c) ? NX_SUCCESS : NX_ERROR_INVALID;
}
/** \brief Exact selected direction storage, separate from application loans. */
static const nx_usb_dma_storage_t* dma_storage(const nx_usb_endpoint_t* ep) {
    return &ep->controller
                ->dma_storage[(size_t)(ep - ep->controller->endpoints)];
}
/** \brief Endpoint disable and AHB idle precede DMA address readback. */
static bool dma_detached(nx_usb_endpoint_t* ep) {
    nx_usb_controller_t* c = ep->controller;
    if (!c->dma)
        return true;
    /* A pending controller SETUP receipt still needs this advancing address.
     * Joining the old packet must not erase a different epoch's final slot. */
    if (!ep->in && ep->number == 0U &&
        ((ep->observed | ep_flags(ep)) & (SETUP_DONE | SETUP_LOST)) != 0U)
        return false;
    if ((NX_USB_READ(c->registers, ep_offset(ep)) & ENABLE) != 0U ||
        (NX_USB_READ(c->registers, CORE_RESET) & (ENABLE | DMA_REQUEST)) !=
            ENABLE)
        return false;
    NX_USB_WRITE(c->registers, ep_offset(ep) + 20U, 0U);
    nx_arch_dsb();
    return NX_USB_READ(c->registers, ep_offset(ep) + 20U) == 0U &&
           (NX_USB_READ(c->registers, CORE_RESET) & (ENABLE | DMA_REQUEST)) ==
               ENABLE;
}
/** \brief Exact selected direction bit; EP0 has separate lifecycle ownership.
 */
static uint32_t endpoint_interrupt_bit(const nx_usb_endpoint_t* ep) {
    return 1U << (ep->number + (ep->in ? 0U : 16U));
}
/** \brief Immutable nonzero geometry excludes OUT-only reserved FIFO fields. */
static uint32_t endpoint_type(const nx_usb_endpoint_t* ep) {
    return ep->transfer == NX_USB_PROFILE_ISOCHRONOUS ? 1U
           : ep->transfer == NX_USB_PROFILE_INTERRUPT ? 3U
                                                      : 2U;
}
/** \brief Live fallback changes MPS without changing the selected transport. */
static uint32_t endpoint_geometry(const nx_usb_endpoint_t* ep) {
    return (uint32_t)effective_mps(ep) | (endpoint_type(ep) << 18U) |
           (ep->in ? (uint32_t)ep->number << 22U : 0U);
}
/** \brief Preserve every other selected route and prove the complete RMW. */
static bool set_endpoint_mask(nx_usb_endpoint_t* ep, bool active) {
    uintptr_t base = ep->controller->registers;
    uint32_t before = NX_USB_READ(base, EP_MASK);
    uint32_t bit = endpoint_interrupt_bit(ep);
    uint32_t after = active ? before | bit : before & ~bit;
    if (after != before) {
        NX_USB_WRITE(base, EP_MASK, after);
    }
    nx_arch_dsb();
    return NX_USB_READ(base, EP_MASK) == after;
}
/** \brief Post-command IN hints carry no packet; entry flags must be empty. */
static bool activation_hints(nx_usb_endpoint_t* ep, bool task_wait) {
    uint32_t flags = ep_flags(ep);
    if ((flags & ~(ep->in ? 0x50U : 0U)) != 0U) {
        return false;
    }
    if (flags != 0U) {
        NX_USB_WRITE(ep->controller->registers, ep_offset(ep) + 8U, flags);
        nx_arch_dsb();
    }
    return task_wait ? wait_bits(ep->controller, ep_offset(ep) + 8U, 0x5BU, 0U)
                     : ep_flags(ep) == 0U;
}
/** \brief Fresh activation programs DATA0/NAK, never transfer size or EPENA. */
static bool activate_endpoint(nx_usb_endpoint_t* ep, uint32_t control) {
    uintptr_t base = ep->controller->registers;
    uint32_t geometry = endpoint_geometry(ep);
    uint32_t commands = ENABLE | DISABLE | SNAK | CNAK | DATA0 | (1U << 29U);
    control = (control & ~(GEOMETRY_MASK | ACTIVE | STALL | commands)) |
              geometry | ACTIVE | SNAK | (uses_data_toggle(ep) ? DATA0 : 0U);
    NX_USB_WRITE(base, ep_offset(ep), control);
    nx_arch_dsb();
    uint32_t mask = GEOMETRY_MASK | ACTIVE | ENABLE | DISABLE | STALL |
                    (uses_data_toggle(ep) ? DATA_PID : 0U) | NAK_STATUS;
    uint32_t expected = geometry | ACTIVE | NAK_STATUS;
    return wait_bits(ep->controller, ep_offset(ep), mask, expected) &&
           activation_hints(ep, true);
}
/** \brief Task waits are bounded; reset IRQ retries without a polling loop. */
static bool deactivate_endpoint(nx_usb_endpoint_t* ep, bool task_wait) {
    uintptr_t base = ep->controller->registers;
    bool masked = set_endpoint_mask(ep, false);
    uint32_t control = NX_USB_READ(base, ep_offset(ep));
    if ((control & (ENABLE | DISABLE)) != 0U) {
        return false;
    }
    if ((control & ACTIVE) != 0U) {
        uint32_t commands = SNAK | CNAK | DATA0 | (1U << 29U);
        NX_USB_WRITE(base, ep_offset(ep),
                     (control & ~(ACTIVE | commands)) | SNAK);
        nx_arch_dsb();
        uint32_t preserved = GEOMETRY_MASK | STALL | DATA_PID;
        uint32_t mask = preserved | ACTIVE | ENABLE | DISABLE | NAK_STATUS;
        uint32_t expected = (control & preserved) | NAK_STATUS;
        bool observed =
            task_wait ? wait_bits(ep->controller, ep_offset(ep), mask, expected)
                      : (NX_USB_READ(base, ep_offset(ep)) & mask) == expected;
        if (!observed) {
            return false;
        }
    }
    /* Mask failure must not skip safe best-effort active withdrawal. */
    bool clear = activation_hints(ep, task_wait);
    return masked && clear;
}
/** \brief Reset withdrawal follows genuine loan/FIFO drain on both families. */
static bool reset_nonzero_endpoints(nx_usb_controller_t* c) {
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        nx_usb_endpoint_t* ep = &c->endpoints[i];
        if (ep->number != 0U && (ep->request != NULL || ep->disable_requested ||
                                 !deactivate_endpoint(ep, false))) {
            return false;
        }
    }
    return true;
}
/** \brief Keep EP0 SETUP reception armed, without borrowing application
 * buffers. */
static void arm_setup(nx_usb_controller_t* c) {
    nx_usb_endpoint_t* ep = endpoint(c, 0U, false);
    if (ep == NULL || ep->request != NULL || c->snapshot.closing ||
        c->setup_pending || c->reset_pending) {
        return;
    }
    uint32_t offset = ep_offset(ep);
    /* DOEPTSIZ0 is software-owned only with EPENA clear (RM0090 p1456).
     * Never rewind a live/unfinished SETUP epoch or a delayed AHB write. */
    if ((NX_USB_READ(c->registers, offset) & ENABLE) != 0U ||
        (c->dma &&
         (((ep->observed | ep_flags(ep)) & (SETUP_DONE | SETUP_LOST)) != 0U ||
          (NX_USB_READ(c->registers, CORE_RESET) & (ENABLE | DMA_REQUEST)) !=
              ENABLE)))
        return;
    if (c->dma) {
        NX_USB_WRITE(c->registers, offset + 20U,
                     (uint32_t)(uintptr_t)dma_storage(ep)->bytes);
        nx_arch_dsb();
    }
    NX_USB_WRITE(c->registers, offset + 16U, (3U << 29U) | (1U << 19U) | 24U);
    NX_USB_WRITE(c->registers, offset,
                 (NX_USB_READ(c->registers, offset) & ~STALL) | ENABLE | CNAK);
}
/** \brief Cold FS-only PIO start, no DMA or role inference. */
nx_result_t nx_usb_controller_initialize(nx_usb_controller_t* c) {
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (!plan_valid(c)) {
        return NX_ERROR_INVALID;
    }
    nx_result_t result = c->clock.ops->validate(c->clock.context);
    if (result != NX_SUCCESS) {
        return result;
    }
    result = c->clock.ops->retain(c->clock.context);
    if (result != NX_SUCCESS) {
        return result;
    }
    c->clock_retained = true;
    if (NEXUS_STM32F4_USB_REMOTE_WAKEUP && c->remote != NULL)
        memset(c->remote, 0, sizeof(*c->remote));
    c->snapshot.started = true;
    c->snapshot.closing = true;
    c->snapshot.speed = NX_USB_DEVICE_SPEED_UNKNOWN;
    /* Failed cold start is still an owner: every validated direction must be
     * bound before the first MMIO operation can fail and require stop. */
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        c->endpoints[i].controller = c;
    }
    uintptr_t base = c->registers;
    NX_USB_WRITE(base, AHB, 0U);
    NX_USB_WRITE(base, MASK, 0U);
    NX_USB_IRQ_DISABLE(base, c->irq.irq_number);
    const bool ulpi = c->core == NX_USB_CORE_HS_ULPI;
#if defined(NX_DWC_GD32F470_HS) || defined(NX_DWC_GD32F470_FS)
#ifdef NX_DWC_GD32F470_HS
    result = nx_gd32_usbhs_phy_start(c);
#else
    result = nx_gd32_usbfs_phy_start(c);
#endif
    if (result != NX_SUCCESS)
        return result;
#else
    NX_USB_WRITE(base, USB,
                 (1U << 30U) | (ulpi ? 0U : 1U << 6U) |
                     ((uint32_t)c->turnaround << 10U));
    if (!wait_bits(c, CORE_RESET, ENABLE, ENABLE) || !cold_flush(c, 1U) ||
        !wait_bits(c, INTERRUPT, 1U, 0U) ||
        !cold_flush(c, (0x10U << 6U) | 32U) || !cold_flush(c, 16U)) {
        return NX_ERROR_IO;
    }
    NX_USB_WRITE(base, CONTROL, 2U);
    NX_USB_WRITE(base, PHY,
                 (ulpi ? 0U : 1U << 16U) |
                     (c->vbus_sensing ? 1U << 19U : 1U << 21U));
#endif
#ifdef NX_DWC_GD32F470_HS
    if (!nx_gd32_usbhs_accessible(c))
        return NX_ERROR_STATE;
#endif
    /* Sensed board paths remain disconnected until a true B-session. */
    const uint32_t b_session_valid = 1U << 19U;
    if (c->vbus_sensing && !wait_bits(c, 0U, b_session_valid, b_session_valid))
        return NX_ERROR_STATE;
    NX_USB_WRITE(base, CONFIG, ulpi ? 0U : 3U);
    NX_USB_WRITE(base, RX_SIZE, c->rx_fifo_words);
    uint32_t reserved_start = c->rx_fifo_words;
    uint8_t highest_in = 0U;
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        const nx_usb_endpoint_t* ep = &c->endpoints[i];
        if (ep->in) {
            uint32_t end = (uint32_t)ep->fifo_start + ep->fifo_words;
            if (end > reserved_start)
                reserved_start = end;
            if (ep->number > highest_in)
                highest_in = ep->number;
        }
    }
    for (uint8_t number = 1U; number < highest_in; ++number) {
        if (endpoint(c, number, true) == NULL) {
            uint32_t offset = TX_SIZE + (uint32_t)number * 4U;
            uint32_t value = (16U << 16U) | reserved_start;
            NX_USB_WRITE(base, offset, value);
            if (NX_USB_READ(base, offset) != value)
                return NX_ERROR_IO;
            reserved_start += 16U;
        }
    }
    uint32_t ep_mask = 0U;
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        nx_usb_endpoint_t* ep = &c->endpoints[i];
        ep->controller = c;
        ep->halted = false;
        ep->received = 0U;
        ep->rx_seen = false;
        ep->disable_requested = false;
        ep->observed = 0U;
        uint32_t offset = ep_offset(ep);
        uint32_t control = SNAK | (ep->number == 0U ? ACTIVE : 0U);
        if (ep->number != 0U) {
            control |= (uint32_t)ep->max_packet | (endpoint_type(ep) << 18U) |
                       (uses_data_toggle(ep) ? DATA0 : 0U);
        }
        if (ep->in) {
            control |= (uint32_t)ep->number << 22U;
            uint32_t fifo = ((uint32_t)ep->fifo_words << 16U) | ep->fifo_start;
            uint32_t fifo_offset = ep->number == 0U
                                       ? TX0_SIZE
                                       : TX_SIZE + (uint32_t)ep->number * 4U;
            NX_USB_WRITE(base, fifo_offset, fifo);
            if (NX_USB_READ(base, fifo_offset) != fifo) {
                return NX_ERROR_IO;
            }
        }
        NX_USB_WRITE(base, offset, control);
        NX_USB_WRITE(base, offset + 8U, c->dma ? 0x5FU : 0x5BU);
        uint32_t selected = ACTIVE | ENABLE | DISABLE;
        if (ep->number != 0U) {
            selected |= GEOMETRY_MASK | (uses_data_toggle(ep) ? DATA_PID : 0U);
        }
        if ((NX_USB_READ(base, offset) & selected) != (control & selected) ||
            ep_flags(ep) != 0U) {
            return NX_ERROR_IO;
        }
        if (ep->number == 0U) {
            ep_mask |= endpoint_interrupt_bit(ep);
        }
    }
    NX_USB_WRITE(base, IN_MASK, c->dma ? 0x0FU : 0x0BU);
    NX_USB_WRITE(base, OUT_MASK, c->dma ? 0x5FU : 0x5BU);
    NX_USB_WRITE(base, EP_MASK, ep_mask);
    NX_USB_WRITE(base, TX_EMPTY_MASK, 0U);
    NX_USB_WRITE(base, INTERRUPT,
                 global_mask(c) & ~((1U << 4U) | (1U << 18U) | (1U << 19U)));
    /* Metadata is complete before any global source can publish facts. */
    c->head = c->count = 0U;
    c->lost = 0U;
    c->publishers = 0U;
    c->snapshot =
        (nx_usb_device_state_t){.started = true, .epoch = c->snapshot.epoch};
    c->address_pending = false;
    c->reset_pending = c->setup_pending = false;
    arm_setup(c);
    uint32_t mask = global_mask(c);
    NX_USB_WRITE(base, MASK, mask);
    NX_USB_IRQ_ENABLE(base, c->irq.irq_number, c->irq.priority,
                      c->irq_policy.priority_bits);
    uint32_t ahb = 1U | (c->dma ? (1U << 5U) | (3U << 1U) : 0U);
    NX_USB_WRITE(base, AHB, ahb);
    nx_arch_dsb();
    if (NX_USB_READ(base, MASK) != mask || NX_USB_READ(base, AHB) != ahb ||
        !NX_USB_IRQ_ENABLED(base, c->irq.irq_number) ||
        NX_USB_IRQ_PRIORITY(base, c->irq.irq_number,
                            c->irq_policy.priority_bits) != c->irq.priority ||
        NX_USB_READ(base, RX_SIZE) != c->rx_fifo_words ||
        NX_USB_READ(base, EP_MASK) != ep_mask) {
        c->snapshot.closing = true;
        return NX_ERROR_IO;
    }
    NX_USB_WRITE(base, CONTROL, NX_USB_READ(base, CONTROL) & ~2U);
    if ((NX_USB_READ(base, CONTROL) & 2U) != 0U) {
        c->snapshot.closing = true;
        return NX_ERROR_IO;
    }
    return NX_SUCCESS;
}
/** \brief Loss is ordered after existing events, never overwrites them. */
static void event(nx_usb_controller_t* c, nx_usb_event_kind_t kind) {
    nx_time_us_t now = nx_time_now_us();
    if (c->lost != 0U || c->count == c->capacity) {
        if (c->lost != UINT64_MAX) {
            ++c->lost;
        }
        if (c->snapshot.lost_events != UINT64_MAX) {
            ++c->snapshot.lost_events;
        }
        c->loss_time = now;
        return;
    }
    size_t tail = (c->head + c->count) % c->capacity;
    c->events[tail] = (nx_usb_event_t){
        .setup = c->snapshot.setup, .timestamp_us = now, .kind = kind};
    ++c->count;
}
/** \brief Abort records responsibility before touching the hardware source. */
static void begin_drain(nx_usb_endpoint_t* ep, nx_result_t reason) {
    if (ep->request == NULL) {
        return;
    }
    nx_request_state_t state = nx_request_state(&ep->request->base);
    if (state == NX_REQUEST_ACTIVE) {
        ep->terminal = reason;
        if (nx_deadline_finite_after(nx_time_now_us(),
                                     ep->controller->drain_timeout_us,
                                     &ep->drain_deadline) != NX_SUCCESS) {
            /* An exhausted grace never selects an infinite accepted borrow. */
            ep->drain_deadline = 0U;
        }
        (void)nx_request_transition(&ep->request->base, NX_REQUEST_DRAINING);
    } else if (reason == NX_ERROR_STATE) {
        ep->terminal = reason;
    }
}
/** \brief Latch completion before W1C, independently of memory withdrawal. */
static void completion_facts(nx_usb_endpoint_t* ep, uint32_t flags) {
    const uint32_t facts = flags & 3U;
    if (facts == 0U)
        return;
    ep->observed = (uint8_t)(ep->observed | facts);
    nx_usb_controller_t* c = ep->controller;
    NX_USB_WRITE(c->registers, ep_offset(ep) + 8U, facts);
    nx_arch_dsb();
    if ((ep_flags(ep) & facts) != 0U) {
        /* Only a failed source acknowledgement isolates this controller.
         * Keep every loan/clock for explicit Thread recovery, never reset. */
        begin_drain(ep, NX_ERROR_IO);
        c->snapshot.closing = true;
#ifdef NX_DWC_GD32F470_HS
        if (c->vbus_sensing && nx_gd32_usbhs_accessible(c) &&
            !(NX_USB_READ(c->registers, 0) & (1U << 19))) {
            NX_USB_WRITE(c->registers, CONTROL,
                         NX_USB_READ(c->registers, CONTROL) | 2U);
            nx_arch_dsb();
        }
#endif
        NX_USB_IRQ_DISABLE(c->registers, c->irq.irq_number);
        nx_arch_dsb();
    }
}
/** \brief USB FS has 11 frame bits; HS includes three microframe bits. */
static uint16_t iso_frame_mask(const nx_usb_controller_t* c) {
    return c->snapshot.speed == NX_USB_DEVICE_HIGH_SPEED ? 0x3FFFU : 0x7FFU;
}
/** \brief A global incomplete fact cannot revoke a future request's borrow.
 * The admitted one-second Core deadline is shorter than either speed's
 * 1.024-second frame half-ring. After a long service stall, deadline expiry
 * wins before modular arithmetic, so an old target cannot appear future.
 */
static void incomplete_iso(nx_usb_controller_t* c, uint32_t flags) {
    uint32_t observed = flags & (ISO_INCOMP_IN | ISO_INCOMP_OUT | ISO_OUT_DROP);
    if (observed == 0U)
        return;
    const uint16_t mask = iso_frame_mask(c);
    const uint16_t frame =
        (uint16_t)((NX_USB_READ(c->registers, 0x808U) >> 8U) & mask);
    const nx_time_us_t now = nx_time_now_us();
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        nx_usb_endpoint_t* ep = &c->endpoints[i];
        if (ep->transfer != NX_USB_PROFILE_ISOCHRONOUS || ep->request == NULL ||
            nx_request_state(&ep->request->base) != NX_REQUEST_ACTIVE ||
            (observed &
             (ep->in ? ISO_INCOMP_IN : ISO_INCOMP_OUT | ISO_OUT_DROP)) == 0U)
            continue;
        /* A completed controller packet wins an unrelated old indication. */
        if (((ep_flags(ep) | ep->observed) & 1U) != 0U &&
            (NX_USB_READ(c->registers, ep_offset(ep)) & ENABLE) == 0U)
            continue;
        if (now >= ep->request->base.deadline) {
            begin_drain(ep, NX_ERROR_TIMEOUT);
        } else if (((uint32_t)(frame - ep->target_frame) & mask) <
                   ((uint32_t)mask + 1U) / 2U) {
            begin_drain(ep, NX_ERROR_IO);
        }
    }
    NX_USB_WRITE(c->registers, INTERRUPT, observed);
}
/** \brief New control/reset epochs never silently revoke earlier endpoint
 * loans. */
static void invalidate(nx_usb_controller_t* c, bool reset) {
    c->address_pending = false;
    c->snapshot.control_pending = false;
    if (c->snapshot.epoch == UINT64_MAX) {
        c->snapshot.closing = true;
    } else {
        ++c->snapshot.epoch;
    }
    c->control_transferred = 0U;
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        if (reset || c->endpoints[i].number == 0U) {
            begin_drain(&c->endpoints[i], NX_ERROR_STATE);
        }
        if (reset)
            c->endpoints[i].observed &= (uint8_t)~SETUP_DONE;
    }
    if (reset) {
        if (NEXUS_STM32F4_USB_REMOTE_WAKEUP && c->remote != NULL) {
            c->remote->flags = 0U;
            remote_fail(c->remote, NX_ERROR_STATE);
        }
        c->reset_pending = true;
        c->snapshot.speed = NX_USB_DEVICE_SPEED_UNKNOWN;
    } else {
        c->setup_pending = true;
    }
}
/** \brief One SETUP is exactly eight little-endian bytes, not a class callback.
 */
static void save_setup(nx_usb_controller_t* c, const uint8_t* b) {
    c->snapshot.setup = (nx_usb_setup_t){
        .request_type = b[0],
        .request = b[1],
        .value = (uint16_t)((uint16_t)b[2] | ((uint16_t)b[3] << 8U)),
        .index = (uint16_t)((uint16_t)b[4] | ((uint16_t)b[5] << 8U)),
        .length = (uint16_t)((uint16_t)b[6] | ((uint16_t)b[7] << 8U)),
        .epoch = c->snapshot.epoch};
    c->control_stage =
        c->snapshot.setup.length == 0U ? NX_USB_STATUS : NX_USB_DATA;
    c->snapshot.control_pending = true;
    event(c, NX_USB_EVENT_SETUP);
}
/** \brief PIO has already copied its complete eight-byte FIFO entry. */
static void setup_packet(nx_usb_controller_t* c, const uint8_t* b) {
    invalidate(c, false);
    save_setup(c, b);
}
/** \brief Untrusted SETUP data cannot reopen admission or release any loan. */
static void setup_failure(nx_usb_controller_t* c, nx_usb_endpoint_t* ep) {
    c->snapshot.closing = true;
    c->snapshot.control_pending = false;
    c->address_pending = false;
    ep->observed &= (uint8_t)~SETUP_DONE;
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        if (c->endpoints[i].number == 0U)
            begin_drain(&c->endpoints[i], NX_ERROR_IO);
    }
    NX_USB_WRITE(c->registers, ep_offset(ep) + 8U,
                 SETUP_DONE | SETUP_LOST | 4U);
    nx_arch_dsb();
    if ((ep_flags(ep) & (SETUP_DONE | SETUP_LOST | 4U)) != 0U) {
        NX_USB_IRQ_DISABLE(c->registers, c->irq.irq_number);
        nx_arch_dsb();
    }
}
/** \brief Three finite DMA SETUP slots precede every permitted bank rewind.
 * STUP receipt closes old control admission immediately. Only quiescent AHB
 * and an unchanged complete slot permit decoding; later writes append within
 * the reserved tail. B2BSTUP rejects any cycle that could overwrite a slot.
 */
static void receive_dma_setup(nx_usb_controller_t* c) {
    nx_usb_endpoint_t* ep = endpoint(c, 0U, false);
    const uint32_t offset = ep_offset(ep);
    uint32_t flags = ep_flags(ep);
    if (c->snapshot.closing || c->reset_pending) {
        ep->observed &= (uint8_t)~SETUP_DONE;
        NX_USB_WRITE(c->registers, offset + 8U,
                     flags & (SETUP_DONE | SETUP_LOST | 4U));
        nx_arch_dsb();
        if ((ep_flags(ep) & (SETUP_DONE | SETUP_LOST | 4U)) != 0U)
            NX_USB_IRQ_DISABLE(c->registers, c->irq.irq_number);
        return;
    }
    if ((flags & (SETUP_LOST | 4U)) != 0U) {
        setup_failure(c, ep);
        return;
    }
    if ((flags & SETUP_DONE) != 0U) {
        if ((ep->observed & SETUP_DONE) == 0U) {
            invalidate(c, false);
            ep->observed |= (uint8_t)SETUP_DONE;
        }
        NX_USB_WRITE(c->registers, offset + 8U, SETUP_DONE);
        nx_arch_dsb();
        if ((ep_flags(ep) & SETUP_DONE) != 0U) {
            setup_failure(c, ep);
            return;
        }
    }
    if ((ep->observed & SETUP_DONE) == 0U ||
        (NX_USB_READ(c->registers, CORE_RESET) & (ENABLE | DMA_REQUEST)) !=
            ENABLE)
        return;
    if ((NX_USB_READ(c->registers, offset) & ENABLE) != 0U) {
        setup_failure(c, ep);
        return;
    }
    const uint32_t remaining =
        (NX_USB_READ(c->registers, offset + 16U) >> 29U) & 3U;
    const uint32_t address = NX_USB_READ(c->registers, offset + 20U);
    const uintptr_t begin = (uintptr_t)dma_storage(ep)->bytes;
    const size_t packets = 3U - remaining;
    const size_t maximum = ((size_t)ep->max_packet + 3U) & ~(size_t)3U;
    /* New DMA may have started since the first idle sample. An unfinished
     * address/count pair is a retry, not proof of a corrupt committed slot. */
    if ((NX_USB_READ(c->registers, CORE_RESET) & (ENABLE | DMA_REQUEST)) !=
            ENABLE ||
        (NX_USB_READ(c->registers, offset) & ENABLE) != 0U)
        return;
    if (packets == 0U || address < begin || (address - begin) % 4U != 0U ||
        address - begin < packets * 8U ||
        address - begin > maximum + packets * 8U) {
        setup_failure(c, ep);
        return;
    }
    uint8_t setup[8];
    memcpy(setup, (const void*)(uintptr_t)(address - 8U), sizeof(setup));
    nx_arch_dsb();
    /* No repeated-counter equality proof: a bank cannot wrap in this finite
     * epoch. SETUP_LOST remains sticky until its explicit recovery path. */
    if ((NX_USB_READ(c->registers, CORE_RESET) & (ENABLE | DMA_REQUEST)) !=
            ENABLE ||
        (NX_USB_READ(c->registers, offset) & ENABLE) != 0U ||
        NX_USB_READ(c->registers, offset + 20U) != address ||
        ((NX_USB_READ(c->registers, offset + 16U) >> 29U) & 3U) != remaining)
        return;
    flags = ep_flags(ep);
    if ((flags & (SETUP_LOST | 4U)) != 0U) {
        setup_failure(c, ep);
        return;
    }
    if ((flags & SETUP_DONE) != 0U)
        return;
    ep->observed &= (uint8_t)~SETUP_DONE;
    save_setup(c, setup);
}
/** \brief RX status/data work is limited to eight headers and 128 payload
 * words. */
static void receive(nx_usb_controller_t* c) {
    uintptr_t base = c->registers;
    if (c->dma) {
        receive_dma_setup(c);
        return;
    }
    size_t words_left = fifo_words(c);
    for (unsigned header = 0U; header < 8U; ++header) {
        if ((NX_USB_READ(base, INTERRUPT) & 16U) == 0U) {
            break;
        }
        uint32_t status = NX_USB_READ(base, RX_STATUS);
        uint8_t number = (uint8_t)(status & 15U);
        size_t bytes = (status >> 4U) & 0x7FFU;
        unsigned type = (status >> 17U) & 15U;
        nx_usb_endpoint_t* ep = endpoint(c, number, false);
        uint16_t maximum = ep != NULL ? effective_mps(ep) : 64U;
        if (bytes > maximum || (bytes + 3U) / 4U > words_left) {
            c->snapshot.closing = true;
            for (size_t i = 0U; i < c->endpoint_count; ++i) {
                begin_drain(&c->endpoints[i], NX_ERROR_IO);
            }
            return;
        }
        bool copy = !c->snapshot.closing && !c->reset_pending && type == 2U &&
                    ep != NULL && ep->request != NULL &&
                    nx_request_state(&ep->request->base) == NX_REQUEST_ACTIVE;
        uint8_t setup[8] = {0};
        size_t offset = 0U;
        while (offset < bytes) {
            uint32_t word = NX_USB_READ(base, FIFO);
            --words_left;
            for (unsigned lane = 0U; lane < 4U && offset < bytes;
                 ++lane, ++offset) {
                uint8_t value = (uint8_t)(word >> (lane * 8U));
                if (type == 6U && number == 0U && bytes == 8U) {
                    setup[offset] = value;
                }
                if (copy && ep->received < ep->request->length) {
                    ep->request->out[ep->received] = value;
                }
                if (copy) {
                    ++ep->received;
                }
            }
        }
        if (type == 6U) {
            /* A reset snapshot gives no ordering proof for queued old SETUP.
             * Drain it without admission; late SETUP also cannot reopen stop.
             */
            if (!c->snapshot.closing && !c->reset_pending) {
                if (number == 0U && bytes == 8U) {
                    setup_packet(c, setup);
                } else {
                    c->snapshot.closing = true;
                }
            }
        } else if (copy) {
            ep->rx_seen = true;
            if (ep->received > ep->request->length) {
                begin_drain(ep, NX_ERROR_OVERFLOW);
            }
        }
    }
}
/** \brief Drain has no hot busy-wait; each invocation only observes/requests.
 */
static bool drain(nx_usb_endpoint_t* ep) {
    nx_usb_controller_t* c = ep->controller;
    uintptr_t base = c->registers;
    uint32_t offset = ep_offset(ep);
    if (!ep->in) {
        NX_USB_WRITE(base, CONTROL, NX_USB_READ(base, CONTROL) | (1U << 9U));
        if ((NX_USB_READ(base, CONTROL) & 8U) == 0U) {
            return false;
        }
    }
    uint32_t control = NX_USB_READ(base, offset);
    if ((control & ENABLE) != 0U) {
        /* Control OUT0 has no EPD command.  Individual cancellation must retain
         * the PIO loan until completion; full stop has a separate source proof.
         */
        if (!ep->in && ep->number == 0U) {
            return false;
        }
        if (ep->in && ep->transfer != NX_USB_PROFILE_ISOCHRONOUS) {
            NX_USB_WRITE(base, offset, control | SNAK);
            nx_arch_dsb();
            control = NX_USB_READ(base, offset);
            if ((control & (1U << 17U)) == 0U) {
                return false;
            }
        }
        NX_USB_WRITE(base, offset, control | DISABLE | SNAK);
        ep->disable_requested = true;
        nx_arch_dsb();
    }
    uint32_t flags = packet_flags(ep);
    completion_facts(ep, flags);
    flags |= ep->observed & 3U;
    if ((NX_USB_READ(base, offset) & ENABLE) != 0U ||
        (ep->disable_requested && (flags & 2U) == 0U)) {
        return false;
    }
    if (!dma_detached(ep))
        return false;
    if (ep->in) {
        uint32_t reset = NX_USB_READ(base, CORE_RESET);
        if ((reset & 32U) != 0U) {
            return false;
        }
        NX_USB_WRITE(base, CORE_RESET, ((uint32_t)ep->number << 6U) | 32U);
        nx_arch_dsb();
        if ((NX_USB_READ(base, CORE_RESET) & 32U) != 0U) {
            return false;
        }
        for (unsigned i = 0U; i < 16U; ++i) {
            (void)NX_USB_READ(base, CORE_RESET);
        }
    } else if ((NX_USB_READ(base, INTERRUPT) & 16U) != 0U) {
        return false;
    }
    NX_USB_WRITE(base, offset + 8U, flags);
    nx_arch_dsb();
    bool clear = packet_flags(ep) == 0U;
    if (clear) {
        ep->disable_requested = false;
    }
    return clear;
}
/** \brief Reopening requires STALL clear and selected DATA0 readback. */
static bool clear_halts(nx_usb_controller_t* c, bool reset) {
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        nx_usb_endpoint_t* ep = &c->endpoints[i];
        if (!reset && ep->number != 0U) {
            continue;
        }
        uint32_t offset = ep_offset(ep);
        uint32_t control = NX_USB_READ(c->registers, offset);
        /* OUT0 can still receive internal SETUP FIFO data without a PIO loan.
         * Every other reset direction must be inactive before changing PID. */
        if (reset && (ep->in || ep->number != 0U) && (control & ENABLE) != 0U) {
            return false;
        }
        control &= ~STALL;
        if (reset && uses_data_toggle(ep)) {
            control |= 1U << 28U;
        }
        NX_USB_WRITE(c->registers, offset, control);
        nx_arch_dsb();
        uint32_t observed = NX_USB_READ(c->registers, offset);
        if ((observed & STALL) != 0U ||
            (reset && uses_data_toggle(ep) && (observed & (1U << 16U)) != 0U)) {
            return false;
        }
    }
    return true;
}
/** \brief Advance the wire transaction; each packet retains its own loan. */
static void control_wire_complete(nx_usb_endpoint_t* ep, nx_result_t result,
                                  size_t count) {
    nx_usb_controller_t* c = ep->controller;
    nx_usb_request_t* r = ep->request;
    if (ep->number != 0U || result != NX_SUCCESS ||
        r->control_epoch != c->snapshot.epoch || !c->snapshot.control_pending) {
        return;
    }
    if (r->stage == NX_USB_DATA) {
        c->control_transferred += count;
        if (count < ep->max_packet ||
            c->control_transferred >= c->snapshot.setup.length) {
            c->control_stage = NX_USB_STATUS;
        }
    } else {
        const nx_usb_setup_t* setup = &c->snapshot.setup;
        if (NEXUS_STM32F4_USB_REMOTE_WAKEUP && ep->in && c->remote != NULL &&
            setup->request_type == 0U && setup->index == 0U &&
            setup->length == 0U) {
            nx_usb_remote_runtime_t* remote = c->remote;
            if (setup->request == 9U && setup->value <= 255U) {
                remote->flags &=
                    (uint8_t) ~(REMOTE_CONFIGURED | REMOTE_AUTHORIZED);
                if (setup->value != 0U)
                    remote->flags |= REMOTE_CONFIGURED;
            } else if (setup->value == 1U &&
                       (remote->flags & REMOTE_CONFIGURED) != 0U) {
                if (setup->request == 3U)
                    remote->flags |= REMOTE_AUTHORIZED;
                else if (setup->request == 1U)
                    remote->flags &= (uint8_t)~REMOTE_AUTHORIZED;
            }
        }
        if (ep->in && c->address_pending) {
            uint32_t value = (NX_USB_READ(c->registers, CONFIG) & ~0x7F0U) |
                             ((uint32_t)c->pending_address << 4U);
            if (configuration_write(c, value) != value) {
                c->snapshot.closing = true;
            } else {
                c->snapshot.address = c->pending_address;
            }
        }
        c->address_pending = false;
        c->snapshot.control_pending = false;
        if (!ep->in) {
            /* STATUS OUT may precede the last DATA IN ACK. Close admission
             * now, but retain that independent loan through its real drain. */
            nx_usb_endpoint_t* input = endpoint(c, 0U, true);
            if (input != NULL && input->request != NULL &&
                input->request->control_epoch == c->snapshot.epoch) {
                begin_drain(input, NX_ERROR_CANCELLED);
            }
        }
    }
}
/** \brief References detach before SETTLED, which is the final request access.
 */
static void finish(nx_usb_endpoint_t* ep, nx_result_t result, size_t count) {
    nx_usb_request_t* request = ep->request;
    control_wire_complete(ep, result, count);
    ep->request = NULL;
    ep->disable_requested = false;
    ep->observed &= (uint8_t)SETUP_DONE;
    nx_request_settle(&request->base, result, count);
}
/** \brief Completion, error, cancel and deadline all require actual detach
 * proof. */
static void progress(nx_usb_controller_t* c) {
    uintptr_t base = c->registers;
    /* Retain each request until wire and FIFO withdrawal have both completed.
     */
    nx_time_us_t now = nx_time_now_us();
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        nx_usb_endpoint_t* ep = &c->endpoints[i];
        if (ep->request == NULL) {
            uint32_t idle = ep_offset(ep) + 8U;
            uint32_t observed = packet_flags(ep);
            if (observed != 0U) {
                NX_USB_WRITE(base, idle, observed);
                if (ep_flags(ep) != 0U) {
                    c->snapshot.closing = true;
                }
            }
            continue;
        }
        uint32_t offset = ep_offset(ep);
        uint32_t flags = packet_flags(ep);
        completion_facts(ep, flags);
        flags |= ep->observed & 3U;
        nx_request_state_t state = nx_request_state(&ep->request->base);
        if (c->dma && state == NX_REQUEST_ACTIVE && (flags & 4U) != 0U) {
            begin_drain(ep, NX_ERROR_IO);
            state = NX_REQUEST_DRAINING;
        }
        if (state == NX_REQUEST_ACTIVE && ep->in && (flags & 8U) != 0U) {
            begin_drain(ep, NX_ERROR_IO);
            state = NX_REQUEST_DRAINING;
        }
        if (ep->number == 0U && ep->request->stage == NX_USB_STATUS &&
            (flags & 1U) != 0U && (flags & (c->dma ? 4U : 0U)) == 0U &&
            (!ep->in || (flags & 8U) == 0U) &&
            (NX_USB_READ(base, offset) & ENABLE) == 0U &&
            (ep->in   ? NX_USB_READ(base, offset + 24U) == ep->fifo_words
             : c->dma ? (NX_USB_READ(base, offset + 16U) & 0x7FFFFU) ==
                            effective_mps(ep)
                      : ep->rx_seen && ep->received == 0U)) {
            /* STATUS ACK commits permission in either direction even when
             * AHB or address withdrawal retains this independent DMA loan.
             * Cancellation or a deadline cannot undo an already ACKed wire
             * effect. SETTLED still needs the full memory/IRQ join below. */
            control_wire_complete(ep, NX_SUCCESS, 0U);
        }
        if (c->dma && !ep->in && state == NX_REQUEST_ACTIVE &&
            (flags & 1U) != 0U && !ep->rx_seen && dma_detached(ep)) {
            size_t residual = NX_USB_READ(base, offset + 16U) & 0x7FFFFU;
            size_t maximum = effective_mps(ep);
            if (residual > maximum) {
                begin_drain(ep, NX_ERROR_IO);
                state = NX_REQUEST_DRAINING;
            } else {
                ep->received = maximum - residual;
                ep->rx_seen = true;
                size_t copied = ep->received > ep->request->length
                                    ? ep->request->length
                                    : ep->received;
                if (copied != 0U)
                    memcpy(ep->request->out, dma_storage(ep)->bytes, copied);
                if (ep->received > ep->request->length) {
                    begin_drain(ep, NX_ERROR_OVERFLOW);
                    state = NX_REQUEST_DRAINING;
                }
            }
        }
        /* OTEPDIS is a token observed while disabled, not payload overflow
         * (RM0090 DOEPINT; the locked PCD also only acknowledges this hint). */
        uint32_t hints = flags & (ep->in ? 0x50U : 0x58U);
        if (hints != 0U) {
            NX_USB_WRITE(base, offset + 8U, hints);
        }
        bool complete =
            (flags & 1U) != 0U && (NX_USB_READ(base, offset) & ENABLE) == 0U &&
            (ep->in ? NX_USB_READ(base, offset + 24U) == ep->fifo_words
                    : ep->rx_seen) &&
            dma_detached(ep);
        if (state == NX_REQUEST_ACTIVE && complete) {
            NX_USB_WRITE(base, offset + 8U, flags);
            nx_arch_dsb();
            if (packet_flags(ep) == 0U) {
                finish(ep, NX_SUCCESS,
                       ep->in ? ep->request->length : ep->received);
                continue;
            }
            begin_drain(ep, NX_ERROR_IO);
            state = NX_REQUEST_DRAINING;
        }
        /* Observed completion wins a concurrent deadline or cancellation. */
        if (state == NX_REQUEST_ACTIVE && now >= ep->request->base.deadline) {
            begin_drain(ep, NX_ERROR_TIMEOUT);
            state = NX_REQUEST_DRAINING;
        }
        if (state != NX_REQUEST_ACTIVE) {
            if (drain(ep)) {
                nx_result_t result = ep->terminal == NX_ERROR_STATE
                                         ? NX_ERROR_CANCELLED
                                         : ep->terminal;
                if (complete && ep->terminal == NX_ERROR_CANCELLED) {
                    result = NX_SUCCESS;
                }
                size_t count =
                    result == NX_SUCCESS
                        ? (ep->in ? ep->request->length : ep->received)
                        : (ep->in ? 0U
                                  : (ep->received > ep->request->length
                                         ? ep->request->length
                                         : ep->received));
                finish(ep, result, count);
            } else if (now >= ep->drain_deadline) {
                (void)nx_request_transition(&ep->request->base,
                                            NX_REQUEST_QUARANTINED);
            }
        }
    }
    if (c->setup_pending && !c->reset_pending &&
        (endpoint(c, 0U, false)->observed & SETUP_DONE) == 0U &&
        endpoint(c, 0U, true)->request == NULL &&
        endpoint(c, 0U, false)->request == NULL && clear_halts(c, false)) {
        endpoint(c, 0U, true)->halted = false;
        endpoint(c, 0U, false)->halted = false;
        c->setup_pending = false;
    }
    bool pending = false;
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        pending = pending || c->endpoints[i].request != NULL;
    }
    /* Reset cannot reprogram endpoints while any accepted request is borrowed.
     */
    if (c->reset_pending && !pending) {
        if (hot_flush(c, (0x10U << 6U) | 32U) && hot_flush(c, 16U) &&
            clear_halts(c, true) && reset_nonzero_endpoints(c)) {
            uint32_t config = NX_USB_READ(base, CONFIG) & ~0x7F0U;
            (void)configuration_write(c, config);
            nx_arch_dsb();
            if (NX_USB_READ(base, CONFIG) == config) {
                /* No reset fact alone revokes a loan or reopens admission. */
                for (size_t i = 0U; i < c->endpoint_count; ++i) {
                    c->endpoints[i].halted = false;
                }
                c->snapshot.address = 0U;
                c->setup_pending = false;
                c->reset_pending = false;
            }
        }
    }
    /* Release global OUT NAK only after all OUT withdrawal duties are gone. */
    bool draining_out = false;
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        nx_usb_endpoint_t* ep = &c->endpoints[i];
        draining_out = draining_out || (!ep->in && ep->request != NULL &&
                                        nx_request_state(&ep->request->base) !=
                                            NX_REQUEST_ACTIVE);
    }
    if (!draining_out && !c->reset_pending && !c->snapshot.closing) {
        NX_USB_WRITE(base, CONTROL, NX_USB_READ(base, CONTROL) | (1U << 10U));
    }
    arm_setup(c);
}
#if defined(NX_DWC_GD32F470_HS) || defined(NX_DWC_GD32F470_FS)
/* A lost F470 clock or pad invalidates future publication. Accepted loans
 * stay owned until stop has joined the endpoint and the pending IRQ. */
static bool transport_live(nx_usb_controller_t* c) {
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    bool valid = c->clock_retained &&
                 c->clock.ops->validate(c->clock.context) == NX_SUCCESS;
    if (!valid && c->snapshot.started) {
        c->snapshot.closing = true;
#ifdef NX_DWC_GD32F470_HS
        if (c->vbus_sensing && nx_gd32_usbhs_accessible(c) &&
            !(NX_USB_READ(c->registers, 0) & (1U << 19))) {
            NX_USB_WRITE(c->registers, CONTROL,
                         NX_USB_READ(c->registers, CONTROL) | 2U);
            nx_arch_dsb();
        }
#endif
        NX_USB_IRQ_DISABLE(c->registers, c->irq.irq_number);
    }
    nx_arch_irq_restore(guard);
    return valid;
}
#else
#define transport_live(c) true
#endif
/** \brief Capture publishers before notification and join them before reclaim.
 */
void nx_usb_controller_irq(nx_usb_controller_t* c) {
    if (c == NULL) {
        return;
    }
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (!c->snapshot.started || !transport_live(c) ||
        c->publishers == UINT32_MAX) {
        nx_arch_irq_restore(saved);
        return;
    }
    ++c->publishers;
    uint32_t flags = NX_USB_READ(c->registers, INTERRUPT);
    if ((flags & (1U << 12U)) != 0U) {
        invalidate(c, true);
        event(c, NX_USB_EVENT_RESET);
        NX_USB_WRITE(c->registers, INTERRUPT, 1U << 12U);
    }
    if ((flags & (1U << 11U)) != 0U) {
        nx_usb_remote_runtime_t* remote =
            NEXUS_STM32F4_USB_REMOTE_WAKEUP ? c->remote : NULL;
        const bool fresh =
            remote != NULL && ((remote->flags & REMOTE_SUSPEND_TIME) == 0U ||
                               (remote->flags & REMOTE_SUSPEND_ACKED) != 0U);
        if (remote != NULL)
            remote->flags &= (uint8_t)~REMOTE_SUSPEND_ACKED;
        if (fresh && remote->request == NULL) {
            const uint64_t epoch = remote_epoch(c);
            if (epoch != 0U) {
                const nx_time_us_t now = nx_time_now_us();
                if (remote_epoch(c) == epoch && now != NX_DEADLINE_NEVER) {
                    remote->time_us = now;
                    remote->time_epoch = epoch;
                    remote->flags &= (uint8_t)~REMOTE_ISSUED;
                    remote->flags |= REMOTE_SUSPEND_TIME;
                }
            }
        }
        c->snapshot.suspended = true;
        event(c, NX_USB_EVENT_SUSPEND);
        NX_USB_WRITE(c->registers, INTERRUPT, 1U << 11U);
        /* Only an observed W1C join makes a later SUSP a different idle
         * receipt. A stuck old level never authorizes a repeated pulse. */
        if (remote != NULL &&
            (NX_USB_READ(c->registers, INTERRUPT) & (1U << 11U)) == 0U)
            remote->flags |= REMOTE_SUSPEND_ACKED;
    }
    if ((flags & ENABLE) != 0U) {
        c->snapshot.suspended = false;
        if (NEXUS_STM32F4_USB_REMOTE_WAKEUP && c->remote != NULL &&
            c->remote->request == NULL)
            c->remote->flags &= (uint8_t) ~(
                REMOTE_SUSPEND_TIME | REMOTE_ISSUED | REMOTE_SUSPEND_ACKED);
        event(c, NX_USB_EVENT_RESUME);
        NX_USB_WRITE(c->registers, INTERRUPT, ENABLE);
    }
    if ((flags & (1U << 13U)) != 0U) {
        const uint32_t observed = NX_USB_READ(c->registers, 0x808U) & 6U;
        const uint32_t expected = c->core == NX_USB_CORE_HS_ULPI ? 0U : 6U;
        if (observed != expected &&
            !(c->core == NX_USB_CORE_HS_ULPI && observed == 2U)) {
            c->snapshot.closing = true;
        } else {
            c->snapshot.speed = observed == 0U ? NX_USB_DEVICE_HIGH_SPEED
                                               : NX_USB_DEVICE_FULL_SPEED;
#ifdef NX_DWC_GD32F470_HS
            uint32_t usb = NX_USB_READ(c->registers, USB);
            uint32_t turnaround =
                c->snapshot.speed == NX_USB_DEVICE_HIGH_SPEED ? 9U : 5U;
            NX_USB_WRITE(c->registers, USB,
                         (usb & ~(15U << 10)) | (turnaround << 10));
            if ((NX_USB_READ(c->registers, USB) & (15U << 10)) !=
                (turnaround << 10)) {
                c->snapshot.closing = true;
            } else
#endif
                event(c, NX_USB_EVENT_ENUMERATED);
        }
        NX_USB_WRITE(c->registers, INTERRUPT, 1U << 13U);
    }
    receive(c);
    incomplete_iso(c, flags);
    progress(c);
    const nx_irq_wake_t* wake = c->wake;
    nx_arch_irq_restore(saved);
    if (wake != NULL) {
        (void)wake->notify(wake->context);
    }
    saved = nx_arch_irq_save();
    --c->publishers;
    nx_arch_irq_restore(saved);
}
/** \brief Protect private state, immutable targets and every active borrow. */
static bool storage_valid(const nx_usb_controller_t* c, const void* bytes,
                          size_t length, bool protect_wake) {
    if (overlap(bytes, length, c, sizeof(*c)) ||
        overlap(bytes, length, c->endpoints,
                c->endpoint_count * sizeof(*c->endpoints)) ||
        overlap(bytes, length, c->events, c->capacity * sizeof(*c->events)) ||
        overlap(bytes, length, c->clock.context, c->clock.context_size) ||
        overlap(bytes, length, c->clock.ops, sizeof(*c->clock.ops)) ||
        (NEXUS_STM32F4_USB_REMOTE_WAKEUP && c->remote != NULL &&
         (overlap(bytes, length, c->remote, sizeof(*c->remote)) ||
          (c->remote->request != NULL &&
           overlap(bytes, length, c->remote->request,
                   sizeof(*c->remote->request))))) ||
        (protect_wake && c->wake != NULL &&
         overlap(bytes, length, c->wake, sizeof(*c->wake)))) {
        return false;
    }
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        if (c->dma && (overlap(bytes, length, c->dma_storage[i].bytes,
                               c->dma_storage[i].capacity) ||
                       overlap(bytes, length, c->dma_storage,
                               c->endpoint_count * sizeof(*c->dma_storage)) ||
                       overlap(bytes, length, c->dma_regions,
                               c->dma_region_count * sizeof(*c->dma_regions))))
            return false;
        const nx_usb_endpoint_t* ep = &c->endpoints[i];
        if (ep->request != NULL) {
            const nx_usb_request_t* request = ep->request;
            const void* payload =
                ep->in ? (const void*)request->in : (const void*)request->out;
            if (overlap(bytes, length, request, sizeof(*request)) ||
                overlap(bytes, length, payload, request->length)) {
                return false;
            }
        }
    }
    return true;
}
/** \brief Read-only admission checks keep their order under caller IRQ guard.
 */
static nx_result_t remote_check(const nx_usb_controller_t* c,
                                const nx_usb_remote_wakeup_request_t* request) {
    const nx_usb_remote_runtime_t* r = c->remote;
    if (!c->snapshot.started || c->snapshot.closing || c->clock.ops == NULL)
        return NX_ERROR_STATE;
    if (r == NULL || c->clock.ops->epoch == NULL)
        return NX_ERROR_UNSUPPORTED;
    if (!storage_valid(c, request, sizeof(*request), true))
        return NX_ERROR_INVALID;
    if (c->reset_pending ||
        (NX_USB_READ(c->registers, INTERRUPT) & ((1U << 12U) | ENABLE)) != 0U)
        return NX_ERROR_STATE;
    if (r->request != NULL)
        return NX_ERROR_BUSY;
    if (request->max_service_delay_us == 0U ||
        request->max_service_delay_us > REMOTE_BOUND_MAX_US ||
        request->base.deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    if ((r->flags & (REMOTE_CONFIGURED | REMOTE_AUTHORIZED)) !=
        (REMOTE_CONFIGURED | REMOTE_AUTHORIZED))
        return NX_ERROR_PERMISSION;
    if (!c->snapshot.suspended || (r->flags & REMOTE_SUSPEND_TIME) == 0U ||
        (r->flags & REMOTE_ISSUED) != 0U ||
        (NX_USB_READ(c->registers, 0x808U) & 1U) == 0U ||
        (NX_USB_READ(c->registers, CONTROL) & 2U) != 0U ||
        r->time_epoch == 0U || remote_epoch(c) != r->time_epoch)
        return NX_ERROR_STATE;
    if ((NX_USB_READ(c->registers, CONTROL) & 1U) != 0U)
        return NX_ERROR_BUSY;
    return NX_SUCCESS;
}
/** \brief Admit one ACK-authorized pulse without waiting for idle or time. */
static nx_result_t remote_wakeup(void* context,
                                 nx_usb_remote_wakeup_request_t* request) {
    nx_usb_controller_t* c = context;
    if (c == NULL || request == NULL)
        return NX_ERROR_INVALID;
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (!NEXUS_STM32F4_USB_REMOTE_WAKEUP)
        return NX_ERROR_UNSUPPORTED;
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_usb_remote_runtime_t* r = c->remote;
    nx_result_t result = remote_check(c, request);
    if (result == NX_SUCCESS) {
        const nx_time_us_t now = nx_time_now_us();
        nx_time_us_t end;
        if (remote_epoch(c) != r->time_epoch || now < r->time_us) {
            result = NX_ERROR_STATE;
        } else if (now - r->time_us < 5001U) {
            result = NX_ERROR_BUSY;
        } else if ((result = nx_deadline_finite_after(
                        now,
                        REMOTE_PULSE_US +
                            (uint64_t)request->max_service_delay_us,
                        &end)) == NX_SUCCESS) {
            if (request->base.deadline <= end) {
                result = NX_ERROR_TIMEOUT;
            } else if ((result = nx_request_admit(
                            &request->base, NX_REQUEST_ACTIVE)) == NX_SUCCESS) {
                r->request = request;
                r->flags |= REMOTE_ISSUED;
                r->before_us = now;
                r->time_us = now;
                NX_USB_WRITE(c->registers, CONTROL,
                             NX_USB_READ(c->registers, CONTROL) | 1U);
                nx_arch_dsb();
                const bool asserted =
                    (NX_USB_READ(c->registers, CONTROL) & 1U) != 0U;
                if (remote_epoch(c) == r->time_epoch)
                    r->time_us = nx_time_now_us();
                if (!asserted || remote_epoch(c) != r->time_epoch ||
                    r->time_us < r->before_us) {
                    remote_fail(r, asserted ? NX_ERROR_STATE : NX_ERROR_IO);
                    c->snapshot.closing = true;
                    remote_progress(c);
                } else if (r->time_us - r->before_us >
                               REMOTE_PULSE_US +
                                   (uint64_t)request->max_service_delay_us ||
                           r->time_us >= request->base.deadline) {
                    remote_fail(r, NX_ERROR_TIMEOUT);
                    c->snapshot.closing = true;
                    remote_progress(c);
                }
            }
        }
    }
    nx_arch_irq_restore(saved);
    return result;
}
/** \brief Cancellation keeps the signal and request until their safe join. */
static nx_result_t remote_cancel(void* context,
                                 nx_usb_remote_wakeup_request_t* request) {
    nx_usb_controller_t* c = context;
    if (c == NULL || request == NULL)
        return NX_ERROR_INVALID;
    if (!task_context())
        return NX_ERROR_CONTEXT;
    if (!NEXUS_STM32F4_USB_REMOTE_WAKEUP)
        return NX_ERROR_UNSUPPORTED;
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_result_t result = NX_ERROR_STATE;
    if (c->remote == NULL) {
        result = NX_ERROR_UNSUPPORTED;
    } else if (c->remote->request == request) {
        remote_fail(c->remote, NX_ERROR_CANCELLED);
        result = NX_SUCCESS;
    }
    nx_arch_irq_restore(saved);
    return result;
}
/** \brief Reject all request/buffer aliases to private or other borrowed
 * storage. */
static bool request_valid(nx_usb_endpoint_t* ep, nx_usb_request_t* r) {
    nx_usb_controller_t* c = ep->controller;
    if (r == NULL || r->length > effective_mps(ep) ||
        (r->stage != NX_USB_DATA && r->stage != NX_USB_STATUS) ||
        (r->length != 0U && (ep->in ? r->in == NULL || r->out != NULL
                                    : r->out == NULL || r->in != NULL)) ||
        (r->stage == NX_USB_STATUS && r->length != 0U)) {
        return false;
    }
    const void* bytes = ep->in ? (const void*)r->in : (const void*)r->out;
    if (overlap(r, sizeof(*r), bytes, r->length) ||
        !storage_valid(c, r, sizeof(*r), true) ||
        !storage_valid(c, bytes, r->length, true)) {
        return false;
    }
    if (ep->number != 0U) {
        return r->control_epoch == 0U && r->stage == NX_USB_DATA;
    }
    bool data_in = (c->snapshot.setup.request_type & 0x80U) != 0U;
    bool early_status = !ep->in && data_in && r->stage == NX_USB_STATUS &&
                        c->control_stage == NX_USB_DATA;
    if (!c->snapshot.control_pending || c->setup_pending || c->reset_pending ||
        r->control_epoch != c->snapshot.epoch ||
        (r->stage != c->control_stage && !early_status)) {
        return false;
    }
    bool wanted_in = r->stage == NX_USB_DATA
                         ? data_in
                         : (c->snapshot.setup.length == 0U || !data_in);
    return wanted_in == ep->in &&
           (r->stage != NX_USB_DATA ||
            r->length <=
                (size_t)c->snapshot.setup.length - c->control_transferred);
}
/** \brief One packet admission validates all effects before ACTIVE publication.
 */
static nx_result_t submit(void* context, nx_usb_request_t* r) {
    nx_usb_endpoint_t* ep = context;
    if (ep == NULL || ep->controller == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (!transport_live(ep->controller))
        return NX_ERROR_STATE;

    nx_usb_controller_t* c = ep->controller;
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_result_t result = NX_SUCCESS;
    uintptr_t base = c->registers;
    uint32_t offset = ep_offset(ep);
    const bool iso = ep->transfer == NX_USB_PROFILE_ISOCHRONOUS;
    const nx_time_us_t now = nx_time_now_us();
    /* Refuse an observed reset before IRQ collection advances the epoch. A
     * later physical reset still owns the ordinary borrow/drain sequence.
     * Only external policy activates nonzero endpoints after configuration. */
    if (!c->snapshot.started || c->snapshot.closing || ep->halted ||
        c->reset_pending ||
        (iso && c->core == NX_USB_CORE_HS_ULPI &&
         c->snapshot.speed == NX_USB_DEVICE_SPEED_UNKNOWN) ||
        (NX_USB_READ(base, INTERRUPT) & (1U << 12U)) != 0U ||
        (ep->number != 0U && (NX_USB_READ(base, offset) & (1U << 15U)) == 0U)) {
        result = NX_ERROR_STATE;
    } else if (!request_valid(ep, r)) {
        result = NX_ERROR_INVALID;
    } else if (ep->request != NULL ||
               (iso && (NX_USB_READ(base, INTERRUPT) &
                        (ep->in ? ISO_INCOMP_IN
                                : ISO_INCOMP_OUT | ISO_OUT_DROP)) != 0U) ||
               (NX_USB_READ(base, offset + 8U) & (c->dma ? 0x1FU : 0x1BU)) !=
                   0U ||
               ((ep->in || ep->number != 0U) &&
                (NX_USB_READ(base, offset) & ENABLE) != 0U) ||
               (!ep->in && (NX_USB_READ(base, CONTROL) & 8U) != 0U)) {
        nx_arch_irq_restore(saved);
        return NX_ERROR_BUSY;
    } else {
        if (now >= r->base.deadline) {
            result = NX_ERROR_TIMEOUT;
        } else if (iso && r->base.deadline - now > 1000000U) {
            result = NX_ERROR_INVALID;
        } else if (ep->in &&
                   NX_USB_READ(base, offset + 24U) < (r->length + 3U) / 4U) {
            result = NX_ERROR_BUSY;
        } else {
            result = nx_request_admit(&r->base, NX_REQUEST_ACTIVE);
        }
    }
    if (result != NX_SUCCESS) {
        nx_arch_irq_restore(saved);
        return result;
    }
    ep->request = r;
    ep->received = 0U;
    ep->rx_seen = false;
    ep->disable_requested = false;
    ep->observed = 0U;
    ep->terminal = NX_SUCCESS;
    if (c->dma) {
        const nx_usb_dma_storage_t* storage = dma_storage(ep);
        if (ep->in && r->length != 0U)
            memcpy(storage->bytes, r->in, r->length);
        size_t padded = (r->length + 3U) & ~(size_t)3U;
        if (ep->in && padded > r->length)
            memset(storage->bytes + r->length, 0, padded - r->length);
        NX_USB_WRITE(base, offset + 20U, (uint32_t)(uintptr_t)storage->bytes);
        nx_arch_dsb();
    }
    uint32_t size =
        (1U << 19U) | (uint32_t)(ep->in ? r->length : effective_mps(ep));
    if (iso && ep->in)
        size |= 1U << 29U;
    if (!ep->in && ep->number == 0U) {
        size |= 3U << 29U;
    }
    NX_USB_WRITE(base, offset + 16U, size);
    uint32_t control = NX_USB_READ(base, offset) &
                       ~(DISABLE | SNAK | (1U << 29U) | (1U << 28U));
    if (iso) {
        const uint16_t mask = iso_frame_mask(c);
        const uint32_t frame = NX_USB_READ(base, 0x808U) >> 8U;
        ep->target_frame = (uint16_t)((frame + 1U) & mask);
        control |= (ep->target_frame & 1U) != 0U ? 1U << 29U : DATA0;
    }
    /* EP0 DATA PID is managed by SETUP/core. SD0/SD1 are reserved for EP0. */
    NX_USB_WRITE(base, offset, control | ENABLE | CNAK);
    if (ep->in && !c->dma) {
        for (size_t index = 0U; index < r->length; index += 4U) {
            uint32_t word = 0U;
            for (unsigned lane = 0U; lane < 4U && index + lane < r->length;
                 ++lane) {
                word |= (uint32_t)r->in[index + lane] << (lane * 8U);
            }
            NX_USB_WRITE(base, FIFO + (uint32_t)ep->number * 0x1000U, word);
        }
    }
    nx_arch_dsb();
    nx_arch_irq_restore(saved);
    return NX_SUCCESS;
}
/** \brief Cancellation requests progress; it never clears a live loan early. */
static nx_result_t cancel(void* context, nx_usb_request_t* r) {
    nx_usb_endpoint_t* ep = context;
    if (ep == NULL || r == NULL || ep->controller == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (!transport_live(ep->controller))
        return NX_ERROR_STATE;

    nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (ep->request != r) {
        nx_arch_irq_restore(saved);
        return NX_ERROR_STATE;
    }
    begin_drain(ep, NX_ERROR_CANCELLED);
    nx_arch_irq_restore(saved);
    nx_usb_controller_irq(ep->controller);
    return NX_SUCCESS;
}
/** \brief Caller holds the existing local IRQ guard; no hidden cancellation. */
static nx_result_t stall_locked(nx_usb_endpoint_t* ep, bool value) {
    nx_usb_controller_t* c = ep->controller;
    if (ep->transfer == NX_USB_PROFILE_ISOCHRONOUS)
        return NX_ERROR_UNSUPPORTED;
    if (ep->request != NULL) {
        return NX_ERROR_BUSY;
    }
    uint32_t offset = ep_offset(ep);
    uint32_t control = NX_USB_READ(c->registers, offset);
    if ((ep->in || ep->number != 0U) && (control & ENABLE) != 0U) {
        return NX_ERROR_BUSY;
    }
    control = value ? control | STALL : control & ~STALL;
    if (!value && uses_data_toggle(ep)) {
        control |= 1U << 28U;
    }
    NX_USB_WRITE(c->registers, offset, control);
    uint32_t readback = NX_USB_READ(c->registers, offset);
    bool accepted =
        ((readback & STALL) != 0U) == value &&
        (value || !uses_data_toggle(ep) || (readback & (1U << 16U)) == 0U);
    if (accepted) {
        ep->halted = value;
    }
    return accepted ? NX_SUCCESS : NX_ERROR_IO;
}
/** \brief Preserve the old unversioned endpoint operation and its table ABI. */
static nx_result_t stall(void* context, bool value) {
    nx_usb_endpoint_t* ep = context;
    if (ep == NULL || ep->controller == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (!transport_live(ep->controller))
        return NX_ERROR_STATE;

    nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_usb_controller_t* c = ep->controller;
    nx_result_t result = !c->snapshot.started || c->snapshot.closing
                             ? NX_ERROR_STATE
                             : stall_locked(ep, value);
    nx_arch_irq_restore(saved);
    return result;
}
/** \brief Explicit selected activation; no configuration/class decoding. */
static nx_result_t activation_set(void* context, uint64_t epoch,
                                  uint8_t address, bool active) {
    nx_usb_controller_t* c = context;
    if (c == NULL || (address & 0x70U) != 0U || (address & 15U) == 0U ||
        (address & 15U) >= endpoint_numbers(c)) {
        return NX_ERROR_INVALID;
    }
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (!transport_live(c))
        return NX_ERROR_STATE;

    nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_result_t result = NX_SUCCESS;
    nx_usb_endpoint_t* ep = NULL;
    if (!c->snapshot.started || !c->clock_retained || c->snapshot.closing ||
        c->reset_pending || c->snapshot.epoch != epoch) {
        result = NX_ERROR_STATE;
    } else if ((ep = endpoint(c, address & 15U, (address & 0x80U) != 0U)) ==
               NULL) {
        result = NX_ERROR_INVALID;
    } else if (c->setup_pending || ep->request != NULL ||
               ep->disable_requested) {
        result = NX_ERROR_BUSY;
    } else {
        uintptr_t base = c->registers;
        uint32_t pending = NX_USB_READ(base, INTERRUPT);
        uint32_t control = NX_USB_READ(base, ep_offset(ep));
        if ((pending & (1U << 12U)) != 0U) {
            result = NX_ERROR_STATE;
        } else if ((control & (ENABLE | DISABLE)) != 0U || ep_flags(ep) != 0U ||
                   (NX_USB_READ(base, CORE_RESET) & 0x31U) != 0U ||
                   (ep->in ? NX_USB_READ(base, ep_offset(ep) + 24U) !=
                                 ep->fifo_words
                           : (pending & 16U) != 0U)) {
            result = NX_ERROR_BUSY;
        } else if (active && (control & ACTIVE) != 0U &&
                   (control & GEOMETRY_MASK) != endpoint_geometry(ep)) {
            /* Do not repair an active configuration by replaying DATA0. */
            c->snapshot.closing = true;
            result = NX_ERROR_IO;
        } else {
            bool fresh = active && (control & ACTIVE) == 0U;
            bool accepted = active
                                ? (!fresh || activate_endpoint(ep, control)) &&
                                      set_endpoint_mask(ep, true)
                                : deactivate_endpoint(ep, true);
            if (accepted) {
                if (fresh) {
                    ep->halted = false;
                }
            } else {
                /* Partial failure retains every existing loan and clock.
                 * Rollback is bounded and never clears unexpected EPENA. */
                c->snapshot.closing = true;
                (void)deactivate_endpoint(ep, true);
                result = NX_ERROR_IO;
            }
        }
    }
    nx_arch_irq_restore(saved);
    return result;
}
/** \brief Bind software-epoch validation and STALL in one serialization point.
 */
static nx_result_t reject_setup(void* context, uint64_t epoch) {
    nx_usb_controller_t* c = context;
    if (c == NULL || epoch == 0U) {
        return NX_ERROR_INVALID;
    }
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (!transport_live(c))
        return NX_ERROR_STATE;

    nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (!c->snapshot.started || c->snapshot.closing ||
        !c->snapshot.control_pending || c->setup_pending || c->reset_pending ||
        c->snapshot.epoch != epoch || c->snapshot.setup.epoch != epoch) {
        nx_arch_irq_restore(saved);
        return NX_ERROR_STATE;
    }
    nx_usb_endpoint_t* in = endpoint(c, 0U, true);
    nx_usb_endpoint_t* out = endpoint(c, 0U, false);
    nx_result_t result;
    if (in == NULL || out == NULL) {
        result = NX_ERROR_INVALID;
    } else if (in->request != NULL || out->request != NULL) {
        result = NX_ERROR_BUSY;
    } else {
        /* A not-yet-collected physical SETUP is still handled by the normal
         * IRQ receive/clear-halt sequence after this guard. No bus timing or
         * wire-level atomicity is inferred from the software epoch check. */
        result = stall_locked(in, true);
    }
    nx_arch_irq_restore(saved);
    return result;
}
/** \brief Independent monotonic timeout service, including after
 * unplug/suspend. */
static nx_result_t service(void* context) {
    nx_usb_controller_t* c = context;
    if (c == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (!transport_live(c))
        return NX_ERROR_STATE;

    if (!c->snapshot.started) {
        return NX_ERROR_STATE;
    }
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    remote_progress(c);
    nx_arch_irq_restore(saved);
    nx_usb_controller_irq(c);
    saved = nx_arch_irq_save();
    remote_progress(c);
    nx_arch_irq_restore(saved);
    return NX_SUCCESS;
}
/** \brief Copy bounded value events; successful stop excludes ring access. */
static nx_result_t read_events(void* context, nx_usb_event_t* output,
                               size_t capacity, size_t* count) {
    nx_usb_controller_t* c = context;
    if (c == NULL || output == NULL || count == NULL || capacity == 0U) {
        return NX_ERROR_INVALID;
    }
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (capacity > SIZE_MAX / sizeof(*output) ||
        !storage_valid(c, output, capacity * sizeof(*output), true) ||
        !storage_valid(c, count, sizeof(*count), true) ||
        overlap(output, capacity * sizeof(*output), count, sizeof(*count))) {
        nx_arch_irq_restore(saved);
        return NX_ERROR_INVALID;
    }
    if (!c->snapshot.started) {
        nx_arch_irq_restore(saved);
        return NX_ERROR_STATE;
    }
    *count = 0U;
    while (*count < capacity) {
        if (c->count != 0U) {
            output[*count] = c->events[c->head];
            c->head = (c->head + 1U) % c->capacity;
            --c->count;
        } else if (c->lost != 0U) {
            output[*count] = (nx_usb_event_t){.kind = NX_USB_EVENT_LOSS,
                                              .timestamp_us = c->loss_time,
                                              .lost = c->lost};
            c->lost = 0U;
        } else {
            break;
        }
        ++*count;
    }
    nx_arch_irq_restore(saved);
    return *count == 0U ? NX_ERROR_EMPTY : NX_SUCCESS;
}
/** \brief Latest SETUP/error state remains authoritative when event storage
 * fills. */
static nx_result_t state(void* context, nx_usb_device_state_t* output) {
    nx_usb_controller_t* c = context;
    if (c == NULL || output == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (!storage_valid(c, output, sizeof(*output), true)) {
        nx_arch_irq_restore(saved);
        return NX_ERROR_INVALID;
    }
    (void)transport_live(c);
    *output = c->snapshot;
    output->remote_wakeup_enabled =
        NEXUS_STM32F4_USB_REMOTE_WAKEUP && c->remote != NULL &&
        (c->remote->flags & REMOTE_AUTHORIZED) != 0U;
    nx_arch_irq_restore(saved);
    return NX_SUCCESS;
}
/** \brief SET_ADDRESS is staged, never applied before the status-IN ACK. */
static nx_result_t address(void* context, uint64_t epoch, uint8_t value) {
    nx_usb_controller_t* c = context;
    if (c == NULL || value > 127U) {
        return NX_ERROR_INVALID;
    }
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (!transport_live(c))
        return NX_ERROR_STATE;

    nx_arch_irq_state_t saved = nx_arch_irq_save();
    const nx_usb_setup_t* setup = &c->snapshot.setup;
    bool valid = c->snapshot.started && !c->snapshot.closing &&
                 c->snapshot.control_pending && epoch == c->snapshot.epoch &&
                 setup->request_type == 0U && setup->request == 5U &&
                 setup->value == value && setup->index == 0U &&
                 setup->length == 0U;
    if (valid) {
        c->pending_address = value;
        c->address_pending = true;
    }
    nx_arch_irq_restore(saved);
    return valid ? NX_SUCCESS : NX_ERROR_STATE;
}
/** \brief No sink replacement until every publisher has completed final access.
 */
static nx_result_t attach_wake(void* context, const nx_irq_wake_t* wake,
                               uint8_t ceiling) {
    nx_usb_controller_t* c = context;
    if (c == NULL || (wake != NULL && wake->notify == NULL)) {
        return NX_ERROR_INVALID;
    }
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    if (!transport_live(c))
        return NX_ERROR_STATE;

    nx_arch_irq_state_t saved = nx_arch_irq_save();
    nx_result_t result = NX_SUCCESS;
    nx_irq_source_t actual = c->irq;
    actual.priority = NX_USB_IRQ_PRIORITY(c->registers, actual.irq_number,
                                          c->irq_policy.priority_bits);
    actual.priority_group = NX_USB_IRQ_GROUP(c->registers);
    if (!c->snapshot.started || c->snapshot.closing) {
        result = NX_ERROR_STATE;
    } else if (c->publishers != 0U) {
        result = NX_ERROR_BUSY;
    } else if (wake != NULL && !storage_valid(c, wake, sizeof(*wake), false)) {
        result = NX_ERROR_INVALID;
    } else if (wake != NULL &&
               (nx_irq_wake_validate(wake, &c->irq_policy, &actual) !=
                    NX_SUCCESS ||
                (wake->calls_kernel && actual.priority < ceiling))) {
        result = NX_ERROR_PERMISSION;
    } else {
        c->wake = wake;
    }
    nx_arch_irq_restore(saved);
    return result;
}
/** \brief Stop retains all loans until endpoint/FIFO/NVIC/clock proof is
 * complete. */
static nx_result_t stop(void* context) {
    nx_usb_controller_t* c = context;
    if (c == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!task_context()) {
        return NX_ERROR_CONTEXT;
    }
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (!c->snapshot.started) {
        nx_arch_irq_restore(saved);
        return NX_SUCCESS;
    }
#if defined(NX_DWC_GD32F470_HS) || defined(NX_DWC_GD32F470_FS)
#ifdef NX_DWC_GD32F470_HS
    if (!nx_gd32_usbhs_accessible(c)) {
#else
    if (!nx_gd32_usbfs_accessible()) {
#endif
        nx_arch_irq_restore(saved);
        return NX_ERROR_BUSY;
    }
#endif
    c->snapshot.closing = true;
    if (NEXUS_STM32F4_USB_REMOTE_WAKEUP && c->remote != NULL &&
        c->remote->request != NULL) {
        remote_fail(c->remote, NX_ERROR_CANCELLED);
        remote_progress(c);
        if (c->remote->request != NULL) {
            nx_arch_irq_restore(saved);
            return NX_ERROR_BUSY;
        }
    }
    nx_usb_endpoint_t* out0 = endpoint(c, 0U, false);
    if (out0 == NULL) {
        /* Cold admission requires OUT0. An invalid private plan cannot
         * authorize packet withdrawal or release any retained ownership.
         */
        nx_arch_irq_restore(saved);
        return NX_ERROR_STATE;
    }
    if (c->publishers != 0U) {
        nx_arch_irq_restore(saved);
        return NX_ERROR_BUSY;
    }
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        begin_drain(&c->endpoints[i], NX_ERROR_CANCELLED);
    }
    NX_USB_WRITE(c->registers, CONTROL,
                 NX_USB_READ(c->registers, CONTROL) | 2U | (1U << 9U));
    nx_arch_dsb();
    if (c->dma) {
        NX_USB_WRITE(c->registers, AHB,
                     NX_USB_READ(c->registers, AHB) & ~(1U << 5U));
        nx_arch_dsb();
    }
    if ((NX_USB_READ(c->registers, CONTROL) & 10U) != 10U ||
        (NX_USB_READ(c->registers, AHB) & (1U << 5U)) != 0U ||
        (c->dma && (NX_USB_READ(c->registers, CORE_RESET) & ENABLE) == 0U)) {
        nx_arch_irq_restore(saved);
        return NX_ERROR_BUSY;
    }
    nx_arch_irq_restore(saved);
    if (c->dma && !cold_flush(c, 16U))
        return NX_ERROR_BUSY;
    nx_usb_controller_irq(c);
    saved = nx_arch_irq_save();
    for (size_t i = 0U; i < c->endpoint_count; ++i) {
        nx_usb_endpoint_t* ep = &c->endpoints[i];
        if (!ep->in && ep->number == 0U) {
            /* SETUP may bypass NAK.  PIO OUT0 is only withdrawn globally after
             * disconnect, FIFO drain, source disable and publisher join below.
             */
            if ((NX_USB_READ(c->registers, INTERRUPT) & 16U) != 0U) {
                nx_arch_irq_restore(saved);
                return NX_ERROR_BUSY;
            }
        } else if (ep->request != NULL || !drain(ep)) {
            nx_arch_irq_restore(saved);
            return NX_ERROR_BUSY;
        }
    }
    NX_USB_WRITE(c->registers, MASK, 0U);
    NX_USB_WRITE(c->registers, AHB, 0U);
    NX_USB_WRITE(c->registers, EP_MASK, 0U);
    NX_USB_IRQ_DISABLE(c->registers, c->irq.irq_number);
    nx_arch_dsb();
    bool detached = NX_USB_READ(c->registers, MASK) == 0U &&
                    NX_USB_READ(c->registers, AHB) == 0U &&
                    NX_USB_READ(c->registers, EP_MASK) == 0U &&
                    !NX_USB_IRQ_ENABLED(c->registers, c->irq.irq_number) &&
                    c->publishers == 0U &&
                    (NX_USB_READ(c->registers, CONTROL) & 10U) == 10U &&
                    (NX_USB_READ(c->registers, INTERRUPT) & 16U) == 0U;
    nx_arch_irq_restore(saved);
    if (!detached || !cold_flush(c, (0x10U << 6U) | 32U) ||
        !cold_flush(c, 16U)) {
        return NX_ERROR_BUSY;
    }
    saved = nx_arch_irq_save();
    if ((NX_USB_READ(c->registers, CONTROL) & 10U) != 10U ||
        NX_USB_READ(c->registers, AHB) != 0U ||
        NX_USB_READ(c->registers, MASK) != 0U ||
        NX_USB_READ(c->registers, EP_MASK) != 0U ||
        (NX_USB_READ(c->registers, INTERRUPT) & 16U) != 0U ||
        NX_USB_IRQ_ENABLED(c->registers, c->irq.irq_number) ||
        c->publishers != 0U) {
        nx_arch_irq_restore(saved);
        return NX_ERROR_BUSY;
    }
    if (c->dma) {
        if ((NX_USB_READ(c->registers, CORE_RESET) & ENABLE) == 0U) {
            nx_arch_irq_restore(saved);
            return NX_ERROR_BUSY;
        }
        for (size_t i = 0U; i < c->endpoint_count; ++i) {
            uint32_t offset = ep_offset(&c->endpoints[i]) + 20U;
            NX_USB_WRITE(c->registers, offset, 0U);
            nx_arch_dsb();
            if (NX_USB_READ(c->registers, offset) != 0U) {
                nx_arch_irq_restore(saved);
                return NX_ERROR_BUSY;
            }
        }
    }
    if (out0->request != NULL) {
        nx_result_t terminal = out0->terminal == NX_ERROR_STATE
                                   ? NX_ERROR_CANCELLED
                                   : out0->terminal;
        size_t received = out0->received > out0->request->length
                              ? out0->request->length
                              : out0->received;
        finish(out0, terminal, received);
    }
    nx_arch_irq_restore(saved);
    nx_result_t result = c->clock_retained
                             ? c->clock.ops->release(c->clock.context)
                             : NX_SUCCESS;
    if (result != NX_SUCCESS) {
        return result;
    }
    saved = nx_arch_irq_save();
    c->clock_retained = false;
    c->snapshot.started = false;
    c->wake = NULL;
    if (NEXUS_STM32F4_USB_REMOTE_WAKEUP && c->remote != NULL)
        memset(c->remote, 0, sizeof(*c->remote));
    nx_arch_irq_restore(saved);
    return NX_SUCCESS;
}
const nx_usb_endpoint_ops_t nx_usb_fs_endpoint_ops = {
    .submit = submit, .cancel = cancel, .stall = stall};
const nx_usb_device_ops_t nx_usb_fs_device_ops = {
    .service = service,
    .read_events = read_events,
    .state = state,
    .address = address,
    .attach_wake = attach_wake,
    .stop = stop,
    .remote_wakeup = remote_wakeup,
    .remote_cancel = remote_cancel};

const nx_usb_setup_decision_ops_t nx_usb_fs_setup_decision_ops = {
    .reject = reject_setup};

const nx_usb_activation_ops_t nx_usb_fs_activation_ops = {.set =
                                                              activation_set};
