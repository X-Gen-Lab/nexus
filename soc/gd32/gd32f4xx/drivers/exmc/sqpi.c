/**
 * \file sqpi.c
 * \brief EXMC bank zero region zero and AP Memory APS6404L-3SQR-SN
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "sqpi.h"
#include "../../system/pll240.h"
#include "exmc_pads.h"
#include "exmc_window.h"
#include "gd32f4xx_exmc.h"
#include "gd32f4xx_syscfg.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"

#define BASE          UINT32_C(0x60000000)
#define BYTES         UINT32_C(0x800000)
#define CONTROL_RESET UINT32_C(0x30da)
#define TIMING_RESET  UINT32_C(0x0fffffff)
#define SERIAL_RESET  UINT32_C(0x18010000)
#define CONTROL                                                                \
    ((1U << 7U) | EXMC_MEMORY_TYPE_PSRAM | EXMC_SNCTL_WEN |                    \
     EXMC_SNCTL_SBRSTEN | EXMC_SNCTL_SYNCWR)
#define BANK      (CONTROL | EXMC_SNCTL_NRBKEN)
#define TIMING    (7U << 20U)
#define READ_CMD  (EXMC_SQPIPSRAM_READ_MODE_SQPI | (6U << 16U) | 0xebU)
#define WRITE_CMD (EXMC_SQPIPSRAM_WRITE_MODE_SQPI | 0x38U)
#define ID_CMD    (EXMC_SQPIPSRAM_READ_MODE_SPI | 0x9fU)
#define PINS                                                                   \
    (GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_3 | GPIO_PIN_7 | GPIO_PIN_14 |         \
     GPIO_PIN_15)
#define POLL_LIMIT 131072U
static const uint32_t ports[] = {GPIOD};
static const uint16_t masks[] = {PINS};

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool clocks(void) {
    return nx_gd32_system_ready() && nx_gd32_pll240_ready() &&
           (RCU_AHB1EN & RCU_AHB1EN_PDEN) && !(RCU_AHB1RST & RCU_AHB1RST_PDRST);
}
static bool accessible(void) {
    return clocks() && !(MPU->CTRL & MPU_CTRL_ENABLE_Msk) &&
           (RCU_AHB3EN & RCU_AHB3EN_EXMCEN) &&
           !(RCU_AHB3RST & RCU_AHB3RST_EXMCRST) &&
           (RCU_APB2EN & RCU_APB2EN_SYSCFGEN) &&
           !(RCU_APB2RST & RCU_APB2RST_SYSCFGRST) &&
           !(SYSCFG_CFG0 & SYSCFG_CFG0_EXMC_SWP);
}
static bool exclusive(void) {
    return !((EXMC_SNCTL1 | EXMC_SNCTL2 | EXMC_SNCTL3) & EXMC_SNCTL_NRBKEN) &&
           !((EXMC_NPCTL1 | EXMC_NPCTL2 | EXMC_NPCTL3) & EXMC_NPCTL_NDBKEN) &&
           !((EXMC_SDCTL0 | EXMC_SDCTL1) & EXMC_SDCTL_SDCLK) && !EXMC_SDARI &&
           !EXMC_SDSTAT;
}
static bool pads_live(void) {
    uint32_t modes = fields(PINS, 2, 0);
    return (GPIO_CTL(GPIOD) & modes) == (UINT32_C(0xaaaaaaaa) & modes) &&
           !(GPIO_OMODE(GPIOD) & PINS) && !(GPIO_PUD(GPIOD) & modes) &&
           (GPIO_OSPD(GPIOD) & modes) == (UINT32_C(0xaaaaaaaa) & modes) &&
           !((GPIO_AFSEL0(GPIOD) ^ UINT32_C(0xcccccccc)) &
             fields(PINS, 4, 0)) &&
           !((GPIO_AFSEL1(GPIOD) ^ UINT32_C(0xcccccccc)) & fields(PINS, 4, 1));
}
static bool owned(void) {
    return accessible() && exclusive() && EXMC_SNCTL0 == BANK &&
           EXMC_SNTCFG0 == TIMING && pads_live() && accessible();
}
static bool ready(void) {
    return owned() &&
           EXMC_SINIT == (SERIAL_RESET | EXMC_SQPIPSRAM_ID_LENGTH_32B) &&
           EXMC_SRCMD == READ_CMD && EXMC_SWCMD == WRITE_CMD && accessible();
}
static bool valid(const nx_gd_sqpi_config_t* c) {
    if (!c || !c->pins || c->pin_count != 6U || c->address != BASE ||
        c->bytes != BYTES || c->clock_divisor != 8U)
        return false;
    uint32_t seen = 0;
    for (size_t i = 0; i < c->pin_count; ++i) {
        if (c->pins[i].registers != GPIOD || c->pins[i].pin >= 16)
            return false;
        seen |= 1U << c->pins[i].pin;
    }
    return seen == PINS;
}
static nx_result_t dwell(uint32_t us) {
    nx_time_us_t begin = nx_time_now_us();
    for (unsigned i = 0; i < POLL_LIMIT; ++i) {
        if (!accessible())
            return NX_ERROR_STATE;
        nx_time_us_t now = nx_time_now_us();
        if (now < begin)
            return NX_ERROR_STATE;
        /* One extra tick covers the unknown phase of the microsecond timer. */
        if (now - begin > us)
            return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}
