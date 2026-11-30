/**
 * \file            dac_test.cpp
 * \brief           Verify STM32F1 digital code encoding, wake and release.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/dac/instance.h"
#include "system/platform.h"
#include <gtest/gtest.h>
#if defined(NX_STM32F1_DAC_TIMED_TEST)
#include "drivers/dac/timed.h"
#endif

DAC_TypeDef model_dac{};
RCC_TypeDef model_rcc{};
GPIO_TypeDef model_gpio{};
static nx_time_us_t now;
static nx_time_us_t enabled_at;
static bool hold_transfer;
static bool refuse_disable;
#if defined(NX_STM32F1_DAC_TIMED_TEST)
TIM_TypeDef model_tim6{};
static nx_time_us_t update_at;
static nx_time_us_t latch_at;
static uint32_t update_code;
static unsigned timed_updates;
static bool vector_idle;
static bool hold_timer;
static bool stall_timer;

extern "C" uint32_t f1_dac_model_vector_idle(void) {
    return vector_idle ? 1U : 0U;
}
#endif
static constexpr bool second_channel = NX_STM32F1_DAC_CHANNEL == 2;
static constexpr uint8_t active_channel =
    second_channel ? NX_DAC_CHANNEL_2 : NX_DAC_CHANNEL_1;
static constexpr uint8_t other_channel =
    second_channel ? NX_DAC_CHANNEL_1 : NX_DAC_CHANNEL_2;
static constexpr uint32_t enable_mask =
    second_channel ? DAC_CR_EN2 : DAC_CR_EN1;
static constexpr uint32_t buffer_off_mask =
    second_channel ? DAC_CR_BOFF2 : DAC_CR_BOFF1;
static constexpr uint32_t analog_pad =
    second_channel ? 0x44044444U : 0x44404444U;
static constexpr size_t active_slot = second_channel ? 1U : 0U;
static constexpr size_t other_slot = second_channel ? 0U : 1U;

extern "C" bool nx_stm32f1_system_live(void) {
    return true;
}

extern "C" nx_time_us_t nx_time_now_us(void) {
    ++now;
#if defined(NX_STM32F1_DAC_TIMED_TEST)
    if (!stall_timer && update_at != 0U && now >= update_at) {
        EXPECT_NE(0U, TIM6->CR1 & TIM_CR1_CEN);
        EXPECT_NE(0U, TIM6->CR1 & TIM_CR1_OPM);
        EXPECT_EQ(TIM_CR2_MMS_1, TIM6->CR2);
        TIM6->CR1 &= ~static_cast<uint32_t>(TIM_CR1_CEN);
        TIM6->SR |= TIM_SR_UIF;
        update_at = 0U;
        if ((DAC->CR & DAC_CR_TEN1) != 0U) {
            update_code = DAC->DHR12R1;
            latch_at = now + 1U;
            ++timed_updates;
        }
    }
    if (latch_at != 0U && now >= latch_at) {
        if (!hold_transfer)
            *const_cast<volatile uint32_t*>(&DAC->DOR1) = update_code;
        latch_at = 0U;
    }
#endif
    return now;
}

extern "C" void f1_dac_model_write(volatile uint32_t* reg, uint32_t value) {
    if (reg == &DAC->CR) {
        if ((DAC->CR & enable_mask) == 0U && (value & enable_mask) != 0U) {
            enabled_at = now;
        } else if ((DAC->CR & enable_mask) != 0U &&
                   (value & enable_mask) == 0U && refuse_disable) {
            return;
        }
    }
#if defined(NX_STM32F1_DAC_TIMED_TEST)
    if (reg == &TIM6->EGR && (value & TIM_EGR_UG) != 0U) {
        EXPECT_EQ(0U, TIM6->CR1 & TIM_CR1_CEN);
        EXPECT_EQ(0U, DAC->CR & DAC_CR_TEN1);
        EXPECT_EQ(TIM_CR2_MMS_0, TIM6->CR2);
    }
    if (reg == &TIM6->CR1 &&
        (TIM6->CR1 & TIM_CR1_CEN) != (value & TIM_CR1_CEN)) {
        if ((value & TIM_CR1_CEN) != 0U) {
            EXPECT_EQ(7U, TIM6->PSC);
            update_at = now + TIM6->ARR + 1U;
        } else {
            if (hold_timer)
                return;
            update_at = 0U;
        }
    }
    if (reg == &RCC->APB1RSTR && (value & RCC_APB1RSTR_TIM6RST) != 0U) {
        *TIM6 = {};
        TIM6->ARR = UINT16_MAX;
        update_at = 0U;
    }
#endif
    *reg = value;
    if (!hold_transfer) {
        if (reg == &DAC->DHR12R1 && (DAC->CR & DAC_CR_TEN1) == 0U)
            *const_cast<volatile uint32_t*>(&DAC->DOR1) = value;
        if (reg == &DAC->DHR12L1)
            *const_cast<volatile uint32_t*>(&DAC->DOR1) = value >> 4U;
        if (reg == &DAC->DHR8R1)
            *const_cast<volatile uint32_t*>(&DAC->DOR1) = value << 4U;
        if (reg == &DAC->DHR12R2)
            *const_cast<volatile uint32_t*>(&DAC->DOR2) = value;
        if (reg == &DAC->DHR12L2)
            *const_cast<volatile uint32_t*>(&DAC->DOR2) = value >> 4U;
        if (reg == &DAC->DHR8R2)
            *const_cast<volatile uint32_t*>(&DAC->DOR2) = value << 4U;
    }
}

class Stm32f1DirectDac : public testing::Test {
  protected:
    nx_stm32f1_dac_t instance{};
    nx_dac_port_t port{&nx_stm32f1_dac_ops, &instance};

    void SetUp() override {
        *DAC = {};
        *RCC = {};
        *GPIOA = {};
        GPIOA->CRL = 0x44444444U;
        now = 0U;
        enabled_at = 0U;
        hold_transfer = false;
        refuse_disable = false;
    }
};

TEST_F(Stm32f1DirectDac, TakesOnlyAnalogPadAndWaitsAfterEnable) {
    RCC->APB1ENR = RCC_APB1ENR_TIM2EN;
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_dac_prepare(
                              &instance, NX_DAC_FORMAT_U12_RIGHT, 123U, true));
    EXPECT_EQ(analog_pad, GPIOA->CRL);
    nx_dac_info_t info{};
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_info(&port, &info));
    EXPECT_EQ(4095U, info.maximum_code);
    EXPECT_EQ(active_channel, info.channel_mask);
    EXPECT_TRUE(info.output_buffer);
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_start(&port, 0U, 50U));
    EXPECT_GE(now - enabled_at, 12U);
    EXPECT_EQ(NX_ERROR_PERMISSION, nx_dac_port_write(&port, other_channel, 0U));
    EXPECT_EQ(NX_ERROR_INVALID,
              nx_dac_port_write(&port, active_channel, 4096U));
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_write(&port, active_channel, 700U));
    EXPECT_EQ(700U, second_channel ? DAC->DOR2 : DAC->DOR1);
    EXPECT_EQ(0U, second_channel ? DAC->DOR1 : DAC->DOR2);
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_stop(&port, 100U));
    EXPECT_EQ(123U, second_channel ? DAC->DOR2 : DAC->DOR1);
    EXPECT_EQ(enable_mask, DAC->CR);
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_dac_close(&instance));
    EXPECT_EQ(0U, DAC->CR);
    EXPECT_EQ(RCC_APB1ENR_TIM2EN, RCC->APB1ENR);
    EXPECT_EQ(0x44444444U, GPIOA->CRL);
}

TEST_F(Stm32f1DirectDac, NativePackingAndDigitalValueAgreeForByteAndLeft) {
    for (const auto format : {NX_DAC_FORMAT_U8, NX_DAC_FORMAT_U12_LEFT}) {
        const bool byte = format == NX_DAC_FORMAT_U8;
        const uint16_t code = byte ? 0xA5U : 0x7A5U;
        ASSERT_EQ(NX_SUCCESS,
                  nx_stm32f1_dac_prepare(&instance, format, 0U, false));
        nx_dac_state_t value{};
        ASSERT_EQ(NX_SUCCESS, nx_dac_port_state(&port, &value));
        EXPECT_EQ(0U, value.enabled_channels);
        ASSERT_EQ(NX_SUCCESS, nx_dac_port_start(&port, 0U, now + 50U));
        EXPECT_NE(0U, DAC->CR & buffer_off_mask);
        ASSERT_EQ(NX_SUCCESS, nx_dac_port_write(&port, active_channel, code));
        EXPECT_EQ(byte ? code : static_cast<uint32_t>(code) << 4U,
                  byte ? (second_channel ? DAC->DHR8R2 : DAC->DHR8R1)
                       : (second_channel ? DAC->DHR12L2 : DAC->DHR12L1));
        ASSERT_EQ(NX_SUCCESS, nx_dac_port_state(&port, &value));
        EXPECT_EQ(code, value.output_codes[active_slot]);
        EXPECT_EQ(0U, value.output_codes[other_slot]);
        EXPECT_EQ(active_channel, value.enabled_channels);
        EXPECT_EQ(byte ? 8U : 12U, value.code_bits);
        EXPECT_EQ(NX_SUCCESS, nx_stm32f1_dac_close(&instance));
    }
}

TEST_F(Stm32f1DirectDac, AdmissionRejectsClockAndDeadlineBeforeEffects) {
    RCC->APB1ENR = RCC_APB1ENR_DACEN;
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_dac_prepare(
                                 &instance, NX_DAC_FORMAT_U12_RIGHT, 0U, true));
    EXPECT_EQ(RCC_APB1ENR_DACEN, RCC->APB1ENR);
    EXPECT_EQ(0x44444444U, GPIOA->CRL);
    RCC->APB1ENR = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_dac_prepare(
                              &instance, NX_DAC_FORMAT_U12_RIGHT, 1U, true));
    EXPECT_EQ(NX_ERROR_INVALID, nx_dac_port_start(&port, 1U, 40U));
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_dac_port_start(&port, 0U, 8U));
    EXPECT_EQ(0U, DAC->CR);
    EXPECT_EQ(0U, second_channel ? DAC->DHR12R2 : DAC->DHR12R1);
}

TEST_F(Stm32f1DirectDac, FailedIdleAndDisableRetainTheOwnerUntilRetry) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_dac_prepare(
                              &instance, NX_DAC_FORMAT_U12_RIGHT, 123U, true));
    hold_transfer = true;
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_dac_port_start(&port, 0U, 50U));
    EXPECT_NE(0U, DAC->CR & enable_mask);
    EXPECT_EQ(NX_ERROR_STATE, nx_dac_port_write(&port, active_channel, 1U));
    hold_transfer = false;
    EXPECT_EQ(NX_SUCCESS, nx_dac_port_stop(&port, 100U));
    EXPECT_EQ(123U, second_channel ? DAC->DOR2 : DAC->DOR1);
    refuse_disable = true;
    EXPECT_EQ(NX_ERROR_IO, nx_stm32f1_dac_close(&instance));
    EXPECT_NE(0U, RCC->APB1ENR & RCC_APB1ENR_DACEN);
    EXPECT_EQ(analog_pad, GPIOA->CRL);
    refuse_disable = false;
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_dac_close(&instance));
}

#if defined(NX_STM32F1_DAC_TIMED_TEST)
class Stm32f1TimedDac : public Stm32f1DirectDac {
  protected:
    nx_stm32f1_dac_timed_t owner{};
    nx_dac_port_t timed{&nx_stm32f1_dac_timed_ops, &owner};

    void SetUp() override {
        Stm32f1DirectDac::SetUp();
        *TIM6 = {};
        TIM6->ARR = UINT16_MAX;
        update_at = latch_at = 0U;
        timed_updates = 0U;
        vector_idle = true;
        hold_timer = stall_timer = false;
    }

    nx_result_t prepare_timed() {
        return nx_stm32f1_dac_timed_prepare(&owner, 123U, true);
    }

    void advance(unsigned us) {
        for (unsigned i = 0U; i < us; ++i)
            (void)nx_time_now_us();
    }
};

TEST_F(Stm32f1TimedDac, EmitsOneUpdateAndWaitsForFreshDigitalLatchBeforeReuse) {
    ASSERT_EQ(NX_SUCCESS, prepare_timed());
    nx_dac_info_t info{};
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_info(&timed, &info));
    EXPECT_TRUE(info.timer_trigger);
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_dac_port_start(&timed, 333U, now + 50U));
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_start(&timed, 10000U, now + 50U));
    EXPECT_EQ(0U, timed_updates);
    EXPECT_EQ(123U, DAC->DOR1);
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_write(&timed, NX_DAC_CHANNEL_1, 700U));
    EXPECT_EQ(123U, DAC->DOR1);
    EXPECT_EQ(NX_ERROR_BUSY, nx_dac_port_write(&timed, NX_DAC_CHANNEL_1, 900U));
    advance(104U);
    EXPECT_EQ(700U, DAC->DOR1);
    EXPECT_EQ(1U, timed_updates);
    EXPECT_EQ(0U, TIM6->CR1 & TIM_CR1_CEN);
    nx_dac_state_t state{};
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_state(&timed, &state));
    EXPECT_EQ(700U, state.output_codes[0]);
    EXPECT_EQ(800U, state.trigger_divisor);
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_write(&timed, NX_DAC_CHANNEL_1, 700U));
    EXPECT_EQ(0U, TIM6->SR & TIM_SR_UIF);
    EXPECT_EQ(NX_ERROR_BUSY, nx_dac_port_write(&timed, NX_DAC_CHANNEL_1, 900U));
    advance(104U);
    EXPECT_EQ(2U, timed_updates);
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_stop(&timed, now + 20U));
    EXPECT_EQ(123U, DAC->DOR1);
    EXPECT_EQ(0U, DAC->CR & DAC_CR_TEN1);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_dac_timed_close(&owner));
}

TEST_F(Stm32f1TimedDac, DoesNotReleaseTheAnalogOwnerWhenTimerStopIsRefused) {
    ASSERT_EQ(NX_SUCCESS, prepare_timed());
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_start(&timed, 10000U, now + 50U));
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_write(&timed, NX_DAC_CHANNEL_1, 700U));
    stall_timer = hold_timer = true;
    EXPECT_EQ(NX_ERROR_IO, nx_dac_port_stop(&timed, now + 20U));
    EXPECT_EQ(NX_ERROR_STATE,
              nx_dac_port_write(&timed, NX_DAC_CHANNEL_1, 800U));
    EXPECT_EQ(NX_ERROR_IO, nx_stm32f1_dac_timed_close(&owner));
    EXPECT_NE(0U, RCC->APB1ENR & RCC_APB1ENR_DACEN);
    EXPECT_NE(0U, RCC->APB1ENR & RCC_APB1ENR_TIM6EN);
    hold_timer = false;
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_stop(&timed, now + 20U));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_dac_timed_close(&owner));
    EXPECT_EQ(0U, RCC->APB1ENR);
    EXPECT_EQ(0x44444444U, GPIOA->CRL);
}

TEST_F(Stm32f1TimedDac, RejectsInaccessibleTimerAndWrongDigitalTail) {
    vector_idle = false;
    EXPECT_EQ(NX_ERROR_BUSY, prepare_timed());
    EXPECT_EQ(0U, RCC->APB1ENR);
    vector_idle = true;
    ASSERT_EQ(NX_SUCCESS, prepare_timed());
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_start(&timed, 10000U, now + 50U));
    hold_transfer = true;
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_write(&timed, NX_DAC_CHANNEL_1, 700U));
    advance(104U);
    EXPECT_EQ(NX_ERROR_IO, nx_dac_port_write(&timed, NX_DAC_CHANNEL_1, 900U));
    EXPECT_EQ(700U, DAC->DHR12R1);
    EXPECT_EQ(123U, DAC->DOR1);
    EXPECT_EQ(1U, timed_updates);
    hold_transfer = false;
    ASSERT_EQ(NX_SUCCESS, nx_dac_port_stop(&timed, now + 20U));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_dac_timed_close(&owner));
}
#endif
