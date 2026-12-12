/**
 * \file quad.c
 * \brief GD32F450/F470 SPI5 single and quad SDR transactions, software CS.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "drivers/spi_quad/quad.h"
#include "dispatch_checks.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "nexus/arch/arch.h"

#define CS GPIO_PIN_8
#define BUS_PADS                                                               \
    (GPIO_PIN_10 | GPIO_PIN_11 | GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_14)
#define ALL_PADS (BUS_PADS | CS)
/* CTL/PUD/OSPD have two bits per pad. AFSEL1 starts at PG8. */
#define FIELDS    UINT32_C(0x3ff30000)
#define MODES     UINT32_C(0x2aa10000)
#define SPEED     UINT32_C(0x2aa20000)
#define AF_FIELDS UINT32_C(0x0fffff00)
#define AF5_BUS   UINT32_C(0x05555500)
#define ERRORS                                                                 \
    (SPI_STAT_CONFERR | SPI_STAT_RXORERR | SPI_STAT_FERR | SPI_STAT_CRCERR)
#define IDLE_MASK (SPI_STAT_TBE | SPI_STAT_TRANS)
#define CONTROL                                                                \
    (SPI_CTL0_MSTMOD | SPI_CTL0_SWNSSEN | SPI_CTL0_SWNSS | SPI_CTL0_SPIEN |    \
     SPI_PSC_16)

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static bool bank(void) {
    return (RCU_AHB1EN & RCU_AHB1EN_PGEN) && !(RCU_AHB1RST & RCU_AHB1RST_PGRST);
}
static bool unlocked(void) {
    return !(GPIO_LOCK(GPIOG) & GPIO_LOCK_LKK) ||
           !(GPIO_LOCK(GPIOG) & ALL_PADS);
}
static bool live(void) {
    return bank() && (RCU_APB2EN & RCU_APB2EN_SPI5EN) &&
           !(RCU_APB2RST & RCU_APB2RST_SPI5RST);
}
static bool update(volatile uint32_t* field, uint32_t mask, uint32_t value) {
    *field = (*field & ~mask) | value;
    nx_arch_dsb();
    return (*field & mask) == value;
}
static bool known(uint32_t field, uint32_t mask, uint32_t own, uint32_t old) {
    const uint32_t actual = field & mask;
    return actual == own || actual == old;
}
static bool pins(void) {
    return (GPIO_CTL(GPIOG) & FIELDS) == MODES &&
           !(GPIO_OMODE(GPIOG) & ALL_PADS) && !(GPIO_PUD(GPIOG) & FIELDS) &&
           (GPIO_OSPD(GPIOG) & FIELDS) == SPEED &&
           (GPIO_AFSEL1(GPIOG) & AF_FIELDS) == AF5_BUS;
}
static bool chip_select(bool high) {
    GPIO_BOP(GPIOG) = high ? CS : (CS << 16U);
    nx_arch_dsb();
    return ((GPIO_OCTL(GPIOG) & CS) != 0U) == high;
}
static bool cold(void) {
    return SPI_CTL0(SPI5) == 0U && SPI_CTL1(SPI5) == 0U &&
           SPI_QCTL(SPI5) == 0U && !(SPI_I2SCTL(SPI5) & SPI_I2SCTL_I2SSEL) &&
           (SPI_STAT(SPI5) & (IDLE_MASK | SPI_STAT_RBNE | ERRORS)) ==
               SPI_STAT_TBE;
}
static bool reset(nx_gd_quad_t* owner) {
    if (!bank() || !(RCU_APB2EN & RCU_APB2EN_SPI5EN) ||
        ((RCU_APB2RST & RCU_APB2RST_SPI5RST) && !owner->resetting))
        return false;
    rcu_periph_reset_enable(RCU_SPI5RST);
    nx_arch_dsb();
    if (!(RCU_APB2RST & RCU_APB2RST_SPI5RST))
        return false;
    owner->resetting = true;
    rcu_periph_reset_disable(RCU_SPI5RST);
    nx_arch_dsb();
    if (!live())
        return false;
    owner->resetting = false;
    return cold();
}
nx_result_t nx_gd_quad_prepare(nx_gd_quad_t* p, const nx_gd_quad_config_t* c) {
    if (!c || !p || c->registers != SPI5 || c->gpio != GPIOG ||
        c->clock_hz != 16000000U || c->max_hz != 1000000U)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (p->config || !bank() || !unlocked() || (GPIO_CTL(GPIOG) & FIELDS) ||
        (RCU_APB2EN & RCU_APB2EN_SPI5EN) || (RCU_APB2RST & RCU_APB2RST_SPI5RST))
        return NX_ERROR_BUSY;
    p->config = c;
    rcu_periph_clock_enable(RCU_SPI5);
    nx_arch_dsb();
    if (!(RCU_APB2EN & RCU_APB2EN_SPI5EN))
        return NX_ERROR_IO;
    p->gate = true;
    if (!reset(p))
        return NX_ERROR_IO;
    p->mode = GPIO_CTL(GPIOG) & FIELDS;
    p->gpio.saved.type = GPIO_OMODE(GPIOG) & ALL_PADS;
    p->gpio.saved.speed = GPIO_OSPD(GPIOG) & FIELDS;
    p->gpio.saved.pull = GPIO_PUD(GPIOG) & FIELDS;
    p->gpio.saved.af = GPIO_AFSEL1(GPIOG) & AF_FIELDS;
    p->output = GPIO_OCTL(GPIOG) & CS;
    p->pads = true;
    if (!chip_select(true) || !update(&GPIO_OMODE(GPIOG), ALL_PADS, 0U) ||
        !update(&GPIO_OSPD(GPIOG), FIELDS, SPEED) ||
        !update(&GPIO_PUD(GPIOG), FIELDS, 0U) ||
        !update(&GPIO_AFSEL1(GPIOG), AF_FIELDS, AF5_BUS) ||
        !update(&GPIO_CTL(GPIOG), FIELDS, MODES))
        return NX_ERROR_IO;
    p->ready = true;
    return NX_SUCCESS;
}
/* Change both direction bits in one idle register write. This avoids briefly
 * driving all four lines while transitioning from single wire to quad read. */