static nx_result_t settled(volatile uint32_t* reg, uint32_t busy,
                           uint32_t plan) {
    for (unsigned i = 0; i < POLL_LIMIT; ++i) {
        if (!owned())
            return NX_ERROR_STATE;
        uint32_t value = *reg;
        if ((value & ~busy) != plan || !accessible())
            return NX_ERROR_STATE;
        if (!(value & busy))
            return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}
static nx_result_t command(nx_gd_sqpi_t* s, uint8_t op) {
    if (!owned() || (EXMC_SWCMD & EXMC_SWCMD_SC))
        return NX_ERROR_BUSY;
    nx_result_t gap = dwell(1U);
    if (gap != NX_SUCCESS || !owned())
        return gap == NX_SUCCESS ? NX_ERROR_STATE : gap;
    uint32_t plan = EXMC_SQPIPSRAM_WRITE_MODE_SPI | op;
    s->write_plan = plan;
    EXMC_SWCMD = plan;
    if (EXMC_SWCMD != plan || !owned())
        return NX_ERROR_IO;
    exmc_sqpipsram_write_cmd_send();
    nx_arch_dsb();
    return settled(&EXMC_SWCMD, EXMC_SWCMD_SC, plan);
}
static nx_result_t identify(nx_gd_sqpi_t* s, uint32_t length, uint32_t* id) {
    nx_result_t r = command(s, 0x66U);
    if (r == NX_SUCCESS)
        r = command(s, 0x99U);
    if (r == NX_SUCCESS)
        r = dwell(1U);
    if (r != NX_SUCCESS)
        return r;
    if (!owned() || (EXMC_SRCMD & EXMC_SRCMD_RDID))
        return NX_ERROR_BUSY;
    s->init_plan = SERIAL_RESET | length;
    s->read_plan = ID_CMD;
    EXMC_SINIT = s->init_plan;
    EXMC_SRCMD = s->read_plan;
    if (EXMC_SINIT != (SERIAL_RESET | length) || EXMC_SRCMD != ID_CMD ||
        !owned())
        return NX_ERROR_IO;
    exmc_sqpipsram_read_id_command_send();
    nx_arch_dsb();
    r = settled(&EXMC_SRCMD, EXMC_SRCMD_RDID, ID_CMD);
    if (r == NX_SUCCESS) {
        *id = exmc_sqpipsram_low_id_get();
        if (!owned())
            return NX_ERROR_STATE;
    }
    return r;
}
/* SIDL width is specified; the mapping of a serial byte stream into a
 * 32-bit ID is not. Establish its byte order with successively wider IDs.
 * Each 9F is the first device command following a fresh 66/99 reset. */
static nx_result_t match_device(nx_gd_sqpi_t* s) {
    uint32_t first = 0, pair = 0, full = 0;
    nx_result_t r = identify(s, EXMC_SQPIPSRAM_ID_LENGTH_8B, &first);
    if (r != NX_SUCCESS || (first & 255U) != 0x0dU)
        return r != NX_SUCCESS ? r : NX_ERROR_IO;
    r = identify(s, EXMC_SQPIPSRAM_ID_LENGTH_16B, &pair);
    if (r != NX_SUCCESS)
        return r;
    pair &= 0xffffU;
    if (pair != 0x0d5dU && pair != 0x5d0dU)
        return NX_ERROR_IO;
    r = identify(s, EXMC_SQPIPSRAM_ID_LENGTH_32B, &full);
    if (r != NX_SUCCESS)
        return r;
    if (pair == 0x0d5dU)
        return (full & UINT32_C(0xffffe000)) == UINT32_C(0x0d5d4000)
                   ? NX_SUCCESS
                   : NX_ERROR_IO;
    return (full & UINT32_C(0x00e0ffff)) == UINT32_C(0x00405d0d) ? NX_SUCCESS
                                                                 : NX_ERROR_IO;
}
nx_result_t nx_gd_sqpi_prepare(nx_gd_sqpi_t* s, const nx_gd_sqpi_config_t* c) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !valid(c))
        return NX_ERROR_INVALID;
    if (s->config || !clocks() || (MPU->CTRL & MPU_CTRL_ENABLE_Msk) ||
        (RCU_AHB3EN & RCU_AHB3EN_EXMCEN) ||
        (RCU_AHB3RST & RCU_AHB3RST_EXMCRST) ||
        (RCU_APB2RST & RCU_APB2RST_SYSCFGRST))
        return NX_ERROR_BUSY;
    s->config = c;
    s->syscfg = !(RCU_APB2EN & RCU_APB2EN_SYSCFGEN);
    if (s->syscfg)
        rcu_periph_clock_enable(RCU_SYSCFG);
    nx_arch_dsb();
    if (!(RCU_APB2EN & RCU_APB2EN_SYSCFGEN) ||
        (SYSCFG_CFG0 & SYSCFG_CFG0_EXMC_SWP))
        return NX_ERROR_STATE;
    s->exmc = true;
    rcu_periph_clock_enable(RCU_EXMC);
    nx_arch_dsb();
    if (!accessible() || !exclusive() || EXMC_SNCTL0 != CONTROL_RESET ||
        EXMC_SNTCFG0 != TIMING_RESET || EXMC_SINIT != SERIAL_RESET ||
        EXMC_SRCMD || EXMC_SWCMD)
        return NX_ERROR_BUSY;
    /* The fitted board holds CE# high and CLK/D0-D3 low throughout power ramp.
     */
    nx_result_t r = dwell(150U);
    if (r != NX_SUCCESS)
        return r;
    if (!exmc_claim_pads(&s->saved, &s->pads, ports, masks, 1U,
                         GPIO_OSPEED_50MHZ, NULL))
        return NX_ERROR_BUSY;
    s->init_plan = SERIAL_RESET;
    s->read_plan = s->write_plan = 0;
    s->retiring = true;
    s->programming = true;
    EXMC_SNCTL0 = CONTROL;
    EXMC_SNTCFG0 = TIMING;
    EXMC_SNCTL0 = BANK;
    nx_arch_dsb();
    if (!owned())
        return NX_ERROR_STATE;
    s->retiring = false;
    r = match_device(s);
    if (r != NX_SUCCESS)
        return r;
    s->read_plan = READ_CMD;
    s->write_plan = WRITE_CMD;
    EXMC_SRCMD = READ_CMD;
    EXMC_SWCMD = WRITE_CMD;
    nx_arch_dsb();
    if (!ready())
        return NX_ERROR_STATE;
    s->live = true;
    return NX_SUCCESS;
}
/* During a retry only fields already being restored may equal their reset
 * values. A foreign command or bank plan must stay untouched. */
