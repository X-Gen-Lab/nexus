/**
 * \file exti_test.cpp
 * \brief F403 AFIO, GPIO nibbles, legacy pull latch and shared EXTI lines.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "drivers/exti/exti.h"
#include "gd32f403_exti.h"
#include "gd32f403_gpio.h"
#include "gd32f403_rcu.h"
#include "gpio.h"
#include "nexus/arch/arch.h"
}
#include <gtest/gtest.h>
#include <sys/mman.h>
namespace {
bool enabled[68], pending[68], active[68], refuse_ack;
uint32_t pri[68], irq_mask;
nx_time_us_t now;
class Exti403 : public testing::Test {
  protected:
    nx_gd_exti_state_t a{}, b{};
    nx_exti_event_t ea[2]{}, eb[2]{};
    nx_gd_exti_config_t ca{GPIOB, ea, 2, NX_EXTI_BOTH, 1, 6, 5, 1};
    nx_gd_exti_config_t cb{GPIOC, eb, 2, NX_EXTI_FALLING, 2, 9, 5, 2};
    nx_gd_exti_state_t* inputs[2]{&a, &b};
    void* mmio{MAP_FAILED};
    void SetUp() override {
        mmio = mmap(reinterpret_cast<void*>(0x40000000U), 0x30000U,
                    PROT_READ | PROT_WRITE,
                    MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        ASSERT_NE(mmio, MAP_FAILED);
        for (unsigned i = 0; i < 68; ++i) {
            enabled[i] = pending[i] = active[i] = false;
            pri[i] = 11U;
        }
        irq_mask = 0;
        now = 55;
        refuse_ack = false;
        ASSERT_EQ(nx_gd403_gpio_banks_acquire(), NX_SUCCESS);
    }
    void TearDown() override {
        if (mmio == MAP_FAILED)
            return;
        refuse_ack = false;
        EXTI_INTEN &= ~GPIO_PIN_12;
        EXPECT_EQ(nx_gd_exti_close(&b), NX_SUCCESS);
        EXPECT_EQ(nx_gd_exti_close(&a), NX_SUCCESS);
        EXPECT_EQ(nx_gd403_gpio_banks_release(), NX_SUCCESS);
        munmap(mmio, 0x30000U);
    }
};
TEST_F(Exti403, LowerAndUpperInputNibblesSelectOppositePullsAndRestoreExactly) {
    const uint32_t mode_b = 0x44044444U, mode_c = 0x44444404U,
                   old_mux = 0xabcde123U;
    GPIO_CTL0(GPIOB) = mode_b;
    GPIO_CTL1(GPIOC) = mode_c;
    GPIO_OCTL(GPIOC) = GPIO_PIN_9 | GPIO_PIN_4;
    GPIO_OCTL(GPIOB) = GPIO_PIN_5;
    AFIO_EXTISS1 = old_mux;
    RCU_APB2EN |= RCU_APB2EN_AFEN;
    ASSERT_EQ(nx_gd_exti_prepare(&a, &ca), NX_SUCCESS);
    ASSERT_EQ(nx_gd_exti_prepare(&b, &cb), NX_SUCCESS);
    EXPECT_EQ((GPIO_CTL0(GPIOB) >> 24) & 15U, 8U);
    EXPECT_EQ((GPIO_CTL1(GPIOC) >> 4) & 15U, 8U);
    EXPECT_EQ(GPIO_OCTL(GPIOB), GPIO_PIN_5 | GPIO_PIN_6);
    EXPECT_EQ(GPIO_OCTL(GPIOC), GPIO_PIN_4);
    EXPECT_EQ((AFIO_EXTISS1 >> 8) & 15U, 1U);
    EXPECT_EQ((AFIO_EXTISS2 >> 4) & 15U, 2U);
    EXPECT_EQ(nx_gd_exti_close(&a), NX_SUCCESS);
    EXPECT_TRUE(enabled[EXTI5_9_IRQn]);
    EXPECT_EQ(nx_gd_exti_close(&b), NX_SUCCESS);
    EXPECT_EQ(pri[EXTI5_9_IRQn], 11U);
    EXPECT_EQ(GPIO_CTL0(GPIOB), mode_b);
    EXPECT_EQ(GPIO_CTL1(GPIOC), mode_c);
    EXPECT_EQ(GPIO_OCTL(GPIOB), GPIO_PIN_5);
    EXPECT_EQ(GPIO_OCTL(GPIOC), GPIO_PIN_9 | GPIO_PIN_4);
    EXPECT_EQ(AFIO_EXTISS1, old_mux);
    EXPECT_NE(RCU_APB2EN & RCU_APB2EN_AFEN, 0U);
}
TEST_F(Exti403, FloatingInputNeverChangesTheIndependentOutputLatch) {
    ca.pull = 0;
    GPIO_CTL0(GPIOB) = 0U;
    GPIO_OCTL(GPIOB) = GPIO_PIN_6;
    ASSERT_EQ(nx_gd_exti_prepare(&a, &ca), NX_SUCCESS);
    EXPECT_EQ((GPIO_CTL0(GPIOB) >> 24) & 15U, 4U);
    EXPECT_EQ(GPIO_OCTL(GPIOB), GPIO_PIN_6);
    GPIO_OCTL(GPIOB) = GPIO_PIN_3;
    ASSERT_EQ(nx_gd_exti_close(&a), NX_SUCCESS);
    EXPECT_EQ(GPIO_OCTL(GPIOB), GPIO_PIN_3);
}
TEST_F(Exti403, DrivenPadAndLockedMuxAreRejectedBeforeChangingOCTLOrAFIO) {
    GPIO_CTL0(GPIOB) = UINT32_C(3) << 24;
    GPIO_OCTL(GPIOB) = GPIO_PIN_6;
    EXPECT_EQ(nx_gd_exti_prepare(&a, &ca), NX_ERROR_BUSY);
    EXPECT_EQ(GPIO_CTL0(GPIOB), UINT32_C(3) << 24);
    EXPECT_EQ(GPIO_OCTL(GPIOB), GPIO_PIN_6);
    EXPECT_EQ(RCU_APB2EN & RCU_APB2EN_AFEN, 0U);
    GPIO_CTL0(GPIOB) = UINT32_C(12) << 24;
    EXPECT_EQ(nx_gd_exti_prepare(&a, &ca), NX_ERROR_BUSY);
    EXPECT_EQ(GPIO_CTL0(GPIOB), UINT32_C(12) << 24);
    GPIO_CTL0(GPIOB) = 0U;
    GPIO_LOCK(GPIOB) = GPIO_LOCK_LKK | GPIO_PIN_6;
    EXPECT_EQ(nx_gd_exti_prepare(&a, &ca), NX_ERROR_BUSY);
    EXPECT_EQ(AFIO_EXTISS1, 0U);
}
TEST_F(Exti403,
       SharedPendingSnapshotPreservesUnselectedLineAndRejectsForeignMux) {
    ASSERT_EQ(nx_gd_exti_prepare(&a, &ca), NX_SUCCESS);
    ASSERT_EQ(nx_gd_exti_prepare(&b, &cb), NX_SUCCESS);
    GPIO_ISTAT(GPIOB) = GPIO_PIN_6;
    EXTI_PD = GPIO_PIN_6 | GPIO_PIN_8 | GPIO_PIN_9;
    nx_gd_exti_dispatch(inputs, 2, GPIO_PIN_6 | GPIO_PIN_9);
    EXPECT_EQ(EXTI_PD, GPIO_PIN_8);
    nx_exti_event_t e{};
    size_t n = 0;
    ASSERT_EQ(nx_gd_exti_ops.read(&a, &e, 1, &n), NX_SUCCESS);
    EXPECT_EQ(e.edge, NX_EXTI_RISING);
    ASSERT_EQ(nx_gd_exti_ops.read(&b, &e, 1, &n), NX_SUCCESS);
    EXPECT_EQ(e.edge, NX_EXTI_FALLING);
    AFIO_EXTISS1 = 2U << 8;
    EXPECT_EQ(nx_gd_exti_close(&a), NX_ERROR_BUSY);
    EXPECT_EQ(AFIO_EXTISS1, 2U << 8);
    AFIO_EXTISS1 = 1U << 8;
    EXPECT_EQ(nx_gd_exti_close(&a), NX_SUCCESS);
}
TEST_F(Exti403,
       UnrelatedEventAlreadyUsingAnInitiallyGatedMuxKeepsItsEventSource) {
    EXTI_EVEN = GPIO_PIN_12;
    ASSERT_EQ(nx_gd_exti_prepare(&a, &ca), NX_SUCCESS);
    ASSERT_EQ(nx_gd_exti_close(&a), NX_SUCCESS);
    EXPECT_EQ(EXTI_EVEN, GPIO_PIN_12);
    EXPECT_EQ(RCU_APB2EN & RCU_APB2EN_AFEN, 0U);
}
TEST_F(Exti403, FailedW1CAndForeignLiveLineKeepTheMuxClockUntilRetry) {
    ASSERT_EQ(nx_gd_exti_prepare(&a, &ca), NX_SUCCESS);
    EXTI_PD |= GPIO_PIN_6;
    refuse_ack = true;
    EXPECT_EQ(nx_gd_exti_close(&a), NX_ERROR_IO);
    EXPECT_NE(a.config, nullptr);
    refuse_ack = false;
    EXTI_INTEN |= GPIO_PIN_12;
    EXPECT_EQ(nx_gd_exti_close(&a), NX_ERROR_BUSY);
    EXPECT_NE(RCU_APB2EN & RCU_APB2EN_AFEN, 0U);
    EXTI_INTEN &= ~GPIO_PIN_12;
    EXPECT_EQ(nx_gd_exti_close(&a), NX_SUCCESS);
    EXPECT_EQ(RCU_APB2EN & RCU_APB2EN_AFEN, 0U);
}
} /* namespace */
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return irq_mask != 0U;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t old{irq_mask};
    irq_mask = 1U;
    return old;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t old) {
    irq_mask = old.value;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return now++;
}
extern "C" void nx_arch_dsb(void) {
}
extern "C" void gd403_ack(uint32_t flags) {
    if (!refuse_ack)
        EXTI_PD &= ~flags;
}
extern "C" uint32_t gd403_enabled(IRQn_Type i) {
    return enabled[i];
}
extern "C" uint32_t gd403_pending(IRQn_Type i) {
    return pending[i];
}
extern "C" uint32_t gd403_active(IRQn_Type i) {
    return active[i];
}
extern "C" uint32_t gd403_priority(IRQn_Type i) {
    return pri[i];
}
extern "C" void gd403_enable(IRQn_Type i) {
    enabled[i] = true;
}
extern "C" void gd403_disable(IRQn_Type i) {
    enabled[i] = false;
}
extern "C" void gd403_clear(IRQn_Type i) {
    pending[i] = false;
}
extern "C" void gd403_set_priority(IRQn_Type i, uint32_t v) {
    pri[i] = v;
}
