/**
 * \file            can_test.cpp
 * \brief           GD32 classic CAN supplier fields and public CAN contracts
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "gd_classic_can.h"
#if defined(GD32F403)
#include "gd32f403_can.h"
#include "system.h"
#else
#include "gd32f4xx_can.h"
#include "gd32f4xx_provider.h"
#endif
}
#include <gtest/gtest.h>
#include <sys/mman.h>
#include <vector>

nx_native_can_t nx_gd_can_model;
nx_native_can_t nx_gd_can1_model;
namespace {
constexpr uint32_t empty = CAN_TSTAT_TME0 | CAN_TSTAT_TME1 | CAN_TSTAT_TME2;
constexpr uint32_t reset_filters = 0x2A1C0E01U;
bool system_ready;
bool hold_reset, hold_filter_reset, hold_irq_pending;
bool pending_recovery;
unsigned init_entries;
std::vector<unsigned> resets;
IRQn_Type foreign_irq;
void reset_registers(unsigned index = 0U) {
    auto& hw =
        index == 0U ? nx_gd_can_model.hardware : nx_gd_can1_model.hardware;
    hw = {};
    hw.registers[0] = CAN_CTL_DFZ | CAN_CTL_SLPWMOD;
    hw.registers[1] = 0xc02U;
    hw.registers[2] = empty;
    if (index == 0U)
        hw.registers[0x200U / 4U] = reset_filters;
}
class Gd32Can : public testing::Test {
  protected:
    nx_can_controller_t& controller = nx_gd_can_model.controller;
    nx_can_filter_t filters[2]{
        {0x123U, 0x7ffU, NX_CAN_STANDARD, 7U, 0U, 0U, 0U, 0U, false, true},
        {0x1fffffffU, 0x1fffffffU, NX_CAN_EXTENDED, 11U, 27U, 0U, 1U, 0U, false,
         true}};
    nx_can_filter_domain_t domain{};
    nx_gd_can_lease_t lease{};
    nx_can_event_t events[4]{};
    nx_gd_can_config_t cfg{};
    nx_can_port_t face{&nx_classic_can_ops, &controller};
    void* rcu_mapping{MAP_FAILED};
    void SetUp() override {
        rcu_mapping = mmap(reinterpret_cast<void*>(RCU_BASE & ~UINT32_C(4095)),
                           4096U, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        ASSERT_NE(rcu_mapping, MAP_FAILED);
        nx_gd_can_model = {};
        nx_gd_can1_model = {};
        reset_registers();
        reset_registers(1U);
        resets.clear();
        hold_reset = hold_filter_reset = hold_irq_pending = false;
        pending_recovery = false;
        system_ready = true;
        foreign_irq = NonMaskableInt_IRQn;
        init_entries = 0;
        domain.filters = filters;
        domain.filter_count = 2;
        domain.split = 28;
        cfg.domain = &domain;
        cfg.lease = &lease;
        cfg.events = events;
        cfg.capacity = 4;
        cfg.timing = {500000U, NEXUS_CLOCK_APB1_HZ / 8000000U, 13U, 2U, 1U};
#if defined(GD32F403)
        cfg.irq_policy = {NX_IRQ_KERNEL_NONE, 68U, 4U, 0U};
#elif defined(GD32F450) || defined(GD32F470)
        cfg.irq_policy = {NX_IRQ_KERNEL_NONE, 91U, 4U, 0U};
#else
        cfg.irq_policy = {NX_IRQ_KERNEL_NONE, 82U, 4U, 0U};
#endif
        cfg.drain_timeout_us = 1000U;
        cfg.poll_limit = 32U;
        cfg.priority = 5;
    }
    void TearDown() override {
        if (rcu_mapping != MAP_FAILED) {
            EXPECT_EQ(munmap(rcu_mapping, 4096U), 0);
        }
    }
    void use_can1() {
        cfg.index = 1U;
        domain.split = 0U;
        for (auto& filter : filters)
            filter.controller = 1U;
    }
    nx_result_t start() {
        return nx_gd_can_prepare(&controller, &cfg);
    }
    void prepare(nx_can_tx_request_t& req, const nx_can_frame_t& frame) {
        nx_request_initialize(&req.base);
        ASSERT_EQ(nx_can_tx_prepare(&req, &frame, 500U), NX_SUCCESS);
    }
};
} /* namespace */
extern "C" bool nx_gd_can_test_irq_busy(IRQn_Type vector) {
    return foreign_irq == vector;
}
extern "C" void nx_gd_can_test_irq_clear(IRQn_Type vector) {
    if (foreign_irq == vector && !hold_irq_pending) {
        foreign_irq = NonMaskableInt_IRQn;
    }
}
extern "C" void nx_gd_can_test_reset(void) {
    if (hold_reset)
        return;
    if (RCU_APB1RST & RCU_APB1RST_CAN1RST) {
        EXPECT_EQ(RCU_APB1EN & (RCU_APB1EN_CAN0EN | RCU_APB1EN_CAN1EN),
                  RCU_APB1EN_CAN0EN | RCU_APB1EN_CAN1EN);
        resets.push_back(1U);
        reset_registers(1U);
    }
    if (RCU_APB1RST & RCU_APB1RST_CAN0RST) {
        EXPECT_EQ(RCU_APB1EN & RCU_APB1EN_CAN1EN, 0U);
        resets.push_back(0U);
        auto& filter_control = nx_gd_can_model.hardware.registers[0x200U / 4U];
        const uint32_t held = filter_control;
        reset_registers();
        if (hold_filter_reset) {
            filter_control = held;
        }
    }
}
extern "C" void nx_gd_can_test_write(uintptr_t base, unsigned offset,
                                     uint32_t value) {
    const bool secondary = base == NX_GD_CAN1_BASE;
    if (secondary) {
        EXPECT_LT(offset, 0x200U);
    }
    auto& hardware =
        secondary ? nx_gd_can1_model.hardware : nx_gd_can_model.hardware;
    bool off = (nx_native_can_read(base, 0x18U) & CAN_ERR_BOERR) != 0;
    nx_native_can_write(base, offset, value);
    if (offset == 0U && (value & CAN_CTL_IWMOD))
        ++init_entries;
    if (offset == 0U && (value & CAN_CTL_SLPWMOD) == 0U)
        hardware.registers[1] &= ~uint32_t(CAN_STAT_SLPWS);
    if (off && pending_recovery && offset == 0U)
        hardware.registers[0x18U / 4U] |= CAN_ERR_BOERR;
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
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    return {};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t state) {
    (void)state;
}
extern "C" void nx_arch_dsb(void) {
}
#if defined(GD32F403)
extern "C" bool nx_gd403_system_ready(void) {
    return system_ready;
}
#else
extern "C" bool nx_gd32_system_ready(void) {
    return system_ready;
}
#endif
extern "C" nx_time_us_t nx_time_now_us(void) {
    return 100U;
}

