/**
 * \file            dma.c
 * \brief           GD32F470 fixed SPI0 DMA and wire-idle settlement
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/spi/dma.h"
#include "dispatch_checks.h"
#include "gd32f4xx_dma.h"
#include "gd32f4xx_provider.h"
#include "gd_spi_core_ops.h"
#include "gd_spi_device.h"
#include "nexus/arch/arch.h"

#if !defined(GD32F470)
#error "SPI0 DMA is reviewed only on GD32F470"
#endif

enum { TX, RX };
static const dma_channel_enum lanes[] = {DMA_CH5, DMA_CH0};
static const IRQn_Type vectors[] = {DMA1_Channel5_IRQn, DMA1_Channel0_IRQn};
#define DMA_FLAGS                                                              \
    (DMA_INTF_FTFIF | DMA_INTF_HTFIF | DMA_INTF_TAEIF | DMA_INTF_SDEIF |       \
     DMA_INTF_FEEIF)
#define DMA_ERRORS   (DMA_INTF_TAEIF | DMA_INTF_SDEIF | DMA_INTF_FEEIF)
#define DMA_IE       (DMA_CHXCTL_FTFIE | DMA_CHXCTL_TAEIE | DMA_CHXCTL_SDEIE)
#define DMA_REQUESTS (SPI_CTL1_DMATEN | SPI_CTL1_DMAREN)
#define SPI_ERRORS                                                             \
    (SPI_STAT_CONFERR | SPI_STAT_RXORERR | SPI_STAT_CRCERR | SPI_STAT_FERR)
#define SPI_READY (SPI_STAT_TBE | SPI_STAT_TRANS)
#define SPI_CONTROL                                                            \
    (SPI_CTL0_MSTMOD | SPI_CTL0_SWNSSEN | SPI_CTL0_SWNSS | SPI_PSC_16)
#define CS_BIT        GPIO_PIN_4
#define SOURCE_SELECT (UINT32_C(3) << 25U)

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

static bool dma_live(void) {
    return (RCU_AHB1EN & RCU_AHB1EN_DMA1EN) != 0U &&
           (RCU_AHB1RST & RCU_AHB1RST_DMA1RST) == 0U;
}

static bool live(const nx_gd32_spi_dma_t* owner) {
    return dma_live() && nx_gd32_system_ready() &&
           nx_gd_spi_bank(&owner->config->spi) &&
           (RCU_APB2EN & RCU_APB2EN_SPI0EN) != 0U &&
           ((RCU_APB2RST & RCU_APB2RST_SPI0RST) == 0U ||
            (owner->detached && owner->spi.resetting));
}

static volatile uint32_t* control(unsigned lane) {
    return lane == TX ? &DMA_CH5CTL(DMA1) : &DMA_CH0CTL(DMA1);
}

static uint32_t count(unsigned lane) {
    return lane == TX ? DMA_CH5CNT(DMA1) : DMA_CH0CNT(DMA1);
}

static bool matches(uint32_t current, uint32_t expected, bool cleaning) {
    return current == expected || (cleaning && current == 0U);
}

static bool lane_targets(unsigned lane, const void* buffer, bool cleaning) {
    const uint32_t p = lane == TX ? DMA_CH5PADDR(DMA1) : DMA_CH0PADDR(DMA1);
    const uint32_t m = lane == TX ? DMA_CH5M0ADDR(DMA1) : DMA_CH0M0ADDR(DMA1);
    const uint32_t immutable = ~(uint32_t)(DMA_CHXCTL_CHEN | DMA_IE);
    const uint32_t expected =
        SOURCE_SELECT | DMA_CHXCTL_MNAGA |
        (lane == TX ? DMA_MEMORY_TO_PERIPH | DMA_PRIORITY_HIGH
                    : DMA_PRIORITY_ULTRA_HIGH);
    return matches(p, (uint32_t)(uintptr_t)&SPI_DATA(SPI0), cleaning) &&
           matches(m, (uint32_t)(uintptr_t)buffer, cleaning) &&
           matches(*control(lane) & immutable, expected, cleaning);
}

static bool channels_disabled(void) {
    return ((*control(TX) | *control(RX)) & DMA_CHXCTL_CHEN) == 0U;
}

static uint32_t flags(unsigned lane) {
    return (lane == TX ? DMA_INTF1(DMA1) >> 6U : DMA_INTF0(DMA1)) & DMA_FLAGS;
}

static void acknowledge(unsigned lane, uint32_t bits) {
    if (lane == TX)
        DMA_INTC1(DMA1) = bits << 6U;
    else
        DMA_INTC0(DMA1) = bits;
    nx_arch_dsb();
}

static bool cold_lane(unsigned lane) {
    const uint32_t periph =
        lane == TX ? DMA_CH5PADDR(DMA1) : DMA_CH0PADDR(DMA1);
    const uint32_t m0 = lane == TX ? DMA_CH5M0ADDR(DMA1) : DMA_CH0M0ADDR(DMA1);
    const uint32_t m1 = lane == TX ? DMA_CH5M1ADDR(DMA1) : DMA_CH0M1ADDR(DMA1);
    const uint32_t fifo = lane == TX ? DMA_CH5FCTL(DMA1) : DMA_CH0FCTL(DMA1);
    return *control(lane) == 0U && count(lane) == 0U && periph == 0U &&
           m0 == 0U && m1 == 0U && flags(lane) == 0U &&
           (fifo & (DMA_CHXFCTL_MDMEN | DMA_CHXFCTL_FEEIE)) == 0U;
}

static bool valid_primary(const nx_dma_memory_region_t* region) {
#if !defined(NEXUS_CMSIS_HOST_MODEL)
    if (region->begin != UINT32_C(0x20000000) || region->size != 192U * 1024U)
        return false;
#endif
    return region->size != 0U &&
           region->permissions == (NX_DMA_MEMORY_READ | NX_DMA_MEMORY_WRITE);
}

nx_result_t nx_gd32_spi_dma_admit(nx_gd32_spi_dma_t* owner,
                                  const nx_gd32_spi_dma_config_t* c) {
    if (!owner || !c || c->spi.registers != SPI0 ||
        c->endpoint_hz != 1000000U || c->endpoint_mode != 0U || c->lsb_first ||
        c->priority >= 16U || !valid_primary(&c->primary))
        return NX_ERROR_INVALID;
    nx_result_t result = nx_gd32_spi_admit(&owner->spi, &c->spi);
    if (result != NX_SUCCESS)
        return result;
    if (owner->config != NULL || owner->vector_count != 0U)
        return NX_ERROR_BUSY;
    for (unsigned lane = TX; lane <= RX; ++lane) {
        if (NVIC_GetEnableIRQ(vectors[lane]) || NVIC_GetActive(vectors[lane]) ||
            NVIC_GetPendingIRQ(vectors[lane]))
            return NX_ERROR_BUSY;
    }
    return NX_SUCCESS;
}

nx_result_t nx_gd32_spi_dma_prepare(nx_gd32_spi_dma_t* owner,
                                    const nx_gd32_spi_dma_config_t* c) {
    nx_result_t result = nx_gd32_spi_dma_admit(owner, c);
    if (result != NX_SUCCESS)
        return result;
    if (!dma_live() || !nx_gd32_system_ready())
        return NX_ERROR_STATE;
    if (!cold_lane(TX) || !cold_lane(RX))
        return NX_ERROR_BUSY;
    owner->config = c;
    result = nx_gd32_spi_prepare(&owner->spi, &c->spi);
    if (result != NX_SUCCESS)
        return result;
    for (unsigned lane = TX; lane <= RX; ++lane) {
        IRQn_Type irq = vectors[lane];
        owner->saved_priority[lane] = (uint8_t)NVIC_GetPriority(irq);
        ++owner->vector_count;
        NVIC_SetPriority(irq, c->priority);
        NVIC_EnableIRQ(irq);
        nx_arch_dsb();
        if (!NVIC_GetEnableIRQ(irq) || NVIC_GetPriority(irq) != c->priority)
            return NX_ERROR_IO;
    }
    return NX_SUCCESS;
}

/** \brief Loss of the DMA register epoch cannot be repaired by a later read.
 * Mute our core vectors without writing the now-untrusted DMA registers. */
