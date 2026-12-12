/**
 * \file            sdram.c
 * \brief           GD32F470 EXMC device 0 and Winbond W9825G6KH-6I
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "sdram.h"
#include "../../system/pll240.h"
#include "exmc_pads.h"
#include "exmc_window.h"
#include "gd32f4xx_exmc.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_syscfg.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"

#define SDRAM_ADDRESS UINT32_C(0xc0000000)
#define SDRAM_BYTES   UINT32_C(33554432)
#define BANKS                                                                  \
    (RCU_AHB1EN_PCEN | RCU_AHB1EN_PDEN | RCU_AHB1EN_PEEN | RCU_AHB1EN_PFEN |   \
     RCU_AHB1EN_PGEN)
#define DQM           (GPIO_PIN_0 | GPIO_PIN_1)
#define CONTROL_RESET UINT32_C(0x2d0)
#define TIMING_RESET  UINT32_C(0x0fffffff)
#define CONTROL                                                                \
    (EXMC_SDCLK_PERIODS_3_HCLK | EXMC_PIPELINE_DELAY_1_HCLK |                  \
     EXMC_CAS_LATENCY_3_SDCLK | EXMC_SDRAM_4_INTER_BANK |                      \
     EXMC_SDRAM_DATABUS_WIDTH_16B | EXMC_SDRAM_ROW_ADDRESS_13 |                \
     EXMC_SDRAM_COW_ADDRESS_9)
/* 80 MHz SDCLK, 64 ms/8192 rows. UM 25.4.3 subtracts 20 SDCLKs. */
#define REFRESH_COUNT 605U
#define TIMING        UINT32_C(0x01115351)
#define POLL_LIMIT    65536U
enum {
    COLD,
    CONFIGURED,
    CLOCK_SENT,
    DWELL,
    NORMAL_SENT,
    PRECHARGE_SENT,
    REFRESH_SENT,
    MODE_SENT,
    READY,
    SELF_SENT,
    QUIESCENT
};
static const uint32_t ports[] = {GPIOC, GPIOD, GPIOE, GPIOF, GPIOG};
static const uint16_t masks[] = {0x000d, 0xc703, 0xff83, 0xf83f, 0x8137};
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool valid_config(const nx_gd_sdram_config_t* c) {
    if (!c || !c->pins || c->pin_count != 39U || c->address != SDRAM_ADDRESS ||
        c->bytes != SDRAM_BYTES)
        return false;
    uint32_t seen[5] = {0};
    for (size_t n = 0; n < c->pin_count; ++n) {
        const nx_gd_exmc_pin_t* pin = &c->pins[n];
        if (pin->registers < GPIOC || pin->registers > GPIOG || pin->pin >= 16U)
            return false;
        unsigned g = (pin->registers - GPIOC) / (GPIOD - GPIOC);
        if (ports[g] != pin->registers)
            return false;
        seen[g] |= 1U << pin->pin;
    }
    for (unsigned i = 0; i < 5U; ++i)
        if (seen[i] != masks[i])
            return false;
    return true;
}
static bool clocks(void) {
    return nx_gd32_system_ready() && nx_gd32_pll240_ready() &&
           (RCU_AHB1EN & BANKS) == BANKS && !(RCU_AHB1RST & BANKS);
}
static bool accessible(void) {
    return clocks() && (RCU_AHB3EN & RCU_AHB3EN_EXMCEN) &&
           !(RCU_AHB3RST & RCU_AHB3RST_EXMCRST) &&
           (RCU_APB2EN & RCU_APB2EN_SYSCFGEN) &&
           !(RCU_APB2RST & RCU_APB2RST_SYSCFGRST) &&
           !(SYSCFG_CFG0 & SYSCFG_CFG0_EXMC_SWP) &&
           !(MPU->CTRL & MPU_CTRL_ENABLE_Msk);
}
static bool exclusive(void) {
    return !((EXMC_SNCTL0 | EXMC_SNCTL1 | EXMC_SNCTL2 | EXMC_SNCTL3) &
             EXMC_SNCTL_NRBKEN) &&
           !((EXMC_NPCTL1 | EXMC_NPCTL2 | EXMC_NPCTL3) & EXMC_NPCTL_NDBKEN) &&
           EXMC_SDCTL1 == CONTROL_RESET && EXMC_SDTCFG1 == TIMING_RESET &&
           EXMC_SDRSCTL == 0U && !(EXMC_SDSTAT & EXMC_SDSDAT_STA1);
}
static bool bank_ready(void) {
    return accessible() && exclusive() && EXMC_SDCTL0 == CONTROL &&
           EXMC_SDTCFG0 == TIMING && EXMC_SDARI == (REFRESH_COUNT << 1) &&
           !(EXMC_SDSTAT & (EXMC_SDSDAT_STA0 | EXMC_SDSDAT_REIF)) &&
           exmc_pads_live(ports, masks, 5U, GPIO_OSPEED_MAX);
}
static nx_result_t check_time(nx_time_us_t begin, nx_time_us_t* now) {
    if (!accessible() || !exclusive() || EXMC_SDCTL0 != CONTROL ||
        EXMC_SDTCFG0 != TIMING)
        return NX_ERROR_STATE;
    *now = nx_time_now_us();
    if (*now < begin)
        return NX_ERROR_STATE;
    return *now - begin >= 1000U ? NX_ERROR_TIMEOUT : NX_SUCCESS;
}
static void issue(uint32_t cmd, uint32_t count, uint32_t mode) {
    exmc_sdram_command_parameter_struct c = {.command = cmd,
                                             .bank_select =
                                                 EXMC_SDRAM_DEVICE0_SELECT,
                                             .auto_refresh_number = count,
                                             .mode_register_content = mode};
    exmc_sdram_command_config(&c);
    nx_arch_dsb();
}
static bool mux_dqm(bool mask) {
    gpio_mode_set(GPIOE, mask ? GPIO_MODE_OUTPUT : GPIO_MODE_AF, GPIO_PUPD_NONE,
                  DQM);
    nx_arch_dsb();
    return (GPIO_CTL(GPIOE) & 15U) == (mask ? 5U : 10U);
}
/* Each phase records the last issued command. A retry waits for its NRDY
 * completion without issuing it a second time. A stalled TIMER1 has a poll cap.
 */
