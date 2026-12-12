/**
 * \file device_test.cpp
 * \brief F470 USBFS source, reset and endpoint-zero ownership
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "class.h"
#include "device_class.h"
#include "drivers/usb/device.h"
#include "gd32f4xx_provider.h"
#include "model.h"
#include "nexus/components/usb_msc.h"
#include "system/pll240.h"
#include <array>
#include <cstring>
#include <gtest/gtest.h>
#include <sys/mman.h>
nx_native_usb_device_t gd_usb_model;
bool gd_usb_foreign_irq, gd_usb_irq_active;
namespace {
constexpr uintptr_t mmio = 0x40020000U;
constexpr size_t span = 0x5000U;
bool system_live, pll_live;
nx_time_us_t tick;
class Gd470Usb : public testing::Test {
  protected:
    nx_native_usb_device_t& m = gd_usb_model;
    nx_gd32_usbfs_owner_t owner{};
    nx_usb_endpoint_t endpoints[5]{};
    nx_usb_event_t events[8]{};
    nx_usb_endpoint_config_t plan[5]{
        {0, true, NX_USB_PROFILE_CONTROL, 64, 64, 16},
        {0, false, NX_USB_PROFILE_CONTROL, 64, 0, 0},
        {1, false, NX_USB_PROFILE_BULK, 64, 0, 0},
        {1, true, NX_USB_PROFILE_BULK, 64, 128, 32},
        {2, true, NX_USB_PROFILE_INTERRUPT, 16, 160, 16}};
    nx_gd32_usbfs_config_t config{
        endpoints, plan, events, 2,  8, {NX_IRQ_KERNEL_NONE, 91, 4, 0},
        128,       1000, 100000, 64, 5};
    nx_usb_device_port_t port{&nx_usb_fs_device_ops, &m.controller};
    nx_usb_endpoint_port_t in{&nx_usb_fs_endpoint_ops, &endpoints[0]};
    nx_usb_endpoint_port_t out{&nx_usb_fs_endpoint_ops, &endpoints[1]};
    nx_usb_endpoint_port_t bulk_out{&nx_usb_fs_endpoint_ops, &endpoints[2]},
        bulk_in{&nx_usb_fs_endpoint_ops, &endpoints[3]},
        notice{&nx_usb_fs_endpoint_ops, &endpoints[4]};
    nx_usb_endpoint_profile_t profiles[5] = {
        {&in, 64, 0, true, NX_USB_PROFILE_CONTROL},
        {&out, 64, 0, false, NX_USB_PROFILE_CONTROL},
        {&bulk_out, 64, 1, false, NX_USB_PROFILE_BULK},
        {&bulk_in, 64, 1, true, NX_USB_PROFILE_BULK},
        {&notice, 16, 2, true, NX_USB_PROFILE_INTERRUPT}};
    nx_usb_device_profile_t profile{
        &port,
        profiles,
        5,
        48000000,
        320,
        64,
        4,
        NX_USB_PROFILE_DEVICE,
        NX_USB_PROFILE_FULL_SPEED,
        NX_USB_PROFILE_INTERNAL_FS,
        NX_USB_PROFILE_PIO,
        {&nx_usb_fs_setup_decision_ops, &m.controller}};
    nx_usb_activation_port_t activation{&nx_usb_fs_activation_ops,
                                        &m.controller};
    nx_gd_cdc_t cdc{};
    void step(unsigned count = 5) {
        for (unsigned i = 0; i < count; i++) {
            ASSERT_EQ(nx_gd_cdc_step(&cdc), NX_SUCCESS) << i;
        }
    }
    void enumerate() {
        config.endpoint_count = 5;
        ASSERT_EQ(start(), NX_SUCCESS);
        ASSERT_EQ(nx_gd_cdc_init(&cdc, &profile, &activation), NX_SUCCESS);
        const uint8_t addr[] = {0, 5, 7, 0, 0, 0, 0, 0},
                      config1[] = {0, 9, 1, 0, 0, 0, 0, 0};
        setup(addr);
        step();
        ASSERT_EQ(nx_native_usb_complete(&m, 0, true), NX_SUCCESS);
        irq();
        step();
        ASSERT_EQ(m.controller.snapshot.address, 7U);
        setup(config1);
        step();
        EXPECT_EQ(cdc.configured, 0U);
        ASSERT_EQ(nx_native_usb_complete(&m, 0, true), NX_SUCCESS);
        irq();
        step();
        ASSERT_EQ(cdc.configured, 1U);
    }
    static void SetUpTestSuite() {
        ASSERT_EQ(
            mmap(reinterpret_cast<void*>(mmio), span, PROT_READ | PROT_WRITE,
                 MAP_FIXED_NOREPLACE | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0),
            reinterpret_cast<void*>(mmio));
    }
    static void TearDownTestSuite() {
        EXPECT_EQ(munmap(reinterpret_cast<void*>(mmio), span), 0);
    }
    void SetUp() override {
        memset(reinterpret_cast<void*>(mmio), 0, span);
        m = {};
        system_live = pll_live = true;
        gd_usb_foreign_irq = gd_usb_irq_active = false;
        tick = 1;
        m.hardware.registers[0x10 / 4] = 1U << 31;
        m.hardware.endpoint_numbers = 4;
    }
    nx_result_t start() {
        return nx_gd32_usbfs_configure(&m.controller, &config, &owner);
    }
    nx_result_t stop() {
        return nx_gd32_usbfs_close(&m.controller, &owner);
    }
    void irq() {
        nx_usb_controller_irq(&m.controller);
    }
    uint64_t setup(const uint8_t (&packet)[8]) {
        EXPECT_EQ(nx_native_usb_receive(&m, 0, packet, sizeof(packet), true),
                  NX_SUCCESS);
        irq();
        return m.controller.snapshot.epoch;
    }
};
} /* namespace */
extern "C" bool nx_gd32_pll240_ready(void) {
    return pll_live;
}
extern "C" bool nx_gd32_system_ready(void) {
    return system_live;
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
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t) {
}
extern "C" void nx_arch_dsb(void) {
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return tick++;
}
extern "C" nx_result_t nx_native_clock_advance(uint64_t) {
    return NX_ERROR_UNSUPPORTED;
}
TEST_F(Gd470Usb, ExactClocksPhyDelaysReadbackAndPadRestoration) {
    GPIO_AFSEL1(GPIOA) = 0x76543210;
    GPIO_CTL(GPIOA) = 0x21436587;
    m.hardware.priority = 9;
    ASSERT_EQ(start(), NX_SUCCESS);
    EXPECT_GE(tick, 45000U);
    EXPECT_EQ(m.hardware.registers[0xc / 4] & (15U << 10), 5U << 10);
    EXPECT_EQ(m.hardware.registers[0x38 / 4], (1U << 21) | (1U << 16));
    EXPECT_EQ(GPIO_AFSEL1(GPIOA) & 0xff000U, 0xaa000U);
    EXPECT_TRUE(m.hardware.irq_enabled);
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL(GPIOA), 0x21436587U);
    EXPECT_EQ(GPIO_AFSEL1(GPIOA), 0x76543210U);
    EXPECT_EQ(RCU_AHB2EN, 0U);
    EXPECT_FALSE(m.hardware.irq_enabled);
    EXPECT_EQ(m.hardware.priority, 9U);
}
TEST_F(Gd470Usb, RejectsClockMuxForeignIrqAndNonzeroEndpointBeforeClaim) {
    RCU_ADDCTL = RCU_ADDCTL_CK48MSEL;
    EXPECT_EQ(start(), NX_ERROR_STATE);
    EXPECT_EQ(RCU_AHB2EN, 0U);
    RCU_ADDCTL = 0;
    pll_live = false;
    EXPECT_EQ(start(), NX_ERROR_STATE);
    pll_live = true;
    gd_usb_foreign_irq = true;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    gd_usb_foreign_irq = false;
    plan[0].number = 1;
    EXPECT_EQ(start(), NX_ERROR_INVALID);
    EXPECT_EQ(RCU_AHB1EN, 0U);
    EXPECT_EQ(RCU_AHB2EN, 0U);
}
TEST_F(Gd470Usb, ResetStuckPreservesPartialOwnershipAndAllowsRecovery) {
    m.hardware.hold_reset = true;
    EXPECT_EQ(start(), NX_ERROR_IO);
    EXPECT_TRUE(owner.retained);
    EXPECT_TRUE(owner.gate);
    m.hardware.hold_reset = false;
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB2EN, 0U);
}
TEST_F(Gd470Usb,
       SetAddressOnlyCommitsAfterTheMatchingStatusInAckAndResetClearsIt) {
    ASSERT_EQ(start(), NX_SUCCESS);
    const uint8_t set_address[] = {0, 5, 7, 0, 0, 0, 0, 0};
    uint64_t epoch = setup(set_address);
    EXPECT_EQ(nx_usb_device_address(&port, epoch, 7), NX_SUCCESS);
    EXPECT_EQ(m.controller.snapshot.address, 0U);
    EXPECT_EQ(m.hardware.registers[0x800 / 4] & 0x7f0U, 0U);
    nx_usb_request_t req{};
    nx_request_initialize(&req.base);
    ASSERT_EQ(
        nx_usb_in_prepare(&req, nullptr, 0, NX_USB_STATUS, epoch, tick + 800),
        NX_SUCCESS);
    ASSERT_EQ(nx_usb_endpoint_submit(&in, &req), NX_SUCCESS);
    EXPECT_EQ(m.controller.snapshot.address, 0U);
    ASSERT_EQ(nx_native_usb_complete(&m, 0, true), NX_SUCCESS);
    irq();
    EXPECT_EQ(m.controller.snapshot.address, 7U);
    EXPECT_EQ(m.hardware.registers[0x800 / 4] & 0x7f0U, 7U << 4);
    nx_native_usb_reset(&m);
    irq();
    EXPECT_EQ(m.controller.snapshot.address, 0U);
    EXPECT_EQ(m.hardware.registers[0x800 / 4] & 0x7f0U, 0U);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Gd470Usb, NewSetupSupersedesAStagedAddressAndRejectsStaleStatus) {
    ASSERT_EQ(start(), NX_SUCCESS);
    const uint8_t addr[] = {0, 5, 10, 0, 0, 0, 0, 0},
                  descriptor[] = {0x80, 6, 0, 1, 0, 0, 18, 0};
    uint64_t first = setup(addr);
    ASSERT_EQ(nx_usb_device_address(&port, first, 10), NX_SUCCESS);
    uint64_t second = setup(descriptor);
    EXPECT_GT(second, first);
    nx_usb_request_t req{};
    nx_request_initialize(&req.base);
    ASSERT_EQ(
        nx_usb_in_prepare(&req, nullptr, 0, NX_USB_STATUS, first, tick + 800),
        NX_SUCCESS);
    EXPECT_NE(nx_usb_endpoint_submit(&in, &req), NX_SUCCESS);
    EXPECT_EQ(m.controller.snapshot.address, 0U);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Gd470Usb, OverlongOutNeverWritesPastTheLoanOrCompletesAsSuccess) {
    ASSERT_EQ(start(), NX_SUCCESS);
    const uint8_t q[] = {0x40, 1, 0, 0, 0, 0, 2, 0};
    uint64_t epoch = setup(q);
    uint8_t target[] = {0x22, 0x33, 0x44};
    const uint8_t packet[] = {1, 2, 3};
    nx_usb_request_t req{};
    nx_request_initialize(&req.base);
    ASSERT_EQ(
        nx_usb_out_prepare(&req, target, 2, NX_USB_DATA, epoch, tick + 800),
        NX_SUCCESS);
    ASSERT_EQ(nx_usb_endpoint_submit(&out, &req), NX_SUCCESS);
    ASSERT_EQ(nx_native_usb_receive(&m, 0, packet, 3, false), NX_SUCCESS);
    irq();
    (void)nx_native_usb_complete(&m, 0, false);
    irq();
    (void)nx_usb_device_service(&port);
    EXPECT_EQ(target[2], 0x44U);
    EXPECT_EQ(stop(), NX_SUCCESS);
    nx_result_t result;
    size_t n;
    ASSERT_EQ(nx_request_result(&req.base, &result, &n), NX_SUCCESS);
    EXPECT_NE(result, NX_SUCCESS);
}
TEST_F(Gd470Usb, RefusedIrqDisableRetainsPinsClockAndRequestUntilRetry) {
    ASSERT_EQ(start(), NX_SUCCESS);
    m.hardware.hold_irq_disable = true;
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_TRUE(owner.retained);
    EXPECT_NE(RCU_AHB2EN, 0U);
    m.hardware.hold_irq_disable = false;
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB2EN, 0U);
}
TEST_F(Gd470Usb, DescriptorDataInThenZeroLengthStatusOutCompletesControlEpoch) {
    ASSERT_EQ(start(), NX_SUCCESS);
    const uint8_t q[] = {0x80, 6, 0, 1, 0, 0, 18, 0};
    const uint64_t epoch = setup(q);
    const uint8_t descriptor[] = {18, 1, 0, 2, 0, 0, 0, 64, 9,
                                  18, 1, 0, 0, 1, 0, 0, 0,  1};
    nx_usb_request_t data{}, status{};
    nx_request_initialize(&data.base);
    nx_request_initialize(&status.base);
    ASSERT_EQ(nx_usb_in_prepare(&data, descriptor, sizeof(descriptor),
                                NX_USB_DATA, epoch, tick + 1000),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_endpoint_submit(&in, &data), NX_SUCCESS);
    ASSERT_EQ(m.hardware.tx_count[0], 5U);
    EXPECT_EQ(m.hardware.tx[0][0], 0x02000112U);
    EXPECT_EQ(m.hardware.tx[0][4], 0x100U);
    ASSERT_EQ(nx_native_usb_complete(&m, 0, true), NX_SUCCESS);
    irq();
    nx_result_t r;
    size_t n;
    ASSERT_EQ(nx_request_result(&data.base, &r, &n), NX_SUCCESS);
    EXPECT_EQ(r, NX_SUCCESS);
    EXPECT_EQ(n, sizeof(descriptor));
    ASSERT_EQ(nx_usb_out_prepare(&status, nullptr, 0, NX_USB_STATUS, epoch,
                                 tick + 1000),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_endpoint_submit(&out, &status), NX_SUCCESS);
    ASSERT_EQ(nx_native_usb_receive(&m, 0, nullptr, 0, false), NX_SUCCESS);
    ASSERT_EQ(nx_native_usb_complete(&m, 0, false), NX_SUCCESS);
    irq();
    ASSERT_EQ(nx_request_result(&status.base, &r, &n), NX_SUCCESS);
    EXPECT_EQ(r, NX_SUCCESS);
    EXPECT_EQ(n, 0U);
    EXPECT_FALSE(m.controller.snapshot.control_pending);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Gd470Usb, ResetOnEachRetirementDomainKeepsTheRemainingReceipts) {
    ASSERT_EQ(start(), NX_SUCCESS);
    ASSERT_EQ(nx_usb_device_stop(&port), NX_SUCCESS);
    ASSERT_FALSE(owner.retained);
    ASSERT_TRUE(owner.phy);
    const size_t writes = m.hardware.mmio_writes;
    RCU_AHB2RST |= RCU_AHB2RST_USBFSRST;
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_EQ(m.hardware.mmio_writes, writes);
    EXPECT_TRUE(owner.phy);
    EXPECT_TRUE(owner.pins);
    RCU_AHB2RST = 0;
    RCU_AHB1RST |= RCU_AHB1RST_PARST;
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_FALSE(owner.phy);
    EXPECT_TRUE(owner.pins);
    EXPECT_TRUE(owner.gate);
    EXPECT_TRUE(owner.gpio_gate);
    RCU_AHB1RST = 0;
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_FALSE(owner.gate);
    EXPECT_FALSE(owner.gpio_gate);
}
TEST_F(Gd470Usb, ChangedPullSpeedOrDriveClosesAdmissionUntilAnOrderlyStop) {
    volatile uint32_t* regs[] = {&GPIO_PUD(GPIOA), &GPIO_OSPD(GPIOA),
                                 &GPIO_OMODE(GPIOA)};
    const uint32_t masks[] = {1U << 22, 1U << 22, 1U << 11};
    for (size_t i = 0; i < 3U; ++i) {
        ASSERT_EQ(start(), NX_SUCCESS);
        *regs[i] ^= masks[i];
        nx_usb_device_state_t s{};
        ASSERT_EQ(nx_usb_device_state(&port, &s), NX_SUCCESS);
        EXPECT_TRUE(s.closing);
        EXPECT_FALSE(m.hardware.irq_enabled);
        EXPECT_EQ(nx_usb_device_service(&port), NX_ERROR_STATE);
        EXPECT_EQ(stop(), NX_SUCCESS);
    }
}
TEST_F(Gd470Usb, HardwareHostRoleIsNeverTouchedThroughDeviceRegisters) {
    m.hardware.registers[0x14U / 4U] = 1U;
    const size_t writes = m.hardware.mmio_writes;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_FALSE(owner.phy);
    EXPECT_FALSE(owner.retained);
    EXPECT_EQ(m.hardware.mmio_writes, writes);
    EXPECT_EQ(stop(), NX_SUCCESS);
    m.hardware.registers[0x14U / 4U] = 0U;
    ASSERT_EQ(start(), NX_SUCCESS);
    m.hardware.registers[0x14U / 4U] = 1U;
    const size_t before_stop = m.hardware.mmio_writes;
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_TRUE(owner.retained);
    EXPECT_EQ(m.hardware.mmio_writes, before_stop);
    m.hardware.registers[0x14U / 4U] = 0U;
    EXPECT_EQ(stop(), NX_SUCCESS);
}

