/**
 * \file            exmc.c
 * \brief           GD32F4xx bank 0 region 2, asynchronous x16 SRAM/LCD bank
 * owner \author          Nexus Team \version         1.0.0 \date 2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "exmc.h"
#include "exmc_pads.h"
#ifdef NX_GD_EXMC_LCD_8080
#include "lcd8080.h"
#else
#include "exmc_window.h"
#endif
#include "gd32f4xx_exmc.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_syscfg.h"
#include "nexus/arch/arch.h"

#define BANK_ADDRESS  UINT32_C(0x68000000)
#define REGION        EXMC_BANK0_NORSRAM_REGION2
#define CONTROL_RESET UINT32_C(0x30da)
#define TIMING_RESET  UINT32_C(0x0fffffff)
/* UM 25.4.1 reserves SNCTL bit 7 at its reset value of one. */
#define ASYNC_BASE                                                             \
    ((CONTROL_RESET & (1U << 7)) | EXMC_SNCTL_WEN | EXMC_NOR_DATABUS_WIDTH_16B)
#ifdef NX_GD_EXMC_LCD_8080
#define CONTROL_ASYNC16 (ASYNC_BASE | EXMC_SNCTL_EXMODEN)
#define BANK_BYTES      UINT32_C(0x20002)
#define TIMING_ASYNC16  UINT32_C(0x00030818)
#define WRITE_TIMING    UINT32_C(0x00030313)
#define PIN_COUNT       20U
#define GPIO_GATES      (RCU_AHB1EN_PDEN | RCU_AHB1EN_PEEN | RCU_AHB1EN_PGEN)
static const uint16_t masks[] = {0xcf33, 0xff80, 0x0400};
static const uint32_t ports[] = {GPIOD, GPIOE, GPIOG};
static const rcu_periph_enum gates[] = {RCU_GPIOD, RCU_GPIOE, RCU_GPIOG};
#else
#define CONTROL_ASYNC16 ASYNC_BASE
#define BANK_BYTES      UINT32_C(1048576)
#define TIMING_ASYNC16  UINT32_C(0x00010311)
#define WRITE_TIMING    TIMING_RESET
#define PIN_COUNT       40U
#define GPIO_GATES                                                             \
    (RCU_AHB1EN_PDEN | RCU_AHB1EN_PEEN | RCU_AHB1EN_PFEN | RCU_AHB1EN_PGEN)
static const uint16_t masks[] = {0xff33, 0xff83, 0xf03f, 0x043f};
static const uint32_t ports[] = {GPIOD, GPIOE, GPIOF, GPIOG};
static const rcu_periph_enum gates[] = {RCU_GPIOD, RCU_GPIOE, RCU_GPIOF,
                                        RCU_GPIOG};