static void lose_ownership(nx_gd32_spi_dma_t* owner) {
    __atomic_store_n(&owner->ownership_lost, true, __ATOMIC_RELAXED);
    /* A partial prepare owns only its prefix of the two fixed IRQs. */
    for (unsigned lane = TX; lane <= RX && lane < owner->vector_count; ++lane)
        NVIC_DisableIRQ(vectors[lane]);
    nx_arch_dsb();
}

/** \brief IRQs publish lane evidence only. They never access the request. */
void nx_gd32_spi_dma_irq(nx_gd32_spi_dma_t* owner, unsigned lane) {
    if (!owner || lane > RX || owner->vector_count <= lane ||
        __atomic_load_n(&owner->ownership_lost, __ATOMIC_RELAXED))
        return;
    if (!dma_live()) {
        lose_ownership(owner);
        return;
    }
    const uint32_t pending = flags(lane);
    if (pending == 0U)
        return;
    const uint8_t observed =
        __atomic_load_n(&owner->observed[lane], __ATOMIC_RELAXED);
    __atomic_store_n(&owner->observed[lane], (uint8_t)(observed | pending),
                     __ATOMIC_RELAXED);
    acknowledge(lane, pending);
}

static uint32_t observed_flags(const nx_gd32_spi_dma_t* owner, unsigned lane) {
    return __atomic_load_n(&owner->observed[lane], __ATOMIC_RELAXED) |
           flags(lane);
}