TEST_F(Gd470Usb,
       CdcEnumeratesNotifiesAndEchoesShortPacketsAfterWireCompletion) {
    enumerate();
    ASSERT_EQ(m.hardware.tx_count[2], 3U);
    EXPECT_EQ(m.hardware.tx[2][0], 0x20a1U);
    ASSERT_EQ(nx_native_usb_complete(&m, 2, true), NX_SUCCESS);
    irq();
    const uint8_t payload[] = {0x31, 0x32, 0x33, 0x34, 0x35};
    ASSERT_EQ(nx_native_usb_receive(&m, 1, payload, sizeof(payload), false),
              NX_SUCCESS);
    irq();
    step();
    EXPECT_EQ(m.hardware.tx_count[1], 0U);
    ASSERT_EQ(nx_native_usb_complete(&m, 1, false), NX_SUCCESS);
    irq();
    step();
    ASSERT_EQ(m.hardware.tx_count[1], 2U);
    EXPECT_EQ(m.hardware.tx[1][0], 0x34333231U);
    EXPECT_EQ(m.hardware.tx[1][1], 0x35U);
    ASSERT_EQ(nx_native_usb_complete(&m, 1, true), NX_SUCCESS);
    irq();
    step();
    ASSERT_EQ(nx_gd_cdc_stop(&cdc), NX_SUCCESS);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Gd470Usb, CdcLineCodingCommitsAfterStatusAckAndResetJoinsDataLoans) {
    enumerate();
    const uint8_t set_line[] = {0x21, 0x20, 0, 0, 0, 0, 7, 0},
                  line[] = {0x80, 0x25, 0, 0, 0, 0, 8};
    setup(set_line);
    step();
    ASSERT_EQ(nx_native_usb_receive(&m, 0, line, sizeof(line), false),
              NX_SUCCESS);
    ASSERT_EQ(nx_native_usb_complete(&m, 0, false), NX_SUCCESS);
    irq();
    step();
    nx_usb_acm_snapshot_t s{};
    ASSERT_EQ(nx_usb_acm_snapshot(&cdc.acm, &s), NX_SUCCESS);
    EXPECT_EQ(s.committed.line_coding.rate, 115200U);
    ASSERT_EQ(nx_native_usb_complete(&m, 0, true), NX_SUCCESS);
    irq();
    step();
    ASSERT_EQ(nx_usb_acm_snapshot(&cdc.acm, &s), NX_SUCCESS);
    EXPECT_EQ(s.committed.line_coding.rate, 9600U);
    nx_native_usb_reset(&m);
    irq();
    step();
    EXPECT_EQ(cdc.configured, 0U);
    EXPECT_EQ(nx_gd_cdc_stop(&cdc), NX_SUCCESS);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Gd470Usb,
       CdcCloseRetainsBulkAndNotificationStorageDuringRefusedIrqWithdrawal) {
    enumerate();
    m.hardware.hold_irq_disable = true;
    EXPECT_EQ(nx_gd_cdc_stop(&cdc), NX_ERROR_BUSY);
    EXPECT_EQ(cdc.profile, &profile);
    EXPECT_TRUE(owner.retained);
    m.hardware.hold_irq_disable = false;
    EXPECT_EQ(nx_gd_cdc_stop(&cdc), NX_SUCCESS);
    EXPECT_EQ(cdc.profile, nullptr);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Gd470Usb, UnsupportedCdcEndpointInventoryIsRejectedBeforeAnyClockClaim) {
    config.endpoint_count = 5;
    plan[3].in = false;
    EXPECT_EQ(start(), NX_ERROR_INVALID);
    EXPECT_EQ(RCU_AHB2EN, 0U);
    EXPECT_FALSE(owner.gate);
}