TEST_F(Gd32Can, ConfiguresRealBitsAndAllSharedBanksBeforePublishing) {
    ASSERT_EQ(start(), NX_SUCCESS);
    auto& r = nx_gd_can_model.hardware.registers;
    EXPECT_EQ(r[0x1cU / 4U], CAN_BT_SCMOD | CAN_BT_LCMOD | (12U << 16U) |
                                 (1U << 20U) | (cfg.timing.prescaler - 1U));
    EXPECT_EQ(r[0] & (CAN_CTL_TFO | CAN_CTL_ABOR | CAN_CTL_ARD | CAN_CTL_RFOD),
              CAN_CTL_ARD | CAN_CTL_RFOD);
    EXPECT_EQ(r[0x200U / 4U],
              (reset_filters & ~(uint32_t(CAN_FCTL_HBC1F) | CAN_FCTL_FLD)) |
                  (28U << 8U));
    EXPECT_EQ(r[0x21cU / 4U], (1U << 27U) | 1U);
    EXPECT_EQ(r[0x214U / 4U], 1U << 27U);
    EXPECT_EQ(r[0x240U / 4U], 0x123U << 21U);
    EXPECT_EQ(r[0x244U / 4U], (0x7ffU << 21U) | 6U);
    EXPECT_EQ(r[0x318U / 4U], 0xfffffffcU);
    EXPECT_EQ(r[0x31cU / 4U], 0xfffffffeU);
    EXPECT_EQ(RCU_APB1EN, RCU_APB1EN_CAN0EN);
    for (unsigned i = 0; i < 4; i++)
        EXPECT_EQ(controller.sources[i].irq_number, 19 + i);
    ASSERT_EQ(nx_gd_can_close(&controller, &lease), NX_SUCCESS);
    EXPECT_EQ(RCU_APB1EN, 0U);
    EXPECT_EQ(r[0x200U / 4U], reset_filters);
    EXPECT_EQ(start(), NX_SUCCESS);
}

