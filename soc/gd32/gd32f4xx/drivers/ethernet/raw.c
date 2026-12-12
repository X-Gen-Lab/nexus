/**
 * \file            raw.c
 * \brief           GD32F470ZGT6 AF11 RMII pads, MAC clocks and IRQ ownership
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/ethernet/raw.h"
#include "drivers/ethernet/layout.h"
#ifdef NX_GD32_ETH_MAGIC_WAKE
#include "drivers/ethernet/wake.h"
#endif
#include "gd32f4xx_gpio.h"
#include "nexus/arch/arch.h"
#include "system/pll240.h"
#include <string.h>

#ifndef GD32F470
#error "ENET is reviewed on the GD32F470ZGT6 software reference"
#endif

#define DATA_GATES                                                             \
    (RCU_AHB1EN_ENETEN | RCU_AHB1EN_ENETTXEN | RCU_AHB1EN_ENETRXEN)
#ifdef NX_GD32_ETH_PTP
#define MAC_GATES         (DATA_GATES | RCU_AHB1EN_ENETPTPEN)
#define MIN_BUFFER        64U
#define NX_GD32_ETH_START nx_eth_frames_mac_initialize
#else
#define MAC_GATES         DATA_GATES
#define MIN_BUFFER        1518U
#define NX_GD32_ETH_START nx_eth_mac_initialize
#endif
#define PAD_GATES (RCU_AHB1EN_PAEN | RCU_AHB1EN_PCEN | RCU_AHB1EN_PGEN)
#define SYS_GATE  RCU_APB2EN_SYSCFGEN

enum {
    PAD_GATE = 1U,
    SYSCFG_GATE = 2U,
    INTERFACE = 4U,
    MAC_GATE = 8U,
    IRQ = 16U
};
typedef struct {
    uint32_t port, pins, gate;
} pad_group_t;
static const pad_group_t groups[] = {
    {GPIOA, GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_7, RCU_AHB1EN_PAEN},
    {GPIOC, GPIO_PIN_1 | GPIO_PIN_4 | GPIO_PIN_5, RCU_AHB1EN_PCEN},
    {GPIOG, GPIO_PIN_11 | GPIO_PIN_13 | GPIO_PIN_14, RCU_AHB1EN_PGEN}};

#ifdef NX_GD32_ETH_PTP
bool nx_gd32_eth_ptp_clock_ready(void) {
    /* Rev3.5 §§27.3.6, 27.4.34–40. An external gate or rate change ends
     * the interval even if the retained seconds register still reads back. */
    const uint32_t mode = ENET_PTP_TSCTL_TMSEN | ENET_PTP_TSCTL_TMSFCU |
                          ENET_PTP_TSCTL_SCROM | ENET_PTP_TSCTL_ARFSEN;
    const uint32_t updates =
        ENET_PTP_TSCTL_TMSSTI | ENET_PTP_TSCTL_TMSSTU | ENET_PTP_TSCTL_TMSARU;
    return nx_gd32_pll240_ready() && (RCU_AHB1EN & MAC_GATES) == MAC_GATES &&
           !(RCU_AHB1RST & RCU_AHB1RST_ENETRST) &&
           (ENET_PTP_TSCTL & (mode | updates)) == mode &&
           ENET_PTP_SSINC == 20U && ENET_PTP_TSADDEND == UINT32_C(894784853);
}
#endif

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

static bool masked(volatile uint32_t* reg, uint32_t mask, uint32_t value) {
    const nx_arch_irq_state_t guard = nx_arch_irq_save();
    *reg = (*reg & ~mask) | (value & mask);
    nx_arch_dsb();
    const bool applied = (*reg & mask) == (value & mask);
    nx_arch_irq_restore(guard);
    return applied;
}