TEST_F(Gd470Usb, EpOneBulkPairWorksWithoutAnInterruptEndpoint) {
    config.endpoint_count = 4;
    ASSERT_EQ(start(), NX_SUCCESS);
    ASSERT_EQ(nx_usb_activation_set(&activation, m.controller.snapshot.epoch,
                                    0x81U, true),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_activation_set(&activation, m.controller.snapshot.epoch,
                                    0x01U, true),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_endpoint_stall(&bulk_in, true), NX_SUCCESS);
    ASSERT_EQ(nx_usb_endpoint_stall(&bulk_in, false), NX_SUCCESS);
    ASSERT_EQ(nx_usb_endpoint_stall(&bulk_out, true), NX_SUCCESS);
    ASSERT_EQ(nx_usb_endpoint_stall(&bulk_out, false), NX_SUCCESS);
    ASSERT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Gd470Usb, IncompleteBulkPairIsRejectedBeforeGateClaim) {
    config.endpoint_count = 4;
    plan[3] = plan[4];
    EXPECT_EQ(start(), NX_ERROR_INVALID);
    EXPECT_EQ(RCU_AHB2EN, 0U);
    EXPECT_FALSE(owner.gate);
}

namespace {
class Gd470Msc : public Gd470Usb {
  protected:
    static const nx_block_geometry_t* geometry(const void*) {
        static const nx_block_geometry_t g{4U, 512U, 4U, true};
        return &g;
    }
    static nx_block_state_t status(const void*) {
        return NX_BLOCK_READY;
    }
    static nx_block_io_result_t read(void* context, uint64_t lba, void* data,
                                     size_t bytes, uint32_t blocks,
                                     nx_time_us_t deadline) {
        auto* self = static_cast<Gd470Msc*>(context);
        EXPECT_EQ(bytes, 512U);
        EXPECT_EQ(blocks, 1U);
        EXPECT_GT(deadline, tick);
        ++self->reads;
        if (self->fail_read)
            return {NX_ERROR_IO, 0U};
        memset(data, static_cast<int>(0x31U + lba), bytes);
        return {NX_SUCCESS, 1U};
    }
    static nx_block_io_result_t write(void* context, uint64_t, const void*,
                                      size_t, uint32_t, nx_time_us_t) {
        auto* self = static_cast<Gd470Msc*>(context);
        ++self->writes;
        return {NX_ERROR_IO, 0U};
    }
    const nx_block_ops_t media_ops{geometry, status,  nullptr, read,
                                   write,    nullptr, nullptr, nullptr};
    nx_block_port_t medium{&media_ops, this};
    alignas(4) std::array<uint8_t, 512> sector{};
    nx_usb_msc_t msc{};
    size_t reads = 0U, writes = 0U;
    bool fail_read = false;
    void initialize() {
        config.endpoint_count = profile.endpoint_count = 4U;
        ASSERT_EQ(start(), NX_SUCCESS);
        ASSERT_EQ(nx_usb_activation_set(
                      &activation, m.controller.snapshot.epoch, 0x81U, true),
                  NX_SUCCESS);
        ASSERT_EQ(nx_usb_activation_set(
                      &activation, m.controller.snapshot.epoch, 0x01U, true),
                  NX_SUCCESS);
        ASSERT_EQ(nx_usb_msc_initialize(&msc, &profile, &medium, sector.data(),
                                        sector.size(), 8000U),
                  NX_SUCCESS);
        advance();
    }
    void advance(unsigned count = 1U) {
        for (unsigned i = 0; i < count; ++i) {
            ASSERT_EQ(nx_usb_device_service(&port), NX_SUCCESS);
            const auto result = nx_usb_msc_step(&msc);
            ASSERT_TRUE(result == NX_SUCCESS || result == NX_ERROR_BUSY)
                << result << " phase " << msc.phase;
        }
    }
    void cbw(uint8_t operation, uint8_t size, uint16_t length, bool input,
             uint8_t lba = 0U, uint8_t data = 0U, bool valid = true) {
        std::array<uint8_t, 31> cmd{'U',
                                    'S',
                                    'B',
                                    valid ? uint8_t{'C'} : uint8_t{'D'},
                                    0x12U,
                                    0x34U,
                                    0x56U,
                                    0x78U,
                                    static_cast<uint8_t>(length),
                                    static_cast<uint8_t>(length >> 8U),
                                    0U,
                                    0U,
                                    input ? uint8_t{0x80U} : uint8_t{0},
                                    0U,
                                    size,
                                    operation};
        cmd[20] = lba;
        if (size == 6U)
            cmd[19] = data;
        else
            cmd[23] = data;
        ASSERT_EQ(nx_native_usb_receive(&m, 1U, cmd.data(), cmd.size(), false),
                  NX_SUCCESS);
        irq();
        ASSERT_EQ(nx_native_usb_complete(&m, 1U, false), NX_SUCCESS);
        irq();
        advance(2U);
    }
    void ack() {
        ASSERT_EQ(nx_native_usb_complete(&m, 1U, true), NX_SUCCESS);
        irq();
        advance(2U);
    }
    void csw(uint32_t residue, uint8_t status) {
        ASSERT_EQ(m.hardware.tx_count[1], 4U);
        EXPECT_EQ(m.hardware.tx[1][0], UINT32_C(0x53425355));
        EXPECT_EQ(m.hardware.tx[1][1], UINT32_C(0x78563412));
        EXPECT_EQ(m.hardware.tx[1][2], residue);
        EXPECT_EQ(m.hardware.tx[1][3], status);
        ack();
    }
    void close() {
        EXPECT_EQ(nx_usb_device_stop(&port), NX_SUCCESS);
        EXPECT_EQ(nx_usb_msc_quiesce(&msc), NX_SUCCESS);
        EXPECT_EQ(stop(), NX_SUCCESS);
    }
};
} /* namespace */

