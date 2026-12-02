/**
 * \file            dac_test.cpp
 * \brief           GD32 DAC direct and TIMER5 output, isolation and release
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dac.h"
#include "dac_timer.h"
#include "gd32f4xx_dac.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"
#include <array>
#include <gtest/gtest.h>

namespace {
std::array<uint32_t, 64> dac, gpio, timer5;
std::array<uint32_t, 256> rcu;
uint32_t* previous;
uint32_t previous_value, previous_address;
unsigned dual_stores, single_stores, dac_accesses;
bool privileged, in_isr, masked, ready, hold_data, hold_enable, hold_disable,
    hold_clock, hold_mode, stalled_time, advance_on_output_read;
bool hold_timer_stop, advance_on_timer_start;
bool late_after_trigger_withdrawal, hold_timer_update;
unsigned timer_restarts;
nx_time_us_t now_us, late_edge_at;
uint32_t late_code;
constexpr unsigned apb = 0x40U / 4U, ahb = 0x30U / 4U;
constexpr unsigned apb_reset = 0x20U / 4U, timer_car = 0x2cU / 4U;
constexpr unsigned timer_intf = 0x10U / 4U, timer_event = 0x14U / 4U;
constexpr unsigned timer_cnt = 0x24U / 4U;
constexpr unsigned dac_do = 0x2cU / 4U, dac_dh = 8U / 4U;
constexpr uint32_t analog = (3U << 8U) | (3U << 10U);
constexpr uint32_t outputs = DAC_CTL0_DEN0 | DAC_CTL0_DEN1;

void hardware() {
    if (previous && *previous != previous_value) {
        const uint32_t value = *previous;
        if (previous == &rcu[apb] && hold_clock)
            *previous = previous_value;
        else if (previous == &rcu[apb_reset] &&
                 (value & RCU_APB1RST_TIMER5RST)) {
            timer5 = {};
            timer5[timer_car] = UINT16_MAX;
        } else if (previous == &timer5[0]) {
            if (hold_timer_stop && (previous_value & TIMER_CTL0_CEN) &&
                !(value & TIMER_CTL0_CEN)) {
                *previous = previous_value;
            }
            if (advance_on_timer_start && (value & TIMER_CTL0_CEN) &&
                !(previous_value & TIMER_CTL0_CEN)) {
                now_us += 1000U;
            }
        } else if (previous == &timer5[timer_event] &&
                   (value & TIMER_SWEVG_UPG)) {
            timer5[timer_event] = 0U;
            if (!hold_timer_update) {
                timer5[timer_cnt] = 0U;
                timer5[timer_intf] |= TIMER_FLAG_UP;
                ++timer_restarts;
            }
        } else if (previous == &gpio[0] && hold_mode)
            *previous = previous_value;
        else if (previous == &dac[0]) {
            if (hold_enable)
                *previous &= ~(~previous_value & outputs);
            if (hold_disable)
                *previous |= previous_value & outputs;
            if (late_after_trigger_withdrawal &&
                (previous_value & DAC_CTL0_DTEN0) &&
                !(value & DAC_CTL0_DTEN0)) {
                late_edge_at = now_us + 2U;
                late_code = dac[dac_dh];
            }
        } else if (previous_address >= DAC0 + 8U &&
                   previous_address <= DAC0 + 0x28U) {
            unsigned offset = previous_address - DAC0;
            unsigned first = 0, last = 0;
            uint32_t lower = value, upper = 0;
            unsigned alignment = 0;
            if (offset >= 0x20U) {
                ++dual_stores;
                last = 1;
                alignment = (offset - 0x20U) / 4U;
                upper = value >> (alignment == 2U ? 8U : 16U);
            } else {
                ++single_stores;
                first = last = offset >= 0x14U ? 1U : 0U;
                alignment = (offset - (first ? 0x14U : 8U)) / 4U;
            }
            for (unsigned ch = first; ch <= last; ++ch) {
                uint32_t native = ch == 1U && first == 0U ? upper : lower;
                if (alignment == 1U)
                    native >>= 4U;
                else if (alignment == 2U)
                    native = (native & 255U) << 4U;
                native &= 4095U;
                dac[(ch ? 0x14U : 8U) / 4U] = native;
                const uint32_t channel_trigger =
                    ch == 0U ? DAC_CTL0_DTEN0 : DAC_CTL0_DTEN1;
                if (!hold_data && !(dac[0] & channel_trigger))
                    dac[(0x2cU + ch * 4U) / 4U] = native;
            }
        }
    }
    previous = nullptr;
}
void reset_model() {
    dac = {};
    gpio = {};
    rcu = {};
    timer5 = {};
    timer5[timer_car] = UINT16_MAX;
    hold_timer_stop = advance_on_timer_start = false;
    late_after_trigger_withdrawal = hold_timer_update = false;
    timer_restarts = 0U;
    late_edge_at = late_code = 0U;
    previous = nullptr;
    previous_value = previous_address = 0;
    dual_stores = single_stores = dac_accesses = 0;
    privileged = ready = true;
    in_isr = masked = hold_data = hold_enable = hold_disable = hold_clock =
        hold_mode = stalled_time = advance_on_output_read = false;
    now_us = 10;
}
class DirectDac : public testing::Test {
  protected:
    nx_gd32_dac_t owner{};
    nx_gd32_dac_config_t config{NX_DAC_FORMAT_U12_RIGHT, {100, 200}, 3, true};
    nx_dac_port_t port{&nx_gd32_dac_ops, &owner};
    void SetUp() override {
        reset_model();
    }
    void TearDown() override {
        privileged = ready = true;
        in_isr = masked = hold_data = hold_enable = hold_disable = hold_clock =
            hold_mode = stalled_time = advance_on_output_read = false;
        if (owner.config) {
            rcu[apb] |= RCU_APB1EN_DACEN;
            rcu[ahb] |= RCU_AHB1EN_PAEN;
        }
        EXPECT_EQ(nx_gd32_dac_close(&owner), NX_SUCCESS);
        hardware();
    }
    void Prepare() {
        ASSERT_EQ(nx_gd32_dac_prepare(&owner, &config), NX_SUCCESS);
        hardware();
    }
    void Start() {
        Prepare();
        ASSERT_EQ(nx_dac_port_start(&port, 0U, now_us + 100U), NX_SUCCESS);
    }
};
} /* namespace */
extern "C" volatile uint32_t* nx_gd_dac_test_register(uint32_t address) {
    hardware();
    previous_address = address;
    if (address >= DAC0 && address < DAC0 + sizeof(dac)) {
        EXPECT_NE(rcu[apb] & RCU_APB1EN_DACEN, 0U);
        previous = &dac[(address - DAC0) / 4U];
        ++dac_accesses;
        if (advance_on_output_read &&
            (address == DAC0 + 0x2cU || address == DAC0 + 0x30U))
            now_us += 100U;
    } else if (address >= GPIOA && address < GPIOA + sizeof(gpio)) {
        EXPECT_NE(rcu[ahb] & RCU_AHB1EN_PAEN, 0U);
        previous = &gpio[(address - GPIOA) / 4U];
    } else if (address >= TIMER5 && address < TIMER5 + sizeof(timer5)) {
        EXPECT_NE(rcu[apb] & RCU_APB1EN_TIMER5EN, 0U);
        previous = &timer5[(address - TIMER5) / 4U];
    } else if (address >= RCU_BASE && address < RCU_BASE + sizeof(rcu))
        previous = &rcu[(address - RCU_BASE) / 4U];
    else {
        ADD_FAILURE() << "Unexpected MMIO " << address;
        previous = &dac.back();
    }
    previous_value = *previous;
    return previous;
}
extern "C" bool nx_arch_is_privileged(void) {
    return privileged;
}
extern "C" bool nx_arch_in_isr(void) {
    return in_isr;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return masked;
}
extern "C" bool nx_gd32_system_ready(void) {
    return ready;
}
extern "C" void nx_arch_dsb(void) {
    hardware();
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    if (!stalled_time)
        ++now_us;
    if (late_edge_at != 0U && now_us >= late_edge_at) {
        dac[dac_do] = late_code;
        late_edge_at = 0U;
    }
    return now_us;
}

