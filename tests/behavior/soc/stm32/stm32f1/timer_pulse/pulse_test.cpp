/**
 * \file            pulse_test.cpp
 * \brief           Check hardware one-pulse admission, completion and stop.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/timer_pulse/instance.h"
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
constexpr uintptr_t peripheral = 0x40000000U;
constexpr size_t peripheral_size = 0x24000U;
constexpr uint32_t pad_mask = 0xFU << 24U;
constexpr uint32_t pad_idle = 2U << 24U;
constexpr uint32_t pad_alt = 0xAU << 24U;
constexpr uint32_t pin = 1U << 6U;
constexpr uint32_t lead_pin = 1U << 8U;
constexpr uint32_t pulse_cr1 = TIM_CR1_OPM | TIM_CR1_URS;
constexpr uint32_t trigger_itr0 = TIM_SMCR_SMS_2 | TIM_SMCR_SMS_1;
struct Vector {
    uint32_t enabled;
    uint32_t pending;
    uint32_t priority;
};
Vector vector;
Vector leader_vector;
bool block_pad;
bool block_trigger_withdrawal;
bool fail_irq_enable;
bool fail_irq_clear;
bool system_live;
nx_time_us_t now;
unsigned trgo_edges;

Vector& checked_vector(IRQn_Type irq) {
    EXPECT_TRUE(irq == TIM3_IRQn || irq == TIM1_UP_IRQn);
    return irq == TIM1_UP_IRQn ? leader_vector : vector;
}

void master_edge() {
    ++trgo_edges;
    if ((RCC->APB1ENR & RCC_APB1ENR_TIM3EN) != 0U &&
        TIM3->SMCR == trigger_itr0) {
        TIM3->CR1 |= TIM_CR1_CEN;
        TIM3->SR |= TIM_SR_TIF;
    }
}

bool timer_tick(TIM_TypeDef* timer, Vector& interrupt) {
    if ((timer->CR1 & TIM_CR1_CEN) == 0U)
        return false;
    if (timer->CNT != timer->ARR) {
        ++timer->CNT;
        return false;
    }
    timer->CNT = 0U;
    if ((timer->CR1 & TIM_CR1_OPM) != 0U)
        timer->CR1 &= ~static_cast<uint32_t>(TIM_CR1_CEN);
    timer->SR |= TIM_SR_UIF;
    if ((timer->DIER & TIM_DIER_UIE) != 0U)
        interrupt.pending = 1U;
    return true;
}

bool pin_high() {
    if ((GPIOA->CRL & pad_mask) == pad_idle)
        return (GPIOA->ODR & pin) != 0U;
    return (GPIOA->CRL & pad_mask) == pad_alt &&
           (TIM3->CCER & TIM_CCER_CC1E) != 0U &&
           TIM3->CCMR1 == TIM_CCMR1_OC1M && TIM3->CNT >= TIM3->CCR1;
}

class F1Tim3Pulse : public testing::Test {
  protected:
    void* mapping = MAP_FAILED;
    nx_stm32f1_timer_pulse_t state{};
    const nx_timer_pulse_t port{&nx_stm32f1_timer_pulse_ops, &state};
    nx_timer_pulse_request_t request{};
    uint32_t width = 250U;

    void SetUp() override {
        mapping =
            mmap(reinterpret_cast<void*>(peripheral), peripheral_size,
                 PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_EQ(mapping, reinterpret_cast<void*>(peripheral));
        vector = {0U, 0U, 9U};
        leader_vector = {0U, 0U, 8U};
        nx_request_initialize(&request.base);
        RCC->APB1ENR = RCC_APB1ENR_TIM2EN;
        GPIOA->CRL = 0x44444444U;
        GPIOA->CRH = 0x44444444U;
        GPIOA->ODR = pin | lead_pin;
        TIM2->CNT = 41U;
        system_live = true;
        now = 10U;
        trgo_edges = 0U;
        block_trigger_withdrawal = false;
        block_pad = fail_irq_enable = fail_irq_clear = false;
    }

    void TearDown() override {
        if (mapping != MAP_FAILED) {
            EXPECT_EQ(munmap(mapping, peripheral_size), 0);
        }
    }

    void prepare(uint32_t period = 1000U, bool triggered = false) {
        ASSERT_EQ(nx_stm32f1_timer_pulse_prepare(&state, TIM3, triggered,
                                                 1000000U, period, 5U),
                  NX_SUCCESS);
        EXPECT_EQ(TIM3->PSC, 7U);
        EXPECT_EQ(TIM3->ARR, period - 1U);
        EXPECT_EQ(TIM3->CR1, pulse_cr1);
        EXPECT_EQ(vector.enabled, 0U);
        EXPECT_EQ(vector.priority, 5U);
        EXPECT_FALSE(pin_high());
    }

    void prime(uint32_t ticks = 250U, nx_time_us_t deadline = 100000U) {
        width = ticks;
        request.width_ticks = &width;
        request.channel_count = 1U;
        ASSERT_EQ(nx_request_prepare(&request.base, deadline), NX_SUCCESS);
    }

    void advance(uint32_t ticks) {
        while (ticks-- != 0U && ((TIM3->CR1 | TIM1->CR1) & TIM_CR1_CEN) != 0U) {
            ++now;
            (void)timer_tick(TIM3, vector);
            if (timer_tick(TIM1, leader_vector) &&
                (TIM1->CR2 & TIM_CR2_MMS) == TIM_CR2_MMS_1)
                master_edge();
        }
    }

    void result(nx_result_t expected, size_t periods) {
        nx_result_t observed = NX_ERROR_STATE;
        size_t completed = 99U;
        ASSERT_EQ(nx_request_result(&request.base, &observed, &completed),
                  NX_SUCCESS);
        EXPECT_EQ(observed, expected);
        EXPECT_EQ(completed, periods);
    }
};

TEST_F(F1Tim3Pulse,
       RetainsOneHardwareUpdateAndWithdrawsVectorBeforeSettlement) {
    prepare();
    prime();
    ASSERT_EQ(nx_timer_pulse_port_submit(&port, &request), NX_SUCCESS);
    ASSERT_EQ(TIM3->CCR1, 750U);
    ASSERT_EQ(vector.enabled, 1U);
    EXPECT_EQ(nx_timer_pulse_port_service(&port), NX_ERROR_BUSY);
    advance(749U);
    EXPECT_FALSE(pin_high());
    advance(1U);
    EXPECT_TRUE(pin_high());
    advance(249U);
    EXPECT_TRUE(pin_high());
    advance(1U);
    EXPECT_FALSE(pin_high());
    EXPECT_EQ(TIM3->CR1, pulse_cr1);
    EXPECT_EQ(TIM3->CNT, 0U);
    ASSERT_EQ(vector.pending, 1U);
    vector.pending = 0U;
    nx_stm32f1_timer_pulse_irq(&state);
    EXPECT_EQ(vector.enabled, 0U);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    EXPECT_NE(TIM3->SR & TIM_SR_UIF, 0U);
    EXPECT_EQ(nx_timer_pulse_port_service(&port), NX_SUCCESS);
    EXPECT_EQ(TIM3->SR | TIM3->DIER | TIM3->CCER, 0U);
    EXPECT_EQ(GPIOA->CRL & pad_mask, pad_idle);
    result(NX_SUCCESS, 1U);
    EXPECT_EQ(nx_stm32f1_timer_pulse_close(&state), NX_SUCCESS);
    EXPECT_EQ(RCC->APB1ENR, RCC_APB1ENR_TIM2EN);
    EXPECT_EQ(GPIOA->CRL, 0x44444444U);
    EXPECT_EQ(GPIOA->ODR, pin | lead_pin);
    EXPECT_EQ(vector.priority, 9U);
}

TEST_F(F1Tim3Pulse, RangeRejectionKeepsReadyLoanAndZeroWidthFitsMaxPeriod) {
    prepare(65536U);
    prime(65536U);
    EXPECT_EQ(nx_timer_pulse_port_submit(&port, &request), NX_ERROR_INVALID);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(TIM3->CR1, pulse_cr1);
    width = 0U;
    ASSERT_EQ(nx_timer_pulse_port_submit(&port, &request), NX_SUCCESS);
    EXPECT_EQ(TIM3->CCMR1, TIM_CCMR1_OC1M_2);
    advance(65535U);
    EXPECT_FALSE(pin_high());
    advance(1U);
    EXPECT_FALSE(pin_high());
    EXPECT_EQ(nx_timer_pulse_port_service(&port), NX_SUCCESS);
    result(NX_SUCCESS, 1U);
}

#if defined(NX_STM32F1_TIMER_PULSE_SYNC)
TEST_F(F1Tim3Pulse, Tim1HardwareUpdateStartsTheArmedItr0Follower) {
    ASSERT_NO_FATAL_FAILURE(prepare(500U, true));
    nx_stm32f1_timer_pulse_t leader{};
    const nx_timer_pulse_t lead_port{&nx_stm32f1_timer_pulse_ops, &leader};
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_timer_pulse_prepare(&leader, TIM1, false,
                                                         1000000U, 1000U, 5U));
    EXPECT_EQ(0U, trgo_edges);
    ASSERT_NO_FATAL_FAILURE(prime());
    ASSERT_EQ(NX_SUCCESS, nx_timer_pulse_port_submit(&port, &request));
    EXPECT_EQ(trigger_itr0, TIM3->SMCR);
    EXPECT_EQ(pulse_cr1, TIM3->CR1);
    nx_timer_pulse_state_t observed{};
    ASSERT_EQ(NX_SUCCESS, nx_timer_pulse_port_state(&port, &observed));
    EXPECT_TRUE(observed.armed);
    EXPECT_FALSE(observed.running);
    EXPECT_EQ(NX_ERROR_BUSY, nx_timer_pulse_port_service(&port));

    const uint32_t lead_width = 250U;
    nx_timer_pulse_request_t lead_request{};
    nx_request_initialize(&lead_request.base);
    lead_request.width_ticks = &lead_width;
    lead_request.channel_count = 1U;
    ASSERT_EQ(NX_SUCCESS, nx_request_prepare(&lead_request.base, 100000U));
    ASSERT_EQ(NX_SUCCESS,
              nx_timer_pulse_port_submit(&lead_port, &lead_request));
    EXPECT_EQ(TIM_CR2_MMS_1, TIM1->CR2 & TIM_CR2_MMS);
    EXPECT_EQ(TIM_BDTR_MOE, TIM1->BDTR);
    EXPECT_EQ(0U, trgo_edges);
    advance(999U);
    EXPECT_EQ(0U, trgo_edges);
    EXPECT_EQ(pulse_cr1, TIM3->CR1);
    advance(1U);
    ASSERT_EQ(1U, trgo_edges);
    ASSERT_EQ(NX_SUCCESS, nx_timer_pulse_port_state(&port, &observed));
    EXPECT_FALSE(observed.armed);
    EXPECT_TRUE(observed.running);
    EXPECT_EQ(0U, TIM3->CNT);
    EXPECT_EQ(1U, leader_vector.pending);
    EXPECT_EQ(NX_SUCCESS, nx_timer_pulse_port_service(&lead_port));
    EXPECT_EQ(0U, TIM1->BDTR);
    EXPECT_EQ(TIM_CR2_MMS_0, TIM1->CR2 & TIM_CR2_MMS);
    EXPECT_EQ(0U, leader_vector.pending);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&lead_request.base));
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));

    advance(500U);
    EXPECT_EQ(trigger_itr0, TIM3->SMCR);
    EXPECT_EQ(1U, vector.pending);
    ASSERT_EQ(NX_SUCCESS, nx_timer_pulse_port_service(&port));
    EXPECT_EQ(0U, TIM3->SMCR | TIM3->CCER | vector.pending | vector.enabled);
    ASSERT_NO_FATAL_FAILURE(result(NX_SUCCESS, 1U));
    EXPECT_EQ(1U, trgo_edges);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_timer_pulse_close(&leader));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_timer_pulse_close(&state));
    EXPECT_EQ(8U, leader_vector.priority);
    EXPECT_EQ(9U, vector.priority);
    EXPECT_EQ(RCC_APB1ENR_TIM2EN, RCC->APB1ENR);
    EXPECT_EQ(0U, RCC->APB2ENR);
    EXPECT_EQ(41U, TIM2->CNT);
}

TEST_F(F1Tim3Pulse, FollowerTimeoutRetainsLoanUntilItr0IsDisarmed) {
    ASSERT_NO_FATAL_FAILURE(prepare(500U, true));
    ASSERT_NO_FATAL_FAILURE(prime(250U, 1000U));
    ASSERT_EQ(NX_SUCCESS, nx_timer_pulse_port_submit(&port, &request));
    ASSERT_EQ(trigger_itr0, TIM3->SMCR);
    now = 1000U;
    block_trigger_withdrawal = true;
    EXPECT_EQ(NX_ERROR_IO, nx_timer_pulse_port_service(&port));
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_EQ(trigger_itr0, TIM3->SMCR);
    EXPECT_EQ(NX_ERROR_IO, nx_stm32f1_timer_pulse_close(&state));
    EXPECT_NE(0U, RCC->APB1ENR & RCC_APB1ENR_TIM3EN);

    block_trigger_withdrawal = false;
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_timer_pulse_port_service(&port));
    ASSERT_NO_FATAL_FAILURE(result(NX_ERROR_TIMEOUT, 0U));
    EXPECT_EQ(0U, TIM3->SMCR | TIM3->CCER | TIM3->DIER);
    master_edge();
    EXPECT_EQ(pulse_cr1, TIM3->CR1);
    EXPECT_EQ(0U, TIM3->SR);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_timer_pulse_close(&state));
}
#endif

TEST_F(F1Tim3Pulse, FailedMidPulseStopRetainsBorrowUntilPadAndIrqWithdraw) {
    prepare();
    prime();
    ASSERT_EQ(nx_timer_pulse_port_submit(&port, &request), NX_SUCCESS);
    advance(750U);
    EXPECT_TRUE(pin_high());
    block_pad = true;
    EXPECT_EQ(nx_timer_pulse_port_stop(&port), NX_ERROR_IO);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_NE(TIM3->CR1 & TIM_CR1_CEN, 0U);
    nx_timer_pulse_state_t observed{};
    ASSERT_EQ(nx_timer_pulse_port_state(&port, &observed), NX_SUCCESS);
    EXPECT_TRUE(observed.quarantined);
    EXPECT_EQ(nx_stm32f1_timer_pulse_close(&state), NX_ERROR_IO);
    EXPECT_NE(RCC->APB1ENR & RCC_APB1ENR_TIM3EN, 0U);
    block_pad = false;
    EXPECT_EQ(nx_timer_pulse_port_stop(&port), NX_SUCCESS);
    EXPECT_FALSE(pin_high());
    EXPECT_EQ(TIM3->DIER | TIM3->CCER | vector.enabled, 0U);
    result(NX_ERROR_CANCELLED, 0U);
}

TEST_F(F1Tim3Pulse, PendingVectorBlocksSettlementEvenAfterHardwareFinishes) {
    prepare();
    prime();
    ASSERT_EQ(nx_timer_pulse_port_submit(&port, &request), NX_SUCCESS);
    advance(1000U);
    ASSERT_EQ(vector.pending, 1U);
    fail_irq_clear = true;
    EXPECT_EQ(nx_timer_pulse_port_service(&port), NX_ERROR_IO);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(TIM3->SR, 0U);
    EXPECT_EQ(vector.enabled, 0U);
    EXPECT_EQ(vector.pending, 1U);
    fail_irq_clear = false;
    EXPECT_EQ(nx_timer_pulse_port_service(&port), NX_ERROR_IO);
    EXPECT_EQ(vector.pending, 0U);
    result(NX_ERROR_IO, 0U);
}

TEST_F(F1Tim3Pulse, CompletionFirstObservedAtDeadlineIsTimeout) {
    prepare();
    prime(250U, now + 1000U);
    ASSERT_EQ(nx_timer_pulse_port_submit(&port, &request), NX_SUCCESS);
    advance(1000U);
    EXPECT_EQ(nx_timer_pulse_port_service(&port), NX_ERROR_TIMEOUT);
    result(NX_ERROR_TIMEOUT, 0U);
    EXPECT_FALSE(pin_high());
    EXPECT_EQ(vector.enabled | vector.pending, 0U);
}

TEST_F(F1Tim3Pulse, ClockLossParksPadAndQuarantinesUntilSafeRetry) {
    prepare();
    prime();
    ASSERT_EQ(nx_timer_pulse_port_submit(&port, &request), NX_SUCCESS);
    advance(750U);
    ASSERT_TRUE(pin_high());
    system_live = false;
    EXPECT_EQ(nx_timer_pulse_port_service(&port), NX_ERROR_STATE);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    EXPECT_FALSE(pin_high());
    system_live = true;
    EXPECT_EQ(nx_timer_pulse_port_stop(&port), NX_SUCCESS);
    result(NX_ERROR_STATE, 0U);
}

TEST_F(F1Tim3Pulse, StartFailureAfterAdmissionRetiresWithoutCreditingPulse) {
    prepare();
    prime();
    fail_irq_enable = true;
    EXPECT_EQ(nx_timer_pulse_port_submit(&port, &request), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    EXPECT_EQ(nx_timer_pulse_port_service(&port), NX_ERROR_IO);
    result(NX_ERROR_IO, 0U);
    EXPECT_FALSE(pin_high());
    EXPECT_EQ(TIM3->CR1, pulse_cr1);
}

TEST_F(F1Tim3Pulse, ForeignRemapAndPendingVectorAreNeverAcquired) {
    AFIO->MAPR = AFIO_MAPR_TIM3_REMAP;
    EXPECT_EQ(nx_stm32f1_timer_pulse_prepare(&state, TIM3, false, 1000000U,
                                             1000U, 5U),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(RCC->APB2ENR, 0U);
    EXPECT_EQ(GPIOA->CRL, 0x44444444U);
    AFIO->MAPR = 0U;
    vector.pending = 1U;
    EXPECT_EQ(nx_stm32f1_timer_pulse_prepare(&state, TIM3, false, 1000000U,
                                             1000U, 5U),
              NX_ERROR_BUSY);
    EXPECT_EQ(vector.pending, 1U);
    EXPECT_EQ(vector.priority, 9U);
    EXPECT_EQ(RCC->APB1ENR, RCC_APB1ENR_TIM2EN);
}
} /* namespace */