TEST_F(Gd32Can, BindsStandardAndExtendedFifoTagsAndProtectsMaximumIdentifier) {
    ASSERT_EQ(start(), NX_SUCCESS);
    nx_can_frame_t standard{0x123U, NX_CAN_STANDARD, NX_CAN_DATA, 1, {0x56}};
    nx_can_frame_t extended{
        0x1fffffffU, NX_CAN_EXTENDED, NX_CAN_DATA, 1, {0x93}};
    nx_can_tx_request_t a{}, b{};
    prepare(a, standard);
    prepare(b, extended);
    ASSERT_EQ(nx_can_port_submit(&face, &a), NX_SUCCESS);
    EXPECT_EQ(nx_can_port_submit(&face, &b), NX_ERROR_BUSY);
    ASSERT_EQ(nx_native_can_complete(&nx_gd_can_model, 0, NX_SUCCESS),
              NX_SUCCESS);
    ASSERT_EQ(nx_native_can_receive(&nx_gd_can_model, 0, &standard, 1, 0),
              NX_SUCCESS);
    nx_can_controller_irq(&controller);
    ASSERT_EQ(nx_can_port_submit(&face, &b), NX_SUCCESS);
    EXPECT_EQ(nx_gd_can_model.hardware.registers[0x180 / 4], 0xfffffffdU);
    ASSERT_EQ(nx_native_can_complete(&nx_gd_can_model, 0, NX_SUCCESS),
              NX_SUCCESS);
    ASSERT_EQ(nx_native_can_receive(&nx_gd_can_model, 1, &extended, 1, 0),
              NX_SUCCESS);
    nx_can_controller_irq(&controller);
    size_t n = 0;
    nx_can_event_t out[2]{};
    ASSERT_EQ(nx_can_port_read_events(&face, out, 2, &n), NX_SUCCESS);
    ASSERT_EQ(n, 2U);
    EXPECT_EQ(out[0].filter_tag, 7U);
    EXPECT_EQ(out[0].frame.data[0], 0x56);
    EXPECT_EQ(out[1].filter_tag, 11U);
    EXPECT_EQ(out[1].frame.id, extended.id);
    EXPECT_EQ(out[1].frame.format, NX_CAN_EXTENDED);
}

TEST_F(Gd32Can, RejectsForeignPeerGatedFiltersVectorsAndUnreviewedOrder) {
    RCU_APB1EN = RCU_APB1EN_CAN1EN;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd_can_close(&controller, &lease), NX_SUCCESS);
    EXPECT_EQ(RCU_APB1EN, RCU_APB1EN_CAN1EN);
    RCU_APB1EN = 0;
    nx_gd_can_model.hardware.registers[0x21cU / 4U] = 1;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB1EN, 0U);
    EXPECT_EQ(nx_gd_can_model.hardware.registers[0x21cU / 4U], 1U);
    reset_registers();
    foreign_irq = CAN0_RX1_IRQn;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB1EN, 0U);
    foreign_irq = NonMaskableInt_IRQn;
    cfg.fifo_order = true;
    EXPECT_EQ(start(), NX_ERROR_INVALID);
    cfg.fifo_order = false;
    system_ready = false;
    EXPECT_EQ(start(), NX_ERROR_STATE);
    EXPECT_EQ(RCU_APB1EN, 0U);
}
TEST_F(Gd32Can, Can0RejectsPartialSplitEvenWithoutFilters) {
    domain.filters = nullptr;
    domain.filter_count = 0U;
    domain.split = 14U;
    EXPECT_EQ(start(), NX_ERROR_INVALID);
    EXPECT_EQ(RCU_APB1EN, 0U);
}

