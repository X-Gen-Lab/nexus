/**
 * \file            clock_168.c
 * \brief           F403ZET6 cold PLL1 and system PLL ownership
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "clock_168.h"

#include "gd32f403_fmc.h"
#include "gd32f403_pmu.h"
#include "gd32f403_rcu.h"
#include "nexus/arch/arch.h"
#if defined(__arm__)
#include "nexus_config.h"
_Static_assert(NEXUS_CLOCK_SOURCE_HSE == 1 && NEXUS_CLOCK_HSE_BYPASS == 0 &&
                   NEXUS_CLOCK_INPUT_HZ == HXTAL_VALUE &&
                   NEXUS_CORE_HZ == NX_GD403_PLL168_HZ &&
                   NEXUS_CLOCK_APB1_HZ == NX_GD403_PLL168_HZ / 2U &&
                   NEXUS_CLOCK_APB2_HZ == NX_GD403_PLL168_HZ &&
                   NEXUS_CLOCK_APB1_TIMER_HZ == NX_GD403_PLL168_HZ &&
                   NEXUS_CLOCK_APB2_TIMER_HZ == NX_GD403_PLL168_HZ &&
                   NEXUS_CLOCK_FLASH_WAIT_STATES == 0U,
               "F403 cold PLL facts must match the reviewed clock recipe");
#endif

#define IRC_READY (RCU_CTL_IRC8MEN | RCU_CTL_IRC8MSTB)
#define HXTAL_ON  (RCU_CTL_HXTALEN | RCU_CTL_HXTALSTB)
#define PLL1_ON   (RCU_CTL_PLL1EN | RCU_CTL_PLL1STB)
#define PLL_ON    (RCU_CTL_PLLEN | RCU_CTL_PLLSTB)
#define RUN_CTL   (IRC_READY | HXTAL_ON | PLL1_ON | PLL_ON)
#define CFG0_PLL                                                               \
    (RCU_CFG0_PLLSEL | RCU_CFG0_PLLMF | RCU_CFG0_PLLMF_4 | RCU_CFG0_PLLMF_5)
#define CFG0_BUS (RCU_CFG0_AHBPSC | RCU_CFG0_APB1PSC | RCU_CFG0_APB2PSC)
#define CFG0_RUN (RCU_APB1_CKAHB_DIV2 | RCU_PLLSRC_HXTAL_IRC48M | RCU_PLL_MUL42)
#define CFG1_PLL                                                               \
    (RCU_CFG1_PLLPRESEL | RCU_CFG1_PREDV0SEL | RCU_CFG1_PLL1MF |               \
     RCU_CFG1_PREDV1 | RCU_CFG1_PREDV0)
#define CFG1_RUN                                                               \
    (RCU_PLLPRESRC_HXTAL | RCU_PREDV0SRC_CKPLL1 | RCU_PLL1_MUL8 |              \
     RCU_PREDV1_DIV5 | RCU_PREDV0_DIV10)
#define PMU_DRIVE (PMU_CTL_HDEN | PMU_CTL_HDS)
#define PMU_RUN   (PMU_CTL_LDOVS | PMU_DRIVE)
#define PMU_READY (PMU_CS_LDOVSRF | PMU_CS_HDRF | PMU_CS_HDSRF)

#define PLL2_USED (RCU_CTL_PLL2EN | RCU_CTL_PLL2STB)

typedef enum { CLOCK_IDLE, PMU_GATE, CLOCK_OWNED } clock_owner_t;
static clock_owner_t s_owner;
static uint32_t s_cfg0, s_cfg1, s_voltage;

static bool wait_bits(const volatile uint32_t* reg, uint32_t mask,
                      uint32_t value) {
    nx_arch_dsb();
    for (uint32_t i = 0U; i < HXTAL_STARTUP_TIMEOUT; ++i) {
        if ((*reg & mask) == value) {
            return true;
        }
    }
    return false;
}

static void write_voltage(uint32_t bits) {
    /* WURST and STBRST are write-one commands in the same register. */
    const uint32_t mask = PMU_RUN | PMU_CTL_WURST | PMU_CTL_STBRST;
    PMU_CTL = (PMU_CTL & ~mask) | bits;
}