static nx_result_t advance(nx_gd_sdram_t* s, bool withdraw) {
    nx_time_us_t begin = nx_time_now_us();
    for (unsigned poll = 0; poll < POLL_LIMIT; ++poll) {
        nx_time_us_t now;
        nx_result_t r = check_time(begin, &now);
        if (r != NX_SUCCESS)
            return r;
        uint32_t status = EXMC_SDSTAT;
        if (status & EXMC_SDSDAT_NRDY)
            continue;
        if ((status & EXMC_SDSDAT_REIF) && !withdraw)
            return NX_ERROR_IO;
        switch (s->phase) {
            case CONFIGURED:
                s->phase = CLOCK_SENT;
                issue(EXMC_SDRAM_CLOCK_ENABLE, 0, 0);
                break;
            case CLOCK_SENT:
                s->clock_at = now;
                s->phase = DWELL;
                break;
            case DWELL:
                if (now < s->clock_at)
                    return NX_ERROR_STATE;
                if (now - s->clock_at < 201U)
                    break;
                if (!mux_dqm(false))
                    return NX_ERROR_IO;
                if (s->parked) {
                    s->clock_at = now;
                    s->phase = NORMAL_SENT;
                    issue(EXMC_SDRAM_NORMAL_OPERATION, 0, 0);
                    break;
                }
                s->phase = NORMAL_SENT;
                break;
            case NORMAL_SENT:
                if (s->parked && now - s->clock_at < 2U)
                    break;
                if (status & EXMC_SDSDAT_STA0)
                    return NX_ERROR_IO;
                s->parked = false;
                s->phase = PRECHARGE_SENT;
                issue(EXMC_SDRAM_PRECHARGE_ALL, 0, 0);
                break;
            case PRECHARGE_SENT:
                s->phase = REFRESH_SENT;
                issue(EXMC_SDRAM_AUTO_REFRESH, EXMC_SDRAM_AUTO_REFLESH_8_SDCLK,
                      0);
                break;
            case REFRESH_SENT:
                /* BL1, sequential, CL3, standard operation, single write. */
                s->phase = MODE_SENT;
                issue(EXMC_SDRAM_LOAD_MODE_REGISTER, 0, 0x230U);
                break;
            case MODE_SENT:
                exmc_sdram_refresh_count_set(REFRESH_COUNT);
                nx_arch_dsb();
                if (EXMC_SDARI != (REFRESH_COUNT << 1))
                    return NX_ERROR_IO;
                s->phase = READY;
                break;
            case READY:
                if (!withdraw)
                    return bank_ready() ? NX_SUCCESS : NX_ERROR_IO;
                nx_arch_dsb();
                s->phase = SELF_SENT;
                issue(EXMC_SDRAM_SELF_REFRESH, 0, 0);
                break;
            case SELF_SENT:
                if (exmc_sdram_bankstatus_get(EXMC_SDRAM_DEVICE0) !=
                    EXMC_SDRAM_DEVICE_SELF_REFRESH)
                    return NX_ERROR_IO;
                s->phase = QUIESCENT;
                s->parked = true;
                return NX_SUCCESS;
            case QUIESCENT:
                return NX_SUCCESS;
            default:
                return NX_ERROR_STATE;
        }
    }
    return NX_ERROR_TIMEOUT;
}
nx_result_t nx_gd_sdram_prepare(nx_gd_sdram_t* s,
                                const nx_gd_sdram_config_t* c) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !valid_config(c))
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
    if (!(RCU_APB2EN & RCU_APB2EN_SYSCFGEN))
        return NX_ERROR_IO;
    if (SYSCFG_CFG0 & SYSCFG_CFG0_EXMC_SWP)
        return NX_ERROR_BUSY;
    s->exmc = true;
    rcu_periph_clock_enable(RCU_EXMC);
    nx_arch_dsb();
    if (!accessible())
        return NX_ERROR_IO;
    if (!exclusive() || EXMC_SDCTL0 != CONTROL_RESET ||
        EXMC_SDTCFG0 != TIMING_RESET || EXMC_SDARI ||
        (EXMC_SDSTAT != 0U && !(s->parked && EXMC_SDSTAT == 2U)))
        return NX_ERROR_BUSY;
    /* Distinguish a rejected cold probe from a claimed shared bus. */
    s->exclusive = true;
    if (!exmc_claim_pads(s->saved, &s->pads, ports, masks, 5U, GPIO_OSPEED_MAX,
                         NULL))
        return s->pads ? NX_ERROR_IO : NX_ERROR_BUSY;
    s->saved_dqm = GPIO_OCTL(GPIOE) & DQM;
    s->dqm = true;
    gpio_bit_set(GPIOE, DQM);
    nx_arch_dsb();
    if ((GPIO_OCTL(GPIOE) & DQM) != DQM || !mux_dqm(true))
        return NX_ERROR_IO;
    /* UM 25.4.3 cycles, rounded up at 80 MHz. RC also covers RAS + RP. */
    exmc_sdram_timing_parameter_struct timing = {.load_mode_register_delay = 2,
                                                 .exit_selfrefresh_delay = 6,
                                                 .row_address_select_delay = 4,
                                                 .auto_refresh_delay = 6,
                                                 .write_recovery_delay = 2,
                                                 .row_precharge_delay = 2,
                                                 .row_to_column_delay = 2};
    exmc_sdram_parameter_struct init = {
        .sdram_device = EXMC_SDRAM_DEVICE0,
        .pipeline_read_delay = EXMC_PIPELINE_DELAY_1_HCLK,
        .sdclock_config = EXMC_SDCLK_PERIODS_3_HCLK,
        .cas_latency = EXMC_CAS_LATENCY_3_SDCLK,
        .internal_bank_number = EXMC_SDRAM_4_INTER_BANK,
        .data_width = EXMC_SDRAM_DATABUS_WIDTH_16B,
        .row_address_width = EXMC_SDRAM_ROW_ADDRESS_13,
        .column_address_width = EXMC_SDRAM_COW_ADDRESS_9,
        .timing = &timing};
    exmc_sdram_init(&init);
    nx_arch_dsb();
    if (EXMC_SDCTL0 != CONTROL || EXMC_SDTCFG0 != TIMING) {
        s->phase = QUIESCENT;
        return NX_ERROR_IO;
    }
    s->phase = CONFIGURED;
    nx_result_t r = advance(s, false);
    s->live = (r == NX_SUCCESS);
    return r;
}
nx_result_t nx_gd_sdram_stop(nx_gd_sdram_t* s) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    if (!s->config)
        return NX_SUCCESS;
    if (s->loan || s->graphics_consumer)
        return NX_ERROR_BUSY;
    s->live = false;
    if (s->phase != COLD) {
        if (!accessible() || !exclusive())
            return NX_ERROR_STATE;
        if (s->phase != QUIESCENT) {
            nx_result_t r = advance(s, true);
            if (r != NX_SUCCESS)
                return r;
        }
        if (EXMC_SDSTAT & EXMC_SDSDAT_NRDY)
            return NX_ERROR_BUSY;
        exmc_sdram_refresh_count_set(0U);
        if (EXMC_SDSTAT & EXMC_SDSDAT_REIF)
            EXMC_SDARI = EXMC_SDARI_REC;
        EXMC_SDCTL0 = CONTROL_RESET;
        EXMC_SDTCFG0 = TIMING_RESET;
        nx_arch_dsb();
        if (EXMC_SDCTL0 != CONTROL_RESET || EXMC_SDTCFG0 != TIMING_RESET ||
            EXMC_SDARI || (EXMC_SDSTAT & (EXMC_SDSDAT_NRDY | EXMC_SDSDAT_REIF)))
            return NX_ERROR_IO;
        s->phase = COLD;
    }
    if (s->pads) {
        if ((RCU_AHB1EN & BANKS) != BANKS ||
            !exmc_restore_pads(s->saved, ports, masks, 5U))
            return NX_ERROR_IO;
        s->pads = false;
    }
    if (s->dqm) {
        GPIO_BOP(GPIOE) =
            (uint32_t)((DQM & ~s->saved_dqm) << 16) | s->saved_dqm;
        nx_arch_dsb();
        if ((GPIO_OCTL(GPIOE) & DQM) != s->saved_dqm)
            return NX_ERROR_IO;
        s->dqm = false;
    }
    if (s->exmc) {
        if (s->exclusive && (!accessible() || !exclusive() || EXMC_SDARI ||
                             (EXMC_SDCTL0 & EXMC_SDCTL_SDCLK)))
            return NX_ERROR_BUSY;
        if ((RCU_AHB3EN & RCU_AHB3EN_EXMCEN) &&
            (EXMC_SDSTAT & EXMC_SDSDAT_NRDY))
            return NX_ERROR_BUSY;
        rcu_periph_clock_disable(RCU_EXMC);
        nx_arch_dsb();
        if (RCU_AHB3EN & RCU_AHB3EN_EXMCEN)
            return NX_ERROR_IO;
        s->exmc = false;
        s->exclusive = false;
    }
    if (s->syscfg) {
        rcu_periph_clock_disable(RCU_SYSCFG);
        nx_arch_dsb();
        if (RCU_APB2EN & RCU_APB2EN_SYSCFGEN)
            return NX_ERROR_IO;
        s->syscfg = false;
    }
    s->config = NULL;
    return NX_SUCCESS;
}
static nx_external_bus_state_t state(const void* context) {
    const nx_gd_sdram_t* s = context;
    if (!s)
        return NX_EXTERNAL_BUS_UNAVAILABLE;
    if (s->live && bank_ready())
        return NX_EXTERNAL_BUS_PREPARED;
    return s->config ? NX_EXTERNAL_BUS_CLEANUP_PENDING
                     : NX_EXTERNAL_BUS_STOPPED;
}
static bool caller_storage(const nx_gd_sdram_t* s, const void* p, size_t bytes,
                           size_t alignment) {
    return s && exmc_storage(
                    p, bytes, alignment, s, sizeof(*s), s->config,
                    sizeof(*s->config), s->config ? s->config->pins : NULL,
                    s->config ? s->config->pin_count * sizeof(*s->config->pins)
                              : 0U);
}
static nx_result_t acquire(void* context, nx_memory_window_lease_t* loan) {
    nx_gd_sdram_t* s = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!caller_storage(s, loan, sizeof(*loan),
                        _Alignof(nx_memory_window_lease_t)))
        return NX_ERROR_INVALID;
    if (s->scanout_reserved)
        return NX_ERROR_BUSY;
    if (!s->live || !bank_ready() || s->epoch == UINT64_MAX)
        return NX_ERROR_STATE;
    return exmc_borrow(s, &s->loan, &s->epoch, SDRAM_ADDRESS, SDRAM_BYTES,
                       loan);
}
static nx_result_t release(void* context, nx_memory_window_lease_t* loan,
                           uint64_t epoch) {
    nx_gd_sdram_t* s = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    return exmc_return(s, &s->loan, s->live, s->epoch, SDRAM_ADDRESS,
                       SDRAM_BYTES, loan, epoch);
}
static nx_result_t geometry(const void* context,
                            nx_memory_window_geometry_t* out) {
    const nx_gd_sdram_t* s = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!caller_storage(s, out, sizeof(*out),
                        _Alignof(nx_memory_window_geometry_t)) ||
        (s->loan &&
         nx_io_dispatch_overlap(out, sizeof(*out), s->loan, sizeof(*s->loan))))
        return NX_ERROR_INVALID;
    if (!s->live || !bank_ready())
        return NX_ERROR_STATE;
    *out = (nx_memory_window_geometry_t){SDRAM_ADDRESS, SDRAM_BYTES, false};
    return NX_SUCCESS;
}
static nx_result_t stop(void* context) {
    return nx_gd_sdram_stop(context);
}
const nx_external_bus_ops_t nx_gd_sdram_ops = {state, stop};
const nx_memory_window_ops_t nx_gd_sdram_window_ops = {acquire, release,
                                                       geometry};