TEST_F(Gd470Msc, ReadStreamsSectorsAndOnlyAcknowledgedBytesReduceResidue) {
    initialize();
    cbw(0x28U, 10U, 1024U, true, 1U, 2U);
    for (unsigned i = 0; i < 16U; ++i) {
        ASSERT_EQ(m.hardware.tx_count[1], 16U) << i;
        EXPECT_EQ(m.hardware.tx[1][0],
                  i < 8U ? UINT32_C(0x32323232) : UINT32_C(0x33333333));
        EXPECT_EQ(msc.residue, 1024U - i * 64U);
        EXPECT_EQ(reads, i < 8U ? 1U : 2U);
        ack();
    }
    csw(0U, 0U);
    EXPECT_EQ(reads, 2U);
    EXPECT_EQ(writes, 0U);
    close();
}
TEST_F(Gd470Msc, WriteRejectsBeforeMediaAndReportsWriteProtectedSense) {
    initialize();
    cbw(0x2aU, 10U, 512U, false, 0U, 1U);
    EXPECT_TRUE(nx_usb_msc_halted(&msc, false));
    advance();
    csw(512U, 1U);
    EXPECT_FALSE(msc.pending);
    EXPECT_EQ(writes, 0U);
    ASSERT_EQ(nx_usb_msc_halt(&msc, false, false), NX_SUCCESS);
    advance();
    cbw(0x03U, 6U, 18U, true, 0U, 18U);
    EXPECT_EQ(m.hardware.tx_count[1], 5U);
    EXPECT_EQ((m.hardware.tx[1][0] >> 16U) & 0xffU, 7U);
    EXPECT_EQ(m.hardware.tx[1][3] & 0xffU, 0x27U);
    ack();
    csw(0U, 0U);
    EXPECT_EQ(msc.sense_key, 0U);
    close();
}
TEST_F(Gd470Msc, InvalidCbwHaltsBothUntilClassResetAndBothClearRequests) {
    initialize();
    cbw(0x00U, 6U, 0U, false, 0U, 0U, false);
    advance(2U);
    EXPECT_TRUE(nx_usb_msc_halted(&msc, true));
    EXPECT_TRUE(nx_usb_msc_halted(&msc, false));
    EXPECT_EQ(m.hardware.tx_count[1], 0U);
    EXPECT_EQ(nx_usb_msc_halt(&msc, true, false), NX_ERROR_STATE);
    ASSERT_EQ(nx_usb_msc_reset(&msc), NX_SUCCESS);
    EXPECT_TRUE(nx_usb_msc_halted(&msc, true));
    EXPECT_TRUE(nx_usb_msc_halted(&msc, false));
    ASSERT_EQ(nx_usb_msc_halt(&msc, true, false), NX_SUCCESS);
    advance();
    EXPECT_FALSE(msc.pending);
    ASSERT_EQ(nx_usb_msc_halt(&msc, false, false), NX_SUCCESS);
    advance();
    EXPECT_TRUE(msc.pending);
    cbw(0x00U, 6U, 0U, false);
    csw(0U, 0U);
    close();
}
TEST_F(Gd470Msc, InadequateHostExtentReturnsPhaseErrorWithoutReadingMedia) {
    initialize();
    cbw(0x28U, 10U, 64U, true, 0U, 1U);
    EXPECT_EQ(reads, 0U);
    EXPECT_TRUE(nx_usb_msc_halted(&msc, true));
    ASSERT_EQ(nx_usb_msc_halt(&msc, true, false), NX_SUCCESS);
    advance();
    csw(64U, 2U);
    EXPECT_EQ(msc.phase, NX_USB_MSC_RECOVERY);
    EXPECT_FALSE(msc.pending);
    close();
}
TEST_F(Gd470Msc, FailedBlockNeverBecomesDataAndResidueRemainsWhole) {
    initialize();
    fail_read = true;
    cbw(0x28U, 10U, 512U, true, 0U, 1U);
    advance();
    EXPECT_TRUE(nx_usb_msc_halted(&msc, true));
    EXPECT_EQ(m.hardware.tx_count[1], 0U);
    EXPECT_EQ(reads, 1U);
    ASSERT_EQ(nx_usb_msc_halt(&msc, true, false), NX_SUCCESS);
    advance();
    csw(512U, 1U);
    close();
}
TEST_F(Gd470Msc, RefusedWithdrawalKeepsTheAcceptedCommandStorage) {
    initialize();
    m.hardware.hold_disable = true;
    EXPECT_EQ(nx_usb_msc_reset(&msc), NX_ERROR_BUSY);
    EXPECT_TRUE(msc.pending);
    EXPECT_FALSE(msc.reset_seen);
    EXPECT_NE(nx_request_state(&msc.packet.base), NX_REQUEST_SETTLED);
    m.hardware.hold_disable = false;
    close();
}