static bool direction(nx_gd_quad_t* owner, uint32_t mode) {
    (void)owner;
    SPI_QCTL(SPI5) = mode;
    nx_arch_dsb();
    return SPI_QCTL(SPI5) == mode;
}
static bool withdraw_pads(nx_gd_quad_t* owner) {
    (void)owner;
    return pins() && chip_select(true);
}
#define GD_QUAD_SPI         SPI5
#define GD_QUAD_GPIO        GPIOG
#define GD_QUAD_SINGLE_MODE 0U
#include "gd_quad_impl.h"

static bool restorable(const nx_gd_quad_t* p) {
    return known(GPIO_CTL(GPIOG), FIELDS, MODES, p->mode) &&
           known(GPIO_AFSEL1(GPIOG), AF_FIELDS, AF5_BUS, p->gpio.saved.af) &&
           known(GPIO_PUD(GPIOG), FIELDS, 0U, p->gpio.saved.pull) &&
           known(GPIO_OSPD(GPIOG), FIELDS, SPEED, p->gpio.saved.speed) &&
           known(GPIO_OMODE(GPIOG), ALL_PADS, 0U, p->gpio.saved.type);
}
nx_result_t nx_gd_quad_close(nx_gd_quad_t* p) {
    if (!p)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!p->config)
        return NX_SUCCESS;
    if (p->active)
        return NX_ERROR_BUSY;
    if (p->resetting && !reset(p))
        return NX_ERROR_IO;
    if (p->pads) {
        if (!live() || !unlocked() || !restorable(p))
            return NX_ERROR_BUSY;
        if (!cold() || p->fault) {
            if (!quiesce(p))
                return NX_ERROR_IO;
            p->fault = false;
        }
        if (!update(&GPIO_CTL(GPIOG), FIELDS, p->mode) ||
            !chip_select(p->output != 0U) ||
            !update(&GPIO_AFSEL1(GPIOG), AF_FIELDS, p->gpio.saved.af) ||
            !update(&GPIO_OSPD(GPIOG), FIELDS, p->gpio.saved.speed) ||
            !update(&GPIO_OMODE(GPIOG), ALL_PADS, p->gpio.saved.type) ||
            !update(&GPIO_PUD(GPIOG), FIELDS, p->gpio.saved.pull))
            return NX_ERROR_IO;
        p->pads = false;
    }
    if (p->gate) {
        if (!reset(p))
            return NX_ERROR_IO;
        rcu_periph_clock_disable(RCU_SPI5);
        nx_arch_dsb();
        if (RCU_APB2EN & RCU_APB2EN_SPI5EN)
            return NX_ERROR_IO;
    }
    *p = (nx_gd_quad_t){0};
    return NX_SUCCESS;
}
