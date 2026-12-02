/**
 * \file            pll_run.c
 * \brief           Cold bounded HXTAL/PLL transaction for reviewed run clocks
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "pll_run.h"
#include "gd32f4xx_fmc.h"
#include "gd32f4xx_pmu.h"
#include "nexus/arch/arch.h"

#if defined(NX_GD32_PLL168) && defined(GD32F407) &&                            \
    !defined(NX_GD32_PLL240) && !defined(NX_GD_PIXEL32)
#define RUN_HZ     168000000U
#define CRYSTAL_HZ 8000000U
#define RUN_APB2   84000000U
#define PLL_TARGET                                                             \
    (UINT32_C(8) | (UINT32_C(336) << 6U) | RCU_PLLSRC_HXTAL |                  \
     (UINT32_C(7) << 24U))
#elif defined(NX_GD32_PLL240) && defined(GD32F470) && !defined(NX_GD32_PLL168)
#define RUN_HZ     240000000U
#define CRYSTAL_HZ 25000000U
#define RUN_APB2   120000000U
#define PLL_TARGET                                                             \
    (UINT32_C(25) | (UINT32_C(480) << 6U) | RCU_PLLSRC_HXTAL |                 \
     (UINT32_C(10) << 24U))
#else
#error "Clock owner requires an exact reviewed GD32 run profile"
#endif

#if !defined(NEXUS_CMSIS_HOST_MODEL)
#include "nexus_config.h"
_Static_assert(NEXUS_CORE_HZ == RUN_HZ && NEXUS_CLOCK_INPUT_HZ == CRYSTAL_HZ &&
                   NEXUS_CLOCK_SOURCE_HSE == 1 && NEXUS_CLOCK_HSE_BYPASS == 0 &&
                   NEXUS_CLOCK_APB1_HZ == NX_GD32_PLL_RUN_APB1_HZ &&
                   NEXUS_CLOCK_APB2_HZ == RUN_APB2 &&
                   NEXUS_CLOCK_APB1_TIMER_HZ == NX_GD32_PLL_RUN_TIMER_HZ &&
                   NEXUS_CLOCK_APB2_TIMER_HZ == RUN_APB2 * 2U &&
                   NEXUS_CLOCK_PLL48_HZ == 48000000U &&
                   NEXUS_CLOCK_FLASH_WAIT_STATES == 0U,
               "Fixed oscillator, divider and code Flash facts must match "
               "cold System");
#endif

#define PLL_FIELDS                                                             \
    (RCU_PLL_PLLPSC | RCU_PLL_PLLN | RCU_PLL_PLLP | RCU_PLL_PLLSEL |           \
     RCU_PLL_PLLQ)
#define BUS_FIELDS  (RCU_CFG0_AHBPSC | RCU_CFG0_APB1PSC | RCU_CFG0_APB2PSC)
#define BUS_TARGET  (RCU_APB1_CKAHB_DIV4 | RCU_APB2_CKAHB_DIV2)
#define IRC_BITS    (RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB)
#define PLL_BITS    (RCU_CTL_PLLEN | RCU_CTL_PLLSTB)
#define XTAL_BITS   (RCU_CTL_HXTALEN | RCU_CTL_HXTALSTB)
#define DRIVE_BITS  (PMU_CTL_HDEN | PMU_CTL_HDS)
#define DRIVE_FLAGS (PMU_CS_HDRF | PMU_CS_HDSRF)
#define AUX_BITS                                                               \
    (RCU_CTL_PLLI2SEN | RCU_CTL_PLLSAIEN | RCU_CTL_HXTALBPS | RCU_CTL_CKMEN)
#define SOURCE_FIELDS (RCU_CFG0_SCS | RCU_CFG0_SCSS)
#define CK48_FIELDS   (RCU_ADDCTL_CK48MSEL | RCU_ADDCTL_PLL48MSEL)

static bool s_gate;
static bool s_owned;
static uint32_t s_saved_pll;
static uint32_t s_saved_ldo;

/* No timer exists before the clock transaction. Every acknowledgement has a
 * finite instruction budget. A slow or absent crystal rejects the profile. */
