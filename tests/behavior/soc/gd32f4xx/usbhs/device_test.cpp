/**
 * \file device_test.cpp
 * \brief GD32F470 HS embedded and external PHY checks through the real packet
 * owner \author Nexus Team \version 1.0.0 \date 2026-12-01 \copyright Copyright
 * (c) 2026 Nexus Team
 */
#include "class.h"
#include "drivers/usb/hs_device.h"
#include "gd32f4xx_exti.h"
#include "gd32f4xx_provider.h"
#include "model.h"
#include "system/pll240.h"
#include <cstring>
#include <gtest/gtest.h>
#include <sys/mman.h>
nx_native_usb_device_t gd_usb_model;
bool gd_usb_foreign_irq, gd_usb_irq_active;
bool gd_wake_enabled, gd_wake_pending, gd_wake_active;
static uint32_t drop_command, gate_to_drop;
static nx_time_us_t drop_tick;
static unsigned gated_reads, gated_writes;
extern "C" uint32_t nx_gd_usbhs_test_read(uintptr_t base, uint32_t offset) {
    if (gate_to_drop && !(RCU_AHB1EN & gate_to_drop)) {
        gated_reads++;
        return 0;
    }
    return nx_native_usb_read(base, offset);
}
extern "C" void nx_gd_usbhs_test_write(uintptr_t base, uint32_t offset,
                                       uint32_t value) {
    if (gate_to_drop && !(RCU_AHB1EN & gate_to_drop)) {
        gated_writes++;
        return;
    }
    nx_native_usb_write(base, offset, value);
    if (offset == 0x10U && drop_command && (value & drop_command)) {
        RCU_AHB1EN &= ~gate_to_drop;
        drop_command = 0;
    }
}
namespace {
bool system_live, pll_live;
nx_time_us_t tick;
class GdUsbHs : public testing::Test {
  protected:
    nx_native_usb_device_t& m = gd_usb_model;
    nx_gd32_usbhs_owner_t owner{};
    nx_usb_endpoint_t eps[5]{};
    nx_usb_event_t events[8]{};
    nx_usb_endpoint_config_t plan[5] = {
        {0, true, NX_USB_PROFILE_CONTROL, 64, 192, 32},
        {0, false, NX_USB_PROFILE_CONTROL, 64, 0, 0},
        {1, false, NX_USB_PROFILE_BULK, 64, 0, 0},
        {1, true, NX_USB_PROFILE_BULK, 64, 224, 128},
        {2, true, NX_USB_PROFILE_INTERRUPT, 16, 352, 16}};
    nx_gd32_usbhs_config_t cfg{{eps,
                                plan,
                                events,
                                5,
                                8,
                                {NX_IRQ_KERNEL_NONE, 91, 4, 0},
                                128,
                                1000,
                                100000,
                                192,
                                5},
                               NX_USB_CORE_HS_INTERNAL_FS,
                               0,
                               false};
    nx_usb_device_port_t port{&nx_usb_fs_device_ops, &m.controller};
    static void SetUpTestSuite() {
        void* exti = reinterpret_cast<void*>(0x40013000U);
        ASSERT_EQ(mmap(exti, 0x1000, PROT_READ | PROT_WRITE,
                       MAP_FIXED_NOREPLACE | MAP_PRIVATE | MAP_ANONYMOUS, -1,
                       0),
                  exti);
        void* base = reinterpret_cast<void*>(0x40020000U);
        ASSERT_EQ(mmap(base, 0x5000, PROT_READ | PROT_WRITE,
                       MAP_FIXED_NOREPLACE | MAP_PRIVATE | MAP_ANONYMOUS, -1,
                       0),
                  base);
    }
    static void TearDownTestSuite() {
        EXPECT_EQ(munmap(reinterpret_cast<void*>(0x40013000U), 0x1000), 0);
        EXPECT_EQ(munmap(reinterpret_cast<void*>(0x40020000U), 0x5000), 0);
    }
    void SetUp() override {
        gd_wake_enabled = gd_wake_pending = gd_wake_active = false;
        drop_tick = drop_command = gate_to_drop = gated_reads = gated_writes =
            0;
        EXTI_INTEN = EXTI_EVEN = EXTI_PD = 0;
        memset(reinterpret_cast<void*>(0x40020000U), 0, 0x5000);
        m = {};
        system_live = pll_live = true;
        tick = 1;
        gd_usb_foreign_irq = gd_usb_irq_active = false;
        m.hardware.registers[0x10 / 4] = 1U << 31;
        m.hardware.endpoint_numbers = 6;
    }
    void ulpi() {
        cfg.core = NX_USB_CORE_HS_ULPI;
        cfg.ulpi_clock_hz = 60000000;
        cfg.vbus_sensing = true;
        plan[2].max_packet = plan[3].max_packet = 512;
    }
    nx_result_t start() {
        return nx_gd32_usbhs_configure(&m.controller, &cfg, &owner);
    }
    nx_result_t stop() {
        return nx_gd32_usbhs_close(&m.controller, &owner);
    }
    void speed(uint32_t bits) {
        m.hardware.registers[0x808 / 4] = bits;
        m.hardware.registers[0x14 / 4] |= 1U << 13;
        nx_usb_controller_irq(&m.controller);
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
    if (drop_tick && tick == drop_tick) {
        RCU_AHB1EN &= ~gate_to_drop;
        drop_tick = 0;
    }
    return tick++;
}
extern "C" nx_result_t nx_native_clock_advance(uint64_t) {
    return NX_ERROR_UNSUPPORTED;
}

TEST_F(GdUsbHs, EmbeddedUsesPb14Pb15Af12Pll48AndRestoresBeforeClockRelease) {
    GPIO_AFSEL1(GPIOB) = 0x13572468;
    GPIO_OSPD(GPIOB) = 0x12345678;
    ASSERT_EQ(start(), NX_SUCCESS);
    EXPECT_EQ((GPIO_AFSEL1(GPIOB) >> 24) & 0xff, 0xccU);
    EXPECT_EQ(RCU_AHB1EN & (1U << 30), 0U);
    EXPECT_EQ(m.hardware.registers[0x800U / 4U] & 3U, 3U);
    EXPECT_EQ(m.hardware.registers[0x38U / 4U], (1U << 16) | (1U << 21));
    speed(6);
    EXPECT_EQ(m.controller.snapshot.speed, NX_USB_DEVICE_FULL_SPEED);
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(GPIO_AFSEL1(GPIOB), 0x13572468U);
    EXPECT_EQ(GPIO_OSPD(GPIOB), 0x12345678U);
    EXPECT_EQ(RCU_AHB1EN, 0U);
}
TEST_F(
    GdUsbHs,
    ExternalUlpiRequiresRealBSessionAndPreservesLoansUntilPhysicalAccessReturns) {
    ulpi();
    ASSERT_EQ(start(), NX_ERROR_STATE);
    EXPECT_TRUE(owner.retained);
    ASSERT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB1EN, 0U);
    m.hardware.registers[0] = 1U << 19;
    ASSERT_EQ(start(), NX_SUCCESS);
    EXPECT_EQ(m.hardware.registers[0x38U / 4U] & (1U << 16), 0U);
    EXPECT_EQ((GPIO_AFSEL1(GPIOB) >> 20) & 0xf, 10U);
    EXPECT_NE(RCU_AHB1EN & (1U << 30), 0U);
    speed(0);
    EXPECT_EQ(m.controller.snapshot.speed, NX_USB_DEVICE_HIGH_SPEED);
    EXPECT_EQ((m.hardware.registers[0xcU / 4U] >> 10) & 15U, 9U);
    speed(2);
    EXPECT_EQ(m.controller.snapshot.speed, NX_USB_DEVICE_FULL_SPEED);
    EXPECT_EQ((m.hardware.registers[0xcU / 4U] >> 10) & 15U, 5U);
    m.hardware.registers[0] = 0;
    nx_usb_device_state_t state{};
    ASSERT_EQ(nx_usb_device_state(&port, &state), NX_SUCCESS);
    EXPECT_TRUE(state.closing);
    EXPECT_NE(m.hardware.registers[0x804U / 4U] & 2U, 0U);
    RCU_AHB1RST |= RCU_AHB1RST_USBHSRST;
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_TRUE(owner.retained);
    RCU_AHB1RST = 0;
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB1EN, 0U);
}
TEST_F(GdUsbHs, WrongExternalFrequencyIgnoredVbusAndPhysicalGpioLockReject) {
    ulpi();
    cfg.ulpi_clock_hz = 48000000;
    EXPECT_EQ(start(), NX_ERROR_INVALID);
    cfg.ulpi_clock_hz = 60000000;
    cfg.vbus_sensing = false;
    EXPECT_EQ(start(), NX_ERROR_INVALID);
    cfg.vbus_sensing = true;
    GPIO_LOCK(GPIOB) = GPIO_LOCK_LKK | GPIO_PIN_13;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_FALSE(owner.gate);
    EXPECT_TRUE(owner.gpio[0].claimed);
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB1EN, 0U);
}