extern "C" {
bool nx_stm32f1_system_live(void) {
    return system_live;
}

nx_time_us_t nx_time_now_us(void) {
    return now;
}

void nx_f1_pulse_write(volatile uint32_t* reg, uint32_t value) {
    if (reg == &RCC->APB2RSTR && (value & RCC_APB2RSTR_TIM1RST) != 0U) {
        *TIM1 = TIM_TypeDef{};
        TIM1->ARR = UINT16_MAX;
    }
    if (reg == &RCC->APB1RSTR && (value & RCC_APB1RSTR_TIM3RST) != 0U) {
        *TIM3 = TIM_TypeDef{};
        TIM3->ARR = UINT16_MAX;
    }
    if (reg == &TIM1->EGR && value == TIM_EGR_UG) {
        EXPECT_EQ(TIM1->CR1, pulse_cr1);
        EXPECT_EQ(TIM1->CCER | TIM1->DIER | TIM1->BDTR, 0U);
        TIM1->CNT = 0U;
        if ((TIM1->CR2 & TIM_CR2_MMS) != TIM_CR2_MMS_0)
            master_edge();
    }
    if (reg == &TIM3->EGR && value == TIM_EGR_UG) {
        EXPECT_EQ(TIM3->CR1, pulse_cr1);
        EXPECT_EQ(TIM3->CCER | TIM3->DIER, 0U);
        TIM3->CNT = 0U;
    }
    if (reg == &GPIOA->CRL && (value & pad_mask) == pad_idle && block_pad)
        return;
    if (reg == &TIM3->SMCR && value == 0U && block_trigger_withdrawal)
        return;
    if (reg == &TIM3->CR1 && (value & TIM_CR1_CEN) != 0U) {
        EXPECT_EQ(TIM3->CNT, 0U);
        EXPECT_NE(TIM3->CCR1, 0U);
        EXPECT_FALSE(pin_high());
    }
    if (reg == &TIM1->CR2 && (value & TIM_CR2_MMS) == TIM_CR2_MMS_0 &&
        (*reg & TIM_CR2_MMS) != TIM_CR2_MMS_0 &&
        (TIM1->CR1 & TIM_CR1_CEN) != 0U)
        master_edge();
    *reg = value;
}

void nx_f1_pulse_bsrr(GPIO_TypeDef* gpio, uint32_t value) {
    gpio->ODR = (gpio->ODR | (value & UINT16_MAX)) & ~(value >> 16U);
}

uint32_t nx_f1_pulse_get_enable(IRQn_Type irq) {
    return checked_vector(irq).enabled;
}
uint32_t nx_f1_pulse_get_active(IRQn_Type irq) {
    (void)checked_vector(irq);
    return 0U;
}
uint32_t nx_f1_pulse_get_pending(IRQn_Type irq) {
    return checked_vector(irq).pending;
}
uint32_t nx_f1_pulse_get_priority(IRQn_Type irq) {
    return checked_vector(irq).priority;
}
void nx_f1_pulse_enable(IRQn_Type irq) {
    if (!fail_irq_enable)
        checked_vector(irq).enabled = 1U;
}
void nx_f1_pulse_disable(IRQn_Type irq) {
    checked_vector(irq).enabled = 0U;
}
void nx_f1_pulse_clear(IRQn_Type irq) {
    if (!fail_irq_clear)
        checked_vector(irq).pending = 0U;
}
void nx_f1_pulse_set_priority(IRQn_Type irq, uint32_t priority) {
    checked_vector(irq).priority = priority;
}
}