static bool wait_bits(volatile uint32_t* reg, uint32_t mask, uint32_t value) {
    for (uint32_t budget = 65536U; budget != 0U; --budget) {
        nx_arch_dsb();
        if ((*reg & mask) == value)
            return true;
    }
    return false;
}

#if defined(NX_GD_PIXEL32)
/* 25 MHz HXTAL / shared PLLPSC 25 * 192 / R3 / post-divider 2. */
#define PIXEL_PLL  ((UINT32_C(192) << 6) | (UINT32_C(3) << 28))
#define PIXEL_BITS (RCU_CTL_PLLSAIEN | RCU_CTL_PLLSAISTB)
static bool pixel_owned;
static uint32_t saved_pixel_pll, saved_pixel_div;
static bool pixel_ready(void) {
    return pixel_owned && (RCU_CTL & PIXEL_BITS) == PIXEL_BITS &&
           RCU_PLLSAI == PIXEL_PLL &&
           (RCU_CFG1 & RCU_CFG1_PLLSAIRDIV) == RCU_PLLSAIR_DIV2;
}
static nx_result_t pixel_start(void) {
    if ((RCU_CTL & PIXEL_BITS) || (RCU_INT & RCU_INT_PLLSAISTBIE))
        return NX_ERROR_BUSY;
    saved_pixel_pll = RCU_PLLSAI;
    saved_pixel_div = RCU_CFG1 & RCU_CFG1_PLLSAIRDIV;
    pixel_owned = true;
    if (rcu_pllsai_config(192U, 2U, 3U) != SUCCESS)
        return NX_ERROR_IO;
    rcu_tli_clock_div_config(RCU_PLLSAIR_DIV2);
    if (RCU_PLLSAI != PIXEL_PLL || (RCU_CFG1 & RCU_CFG1_PLLSAIRDIV))
        return NX_ERROR_IO;
    rcu_osci_on(RCU_PLLSAI_CK);
    return wait_bits(&RCU_CTL, PIXEL_BITS, PIXEL_BITS) ? NX_SUCCESS
                                                       : NX_ERROR_TIMEOUT;
}
static nx_result_t pixel_stop(void) {
    if (!pixel_owned)
        return NX_SUCCESS;
    rcu_osci_off(RCU_PLLSAI_CK);
    if (!wait_bits(&RCU_CTL, PIXEL_BITS, 0U))
        return NX_ERROR_IO;
    RCU_PLLSAI = saved_pixel_pll;
    RCU_CFG1 = (RCU_CFG1 & ~(uint32_t)RCU_CFG1_PLLSAIRDIV) | saved_pixel_div;
    if (RCU_PLLSAI != saved_pixel_pll ||
        (RCU_CFG1 & RCU_CFG1_PLLSAIRDIV) != saved_pixel_div)
        return NX_ERROR_IO;
    pixel_owned = false;
    return NX_SUCCESS;
}
#endif

/* Publish only the acknowledged rates within the owned clock transition. */
static void report_clock(void) {
    const uint32_t cfg = RCU_CFG0;
    const uint32_t source = cfg & RCU_CFG0_SCSS;
    const uint32_t divider = cfg & RCU_CFG0_AHBPSC;
    if ((source != RCU_SCSS_IRC16M && source != RCU_SCSS_PLLP) ||
        (divider != RCU_AHB_CKSYS_DIV1 && divider != RCU_AHB_CKSYS_DIV2)) {
        return;
    }
    const uint32_t sys = source == RCU_SCSS_PLLP ? RUN_HZ : IRC16M_VALUE;
    SystemCoreClock = divider == RCU_AHB_CKSYS_DIV2 ? sys / 2U : sys;
}

bool nx_gd32_pll_run_claimed(void) {
    return s_gate;
}