/* The display exclusively borrows this SDRAM between admission and retirement.
 * UM 25.3.6: an access aborts self-refresh entry or wakes a parked bank.
 * The caller has already joined the blank reload and disabled new fetches. */
bool nx_gd_sdram_graphics_ready(const nx_gd_sdram_graphics_t* b,
                                const void* master) {
    return b && b->owner && master && b->owner->graphics_consumer == master &&
           b->owner->live && !b->fence_phase && bank_ready();
}
nx_result_t nx_gd_sdram_graphics_acquire(nx_gd_sdram_graphics_t* b,
                                         const void* master) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!b || !b->owner || !master)
        return NX_ERROR_INVALID;
    nx_gd_sdram_t* s = b->owner;
    if (!s->config || !s->config->shared_graphics || !s->live || !bank_ready())
        return NX_ERROR_STATE;
    if (s->loan || s->graphics_consumer || b->fence_phase)
        return NX_ERROR_BUSY;
    s->graphics_consumer = master;
    return NX_SUCCESS;
}
nx_result_t nx_gd_sdram_graphics_begin(nx_gd_sdram_graphics_t* b,
                                       const void* master) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!nx_gd_sdram_graphics_ready(b, master))
        return NX_ERROR_STATE;
    if (b->owner->loan)
        return NX_ERROR_BUSY;
    b->owner->scanout_reserved = true;
    return NX_SUCCESS;
}
void nx_gd_sdram_graphics_end(nx_gd_sdram_graphics_t* b, const void* master) {
    if (b && b->owner && b->owner->graphics_consumer == master &&
        !b->fence_phase)
        b->owner->scanout_reserved = false;
}
nx_result_t nx_gd_sdram_graphics_fence(nx_gd_sdram_graphics_t* b,
                                       const void* master) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!b || !b->owner || !master || b->owner->graphics_consumer != master ||
        !b->owner->scanout_reserved)
        return NX_ERROR_STATE;
    nx_time_us_t begin = nx_time_now_us();
    for (unsigned poll = 0; poll < POLL_LIMIT; ++poll) {
        nx_time_us_t now;
        nx_result_t r = check_time(begin, &now);
        if (r != NX_SUCCESS)
            return r;
        uint32_t status = EXMC_SDSTAT;
        if ((status & EXMC_SDSDAT_REIF) || EXMC_SDARI != (REFRESH_COUNT << 1))
            return NX_ERROR_IO;
        if (status & EXMC_SDSDAT_NRDY)
            continue;
        switch (b->fence_phase) {
            case 0:
                if (status & EXMC_SDSDAT_STA0)
                    return NX_ERROR_STATE;
                b->fence_phase = 1;
                issue(EXMC_SDRAM_SELF_REFRESH, 0, 0);
                break;
            case 1:
                if ((status & EXMC_SDSDAT_STA0) != 2U) {
                    b->fence_phase = 0;
                    return NX_ERROR_BUSY;
                }
                b->parked_at = now;
                b->fence_phase = 2;
                break;
            case 2:
                if ((status & EXMC_SDSDAT_STA0) != 2U) {
                    b->fence_phase = 0;
                    return NX_ERROR_BUSY;
                }
                if (now < b->parked_at)
                    return NX_ERROR_STATE;
                if (now - b->parked_at < 2U)
                    break;
                b->fence_phase = 3;
                issue(EXMC_SDRAM_NORMAL_OPERATION, 0, 0);
                b->parked_at = now;
                break;
            case 3:
                if (status & EXMC_SDSDAT_STA0)
                    return NX_ERROR_IO;
                if (now < b->parked_at || now - b->parked_at < 2U)
                    break;
                b->fence_phase = 0;
                return NX_SUCCESS;
            default:
                return NX_ERROR_STATE;
        }
    }
    return NX_ERROR_TIMEOUT;
}
nx_result_t nx_gd_sdram_graphics_release(nx_gd_sdram_graphics_t* b,
                                         const void* master) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!nx_gd_sdram_graphics_ready(b, master))
        return NX_ERROR_STATE;
    if (b->owner->scanout_reserved)
        return NX_ERROR_BUSY;
    b->owner->graphics_consumer = NULL;
    return NX_SUCCESS;
}