TEST_F(DirectDac, PreparationClaimsOnlyPadsAndDoesNotEnableAnalogOutputs) {
    Prepare();
    EXPECT_EQ(dac[0] & outputs, 0U);
    EXPECT_EQ(gpio[0] & analog, analog);
    nx_dac_info_t info{};
    ASSERT_EQ(nx_dac_port_info(&port, &info), NX_SUCCESS);
    EXPECT_EQ(info.channel_mask, 3U);
    EXPECT_EQ(info.maximum_code, 4095U);
    EXPECT_EQ(info.code_bits, 12U);
    EXPECT_FALSE(info.timer_trigger);
    EXPECT_FALSE(info.software_trigger);
}
TEST_F(DirectDac, PairUsesOneConcurrentStoreAndNoScalarHoldingStores) {
    Prepare();
    const unsigned pairs = dual_stores, singles = single_stores;
    ASSERT_EQ(nx_dac_port_write_pair(&port, 0x123U, 0xabcU), NX_SUCCESS);
    hardware();
    EXPECT_EQ(dual_stores, pairs + 1U);
    EXPECT_EQ(single_stores, singles);
    EXPECT_EQ(dac[0x20U / 4U], 0x0abc0123U);
    EXPECT_EQ(dac[0x2cU / 4U], 0x123U);
    EXPECT_EQ(dac[0x30U / 4U], 0xabcU);
}
TEST_F(DirectDac,
       SingleChannelAuthorityRejectsBothOtherWriteAndPairBeforeEffects) {
    config.channels = 1U;
    config.idle_codes[1] = 0U;
    Prepare();
    const unsigned stores = dual_stores + single_stores;
    EXPECT_EQ(nx_dac_port_write(&port, 2U, 1U), NX_ERROR_PERMISSION);
    EXPECT_EQ(nx_dac_port_write_pair(&port, 1U, 2U), NX_ERROR_PERMISSION);
    EXPECT_EQ(dual_stores + single_stores, stores);
    EXPECT_EQ(dac[0x30U / 4U], 0U);
}
TEST_F(DirectDac, SecondOnlyMapsPublicChannelTwoToPhysicalOutOne) {
    config.channels = 2U;
    config.idle_codes[0] = 0U;
    Prepare();
    EXPECT_EQ(nx_dac_port_write(&port, 1U, 1U), NX_ERROR_PERMISSION);
    ASSERT_EQ(nx_dac_port_write(&port, 2U, 512U), NX_SUCCESS);
    EXPECT_EQ(dac[0x2cU / 4U], 0U);
    EXPECT_EQ(dac[0x30U / 4U], 512U);
}
TEST_F(DirectDac, EightBitCodesAreScaledByHardwareAndNormalizedOnObservation) {
    config.format = NX_DAC_FORMAT_U8;
    Prepare();
    ASSERT_EQ(nx_dac_port_write_pair(&port, 255U, 128U), NX_SUCCESS);
    EXPECT_EQ(dac[0x2cU / 4U], 4080U);
    nx_dac_state_t state{};
    ASSERT_EQ(nx_dac_port_state(&port, &state), NX_SUCCESS);
    EXPECT_EQ(state.output_codes[0], 255U);
    EXPECT_EQ(state.output_codes[1], 128U);
    EXPECT_EQ(state.code_bits, 8U);
    EXPECT_EQ(nx_dac_port_write(&port, 1U, 256U), NX_ERROR_INVALID);
}
TEST_F(DirectDac, LeftAlignedPairUsesPublicTwelveBitCodesAndOneNativeStore) {
    config.format = NX_DAC_FORMAT_U12_LEFT;
    Prepare();
    ASSERT_EQ(nx_dac_port_write_pair(&port, 0x123U, 0xabcU), NX_SUCCESS);
    EXPECT_EQ(dac[0x24U / 4U], 0xabc01230U);
    nx_dac_state_t state{};
    ASSERT_EQ(nx_dac_port_state(&port, &state), NX_SUCCESS);
    EXPECT_EQ(state.output_codes[0], 0x123U);
    EXPECT_EQ(state.output_codes[1], 0xabcU);
}
TEST_F(DirectDac, InvalidConfigurationRejectsWithoutClockOrPadEffects) {
    config.channels = 0U;
    EXPECT_EQ(nx_gd32_dac_prepare(&owner, &config), NX_ERROR_INVALID);
    config.channels = 3U;
    config.idle_codes[1] = 4096U;
    EXPECT_EQ(nx_gd32_dac_prepare(&owner, &config), NX_ERROR_INVALID);
    EXPECT_EQ(rcu[apb], 0U);
    EXPECT_EQ(rcu[ahb], 0U);
    EXPECT_EQ(gpio[0], 0U);
}
TEST_F(DirectDac, StartIncludesDeclaredWakeupAndStopHoldsIdleUntilFullClose) {
    Start();
    EXPECT_GE(now_us, 20U);
    EXPECT_EQ(dac[0] & outputs, outputs);
    ASSERT_EQ(nx_dac_port_write_pair(&port, 12U, 34U), NX_SUCCESS);
    ASSERT_EQ(nx_dac_port_stop(&port, now_us + 100U), NX_SUCCESS);
    EXPECT_EQ(dac[0] & outputs, outputs);
    EXPECT_EQ(dac[0x2cU / 4U], 100U);
    EXPECT_EQ(dac[0x30U / 4U], 200U);
    ASSERT_EQ(nx_gd32_dac_close(&owner), NX_SUCCESS);
    EXPECT_EQ(dac[0], 0U);
    EXPECT_EQ(rcu[apb] & RCU_APB1EN_DACEN, 0U);
    EXPECT_EQ(rcu[ahb] & RCU_AHB1EN_PAEN, 0U);
    EXPECT_EQ(owner.config, nullptr);
}
TEST_F(DirectDac, ExpiredOrInsufficientDeadlineDoesNotEnableOutputs) {
    Prepare();
    EXPECT_EQ(nx_dac_port_start(&port, 0U, now_us), NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_dac_port_start(&port, 0U, now_us + 5U), NX_ERROR_TIMEOUT);
    EXPECT_EQ(dac[0] & outputs, 0U);
}
TEST_F(DirectDac,
       StalledClockHasBoundedStartupAndRetainsEnabledHardwareForClose) {
    Prepare();
    stalled_time = true;
    EXPECT_EQ(nx_dac_port_start(&port, 0U, NX_DEADLINE_NEVER),
              NX_ERROR_TIMEOUT);
    EXPECT_NE(dac[0] & outputs, 0U);
    EXPECT_NE(owner.config, nullptr);
}
TEST_F(DirectDac, DirectModeNeverClaimsAClockedOrSoftwareTrigger) {
    Prepare();
    EXPECT_EQ(nx_dac_port_start(&port, 1000U, now_us + 100U), NX_ERROR_INVALID);
    EXPECT_EQ(nx_dac_port_trigger(&port, 3U), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(dac[0] & (DAC_CTL0_DTEN0 | DAC_CTL0_DTEN1), 0U);
}
TEST_F(DirectDac, ContextViolationsHaveNoHardwareEffect) {
    in_isr = true;
    EXPECT_EQ(nx_gd32_dac_prepare(&owner, &config), NX_ERROR_CONTEXT);
    in_isr = false;
    masked = true;
    EXPECT_EQ(nx_gd32_dac_prepare(&owner, &config), NX_ERROR_CONTEXT);
    masked = false;
    privileged = false;
    EXPECT_EQ(nx_gd32_dac_prepare(&owner, &config), NX_ERROR_CONTEXT);
    EXPECT_EQ(rcu[apb], 0U);
    EXPECT_EQ(rcu[ahb], 0U);
}
TEST_F(DirectDac, ForeignEnabledDacIsNotAcquiredOrReset) {
    rcu[apb] = RCU_APB1EN_DACEN;
    dac[0] = DAC_CTL0_DEN1;
    EXPECT_EQ(nx_gd32_dac_prepare(&owner, &config), NX_ERROR_BUSY);
    EXPECT_EQ(owner.config, nullptr);
    EXPECT_EQ(dac[0], DAC_CTL0_DEN1);
}
TEST_F(DirectDac, LockedAnalogPadsRejectAndPartialAcquisitionCanClose) {
    rcu[ahb] = RCU_AHB1EN_PAEN;
    gpio[0x1cU / 4U] = GPIO_LOCK_LKK | GPIO_PIN_4;
    EXPECT_EQ(nx_gd32_dac_prepare(&owner, &config), NX_ERROR_BUSY);
    ASSERT_EQ(nx_gd32_dac_close(&owner), NX_SUCCESS);
    EXPECT_EQ(rcu[apb] & RCU_APB1EN_DACEN, 0U);
    EXPECT_NE(rcu[ahb] & RCU_AHB1EN_PAEN, 0U);
}
TEST_F(DirectDac, FailedPadProgrammingKeepsARecoverableOwner) {
    hold_mode = true;
    EXPECT_EQ(nx_gd32_dac_prepare(&owner, &config), NX_ERROR_IO);
    EXPECT_NE(owner.config, nullptr);
    hold_mode = false;
    EXPECT_EQ(nx_gd32_dac_close(&owner), NX_SUCCESS);
}
TEST_F(DirectDac, MissingEnableReadbackCannotClaimRunning) {
    Prepare();
    hold_enable = true;
    EXPECT_EQ(nx_dac_port_start(&port, 0U, now_us + 100U), NX_ERROR_IO);
    EXPECT_FALSE(owner.running);
}
TEST_F(DirectDac, StuckDisableRetainsPinsClocksAndOwnerUntilActualRetry) {
    Start();
    hold_disable = true;
    EXPECT_EQ(nx_gd32_dac_close(&owner), NX_ERROR_IO);
    EXPECT_NE(owner.config, nullptr);
    EXPECT_EQ(gpio[0] & analog, analog);
    EXPECT_NE(rcu[apb] & RCU_APB1EN_DACEN, 0U);
    hold_disable = false;
    EXPECT_EQ(nx_gd32_dac_close(&owner), NX_SUCCESS);
}
TEST_F(DirectDac, FailedDataReadbackLatchesFaultUntilIdleIsObserved) {
    Prepare();
    hold_data = true;
    EXPECT_EQ(nx_dac_port_write_pair(&port, 123U, 234U), NX_ERROR_IO);
    EXPECT_TRUE(owner.faulted);
    EXPECT_EQ(nx_dac_port_write(&port, 1U, 1U), NX_ERROR_STATE);
    hold_data = false;
    EXPECT_EQ(nx_dac_port_stop(&port, now_us + 100U), NX_SUCCESS);
    EXPECT_FALSE(owner.faulted);
}
TEST_F(DirectDac, ClockLossDoesNotAccessTheGatedRegisterBlockOrReleaseOwner) {
    Prepare();
    rcu[apb] &= ~static_cast<uint32_t>(RCU_APB1EN_DACEN);
    const unsigned accesses = dac_accesses;
    EXPECT_EQ(nx_dac_port_write(&port, 1U, 12U), NX_ERROR_IO);
    EXPECT_EQ(nx_gd32_dac_close(&owner), NX_ERROR_IO);
    EXPECT_EQ(dac_accesses, accesses);
    EXPECT_NE(owner.config, nullptr);
}
TEST_F(DirectDac, QueriesCannotOverwriteTheOwnerOrItsImmutableConfiguration) {
    Prepare();
    EXPECT_EQ(nx_dac_port_info(&port, reinterpret_cast<nx_dac_info_t*>(&owner)),
              NX_ERROR_INVALID);
    EXPECT_EQ(
        nx_dac_port_state(&port, reinterpret_cast<nx_dac_state_t*>(&config)),
        NX_ERROR_INVALID);
    EXPECT_EQ(config.channels, 3U);
}
TEST_F(DirectDac, StopDeadlineCoversTheFinalDigitalIdleObservation) {
    Start();
    ASSERT_EQ(nx_dac_port_write_pair(&port, 12U, 34U), NX_SUCCESS);
    EXPECT_EQ(nx_dac_port_stop(&port, now_us + 2U), NX_ERROR_TIMEOUT);
    EXPECT_TRUE(owner.running);
    EXPECT_NE(dac[0] & outputs, 0U);
}
TEST_F(DirectDac, DeadlineExhaustionRejectsBeforeEnable) {
    Prepare();
    now_us = UINT64_MAX - 5U;
    EXPECT_EQ(nx_dac_port_start(&port, 0U, NX_DEADLINE_NEVER),
              NX_ERROR_EXHAUSTED);
    EXPECT_EQ(dac[0] & outputs, 0U);
}
TEST_F(DirectDac, RestorePreservesPeerFieldsAndPreexistingGpioGate) {
    rcu[ahb] = RCU_AHB1EN_PAEN;
    gpio[0] = 0x55555555U;
    gpio[3] = 0xaaaaaaaaU;
    const uint32_t saved_mode = gpio[0] & analog;
    const uint32_t saved_pull = gpio[3] & analog;
    Prepare();
    gpio[0] ^= 3U << 20U;
    const uint32_t peer = gpio[0] & ~analog;
    ASSERT_EQ(nx_gd32_dac_close(&owner), NX_SUCCESS);
    EXPECT_EQ(gpio[0] & analog, saved_mode);
    EXPECT_EQ(gpio[3] & analog, saved_pull);
    EXPECT_EQ(gpio[0] & ~analog, peer);
    EXPECT_NE(rcu[ahb] & RCU_AHB1EN_PAEN, 0U);
}

TEST_F(DirectDac, StopDeadlineIncludesTimeSpentReadingMatchingIdleCodes) {
    Start();
    ASSERT_EQ(nx_dac_port_write_pair(&port, 12U, 34U), NX_SUCCESS);
    const nx_time_us_t deadline = now_us + 50U;
    advance_on_output_read = true;
    EXPECT_EQ(nx_dac_port_stop(&port, deadline), NX_ERROR_TIMEOUT);
    EXPECT_GT(now_us, deadline);
    EXPECT_TRUE(owner.running);
    EXPECT_TRUE(owner.faulted);
    EXPECT_NE(owner.config, nullptr);
    advance_on_output_read = false;
    EXPECT_EQ(nx_dac_port_stop(&port, now_us + 100U), NX_SUCCESS);
}

namespace {
class TimerDac : public testing::Test {
  protected:
    nx_gd32_dac_timer_t owner{};
    nx_gd32_dac_config_t config{NX_DAC_FORMAT_U12_RIGHT, {2048, 0}, 1, true};
    nx_dac_port_t port{&nx_gd32_dac_timer_ops, &owner};

    void SetUp() override {
        reset_model();
    }
    void TearDown() override {
        hold_timer_stop = advance_on_timer_start = false;
        EXPECT_EQ(nx_gd32_dac_timer_close(&owner), NX_SUCCESS);
        hardware();
    }

    void Prepare() {
        ASSERT_EQ(nx_gd32_dac_timer_prepare(&owner, &config), NX_SUCCESS);
        hardware();
    }

    void Update() {
        hardware();
        ASSERT_NE(timer5[0] & TIMER_CTL0_CEN, 0U);
        ASSERT_EQ(timer5[1] & TIMER_CTL1_MMC, TIMER_TRI_OUT_SRC_UPDATE);
        ASSERT_NE(dac[0] & DAC_CTL0_DTEN0, 0U);
        dac[dac_do] = dac[dac_dh];
    }
};

TEST_F(TimerDac, StagedInputChangesOutputOnlyAtObservedTimerUpdate) {
    Prepare();
    EXPECT_EQ(dac[dac_do], 2048U);
    EXPECT_EQ(timer5[0], 0U);
    nx_dac_info_t info{};
    ASSERT_EQ(nx_dac_port_info(&port, &info), NX_SUCCESS);
    EXPECT_TRUE(info.timer_trigger);
    EXPECT_FALSE(info.software_trigger);
    EXPECT_EQ(info.channel_mask, 1U);
    EXPECT_EQ(nx_dac_port_write(&port, 2U, 2500U), NX_ERROR_PERMISSION);
    EXPECT_EQ(nx_dac_port_write_pair(&port, 2500U, 2600U),
              NX_ERROR_UNSUPPORTED);
    ASSERT_EQ(nx_dac_port_write(&port, 1U, 2500U), NX_SUCCESS);
    EXPECT_EQ(nx_dac_port_start(&port, 1001U, now_us + 100U),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(dac[dac_dh], 2048U);
    ASSERT_EQ(nx_dac_port_start(&port, 1000U, now_us + 100U), NX_SUCCESS);
    EXPECT_EQ(dac[dac_do], 2048U);
    EXPECT_EQ(dac[dac_dh], 2500U);
    Update();
    nx_dac_state_t observed{};
    ASSERT_EQ(nx_dac_port_state(&port, &observed), NX_SUCCESS);
    EXPECT_TRUE(observed.running);
    EXPECT_EQ(observed.output_codes[0], 2500U);
    EXPECT_EQ(observed.timer_clock_hz, 16000000U);
    EXPECT_EQ(observed.trigger_divisor, 16000U);
    ASSERT_EQ(nx_dac_port_write(&port, 1U, 2600U), NX_SUCCESS);
    EXPECT_EQ(dac[dac_do], 2500U);
    Update();
    EXPECT_EQ(dac[dac_do], 2600U);
}

TEST_F(TimerDac, StopKeepsSourceBorrowIfCounterDisableDoesNotAcknowledge) {
    Prepare();
    ASSERT_EQ(nx_dac_port_write(&port, 1U, 2500U), NX_SUCCESS);
    ASSERT_EQ(nx_dac_port_start(&port, 1000U, now_us + 100U), NX_SUCCESS);
    Update();
    hold_timer_stop = true;
    EXPECT_EQ(nx_dac_port_stop(&port, now_us + 100U), NX_ERROR_IO);
    EXPECT_EQ(nx_gd32_dac_timer_close(&owner), NX_ERROR_IO);
    EXPECT_EQ(dac[dac_do], 2500U);
    EXPECT_NE(dac[0] & DAC_CTL0_DTEN0, 0U);
    EXPECT_NE(rcu[apb] & (RCU_APB1EN_TIMER5EN | RCU_APB1EN_DACEN), 0U);
    hold_timer_stop = false;
    EXPECT_EQ(nx_dac_port_stop(&port, now_us + 100U), NX_SUCCESS);
    EXPECT_EQ(dac[dac_do], 2048U);
    EXPECT_EQ(timer5[0] & TIMER_CTL0_CEN, 0U);
    EXPECT_EQ(dac[0] & DAC_CTL0_DTEN0, 0U);
    EXPECT_EQ(nx_gd32_dac_timer_close(&owner), NX_SUCCESS);
    EXPECT_EQ(rcu[apb] & (RCU_APB1EN_TIMER5EN | RCU_APB1EN_DACEN), 0U);
}

TEST_F(TimerDac, EarlierGatedForeignTimerIsNeverResetOrModified) {
    timer5[timer_car] = 321U;
    EXPECT_EQ(nx_gd32_dac_timer_prepare(&owner, &config), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd32_dac_timer_close(&owner), NX_SUCCESS);
    EXPECT_EQ(timer5[timer_car], 321U);
    EXPECT_EQ(rcu[apb] & (RCU_APB1EN_TIMER5EN | RCU_APB1EN_DACEN), 0U);
}

TEST_F(TimerDac, StartDeadlineIncludesTimerReachingItsRunningState) {
    Prepare();
    advance_on_timer_start = true;
    EXPECT_EQ(nx_dac_port_start(&port, 1000U, now_us + 100U), NX_ERROR_TIMEOUT);
    EXPECT_TRUE(owner.armed);
    EXPECT_NE(timer5[0] & TIMER_CTL0_CEN, 0U);
    EXPECT_EQ(nx_dac_port_stop(&port, now_us + 100U), NX_SUCCESS);
}

TEST_F(TimerDac, ExpiredStopLeavesRunningSourceIntact) {
    Prepare();
    ASSERT_EQ(nx_dac_port_start(&port, 1000U, now_us + 100U), NX_SUCCESS);
    EXPECT_EQ(nx_dac_port_stop(&port, now_us), NX_ERROR_TIMEOUT);
    EXPECT_NE(timer5[0] & TIMER_CTL0_CEN, 0U);
    EXPECT_NE(dac[0] & DAC_CTL0_DTEN0, 0U);
    EXPECT_EQ(nx_dac_port_write(&port, 1U, 2500U), NX_SUCCESS);
    Update();
    EXPECT_EQ(dac[dac_do], 2500U);
}

TEST_F(TimerDac,
       WithdrawnSourceWithUnconfirmedIdleRequiresSuccessfulStopRetry) {
    Prepare();
    ASSERT_EQ(nx_dac_port_start(&port, 1000U, now_us + 100U), NX_SUCCESS);
    ASSERT_EQ(nx_dac_port_write(&port, 1U, 2500U), NX_SUCCESS);
    Update();
    advance_on_output_read = true;
    EXPECT_EQ(nx_dac_port_stop(&port, now_us + 50U), NX_ERROR_TIMEOUT);
    advance_on_output_read = false;
    EXPECT_EQ(timer5[0] & TIMER_CTL0_CEN, 0U);
    EXPECT_EQ(dac[0] & DAC_CTL0_DTEN0, 0U);
    nx_dac_state_t state{};
    ASSERT_EQ(nx_dac_port_state(&port, &state), NX_SUCCESS);
    EXPECT_FALSE(state.running);
    EXPECT_TRUE(state.faulted);
    EXPECT_EQ(nx_dac_port_write(&port, 1U, 2501U), NX_ERROR_STATE);
    EXPECT_EQ(nx_dac_port_start(&port, 1000U, now_us + 100U), NX_ERROR_STATE);
    ASSERT_EQ(nx_dac_port_stop(&port, now_us + 100U), NX_SUCCESS);
    ASSERT_EQ(nx_dac_port_state(&port, &state), NX_SUCCESS);
    EXPECT_FALSE(state.faulted);
    EXPECT_EQ(state.output_codes[0], 2048U);
}

TEST_F(TimerDac, IdleIsRestoredAfterModeledAcceptedLateTrigger) {
    Prepare();
    ASSERT_EQ(nx_dac_port_start(&port, 1000U, now_us + 100U), NX_SUCCESS);
    ASSERT_EQ(nx_dac_port_write(&port, 1U, 2500U), NX_SUCCESS);
    /* The output initially matches idle; an accepted old code is in flight. */
    EXPECT_EQ(dac[dac_do], 2048U);
    late_after_trigger_withdrawal = true;
    ASSERT_EQ(nx_dac_port_stop(&port, now_us + 100U), NX_SUCCESS);
    EXPECT_EQ(late_edge_at, 0U);
    EXPECT_EQ(dac[dac_do], 2048U);
}

TEST_F(TimerDac, EachStartReprimesPrescalerBeforeArmingTrigger) {
    Prepare();
    const unsigned prepared = timer_restarts;
    ASSERT_EQ(nx_dac_port_start(&port, 1000U, now_us + 100U), NX_SUCCESS);
    ASSERT_EQ(nx_dac_port_stop(&port, now_us + 100U), NX_SUCCESS);
    ASSERT_EQ(nx_dac_port_start(&port, 1000U, now_us + 100U), NX_SUCCESS);
    EXPECT_EQ(timer_restarts, prepared + 2U);
    EXPECT_EQ(timer5[timer_intf], 0U);
}

TEST_F(TimerDac, MissingPrescalerUpdateAcknowledgementNeverArmsTrigger) {
    Prepare();
    timer5[timer_intf] = TIMER_FLAG_UP;
    hold_timer_update = true;
    EXPECT_EQ(nx_dac_port_start(&port, 1000U, now_us + 100U), NX_ERROR_IO);
    EXPECT_EQ(timer5[0] & TIMER_CTL0_CEN, 0U);
    EXPECT_EQ(dac[0] & DAC_CTL0_DTEN0, 0U);
    EXPECT_EQ(nx_dac_port_stop(&port, now_us + 100U), NX_SUCCESS);
}

TEST_F(TimerDac, LostTimerClockKeepsOutputAndCallerSnapshotUnchanged) {
    Prepare();
    ASSERT_EQ(nx_dac_port_start(&port, 1000U, now_us + 100U), NX_SUCCESS);
    rcu[apb] &= ~static_cast<uint32_t>(RCU_APB1EN_TIMER5EN);
    nx_dac_state_t snapshot{};
    snapshot.output_codes[0] = 123U;
    EXPECT_EQ(nx_dac_port_state(&port, &snapshot), NX_ERROR_IO);
    EXPECT_EQ(snapshot.output_codes[0], 123U);
    EXPECT_EQ(nx_dac_port_write(&port, 1U, 2579U), NX_ERROR_IO);
    EXPECT_EQ(nx_gd32_dac_timer_close(&owner), NX_ERROR_IO);
    EXPECT_TRUE(owner.armed);
    rcu[apb] |= RCU_APB1EN_TIMER5EN;
}
} /* namespace */