static bool pad_fields(const pad_group_t* group, nx_gd32_eth_pad_t* old,
                       bool install) {
    if (!install && !old->captured)
        return true;
    if (!(RCU_AHB1EN & group->gate))
        return false;
    const uint32_t port = group->port, pins = group->pins;
    if ((GPIO_LOCK(port) & GPIO_LOCK_LKK) && (GPIO_LOCK(port) & pins))
        return false;
    uint32_t fields = 0U, mode = 0U, af[2] = {0U}, af_mask[2] = {0U};
    for (unsigned pin = 0U; pin < 16U; ++pin) {
        if ((pins & (1U << pin)) == 0U)
            continue;
        fields |= 3U << (pin * 2U);
        mode |= 2U << (pin * 2U);
        af_mask[pin / 8U] |= 15U << (4U * (pin % 8U));
        af[pin / 8U] |= 11U << (4U * (pin % 8U));
    }
    if (install) {
        *old = (nx_gd32_eth_pad_t){GPIO_CTL(port),
                                   GPIO_OMODE(port),
                                   GPIO_OSPD(port),
                                   GPIO_PUD(port),
                                   {GPIO_AFSEL0(port), GPIO_AFSEL1(port)},
                                   true};
    }
    /* Detach the AF before changing its direction or restoring a previous mux.
     */
    if (!masked(&GPIO_CTL(port), fields, 0U))
        return false;
    bool ok =
        masked(&GPIO_AFSEL0(port), af_mask[0], install ? af[0] : old->af[0]) &&
        masked(&GPIO_AFSEL1(port), af_mask[1], install ? af[1] : old->af[1]) &&
        masked(&GPIO_OMODE(port), pins, install ? 0U : old->type) &&
        masked(&GPIO_PUD(port), fields, install ? 0U : old->pull) &&
        masked(&GPIO_OSPD(port), fields, install ? mode : old->speed) &&
        masked(&GPIO_CTL(port), fields, install ? mode : old->ctl);
    if (ok && !install)
        old->captured = false;
    return ok;
}

static bool irq_idle(void) {
    return !NVIC_GetEnableIRQ(ENET_IRQn) && !NVIC_GetPendingIRQ(ENET_IRQn) &&
           !NVIC_GetActive(ENET_IRQn);
}

static nx_result_t irq_control(nx_gd32_eth_mac_t* mac, bool enabled) {
    if (enabled) {
        /* Statistics threshold IRQs share ENET_IRQn. The raw IRQ services DMA
         * causes only. Mask all documented MSC causes after SWR and before
         * NVIC publication, leaving counter values and other bits intact. */
        const uint32_t rx = ENET_MSC_RINTMSK_RFCEIM | ENET_MSC_RINTMSK_RFAEIM |
                            ENET_MSC_RINTMSK_RGUFIM;
        const uint32_t tx = ENET_MSC_TINTMSK_TGFSCIM |
                            ENET_MSC_TINTMSK_TGFMSCIM | ENET_MSC_TINTMSK_TGFIM;
        if (!masked(&ENET_MSC_RINTMSK, rx, rx) ||
            !masked(&ENET_MSC_TINTMSK, tx, tx))
            return NX_ERROR_IO;
        NVIC_ClearPendingIRQ(ENET_IRQn);
        NVIC_SetPriority(ENET_IRQn, mac->source.priority);
        if (NVIC_GetPriority(ENET_IRQn) != mac->source.priority)
            return NX_ERROR_IO;
        NVIC_EnableIRQ(ENET_IRQn);
        nx_arch_dsb();
        return NVIC_GetEnableIRQ(ENET_IRQn) ? NX_SUCCESS : NX_ERROR_IO;
    }
    NVIC_DisableIRQ(ENET_IRQn);
    NVIC_ClearPendingIRQ(ENET_IRQn);
    nx_arch_dsb();
    nx_arch_isb();
    return irq_idle() ? NX_SUCCESS : NX_ERROR_BUSY;
}

static void pend_irq(nx_gd32_eth_mac_t* mac) {
    (void)mac;
    NVIC_SetPendingIRQ(ENET_IRQn);
}

static nx_result_t validate_wake(nx_gd32_eth_mac_t* mac,
                                 const nx_irq_wake_t* wake, uint8_t ceiling) {
    if (ceiling != mac->irq_policy.syscall_ceiling)
        return NX_ERROR_PERMISSION;
    const nx_irq_source_t source = {ENET_IRQn,
                                    (uint8_t)NVIC_GetPriority(ENET_IRQn),
                                    (uint8_t)NVIC_GetPriorityGrouping()};
    return nx_irq_wake_validate(wake, &mac->irq_policy, &source);
}