static bool disjoint(const nx_gd32_spi_dma_t* owner, const void* p, size_t n,
                     size_t align) {
    return nx_io_dispatch_span(p, n, align) &&
           !nx_io_dispatch_overlap(p, n, owner, sizeof(*owner)) &&
           !nx_io_dispatch_overlap(p, n, owner->config,
                                   sizeof(*owner->config)) &&
           !nx_io_dispatch_overlap(p, n, (const void*)(uintptr_t)0x40000000U,
                                   0x20000000U) &&
           !nx_io_dispatch_overlap(p, n, (const void*)(uintptr_t)0xe0000000U,
                                   0x00100000U);
}

static nx_result_t validate(nx_gd32_spi_dma_t* owner, nx_spi_request_t* r) {
    if (!owner->spi.ready || owner->vector_count != 2U || owner->closing ||
        owner->spi.fault ||
        __atomic_load_n(&owner->ownership_lost, __ATOMIC_RELAXED))
        return NX_ERROR_STATE;
    if (owner->request != NULL)
        return NX_ERROR_BUSY;
    if (!disjoint(owner, r, sizeof(*r), _Alignof(nx_spi_request_t)))
        return NX_ERROR_INVALID;
    const nx_dma_memory_region_t* region = &owner->config->primary;
    nx_result_t result =
        nx_dma_buffer_validate(region, 1U, r, sizeof(*r),
                               _Alignof(nx_spi_request_t), NX_DMA_FROM_DEVICE);
    if (result != NX_SUCCESS)
        return result;
    if (r->length == 0U || r->length > UINT16_MAX ||
        r->base.deadline == NX_DEADLINE_NEVER ||
        !disjoint(owner, r->tx, r->length, 1U) ||
        !disjoint(owner, r->rx, r->length, 1U) ||
        nx_io_dispatch_overlap(r->tx, r->length, r->rx, r->length) ||
        nx_io_dispatch_overlap(r, sizeof(*r), r->tx, r->length) ||
        nx_io_dispatch_overlap(r, sizeof(*r), r->rx, r->length))
        return NX_ERROR_INVALID;
    result = nx_dma_buffer_validate(region, 1U, r->tx, r->length, 1U,
                                    NX_DMA_TO_DEVICE);
    if (result == NX_SUCCESS)
        result = nx_dma_buffer_validate(region, 1U, r->rx, r->length, 1U,
                                        NX_DMA_FROM_DEVICE);
    return result;
}

static nx_result_t hardware_ready(nx_gd32_spi_dma_t* owner,
                                  nx_time_us_t deadline) {
    if (__atomic_load_n(&owner->ownership_lost, __ATOMIC_RELAXED))
        return NX_ERROR_IO;
    const nx_time_us_t now = nx_time_now_us();
    if (now == NX_DEADLINE_NEVER)
        return NX_ERROR_IO;
    if (nx_deadline_expired(deadline, now))
        return NX_ERROR_TIMEOUT;
    if (!live(owner) || !nx_gd_spi_pads_current(&owner->spi) ||
        !(GPIO_OCTL(GPIOA) & CS_BIT) || SPI_CTL0(SPI0) != 0U ||
        SPI_CTL1(SPI0) != 0U ||
        (SPI_STAT(SPI0) & (SPI_READY | SPI_STAT_RBNE | SPI_ERRORS)) !=
            SPI_STAT_TBE ||
        !cold_lane(TX) || !cold_lane(RX))
        return NX_ERROR_IO;
    return NX_SUCCESS;
}