TEST_F(Gd470Msc, SetupAcksThenClassQueriesAndResetRecoveryUseRealEpZero) {
    config.endpoint_count = profile.endpoint_count = 4U;
    ASSERT_EQ(start(), NX_SUCCESS);
    nx_gd_msc_reference_t reference{};
    const uint8_t serial[12]{};
    ASSERT_EQ(nx_gd_msc_init(&reference, &profile, &activation, &medium,
                             sector.data(), serial),
              NX_SUCCESS);
    const auto service = [&]() {
        for (unsigned i = 0U; i < 5U; ++i)
            ASSERT_EQ(nx_gd_msc_step(&reference), NX_SUCCESS) << i;
    };
    const auto status = [&]() {
        ASSERT_EQ(nx_native_usb_complete(&m, 0U, true), NX_SUCCESS);
        irq();
        service();
    };
    const uint8_t addr[] = {0U, 5U, 7U, 0U, 0U, 0U, 0U, 0U};
    setup(addr);
    service();
    status();
    EXPECT_EQ(m.controller.snapshot.address, 7U);
    const uint8_t config1[] = {0U, 9U, 1U, 0U, 0U, 0U, 0U, 0U};
    setup(config1);
    service();
    EXPECT_FALSE(reference.configured);
    EXPECT_FALSE(reference.bot.pending);
    status();
    ASSERT_TRUE(reference.configured);
    ASSERT_TRUE(reference.bot.pending);
    const uint8_t lun[] = {0xa1U, 0xfeU, 0U, 0U, 0U, 0U, 1U, 0U};
    setup(lun);
    service();
    ASSERT_EQ(m.hardware.tx_count[0], 1U);
    EXPECT_EQ(m.hardware.tx[0][0], 0U);
    status();
    ASSERT_EQ(nx_native_usb_receive(&m, 0U, nullptr, 0U, false), NX_SUCCESS);
    irq();
    ASSERT_EQ(nx_native_usb_complete(&m, 0U, false), NX_SUCCESS);
    irq();
    service();
    const uint8_t malformed[31]{};
    ASSERT_EQ(
        nx_native_usb_receive(&m, 1U, malformed, sizeof(malformed), false),
        NX_SUCCESS);
    irq();
    ASSERT_EQ(nx_native_usb_complete(&m, 1U, false), NX_SUCCESS);
    irq();
    service();
    EXPECT_TRUE(nx_usb_msc_halted(&reference.bot, true));
    EXPECT_TRUE(nx_usb_msc_halted(&reference.bot, false));
    const uint8_t reset[] = {0x21U, 0xffU, 0U, 0U, 0U, 0U, 0U, 0U};
    setup(reset);
    service();
    status();
    EXPECT_TRUE(nx_usb_msc_halted(&reference.bot, true));
    EXPECT_TRUE(nx_usb_msc_halted(&reference.bot, false));
    const uint8_t clear_in[] = {2U, 1U, 0U, 0U, 0x81U, 0U, 0U, 0U};
    setup(clear_in);
    service();
    status();
    EXPECT_FALSE(nx_usb_msc_halted(&reference.bot, true));
    EXPECT_FALSE(reference.bot.pending);
    const uint8_t clear_out[] = {2U, 1U, 0U, 0U, 1U, 0U, 0U, 0U};
    setup(clear_out);
    service();
    status();
    EXPECT_FALSE(nx_usb_msc_halted(&reference.bot, false));
    EXPECT_TRUE(reference.bot.pending);

    /* RESET may retire a packet before the address-clear readback succeeds. */
    m.hardware.hold_address_clear = true;
    nx_native_usb_reset(&m);
    irq();
    EXPECT_EQ(nx_gd_msc_step(&reference), NX_SUCCESS);
    EXPECT_EQ(m.controller.snapshot.address, 7U);
    EXPECT_TRUE(reference.configured);
    m.hardware.hold_address_clear = false;
    service();
    EXPECT_EQ(m.controller.snapshot.address, 0U);
    EXPECT_FALSE(reference.configured);
    EXPECT_FALSE(reference.bot.pending);
    ASSERT_EQ(nx_gd_msc_stop(&reference), NX_SUCCESS);
    ASSERT_EQ(stop(), NX_SUCCESS);
}