nx_result_t nx_gd32_eth_prepare(nx_gd32_eth_mac_t* mac,
                                const nx_gd32_eth_config_t* cfg,
                                nx_gd32_eth_receipt_t* receipt) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!mac || !cfg || !receipt || !cfg->regions || !cfg->storage ||
        !cfg->rx_slots || !cfg->tx_slots || !cfg->tx_descriptors ||
        !cfg->rx_descriptors || !cfg->rx_count || !cfg->tx_count ||
        cfg->rx_storage_bytes < MIN_BUFFER || cfg->rx_storage_bytes > 8191U ||
        cfg->rx_count > SIZE_MAX / cfg->rx_storage_bytes || cfg->mii ||
        cfg->checksum_offload || cfg->priority >= (1U << __NVIC_PRIO_BITS) ||
        cfg->irq_policy.kernel != NX_IRQ_KERNEL_NONE ||
        cfg->irq_policy.priority_bits != __NVIC_PRIO_BITS ||
        cfg->irq_policy.external_irq_count != 91U)
        return NX_ERROR_INVALID;
#ifdef NX_GD32_ETH_PTP
    if (!cfg->clock_domain || cfg->rx_storage_bytes % 4U ||
        cfg->rx_count * cfg->rx_storage_bytes < 1522U)
        return NX_ERROR_INVALID;
#else
    if (cfg->clock_domain)
        return NX_ERROR_INVALID;
#endif
    const nx_dma_memory_region_t* region = cfg->regions;
    if (region->begin != UINT32_C(0x20000000) || region->size != 196608U ||
        region->permissions != 3U)
        return NX_ERROR_PERMISSION;
    if (nx_dma_buffer_validate(region, 1U, cfg->storage,
                               cfg->rx_count * cfg->rx_storage_bytes, 4U,
                               NX_DMA_FROM_DEVICE) != NX_SUCCESS)
        return NX_ERROR_PERMISSION;
    if (mac->retained || receipt->effects || !nx_gd32_pll240_ready())
        return NX_ERROR_STATE;
    if ((RCU_AHB1EN & (DATA_GATES | RCU_AHB1EN_ENETPTPEN)) ||
        (RCU_AHB1RST & (RCU_AHB1RST_ENETRST | PAD_GATES)) ||
        (RCU_APB2RST & RCU_APB2RST_SYSCFGRST) || !irq_idle())
        return NX_ERROR_BUSY;

    receipt->prior_irq_priority = (uint8_t)NVIC_GetPriority(ENET_IRQn);
    receipt->added_gates = PAD_GATES & ~RCU_AHB1EN;
    receipt->effects = PAD_GATE;
    if (!masked(&RCU_AHB1EN, PAD_GATES, PAD_GATES))
        return NX_ERROR_IO;
    if (!(RCU_APB2EN & SYS_GATE)) {
        receipt->effects |= SYSCFG_GATE;
        if (!masked(&RCU_APB2EN, SYS_GATE, SYS_GATE))
            return NX_ERROR_IO;
    }
    receipt->prior_interface = SYSCFG_CFG1 & SYSCFG_CFG1_ENET_PHY_SEL;
    receipt->effects |= INTERFACE;
    if (!masked(&SYSCFG_CFG1, SYSCFG_CFG1_ENET_PHY_SEL,
                SYSCFG_CFG1_ENET_PHY_SEL))
        return NX_ERROR_IO;
    for (size_t i = 0U; i < sizeof(groups) / sizeof(groups[0]); ++i)
        if (!pad_fields(&groups[i], &receipt->pads[i], true))
            return NX_ERROR_IO;
    receipt->effects |= MAC_GATE;
    if (!masked(&RCU_AHB1EN, MAC_GATES, MAC_GATES))
        return NX_ERROR_IO;

#ifdef NX_GD32_ETH_PTP
    mac->clock_domain = cfg->clock_domain;
