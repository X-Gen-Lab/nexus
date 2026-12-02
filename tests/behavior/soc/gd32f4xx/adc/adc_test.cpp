/**
 * \file            adc_test.cpp
 * \brief           Production ADC0 and SPL with modeled analog completion
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "adc.h"
#include "gd32f4xx_adc.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "nexus/arch/arch.h"
#include <array>
#include <gtest/gtest.h>

namespace {
std::array<uint32_t, 256> adc, rcu, gpio;
nx_time_us_t now, powered, calibrated;
unsigned calibrations, conversions, reads, wait_ticks, polls;
bool freeze, inhibit_cal, inhibit_eoc, stuck_on, running, irq, overflow;
uint32_t last_ctl;
constexpr size_t ctl = 8 / 4, data = 0x4c / 4;
void tick() {
    ++polls;
    uint32_t& c = adc[ctl];
    if (!(last_ctl & ADC_CTL1_ADCON) && (c & ADC_CTL1_ADCON))
        powered = now;
    if (stuck_on && (last_ctl & ADC_CTL1_ADCON))
        c |= ADC_CTL1_ADCON;
    if (!(c & ADC_CTL1_ADCON)) {
        c &= ~static_cast<uint32_t>(ADC_CTL1_CLB | ADC_CTL1_SWRCST);
        running = false;
    }
    if ((c & ADC_CTL1_CLB) && !inhibit_cal) {
        EXPECT_GE(now - powered, 2U);
        calibrated = now;
        ++calibrations;
        c &= ~static_cast<uint32_t>(ADC_CTL1_CLB);
    }
    if (c & ADC_CTL1_SWRCST) {
        c &= ~static_cast<uint32_t>(ADC_CTL1_SWRCST);
        running = true;
        wait_ticks = 4;
        ++conversions;
    }
    if (running && !inhibit_eoc && wait_ticks-- == 0U) {
        running = false;
        adc[0] |= overflow ? ADC_STAT_ROVF | ADC_STAT_EOC : ADC_STAT_EOC;
        adc[data] = 0xa35;
    }
    last_ctl = c;
}

class SingleShot : public ::testing::Test {
  protected:
    nx_gd470_adc_t state{};
    nx_adc_port_t port{&nx_gd470_adc_ops, &state};
    uint16_t out[2] = {0xbeef, 0xcafe};
    size_t count = 17;
    void SetUp() override {
        adc = {};
        rcu = {};
        gpio = {};
        now = 10;
        powered = calibrated = 0;
        calibrations = conversions = reads = wait_ticks = polls = 0;
        freeze = inhibit_cal = inhibit_eoc = stuck_on = running = irq =
            overflow = false;
        last_ctl = 0;
    }
    nx_result_t sample() {
        return nx_adc_port_sample(&port, out, 2, now + 200, &count);
    }
};
TEST_F(SingleShot, CalibratesAndReportsTheExactRightAlignedTiming) {
    ASSERT_EQ(nx_gd470_adc_prepare(&state), NX_SUCCESS);
    EXPECT_EQ(calibrations, 1U);
    EXPECT_EQ(adc[0x34 / 4], 10U);
    EXPECT_EQ(adc[0x0c / 4], 7U);
    EXPECT_EQ(gpio[0] & 3U, 3U);
    EXPECT_EQ(adc[0x304 / 4], 0U);
    nx_adc_info_t info{};
    nx_adc_sequence_info_t seq{};
    ASSERT_EQ(nx_adc_port_info(&port, &info), NX_SUCCESS);
    ASSERT_EQ(nx_adc_port_sequence_info(&port, &seq), NX_SUCCESS);
    EXPECT_EQ(info.resolution_bits, 12U);
    EXPECT_EQ(info.reference_mv, 3300U);
    EXPECT_EQ(seq.scan_ticks, 492U);
    EXPECT_EQ(seq.ticks_per_second, 8000000U);
    ASSERT_EQ(sample(), NX_SUCCESS);
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(out[0], 0xa35);
    EXPECT_EQ(out[1], 0xcafe);
    EXPECT_EQ(reads, 1U);
    EXPECT_EQ(conversions, 1U);
    EXPECT_EQ(nx_gd470_adc_close(&state), NX_SUCCESS);
    EXPECT_EQ(gpio[0] & 3U, 0U);
    EXPECT_EQ(rcu[0x44 / 4], 0U);
    EXPECT_EQ(rcu[0x30 / 4], 0U);
}
TEST_F(SingleShot, PreservesAlreadyClockedGpioAndOtherPads) {
    rcu[0x30 / 4] = RCU_AHB1EN_PCEN;
    gpio[0] = 0xa4;
    gpio[0x0c / 4] = 0x51;
    ASSERT_EQ(nx_gd470_adc_prepare(&state), NX_SUCCESS);
    ASSERT_EQ(nx_gd470_adc_close(&state), NX_SUCCESS);
    EXPECT_EQ(gpio[0], 0xa4U);
    EXPECT_EQ(gpio[0x0c / 4], 0x51U);
    EXPECT_EQ(rcu[0x30 / 4], RCU_AHB1EN_PCEN);
}
TEST_F(SingleShot, ForeignGroupClockAlignmentAndDividerAreNotOverwritten) {
    rcu[0x44 / 4] = RCU_APB2EN_ADC1EN;
    EXPECT_EQ(nx_gd470_adc_prepare(&state), NX_ERROR_BUSY);
    EXPECT_EQ(rcu[0x44 / 4], RCU_APB2EN_ADC1EN);
    rcu[0x44 / 4] = 0;
    adc[0x304 / 4] = 1U << 16;
    EXPECT_EQ(nx_gd470_adc_prepare(&state), NX_ERROR_BUSY);
    EXPECT_EQ(adc[0x304 / 4], 1U << 16);
    adc[0x304 / 4] = 0;
    adc[ctl] = ADC_CTL1_DAL;
    EXPECT_EQ(nx_gd470_adc_prepare(&state), NX_ERROR_BUSY);
    EXPECT_EQ(adc[ctl], ADC_CTL1_DAL);
}
TEST_F(SingleShot,
       ChangedSharedClockPreventsSamplingAndPadLocksPreventAdmission) {
    gpio[0x1c / 4] = GPIO_LOCK_LK0;
    EXPECT_EQ(nx_gd470_adc_prepare(&state), NX_ERROR_BUSY);
    EXPECT_EQ(rcu[0x44 / 4], 0U);
    gpio[0x1c / 4] = 0;
    ASSERT_EQ(nx_gd470_adc_prepare(&state), NX_SUCCESS);
    adc[0x304 / 4] = 1U << 16;
    EXPECT_EQ(sample(), NX_ERROR_IO);
    EXPECT_EQ(adc[0x304 / 4], 1U << 16);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(conversions, 0U);
}
TEST_F(SingleShot, StalledClockAndCalibrationHaveBoundedRollback) {
    freeze = true;
    EXPECT_EQ(nx_gd470_adc_prepare(&state), NX_ERROR_TIMEOUT);
    EXPECT_EQ(calibrations, 0U);
    EXPECT_LT(polls, 50000U);
    EXPECT_EQ(rcu[0x44 / 4], 0U);
    freeze = false;
    inhibit_cal = true;
    EXPECT_EQ(nx_gd470_adc_prepare(&state), NX_ERROR_TIMEOUT);
    EXPECT_EQ(conversions, 0U);
    EXPECT_EQ(rcu[0x44 / 4], 0U);
}
TEST_F(SingleShot, TimeoutDoesNotPublishAndRecalibratesBeforeReuse) {
    ASSERT_EQ(nx_gd470_adc_prepare(&state), NX_SUCCESS);
    inhibit_eoc = true;
    EXPECT_EQ(sample(), NX_ERROR_TIMEOUT);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(out[0], 0xbeef);
    EXPECT_EQ(reads, 0U);
    EXPECT_FALSE(running);
    inhibit_eoc = false;
    EXPECT_EQ(sample(), NX_SUCCESS);
    EXPECT_EQ(calibrations, 2U);
    EXPECT_EQ(count, 1U);
}
TEST_F(SingleShot, StopReadbackFailureRetainsHardwareUntilRetry) {
    ASSERT_EQ(nx_gd470_adc_prepare(&state), NX_SUCCESS);
    stuck_on = true;
    inhibit_eoc = true;
    EXPECT_EQ(sample(), NX_ERROR_IO);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(sample(), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd470_adc_close(&state), NX_ERROR_IO);
    EXPECT_NE(rcu[0x44 / 4] & RCU_APB2EN_ADC0EN, 0U);
    stuck_on = false;
    EXPECT_EQ(nx_gd470_adc_close(&state), NX_SUCCESS);
    EXPECT_EQ(rcu[0x44 / 4], 0U);
}
TEST_F(SingleShot, ForeignOrInvalidRequestsCannotTriggerOrPublish) {
    ASSERT_EQ(nx_gd470_adc_prepare(&state), NX_SUCCESS);
    irq = true;
    EXPECT_EQ(sample(), NX_ERROR_CONTEXT);
    irq = false;
    EXPECT_EQ(nx_adc_port_sample(&port, out, 0, now + 100, &count),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_adc_port_sample(&port, out, 2, now + 1,
                                 reinterpret_cast<size_t*>(out)),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_adc_port_sample(&port, out, 2, now, &count), NX_ERROR_TIMEOUT);
    EXPECT_EQ(conversions, 0U);
    overflow = true;
    EXPECT_EQ(sample(), NX_ERROR_IO);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(reads, 0U);
}
} /* namespace */
extern "C" volatile uint32_t* nx_test_adc_register(uint32_t address) {
    tick();
    if (address >= ADC0 && address < ADC0 + sizeof(adc)) {
        size_t off = (address - ADC0) / 4;
        if (off == data) {
            ++reads;
            adc[0] &= ~static_cast<uint32_t>(ADC_STAT_EOC);
        }
        return &adc[off];
    }
    if (address >= GPIOC && address < GPIOC + sizeof(gpio))
        return &gpio[(address - GPIOC) / 4];
    EXPECT_GE(address, RCU_BASE);
    EXPECT_LT(address, RCU_BASE + sizeof(rcu));
    return &rcu[(address - RCU_BASE) / 4];
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    tick();
    return freeze ? now : ++now;
}
extern "C" bool nx_gd32_system_ready(void) {
    return true;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return irq;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return false;
}
extern "C" void nx_arch_dsb(void) {
    tick();
}