static bool attributable(const nx_gd_sqpi_t* s) {
    if (!accessible() || !exclusive())
        return false;
    uint32_t ctl = EXMC_SNCTL0, timing = EXMC_SNTCFG0, init = EXMC_SINIT,
             rd = EXMC_SRCMD, wr = EXMC_SWCMD;
    return (ctl == BANK ||
            (s->retiring && (ctl == CONTROL || ctl == CONTROL_RESET))) &&
           (timing == TIMING || (s->retiring && timing == TIMING_RESET)) &&
           (init == s->init_plan || (s->retiring && init == SERIAL_RESET)) &&
           (rd == s->read_plan || (s->retiring && rd == 0U)) &&
           (wr == s->write_plan || (s->retiring && wr == 0U)) && accessible();
}
nx_result_t nx_gd_sqpi_stop(nx_gd_sqpi_t* s) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    if (!s->config)
        return NX_SUCCESS;
    if (s->loan)
        return NX_ERROR_BUSY;
    s->live = false;
    if (s->programming) {
        if (!attributable(s))
            return NX_ERROR_BUSY;
        nx_arch_dsb();
        if (!attributable(s))
            return NX_ERROR_BUSY;
        s->retiring = true;
        EXMC_SNCTL0 &= ~(uint32_t)EXMC_SNCTL_NRBKEN;
        nx_arch_dsb();
        if (!accessible() || (EXMC_SNCTL0 & EXMC_SNCTL_NRBKEN))
            return NX_ERROR_BUSY;
        EXMC_SRCMD = 0;
        EXMC_SWCMD = 0;
        EXMC_SINIT = SERIAL_RESET;
        EXMC_SNTCFG0 = TIMING_RESET;
        EXMC_SNCTL0 = CONTROL_RESET;
        nx_arch_dsb();
        if (!accessible() || EXMC_SNCTL0 != CONTROL_RESET ||
            EXMC_SNTCFG0 != TIMING_RESET || EXMC_SINIT != SERIAL_RESET ||
            EXMC_SRCMD || EXMC_SWCMD || !accessible())
            return NX_ERROR_BUSY;
        s->programming = false;
    }
    if (s->pads) {
        if (!clocks() || !exmc_restore_pads(&s->saved, ports, masks, 1U) ||
            !clocks())
            return NX_ERROR_BUSY;
        s->pads = false;
    }
    if (s->exmc) {
        if (!accessible() || !exclusive() || (EXMC_SNCTL0 & EXMC_SNCTL_NRBKEN))
            return NX_ERROR_BUSY;
        rcu_periph_clock_disable(RCU_EXMC);
        nx_arch_dsb();
        if (RCU_AHB3EN & RCU_AHB3EN_EXMCEN)
            return NX_ERROR_BUSY;
        s->exmc = false;
    }
    if (s->syscfg) {
        if (RCU_APB2RST & RCU_APB2RST_SYSCFGRST)
            return NX_ERROR_BUSY;
        rcu_periph_clock_disable(RCU_SYSCFG);
        nx_arch_dsb();
        if (RCU_APB2EN & RCU_APB2EN_SYSCFGEN)
            return NX_ERROR_BUSY;
        s->syscfg = false;
    }
    s->config = NULL;
    return NX_SUCCESS;
}
static nx_external_bus_state_t state(const void* ctx) {
    const nx_gd_sqpi_t* s = ctx;
    if (!s)
        return NX_EXTERNAL_BUS_UNAVAILABLE;
    if (s->live && ready())
        return NX_EXTERNAL_BUS_PREPARED;
    return s->config ? NX_EXTERNAL_BUS_CLEANUP_PENDING
                     : NX_EXTERNAL_BUS_STOPPED;
}
static bool storage(const nx_gd_sqpi_t* s, const void* p, size_t n,
                    size_t alignment) {
    return s && exmc_storage(
                    p, n, alignment, s, sizeof(*s), s->config,
                    sizeof(*s->config), s->config ? s->config->pins : NULL,
                    s->config ? s->config->pin_count * sizeof(*s->config->pins)
                              : 0U);
}
static nx_result_t acquire(void* ctx, nx_memory_window_lease_t* loan) {
    nx_gd_sqpi_t* s = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!storage(s, loan, sizeof(*loan), _Alignof(nx_memory_window_lease_t)))
        return NX_ERROR_INVALID;
    if (!s->live || !ready() || s->epoch == UINT64_MAX)
        return NX_ERROR_STATE;
    return exmc_borrow(s, &s->loan, &s->epoch, BASE, BYTES, loan);
}
static nx_result_t release(void* ctx, nx_memory_window_lease_t* loan,
                           uint64_t epoch) {
    nx_gd_sqpi_t* s = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->live || !ready())
        return NX_ERROR_STATE;
    return exmc_return_checked(s, &s->loan, s->live, s->epoch, BASE, BYTES,
                               loan, epoch, ready);
}
static nx_result_t geometry(const void* ctx, nx_memory_window_geometry_t* out) {
    const nx_gd_sqpi_t* s = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!storage(s, out, sizeof(*out), _Alignof(nx_memory_window_geometry_t)) ||
        (s->loan &&
         nx_io_dispatch_overlap(out, sizeof(*out), s->loan, sizeof(*s->loan))))
        return NX_ERROR_INVALID;
    if (!s->live || !ready())
        return NX_ERROR_STATE;
    *out = (nx_memory_window_geometry_t){BASE, BYTES, false};
    return NX_SUCCESS;
}
static nx_result_t stop(void* ctx) {
    return nx_gd_sqpi_stop(ctx);
}
const nx_external_bus_ops_t nx_gd_sqpi_ops = {state, stop};
const nx_memory_window_ops_t nx_gd_sqpi_window_ops = {acquire, release,
                                                      geometry};