TEST_F(Gd32Can, BusOffRemainsLatchedUntilRecoverySequenceActuallyCompletes) {
    ASSERT_EQ(start(), NX_SUCCESS);
    nx_native_can_error(&nx_gd_can_model, true, 120U, 4U, 3U);
    nx_can_controller_irq(&controller);
    nx_can_state_t st{};
    ASSERT_EQ(nx_can_port_state(&face, &st), NX_SUCCESS);
    EXPECT_TRUE(st.bus_off);
    EXPECT_EQ(st.last_error, NX_CAN_PROTOCOL_ACK);
    const auto before = init_entries;
    pending_recovery = true;
    EXPECT_EQ(nx_can_port_recover(&face), NX_ERROR_BUSY);
    EXPECT_EQ(init_entries, before + 1U);
    EXPECT_EQ(nx_can_port_recover(&face), NX_ERROR_BUSY);
    EXPECT_EQ(init_entries, before + 1U);
    nx_native_can_error(&nx_gd_can_model, false, 0U, 0U, 0U);
    pending_recovery = false;
    EXPECT_EQ(nx_can_port_recover(&face), NX_SUCCESS);
    EXPECT_EQ(init_entries, before + 1U);
    ASSERT_EQ(nx_can_port_state(&face, &st), NX_SUCCESS);
    EXPECT_FALSE(st.bus_off);
}
TEST_F(Gd32Can, StopReadbackFailureRetainsOwnershipAndCanBeRetried) {
    RCU_APB1EN = RCU_APB1EN_TIMER3EN;
    ASSERT_EQ(start(), NX_SUCCESS);
    hold_reset = true;
    EXPECT_EQ(nx_gd_can_close(&controller, &lease), NX_ERROR_IO);
    EXPECT_TRUE(lease.gate);
    EXPECT_TRUE(lease.programmed);
    hold_reset = false;
    ASSERT_EQ(nx_gd_can_close(&controller, &lease), NX_SUCCESS);
    EXPECT_EQ(RCU_APB1EN, RCU_APB1EN_TIMER3EN);
}

#if defined(GD32F470)
TEST_F(Gd32Can, Can1UsesPrimaryFiltersAndOwnMailboxesAndVectors) {
    use_can1();
    ASSERT_EQ(start(), NX_SUCCESS);
    const auto& primary = nx_gd_can_model.hardware.registers;
    const auto& secondary = nx_gd_can1_model.hardware.registers;
    EXPECT_EQ(controller.index, 1U);
    EXPECT_EQ(controller.registers, NX_GD_CAN1_BASE);
    EXPECT_EQ(RCU_APB1EN, RCU_APB1EN_CAN0EN | RCU_APB1EN_CAN1EN);
    EXPECT_EQ(primary[0], CAN_CTL_DFZ | CAN_CTL_SLPWMOD);
    EXPECT_EQ(primary[0x200U / 4U],
              reset_filters & ~(CAN_FCTL_HBC1F | CAN_FCTL_FLD));
    EXPECT_EQ(primary[0x21CU / 4U], (1U << 27U) | 1U);
    EXPECT_NE(secondary[0x1CU / 4U] & (CAN_BT_SCMOD | CAN_BT_LCMOD), 0U);
    for (unsigned i = 0; i < 4; ++i)
        EXPECT_EQ(controller.sources[i].irq_number, 63 + i);
    nx_can_frame_t frame{0x123U, NX_CAN_STANDARD, NX_CAN_DATA, 1, {0x47}};
    nx_can_tx_request_t request{};
    prepare(request, frame);
    ASSERT_EQ(nx_can_port_submit(&face, &request), NX_SUCCESS);
    EXPECT_EQ(primary[0x180U / 4U], 0U);
    ASSERT_EQ(nx_native_can_complete(&nx_gd_can1_model, 0U, NX_SUCCESS),
              NX_SUCCESS);
    ASSERT_EQ(nx_native_can_receive(&nx_gd_can1_model, 0U, &frame, 1U, 0U),
              NX_SUCCESS);
    nx_can_controller_irq(&controller);
    nx_can_event_t parsed{};
    size_t count = 0U;
    ASSERT_EQ(nx_can_port_read_events(&face, &parsed, 1U, &count), NX_SUCCESS);
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(parsed.filter_tag, 7U);
    EXPECT_EQ(parsed.frame.data[0], 0x47U);
    ASSERT_EQ(nx_gd_can_close(&controller, &lease), NX_SUCCESS);
    EXPECT_EQ(resets, (std::vector<unsigned>{1U, 0U}));
    EXPECT_EQ(RCU_APB1EN, 0U);
}