static void begin_drain(nx_gd32_spi_dma_t* owner, nx_result_t result) {
    if (!owner->draining) {
        owner->draining = true;
        owner->result = result;
        /* No finite grace means no waiting for either channel to detach. */
        if (nx_deadline_finite_after(nx_time_now_us(), 100U,
                                     &owner->drain_deadline) != NX_SUCCESS)
            owner->drain_deadline = 0U;
        (void)nx_request_transition(&owner->request->base, NX_REQUEST_DRAINING);
    } else if (owner->result == NX_SUCCESS || result == NX_ERROR_IO) {
        owner->result = result;
    }
}

static void configure_lane(unsigned lane, const void* buffer, size_t n) {
    const dma_channel_enum channel = lanes[lane];
    dma_single_data_parameter_struct selected = {
        .periph_addr = (uint32_t)(uintptr_t)&SPI_DATA(SPI0),
        .periph_inc = DMA_PERIPH_INCREASE_DISABLE,
        .memory0_addr = (uint32_t)(uintptr_t)buffer,
        .memory_inc = DMA_MEMORY_INCREASE_ENABLE,
        .periph_memory_width = DMA_PERIPH_WIDTH_8BIT,
        .circular_mode = DMA_CIRCULAR_MODE_DISABLE,
        .direction = lane == TX ? DMA_MEMORY_TO_PERIPH : DMA_PERIPH_TO_MEMORY,
        .number = (uint32_t)n,
        .priority = lane == TX ? DMA_PRIORITY_HIGH : DMA_PRIORITY_ULTRA_HIGH};
    dma_single_data_mode_init(DMA1, channel, &selected);
    dma_channel_subperipheral_select(DMA1, channel, DMA_SUBPERI3);
    dma_interrupt_enable(DMA1, channel,
                         DMA_INT_FTF | DMA_INT_TAE | DMA_INT_SDE);
    dma_interrupt_enable(DMA1, channel, DMA_INT_FEE);
}

/** \brief Program only after acceptance so all later faults retain ownership.
 */
static nx_result_t start(void* context, nx_spi_request_t* r, bool queued) {
    nx_gd32_spi_dma_t* owner = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    nx_result_t result = validate(owner, r);
    if (result != NX_SUCCESS)
        return result;
    if (nx_request_state(&r->base) !=
        (queued ? NX_REQUEST_QUEUED : NX_REQUEST_READY))
        return NX_ERROR_STATE;
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    result = hardware_ready(owner, r->base.deadline);
    if (result == NX_SUCCESS)
        result = queued ? nx_request_transition(&r->base, NX_REQUEST_ACTIVE)
                        : nx_request_admit(&r->base, NX_REQUEST_ACTIVE);
    if (result == NX_SUCCESS) {
        owner->request = r;
        __atomic_store_n(&owner->observed[TX], 0U, __ATOMIC_RELAXED);
        __atomic_store_n(&owner->observed[RX], 0U, __ATOMIC_RELAXED);
        owner->started = false;
        owner->draining = owner->detached = owner->cleaning = false;
        configure_lane(RX, r->rx, r->length);
        configure_lane(TX, r->tx, r->length);
        SPI_CTL0(SPI0) = SPI_CONTROL;
        nx_arch_dsb();
        if (!lane_targets(TX, r->tx, false) ||
            !lane_targets(RX, r->rx, false) || count(TX) != r->length ||
            count(RX) != r->length || SPI_CTL0(SPI0) != SPI_CONTROL ||
            !nx_gd_spi_cs(&owner->config->spi, false)) {
            begin_drain(owner, NX_ERROR_IO);
        } else {
            owner->started = true;
            dma_channel_enable(DMA1, DMA_CH0);
            dma_channel_enable(DMA1, DMA_CH5);
            nx_arch_dsb();
            if (!(*control(RX) & DMA_CHXCTL_CHEN) ||
                !(*control(TX) & DMA_CHXCTL_CHEN)) {
                begin_drain(owner, NX_ERROR_IO);
            } else {
                SPI_CTL1(SPI0) = DMA_REQUESTS;
                SPI_CTL0(SPI0) = SPI_CONTROL | SPI_CTL0_SPIEN;
                nx_arch_dsb();
                if (SPI_CTL1(SPI0) != DMA_REQUESTS ||
                    SPI_CTL0(SPI0) != (SPI_CONTROL | SPI_CTL0_SPIEN))
                    begin_drain(owner, NX_ERROR_IO);
            }
        }
    }
    nx_arch_irq_restore(saved);
    return result;
}

static nx_result_t submit(void* context, nx_spi_request_t* r) {
    return start(context, r, false);
}

