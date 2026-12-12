/**
 * \file pccard.c
 * \brief Read-only ATA PIO over the three GD32F470 EXMC PC Card spaces
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "pccard.h"
#include "../exmc/exmc_pads.h"
#include "dispatch_checks.h"
#include "gd32f4xx_exmc.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_syscfg.h"
#include "nexus/arch/arch.h"

#define COMMON    UINT32_C(0x90000000)
#define ATTRIBUTE UINT32_C(0x98000000)
#define IO        UINT32_C(0x9c000000)
#define GATES                                                                  \
    (RCU_AHB1EN_PDEN | RCU_AHB1EN_PEEN | RCU_AHB1EN_PFEN | RCU_AHB1EN_PGEN)
#define TIMING  UINT32_C(0x03030903)
#define CONTROL (EXMC_NAND_DATABUS_WIDTH_16B | EXMC_NPCTL_NDBKEN)
#define EVENTS  (EXMC_NPINTEN_INTREN | EXMC_NPINTEN_INTHEN | EXMC_NPINTEN_INTFEN)
#define EDGES   (EXMC_NPINTEN_INTRS | EXMC_NPINTEN_INTFS)
#ifndef NX_GD_CF_READ8
#define NX_GD_CF_READ8(a)     (*(volatile const uint8_t*)(uintptr_t)(a))
#define NX_GD_CF_READ16(a)    (*(volatile const uint16_t*)(uintptr_t)(a))
#define NX_GD_CF_WRITE8(a, v) (*(volatile uint8_t*)(uintptr_t)(a) = (v))
#endif
enum { ALT = 14, DRQ = 8, READY = 64, BUSY = 128, ERRORS = 0x21 };
static const uint32_t ports[] = {GPIOD, GPIOE, GPIOF, GPIOG};
static const uint16_t masks[] = {0xc773, 0xff80, 0xf7ff, 0x0c01};
static const nx_block_geometry_t geometry = {250880, 512, 4, false};
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool clock_source(void) {
    return nx_gd32_system_ready() &&
           !(RCU_CFG0 & (RCU_CFG0_SCS | RCU_CFG0_SCSS | RCU_CFG0_AHBPSC)) &&
           !(MPU->CTRL & MPU_CTRL_ENABLE_Msk);
}
static bool peers_idle(void) {
    return !((EXMC_SNCTL0 | EXMC_SNCTL1 | EXMC_SNCTL2 | EXMC_SNCTL3) &
             EXMC_SNCTL_NRBKEN) &&
           !((EXMC_NPCTL1 | EXMC_NPCTL2) & EXMC_NPCTL_NDBKEN) &&
           !((EXMC_SDCTL0 | EXMC_SDCTL1) & EXMC_SDCTL_SDCLK) && !EXMC_SDARI &&
           !EXMC_SDSTAT;
}
static bool clocks(void) {
    return clock_source() && (RCU_AHB1EN & GATES) == GATES &&
           !(RCU_AHB1RST & GATES) && (RCU_AHB3EN & RCU_AHB3EN_EXMCEN) &&
           !(RCU_AHB3RST & RCU_AHB3RST_EXMCRST) &&
           (RCU_APB2EN & RCU_APB2EN_SYSCFGEN) &&
           !(RCU_APB2RST & RCU_APB2RST_SYSCFGRST) &&
           !(SYSCFG_CFG0 & SYSCFG_CFG0_EXMC_SWP);
}
static bool bank(void) {
    return clocks() && peers_idle() && EXMC_NPCTL3 == CONTROL &&
           EXMC_NPCTCFG3 == TIMING && EXMC_NPATCFG3 == TIMING &&
           EXMC_PIOTCFG3 == TIMING && !(EXMC_NPINTEN3 & EVENTS);
}
static bool present(void) {
    return (GPIO_ISTAT(GPIOF) & GPIO_PIN_9) != 0;
}
static void byte_write(uint32_t address, uint8_t value) {
    NX_GD_CF_WRITE8(address, value);
    nx_arch_dsb();
}
static nx_result_t available(nx_time_us_t end, bool first_access) {
    if (end == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    nx_time_us_t now = nx_time_now_us();
    if (nx_deadline_expired(end, now))
        return NX_ERROR_TIMEOUT;
    if (!bank() || !present() ||
        (first_access && !exmc_pads_live(ports, masks, 4U, GPIO_OSPEED_25MHZ)))
        return NX_ERROR_IO;
    return NX_SUCCESS;
}
nx_result_t nx_gd_cf_prepare(nx_gd_cf_t* s, const nx_gd_cf_config_t* config) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !config || config->poll_budget < 128 ||
        config->poll_budget > 65535 || !config->stop_timeout_us ||
        config->stop_timeout_us > 1000000)
        return NX_ERROR_INVALID;
    if (s->config || !clock_source() || (RCU_AHB1EN & GATES) != GATES ||
        (RCU_AHB1RST & GATES) || (RCU_AHB3EN & RCU_AHB3EN_EXMCEN) ||
        (RCU_AHB3RST & RCU_AHB3RST_EXMCRST) ||
        (RCU_APB2RST & RCU_APB2RST_SYSCFGRST))
        return NX_ERROR_BUSY;
    s->config = config;
    if (!(RCU_APB2EN & RCU_APB2EN_SYSCFGEN)) {
        s->syscfg = true;
        rcu_periph_clock_enable(RCU_SYSCFG);
        nx_arch_dsb();
    }
    if (!(RCU_APB2EN & RCU_APB2EN_SYSCFGEN) ||
        (SYSCFG_CFG0 & SYSCFG_CFG0_EXMC_SWP))
        return NX_ERROR_BUSY;
    s->clock = true;
    rcu_periph_clock_enable(RCU_EXMC);
    nx_arch_dsb();
    if (!clocks() || !peers_idle())
        return NX_ERROR_BUSY;
    s->cold = EXMC_NPCTL3;
    /* RM Rev3.5 §25.4.2 and the pinned SPL specify the same cold value. */
    if (s->cold != EXMC_NPCTL_NDTP || EXMC_NPCTCFG3 != UINT32_MAX ||
        EXMC_NPATCFG3 != UINT32_MAX || EXMC_PIOTCFG3 != UINT32_MAX ||
        !(EXMC_NPINTEN3 & EXMC_NPINTEN_FFEPT) || (EXMC_NPINTEN3 & EVENTS))
        return NX_ERROR_BUSY;
    /* Distinguish a rejected cold probe from a claimed shared bus. */
    s->exclusive = true;
    if (!exmc_claim_pads(s->saved, &s->pads, ports, masks, 4, GPIO_OSPEED_25MHZ,
                         NULL))
        return NX_ERROR_BUSY;
    exmc_nand_pccard_timing_parameter_struct common = {
        .setuptime = 4, .waittime = 10, .holdtime = 3, .databus_hiztime = 4};
    exmc_nand_pccard_timing_parameter_struct attr = common;
    attr.databus_hiztime = 3;
    exmc_pccard_parameter_struct cfg = {.common_space_timing = &common,
                                        .attribute_space_timing = &attr,
                                        .io_space_timing = &attr,
                                        .wait_feature = DISABLE};
    s->edges = EXMC_NPINTEN3 & EDGES;
    s->bank = true;
    exmc_pccard_init(&cfg);
    exmc_pccard_enable();
    nx_arch_dsb();
    return bank() ? NX_SUCCESS : NX_ERROR_IO;
}
/* Poll after the 400 ns ATA command acceptance / final word status transition.
 * The fixed 10-HCLK strobe at 16 MHz exceeds 400 ns per transfer. A two-tick
 * guard also covers 1 us timer quantization, including recovery on retry. */