TEST_F(Gd32Can, Can1RefusesForeignPrimaryVectorAndStaleSecondaryMailbox) {
    use_can1();
    foreign_irq = CAN0_RX1_IRQn;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB1EN, 0U);
    foreign_irq = NonMaskableInt_IRQn;
    nx_gd_can1_model.hardware.registers[2] = empty & ~uint32_t(CAN_TSTAT_TME0);
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB1EN, 0U);
    EXPECT_TRUE(resets.empty());
    EXPECT_EQ(nx_gd_can_model.hardware.registers[0x200U / 4U], reset_filters);
    EXPECT_EQ(nx_gd_can_model.hardware.registers[0x21CU / 4U], 0U);
}

TEST_F(Gd32Can, Can1RejectsPartialSplitEvenWithoutFilters) {
    use_can1();
    domain.filters = nullptr;
    domain.filter_count = 0U;
    domain.split = 14U;
    EXPECT_EQ(start(), NX_ERROR_INVALID);
    EXPECT_EQ(RCU_APB1EN, 0U);
}

TEST_F(Gd32Can, PendingCan1VectorKeepsBothClockLeases) {
    use_can1();
    ASSERT_EQ(start(), NX_SUCCESS);
    foreign_irq = CAN1_RX1_IRQn;
    hold_irq_pending = true;
    EXPECT_EQ(nx_gd_can_close(&controller, &lease), NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB1EN, RCU_APB1EN_CAN0EN | RCU_APB1EN_CAN1EN);
    EXPECT_TRUE(resets.empty());
    hold_irq_pending = false;
    EXPECT_EQ(nx_gd_can_close(&controller, &lease), NX_SUCCESS);
    EXPECT_EQ(RCU_APB1EN, 0U);
    EXPECT_EQ(foreign_irq, NonMaskableInt_IRQn);
}

TEST_F(Gd32Can, FilterSplitReadbackRetainsPrimaryAfterCan1Retires) {
    use_can1();
    domain.filters = nullptr;
    domain.filter_count = 0U;
    ASSERT_EQ(start(), NX_SUCCESS);
    hold_filter_reset = true;
    EXPECT_EQ(nx_gd_can_close(&controller, &lease), NX_ERROR_IO);
    EXPECT_EQ(RCU_APB1EN, RCU_APB1EN_CAN0EN);
    EXPECT_TRUE(domain.configured);
    EXPECT_EQ(resets, (std::vector<unsigned>{1U, 0U}));
    hold_filter_reset = false;
    EXPECT_EQ(nx_gd_can_close(&controller, &lease), NX_SUCCESS);
    EXPECT_EQ(RCU_APB1EN, 0U);
    EXPECT_EQ(resets, (std::vector<unsigned>{1U, 0U, 0U}));
}

TEST_F(Gd32Can, FailedCan1ResetKeepsTheSharedClockAndFilterLeaseForRetry) {
    use_can1();
    RCU_APB1EN = RCU_APB1EN_TIMER3EN;
    ASSERT_EQ(start(), NX_SUCCESS);
    hold_reset = true;
    EXPECT_EQ(nx_gd_can_close(&controller, &lease), NX_ERROR_IO);
    EXPECT_EQ(RCU_APB1EN,
              RCU_APB1EN_TIMER3EN | RCU_APB1EN_CAN0EN | RCU_APB1EN_CAN1EN);
    EXPECT_TRUE(domain.configured);
    EXPECT_TRUE(resets.empty());
    hold_reset = false;
    ASSERT_EQ(nx_gd_can_close(&controller, &lease), NX_SUCCESS);
    EXPECT_EQ(resets, (std::vector<unsigned>{1U, 0U}));
    EXPECT_EQ(RCU_APB1EN, RCU_APB1EN_TIMER3EN);
    EXPECT_FALSE(domain.configured);
}
#endif