static nx_result_t admitted(void* context, nx_spi_request_t* r) {
    return start(context, r, true);
}

static bool on_port(const void* context, const nx_spi_port_t* port) {
    return port && port->context == context &&
           port->ops == &nx_gd32_spi_dma_ops;
}

/** \brief An inaccessible or reassigned channel no longer proves DMA
 * detachment. */
static bool observable(const nx_gd32_spi_dma_t* owner) {
    const nx_spi_request_t* r = owner->request;
    if (__atomic_load_n(&owner->ownership_lost, __ATOMIC_RELAXED) ||
        !live(owner))
        return false;
    if ((!owner->started || owner->detached) && !channels_disabled())
        return false;
    return !owner->started || (lane_targets(TX, r->tx, owner->cleaning) &&
                               lane_targets(RX, r->rx, owner->cleaning));
}

static void quarantine(nx_gd32_spi_dma_t* owner) {
    (void)nx_request_transition(&owner->request->base, NX_REQUEST_QUARANTINED);
}

static void finish(nx_gd32_spi_dma_t* owner) {
    nx_spi_request_t* const r = owner->request;
    const size_t done = owner->result == NX_SUCCESS ? r->length : 0U;
    owner->request = NULL;
    nx_arch_dmb();
    nx_request_settle(&r->base, owner->result, done);
}

static bool detach(void) {
    SPI_CTL1(SPI0) = 0U;
    for (unsigned lane = TX; lane <= RX; ++lane) {
        dma_interrupt_disable(DMA1, lanes[lane], DMA_IE);
        dma_interrupt_disable(DMA1, lanes[lane], DMA_INT_FEE);
        dma_channel_disable(DMA1, lanes[lane]);
    }
    nx_arch_dsb();
    return SPI_CTL1(SPI0) == 0U && channels_disabled();
}

/** \brief Service never spins. Verify memory withdrawal and wire idle
 * separately. */
static void service(void* context) {
    nx_gd32_spi_dma_t* owner = context;
    if (!task() || owner->request == NULL)
        return;
    if (__atomic_load_n(&owner->ownership_lost, __ATOMIC_RELAXED)) {
        quarantine(owner);
        return;
    }
    if (!observable(owner)) {
        lose_ownership(owner);
        quarantine(owner);
        return;
    }
    nx_time_us_t now = nx_time_now_us();
    if (now == NX_DEADLINE_NEVER) {
        quarantine(owner);
        return;
    }
    if (!owner->draining) {
        nx_arch_irq_state_t saved = nx_arch_irq_save();
        const uint32_t tx = observed_flags(owner, TX);
        const uint32_t rx = observed_flags(owner, RX);
        nx_arch_irq_restore(saved);
        if (((tx | rx) & DMA_ERRORS) || (SPI_STAT(SPI0) & SPI_ERRORS) ||
            SPI_CTL0(SPI0) != (SPI_CONTROL | SPI_CTL0_SPIEN) ||
            SPI_CTL1(SPI0) != DMA_REQUESTS ||
            !nx_gd_spi_pads_current(&owner->spi) || (GPIO_OCTL(GPIOA) & CS_BIT))
            begin_drain(owner, NX_ERROR_IO);
        else if (nx_deadline_expired(owner->request->base.deadline, now))
            begin_drain(owner, NX_ERROR_TIMEOUT);
        else if ((tx & rx & DMA_INTF_FTFIF) != 0U)
            begin_drain(owner, count(TX) == 0U && count(RX) == 0U
                                   ? NX_SUCCESS
                                   : NX_ERROR_IO);
        else
            return;
    }
    /* Continue observing the selected clock and lines after register cleanup.
     */
    if (!live(owner) || !nx_gd_spi_pads_current(&owner->spi)) {
        lose_ownership(owner);
        quarantine(owner);
        return;
    }
    if (!owner->detached) {
        const nx_arch_irq_state_t saved = nx_arch_irq_save();
        const bool owned = observable(owner);
        if (!owned)
            lose_ownership(owner);
        owner->detached = owned && detach();
        nx_arch_irq_restore(saved);
        if (!owner->detached) {
            if (!owned || nx_deadline_expired(owner->drain_deadline, now))
                quarantine(owner);
            return;
        }
    }
    /* An asserted reset is ours only after confirming both DMA channels have
     * withdrawn. Skip gated SPI status until the core completes that reset. */
    const uint32_t status =
        owner->spi.resetting ? SPI_STAT_TBE : SPI_STAT(SPI0);
    if ((status & SPI_ERRORS) != 0U)
        owner->result = NX_ERROR_IO;
    if (owner->result == NX_SUCCESS &&
        nx_deadline_expired(owner->request->base.deadline, now))
        owner->result = NX_ERROR_TIMEOUT;
    if ((status & SPI_READY) != SPI_STAT_TBE &&
        !nx_deadline_expired(owner->drain_deadline, now))
        return;
    if ((status & (SPI_READY | SPI_STAT_RBNE)) != SPI_STAT_TBE &&
        owner->result == NX_SUCCESS)
        owner->result = NX_ERROR_IO;
    nx_arch_irq_state_t saved = nx_arch_irq_save();
    if (!observable(owner)) {
        lose_ownership(owner);
        nx_arch_irq_restore(saved);
        quarantine(owner);
        return;
    }
    /* An IRQ can move a hardware flag into the software latch. Observe both
     * and retire both channels under the same exclusion. */
    if (((observed_flags(owner, TX) | observed_flags(owner, RX)) &
         DMA_ERRORS) != 0U)
        owner->result = NX_ERROR_IO;
    owner->cleaning = true;
    for (unsigned lane = TX; lane <= RX; ++lane) {
        dma_deinit(DMA1, lanes[lane]);
        NVIC_ClearPendingIRQ(vectors[lane]);
    }
    nx_arch_dsb();
    const bool clean = cold_lane(TX) && cold_lane(RX) &&
                       !NVIC_GetPendingIRQ(vectors[TX]) &&
                       !NVIC_GetPendingIRQ(vectors[RX]);
    nx_arch_irq_restore(saved);
    if (!clean) {
        quarantine(owner);
        return;
    }
    if (!live(owner) || !nx_gd_spi_pads_current(&owner->spi)) {
        lose_ownership(owner);
        quarantine(owner);
        return;
    }
    bool released;
    if (owner->result == NX_SUCCESS) {
        SPI_CTL0(SPI0) = 0U;
        nx_arch_dsb();
        released =
            SPI_CTL0(SPI0) == 0U && nx_gd_spi_cs(&owner->config->spi, true);
    } else {
        released = nx_gd_spi_core_recover(&owner->spi) == NX_SUCCESS;
    }
    if (!released) {
        owner->result = NX_ERROR_IO;
        quarantine(owner);
        return;
    }
    finish(owner);
}

