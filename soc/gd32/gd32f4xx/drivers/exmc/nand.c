/**
 * \file            nand.c
 * \brief           Read-only x8 NAND with RY/BY observation and per-step EXMC
 * ECC \author          Nexus Team \version         1.0.0 \date 2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nand.h"
#include "dispatch_checks.h"
#include "exmc_pads.h"
#include "gd32f4xx_exmc.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_syscfg.h"
#include "nexus/arch/arch.h"

#define BANK   EXMC_BANK1_NAND
#define ORIGIN UINT32_C(0x70000000)
#define GATES  (RCU_AHB1EN_PDEN | RCU_AHB1EN_PEEN | RCU_AHB1EN_PGEN)
#define CONTROL                                                                \
    (EXMC_NPCTL_NDBKEN | EXMC_NPCTL_NDTP | EXMC_ECC_SIZE_512BYTES |            \
     EXMC_ALE_RE_DELAY_3_HCLK | EXMC_CLE_RE_DELAY_3_HCLK)
#define TIMING UINT32_C(0x01010301)
#define FIFO   EXMC_NPINTEN_FFEPT
#define EVENTS (EXMC_NPINTEN_INTREN | EXMC_NPINTEN_INTHEN | EXMC_NPINTEN_INTFEN)
enum { WAIT_DEVICE, WAIT_ACCESS, DATA, CODE };
static const uint16_t masks[] = {0xd8b3, 0x0780, 0x0040};
static const uint32_t ports[] = {GPIOD, GPIOE, GPIOG};
static const uint8_t signature[] = {0xef, 0xf1, 0x00, 0x95, 0x00};
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool run_clock(void) {
    return nx_gd32_system_ready() &&
           (RCU_CFG0 & (RCU_CFG0_SCS | RCU_CFG0_SCSS | RCU_CFG0_AHBPSC)) == 0U;
}
static bool clocks(void) {
    return run_clock() && (RCU_AHB1EN & GATES) == GATES &&
           !(RCU_AHB1RST & GATES) && (RCU_AHB3EN & RCU_AHB3EN_EXMCEN) &&
           !(RCU_AHB3RST & RCU_AHB3RST_EXMCRST) &&
           (RCU_APB2EN & RCU_APB2EN_SYSCFGEN) &&
           !(RCU_APB2RST & RCU_APB2RST_SYSCFGRST) &&
           !(SYSCFG_CFG0 & SYSCFG_CFG0_EXMC_SWP) &&
           !(MPU->CTRL & MPU_CTRL_ENABLE_Msk);
}
static bool peers_idle(void) {
    return !((EXMC_SNCTL0 | EXMC_SNCTL1 | EXMC_SNCTL2 | EXMC_SNCTL3) &
             EXMC_SNCTL_NRBKEN) &&
           !((EXMC_NPCTL2 | EXMC_NPCTL3) & EXMC_NPCTL_NDBKEN) &&
           !((EXMC_SDCTL0 | EXMC_SDCTL1) & EXMC_SDCTL_SDCLK) && !EXMC_SDARI &&
           !EXMC_SDSTAT;
}
static bool bank(const nx_gd_nand_t* s) {
    return clocks() && peers_idle() &&
           EXMC_NPCTL1 == (CONTROL | (s->ecc ? EXMC_NPCTL_ECCEN : 0U)) &&
           EXMC_NPCTCFG1 == TIMING && EXMC_NPATCFG1 == TIMING &&
           !(EXMC_NPINTEN1 & EVENTS) &&
           exmc_pads_live(ports, masks, 3U, GPIO_OSPEED_25MHZ);
}
static bool ready(void) {
    return (GPIO_ISTAT(GPIOG) & GPIO_PIN_6) != 0U;
}
static bool valid(const nx_gd_nand_config_t* c) {
    if (!c || c->address != ORIGIN || c->pin_count != 14U || !c->pins)
        return false;
    const nx_nand_geometry_t* g = &c->geometry;
    if (g->width != 8 || g->ecc_bytes != 512 || g->page_bytes != 2048 ||
        g->oob_bytes != 64 || g->pages_per_block != 64 || g->blocks != 1024 ||
        g->column_cycles != 2 || g->row_cycles != 2)
        return false;
    uint16_t seen[3] = {0};
    for (size_t i = 0; i < c->pin_count; ++i) {
        unsigned n = 0;
        while (n < 3U && c->pins[i].registers != ports[n])
            ++n;
        if (n == 3U || c->pins[i].pin >= 16U)
            return false;
        seen[n] |= (uint16_t)(1U << c->pins[i].pin);
    }
    return seen[0] == masks[0] && seen[1] == masks[1] && seen[2] == masks[2];
}
#ifndef NX_GD_NAND_READ8
#define NX_GD_NAND_READ8(a)     (*(volatile const uint8_t*)(uintptr_t)(a))
#define NX_GD_NAND_WRITE8(a, v) (*(volatile uint8_t*)(uintptr_t)(a) = (v))
#endif
static void command(uint8_t value) {
    NX_GD_NAND_WRITE8(ORIGIN + 0x10000U, value);
    nx_arch_dsb();
}
static void address(uint8_t value) {
    NX_GD_NAND_WRITE8(ORIGIN + 0x20000U, value);
    nx_arch_dsb();
}
static uint8_t read_byte(void) {
    return NX_GD_NAND_READ8(ORIGIN);
}
static nx_result_t power_dwell(void) {
    nx_time_us_t start = nx_time_now_us();
    for (unsigned i = 0; i < 200000U; ++i) {
        nx_time_us_t now = nx_time_now_us();
        if (now < start || now == NX_DEADLINE_NEVER || !clocks())
            return NX_ERROR_STATE;
        if (now - start >= 1001U)
            return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}
static void read_id(uint8_t* out, size_t count) {
    command(0x90);
    address(0);
    for (size_t i = 0; i < count; ++i)
        out[i] = read_byte();
    nx_arch_dsb();
}
nx_result_t nx_gd_nand_open(nx_gd_nand_t* s, const nx_gd_nand_config_t* c) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !valid(c))
        return NX_ERROR_INVALID;
    if (s->config || !run_clock() || (MPU->CTRL & MPU_CTRL_ENABLE_Msk) ||
        (RCU_AHB1EN & GATES) != GATES || (RCU_AHB1RST & GATES) ||
        (RCU_AHB3EN & RCU_AHB3EN_EXMCEN) ||
        (RCU_AHB3RST & RCU_AHB3RST_EXMCRST) ||
        (RCU_APB2RST & RCU_APB2RST_SYSCFGRST))
        return NX_ERROR_BUSY;
    s->config = c;
    if (!(RCU_APB2EN & RCU_APB2EN_SYSCFGEN)) {
        s->syscfg = true;
        rcu_periph_clock_enable(RCU_SYSCFG);
        nx_arch_dsb();
    }
    if (!(RCU_APB2EN & RCU_APB2EN_SYSCFGEN) ||
        (SYSCFG_CFG0 & SYSCFG_CFG0_EXMC_SWP))
        return NX_ERROR_BUSY;
    s->exmc = true;
    rcu_periph_clock_enable(RCU_EXMC);
    nx_arch_dsb();
    if (!clocks())
        return NX_ERROR_IO;
    if (!peers_idle() || EXMC_NPCTL1 != EXMC_NPCTL_NDTP ||
        EXMC_NPCTCFG1 != UINT32_MAX || EXMC_NPATCFG1 != UINT32_MAX ||
        (EXMC_NPINTEN1 & EVENTS) || !(EXMC_NPINTEN1 & FIFO))
        return NX_ERROR_BUSY;
    /* Distinguish a rejected cold probe from a claimed shared bus. */
    s->exclusive = true;
    if (!exmc_claim_pads(s->saved, &s->pads, ports, masks, 3, GPIO_OSPEED_25MHZ,
                         NULL))
        return s->pads ? NX_ERROR_IO : NX_ERROR_BUSY;
    /* SPL translates setup/wait and common Hi-Z counts differently from
     * attribute Hi-Z. */
    exmc_nand_pccard_timing_parameter_struct common = {
        .setuptime = 2, .waittime = 4, .holdtime = 1, .databus_hiztime = 2};
    exmc_nand_pccard_timing_parameter_struct attribute = common;
    attribute.databus_hiztime = 1;
    exmc_nand_parameter_struct init = {.nand_bank = BANK,
                                       .databus_width =
                                           EXMC_NAND_DATABUS_WIDTH_8B,
                                       .ecc_size = EXMC_ECC_SIZE_512BYTES,
                                       .ctr_latency = EXMC_CLE_RE_DELAY_3_HCLK,
                                       .atr_latency = EXMC_ALE_RE_DELAY_3_HCLK,
                                       .common_space_timing = &common,
                                       .attribute_space_timing = &attribute};
    s->saved_edges = EXMC_NPINTEN1 & (EXMC_NPINTEN_INTRS | EXMC_NPINTEN_INTFS);
    s->programmed = true;
    exmc_nand_init(&init);
    exmc_nand_enable(BANK);
    nx_arch_dsb();
    if (!bank(s))
        return NX_ERROR_IO;
    nx_result_t r = power_dwell();
    if (r != NX_SUCCESS)
        return r;
    if (!ready())
        return NX_ERROR_BUSY;
    uint8_t id[sizeof(signature)];
    read_id(id, sizeof(id));
    for (size_t i = 0; i < sizeof(id); ++i)
        if (id[i] != signature[i])
            return NX_ERROR_IO;
    command(0x70);
    uint8_t status = read_byte();
    if ((status & 0xc0U) != 0x40U)
        return NX_ERROR_PERMISSION;
    s->live = true;
    return NX_SUCCESS;
}
static bool owned_storage(const nx_gd_nand_t* s, const void* p, size_t n,
                          size_t align) {
    if (!n || !nx_io_dispatch_span(p, n, align))
        return false;
    uintptr_t first = (uintptr_t)p, last = first + n;
    bool internal = (first >= 0x20000000U && last <= 0x20070000U) ||
                    (first >= 0x10000000U && last <= 0x10010000U);
    return internal && !nx_io_dispatch_overlap(p, n, s, sizeof(*s)) &&
           !nx_io_dispatch_overlap(p, n, s->config, sizeof(*s->config)) &&
           !nx_io_dispatch_overlap(p, n, s->config->pins,
                                   s->config->pin_count *
                                       sizeof(*s->config->pins));
}
static nx_result_t idle(nx_gd_nand_t* s) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->live || s->closing || !bank(s))
        return NX_ERROR_STATE;
    return s->request || !ready() ? NX_ERROR_BUSY : NX_SUCCESS;
}
static const nx_nand_geometry_t* geometry(const void* p) {
    const nx_gd_nand_t* s = p;
    return task() && s && s->live && !s->closing ? &s->config->geometry : NULL;
}
static nx_result_t id(void* p, uint8_t* out, size_t n) {
    nx_gd_nand_t* s = p;
    nx_result_t r = idle(s);
    if (r != NX_SUCCESS)
        return r;
    if (n > sizeof(signature))
        return NX_ERROR_UNSUPPORTED;
    if (!owned_storage(s, out, n, 1))
        return NX_ERROR_INVALID;
    uint8_t receipt[sizeof(signature)];
    read_id(receipt, n);
    if (!bank(s) || !ready())
        return NX_ERROR_IO;
    for (size_t i = 0; i < n; ++i)
        out[i] = receipt[i];
    return NX_SUCCESS;
}
static nx_result_t status(void* p, nx_nand_status_t* out) {
    nx_gd_nand_t* s = p;
    nx_result_t r = idle(s);
    if (r != NX_SUCCESS)
        return r;
    if (!owned_storage(s, out, sizeof(*out), _Alignof(nx_nand_status_t)))
        return NX_ERROR_INVALID;
    command(0x70);
    uint8_t value = read_byte();
    if (!bank(s))
        return NX_ERROR_IO;
    *out = (nx_nand_status_t){(value & 0x40U) != 0, (value & 1U) != 0,
                              (value & 0x80U) == 0};
    return NX_SUCCESS;
}
static nx_result_t format(const void* p, nx_nand_ecc_format_t* out) {
    nx_gd_nand_t* s = (nx_gd_nand_t*)p;
    nx_result_t r = idle(s);
    if (r != NX_SUCCESS)
        return r;
    if (!owned_storage(s, out, sizeof(*out), _Alignof(nx_nand_ecc_format_t)))
        return NX_ERROR_INVALID;
    *out = (nx_nand_ecc_format_t){NX_NAND_ECC_GD32_EXMC_RAW32, 512, 4};
    return NX_SUCCESS;
}
static bool separate(const nx_nand_request_t* q, const void* p, size_t n) {
    return !nx_io_dispatch_overlap(p, n, q, sizeof(*q));
}
static bool buffers(const nx_gd_nand_t* s, const nx_nand_request_t* q) {
    if (q->page >= 65536U)
        return false;
    bool page = q->operation == NX_NAND_READ_PAGE;
    if (page && (q->bytes != 2048 || !owned_storage(s, q->data, q->bytes, 1) ||
                 !separate(q, q->data, q->bytes)))
        return false;
    if (!page && (q->data || q->bytes || !q->oob))
        return false;
    if (q->oob || q->oob_bytes) {
        if (q->oob_bytes != 64 || !owned_storage(s, q->oob, 64, 1) ||
            !separate(q, q->oob, 64) ||
            (page && nx_io_dispatch_overlap(q->oob, 64, q->data, q->bytes)))
            return false;
    }
    if (q->ecc || q->ecc_count)
        return page && q->ecc_count == 4 &&
               owned_storage(s, q->ecc, 16, _Alignof(uint32_t)) &&
               separate(q, q->ecc, 16) &&
               !nx_io_dispatch_overlap(q->ecc, 16, q->data, q->bytes) &&
               !(q->oob && nx_io_dispatch_overlap(q->ecc, 16, q->oob, 64));
    return true;
}
static nx_result_t submit(void* p, nx_nand_request_t* q) {
    nx_gd_nand_t* s = p;
    nx_result_t r = idle(s);
    if (r != NX_SUCCESS)
        return r;
    if (!owned_storage(s, q, sizeof(*q), _Alignof(nx_nand_request_t)))
        return NX_ERROR_INVALID;
    if (q->operation != NX_NAND_READ_PAGE && q->operation != NX_NAND_READ_OOB)
        return NX_ERROR_UNSUPPORTED;
    if (!buffers(s, q) || q->base.deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    nx_time_us_t now = nx_time_now_us();
    if (nx_deadline_expired(q->base.deadline, now))
        return NX_ERROR_TIMEOUT;
    r = nx_request_admit(&q->base, NX_REQUEST_ACTIVE);
    if (r != NX_SUCCESS)
        return r;
    s->request = q;
    s->offset = 0;
    s->reason = NX_SUCCESS;
    s->phase = WAIT_DEVICE;
    s->drain_at = 0;
    uint16_t col = q->operation == NX_NAND_READ_PAGE ? 0 : 2048;
    command(0);
    address((uint8_t)col);
    address((uint8_t)(col >> 8));
    address((uint8_t)q->page);
    address((uint8_t)(q->page >> 8));
    command(0x30);
    s->confirmed = s->last = nx_time_now_us();
    return NX_SUCCESS;
}
static void fault(nx_gd_nand_t* s, nx_result_t reason,
                  nx_request_state_t state) {
    if (s->reason == NX_SUCCESS) {
        s->reason = reason;
        s->drain_at = s->last;
    }
    (void)nx_request_transition(&s->request->base, state);
}
static nx_result_t ecc(nx_gd_nand_t* s, bool enable) {
    exmc_nand_ecc_config(BANK, enable ? ENABLE : DISABLE);
    nx_arch_dsb();
    if (((EXMC_NPCTL1 & EXMC_NPCTL_ECCEN) != 0) != enable)
        return NX_ERROR_IO;
    s->ecc = enable;
    return NX_SUCCESS;
}
static nx_result_t service(void* p) {
    nx_gd_nand_t* s = p;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->live)
        return NX_ERROR_STATE;
    nx_nand_request_t* q = s->request;
    if (!q)
        return NX_SUCCESS;
    if (!bank(s)) {
        fault(s, NX_ERROR_IO, NX_REQUEST_QUARANTINED);
        return NX_ERROR_IO;
    }
    nx_time_us_t now = nx_time_now_us();
    if (now < s->last || now == NX_DEADLINE_NEVER) {
        fault(s, NX_ERROR_STATE, NX_REQUEST_QUARANTINED);
        return NX_ERROR_STATE;
    }
    s->last = now;
    if (nx_deadline_expired(q->base.deadline, now))
        fault(s, NX_ERROR_TIMEOUT, NX_REQUEST_DRAINING);
    /* Observe the RY/BY open drain after the 100 ns tWB maximum. An AHB load
     * cannot be stretched by RY/BY because hardware WAIT stays disabled. */
    if (now - s->confirmed < 2U)
        return NX_ERROR_BUSY;
    if (!ready() || !(EXMC_NPINTEN1 & FIFO)) {
        if (s->reason != NX_SUCCESS && now - s->drain_at >= 1000U) {
            fault(s, s->reason, NX_REQUEST_QUARANTINED);
            return s->reason;
        }
        return NX_ERROR_BUSY;
    }
    if (s->phase == WAIT_DEVICE) {
        s->phase = WAIT_ACCESS;
        s->confirmed = now;
        return NX_ERROR_BUSY;
    }
    if (s->phase == WAIT_ACCESS)
        s->phase = DATA;
    if (s->reason == NX_SUCCESS && s->phase == CODE) {
        q->ecc[s->offset / 512U - 1U] = exmc_ecc_get(BANK);
        if (ecc(s, false) != NX_SUCCESS) {
            fault(s, NX_ERROR_IO, NX_REQUEST_QUARANTINED);
            return NX_ERROR_IO;
        }
        s->phase = DATA;
    }
    size_t total = q->bytes + q->oob_bytes;
    if (s->reason == NX_SUCCESS && s->offset < total) {
        bool main = s->offset < q->bytes;
        if (main && q->ecc && s->offset % 512U == 0 &&
            ecc(s, true) != NX_SUCCESS) {
            fault(s, NX_ERROR_IO, NX_REQUEST_QUARANTINED);
            return NX_ERROR_IO;
        }
        uint8_t* out = main ? (uint8_t*)q->data + s->offset
                            : (uint8_t*)q->oob + (s->offset - q->bytes);
        size_t n = total - s->offset;
        if (n > 64U)
            n = 64U;
        for (size_t i = 0; i < n; ++i)
            out[i] = read_byte();
        nx_arch_dsb();
        s->offset += n;
        if (main && q->ecc && s->offset % 512U == 0)
            s->phase = CODE;
        return NX_ERROR_BUSY;
    }
    if (s->ecc && ecc(s, false) != NX_SUCCESS) {
        fault(s, NX_ERROR_IO, NX_REQUEST_QUARANTINED);
        return NX_ERROR_IO;
    }
    nx_arch_dsb();
    nx_result_t reason = s->reason;
    s->request = NULL;
    nx_request_settle(&q->base, reason, reason == NX_SUCCESS ? total : 0);
    return NX_SUCCESS;
}
static nx_result_t cancel(void* p, nx_nand_request_t* q) {
    nx_gd_nand_t* s = p;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!q || !s || s->request != q)
        return NX_ERROR_STATE;
    fault(s, NX_ERROR_CANCELLED, NX_REQUEST_DRAINING);
    return NX_SUCCESS;
}
nx_result_t nx_gd_nand_close(nx_gd_nand_t* s) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    if (!s->config)
        return NX_SUCCESS;
    s->closing = true;
    if (s->request) {
        (void)cancel(s, s->request);
        nx_result_t r = service(s);
        if (r != NX_SUCCESS)
            return r;
    }
    if (s->programmed) {
        if (!clocks() || !peers_idle() || !(EXMC_NPINTEN1 & FIFO))
            return NX_ERROR_BUSY;
        exmc_nand_disable(BANK);
        nx_arch_dsb();
        if (EXMC_NPCTL1 & EXMC_NPCTL_NDBKEN)
            return NX_ERROR_IO;
        EXMC_NPCTL1 = EXMC_NPCTL_NDTP;
        EXMC_NPCTCFG1 = UINT32_MAX;
        EXMC_NPATCFG1 = UINT32_MAX;
        nx_arch_dsb();
        if (EXMC_NPCTL1 != EXMC_NPCTL_NDTP || EXMC_NPCTCFG1 != UINT32_MAX ||
            EXMC_NPATCFG1 != UINT32_MAX)
            return NX_ERROR_IO;
        uint32_t edges =
            (EXMC_NPINTEN_INTRS | EXMC_NPINTEN_INTFS) & ~s->saved_edges;
        exmc_flag_clear(BANK, edges);
        nx_arch_dsb();
        if (EXMC_NPINTEN1 & edges)
            return NX_ERROR_IO;
        s->programmed = false;
    }
    if (s->pads) {
        if ((RCU_AHB1EN & GATES) != GATES ||
            !exmc_restore_pads(s->saved, ports, masks, 3))
            return NX_ERROR_IO;
        s->pads = false;
    }
    if (s->exmc) {
        if (s->exclusive &&
            (!clocks() || !peers_idle() || (EXMC_NPCTL1 & EXMC_NPCTL_NDBKEN)))
            return NX_ERROR_BUSY;
        rcu_periph_clock_disable(RCU_EXMC);
        nx_arch_dsb();
        if (RCU_AHB3EN & RCU_AHB3EN_EXMCEN)
            return NX_ERROR_IO;
        s->exmc = false;
    }
    if (s->syscfg) {
        rcu_periph_clock_disable(RCU_SYSCFG);
        nx_arch_dsb();
        if (RCU_APB2EN & RCU_APB2EN_SYSCFGEN)
            return NX_ERROR_IO;
        s->syscfg = false;
    }
    *s = (nx_gd_nand_t){0};
    return NX_SUCCESS;
}
static nx_external_bus_state_t state(const void* p) {
    const nx_gd_nand_t* s = p;
    if (!s || !s->config)
        return NX_EXTERNAL_BUS_STOPPED;
    return s->live && !s->closing && bank(s) ? NX_EXTERNAL_BUS_PREPARED
                                             : NX_EXTERNAL_BUS_CLEANUP_PENDING;
}
static nx_result_t close(void* s) {
    return nx_gd_nand_close(s);
}
const nx_nand_ops_t nx_gd_nand_ops = {geometry, id,      status, submit,
                                      cancel,   service, close,  format};
const nx_external_bus_ops_t nx_gd_nand_bus_ops = {state, close};