bool nx_gd403_clock_168_held(void) {
    return s_owner != CLOCK_IDLE;
}

static bool cold_consumers(uint32_t allowed_pmu_gate) {
    const uint32_t ahb_sleep = RCU_AHBEN_SRAMSPEN | RCU_AHBEN_FMCSPEN;
    const uint32_t ready_irqs =
        RCU_INT_HXTALSTBIE | RCU_INT_PLLSTBIE | RCU_INT_PLL1STBIE;
    const uint32_t rtc = RCU_BDCTL_RTCEN | RCU_BDCTL_RTCSRC;
    return (RCU_APB1EN & ~allowed_pmu_gate) == 0U && RCU_APB2EN == 0U &&
           (RCU_AHBEN & ~ahb_sleep) == 0U &&
           (RCU_CFG0 & RCU_CFG0_CKOUT0SEL) == RCU_CKOUT0SRC_NONE &&
           (RCU_INT & ready_irqs) == 0U &&
           (RCU_BDCTL & rtc) != (RCU_BDCTL_RTCEN | RCU_RTCSRC_HXTAL_DIV_128);
}

static bool clock_prepared(void) {
    const uint32_t clock_mask =
        RUN_CTL | RCU_CTL_HXTALBPS | RCU_CTL_CKMEN | PLL2_USED;
    return (RCU_CTL & clock_mask) == RUN_CTL &&
           (RCU_CFG0 & (CFG0_BUS | CFG0_PLL)) == CFG0_RUN &&
           (RCU_CFG1 & CFG1_PLL) == CFG1_RUN &&
           (RCU_APB1EN & RCU_APB1EN_PMUEN) != 0U &&
           (RCU_APB1RST & RCU_APB1RST_PMURST) == 0U &&
           (PMU_CTL & PMU_RUN) == PMU_RUN &&
           (PMU_CS & PMU_READY) == PMU_READY &&
           (FMC_WSEN & FMC_WSEN_WSEN) == 0U;
}

bool nx_gd403_clock_168_ready(void) {
    const uint32_t source = RCU_CFG0_SCS | RCU_CFG0_SCSS;
    return (RCU_CFG0 & source) == (RCU_CKSYSSRC_PLL | RCU_SCSS_PLL) &&
           clock_prepared();
}