static nx_result_t cancel(void* context, nx_spi_request_t* r) {
    nx_gd32_spi_dma_t* owner = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (r != owner->request || r == NULL)
        return NX_ERROR_STATE;
    begin_drain(owner, NX_ERROR_CANCELLED);
    service(owner);
    return NX_SUCCESS;
}

static nx_result_t stop(void* context) {
    nx_gd32_spi_dma_t* owner = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    owner->closing = true;
    if (owner->request != NULL) {
        begin_drain(owner, NX_ERROR_CANCELLED);
        service(owner);
    }
    return owner->request == NULL ? NX_SUCCESS : NX_ERROR_BUSY;
}

nx_result_t nx_gd32_spi_dma_close(nx_gd32_spi_dma_t* owner) {
    nx_result_t result = stop(owner);
    if (result != NX_SUCCESS)
        return result;
    while (owner->vector_count != 0U) {
        const unsigned lane = owner->vector_count - 1U;
        if (lane > RX)
            return NX_ERROR_STATE;
        IRQn_Type irq = vectors[lane];
        NVIC_DisableIRQ(irq);
        NVIC_ClearPendingIRQ(irq);
        NVIC_SetPriority(irq, owner->saved_priority[lane]);
        nx_arch_dsb();
        if (NVIC_GetActive(irq) || NVIC_GetEnableIRQ(irq) ||
            NVIC_GetPendingIRQ(irq) ||
            NVIC_GetPriority(irq) != owner->saved_priority[lane])
            return NX_ERROR_IO;
        --owner->vector_count;
    }
    result = nx_gd32_spi_close(&owner->spi);
    if (result == NX_SUCCESS)
        *owner = (nx_gd32_spi_dma_t){0};
    return result;
}

const nx_spi_ops_t nx_gd32_spi_dma_ops = {
    .cancel = cancel,
    .service = service,
    .stop = stop,
};
const nx_spi_endpoint_ops_t nx_gd32_spi_dma_endpoint_ops = {
    .submit = submit,
    .start_admitted = admitted,
    .on_port = on_port,
};