#endif
#define PORT_COUNT (sizeof(ports) / sizeof(ports[0]))
static uint32_t gate_bit(unsigned index) {
    return 1U << ((ports[index] - GPIOA) / (GPIOB - GPIOA));
}
static uint32_t timing_word(nx_gd_exmc_timing_t t) {
    return (uint32_t)t.address_setup | ((uint32_t)t.address_hold << 4U) |
           ((uint32_t)t.data_setup << 8U) | ((uint32_t)t.bus_turn << 16U);
}
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool clock_ready(void) {
    return nx_gd32_system_ready() &&
           (RCU_CFG0 & (RCU_CFG0_SCS | RCU_CFG0_SCSS | RCU_CFG0_AHBPSC)) == 0U;
}
static bool valid_config(const nx_gd_exmc_config_t* c) {
    if (!c || c->timing.address_setup > 15 || c->timing.address_hold > 15 ||
        c->timing.bus_turn > 15 || !c->pins || c->pin_count != PIN_COUNT ||
        c->address != BANK_ADDRESS || c->bytes != BANK_BYTES ||
        timing_word(c->timing) != TIMING_ASYNC16)
        return false;
    uint32_t present[PORT_COUNT] = {0};
    for (size_t n = 0; n < c->pin_count; ++n) {
        const nx_gd_exmc_pin_t* p = &c->pins[n];
        if (p->registers < GPIOD || p->registers > GPIOG || p->pin >= 16U)
            return false;
        size_t group = 0;
        while (group < PORT_COUNT && ports[group] != p->registers)
            ++group;
        if (group == PORT_COUNT)
            return false;
        present[group] |= 1U << p->pin;
    }
    for (size_t i = 0; i < PORT_COUNT; ++i)
        if (present[i] != masks[i])
            return false;
    return true;
}
static bool controller_accessible(void) {
    return (RCU_AHB3EN & RCU_AHB3EN_EXMCEN) != 0U &&
           (RCU_AHB3RST & RCU_AHB3RST_EXMCRST) == 0U;
}
static bool peers_idle(void) {
    return ((EXMC_SNCTL0 | EXMC_SNCTL1 | EXMC_SNCTL3) & EXMC_SNCTL_NRBKEN) ==
               0U &&
           ((EXMC_NPCTL1 | EXMC_NPCTL2 | EXMC_NPCTL3) & EXMC_NPCTL_NDBKEN) ==
               0U &&
           ((EXMC_SDCTL0 | EXMC_SDCTL1) & EXMC_SDCTL_SDCLK) == 0U &&
           EXMC_SDARI == 0U && EXMC_SDSTAT == 0U;
}
static bool bus_live(void) {
    return clock_ready() && controller_accessible() &&
           (RCU_AHB1EN & GPIO_GATES) == GPIO_GATES &&
           (RCU_AHB1RST & GPIO_GATES) == 0U &&
           (RCU_APB2EN & RCU_APB2EN_SYSCFGEN) != 0U &&
           (RCU_APB2RST & RCU_APB2RST_SYSCFGRST) == 0U &&
           (SYSCFG_CFG0 & SYSCFG_CFG0_EXMC_SWP) == 0U &&
           (MPU->CTRL & MPU_CTRL_ENABLE_Msk) == 0U && peers_idle() &&
           EXMC_SNCTL2 == (CONTROL_ASYNC16 | EXMC_SNCTL_NRBKEN) &&
           EXMC_SNTCFG2 == TIMING_ASYNC16 && EXMC_SNWTCFG2 == WRITE_TIMING;
}
static bool bank_ready(void) {
    return bus_live() &&
           exmc_pads_live(ports, masks, PORT_COUNT, GPIO_OSPEED_25MHZ);
}
nx_result_t nx_gd_exmc_prepare(nx_gd_exmc_t* s, const nx_gd_exmc_config_t* c) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || !valid_config(c))
        return NX_ERROR_INVALID;
    if (s->config || !clock_ready() || (MPU->CTRL & MPU_CTRL_ENABLE_Msk) ||
        (RCU_AHB3EN & RCU_AHB3EN_EXMCEN) ||
        (RCU_AHB3RST & RCU_AHB3RST_EXMCRST) || (RCU_AHB1RST & GPIO_GATES) ||
        (RCU_APB2RST & RCU_APB2RST_SYSCFGRST))
        return NX_ERROR_BUSY;
    s->config = c;
    s->syscfg = (RCU_APB2EN & RCU_APB2EN_SYSCFGEN) == 0U;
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
    if (!controller_accessible())
        return NX_ERROR_IO;
    if (!peers_idle() || EXMC_SNCTL2 != CONTROL_RESET ||
        EXMC_SNTCFG2 != TIMING_RESET || EXMC_SNWTCFG2 != TIMING_RESET)
        return NX_ERROR_BUSY;
    /* A refused cold probe only restores the initial off gate. Once the
     * bus is claimed, recheck its peers through the last cleanup retry. */
    s->exclusive = true;
    s->owned_gpio = GPIO_GATES & ~RCU_AHB1EN;
    for (unsigned g = 0; g < PORT_COUNT; ++g)
        if (s->owned_gpio & gate_bit(g))
            rcu_periph_clock_enable(gates[g]);
    nx_arch_dsb();
    if ((RCU_AHB1EN & GPIO_GATES) != GPIO_GATES)
        return NX_ERROR_IO;
    if (!exmc_claim_pads(s->saved, &s->pads, ports, masks, PORT_COUNT,
                         GPIO_OSPEED_25MHZ, NULL))
        return s->pads ? NX_ERROR_IO : NX_ERROR_BUSY;
    exmc_norsram_timing_parameter_struct t = {
        .asyn_address_setuptime = c->timing.address_setup,
        .asyn_address_holdtime = c->timing.address_hold,
        .asyn_data_setuptime = c->timing.data_setup,
        .bus_latency = c->timing.bus_turn};
