/**
 * \file            sdio_dma.c
 * \brief           Borrowed single-sector DMA with independent card withdrawal
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "sdio_dma.h"
#include "dispatch_checks.h"
#include "gd32f4xx_dma.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_sdio.h"
#include "nexus/arch/arch.h"
#include "sdio_transport.h"

#define DMA_FLAGS                                                              \
    (DMA_INTF_FTFIF | DMA_INTF_HTFIF | DMA_INTF_TAEIF | DMA_INTF_SDEIF |       \
     DMA_INTF_FEEIF)
#define DMA_ERRORS (DMA_INTF_TAEIF | DMA_INTF_SDEIF | DMA_INTF_FEEIF)
#define DATA_ERRORS                                                            \
    (SDIO_STAT_DTCRCERR | SDIO_STAT_DTTMOUT | SDIO_STAT_RXORE |                \
     SDIO_STAT_TXURE | SDIO_STAT_STBITE)
#define R1_ERRORS UINT32_C(0xffffe008)
/* Reset FCTL has a two-word threshold and a reported empty FIFO. */
#define DMA_FIFO_RESET UINT32_C(0x21)
enum {
    PROGRAMMED = 1U,
    ENABLED = 2U,
    SECTOR_BYTES = 512U,
    BURST_ALIGNMENT = 16U
};
static nx_result_t finite(nx_time_us_t end) {
    if (end == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    const nx_time_us_t now = nx_time_now_us();
    if (now == NX_DEADLINE_NEVER)
        return NX_ERROR_IO;
    return nx_deadline_expired(end, now) ? NX_ERROR_TIMEOUT : NX_SUCCESS;
}
static bool dma_domain(void) {
    return (RCU_AHB1EN & RCU_AHB1EN_DMA1EN) &&
           !(RCU_AHB1RST & RCU_AHB1RST_DMA1RST);
}
static uint32_t flags(void) {
    return (DMA_INTF0(DMA1) >> 22U) & DMA_FLAGS;
}
static bool ack(void) {
    DMA_INTC0(DMA1) = DMA_FLAGS << 22U;
    nx_arch_dsb();
    return flags() == 0U;
}

static bool dma_irq_idle(void) {
    return !NVIC_GetEnableIRQ(DMA1_Channel3_IRQn) &&
           !NVIC_GetPendingIRQ(DMA1_Channel3_IRQn) &&
           !NVIC_GetActive(DMA1_Channel3_IRQn);
}

static bool dma_lane_idle(void) {
    return DMA_CH3CTL(DMA1) == 0U && DMA_CH3CNT(DMA1) == 0U &&
           DMA_CH3PADDR(DMA1) == 0U && DMA_CH3M0ADDR(DMA1) == 0U &&
           DMA_CH3M1ADDR(DMA1) == 0U && DMA_CH3FCTL(DMA1) == DMA_FIFO_RESET &&
           flags() == 0U && dma_irq_idle();
}

static bool sdio_idle(void) {
    return (SDIO_CMDCTL & SDIO_CMDCTL_CSMEN) == 0U &&
           (SDIO_DATACTL & (SDIO_DATACTL_DATAEN | SDIO_DATACTL_DMAEN |
                            SDIO_DATACTL_IOEN)) == 0U &&
           (SDIO_STAT & (SDIO_STAT_CMDRUN | SDIO_STAT_RXRUN | SDIO_STAT_TXRUN |
                         SDIO_STAT_RXDTVAL | SDIO_STAT_TXDTVAL)) == 0U;
}

static bool sector_programmed(bool write, bool enabled) {
    const uint32_t expected = SDIO_DATABLOCKSIZE_512BYTES |
                              (write ? 0U : SDIO_DATACTL_DATADIR) |
                              (enabled ? SDIO_DATACTL_DATAEN : 0U);
    const uint32_t mask =
        SDIO_DATACTL_DATAEN | SDIO_DATACTL_DATADIR | SDIO_DATACTL_TRANSMOD |
        SDIO_DATACTL_DMAEN | SDIO_DATACTL_BLKSZ | SDIO_DATACTL_IOEN |
        SDIO_DATACTL_RWEN | SDIO_DATACTL_RWSTOP | SDIO_DATACTL_RWTYPE;
    return SDIO_DATALEN == SECTOR_BYTES && (SDIO_DATACTL & mask) == expected;
}

static uint32_t signature(const nx_gd32_sdio_dma_t* s) {
    return (UINT32_C(4) << 25U) | DMA_MEMORY_BURST_4_BEAT |
           DMA_PERIPH_BURST_4_BEAT | DMA_PRIORITY_ULTRA_HIGH |
           DMA_MEMORY_WIDTH_32BIT | DMA_PERIPH_WIDTH_32BIT | DMA_CHXCTL_MNAGA |
           DMA_CHXCTL_TFCS |
           (s->config->host.writable ? DMA_MEMORY_TO_PERIPH
                                     : DMA_PERIPH_TO_MEMORY);
}
static bool dma_lane_matches(const nx_gd32_sdio_dma_t* s) {
    return (DMA_CH3CTL(DMA1) & ~(uint32_t)DMA_CHXCTL_CHEN) == signature(s) &&
           DMA_CH3PADDR(DMA1) == (uint32_t)(SDIO + 0x80U) &&
           DMA_CH3M0ADDR(DMA1) ==
               (uint32_t)(uintptr_t)nx_block_request_data(s->active) &&
           DMA_CH3M1ADDR(DMA1) == 0U &&
           (DMA_CH3FCTL(DMA1) & ~(uint32_t)DMA_CHXFCTL_FCNT) ==
               (DMA_CHXFCTL_MDMEN | DMA_FIFO_4_WORD);
}

static bool dma_lane_prepared(const nx_gd32_sdio_dma_t* s) {
    return dma_lane_matches(s) && !(DMA_CH3CTL(DMA1) & DMA_CHXCTL_CHEN) &&
           DMA_CH3CNT(DMA1) == 0U && flags() == 0U;
}

static bool live(nx_gd32_sdio_dma_t* s) {
    if (s->history_lost || s->host.history_lost)
        return false;
    if (!dma_domain()) {
        if (s->active)
            s->history_lost = true;
        return false;
    }
    if (!nx_gd32_sdio_domain_live(&s->host)) {
        if (s->host.history_lost)
            s->history_lost = true;
        return false;
    }
    if (SDIO_INTEN || NVIC_GetEnableIRQ(SDIO_IRQn) ||
        NVIC_GetPendingIRQ(SDIO_IRQn) || NVIC_GetActive(SDIO_IRQn) ||
        !dma_irq_idle())
        return false;
    if ((s->effects & PROGRAMMED) && s->active &&
        ((s->effects & ENABLED) ? !dma_lane_matches(s)
                                : (DMA_CH3CTL(DMA1) & DMA_CHXCTL_CHEN) != 0U)) {
        s->history_lost = true;
        return false;
    }
    return true;
}
static bool disjoint(const nx_gd32_sdio_dma_t* s, const void* p, size_t n,
                     size_t alignment) {
    return nx_io_dispatch_span(p, n, alignment) &&
           nx_gd32_sdio_external(p, n) &&
           !nx_io_dispatch_overlap(p, n, s, sizeof(*s)) &&
           !nx_io_dispatch_overlap(p, n, s->config, sizeof(*s->config)) &&
           !nx_io_dispatch_overlap(p, n, (const void*)(uintptr_t)DMA1, 0x400U);
}
static void fail(nx_gd32_sdio_dma_t* s, nx_result_t result) {
    if (s->terminal == NX_SUCCESS)
        s->terminal = result;
    if (s->active && nx_request_state(&s->active->base) == NX_REQUEST_ACTIVE)
        (void)nx_request_transition(&s->active->base, NX_REQUEST_DRAINING);
}
static nx_result_t withdraw_dma(nx_gd32_sdio_dma_t* s, nx_time_us_t end) {
    if (!live(s))
        return NX_ERROR_IO;
    if (s->effects & PROGRAMMED) {
        sdio_dma_disable();
        nx_arch_dsb();
        if (!live(s))
            return NX_ERROR_IO;
        nx_result_t r = nx_gd32_sdio_delay(end, 1U);
        if (!live(s))
            return NX_ERROR_IO;
        if (r != NX_SUCCESS)
            return r;
        if (SDIO_DATACTL & SDIO_DATACTL_DMAEN)
            return NX_ERROR_IO;
        dma_channel_disable(DMA1, DMA_CH3);
        nx_arch_dsb();
        if (!live(s))
            return NX_ERROR_IO;
        if (DMA_CH3CTL(DMA1) & DMA_CHXCTL_CHEN)
            return NX_ERROR_BUSY;
        /* RM10: CHEN=0 follows the current beat/FIFO withdrawal. Only then
         * may software overwrite a memory pointer. FTF also occurs on abort;
         * it is never promoted to a successful sector here. */
        s->effects &= (uint16_t)~ENABLED;
        DMA_CH3CTL(DMA1) = 0U;
        DMA_CH3CNT(DMA1) = 0U;
        DMA_CH3PADDR(DMA1) = 0U;
        DMA_CH3M0ADDR(DMA1) = 0U;
        DMA_CH3M1ADDR(DMA1) = 0U;
        DMA_CH3FCTL(DMA1) = DMA_FIFO_RESET;
        nx_arch_dsb();
        if (!live(s))
            return NX_ERROR_IO;
        if (DMA_CH3CTL(DMA1) || DMA_CH3CNT(DMA1) || DMA_CH3PADDR(DMA1) ||
            DMA_CH3M0ADDR(DMA1) || DMA_CH3M1ADDR(DMA1) ||
            (DMA_CH3FCTL(DMA1) & ~(uint32_t)DMA_CHXFCTL_FCNT) != 1U || !ack())
            return NX_ERROR_IO;
        s->effects &= (uint16_t)~PROGRAMMED;
    }
    return finite(end);
}
static nx_result_t start(nx_gd32_sdio_dma_t* s) {
    nx_block_request_t* q = s->active;
    nx_time_us_t end = q->base.deadline;
    if (!live(s) || !sdio_idle() || !dma_lane_idle())
        return NX_ERROR_IO;
    sdio_flag_clear(UINT32_C(0x7ff));
    nx_arch_dsb();
    if (!live(s) || (SDIO_STAT & UINT32_C(0x7ff)))
        return NX_ERROR_IO;
    sdio_data_config(UINT32_MAX, SECTOR_BYTES, SDIO_DATABLOCKSIZE_512BYTES);
    nx_result_t r = nx_gd32_sdio_delay(end, 1U);
    if (r != NX_SUCCESS || !live(s))
        return r != NX_SUCCESS ? r : NX_ERROR_IO;
    sdio_data_transfer_config(SDIO_TRANSMODE_BLOCK,
                              q->write ? SDIO_TRANSDIRECTION_TOCARD
                                       : SDIO_TRANSDIRECTION_TOSDIO);
    nx_arch_dsb();
    r = nx_gd32_sdio_delay(end, 1U);
    if (r != NX_SUCCESS || !live(s))
        return r != NX_SUCCESS ? r : NX_ERROR_IO;
    /* SDIO is the flow controller. Its actual DATALEN bounds DMA writes
     * when the peripheral reloads the channel counter to 0xffff. */
    if (!sdio_idle() || !sector_programmed(q->write, false) || !dma_lane_idle())
        return NX_ERROR_IO;
    s->effects |= PROGRAMMED;
    dma_multi_data_parameter_struct d = {0};
    d.periph_addr = (uint32_t)(SDIO + 0x80U);
    d.memory0_addr = (uint32_t)(uintptr_t)nx_block_request_data(q);
    d.direction = q->write ? DMA_MEMORY_TO_PERIPH : DMA_PERIPH_TO_MEMORY;
    d.number = 0U;
    d.periph_inc = DMA_PERIPH_INCREASE_DISABLE;
    d.memory_inc = DMA_MEMORY_INCREASE_ENABLE;
    d.periph_width = DMA_PERIPH_WIDTH_32BIT;
    d.memory_width = DMA_MEMORY_WIDTH_32BIT;
    d.priority = DMA_PRIORITY_ULTRA_HIGH;
    d.periph_burst_width = DMA_PERIPH_BURST_4_BEAT;
    d.memory_burst_width = DMA_MEMORY_BURST_4_BEAT;
    d.circular_mode = DMA_CIRCULAR_MODE_DISABLE;
    d.critical_value = DMA_FIFO_4_WORD;
    dma_multi_data_mode_init(DMA1, DMA_CH3, &d);
    dma_flow_controller_config(DMA1, DMA_CH3, DMA_FLOW_CONTROLLER_PERI);
    dma_channel_subperipheral_select(DMA1, DMA_CH3, DMA_SUBPERI4);
    nx_arch_dsb();
    if (!live(s) || !dma_lane_prepared(s) || !sdio_idle() ||
        !sector_programmed(q->write, false))
        return NX_ERROR_IO;
    if (!q->write) {
        s->started = true;
        sdio_dsm_enable();
        nx_arch_dsb();
        r = nx_gd32_sdio_delay(end, 1U);
        if (r != NX_SUCCESS || !live(s))
            return r != NX_SUCCESS ? r : NX_ERROR_IO;
    }
    if (!sector_programmed(q->write, !q->write))
        return NX_ERROR_IO;
    s->started = true;
    s->host.transfer_pending = true;
    uint32_t reply[4];
    r = nx_gd32_sdio_command(&s->host, q->write ? 24U : 17U,
                             (uint32_t)q->first_block, SDIO_RESPONSETYPE_SHORT,
                             false, reply, end);
    /* The card response does not establish ownership of the DMA lane.
     * Verify its identity before propagating a command error into cleanup. */
    if (!dma_domain() || !dma_lane_prepared(s)) {
        s->history_lost = true;
        return NX_ERROR_IO;
    }
    if (r != NX_SUCCESS)
        return r;
    if ((reply[0] & R1_ERRORS) || !live(s) ||
        !sector_programmed(q->write, !q->write))
        return NX_ERROR_IO;
    dma_channel_enable(DMA1, DMA_CH3);
    nx_arch_dsb();
    s->effects |= ENABLED;
    if (!live(s) || !(DMA_CH3CTL(DMA1) & DMA_CHXCTL_CHEN))
        return NX_ERROR_IO;
    if (q->write) {
        sdio_dsm_enable();
        nx_arch_dsb();
        r = nx_gd32_sdio_delay(end, 1U);
        if (r != NX_SUCCESS || !live(s))
            return r != NX_SUCCESS ? r : NX_ERROR_IO;
    }
    if (!sector_programmed(q->write, true))
        return NX_ERROR_IO;
    sdio_dma_enable();
    nx_arch_dsb();
    r = nx_gd32_sdio_delay(end, 1U);
    if (!live(s))
        return NX_ERROR_IO;
    return r;
}
static nx_result_t card_ready(nx_gd32_sdio_dma_t* s, nx_time_us_t end) {
    uint32_t reply[4];
    nx_result_t r =
        nx_gd32_sdio_command(&s->host, 13U, (uint32_t)s->host.rca << 16U,
                             SDIO_RESPONSETYPE_SHORT, false, reply, end);
    if (r != NX_SUCCESS)
        return r;
    if (reply[0] & R1_ERRORS)
        return NX_ERROR_IO;
    const unsigned state = (reply[0] >> 9U) & 15U;
    if (state == 7U)
        return NX_ERROR_BUSY;
    if (state != 4U)
        return NX_ERROR_IO;
    if (!(reply[0] & UINT32_C(0x100)) || !(GPIO_ISTAT(GPIOC) & GPIO_PIN_8))
        return NX_ERROR_BUSY;
    if (!live(s))
        return NX_ERROR_IO;
    return finite(end);
}
static void settle(nx_gd32_sdio_dma_t* s, nx_result_t result) {
    nx_block_request_t* q = s->active;
    s->active = NULL;
    s->started = s->data_done = s->dma_done = false;
    s->host.state = result == NX_SUCCESS ? NX_BLOCK_READY : NX_BLOCK_UNCERTAIN;
    nx_request_settle(&q->base, result,
                      result == NX_SUCCESS ? SECTOR_BYTES : 0U);
}
static void drain(nx_gd32_sdio_dma_t* s) {
    if (!s->started && s->effects == 0U) {
        /* No descriptor or bus transfer was published. Do not touch a
         * foreign lane or host that appeared after software admission. */
        settle(s, s->terminal);
        return;
    }
    nx_time_us_t end;
    nx_result_t r = nx_deadline_finite_after(
        nx_time_now_us(), s->config->host.stop_timeout_us, &end);
    if (r == NX_SUCCESS)
        r = withdraw_dma(s, end);
    if (r == NX_SUCCESS) {
        /* The extension still owns the borrow. Allow the ordinary host's
         * explicit error STOP/ready repair without admitting another caller. */
        s->host.state = NX_BLOCK_UNCERTAIN;
        r = s->host.removed ? nx_gd32_sdio_quiesce(&s->host, end)
                            : nx_gd32_sdio_ops.sync(&s->host, end);
    }
    if (r == NX_SUCCESS && live(s))
        settle(s, s->terminal);
    else
        (void)nx_request_transition(&s->active->base, NX_REQUEST_QUARANTINED);
}
static void service(void* context) {
    nx_gd32_sdio_dma_t* s = context;
    if (!nx_gd32_sdio_task_context() || !s || !s->config || !s->active)
        return;
    if (!live(s)) {
        fail(s, NX_ERROR_IO);
        drain(s);
        return;
    }
    nx_result_t r = finite(s->active->base.deadline);
    if (r != NX_SUCCESS)
        fail(s, r);
    if (s->terminal != NX_SUCCESS) {
        drain(s);
        return;
    }
    if (!s->started) {
        r = start(s);
        if (r != NX_SUCCESS)
            fail(s, r);
        if (s->terminal != NX_SUCCESS)
            drain(s);
        return;
    }
    if (s->effects & PROGRAMMED) {
        const uint32_t observed = flags();
        if (observed & DMA_ERRORS)
            fail(s, NX_ERROR_IO);
        if (observed & DMA_INTF_FTFIF)
            s->dma_done = true;
        if (!live(s)) {
            fail(s, NX_ERROR_IO);
            (void)nx_request_transition(&s->active->base,
                                        NX_REQUEST_QUARANTINED);
            return;
        }
        const uint32_t status = SDIO_STAT;
        if (status & DATA_ERRORS)
            fail(s,
                 status & SDIO_STAT_DTTMOUT ? NX_ERROR_TIMEOUT : NX_ERROR_IO);
        if ((status & (SDIO_STAT_DTEND | SDIO_STAT_DTBLKEND)) ==
                (SDIO_STAT_DTEND | SDIO_STAT_DTBLKEND) &&
            !(status & (SDIO_STAT_RXRUN | SDIO_STAT_TXRUN | SDIO_STAT_RXDTVAL |
                        SDIO_STAT_TXDTVAL)) &&
            SDIO_DATACNT == 0U)
            s->data_done = true;
        if (s->terminal != NX_SUCCESS) {
            drain(s);
            return;
        }
        if (!s->dma_done || !s->data_done)
            return;
        r = withdraw_dma(s, s->active->base.deadline);
        if (r != NX_SUCCESS) {
            fail(s, r);
            drain(s);
            return;
        }
    }
    r = nx_gd32_sdio_finish_data(&s->host, s->active->base.deadline);
    if (r == NX_SUCCESS)
        r = card_ready(s, s->active->base.deadline);
    if (r == NX_ERROR_BUSY)
        return;
    if (r != NX_SUCCESS) {
        fail(s, r);
        drain(s);
        return;
    }
    s->host.transfer_pending = false;
    settle(s, NX_SUCCESS);
}
static nx_result_t submit(void* context, nx_block_request_t* q) {
    nx_gd32_sdio_dma_t* s = context;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s || !s->config)
        return NX_ERROR_STATE;
    if (!disjoint(s, q, sizeof(*q), _Alignof(nx_block_request_t)))
        return NX_ERROR_INVALID;
    if (s->active)
        return NX_ERROR_BUSY;
    nx_result_t r = finite(q->base.deadline);
    if (r != NX_SUCCESS)
        return r;
    if (s->host.state != NX_BLOCK_READY || s->host.removed || s->history_lost)
        return NX_ERROR_STATE;
    if (q->write != s->config->host.writable)
        return NX_ERROR_UNSUPPORTED;
    if (q->blocks != 1U || q->first_block >= s->host.geometry.block_count ||
        q->first_block > UINT32_MAX || q->data_bytes < SECTOR_BYTES ||
        !disjoint(s, nx_block_request_data(q), q->data_bytes,
                  BURST_ALIGNMENT) ||
        nx_io_dispatch_overlap(q, sizeof(*q), nx_block_request_data(q),
                               q->data_bytes))
        return NX_ERROR_INVALID;
    const nx_gd32_sdio_dma_config_t* cfg = s->config;
    r = nx_dma_buffer_validate(
        &cfg->primary_sram, 1U, nx_block_request_data(q), q->data_bytes,
        BURST_ALIGNMENT, q->write ? NX_DMA_TO_DEVICE : NX_DMA_FROM_DEVICE);
    if (r != NX_SUCCESS)
        return r;
    if (q->write && !s->host.geometry.writable)
        return NX_ERROR_PERMISSION;
    if (!live(s))
        return NX_ERROR_IO;
    if (!sdio_idle() || !dma_lane_idle())
        return NX_ERROR_BUSY;
    r = nx_request_admit(&q->base, NX_REQUEST_ACTIVE);
    if (r != NX_SUCCESS)
        return r;
    s->active = q;
    s->started = s->data_done = s->dma_done = false;
    s->terminal = NX_SUCCESS;
    s->host.state = NX_BLOCK_ACTIVE;
    return NX_SUCCESS;
}
static nx_result_t cancel(void* context, nx_block_request_t* q) {
    nx_gd32_sdio_dma_t* s = context;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s || !s->config || !q || s->active != q)
        return NX_ERROR_STATE;
    fail(s, NX_ERROR_CANCELLED);
    return NX_SUCCESS;
}
static const nx_block_geometry_t* geometry(const void* p) {
    const nx_gd32_sdio_dma_t* s = p;
    return nx_gd32_sdio_ops.geometry(&s->host);
}
static nx_block_state_t state(const void* p) {
    const nx_gd32_sdio_dma_t* s = p;
    return nx_gd32_sdio_ops.state(&s->host);
}
static nx_result_t activate(void* p, nx_time_us_t end) {
    nx_gd32_sdio_dma_t* s = p;
    if (s->active)
        return NX_ERROR_BUSY;
    return nx_gd32_sdio_ops.activate(&s->host, end);
}
static nx_result_t sync(void* p, nx_time_us_t end) {
    nx_gd32_sdio_dma_t* s = p;
    if (s->active)
        return NX_ERROR_BUSY;
    return nx_gd32_sdio_ops.sync(&s->host, end);
}
static nx_result_t stop(void* p, nx_time_us_t end) {
    nx_gd32_sdio_dma_t* s = p;
    if (s->active)
        return NX_ERROR_BUSY;
    return nx_gd32_sdio_ops.stop(&s->host, end);
}
static nx_result_t removed(void* p) {
    nx_gd32_sdio_dma_t* s = p;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (!s || !s->config)
        return NX_ERROR_STATE;
    if (s->active) {
        s->host.removed = true;
        s->host.geometry.block_count = 0U;
        fail(s, NX_ERROR_IO);
        return NX_SUCCESS;
    }
    return nx_gd32_sdio_ops.media_removed(&s->host);
}
nx_result_t nx_gd32_sdio_dma_prepare(nx_gd32_sdio_dma_t* s,
                                     const nx_gd32_sdio_dma_config_t* cfg) {
    if (!nx_io_dispatch_span(s, sizeof(*s), _Alignof(nx_gd32_sdio_dma_t)) ||
        !nx_io_dispatch_span(cfg, sizeof(*cfg),
                             _Alignof(nx_gd32_sdio_dma_config_t)) ||
        !nx_gd32_sdio_external(s, sizeof(*s)) ||
        !nx_gd32_sdio_external(cfg, sizeof(*cfg)) ||
        nx_io_dispatch_overlap(s, sizeof(*s), cfg, sizeof(*cfg)) ||
        nx_io_dispatch_overlap(s, sizeof(*s), (const void*)(uintptr_t)DMA1,
                               0x400U) ||
        nx_io_dispatch_overlap(cfg, sizeof(*cfg), (const void*)(uintptr_t)DMA1,
                               0x400U))
        return NX_ERROR_INVALID;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (s->config || s->active)
        return NX_ERROR_BUSY;
    if (cfg->host.max_blocks != 1U || cfg->host.bus_width != 1U ||
        !nx_io_dispatch_span((const void*)cfg->primary_sram.begin,
                             cfg->primary_sram.size, BURST_ALIGNMENT))
        return NX_ERROR_INVALID;
    if (!dma_domain())
        return NX_ERROR_STATE;
    if (!dma_lane_idle())
        return NX_ERROR_BUSY;
    s->config = cfg;
    return nx_gd32_sdio_prepare(&s->host, &cfg->host);
}
nx_result_t nx_gd32_sdio_dma_close(nx_gd32_sdio_dma_t* s) {
    if (!s)
        return NX_ERROR_INVALID;
    if (!nx_gd32_sdio_task_context())
        return NX_ERROR_CONTEXT;
    if (s->active)
        return NX_ERROR_BUSY;
    if (!s->config)
        return NX_SUCCESS;
    if (s->history_lost)
        return NX_ERROR_IO;
    nx_result_t r = nx_gd32_sdio_close(&s->host);
    if (r == NX_SUCCESS) {
        s->effects = 0U;
        s->config = NULL;
    }
    return r;
}
const nx_block_ops_t nx_gd32_sdio_dma_block_ops = {.geometry = geometry,
                                                   .state = state,
                                                   .activate = activate,
                                                   .sync = sync,
                                                   .stop = stop,
                                                   .media_removed = removed};
const nx_block_async_ops_t nx_gd32_sdio_dma_ops = {.submit = submit,
                                                   .cancel = cancel,
                                                   .service = service,
                                                   .media_removed = removed};