static nx_result_t status(nx_gd_cf_t* s, uint32_t region, nx_time_us_t end,
                          bool data, bool draining) {
    for (uint32_t i = 0; i < s->config->poll_budget; ++i) {
        nx_result_t r = available(end, i == 0U);
        if (r != NX_SUCCESS)
            return r;
        nx_time_us_t now = nx_time_now_us();
        if (now < s->issued)
            return NX_ERROR_STATE;
        if (now - s->issued < 2)
            continue;
        uint8_t value = NX_GD_CF_READ8(region + ALT);
        if ((value & BUSY) || !(value & READY))
            continue;
        if (!draining && (value & ERRORS))
            return NX_ERROR_IO;
        if ((value & DRQ) && draining) {
            if (!s->pending || !s->remaining || (value & ERRORS))
                return NX_ERROR_BUSY;
            (void)NX_GD_CF_READ16(IO);
            if (--s->remaining == 0)
                s->issued = nx_time_now_us();
            continue;
        }
        if (((value & DRQ) != 0) == data)
            return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}
static void command(nx_gd_cf_t* s, uint8_t cmd) {
    s->pending = true;
    s->remaining = 256;
    byte_write(IO + 7, cmd);
    s->issued = nx_time_now_us();
}
static nx_result_t data_in(nx_gd_cf_t* s, nx_time_us_t end, uint8_t* dst) {
    uint16_t identity = 0, capability = 0;
    uint32_t capacity = 0;
    nx_result_t r = status(s, IO, end, true, false);
    if (r != NX_SUCCESS)
        return r;
    while (s->remaining) {
        r = available(end, false);
        if (r != NX_SUCCESS)
            return r;
        uint8_t current = NX_GD_CF_READ8(IO + ALT);
        if ((current & (BUSY | READY | DRQ | ERRORS)) != (READY | DRQ))
            return NX_ERROR_IO;
        size_t i = 256U - s->remaining;
        uint16_t word = NX_GD_CF_READ16(IO);
        if (dst) {
            dst[2U * i] = (uint8_t)word;
            dst[2U * i + 1U] = (uint8_t)(word >> 8);
        } else if (i == 0)
            identity = word;
        else if (i == 49)
            capability = word;
        else if (i == 60)
            capacity = word;
        else if (i == 61)
            capacity |= (uint32_t)word << 16;
        --s->remaining;
    }
    nx_arch_dsb();
    s->issued = nx_time_now_us();
    r = status(s, IO, end, false, false);
    if (r != NX_SUCCESS)
        return r;
    s->pending = false;
    if (!dst && (identity != 0x848a || !(capability & 0x200) ||
                 capacity != geometry.block_count))
        return NX_ERROR_UNSUPPORTED;
    return NX_SUCCESS;
}
static nx_result_t activate(void* p, nx_time_us_t end) {
    nx_gd_cf_t* s = p;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->config || !s->bank || s->configured || s->pending ||
        (s->state != NX_BLOCK_UNAVAILABLE && s->state != NX_BLOCK_STOPPED))
        return NX_ERROR_STATE;
    nx_result_t r = available(end, true);
    if (r != NX_SUCCESS)
        return r;
    /* Rev12 CIS 6-1: MANFID tuple 0x0045/product 0x0401 at even offsets. */
    static const uint8_t tuple[] = {0x20, 4, 0x45, 0, 1, 4};
    for (unsigned i = 0; i < sizeof(tuple); ++i)
        if (NX_GD_CF_READ8(ATTRIBUTE + 0x20U + 2U * i) != tuple[i])
            return NX_ERROR_UNSUPPORTED;
    if (NX_GD_CF_READ8(ATTRIBUTE + 0x200) != 0)
        return NX_ERROR_BUSY;
    s->issued = nx_time_now_us();
    r = status(s, COMMON, end, false, false);
    if (r != NX_SUCCESS)
        return r;
    s->removed = false;
    s->state = NX_BLOCK_UNCERTAIN;
    s->configured = true;
    byte_write(ATTRIBUTE + 0x200, 1);
    if (NX_GD_CF_READ8(ATTRIBUTE + 0x200) != 1)
        return NX_ERROR_IO;
    r = status(s, IO, end, false, false);
    if (r != NX_SUCCESS)
        return r;
    byte_write(IO + 6, 0xa0);
    command(s, 0xec);
    r = data_in(s, end, NULL);
    if (r == NX_SUCCESS)
        s->state = NX_BLOCK_READY;
    return r;
}
static const nx_block_geometry_t* geom(const void* p) {
    const nx_gd_cf_t* s = p;
    return s && s->state == NX_BLOCK_READY ? &geometry : NULL;
}
static nx_block_state_t state(const void* p) {
    const nx_gd_cf_t* s = p;
    return s ? s->state : NX_BLOCK_UNAVAILABLE;
}
static nx_block_io_result_t read_sector(void* p, uint64_t lba, void* buffer,
                                        size_t len, uint32_t blocks,
                                        nx_time_us_t end) {
    nx_gd_cf_t* s = p;
    nx_block_io_result_t out = {NX_ERROR_INVALID, 0};
    if (!task()) {
        out.result = NX_ERROR_CONTEXT;
        return out;
    }
    if (!s || s->state != NX_BLOCK_READY) {
        out.result = NX_ERROR_STATE;
        return out;
    }
    uintptr_t base = (uintptr_t)buffer;
    if (blocks != 1 || lba >= geometry.block_count || len < 512 ||
        !nx_io_dispatch_span(buffer, 512, 4) ||
        !((base >= 0x20000000U && base <= 0x20070000U - 512U) ||
          (base >= 0x10000000U && base <= 0x10010000U - 512U)) ||
        nx_io_dispatch_overlap(buffer, 512, s, sizeof(*s)) ||
        nx_io_dispatch_overlap(buffer, 512, s->config, sizeof(*s->config)))
        return out;
    out.result = available(end, true);
    if (out.result != NX_SUCCESS) {
        if (out.result == NX_ERROR_IO)
            s->state = NX_BLOCK_UNCERTAIN;
        return out;
    }
    out.result = status(s, IO, end, false, false);
    if (out.result != NX_SUCCESS) {
        s->state = NX_BLOCK_UNCERTAIN;
        return out;
    }
    s->state = NX_BLOCK_ACTIVE;
    byte_write(IO + 6, (uint8_t)(0xe0U | (lba >> 24)));
    byte_write(IO + 2, 1);
    byte_write(IO + 3, (uint8_t)lba);
    byte_write(IO + 4, (uint8_t)(lba >> 8));
    byte_write(IO + 5, (uint8_t)(lba >> 16));
    command(s, 0x20);
    out.result = data_in(s, end, buffer);
    s->state = out.result == NX_SUCCESS ? NX_BLOCK_READY : NX_BLOCK_UNCERTAIN;
    out.completed_blocks = out.result == NX_SUCCESS ? 1U : 0U;
    return out;
}
static nx_block_io_result_t write_sector(void* p, uint64_t lba, const void* buf,
                                         size_t n, uint32_t blocks,
                                         nx_time_us_t end) {
    (void)p;
    (void)lba;
    (void)buf;
    (void)n;
    (void)blocks;
    (void)end;
    return (nx_block_io_result_t){NX_ERROR_UNSUPPORTED, 0};
}
static nx_result_t sync_card(void* p, nx_time_us_t end) {
    nx_gd_cf_t* s = p;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || s->state != NX_BLOCK_READY)
        return NX_ERROR_STATE;
    nx_result_t r = status(s, IO, end, false, false);
    if (r != NX_SUCCESS)
        s->state = NX_BLOCK_UNCERTAIN;
    return r;
}
static nx_result_t stop(void* p, nx_time_us_t end) {
    nx_gd_cf_t* s = p;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->config || end == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    if (s->state == NX_BLOCK_ACTIVE)
        return NX_ERROR_BUSY;
    if (s->configured && !s->removed) {
        s->state = NX_BLOCK_UNCERTAIN;
        nx_result_t r = status(s, IO, end, false, true);
        if (r != NX_SUCCESS)
            return r;
        byte_write(ATTRIBUTE + 0x200, 0);
        if (NX_GD_CF_READ8(ATTRIBUTE + 0x200) != 0)
            return NX_ERROR_IO;
    }
    s->configured = false;
    s->pending = false;
    s->remaining = 0;
    s->state = NX_BLOCK_STOPPED;
    return NX_SUCCESS;
}
static nx_result_t removed(void* p) {
    nx_gd_cf_t* s = p;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !s->config || !s->bank || !bank() || present() ||
        s->state == NX_BLOCK_ACTIVE)
        return NX_ERROR_STATE;
    s->removed = true;
    s->state = NX_BLOCK_UNCERTAIN;
    return NX_SUCCESS;
}
nx_result_t nx_gd_cf_close(nx_gd_cf_t* s) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    if (!s->config)
        return NX_SUCCESS;
    if (s->configured) {
        nx_time_us_t end;
        nx_result_t r = nx_deadline_finite_after(
            nx_time_now_us(), s->config->stop_timeout_us, &end);
        if (r != NX_SUCCESS)
            return r;
        r = stop(s, end);
        if (r != NX_SUCCESS)
            return r;
    }
    if (s->bank) {
        if (!clocks() || !peers_idle() || !(EXMC_NPINTEN3 & EXMC_NPINTEN_FFEPT))
            return NX_ERROR_BUSY;
        exmc_pccard_disable();
        nx_arch_dsb();
        if (EXMC_NPCTL3 & EXMC_NPCTL_NDBKEN)
            return NX_ERROR_IO;
        EXMC_NPCTL3 = s->cold;
        EXMC_NPCTCFG3 = UINT32_MAX;
        EXMC_NPATCFG3 = UINT32_MAX;
        EXMC_PIOTCFG3 = UINT32_MAX;
        exmc_flag_clear(EXMC_BANK3_PCCARD, EDGES & ~s->edges);
        nx_arch_dsb();
        if (EXMC_NPCTL3 != s->cold || EXMC_NPCTCFG3 != UINT32_MAX ||
            EXMC_NPATCFG3 != UINT32_MAX || EXMC_PIOTCFG3 != UINT32_MAX ||
            (EXMC_NPINTEN3 & EDGES & ~s->edges))
            return NX_ERROR_IO;
        s->bank = false;
    }
    if (s->pads) {
        if ((RCU_AHB1EN & GATES) != GATES ||
            !exmc_restore_pads(s->saved, ports, masks, 4))
            return NX_ERROR_IO;
        s->pads = false;
    }
    if (s->clock) {
        if (s->exclusive &&
            (!clocks() || !peers_idle() || (EXMC_NPCTL3 & EXMC_NPCTL_NDBKEN)))
            return NX_ERROR_BUSY;
        rcu_periph_clock_disable(RCU_EXMC);
        nx_arch_dsb();
        if (RCU_AHB3EN & RCU_AHB3EN_EXMCEN)
            return NX_ERROR_IO;
        s->clock = false;
    }
    if (s->syscfg) {
        rcu_periph_clock_disable(RCU_SYSCFG);
        nx_arch_dsb();
        if (RCU_APB2EN & RCU_APB2EN_SYSCFGEN)
            return NX_ERROR_IO;
    }
    *s = (nx_gd_cf_t){0};
    return NX_SUCCESS;
}
const nx_block_ops_t nx_gd_cf_ops = {
    geom, state, activate, read_sector, write_sector, sync_card, stop, removed};
