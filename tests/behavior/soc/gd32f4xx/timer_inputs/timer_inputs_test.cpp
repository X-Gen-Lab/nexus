/**
 * \file timer_inputs_test.cpp
 * \brief Modulo capture, independent software observation time, and quadrature.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "drivers/encoder/encoder.h"
#include "drivers/timer_capture/capture.h"
}
#include <cstring>
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
enum class Fault { None, IRQDisable, DropUpdate, EdgeDuringRead, BlockDetach };
Fault fault;
uint32_t mask, priority[91];
bool enabled[91], pending[91], active[91];
nx_time_us_t now;
class Inputs : public testing::Test {
  protected:
    void* mmio{MAP_FAILED};
    nx_gd_capture_t cap{};
    nx_gd_encoder_t enc{};
    nx_timer_capture_config_t cc{16000000, 1000000, NX_TIMER_EDGE_BOTH,
                                 3,        true,    1};
    nx_gd_encoder_config_t ec{NX_ENCODER_MODE_X4, 1, 15, false, true};
    nx_timer_capture_event_t events[3]{};
    void SetUp() override {
        mmio = mmap(reinterpret_cast<void*>(0x40000000U), 0x30000U,
                    PROT_READ | PROT_WRITE,
                    MAP_FIXED | MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
        ASSERT_NE(mmio, MAP_FAILED);
        mask = 0U;
        now = 100;
        fault = Fault::None;
        for (unsigned i = 0; i < 91U; ++i) {
            enabled[i] = pending[i] = active[i] = false;
            priority[i] = 13U;
        }
        RCU_AHB1EN = RCU_AHB1EN_PAEN | RCU_AHB1EN_PBEN;
    }
    void TearDown() override {
        if (mmio == MAP_FAILED)
            return;
        fault = Fault::None;
        active[TIMER3_IRQn] = false;
        if (cap.lease.pads)
            GPIO_AFSEL0(GPIOB) = (GPIO_AFSEL0(GPIOB) &
                                  ~static_cast<uint32_t>(GPIO_AFSEL0_SEL6)) |
                                 (2U << 24U);
        nx_timer_capture_event_t e{};
        if (cap.capture.config) {
            while (nx_gd_capture_ops.read(&cap, &e) == NX_SUCCESS) {
            }
        }
        EXPECT_EQ(nx_gd_capture_close(&cap), NX_SUCCESS);
        EXPECT_EQ(nx_gd_encoder_close(&enc), NX_SUCCESS);
        munmap(mmio, 0x30000U);
    }
    void capture() {
        ASSERT_EQ(nx_gd_capture_prepare(&cap, &cc, 4), NX_SUCCESS);
    }
    void deliver(uint32_t count) {
        TIMER_CH0CV(TIMER3) = count;
        if (TIMER_INTF(TIMER3) & TIMER_INTF_CH0IF)
            TIMER_INTF(TIMER3) |= TIMER_INTF_CH0OF;
        TIMER_INTF(TIMER3) |= TIMER_INTF_CH0IF;
        nx_gd_capture_irq(&cap);
    }
};
TEST_F(Inputs, CaptureRetainsRawModuloTicksAndASeparateObservationTime) {
    capture();
    ASSERT_EQ(nx_gd_capture_ops.start(&cap, events, 3), NX_SUCCESS);
    EXPECT_EQ(TIMER_PSC(TIMER3), 15U);
    EXPECT_EQ(TIMER_CAR(TIMER3), UINT32_C(65535));
    EXPECT_EQ(TIMER_CHCTL2(TIMER3),
              TIMER_CHCTL2_CH0EN | TIMER_CHCTL2_CH0P | TIMER_CHCTL2_CH0NP);
    deliver(UINT16_MAX);
    deliver(0U);
    EXPECT_EQ(nx_gd_capture_ops.stop(&cap), NX_ERROR_BUSY);
    nx_timer_capture_event_t a{}, b{};
    ASSERT_EQ(nx_gd_capture_ops.read(&cap, &a), NX_SUCCESS);
    ASSERT_EQ(nx_gd_capture_ops.read(&cap, &b), NX_SUCCESS);
    EXPECT_EQ(a.captured_ticks, UINT32_C(65535));
    EXPECT_EQ(b.captured_ticks, 0U);
    EXPECT_LT(a.observed_at, b.observed_at);
    ASSERT_EQ(nx_gd_capture_ops.stop(&cap), NX_SUCCESS);
    EXPECT_EQ(cap.capture.events, nullptr);
    EXPECT_TRUE(enabled[TIMER3_IRQn]);
    ASSERT_EQ(nx_gd_capture_close(&cap), NX_SUCCESS);
    EXPECT_FALSE(enabled[TIMER3_IRQn]);
    EXPECT_EQ(priority[TIMER3_IRQn], 13U);
}
TEST_F(
    Inputs,
    OvercaptureDuringDestructiveReadPreservesTheLaterPendingEdgeAndForeignFlag) {
    capture();
    ASSERT_EQ(nx_gd_capture_ops.start(&cap, events, 3), NX_SUCCESS);
    TIMER_INTF(TIMER3) |= TIMER_INTF_CH1IF;
    fault = Fault::EdgeDuringRead;
    deliver(111);
    nx_timer_capture_event_t first{}, second{};
    ASSERT_EQ(nx_gd_capture_ops.read(&cap, &first), NX_SUCCESS);
    EXPECT_EQ(first.captured_ticks, 111U);
    EXPECT_EQ(first.flags, NX_TIMER_CAPTURE_OVERCAPTURE);
    EXPECT_NE(TIMER_INTF(TIMER3) & TIMER_INTF_CH1IF, 0U);
    EXPECT_NE(TIMER_INTF(TIMER3) & TIMER_INTF_CH0IF, 0U);
    nx_gd_capture_irq(&cap);
    ASSERT_EQ(nx_gd_capture_ops.read(&cap, &second), NX_SUCCESS);
    EXPECT_EQ(second.captured_ticks, 112U);
}
TEST_F(Inputs, RingSaturationAndFailedStopKeepBorrowUntilDrained) {
    capture();
    ASSERT_EQ(nx_gd_capture_ops.start(&cap, events, 1), NX_SUCCESS);
    deliver(10);
    deliver(20);
    nx_timer_capture_state_t st{};
    ASSERT_EQ(nx_gd_capture_ops.state(&cap, &st), NX_SUCCESS);
    EXPECT_EQ(st.loss_incidents, 1U);
    fault = Fault::BlockDetach;
    EXPECT_EQ(nx_gd_capture_ops.stop(&cap), NX_ERROR_BUSY);
    EXPECT_EQ(cap.capture.events, events);
    deliver(30);
    fault = Fault::None;
    nx_timer_capture_event_t event{};
    ASSERT_EQ(nx_gd_capture_ops.read(&cap, &event), NX_SUCCESS);
    EXPECT_EQ(event.captured_ticks, 10U);
    EXPECT_EQ(nx_gd_capture_close(&cap), NX_SUCCESS);
}
TEST_F(Inputs, LatePadChangeStopsPublicationAndPreservesForeignMuxDuringClose) {
    capture();
    ASSERT_EQ(nx_gd_capture_ops.start(&cap, events, 3), NX_SUCCESS);
    GPIO_AFSEL0(GPIOB) = 3U << 24U;
    deliver(10);
    nx_timer_capture_state_t st{};
    ASSERT_EQ(nx_gd_capture_ops.state(&cap, &st), NX_SUCCESS);
    EXPECT_EQ(st.loss_incidents, 1U);
    EXPECT_EQ(st.pending, 0U);
    EXPECT_NE(nx_gd_capture_close(&cap), NX_SUCCESS);
    EXPECT_EQ(GPIO_AFSEL0(GPIOB), 3U << 24U);
    GPIO_AFSEL0(GPIOB) = 2U << 24U;
    EXPECT_EQ(nx_gd_capture_close(&cap), NX_SUCCESS);
}
TEST_F(Inputs, NoFreshUpdateNoReadyAndRetainedVectorRetriesPriorityRestore) {
    fault = Fault::DropUpdate;
    EXPECT_EQ(nx_gd_capture_prepare(&cap, &cc, 5), NX_ERROR_IO);
    EXPECT_FALSE(enabled[TIMER3_IRQn]);
    fault = Fault::None;
    ASSERT_EQ(nx_gd_capture_close(&cap), NX_SUCCESS);
    capture();
    fault = Fault::IRQDisable;
    EXPECT_NE(nx_gd_capture_close(&cap), NX_SUCCESS);
    EXPECT_TRUE(cap.lease.vector);
    fault = Fault::None;
    EXPECT_EQ(nx_gd_capture_close(&cap), NX_SUCCESS);
    EXPECT_EQ(priority[TIMER3_IRQn], 13U);
}
TEST_F(Inputs, RealDecoderProgramSelectsEachModeAndFilterAtTheKernelClock) {
    for (auto mode :
         {NX_ENCODER_MODE_X2_A, NX_ENCODER_MODE_X2_B, NX_ENCODER_MODE_X4}) {
        ec.mode = mode;
        ASSERT_EQ(nx_gd_encoder_prepare(&enc, &ec), NX_SUCCESS);
        EXPECT_EQ(TIMER_SMCFG(TIMER4), mode == NX_ENCODER_MODE_X2_A   ? 1U
                                       : mode == NX_ENCODER_MODE_X2_B ? 2U
                                                                      : 3U);
        EXPECT_EQ(TIMER_CHCTL0(TIMER4), 0xf111U);
        EXPECT_EQ(TIMER_CHCTL2(TIMER4), TIMER_CHCTL2_CH1P);
        nx_encoder_state_t st{};
        ASSERT_EQ(nx_gd_encoder_ops.state(&enc, &st), NX_SUCCESS);
        EXPECT_EQ(st.filter_clock_hz, 16000000U);
        EXPECT_EQ(st.counter_bits, 32);
        EXPECT_EQ(st.filter_a.clock_divisor, 1);
        EXPECT_EQ(st.filter_a.consecutive_samples, 2);
        EXPECT_EQ(st.filter_b.clock_divisor, 32);
        EXPECT_EQ(st.filter_b.consecutive_samples, 8);
        EXPECT_FALSE(enabled[TIMER4_IRQn]);
        ASSERT_EQ(nx_gd_encoder_close(&enc), NX_SUCCESS);
    }
}
TEST_F(Inputs, EncoderSamplePreservesModuloWrapAndStopPreservesRawPosition) {
    ASSERT_EQ(nx_gd_encoder_prepare(&enc, &ec), NX_SUCCESS);
    ASSERT_EQ(nx_gd_encoder_ops.start(&enc), NX_SUCCESS);
    nx_encoder_sample_t a{}, b{};
    TIMER_CNT(TIMER4) = UINT32_MAX;
    ASSERT_EQ(nx_gd_encoder_ops.read(&enc, &a), NX_SUCCESS);
    TIMER_CNT(TIMER4) = 0U;
    ASSERT_EQ(nx_gd_encoder_ops.read(&enc, &b), NX_SUCCESS);
    EXPECT_EQ(a.count, UINT32_MAX);
    EXPECT_EQ(b.count, 0U);
    EXPECT_LT(a.observed_at, b.observed_at);
    TIMER_CNT(TIMER4) = 123U;
    ASSERT_EQ(nx_gd_encoder_ops.stop(&enc), NX_SUCCESS);
    ASSERT_EQ(nx_gd_encoder_ops.read(&enc, &a), NX_SUCCESS);
    EXPECT_EQ(a.count, 123U);
}
TEST_F(Inputs, OutputStorageCannotAliasTheColdLeaseOrTheRegisters) {
    capture();
    auto* invalid = reinterpret_cast<nx_timer_capture_event_t*>(&cap.lease);
    EXPECT_EQ(nx_gd_capture_ops.start(&cap, invalid, 1), NX_ERROR_INVALID);
    ASSERT_EQ(nx_gd_encoder_prepare(&enc, &ec), NX_SUCCESS);
    EXPECT_EQ(nx_gd_encoder_ops.read(
                  &enc, reinterpret_cast<nx_encoder_sample_t*>(TIMER4)),
              NX_ERROR_INVALID);
}
TEST_F(Inputs,
       ChangedCaptureScaleIsReportedAsLossWithoutPublishingFalseTickUnits) {
    capture();
    ASSERT_EQ(nx_gd_capture_ops.start(&cap, events, 3), NX_SUCCESS);
    TIMER_PSC(TIMER3) = 33U;
    deliver(1200U);
    nx_timer_capture_state_t st{};
    ASSERT_EQ(nx_gd_capture_ops.state(&cap, &st), NX_SUCCESS);
    EXPECT_EQ(st.pending, 0U);
    EXPECT_EQ(st.loss_incidents, 1U);
    EXPECT_TRUE(st.draining);
    EXPECT_EQ(TIMER_DMAINTEN(TIMER3) & TIMER_DMAINTEN_CH0IE, 0U);
}
TEST_F(Inputs, FailedEncoderDmaDetachmentKeepsThePadLeaseIntactForRetry) {
    ASSERT_EQ(nx_gd_encoder_prepare(&enc, &ec), NX_SUCCESS);
    TIMER_DMAINTEN(TIMER4) = TIMER_DMAINTEN_CH0DEN;
    EXPECT_NE(nx_gd_encoder_close(&enc), NX_SUCCESS);
    EXPECT_TRUE(enc.lease.pads);
    EXPECT_EQ(GPIO_AFSEL0(GPIOA) & 255U, 0x22U);
    EXPECT_EQ(TIMER_DMAINTEN(TIMER4), TIMER_DMAINTEN_CH0DEN);
    TIMER_DMAINTEN(TIMER4) = 0U;
    EXPECT_EQ(nx_gd_encoder_close(&enc), NX_SUCCESS);
}
TEST_F(Inputs, SeparateModesCoexistButForeignTimer4OwnerIsPreserved) {
    capture();
    RCU_APB1EN |= RCU_APB1EN_TIMER4EN;
    TIMER_CTL0(TIMER4) = TIMER_CTL0_CEN;
    EXPECT_EQ(nx_gd_encoder_prepare(&enc, &ec), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd_encoder_close(&enc), NX_SUCCESS);
    EXPECT_EQ(TIMER_CTL0(TIMER4), TIMER_CTL0_CEN);
    EXPECT_NE(RCU_APB1EN & RCU_APB1EN_TIMER4EN, 0U);
    RCU_APB1EN &= ~RCU_APB1EN_TIMER4EN;
    TIMER_CTL0(TIMER4) = 0;
    ASSERT_EQ(nx_gd_encoder_prepare(&enc, &ec), NX_SUCCESS);
    ASSERT_EQ(nx_gd_encoder_close(&enc), NX_SUCCESS);
    EXPECT_NE(RCU_APB1EN & RCU_APB1EN_TIMER3EN, 0U);
    EXPECT_TRUE(enabled[TIMER3_IRQn]);
}
} /* namespace */
extern "C" bool nx_gd32_system_ready(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return mask != 0U;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t old{mask};
    mask = 1;
    return old;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t old) {
    mask = old.value;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return now++;
}
extern "C" void nx_arch_dsb(void) {
    if (RCU_APB1RST & RCU_APB1RST_TIMER3RST)
        std::memset(reinterpret_cast<void*>(TIMER3), 0, 0x54);
    if (RCU_APB1RST & RCU_APB1RST_TIMER4RST)
        std::memset(reinterpret_cast<void*>(TIMER4), 0, 0x54);
}
extern "C" void nx_gd_capture_model_write(volatile uint32_t* reg,
                                          uint32_t val) {
    if (reg == &TIMER_INTF(TIMER3)) {
        *reg &= val;
        return;
    }
    if (reg == &TIMER_SWEVG(TIMER3)) {
        if (fault != Fault::DropUpdate && val & TIMER_SWEVG_UPG)
            TIMER_INTF(TIMER3) |= TIMER_INTF_UPIF;
        return;
    }
    if (reg == &TIMER_DMAINTEN(TIMER3) && fault == Fault::BlockDetach &&
        !(val & TIMER_DMAINTEN_CH0IE))
        return;
    *reg = val;
}
extern "C" uint32_t nx_gd_capture_model_read(volatile uint32_t* reg) {
    const uint32_t v = *reg;
    if (reg == &TIMER_CH0CV(TIMER3)) {
        TIMER_INTF(TIMER3) &= ~TIMER_INTF_CH0IF;
        if (fault == Fault::EdgeDuringRead) {
            fault = Fault::None;
            *reg = v + 1U;
            TIMER_INTF(TIMER3) |= TIMER_INTF_CH0IF | TIMER_INTF_CH0OF;
        }
    }
    return v;
}
extern "C" uint32_t nx_gd32_system_irq_enabled(IRQn_Type i) {
    return enabled[i];
}
extern "C" uint32_t nx_gd32_system_irq_pending(IRQn_Type i) {
    return pending[i];
}
extern "C" uint32_t nx_gd32_system_irq_active(IRQn_Type i) {
    return active[i];
}
extern "C" uint32_t nx_gd32_system_irq_get_priority(IRQn_Type i) {
    return priority[i];
}
extern "C" void nx_gd32_system_irq_enable(IRQn_Type i) {
    enabled[i] = true;
}
extern "C" void nx_gd32_system_irq_disable(IRQn_Type i) {
    if (fault != Fault::IRQDisable)
        enabled[i] = false;
}
extern "C" void nx_gd32_system_irq_clear(IRQn_Type i) {
    pending[i] = false;
}
extern "C" void nx_gd32_system_irq_priority(IRQn_Type i, uint32_t v) {
    priority[i] = v;
}