#endif
    mac->registers = ENET_BASE;
    mac->regions = cfg->regions;
    mac->region_count = 1U;
    mac->tx_descriptors = cfg->tx_descriptors;
    mac->rx_descriptors = cfg->rx_descriptors;
    mac->tx_slots = cfg->tx_slots;
    mac->rx_slots = cfg->rx_slots;
    mac->tx_count = cfg->tx_count;
    mac->rx_count = cfg->rx_count;
    mac->drain_timeout_us = cfg->drain_timeout_us;
    mac->hclk_hz = 240000000U;
    mac->irq_policy = cfg->irq_policy;
    mac->source = (nx_irq_source_t){ENET_IRQn, cfg->priority, 0U};
    mac->mii = false;
    mac->irq_control = irq_control;
    mac->pend_irq = pend_irq;
    mac->validate_wake = validate_wake;
    memcpy(mac->address, cfg->address, sizeof(mac->address));
    for (size_t i = 0U; i < mac->rx_count; ++i) {
        mac->rx_slots[i].data = cfg->storage + i * cfg->rx_storage_bytes;
        mac->rx_slots[i].capacity = cfg->rx_storage_bytes;
    }
    nx_time_us_t deadline;
    nx_result_t result = nx_deadline_finite_after(
        nx_time_now_us(), cfg->init_timeout_us, &deadline);
    if (result != NX_SUCCESS)
        return result;
    receipt->effects |= IRQ;
#ifdef NX_ETH_HARDWARE_COUNTERS
    mac->counters_ready = false;
#endif
    result = NX_GD32_ETH_START(mac, deadline);
#ifdef NX_ETH_HARDWARE_COUNTERS
    if (result == NX_SUCCESS)
        result = nx_gd32_eth_msc_begin(mac, deadline);
#endif
#ifdef NX_GD32_ETH_MAGIC_WAKE
    if (result == NX_SUCCESS)
        nx_gd32_eth_magic_bind(mac);
#endif
    return result;
}

nx_result_t nx_gd32_eth_close(nx_gd32_eth_mac_t* mac,
                              const nx_gd32_eth_config_t* cfg,
                              nx_gd32_eth_receipt_t* receipt) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!mac || !cfg || !receipt)
        return NX_ERROR_INVALID;
#ifdef NX_GD32_ETH_MAGIC_WAKE
    if (receipt->effects & MAC_GATE) {
        nx_time_us_t deadline;
        nx_result_t cleanup = nx_deadline_finite_after(
            nx_time_now_us(), cfg->drain_timeout_us, &deadline);
        if (cleanup == NX_SUCCESS)
            cleanup = nx_gd32_eth_magic_unbind(mac, deadline);
        if (cleanup != NX_SUCCESS)
            return cleanup;
    }
#endif
    if (receipt->effects & MAC_GATE) {
        if (mac->retained) {
            if ((RCU_AHB1EN & MAC_GATES) != MAC_GATES ||
                !nx_gd32_pll240_ready())
                return NX_ERROR_STATE;
#ifdef NX_GD32_ETH_PTP
            nx_result_t result = nx_eth_frames_mac_ops.stop(mac);
#else
            nx_result_t result = nx_eth_mac_ops.stop(mac);
#endif
            if (result != NX_SUCCESS)
                return result;
        }
        if (receipt->effects & IRQ) {
            if (!irq_idle())
                return NX_ERROR_BUSY;
            NVIC_SetPriority(ENET_IRQn, receipt->prior_irq_priority);
            if (NVIC_GetPriority(ENET_IRQn) != receipt->prior_irq_priority)
                return NX_ERROR_IO;
            receipt->effects &= (uint8_t)~IRQ;
        }
        if (!masked(&RCU_AHB1EN, MAC_GATES, 0U))
            return NX_ERROR_IO;
        receipt->effects &= (uint8_t)~MAC_GATE;
    }
    for (size_t n = sizeof(groups) / sizeof(groups[0]); n != 0U; --n)
        if (!pad_fields(&groups[n - 1U], &receipt->pads[n - 1U], false))
            return NX_ERROR_IO;
    if ((receipt->effects & INTERFACE) &&
        (!(RCU_APB2EN & SYS_GATE) ||
         !masked(&SYSCFG_CFG1, SYSCFG_CFG1_ENET_PHY_SEL,
                 receipt->prior_interface)))
        return NX_ERROR_IO;
    receipt->effects &= (uint8_t)~INTERFACE;
    if ((receipt->effects & SYSCFG_GATE) && !masked(&RCU_APB2EN, SYS_GATE, 0U))
        return NX_ERROR_IO;
    receipt->effects &= (uint8_t)~SYSCFG_GATE;
    if ((receipt->effects & PAD_GATE) &&
        !masked(&RCU_AHB1EN, receipt->added_gates, 0U))
        return NX_ERROR_IO;
    receipt->effects = 0U;
    return NX_SUCCESS;
}