nx_result_t nx_gd403_clock_168_start(void) {
    const uint32_t foreign = RCU_CTL_HXTALBPS | RCU_CTL_CKMEN | PLL2_USED |
                             HXTAL_ON | PLL1_ON | PLL_ON;
    if (nx_gd403_clock_168_held() || (RCU_CTL & foreign) != 0U ||
        (FMC_WSEN & FMC_WSEN_WSEN) != 0U || !cold_consumers(0U) ||
        (RCU_APB1RST & RCU_APB1RST_PMURST) != 0U) {
        return NX_ERROR_BUSY;
    }
    rcu_periph_clock_enable(RCU_PMU);
    s_owner = PMU_GATE;
    nx_arch_dsb();
    if ((RCU_APB1EN & RCU_APB1EN_PMUEN) == 0U) {
        return NX_ERROR_IO;
    }
    const uint32_t control = PMU_CTL;
    if ((control & PMU_DRIVE) != 0U) {
        return NX_ERROR_BUSY;
    }
    s_voltage = control & PMU_CTL_LDOVS;
    s_cfg0 = RCU_CFG0 & (CFG0_BUS | CFG0_PLL);
    s_cfg1 = RCU_CFG1 & CFG1_PLL;
    s_owner = CLOCK_OWNED;

    rcu_osci_on(RCU_HXTAL);
    if (!wait_bits(&RCU_CTL, HXTAL_ON, HXTAL_ON)) {
        return NX_ERROR_TIMEOUT;
    }
    if ((RCU_CTL & PLL2_USED) != 0U) {
        return NX_ERROR_BUSY;
    }
    write_voltage(PMU_LDOVS_HIGH);
    /* HXTAL / 5 × PLL1 8 / 10 gives 4 MHz to the system PLL × 42. */
    RCU_CFG1 = (RCU_CFG1 & ~(uint32_t)CFG1_PLL) | CFG1_RUN;
    RCU_CFG0 = (RCU_CFG0 & ~(uint32_t)(CFG0_BUS | CFG0_PLL)) | CFG0_RUN;
    nx_arch_dsb();
    if ((RCU_CFG0 & (CFG0_BUS | CFG0_PLL)) != CFG0_RUN ||
        (RCU_CFG1 & CFG1_PLL) != CFG1_RUN ||
        (PMU_CTL & PMU_RUN) != PMU_LDOVS_HIGH) {
        return NX_ERROR_IO;
    }
    rcu_osci_on(RCU_PLL1_CK);
    if (!wait_bits(&RCU_CTL, PLL1_ON, PLL1_ON)) {
        return NX_ERROR_TIMEOUT;
    }
    rcu_osci_on(RCU_PLL_CK);
    if (!wait_bits(&RCU_CTL, PLL_ON, PLL_ON) ||
        !wait_bits(&PMU_CS, PMU_CS_LDOVSRF, PMU_CS_LDOVSRF)) {
        return NX_ERROR_TIMEOUT;
    }
    write_voltage(PMU_LDOVS_HIGH | PMU_CTL_HDEN);
    if (!wait_bits(&PMU_CS, PMU_CS_HDRF, PMU_CS_HDRF)) {
        return NX_ERROR_TIMEOUT;
    }
    write_voltage(PMU_RUN);
    if (!wait_bits(&PMU_CS, PMU_CS_HDSRF, PMU_CS_HDSRF)) {
        return NX_ERROR_TIMEOUT;
    }
    if (!clock_prepared() ||
        (RCU_CFG0 & (RCU_CFG0_SCS | RCU_CFG0_SCSS)) != RCU_SCSS_IRC8M) {
        return NX_ERROR_IO;
    }
    rcu_system_clock_source_config(RCU_CKSYSSRC_PLL);
    if (!wait_bits(&RCU_CFG0, RCU_CFG0_SCSS, RCU_SCSS_PLL)) {
        return NX_ERROR_TIMEOUT;
    }
    SystemCoreClock = NX_GD403_PLL168_HZ;
    nx_arch_isb();
    return nx_gd403_clock_168_ready() ? NX_SUCCESS : NX_ERROR_IO;
}

static void settle(uint32_t loops) {
    for (volatile uint32_t i = 0U; i < loops; ++i) {
    }
}

static bool publish_hclk(uint32_t cfg, uint32_t level) {
    const uint32_t source = cfg & RCU_CFG0_SCSS;
    if (source != RCU_SCSS_PLL && source != RCU_SCSS_IRC8M) {
        return false;
    }
    SystemCoreClock =
        (source == RCU_SCSS_PLL ? NX_GD403_PLL168_HZ : IRC8M_VALUE) >> level;
    nx_arch_isb();
    return true;
}