TEST_F(GdUsbHs,
       DualSpeedCdcSelectsOtherSpeedDescriptorAndEchoes512ByteBulkPacket) {
    ulpi();
    m.hardware.registers[0] = 1U << 19;
    ASSERT_EQ(start(), NX_SUCCESS);
    speed(0);
    nx_usb_endpoint_port_t faces[5]{};
    nx_usb_endpoint_profile_t high[5]{}, full[5]{};
    for (size_t i = 0; i < 5; i++) {
        faces[i] = {&nx_usb_fs_endpoint_ops, &eps[i]};
        high[i] = {&faces[i], plan[i].max_packet, plan[i].number, plan[i].in,
                   static_cast<nx_usb_profile_transfer_t>(plan[i].transfer)};
        full[i] = high[i];
        if (plan[i].number == 1U)
            full[i].max_packet = 64U;
    }
    nx_usb_device_profile_t hp{&port,
                               high,
                               5,
                               60000000,
                               1280,
                               192,
                               6,
                               NX_USB_PROFILE_DEVICE,
                               NX_USB_PROFILE_HIGH_SPEED,
                               NX_USB_PROFILE_EXTERNAL_ULPI,
                               NX_USB_PROFILE_PIO,
                               {&nx_usb_fs_setup_decision_ops, &m.controller}};
    nx_usb_device_profile_t fp = hp;
    fp.speed = NX_USB_PROFILE_FULL_SPEED;
    fp.endpoints = full;
    nx_usb_activation_port_t a{&nx_usb_fs_activation_ops, &m.controller};
    nx_gd_cdc_t cdc{};
    ASSERT_EQ(nx_gd_cdc_init_dual(&cdc, &hp, &fp, &a), NX_SUCCESS);
    auto step = [&]() {
        for (unsigned i = 0; i < 6; i++)
            ASSERT_EQ(nx_gd_cdc_step(&cdc), NX_SUCCESS);
    };
    auto setup = [&](const uint8_t(&packet)[8]) {
        ASSERT_EQ(nx_native_usb_receive(&m, 0, packet, 8, true), NX_SUCCESS);
        nx_usb_controller_irq(&m.controller);
        step();
    };
    auto ack = [&](uint8_t ep, bool in) {
        ASSERT_EQ(nx_native_usb_complete(&m, ep, in), NX_SUCCESS);
        nx_usb_controller_irq(&m.controller);
        step();
    };
    const uint8_t other[] = {0x80, 6, 0, 7, 0, 0, 9, 0};
    setup(other);
    ASSERT_EQ(m.hardware.tx_count[0], 3U);
    EXPECT_EQ(m.hardware.tx[0][0], 0x00430709U);
    ack(0, true);
    ASSERT_EQ(nx_native_usb_receive(&m, 0, nullptr, 0, false), NX_SUCCESS);
    ack(0, false);
    const uint8_t addr[] = {0, 5, 7, 0, 0, 0, 0, 0},
                  config1[] = {0, 9, 1, 0, 0, 0, 0, 0};
    setup(addr);
    ack(0, true);
    setup(config1);
    ack(0, true);
    ASSERT_EQ(cdc.configured, 1U);
    uint8_t payload[512];
    for (size_t i = 0; i < sizeof(payload); i++)
        payload[i] = static_cast<uint8_t>(i);
    ASSERT_EQ(nx_native_usb_receive(&m, 1, payload, 512, false), NX_SUCCESS);
    ack(1, false);
    ASSERT_EQ(m.hardware.tx_count[1], 128U);
    EXPECT_EQ(m.hardware.tx[1][0], 0x03020100U);
    EXPECT_EQ(m.hardware.tx[1][127], 0xfffefdfcU);
    ack(1, true);
    EXPECT_EQ(nx_gd_cdc_stop(&cdc), NX_SUCCESS);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(GdUsbHs,
       All1280FifoWordsAreUsableAndTheFirstOverflowIsRejectedBeforeMmio) {
    ulpi();
    m.hardware.registers[0] = 1U << 19;
    cfg.packets.rx_fifo_words = 1104U;
    plan[0].fifo_start = 1104U;
    plan[3].fifo_start = 1136U;
    plan[4].fifo_start = 1264U;
    ASSERT_EQ(start(), NX_SUCCESS);
    EXPECT_EQ(m.hardware.registers[0x24U / 4U], 1104U);
    EXPECT_EQ(stop(), NX_SUCCESS);
    cfg.packets.rx_fifo_words++;
    plan[0].fifo_start++;
    plan[3].fifo_start++;
    plan[4].fifo_start++;
    const auto writes = m.hardware.mmio_writes;
    EXPECT_EQ(start(), NX_ERROR_INVALID);
    EXPECT_EQ(m.hardware.mmio_writes, writes);
    EXPECT_EQ(RCU_AHB1EN, 0U);
}

TEST_F(GdUsbHs,
       RejectsIndependentWakeIrqAndExti20AndRetainsRetirementUntilQuiet) {
    for (bool* signal : {&gd_wake_enabled, &gd_wake_pending, &gd_wake_active}) {
        *signal = true;
        EXPECT_EQ(start(), NX_ERROR_BUSY);
        EXPECT_EQ(RCU_AHB1EN, 0U);
        *signal = false;
    }
    volatile uint32_t* regs[] = {&EXTI_INTEN, &EXTI_EVEN, &EXTI_PD};
    for (auto reg : regs) {
        *reg = 1U << 20;
        EXPECT_EQ(start(), NX_ERROR_BUSY);
        EXPECT_EQ(RCU_AHB1EN, 0U);
        *reg = 0;
    }
    ASSERT_EQ(start(), NX_SUCCESS);
    gd_wake_pending = true;
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_TRUE(owner.gate);
    EXPECT_TRUE(owner.phy);
    gd_wake_pending = false;
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(GdUsbHs,
       AClockGateLossDuringResetFlushOrSettleNeverUsesGatedZeroAsProof) {
    for (unsigned i = 0; i < 3; i++) {
        SCOPED_TRACE(i);
        ulpi();
        m.hardware.registers[0] = 1U << 19;
        gate_to_drop = i == 1 ? RCU_AHB1EN_USBHSULPIEN : RCU_AHB1EN_USBHSEN;
        drop_command = i == 0 ? 1U : i == 1 ? (1U << 5) : 0U;
        drop_tick = i == 2 ? tick + 100U : 0;
        gated_reads = gated_writes = 0;
        EXPECT_NE(start(), NX_SUCCESS);
        EXPECT_EQ(gated_reads, 0U);
        EXPECT_EQ(gated_writes, 0U);
        EXPECT_TRUE(owner.retained);
        EXPECT_TRUE(owner.phy);
        EXPECT_EQ(stop(), NX_ERROR_BUSY);
        EXPECT_TRUE(owner.gate);
        RCU_AHB1EN |= gate_to_drop;
        gate_to_drop = 0;
        EXPECT_EQ(stop(), NX_SUCCESS);
    }
}