static nx_result_t release_gate(void) {
    RCU_APB1EN &= ~(uint32_t)RCU_APB1EN_PMUEN;
    if (!wait_bits(&RCU_APB1EN, RCU_APB1EN_PMUEN, 0U))
        return NX_ERROR_IO;
    s_gate = false;
    return NX_SUCCESS;
}

bool nx_gd32_pll_run_ready(void) {
    return s_owned &&
#if defined(NX_GD_PIXEL32)
           pixel_ready() &&
           (RCU_CTL & (IRC_BITS | XTAL_BITS | PLL_BITS | AUX_BITS)) ==
               (IRC_BITS | XTAL_BITS | PLL_BITS | RCU_CTL_PLLSAIEN) &&
#else
           (RCU_CTL & (IRC_BITS | XTAL_BITS | PLL_BITS | AUX_BITS)) ==
               (IRC_BITS | XTAL_BITS | PLL_BITS) &&
#endif
           (RCU_CFG0 & (SOURCE_FIELDS | BUS_FIELDS)) ==
               (RCU_CKSYSSRC_PLLP | RCU_SCSS_PLLP | BUS_TARGET) &&
           (RCU_PLL & PLL_FIELDS) == PLL_TARGET &&
           (RCU_APB1EN & RCU_APB1EN_PMUEN) != 0U &&
           (RCU_APB1RST & RCU_APB1RST_PMURST) == 0U &&
           (PMU_CTL & (PMU_CTL_LDOVS | DRIVE_BITS)) ==
               (PMU_CTL_LDOVS | DRIVE_BITS) &&
           (PMU_CS & (PMU_CS_LDOVSRF | DRIVE_FLAGS)) ==
               (PMU_CS_LDOVSRF | DRIVE_FLAGS) &&
           (RCU_CFG1 & RCU_CFG1_TIMERSEL) == 0U &&
           (RCU_PLLSSCTL & RCU_PLLSSCTL_SSCGON) == 0U &&
           (RCU_ADDCTL & CK48_FIELDS) == 0U && (FMC_WSEN & FMC_WSEN_WSEN) == 0U;
}

/* Bus dividers are global. A late USB/SDIO borrower, backup RTC using
 * divided HXTAL, or auxiliary PLL may still depend on this exact source. */
static bool consumers_idle(void) {
    return (RCU_APB1EN & ~(uint32_t)RCU_APB1EN_PMUEN) == 0U &&
           RCU_ADDAPB1EN == 0U && RCU_APB2EN == 0U && RCU_AHB2EN == 0U &&
           RCU_AHB3EN == 0U &&
           (RCU_AHB1EN & ~(uint32_t)RCU_AHB1EN_TCMSRAMEN) == 0U &&
           (RCU_BDCTL & RCU_BDCTL_RTCSRC) != RCU_RTCSRC_HXTAL_DIV_RTCDIV &&
           (RCU_CTL & (RCU_CTL_PLLI2SEN | RCU_CTL_CKMEN)) == 0U &&
#if defined(NX_GD_PIXEL32)
           (pixel_owned || !(RCU_CTL & PIXEL_BITS)) &&
#else
           !(RCU_CTL & RCU_CTL_PLLSAIEN) &&
#endif
           (RCU_INT & (RCU_INT_HXTALSTBIE | RCU_INT_PLLSTBIE)) == 0U &&
           (RCU_APB1RST & RCU_APB1RST_PMURST) == 0U;
}

