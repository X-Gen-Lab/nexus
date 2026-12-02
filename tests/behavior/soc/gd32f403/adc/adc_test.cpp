/**
 * \file            adc_test.cpp
 * \brief           GD32F403 software trigger, calibration and post-EOC read
 * guard \author          Nexus Team \version         1.0.0 \date 2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "adc.h"
#include "gd32f403_adc.h"
#include "gd32f403_gpio.h"
#include "gd32f403_rcu.h"
#include "nexus/arch/arch.h"
#include <array>
#include <gtest/gtest.h>
namespace {
std::array<uint32_t, 64> adc, gpio, rcu;
nx_time_us_t now, powered, eoc;
uint32_t previous, old_flags;
unsigned conversions, calibrations, reads, polls;
bool previous_stat, stalled, stop_stuck, conversion_stuck, calibration_stuck,
    freeze_after_eoc;
constexpr size_t ctl = 2, data = 0x4c / 4, apb = 0x18 / 4;
void tick() {
    ++polls;
    if (previous_stat)
        adc[0] &= old_flags;
    previous_stat = false;
    if (stop_stuck && (previous & ADC_CTL1_ADCON))
        adc[ctl] |= ADC_CTL1_ADCON;
    if ((adc[ctl] & ADC_CTL1_ADCON) && !(previous & ADC_CTL1_ADCON))
        powered = now;
    if (!(adc[ctl] & ADC_CTL1_ADCON))
        adc[ctl] &= ~static_cast<uint32_t>(ADC_CTL1_CLB | ADC_CTL1_SWRCST);
    if ((adc[ctl] & ADC_CTL1_CLB) && !calibration_stuck) {
        EXPECT_GE(now - powered, 4U);
        ++calibrations;
        adc[ctl] &= ~static_cast<uint32_t>(ADC_CTL1_CLB);
    }
    if (adc[ctl] & ADC_CTL1_SWRCST) {
        EXPECT_EQ(adc[ctl] & (ADC_CTL1_ETSRC | ADC_CTL1_ETERC),
                  ADC0_1_2_EXTTRIG_ROUTINE_NONE | ADC_CTL1_ETERC);
        adc[ctl] &= ~static_cast<uint32_t>(ADC_CTL1_SWRCST);
        ++conversions;
        if (!conversion_stuck) {
            adc[0] |= ADC_STAT_EOC;
            adc[data] = 0x8f1;
            eoc = now;
        }
    }
    previous = adc[ctl];
}
class F403Sample : public ::testing::Test {
  protected:
    nx_gd403_adc_t state{};
    nx_adc_port_t port{&nx_gd403_adc_ops, &state};
    uint16_t sample = 0xbeef;
    size_t count = 98;
    void SetUp() override {
        adc = {};
        gpio = {};
        rcu = {};
        now = 10;
        powered = eoc = 0;
        previous = old_flags = 0;
        reads = conversions = calibrations = polls = 0;
        previous_stat = stalled = stop_stuck = calibration_stuck =
            conversion_stuck = freeze_after_eoc = false;
        gpio[0] = 0x44444444;
    }
    nx_result_t read() {
        return nx_adc_port_sample(&port, &sample, 1U, now + 80U, &count);
    }
};
TEST_F(F403Sample, ReadsAfterTheGuardAndRestoresTheExactPadNibble) {
    ASSERT_EQ(nx_gd403_adc_prepare(&state), NX_SUCCESS);
    ASSERT_EQ(gpio[0], 0x44444440U);
    EXPECT_EQ(calibrations, 1U);
    nx_adc_sequence_info_t seq{};
    ASSERT_EQ(nx_adc_port_sequence_info(&port, &seq), NX_SUCCESS);
    EXPECT_EQ(seq.scan_ticks, 252U);
    EXPECT_EQ(seq.ticks_per_second, 4000000U);
    ASSERT_EQ(read(), NX_SUCCESS);
    EXPECT_EQ(sample, 0x8f1U);
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(conversions, 1U);
    EXPECT_EQ(reads, 1U);
    EXPECT_EQ(nx_gd403_adc_close(&state), NX_SUCCESS);
    EXPECT_EQ(rcu[apb], 0U);
    EXPECT_EQ(adc[ctl], 0U);
    EXPECT_EQ(gpio[0], 0x44444444U);
}
TEST_F(F403Sample, EocWithFrozenTimeNeverPublishesTheEarlyResult) {
    ASSERT_EQ(nx_gd403_adc_prepare(&state), NX_SUCCESS);
    freeze_after_eoc = true;
    EXPECT_EQ(read(), NX_ERROR_TIMEOUT);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(sample, 0xbeef);
    EXPECT_EQ(reads, 0U);
    EXPECT_LT(polls, 100000U);
    freeze_after_eoc = false;
    EXPECT_EQ(read(), NX_SUCCESS);
    EXPECT_EQ(calibrations, 2U);
}
TEST_F(F403Sample, RejectsForeignAdcAndBothPrescalerRegisters) {
    rcu[apb] = RCU_APB2EN_ADC2EN;
    EXPECT_EQ(nx_gd403_adc_prepare(&state), NX_ERROR_BUSY);
    EXPECT_EQ(rcu[apb], RCU_APB2EN_ADC2EN);
    rcu[apb] = 0;
    rcu[1] = RCU_CFG0_ADCPSC_2;
    EXPECT_EQ(nx_gd403_adc_prepare(&state), NX_ERROR_BUSY);
    EXPECT_EQ(rcu[apb], 0U);
    rcu[1] = 0;
    rcu[0x2c / 4] = RCU_CFG1_ADCPSC_3;
    EXPECT_EQ(nx_gd403_adc_prepare(&state), NX_ERROR_BUSY);
    EXPECT_EQ(rcu[apb], 0U);
}
TEST_F(F403Sample, WarmupAndCalibrationAreBoundedAndNeverTrigger) {
    stalled = true;
    EXPECT_EQ(nx_gd403_adc_prepare(&state), NX_ERROR_TIMEOUT);
    EXPECT_EQ(calibrations, 0U);
    EXPECT_EQ(rcu[apb], 0U);
    stalled = false;
    calibration_stuck = true;
    EXPECT_EQ(nx_gd403_adc_prepare(&state), NX_ERROR_TIMEOUT);
    EXPECT_EQ(conversions, 0U);
    EXPECT_EQ(rcu[apb], 0U);
}
TEST_F(F403Sample, TimedOutStopKeepsOwnershipUntilReadbackSucceeds) {
    ASSERT_EQ(nx_gd403_adc_prepare(&state), NX_SUCCESS);
    conversion_stuck = stop_stuck = true;
    EXPECT_EQ(read(), NX_ERROR_IO);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(read(), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd403_adc_close(&state), NX_ERROR_IO);
    EXPECT_NE(rcu[apb] & RCU_APB2EN_ADC0EN, 0U);
    stop_stuck = false;
    EXPECT_EQ(nx_gd403_adc_close(&state), NX_SUCCESS);
    EXPECT_EQ(rcu[apb], 0U);
}
} /* namespace */
extern "C" volatile uint32_t* nx_test_adc_register(uint32_t addr) {
    tick();
    if (addr >= ADC0 && addr < ADC0 + sizeof(adc)) {
        size_t id = (addr - ADC0) / 4;
        if (id == 0) {
            previous_stat = true;
            old_flags = adc[0];
        }
        if (id == data) {
            ++reads;
            EXPECT_GE(now - eoc, 1U);
            adc[0] &= ~static_cast<uint32_t>(ADC_STAT_EOC);
        }
        return &adc[id];
    }
    if (addr >= GPIOC && addr < GPIOC + sizeof(gpio))
        return &gpio[(addr - GPIOC) / 4];
    EXPECT_GE(addr, RCU_BASE);
    EXPECT_LT(addr, RCU_BASE + sizeof(rcu));
    return &rcu[(addr - RCU_BASE) / 4];
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    tick();
    return stalled || (freeze_after_eoc && eoc) ? now : ++now;
}
extern "C" bool nx_gd403_system_ready(void) {
    return true;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return false;
}
extern "C" void nx_arch_dsb(void) {
    tick();
}