/** \brief Follow the F403 SPL's Vcore-preserving staged descent from PLL. */
static nx_result_t restore_irc8(void) {
    static const uint32_t dividers[] = {RCU_AHB_CKSYS_DIV1, RCU_AHB_CKSYS_DIV2,
                                        RCU_AHB_CKSYS_DIV4, RCU_AHB_CKSYS_DIV8,
                                        RCU_AHB_CKSYS_DIV16};
    const uint32_t cfg = RCU_CFG0;
    uint32_t level = 0U;
    while (level < 4U && dividers[level] != (cfg & RCU_CFG0_AHBPSC)) {
        ++level;
    }
    if ((RCU_CTL & IRC_READY) != IRC_READY ||
        dividers[level] != (cfg & RCU_CFG0_AHBPSC) ||
        !publish_hclk(cfg, level)) {
        return NX_ERROR_IO;
    }
    if ((cfg & (RCU_CFG0_SCS | RCU_CFG0_SCSS)) != RCU_SCSS_IRC8M) {
        settle(0x50U);
        for (; level < 4U; ++level) {
            rcu_ahb_clock_config(dividers[level + 1U]);
            if (!wait_bits(&RCU_CFG0, RCU_CFG0_AHBPSC, dividers[level + 1U])) {
                return NX_ERROR_IO;
            }
            if (!publish_hclk(RCU_CFG0, level + 1U)) {
                return NX_ERROR_IO;
            }
            settle(0x50U);
        }
    }
    rcu_system_clock_source_config(RCU_CKSYSSRC_IRC8M);
    const uint32_t source_mask = RCU_CFG0_SCS | RCU_CFG0_SCSS;
    const bool accepted = wait_bits(&RCU_CFG0, source_mask, RCU_SCSS_IRC8M);
    const uint32_t readback = RCU_CFG0;
    if ((readback & RCU_CFG0_AHBPSC) != dividers[level] ||
        !publish_hclk(readback, level) || !accepted ||
        (readback & source_mask) != RCU_SCSS_IRC8M) {
        return NX_ERROR_IO;
    }
    settle(2000U);
    return NX_SUCCESS;
}

nx_result_t nx_gd403_clock_168_release(void) {
    if (s_owner == CLOCK_OWNED) {
        if (!cold_consumers(RCU_APB1EN_PMUEN) || (RCU_CTL & PLL2_USED) != 0U) {
            return NX_ERROR_BUSY;
        }
        const nx_result_t restored = restore_irc8();
        if (restored != NX_SUCCESS) {
            return restored;
        }
        rcu_osci_off(RCU_PLL_CK);
        if (!wait_bits(&RCU_CTL, PLL_ON, 0U)) {
            return NX_ERROR_IO;
        }
        rcu_osci_off(RCU_PLL1_CK);
        if (!wait_bits(&RCU_CTL, PLL1_ON, 0U)) {
            return NX_ERROR_IO;
        }
        rcu_osci_off(RCU_HXTAL);
        if (!wait_bits(&RCU_CTL, HXTAL_ON, 0U)) {
            return NX_ERROR_IO;
        }
        RCU_CFG0 = (RCU_CFG0 & ~(uint32_t)(CFG0_BUS | CFG0_PLL)) | s_cfg0;
        RCU_CFG1 = (RCU_CFG1 & ~(uint32_t)CFG1_PLL) | s_cfg1;
        nx_arch_dsb();
        if ((RCU_CFG0 & CFG0_BUS) != (s_cfg0 & CFG0_BUS)) {
            return NX_ERROR_IO;
        }
        SystemCoreClock = IRC8M_VALUE;
        nx_arch_isb();
        if ((RCU_APB1EN & RCU_APB1EN_PMUEN) == 0U ||
            (RCU_APB1RST & RCU_APB1RST_PMURST) != 0U) {
            return NX_ERROR_IO;
        }
        write_voltage(s_voltage);
        nx_arch_dsb();
        if ((RCU_CFG0 & (CFG0_BUS | CFG0_PLL)) != s_cfg0 ||
            (RCU_CFG1 & CFG1_PLL) != s_cfg1 ||
            (PMU_CTL & PMU_RUN) != s_voltage ||
            !wait_bits(&PMU_CS, PMU_CS_HDRF | PMU_CS_HDSRF, 0U)) {
            return NX_ERROR_IO;
        }
        s_owner = PMU_GATE;
    }
    if (s_owner == PMU_GATE) {
        rcu_periph_clock_disable(RCU_PMU);
        nx_arch_dsb();
        if ((RCU_APB1EN & RCU_APB1EN_PMUEN) != 0U) {
            return NX_ERROR_IO;
        }
        s_owner = CLOCK_IDLE;
    }
    return NX_SUCCESS;
}