nx_result_t nx_gd32_pll_run_release(void) {
    if (!s_gate)
        return NX_SUCCESS;
    if (!s_owned)
        return release_gate();
    report_clock();
    if (!consumers_idle())
        return NX_ERROR_BUSY;
#if defined(NX_GD_PIXEL32)
    nx_result_t pixel = pixel_stop();
    if (pixel != NX_SUCCESS)
        return pixel;
#endif
    /* Never disable a live source or reduce LDO drive on an unconfirmed
     * switch. Callers retain the receipt and may retry after a stuck flag. */
    if (!wait_bits(&RCU_CTL, IRC_BITS, IRC_BITS))
        return NX_ERROR_IO;
#if defined(NX_GD32_PLL168)
    /* F40x/F45x erratum §2.1.1. First acknowledge HCLK /2, then allow
     * >20 HCLK cycles before requesting IRC16M. A timed-out PLL request
     * may become live during cleanup, so a posted SCS also requires /2. */
    if ((RCU_CFG0 & RCU_CFG0_SCSS) == RCU_SCSS_PLLP ||
        (RCU_CFG0 & RCU_CFG0_SCS) == RCU_CKSYSSRC_PLLP) {
        RCU_CFG0 = (RCU_CFG0 & ~(uint32_t)RCU_CFG0_AHBPSC) | RCU_AHB_CKSYS_DIV2;
        if (!wait_bits(&RCU_CFG0, RCU_CFG0_AHBPSC, RCU_AHB_CKSYS_DIV2)) {
            report_clock();
            return NX_ERROR_IO;
        }
        for (uint32_t cycles = 0U; cycles < 32U; ++cycles) {
            nx_arch_dsb();
        }
    }
#endif
    RCU_CFG0 &= ~(uint32_t)RCU_CFG0_SCS;
    const bool irc_selected =
        wait_bits(&RCU_CFG0, SOURCE_FIELDS, RCU_SCSS_IRC16M);
    report_clock();
    if (!irc_selected)
        return NX_ERROR_IO;
    RCU_CTL &= ~(uint32_t)RCU_CTL_PLLEN;
    if (!wait_bits(&RCU_CTL, PLL_BITS, 0U))
        return NX_ERROR_IO;
    RCU_APB1EN |= RCU_APB1EN_PMUEN;
    if (!wait_bits(&RCU_APB1EN, RCU_APB1EN_PMUEN, RCU_APB1EN_PMUEN))
        return NX_ERROR_IO;
    PMU_CTL &= ~(uint32_t)DRIVE_BITS;
    if (!wait_bits(&PMU_CTL, DRIVE_BITS, 0U) ||
        !wait_bits(&PMU_CS, DRIVE_FLAGS, 0U))
        return NX_ERROR_IO;
    PMU_CTL = (PMU_CTL & ~(uint32_t)PMU_CTL_LDOVS) | s_saved_ldo;
    RCU_PLL = (RCU_PLL & ~(uint32_t)PLL_FIELDS) | s_saved_pll;
    RCU_CFG0 &= ~(uint32_t)BUS_FIELDS;
    const bool bus_restored = wait_bits(&RCU_CFG0, BUS_FIELDS, 0U);
    report_clock();
    if (!bus_restored)
        return NX_ERROR_IO;
    RCU_CTL &= ~(uint32_t)RCU_CTL_HXTALEN;
    if (!wait_bits(&RCU_CTL, XTAL_BITS, 0U) ||
        !wait_bits(&RCU_PLL, PLL_FIELDS, s_saved_pll) ||
        !wait_bits(&PMU_CTL, PMU_CTL_LDOVS, s_saved_ldo))
        return NX_ERROR_IO;
    s_owned = false;
    return release_gate();
}

/* Existing bus users can depend on the dividers even with SYSCLK at IRC16M.
 * TCMSRAM is clocked at reset and requires no APB timing contract. */
static bool cold(void) {
    return (RCU_CTL & (IRC_BITS | XTAL_BITS | PLL_BITS | AUX_BITS)) ==
               IRC_BITS &&
           (RCU_CFG0 & (SOURCE_FIELDS | BUS_FIELDS)) == 0U &&
           consumers_idle() && (RCU_APB1EN & RCU_APB1EN_PMUEN) == 0U &&
           (RCU_CFG1 & RCU_CFG1_TIMERSEL) == 0U &&
           (RCU_ADDCTL & CK48_FIELDS) == 0U &&
           (RCU_PLLSSCTL & RCU_PLLSSCTL_SSCGON) == 0U &&
           (FMC_WSEN & FMC_WSEN_WSEN) == 0U;
}