TEST_F(Gd470Msc, RejectsSectorStorageAliasingTheEndpointProfile) {
    config.endpoint_count = profile.endpoint_count = 4U;
    ASSERT_EQ(start(), NX_SUCCESS);
    struct {
        nx_usb_endpoint_profile_t endpoints[4];
        uint8_t padding[512];
    } shared{};
    memcpy(shared.endpoints, profiles, sizeof(shared.endpoints));
    profile.endpoints = shared.endpoints;
    EXPECT_EQ(nx_usb_msc_initialize(&msc, &profile, &medium,
                                    reinterpret_cast<uint8_t*>(&shared),
                                    sizeof(shared), 20000U),
              NX_ERROR_INVALID);
    EXPECT_EQ(msc.in, nullptr);
    EXPECT_EQ(stop(), NX_SUCCESS);
}

TEST_F(Gd470Msc, FailedWireStatusEntersRecoveryAndNeverReplaysCsw) {
    initialize();
    cbw(0x00U, 6U, 0U, false);
    ASSERT_TRUE(msc.pending);
    ASSERT_EQ(m.hardware.tx_count[1], 4U);
    m.hardware.hold_disable = true;
    tick += 9000U;
    ASSERT_EQ(nx_usb_device_service(&port), NX_SUCCESS);
    EXPECT_EQ(nx_usb_msc_step(&msc), NX_SUCCESS);
    EXPECT_TRUE(msc.pending);
    m.hardware.hold_disable = false;
    for (unsigned i = 0; i < 4U; ++i) {
        ASSERT_EQ(nx_usb_device_service(&port), NX_SUCCESS);
    }
    EXPECT_EQ(nx_usb_msc_step(&msc), NX_ERROR_TIMEOUT);
    EXPECT_FALSE(msc.pending);
    EXPECT_EQ(msc.phase, NX_USB_MSC_RECOVERY);
    if (msc.phase == NX_USB_MSC_RECOVERY) {
        advance(3U);
        EXPECT_TRUE(nx_usb_msc_halted(&msc, true));
        EXPECT_TRUE(nx_usb_msc_halted(&msc, false));
        EXPECT_EQ(m.hardware.tx_count[1], 0U);
    }
    close();
}
