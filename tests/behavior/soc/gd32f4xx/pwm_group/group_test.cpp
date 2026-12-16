/**
 * \file group_test.cpp
 * \brief Three-phase modulation, inhibited shadow transfers and hardware break.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "drivers/pwm_group/group.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_timer.h"
#include "nexus/arch/arch.h"
#include "nexus/control/modulation.h"
}
#include <array>
#include <cstring>
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
enum class Fault {
    None,
    DropInhibit,
    DropMiddle,
    DropMiddleHoldPOEN,
    BreakOnMiddle,
    KeepPOEN
};
Fault fault;
bool enabled, pending, active, in_irq;
uint32_t priority, irq_mask;
using Batch = std::array<uint32_t, 4>;
Batch applied, previous, next;
bool mixed;
unsigned transfers;
void update() {
    if (!(TIMER_CTL0(TIMER0) & TIMER_CTL0_CEN) ||
        (TIMER_CTL0(TIMER0) & TIMER_CTL0_UPDIS))
        return;
    applied = {TIMER_CH0CV(TIMER0), TIMER_CH1CV(TIMER0), TIMER_CH2CV(TIMER0),
               TIMER_CH3CV(TIMER0)};
    if (applied != previous && applied != next)
        mixed = true;
    ++transfers;
}
void hw_break() {
    TIMER_CCHP(TIMER0) &= ~TIMER_CCHP_POEN;
    TIMER_INTF(TIMER0) |= TIMER_INTF_BRKIF;
}
class Group : public testing::Test {
  protected:
    void* mmio{MAP_FAILED};
    nx_gd_group_t g{};
    nx_gd_pair_config_t cfg{1000U, 1000000U, 16U, 5, false, false, false};
    const Batch one{100, 300, 600, 850}, two{0, 1000, 225, 800};
    void SetUp() override {
        mmio = mmap(reinterpret_cast<void*>(0x40000000U), 0x30000U,
                    PROT_READ | PROT_WRITE,
                    MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        ASSERT_NE(mmio, MAP_FAILED);
        enabled = pending = active = in_irq = false;
        priority = 10;
        irq_mask = 0;
        fault = Fault::None;
        applied = previous = next = Batch{};
        mixed = false;
        transfers = 0;
        RCU_AHB1EN = RCU_AHB1EN_PEEN;
        GPIO_ISTAT(GPIOE) = GPIO_PIN_15;
    }
    void TearDown() override {
        if (mmio == MAP_FAILED)
            return;
        RCU_APB2EN |= RCU_APB2EN_TIMER0EN;
        fault = Fault::None;
        EXPECT_EQ(nx_gd_group_close(&g), NX_SUCCESS);
        munmap(mmio, 0x30000U);
    }
    void open() {
        ASSERT_EQ(nx_gd_group_prepare(&g, &cfg), NX_SUCCESS);
    }
    nx_result_t commit(const Batch& values) {
        nx_pwm_group_frame_t f{values.data(), 3, values[3]};
        return nx_gd_group_ops.commit(&g, &f);
    }
    void run() {
        open();
        next = one;
        ASSERT_EQ(commit(one), NX_SUCCESS);
        ASSERT_EQ(nx_gd_group_ops.start(&g), NX_SUCCESS);
        update();
        previous = one;
        next = two;
    }
};
TEST_F(
    Group,
    AppliesCompleteFramesWithAnUpdateBeforeEveryWriteIncludingInterruptContext) {
    run();
    EXPECT_EQ(TIMER_CHCTL2(TIMER0), 0x555U);
    EXPECT_EQ(TIMER_CTL1(TIMER0), TIMER_TRI_OUT_SRC_O3CPRE);
    EXPECT_EQ(TIMER_CHCTL1(TIMER0), 0x7868U);
    EXPECT_EQ(applied, one);
    in_irq = true;
    ASSERT_EQ(commit(two), NX_SUCCESS);
    in_irq = false;
    EXPECT_EQ(applied, one);
    update();
    EXPECT_EQ(applied, two);
    EXPECT_FALSE(mixed);
    EXPECT_GT(transfers, 0U);
}
TEST_F(Group,
       BreakDropsAllSixOutputsBeforeISRAndExplicitRecoveryRequiresANewFrame) {
    run();
    hw_break();
    EXPECT_EQ(TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN, 0U);
    nx_gd_group_irq(&g);
    EXPECT_TRUE(g.pair.fault);
    EXPECT_FALSE(g.staged);
    ASSERT_EQ(nx_gd_group_ops.stop(&g), NX_SUCCESS);
    GPIO_ISTAT(GPIOE) = 0U;
    EXPECT_EQ(nx_gd_group_ops.clear_fault(&g), NX_ERROR_BUSY);
    GPIO_ISTAT(GPIOE) = GPIO_PIN_15;
    ASSERT_EQ(nx_gd_group_ops.clear_fault(&g), NX_SUCCESS);
    EXPECT_NE(nx_gd_group_ops.start(&g), NX_SUCCESS);
    EXPECT_EQ(TIMER_CHCTL2(TIMER0), 0U);
    ASSERT_EQ(commit(two), NX_SUCCESS);
    ASSERT_EQ(nx_gd_group_ops.start(&g), NX_SUCCESS);
}
TEST_F(Group, FailedMiddleWritePreventsPartialTransferAndRequiresColdRecovery) {
    run();
    fault = Fault::DropMiddle;
    EXPECT_EQ(commit(two), NX_ERROR_IO);
    EXPECT_TRUE(g.quarantined);
    update();
    EXPECT_EQ(applied, one);
    EXPECT_FALSE(mixed);
    EXPECT_EQ(TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN, 0U);
    EXPECT_EQ(TIMER_CHCTL2(TIMER0), 0U);
    EXPECT_NE(nx_gd_group_ops.clear_fault(&g), NX_SUCCESS);
    EXPECT_NE(nx_gd_group_ops.start(&g), NX_SUCCESS);
    nx_pwm_group_state_t st{};
    ASSERT_EQ(nx_gd_group_ops.state(&g, &st), NX_SUCCESS);
    EXPECT_TRUE(st.quarantined);
    EXPECT_FALSE(st.running);
    fault = Fault::None;
    ASSERT_EQ(nx_gd_group_close(&g), NX_SUCCESS);
    open();
    EXPECT_FALSE(g.quarantined);
}
TEST_F(Group, RefusedUpdateInhibitionAndBreakInTheMiddleBothQuarantine) {
    for (Fault injected : {Fault::DropInhibit, Fault::BreakOnMiddle}) {
        run();
        fault = injected;
        EXPECT_EQ(commit(two), NX_ERROR_IO);
        EXPECT_TRUE(g.quarantined);
        EXPECT_FALSE(mixed);
        EXPECT_NE(nx_gd_group_ops.start(&g), NX_SUCCESS);
        fault = Fault::None;
        ASSERT_EQ(nx_gd_group_close(&g), NX_SUCCESS);
        applied = previous = next = Batch{};
        mixed = false;
    }
}
TEST_F(Group, InvalidFrameOrTriggerDoesNotTouchAnyShadowRegister) {
    open();
    ASSERT_EQ(commit(one), NX_SUCCESS);
    for (uint32_t trigger : {0U, 1000U}) {
        auto invalid = two;
        invalid[3] = trigger;
        EXPECT_EQ(commit(invalid), NX_ERROR_INVALID);
    }
    auto invalid = two;
    invalid[0] = 1001;
    EXPECT_EQ(commit(invalid), NX_ERROR_INVALID);
    nx_pwm_group_frame_t partial{two.data(), 2, 800};
    EXPECT_EQ(nx_gd_group_ops.commit(&g, &partial), NX_ERROR_INVALID);
    EXPECT_EQ(TIMER_CH0CV(TIMER0), one[0]);
    EXPECT_EQ(TIMER_CH1CV(TIMER0), one[1]);
    EXPECT_EQ(TIMER_CH3CV(TIMER0), one[3]);
}
TEST_F(Group, PublishesAllThreeDutyValuesAndTheSampleTriggerInOneUpdate) {
    open();
    const Batch planned{480U, 550U, 450U, 800U};
    ASSERT_EQ(commit(planned), NX_SUCCESS);
    ASSERT_EQ(nx_gd_group_ops.start(&g), NX_SUCCESS);
    next = planned;
    update();
    EXPECT_EQ(applied, planned);
    EXPECT_FALSE(mixed);
}
TEST_F(Group, ThreeShuntPlannerPublishesEveryPhaseAndItsActualSampleTrigger) {
    open();
    nx_modulation_config_t carrier{};
    carrier.topology = NX_MODULATION_THREE_SHUNT;
    carrier.alignment = NX_MODULATION_EDGE_ALIGNED;
    carrier.period_ticks = cfg.period_ticks;
    carrier.minimum_duty_ticks = 50U;
    carrier.maximum_duty_ticks = 700U;
    carrier.deadtime_ticks = 1U;
    carrier.settling_ticks = 20U;
    carrier.aperture_ticks = 4U;
    carrier.conversion_ticks = 10U;
    carrier.irq_ticks = 5U;
    carrier.compute_ticks = 20U;
    carrier.commit_before_ticks = 990U;
    carrier.sensor_mask = 7U;
    carrier.samples_per_trigger = 3U;
    nx_modulation_output_t plan{};
    ASSERT_EQ(nx_modulation_phase_plan(&carrier, nx_motor_ab_t{1.0F, 2.0F},
                                       24.0F, &plan),
              NX_SUCCESS);
    ASSERT_EQ(plan.sample_count, 1U);
    ASSERT_EQ(plan.samples[0].phase_mask, carrier.sensor_mask);
    ASSERT_FALSE(plan.phase_shifted);
    for (uint32_t tick : plan.start_ticks)
        ASSERT_EQ(tick, 0U);

    const nx_pwm_group_t phases{&nx_gd_group_ops, &g};
    const nx_pwm_group_frame_t frame{plan.duty_ticks, 3U, plan.samples[0].tick};
    next = {plan.duty_ticks[0], plan.duty_ticks[1], plan.duty_ticks[2],
            plan.samples[0].tick};
    ASSERT_EQ(nx_pwm_group_commit(&phases, &frame), NX_SUCCESS);
    ASSERT_EQ(nx_pwm_group_start(&phases), NX_SUCCESS);
    update();
    EXPECT_EQ(applied, next);
    EXPECT_FALSE(mixed);
}
TEST_F(Group, AlienCompareChangeWithdrawsAllPhasesBeforeAnotherFrame) {
    run();
    TIMER_CH0CV(TIMER0) = 999U;
    EXPECT_EQ(commit(two), NX_ERROR_IO);
    EXPECT_TRUE(g.quarantined);
    EXPECT_EQ(TIMER_CCHP(TIMER0) & TIMER_CCHP_POEN, 0U);
    EXPECT_EQ(TIMER_CHCTL2(TIMER0), 0U);
}
TEST_F(Group,
       FailedWithdrawalReportsTheActualMasterGateAndLostClockCannotProveOff) {
    run();
    fault = Fault::DropMiddleHoldPOEN;
    EXPECT_EQ(commit(two), NX_ERROR_IO);
    EXPECT_NE(TIMER_CHCTL2(TIMER0) & 0x555U, 0U);
    nx_pwm_group_state_t st{};
    EXPECT_EQ(nx_gd_group_ops.state(&g, &st), NX_SUCCESS);
    EXPECT_TRUE(st.running);
    RCU_APB2EN &= ~RCU_APB2EN_TIMER0EN;
    st.channel_count = 99U;
    EXPECT_EQ(nx_gd_group_ops.state(&g, &st), NX_ERROR_STATE);
    EXPECT_EQ(st.channel_count, 99U);
}
} /* namespace */
extern "C" bool nx_gd32_system_ready(void) {
    return true;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return in_irq;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return irq_mask != 0U;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t old{irq_mask};
    irq_mask = 1;
    return old;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t old) {
    irq_mask = old.value;
}
extern "C" void nx_arch_dsb(void) {
    if (RCU_APB2RST & RCU_APB2RST_TIMER0RST)
        std::memset(reinterpret_cast<void*>(TIMER0), 0, 0x60);
    if (fault == Fault::KeepPOEN)
        TIMER_CCHP(TIMER0) |= TIMER_CCHP_POEN;
}
extern "C" void nx_gd_group_model_ack(uint32_t flags) {
    TIMER_INTF(TIMER0) &= ~flags;
}
extern "C" void nx_gd_group_model_write(volatile uint32_t* reg,
                                        uint32_t value) {
    update();
    if (fault == Fault::DropInhibit && reg == &TIMER_CTL0(TIMER0) &&
        (value & TIMER_CTL0_UPDIS))
        return;
    if (fault == Fault::DropMiddleHoldPOEN && reg == &TIMER_CH1CV(TIMER0)) {
        fault = Fault::KeepPOEN;
        return;
    }
    if (fault == Fault::DropMiddle && reg == &TIMER_CH1CV(TIMER0))
        return;
    if (fault == Fault::BreakOnMiddle && reg == &TIMER_CH1CV(TIMER0))
        hw_break();
    *reg = value;
}
extern "C" uint32_t nx_gd32_system_irq_enabled(IRQn_Type) {
    return enabled;
}
extern "C" uint32_t nx_gd32_system_irq_pending(IRQn_Type) {
    return pending;
}
extern "C" uint32_t nx_gd32_system_irq_active(IRQn_Type) {
    return active;
}
extern "C" uint32_t nx_gd32_system_irq_get_priority(IRQn_Type) {
    return priority;
}
extern "C" void nx_gd32_system_irq_enable(IRQn_Type) {
    enabled = true;
}
extern "C" void nx_gd32_system_irq_disable(IRQn_Type) {
    enabled = false;
}
extern "C" void nx_gd32_system_irq_clear(IRQn_Type) {
    pending = false;
}
extern "C" void nx_gd32_system_irq_priority(IRQn_Type, uint32_t value) {
    priority = value;
}