nx_platform_start_result_t nx_gd32_pll_run_start(void) {
    nx_platform_start_result_t result = {NX_ERROR_BUSY, NX_SUCCESS, 0U};
    if (s_gate) {
        result.remaining_effects = 1U;
        return result;
    }
    if (!cold())
        return result;
    /* RM §§3.3.5, 3.4.1. LDOVS changes only with PLL off, HDEN/HDS
     * change only on IRC16M or HXTAL. Preserve the original PLL/LDO fields. */
    s_gate = true;
    RCU_APB1EN |= RCU_APB1EN_PMUEN;
    if (!wait_bits(&RCU_APB1EN, RCU_APB1EN_PMUEN, RCU_APB1EN_PMUEN)) {
        result.primary = NX_ERROR_IO;
        goto rollback;
    }
    if ((PMU_CTL & (DRIVE_BITS | PMU_CTL_LDEN)) != 0U ||
        (PMU_CS & DRIVE_FLAGS) != 0U) {
        goto rollback;
    }
    s_saved_pll = RCU_PLL & PLL_FIELDS;
    s_saved_ldo = PMU_CTL & PMU_CTL_LDOVS;
    s_owned = true;
    RCU_CTL |= RCU_CTL_HXTALEN;
    result.primary = NX_ERROR_TIMEOUT;
    if (!wait_bits(&RCU_CTL, XTAL_BITS, XTAL_BITS))
        goto rollback;
    PMU_CTL |= PMU_CTL_LDOVS;
    RCU_CFG0 = (RCU_CFG0 & ~(uint32_t)BUS_FIELDS) | BUS_TARGET;
    RCU_PLL = (RCU_PLL & ~(uint32_t)PLL_FIELDS) | PLL_TARGET;
    if (!wait_bits(&PMU_CTL, PMU_CTL_LDOVS, PMU_CTL_LDOVS) ||
        !wait_bits(&RCU_CFG0, BUS_FIELDS, BUS_TARGET) ||
        !wait_bits(&RCU_PLL, PLL_FIELDS, PLL_TARGET)) {
        result.primary = NX_ERROR_IO;
        goto rollback;
    }
    RCU_CTL |= RCU_CTL_PLLEN;
    if (!wait_bits(&RCU_CTL, PLL_BITS, PLL_BITS) ||
        !wait_bits(&PMU_CS, PMU_CS_LDOVSRF, PMU_CS_LDOVSRF))
        goto rollback;
    PMU_CTL |= PMU_CTL_HDEN;
    if (!wait_bits(&PMU_CS, PMU_CS_HDRF, PMU_CS_HDRF))
        goto rollback;
    PMU_CTL |= PMU_CTL_HDS;
    if (!wait_bits(&PMU_CS, PMU_CS_HDSRF, PMU_CS_HDSRF))
        goto rollback;
    RCU_CFG0 = (RCU_CFG0 & ~(uint32_t)RCU_CFG0_SCS) | RCU_CKSYSSRC_PLLP;
    const bool pll_selected =
        wait_bits(&RCU_CFG0, SOURCE_FIELDS, RCU_CKSYSSRC_PLLP | RCU_SCSS_PLLP);
    report_clock();
    if (!pll_selected)
        goto rollback;
    nx_arch_isb();
#if defined(NX_GD_PIXEL32)
    result.primary = pixel_start();
    if (result.primary != NX_SUCCESS)
        goto rollback;
#endif
    if (!nx_gd32_pll_run_ready()) {
        result.primary = NX_ERROR_IO;
        goto rollback;
    }
    result.primary = NX_SUCCESS;
    return result;
rollback:
    result.cleanup = nx_gd32_pll_run_release();
    result.remaining_effects = s_gate ? 1U : 0U;
    return result;
}
