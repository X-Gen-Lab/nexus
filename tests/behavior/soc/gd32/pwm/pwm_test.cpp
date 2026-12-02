/**
 * \file            pwm_test.cpp
 * \brief           GD32 fixed PWM, shadow transfer and safe shutdown
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "drivers/pwm/pwm.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"
}
#include <cstdlib>
#include <cstring>
#include <gtest/gtest.h>
namespace {
uint32_t rcu[64], gpio[16], timer[40];
uint32_t active_duty, active_period;
bool irq, live, masked, refuse_enable, refuse_disable;
void latch_gpio() {
    uint32_t bop = gpio[0x18U / 4U];
    gpio[0x14U / 4U] = (gpio[0x14U / 4U] | (bop & 0xffffU)) & ~(bop >> 16U);
    gpio[0x18U / 4U] = 0;
}
bool tick_output() {
    if ((TIMER_CTL0(TIMER2) & TIMER_CTL0_CEN) == 0U ||
        (TIMER_CHCTL2(TIMER2) & TIMER_CHCTL2_CH0EN) == 0U ||
        ((GPIO_CTL(GPIOA) >> 12U) & 3U) != 2U)
        return false;
    const bool level = TIMER_CNT(TIMER2) < active_duty;
    if (TIMER_CNT(TIMER2) == active_period) {
        TIMER_CNT(TIMER2) = 0U;
        active_duty = TIMER_CH0CV(TIMER2);
        active_period = TIMER_CAR(TIMER2);
    } else {
        ++TIMER_CNT(TIMER2);
    }
    return level;
}
class Gd32Pwm : public testing::Test {
  protected:
    nx_gd_pwm_t port{};
    nx_pwm_port_t face{&nx_gd_pwm_ops, &port};
    nx_gd_pwm_config_t cfg{TIMER2,   GPIOA, 16000000U, 8U, 2U,
                           1000000U, 0U,    6U,        0U};
    void SetUp() override {
        std::memset(rcu, 0, sizeof rcu);
        std::memset(timer, 0, sizeof timer);
        std::memset(gpio, 0, sizeof gpio);
        irq = false;
        live = true;
        masked = false;
        refuse_enable = false;
        refuse_disable = false;
        active_duty = 0;
        active_period = 0;
        RCU_AHB1EN = RCU_AHB1EN_PAEN;
    }
    unsigned high(unsigned ticks) {
        unsigned result = 0;
        while (ticks--)
            result += tick_output() ? 1U : 0U;
        return result;
    }
};
} /* namespace */
extern "C" volatile uint32_t* nx_gd_pwm_reg(uint32_t addr) {
    latch_gpio();
    if (addr >= RCU_BASE && addr < RCU_BASE + sizeof rcu)
        return rcu + (addr - RCU_BASE) / 4U;
    if (addr >= GPIOA && addr < GPIOA + sizeof gpio)
        return gpio + (addr - GPIOA) / 4U;
    if (addr >= TIMER2 && addr < TIMER2 + sizeof timer)
        return timer + (addr - TIMER2) / 4U;
    std::abort();
}
extern "C" void nx_gd_pwm_write(volatile uint32_t* reg, uint32_t val) {
    if (reg == &TIMER_CTL0(TIMER2) && refuse_enable &&
        (val & TIMER_CTL0_CEN) != 0U)
        return;
    if (reg == &TIMER_CHCTL2(TIMER2) && refuse_disable && val == 0U)
        return;
    *reg = val;
    if (reg == &TIMER_CH0CV(TIMER2) &&
        !(TIMER_CHCTL0(TIMER2) & TIMER_CHCTL0_CH0COMSEN))
        active_duty = val;
    if (reg == &TIMER_CAR(TIMER2) && !(TIMER_CTL0(TIMER2) & TIMER_CTL0_ARSE))
        active_period = val;
    if (reg == &TIMER_SWEVG(TIMER2) && val == TIMER_SWEVG_UPG) {
        TIMER_CNT(TIMER2) = 0;
        TIMER_INTF(TIMER2) |= TIMER_INTF_UPIF;
    }
}
extern "C" bool nx_gd_pwm_irq_busy(void) {
    return irq;
}
extern "C" bool nx_gd32_system_ready(void) {
    return live;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return masked;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    auto previous = masked;
    masked = true;
    return {previous ? 1U : 0U};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t state) {
    masked = state.value != 0U;
}
extern "C" void nx_arch_dsb(void) {
}
TEST_F(Gd32Pwm, ShadowUpdateUsesNextCounterEdgeAndZeroFullRemainConstant) {
    ASSERT_EQ(nx_gd_pwm_prepare(&port, &cfg), NX_SUCCESS);
    EXPECT_EQ(TIMER_PSC(TIMER2), 15U);
    EXPECT_EQ(TIMER_CAR(TIMER2), 7U);
    ASSERT_EQ(nx_pwm_port_start(&face), NX_SUCCESS);
    EXPECT_EQ(high(3), 2U);
    ASSERT_EQ(nx_pwm_port_set(&face, 8U, 8U), NX_SUCCESS);
    EXPECT_EQ(high(5), 0U);
    EXPECT_EQ(high(8), 8U);
    ASSERT_EQ(nx_pwm_port_set(&face, 8U, 0U), NX_SUCCESS);
    EXPECT_EQ(high(8), 8U);
    EXPECT_EQ(high(8), 0U);
    EXPECT_EQ(nx_pwm_port_set(&face, 7U, 3U), NX_ERROR_STATE);
    EXPECT_EQ(nx_pwm_port_set(&face, 8U, 9U), NX_ERROR_INVALID);
    nx_pwm_state_t observed{};
    ASSERT_EQ(nx_pwm_port_state(&face, &observed), NX_SUCCESS);
    EXPECT_EQ(observed.duty_ticks, 0U);
    EXPECT_EQ(observed.tick_hz, 1000000U);
    EXPECT_TRUE(observed.running);
}
TEST_F(Gd32Pwm, StopsLowAndRestoresPadNeighborBitsAndGate) {
    GPIO_AFSEL0(GPIOA) = 0x08765432U;
    GPIO_PUD(GPIOA) = 0x10401000U;
    GPIO_OCTL(GPIOA) = GPIO_PIN_2 | GPIO_PIN_6;
    RCU_APB1EN = RCU_APB1EN_TIMER1EN | RCU_APB1EN_TIMER4EN;
    ASSERT_EQ(nx_gd_pwm_prepare(&port, &cfg), NX_SUCCESS);
    ASSERT_EQ(nx_pwm_port_start(&face), NX_SUCCESS);
    ASSERT_EQ(nx_pwm_port_stop(&face), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL(GPIOA) & (3U << 12U), 1U << 12U);
    EXPECT_EQ(GPIO_OCTL(GPIOA), GPIO_PIN_2);
    EXPECT_EQ(TIMER_CTL0(TIMER2) & TIMER_CTL0_CEN, 0U);
    ASSERT_EQ(nx_gd_pwm_close(&port), NX_SUCCESS);
    EXPECT_EQ(GPIO_AFSEL0(GPIOA), 0x08765432U);
    EXPECT_EQ(GPIO_PUD(GPIOA), 0x10401000U);
    EXPECT_EQ(GPIO_OCTL(GPIOA), GPIO_PIN_2 | GPIO_PIN_6);
    EXPECT_EQ(RCU_APB1EN, RCU_APB1EN_TIMER1EN | RCU_APB1EN_TIMER4EN);
    ASSERT_EQ(nx_gd_pwm_prepare(&port, &cfg), NX_SUCCESS);
}
TEST_F(Gd32Pwm, GatedForeignTimerPadLockAndActiveOutputRefuseBeforeDriving) {
    irq = true;
    EXPECT_EQ(nx_gd_pwm_prepare(&port, &cfg), NX_ERROR_BUSY);
    irq = false;
    TIMER_SMCFG(TIMER2) = 1U;
    EXPECT_EQ(nx_gd_pwm_prepare(&port, &cfg), NX_ERROR_BUSY);
    EXPECT_EQ(TIMER_SMCFG(TIMER2), 1U);
    EXPECT_EQ(RCU_APB1EN, 0U);
    TIMER_SMCFG(TIMER2) = 0U;
    GPIO_LOCK(GPIOA) = GPIO_LOCK_LKK | GPIO_PIN_6;
    EXPECT_EQ(nx_gd_pwm_prepare(&port, &cfg), NX_ERROR_BUSY);
    GPIO_LOCK(GPIOA) = 0U;
    GPIO_CTL(GPIOA) = 1U << 12U;
    GPIO_OCTL(GPIOA) = GPIO_PIN_6;
    EXPECT_EQ(nx_gd_pwm_prepare(&port, &cfg), NX_ERROR_BUSY);
    EXPECT_EQ(GPIO_OCTL(GPIOA), GPIO_PIN_6);
    EXPECT_EQ(RCU_APB1EN, 0U);
}
TEST_F(Gd32Pwm, ReadbackFailuresParkOutputAndRetainRetryableOwnership) {
    ASSERT_EQ(nx_gd_pwm_prepare(&port, &cfg), NX_SUCCESS);
    refuse_enable = true;
    EXPECT_EQ(nx_pwm_port_start(&face), NX_ERROR_IO);
    EXPECT_EQ(GPIO_CTL(GPIOA) & (3U << 12U), 1U << 12U);
    refuse_enable = false;
    ASSERT_EQ(nx_pwm_port_start(&face), NX_SUCCESS);
    refuse_disable = true;
    EXPECT_EQ(nx_gd_pwm_close(&port), NX_ERROR_IO);
    EXPECT_TRUE(port.gate);
    EXPECT_EQ(GPIO_OCTL(GPIOA) & GPIO_PIN_6, 0U);
    refuse_disable = false;
    EXPECT_EQ(nx_gd_pwm_close(&port), NX_SUCCESS);
    EXPECT_FALSE(port.gate);
}
TEST_F(Gd32Pwm, ExternalChannelDisableAndOutputAliasCannotProduceSuccess) {
    ASSERT_EQ(nx_gd_pwm_prepare(&port, &cfg), NX_SUCCESS);
    ASSERT_EQ(nx_pwm_port_start(&face), NX_SUCCESS);
    TIMER_CHCTL2(TIMER2) = 0U;
    nx_pwm_state_t out{};
    EXPECT_EQ(nx_pwm_port_state(&face, &out), NX_ERROR_STATE);
    EXPECT_EQ(nx_pwm_port_start(&face), NX_ERROR_STATE);
    EXPECT_EQ(nx_pwm_port_set(&face, 8U, 3U), NX_ERROR_STATE);
    auto* mapped = reinterpret_cast<nx_pwm_state_t*>(
        const_cast<uint32_t*>(&TIMER_CTL0(TIMER2)));
    EXPECT_EQ(nx_pwm_port_state(&face, mapped), NX_ERROR_INVALID);
}

TEST_F(Gd32Pwm, MaximumPeriodKeepsFullDutyInsideTheSixteenBitCompareRegister) {
    cfg.period_ticks = 65535U;
    cfg.duty_ticks = 65535U;
    ASSERT_EQ(nx_gd_pwm_prepare(&port, &cfg), NX_SUCCESS);
    ASSERT_EQ(nx_pwm_port_start(&face), NX_SUCCESS);
    EXPECT_EQ(TIMER_CAR(TIMER2), 65534U);
    EXPECT_EQ(TIMER_CH0CV(TIMER2), 65535U);
    EXPECT_EQ(high(65535U), 65535U);
    ASSERT_EQ(nx_gd_pwm_close(&port), NX_SUCCESS);
    cfg.period_ticks = 65536U;
    EXPECT_EQ(nx_gd_pwm_prepare(&port, &cfg), NX_ERROR_INVALID);
    EXPECT_EQ(RCU_APB1EN, 0U);
}