#ifdef NX_GD_EXMC_LCD_8080
    exmc_norsram_timing_parameter_struct write = {.asyn_address_setuptime = 3,
                                                  .asyn_address_holdtime = 1,
                                                  .asyn_data_setuptime = 3,
                                                  .bus_latency = 3};
#endif
    exmc_norsram_parameter_struct params = {
        .norsram_region = REGION,
        .databus_width = EXMC_NOR_DATABUS_WIDTH_16B,
        .memory_type = EXMC_MEMORY_TYPE_SRAM,
        .memory_write = ENABLE,
        .read_write_timing = &t,
#ifdef NX_GD_EXMC_LCD_8080
        .extended_mode = ENABLE,
        .write_timing = &write
#else
        .write_timing = &t
#endif
    };
    s->registers = true;
    exmc_norsram_init(&params);
    if (EXMC_SNCTL2 != CONTROL_ASYNC16 || EXMC_SNTCFG2 != TIMING_ASYNC16 ||
        EXMC_SNWTCFG2 != WRITE_TIMING)
        return NX_ERROR_IO;
    exmc_norsram_enable(REGION);
    nx_arch_dsb();
    if (!bank_ready())
        return NX_ERROR_IO;
    s->live = true;
    return NX_SUCCESS;
}
nx_result_t nx_gd_exmc_stop(nx_gd_exmc_t* s) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    if (s->loan)
        return NX_ERROR_BUSY;
#ifdef NX_GD_EXMC_LCD_8080
    /* Keep the live owner if any address/timing/peer changed after publication.
     * A consumer's stopped phase alone does not establish bus ownership. */
    if (s->live && !bank_ready())
        return NX_ERROR_BUSY;
