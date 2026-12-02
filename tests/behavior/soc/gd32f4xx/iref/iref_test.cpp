/**
 * \file            iref_test.cpp
 * \brief           Production current-reference transport over the original SPL
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_iref.h"
#include "gd32f4xx_rcu.h"
#include "iref.h"
#include "nexus/arch/arch.h"
#include "nexus/soc/gd32_iref_trim.h"
#include <array>
#include <gtest/gtest.h>
namespace {
std::array<uint32_t, 64> rcu, gpio;
uint32_t ctl, last;
bool stick_enable, drop_step, drop_trim, irq, clock_ok;
unsigned energizations, disable_edges;
void observe() {
    if (stick_enable && (last & IREF_CTL_CREN))
        ctl |= IREF_CTL_CREN;
    if (drop_trim)
        ctl = (ctl & ~static_cast<uint32_t>(IREF_CTL_CPT)) |
              (last & IREF_CTL_CPT);
    if (drop_step)
        ctl &= ~static_cast<uint32_t>(IREF_CTL_CSDT);
    if ((last & IREF_CTL_CREN) && (ctl & IREF_CTL_CREN)) {
        EXPECT_EQ(ctl, last) << "live bias was reprogrammed";
    }
    if (!(last & IREF_CTL_CREN) && (ctl & IREF_CTL_CREN))
        ++energizations;
    if ((last & IREF_CTL_CREN) && !(ctl & IREF_CTL_CREN))
        ++disable_edges;
    last = ctl;
}
class Bias : public ::testing::Test {
  protected:
    nx_gd_iref_t state{};
    nx_current_ref_port_t port{&nx_gd_iref_ops, &state};
    nx_current_ref_setting_t value{};
    nx_result_t set(int32_t ua) {
        return nx_current_ref_port_set(&port, ua);
    }
    nx_result_t setting() {
        return nx_current_ref_port_setting(&port, &value);
    }
    void SetUp() override {
        rcu = {};
        gpio = {};
        ctl = last = 0xf00U;
        stick_enable = drop_step = drop_trim = irq = false;
        clock_ok = true;
        energizations = disable_edges = 0;
    }
};
TEST_F(Bias, LowPowerRangeSourceSinkAndZeroDisableAtExactMicroamps) {
    ASSERT_EQ(nx_gd_iref_prepare_low(&state), NX_SUCCESS);
    EXPECT_EQ(energizations, 0U);
    ASSERT_EQ(setting(), NX_SUCCESS);
    EXPECT_EQ(value.step_ua, 1U);
    EXPECT_EQ(value.max_magnitude_ua, 63U);
    EXPECT_EQ(value.setpoint_ua, 0);
    EXPECT_EQ(gpio[0] & 3U, 3U);
    ASSERT_EQ(set(63), NX_SUCCESS);
    ASSERT_EQ(setting(), NX_SUCCESS);
    EXPECT_EQ(value.setpoint_ua, 63);
    EXPECT_EQ(ctl & 0x3fU, 63U);
    ASSERT_EQ(set(-1), NX_SUCCESS);
    ASSERT_EQ(setting(), NX_SUCCESS);
    EXPECT_EQ(value.setpoint_ua, -1);
    EXPECT_EQ(ctl & IREF_CTL_SCMOD, IREF_CTL_SCMOD);
    EXPECT_EQ(disable_edges, 1U);
    ASSERT_EQ(set(0), NX_SUCCESS);
    ASSERT_EQ(setting(), NX_SUCCESS);
    EXPECT_EQ(value.setpoint_ua, 0);
    EXPECT_EQ(ctl & IREF_CTL_CREN, 0U);
    EXPECT_EQ(ctl & IREF_CTL_CPT, 0xf00U);
    EXPECT_EQ(nx_gd_iref_close(&state), NX_SUCCESS);
    EXPECT_EQ(ctl, 0xf00U);
    EXPECT_EQ(rcu[0xe4 / 4], 0U);
    EXPECT_EQ(rcu[0x30 / 4], 0U);
}
TEST_F(Bias, HighCurrentSixBitCodeRejectsRemaindersAndOverflow) {
    ASSERT_EQ(nx_gd_iref_prepare_high(&state), NX_SUCCESS);
    ASSERT_EQ(set(-504), NX_SUCCESS);
    ASSERT_EQ(setting(), NX_SUCCESS);
    EXPECT_EQ(value.setpoint_ua, -504);
    EXPECT_EQ(value.step_ua, 8U);
    EXPECT_EQ(value.max_magnitude_ua, 504U);
    for (int32_t n : {-505, -9, 1, 7, 503, 505, INT32_MIN, INT32_MAX})
        EXPECT_EQ(set(n), NX_ERROR_INVALID);
    EXPECT_EQ(energizations, 1U);
    EXPECT_EQ(disable_edges, 0U);
    ASSERT_EQ(set(-504), NX_SUCCESS);
    EXPECT_EQ(disable_edges, 0U);
    ASSERT_EQ(nx_gd_iref_close(&state), NX_SUCCESS);
}
TEST_F(Bias, PreservesOtherGpioPinsAndClockOwnership) {
    gpio[0] = 0xa4U;
    gpio[3] = 0x51U;
    rcu[0x30 / 4] = RCU_AHB1EN_PBEN;
    ASSERT_EQ(nx_gd_iref_prepare_low(&state), NX_SUCCESS);
    ASSERT_EQ(set(10), NX_SUCCESS);
    ASSERT_EQ(nx_gd_iref_close(&state), NX_SUCCESS);
    EXPECT_EQ(rcu[0x30 / 4], RCU_AHB1EN_PBEN);
    EXPECT_EQ(gpio[0], 0xa4U);
    EXPECT_EQ(gpio[3], 0x51U);
}
TEST_F(Bias, RefusesForeignGateTrimAndLockedPadWithoutChangingThem) {
    rcu[0xe4 / 4] = RCU_ADDAPB1EN_IREFEN;
    EXPECT_EQ(nx_gd_iref_prepare_low(&state), NX_ERROR_BUSY);
    EXPECT_EQ(rcu[0xe4 / 4], RCU_ADDAPB1EN_IREFEN);
    rcu[0xe4 / 4] = 0;
    ctl = 0x1e00U;
    EXPECT_EQ(nx_gd_iref_prepare_low(&state), NX_ERROR_BUSY);
    EXPECT_EQ(ctl, 0x1e00U);
    ctl = 0xf00U;
    gpio[7] = GPIO_LOCK_LK0;
    EXPECT_EQ(nx_gd_iref_prepare_low(&state), NX_ERROR_BUSY);
    EXPECT_EQ(rcu[0x30 / 4], 0U);
    EXPECT_EQ(rcu[0xe4 / 4], 0U);
}
TEST_F(Bias, AStuckEnabledOutputKeepsBothClocksAndRejectsReversal) {
    ASSERT_EQ(nx_gd_iref_prepare_low(&state), NX_SUCCESS);
    ASSERT_EQ(set(14), NX_SUCCESS);
    stick_enable = true;
    EXPECT_EQ(set(-7), NX_ERROR_IO);
    EXPECT_EQ(ctl & IREF_CTL_SCMOD, 0U);
    EXPECT_EQ(set(4), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd_iref_close(&state), NX_ERROR_IO);
    EXPECT_NE(rcu[0xe4 / 4] & RCU_ADDAPB1EN_IREFEN, 0U);
    EXPECT_EQ(gpio[0] & 3U, 3U);
    stick_enable = false;
    EXPECT_EQ(nx_gd_iref_close(&state), NX_SUCCESS);
    EXPECT_EQ(ctl, 0xf00U);
}
TEST_F(Bias, RejectedReadbackCannotEnergizeAndDoesNotPublishASensorValue) {
    ASSERT_EQ(nx_gd_iref_prepare_high(&state), NX_SUCCESS);
    drop_step = true;
    EXPECT_EQ(set(16), NX_ERROR_IO);
    EXPECT_EQ(energizations, 0U);
    value.setpoint_ua = 123;
    EXPECT_NE(setting(), NX_SUCCESS);
    EXPECT_EQ(value.setpoint_ua, 123);
    drop_step = false;
    EXPECT_EQ(nx_gd_iref_close(&state), NX_SUCCESS);
}
TEST_F(Bias, RejectsOutputAliasesAndWrongContext) {
    ASSERT_EQ(nx_gd_iref_prepare_low(&state), NX_SUCCESS);
    EXPECT_EQ(nx_current_ref_port_setting(
                  &port, reinterpret_cast<nx_current_ref_setting_t*>(&port)),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_current_ref_port_setting(
                  &port, reinterpret_cast<nx_current_ref_setting_t*>(
                             &state.previous_pull)),
              NX_ERROR_INVALID);
    irq = true;
    EXPECT_EQ(set(1), NX_ERROR_CONTEXT);
    EXPECT_EQ(energizations, 0U);
}
TEST_F(Bias, OfflineTrimSurvivesSignedSetpointsAndCloseRestoresResetCode) {
    ASSERT_EQ(nx_gd_iref_prepare_high(&state), NX_SUCCESS);
    uint32_t code = UINT32_MAX;
    ASSERT_EQ(nx_gd32_iref_trim_read(&port, &code), NX_SUCCESS);
    EXPECT_EQ(code, 15U);
    for (uint32_t trim : {0U, 31U, 17U}) {
        ASSERT_EQ(nx_gd32_iref_trim_write(&port, trim), NX_SUCCESS);
        ASSERT_EQ(nx_gd32_iref_trim_read(&port, &code), NX_SUCCESS);
        EXPECT_EQ(code, trim);
        for (int32_t ua : {16, -24}) {
            ASSERT_EQ(set(ua), NX_SUCCESS);
            const uint32_t active = ctl;
            code = UINT32_MAX;
            EXPECT_EQ(nx_gd32_iref_trim_write(&port, 15), NX_ERROR_BUSY);
            EXPECT_EQ(nx_gd32_iref_trim_read(&port, &code), NX_ERROR_BUSY);
            EXPECT_EQ(code, UINT32_MAX);
            EXPECT_EQ(ctl, active);
            EXPECT_EQ((ctl >> 8) & 31U, trim);
            ASSERT_EQ(setting(), NX_SUCCESS);
            EXPECT_EQ(value.setpoint_ua, ua);
        }
        ASSERT_EQ(set(0), NX_SUCCESS);
    }
    EXPECT_EQ(nx_gd_iref_close(&state), NX_SUCCESS);
    EXPECT_EQ(ctl, 0xf00U);
}
TEST_F(Bias, FailedTrimAndRestoreRetainControlForRetry) {
    ASSERT_EQ(nx_gd_iref_prepare_low(&state), NX_SUCCESS);
    ASSERT_EQ(nx_gd32_iref_trim_write(&port, 4), NX_SUCCESS);
    drop_trim = true;
    EXPECT_EQ(nx_gd32_iref_trim_write(&port, 11), NX_ERROR_IO);
    EXPECT_EQ(energizations, 0U);
    EXPECT_EQ(set(1), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd_iref_close(&state), NX_ERROR_IO);
    EXPECT_NE(rcu[0xe4 / 4] & RCU_ADDAPB1EN_IREFEN, 0U);
    drop_trim = false;
    EXPECT_EQ(nx_gd_iref_close(&state), NX_SUCCESS);
    EXPECT_EQ(ctl, 0xf00U);
}
TEST_F(Bias, RejectsUnavailableTrimBadCodeAndAliasedDestination) {
    uint32_t code = 99;
    EXPECT_EQ(nx_gd32_iref_trim_read(&port, &code), NX_ERROR_STATE);
    nx_current_ref_ops_t other_ops{};
    nx_current_ref_port_t other{&other_ops, &state};
    EXPECT_EQ(nx_gd32_iref_trim_write(&other, 3), NX_ERROR_UNSUPPORTED);
    ASSERT_EQ(nx_gd_iref_prepare_low(&state), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_iref_trim_write(&port, 32), NX_ERROR_INVALID);
    EXPECT_EQ(nx_gd32_iref_trim_write(&port, UINT32_MAX), NX_ERROR_INVALID);
    EXPECT_EQ(nx_gd32_iref_trim_read(&port, &state.expected), NX_ERROR_INVALID);
    EXPECT_EQ(nx_gd32_iref_trim_read(&port, reinterpret_cast<uint32_t*>(&port)),
              NX_ERROR_INVALID);
    irq = true;
    EXPECT_EQ(nx_gd32_iref_trim_write(&port, 3), NX_ERROR_CONTEXT);
    EXPECT_EQ(nx_gd32_iref_trim_read(&port, &code), NX_ERROR_CONTEXT);
    EXPECT_EQ(code, 99U);
    EXPECT_EQ(ctl, 0xf00U);
}
} /* namespace */
extern "C" volatile uint32_t* nx_test_iref_register(uint32_t a) {
    observe();
    if (a == IREF_BASE + 0x300U)
        return &ctl;
    if (a >= GPIOB && a < GPIOB + sizeof(gpio))
        return &gpio[(a - GPIOB) / 4];
    EXPECT_GE(a, RCU_BASE);
    EXPECT_LT(a, RCU_BASE + sizeof(rcu));
    return &rcu[(a - RCU_BASE) / 4];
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
extern "C" bool nx_gd32_system_ready(void) {
    return clock_ok;
}
extern "C" void nx_arch_dsb(void) {
    observe();
}