#endif
    if (s->exclusive) {
        nx_arch_dsb();
        if (!controller_accessible())
            return NX_ERROR_IO;
        if (!peers_idle())
            return NX_ERROR_BUSY;
    }
    s->live = false;
    if (s->registers) {
        exmc_norsram_disable(REGION);
        nx_arch_dsb();
        if (!controller_accessible() || (EXMC_SNCTL2 & EXMC_SNCTL_NRBKEN))
            return NX_ERROR_IO;
        if (!peers_idle())
            return NX_ERROR_BUSY;
        EXMC_SNTCFG2 = TIMING_RESET;
        EXMC_SNWTCFG2 = TIMING_RESET;
        EXMC_SNCTL2 = CONTROL_RESET;
        if (EXMC_SNTCFG2 != TIMING_RESET || EXMC_SNWTCFG2 != TIMING_RESET ||
            EXMC_SNCTL2 != CONTROL_RESET)
            return NX_ERROR_IO;
        s->registers = false;
    }
    if (s->pads && ((RCU_AHB1EN & GPIO_GATES) != GPIO_GATES ||
                    !exmc_restore_pads(s->saved, ports, masks, PORT_COUNT)))
        return NX_ERROR_IO;
    s->pads = false;
    for (unsigned g = 0; g < PORT_COUNT; ++g)
        if (s->owned_gpio & gate_bit(g))
            rcu_periph_clock_disable(gates[g]);
    if (RCU_AHB1EN & s->owned_gpio)
        return NX_ERROR_IO;
    s->owned_gpio = 0;
    if (s->exmc) {
        if (s->exclusive && (!controller_accessible() || !peers_idle() ||
                             (EXMC_SNCTL2 & EXMC_SNCTL_NRBKEN)))
            return NX_ERROR_BUSY;
        rcu_periph_clock_disable(RCU_EXMC);
        if (RCU_AHB3EN & RCU_AHB3EN_EXMCEN)
            return NX_ERROR_IO;
        s->exmc = false;
        s->exclusive = false;
    }
    if (s->syscfg) {
        rcu_periph_clock_disable(RCU_SYSCFG);
        if (RCU_APB2EN & RCU_APB2EN_SYSCFGEN)
            return NX_ERROR_IO;
        s->syscfg = false;
    }
    s->config = NULL;
    return NX_SUCCESS;
}
static nx_external_bus_state_t state(const void* context) {
    const nx_gd_exmc_t* s = context;
    if (!s)
        return NX_EXTERNAL_BUS_UNAVAILABLE;
    if (s->live && bank_ready())
        return NX_EXTERNAL_BUS_PREPARED;
    return s->config ? NX_EXTERNAL_BUS_CLEANUP_PENDING
                     : NX_EXTERNAL_BUS_STOPPED;
}
static nx_result_t stop(void* context) {
    return nx_gd_exmc_stop(context);
}
const nx_external_bus_ops_t nx_gd_exmc_ops = {state, stop};
#ifdef NX_GD_EXMC_LCD_8080
bool nx_gd_lcd_live(const nx_gd_exmc_t* s, bool first_word) {
    return s && s->live && (first_word ? bank_ready() : bus_live());
}
#else
static bool caller_storage(const nx_gd_exmc_t* s, const void* p, size_t bytes,
                           size_t alignment) {
    return s && exmc_storage(
                    p, bytes, alignment, s, sizeof(*s), s->config,
                    sizeof(*s->config), s->config ? s->config->pins : NULL,
                    s->config ? s->config->pin_count * sizeof(*s->config->pins)
                              : 0U);
}
static nx_result_t acquire(void* context, nx_memory_window_lease_t* loan) {
    nx_gd_exmc_t* s = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!caller_storage(s, loan, sizeof(*loan),
                        _Alignof(nx_memory_window_lease_t)))
        return NX_ERROR_INVALID;
    if (!s->live || !bank_ready() || s->epoch == UINT64_MAX)
        return NX_ERROR_STATE;
    return exmc_borrow(s, &s->loan, &s->epoch, BANK_ADDRESS, BANK_BYTES, loan);
}
static nx_result_t release(void* context, nx_memory_window_lease_t* loan,
                           uint64_t epoch) {
    nx_gd_exmc_t* s = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    return exmc_return(s, &s->loan, s->live, s->epoch, BANK_ADDRESS, BANK_BYTES,
                       loan, epoch);
}
static nx_result_t geometry(const void* context,
                            nx_memory_window_geometry_t* out) {
    const nx_gd_exmc_t* s = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!caller_storage(s, out, sizeof(*out),
                        _Alignof(nx_memory_window_geometry_t)) ||
        (s->loan &&
         nx_io_dispatch_overlap(out, sizeof(*out), s->loan, sizeof(*s->loan))))
        return NX_ERROR_INVALID;
    if (!s->live || !bank_ready())
        return NX_ERROR_STATE;
    *out = (nx_memory_window_geometry_t){BANK_ADDRESS, BANK_BYTES, false};
    return NX_SUCCESS;
}
const nx_memory_window_ops_t nx_gd_exmc_window_ops = {acquire, release,
                                                      geometry};

#endif
