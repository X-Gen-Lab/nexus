/**
 * \file host_test.cpp
 * \brief GD32F470 Host register and board power switch model
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "drivers/usb/host.h"
#include "gd32f4xx_exti.h"
#include "gd32f4xx_provider.h"
#include "probe.h"
#include "system/pll240.h"
#include <array>
#include <cstring>
#include <deque>
#include <gtest/gtest.h>
#include <sys/mman.h>
bool gd_host_fs, gd_host_irq, gd_host_irq_hold, gd_host_wake, gd_host_pending,
    gd_host_active;
uint8_t gd_host_priority;
namespace {
constexpr uint32_t port_reg = 0x440, mode = 0xc, irq_reg = 0x14,
                   reset_reg = 0x10;
constexpr uint32_t enable = 1U << 31, halt = 1U << 30, flush_tx = 1U << 5,
                   flush_rx = 1U << 4;
nx_time_us_t tick, reset_start, reset_width;
bool lost_power_good, cut_final_power_sample, backfeed_final_power_sample,
    middle_voltage, good, overcurrent, foreign_vbus, hold_discharge,
    hold_channel, hold_flush, hold_force, hold_mask;
std::array<uint32_t, 0x1000U / 4U> regs;
std::deque<uint32_t> rx_status, rx_fifo, tx[2];
int unclocked, host_bank_while_device;
bool emulate_device, cut_halt_read, halt_read_armed, cut_global_read,
    global_read_armed;
unsigned setup_count, data_offset, data_length, device_address;
std::array<uint8_t, 18> device_descriptor;
uint32_t ch(unsigned n, unsigned off) {
    return 0x500U + n * 32U + off;
}
void observe_power() {
    bool high = foreign_vbus || ((GPIO_OCTL(GPIOD) & 1U) && !overcurrent) ||
                hold_discharge;
    GPIO_ISTAT(GPIOD) =
        ((high && !middle_voltage && !lost_power_good) ? 4U : 0U) |
        (overcurrent ? 0U : 2U) | (!high && !middle_voltage ? 8U : 0U);
}
void acknowledge(unsigned n, uint32_t flags, bool halted = true) {
    regs[ch(n, 8) / 4] |= flags | (halted ? 2U : 0U);
    if (halted)
        regs[ch(n, 0) / 4] &= ~(enable | halt);
}
void receive(unsigned n, const uint8_t* data, size_t bytes) {
    rx_status.push_back((2U << 17) | (static_cast<uint32_t>(bytes) << 4) | n);
    for (size_t i = 0; i < bytes; i += 4) {
        uint32_t w = 0;
        for (size_t j = 0; j < 4 && i + j < bytes; j++)
            w |= static_cast<uint32_t>(data[i + j]) << (j * 8U);
        rx_fifo.push_back(w);
    }
}
/* A full-speed device with an eight-byte EP0 forces the 18-byte
 * descriptor to cross three IN transactions and toggle DATA1/0/1. */
void answer_control_packets() {
    for (unsigned n = 0; n < 2; n++) {
        uint32_t control = regs[ch(n, 0) / 4], extent = regs[ch(n, 16) / 4];
        if (!(control & enable) || (control & halt))
            continue;
        unsigned bytes = extent & 0x7ffffU;
        unsigned pid = (extent >> 29) & 3U;
        bool in = (control & (1U << 15)) != 0;
        if (!in && tx[n].size() < (bytes + 3U) / 4U)
            continue;
        EXPECT_EQ((control >> 22U) & 127U, device_address);
        if (pid == 3U) {
            ASSERT_FALSE(in);
            ASSERT_EQ(bytes, 8U);
            uint32_t head = tx[n][0], tail = tx[n][1];
            tx[n].clear();
            data_offset = 0;
            data_length = tail >> 16;
            setup_count++;
            if (setup_count == 2U) {
                EXPECT_EQ(head, 0x00010500U);
                EXPECT_EQ(data_length, 0U);
            } else {
                EXPECT_EQ(head, 0x01000680U);
                EXPECT_EQ(data_length, setup_count == 1U ? 8U : 18U);
            }
        } else if (in && data_offset < data_length) {
            EXPECT_EQ(pid, (data_offset / 8U) % 2 ? 0U : 2U);
            unsigned count = std::min(bytes, data_length - data_offset);
            receive(n, device_descriptor.data() + data_offset, count);
            data_offset += count;
        } else {
            EXPECT_EQ(pid, 2U);
            EXPECT_EQ(data_offset, data_length);
            if (in) {
                EXPECT_EQ(setup_count, 2U);
                receive(n, nullptr, 0);
                device_address = 1U;
            } else
                EXPECT_EQ(bytes, 0U);
        }
        acknowledge(n, 1U);
    }
}
class GdHost : public testing::Test {
  protected:
    nx_gd32_usb_host_t h{};
    nx_gd32_usb_host_config_t f{
        200000, 1000, 0,      128, 96, 96, NX_USB_CORE_HS_INTERNAL_FS,
        5,      2,    nullptr};
    nx_usb_host_port_t port{&nx_gd32_usb_host_ops, &h};
    static void SetUpTestSuite() {
        for (auto p : {0x40020000U, 0x40013000U}) {
            auto* base = reinterpret_cast<void*>(static_cast<uintptr_t>(p));
            ASSERT_EQ(mmap(base, p == 0x40020000U ? 0x5000 : 0x1000,
                           PROT_READ | PROT_WRITE,
                           MAP_FIXED_NOREPLACE | MAP_PRIVATE | MAP_ANONYMOUS,
                           -1, 0),
                      base);
        }
    }
    static void TearDownTestSuite() {
        munmap(reinterpret_cast<void*>(0x40020000U), 0x5000);
        munmap(reinterpret_cast<void*>(0x40013000U), 0x1000);
    }
    void SetUp() override {
        memset(reinterpret_cast<void*>(0x40020000U), 0, 0x5000);
        memset(reinterpret_cast<void*>(0x40013000U), 0, 0x1000);
        regs = {};
        regs[reset_reg / 4] = enable;
        regs[0x2c / 4] = 0x10080U;
        rx_status.clear();
        rx_fifo.clear();
        tx[0].clear();
        tx[1].clear();
        gd_host_irq = gd_host_irq_hold = gd_host_wake = gd_host_pending =
            gd_host_active = false;
        good = true;
        lost_power_good = false;
        gd_host_fs = middle_voltage = cut_final_power_sample =
            backfeed_final_power_sample = false;
        overcurrent = foreign_vbus = hold_discharge = hold_channel =
            hold_flush = hold_force = hold_mask = false;
        emulate_device = cut_halt_read = halt_read_armed = cut_global_read =
            global_read_armed = false;
        setup_count = data_offset = data_length = device_address = 0;
        device_descriptor = {18, 1, 0, 2, 0, 0, 0, 8, 1,
                             4,  2, 3, 0, 1, 0, 0, 0, 1};
        tick = 1;
        reset_start = reset_width = 0;
        gd_host_priority = 11;
        unclocked = host_bank_while_device = 0;
        observe_power();
    }
    void select_fs() {
        gd_host_fs = true;
        f.core = NX_USB_CORE_FS;
        regs[mode / 4] = 0xa80U;
        regs[reset_reg / 4] = 0;
    }
    nx_result_t start() {
        return nx_gd32_usb_host_configure(&h, &f);
    }
    nx_result_t stop() {
        nx_result_t r = NX_ERROR_BUSY;
        for (unsigned i = 0; i < 4 && r == NX_ERROR_BUSY; i++) {
            r = nx_gd32_usb_host_close(&h);
            tick += 30000;
            observe_power();
        }
        return r;
    }
    void connect() {
        regs[port_reg / 4] |= 1U | (1U << 17);
        ASSERT_EQ(nx_usb_host_reset(&port, tick + 25000), NX_SUCCESS);
        EXPECT_GE(reset_width, 10000U);
        nx_usb_host_state_t s{};
        ASSERT_EQ(nx_usb_host_state(&port, &s), NX_SUCCESS);
        ASSERT_TRUE(s.port_enabled);
    }
    void pipes() {
        nx_usb_host_pipe_t a{64, 0, 0, NX_USB_HOST_FULL_SPEED,
                             NX_USB_HOST_CONTROL};
        ASSERT_EQ(nx_usb_host_open(&port, 0, &a), NX_SUCCESS);
        a.endpoint_address = 128;
        ASSERT_EQ(nx_usb_host_open(&port, 1, &a), NX_SUCCESS);
    }
};
} /* namespace */
extern "C" bool nx_gd32_pll240_ready(void) {
    return good;
}
extern "C" bool nx_gd32_system_ready(void) {
    return good;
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
    observe_power();
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    observe_power();
    return tick++;
}
extern "C" uint32_t nx_gd_host_power_sample(void) {
    EXPECT_NE(RCU_AHB1EN & RCU_AHB1EN_PDEN, 0U);
    EXPECT_EQ(RCU_AHB1RST & RCU_AHB1RST_PDRST, 0U);
    if (!(GPIO_CTL(GPIOD) & 3U) && !(RCU_AHB2EN & RCU_AHB2EN_USBFSEN)) {
        if (cut_final_power_sample) {
            cut_final_power_sample = false;
            RCU_AHB1EN &= ~RCU_AHB1EN_PDEN;
        }
        if (backfeed_final_power_sample) {
            backfeed_final_power_sample = false;
            middle_voltage = true;
            observe_power();
        }
    }
    return GPIO_ISTAT(GPIOD);
}
static bool model_gated(uintptr_t base) {
    EXPECT_EQ(base, gd_host_fs ? 0x50000000U : 0x40040000U);
    return gd_host_fs ? !(RCU_AHB2EN & RCU_AHB2EN_USBFSEN) ||
                            (RCU_AHB2RST & RCU_AHB2RST_USBFSRST)
                      : !(RCU_AHB1EN & RCU_AHB1EN_USBHSEN) ||
                            (RCU_AHB1RST & RCU_AHB1RST_USBHSRST);
}
extern "C" uint32_t nx_gd_host_model_read(uintptr_t base, uint32_t off) {
    observe_power();
    if ((halt_read_armed && off == ch(0, 0)) ||
        (global_read_armed && off == 0x8U)) {
        halt_read_armed = global_read_armed = false;
        if (gd_host_fs)
            RCU_AHB2EN &= ~RCU_AHB2EN_USBFSEN;
        else
            RCU_AHB1EN &= ~RCU_AHB1EN_USBHSEN;
        return 0;
    }
    if (model_gated(base)) {
        unclocked++;
        return 0;
    }
    if (off >= 0x400U && off < 0x800U && !(regs[irq_reg / 4] & 1U)) {
        host_bank_while_device++;
        return 0;
    }
    if (off == 0x14U) {
        if (emulate_device)
            answer_control_packets();
        return regs[off / 4] | (rx_status.empty() ? 0U : 16U);
    }
    if (off == 0x20U) {
        if (rx_status.empty())
            return 0;
        auto v = rx_status.front();
        rx_status.pop_front();
        return v;
    }
    if (off == 0x1000U) {
        if (rx_fifo.empty())
            return 0;
        auto v = rx_fifo.front();
        rx_fifo.pop_front();
        return v;
    }
    return regs[off / 4];
}
extern "C" void nx_gd_host_model_write(uintptr_t base, uint32_t off,
                                       uint32_t value) {
    observe_power();
    if (model_gated(base)) {
        unclocked++;
        return;
    }
    if (off >= 0x400U && off < 0x800U && !(regs[irq_reg / 4] & 1U)) {
        host_bank_while_device++;
        return;
    }
    if (gd_host_fs) {
        if (off == mode) {
            EXPECT_EQ(value & ~(3U << 29), 0xa80U);
        }
        if (off == 8U) {
            EXPECT_EQ(value & (1U << 5), 0U);
        }
        if (off == ch(0, 8) || off == ch(0, 12) || off == ch(1, 8) ||
            off == ch(1, 12)) {
            EXPECT_EQ(value & ((1U << 2) | (1U << 6)), 0U);
        }
    }
    if (off == ch(0, 12) && !value && hold_mask)
        return;
    if (off == ch(0, 12) && !value && cut_halt_read) {
        cut_halt_read = false;
        halt_read_armed = true;
    }
    if (off == 0x8U && !value && cut_global_read) {
        cut_global_read = false;
        global_read_armed = true;
    }
    if (off == reset_reg) {
        regs[off / 4] = (gd_host_fs ? 0U : enable) |
                        (hold_flush ? (value & (flush_rx | flush_tx)) : 0U);
        return;
    }
    if (off == mode) {
        regs[off / 4] = value;
        if (!hold_force) {
            if (value & (1U << 29))
                regs[irq_reg / 4] |= 1U;
            else
                regs[irq_reg / 4] &= ~1U;
        }
        return;
    }
    if (off == irq_reg) {
        regs[off / 4] &= ~(value & ~1U);
        return;
    }
    if (off == port_reg) {
        if (gd_host_fs && (value & (1U << 12)) &&
            !(regs[off / 4] & (1U << 12))) {
            EXPECT_EQ(GPIO_ISTAT(GPIOD) & 14U, 6U);
        }
        uint32_t prev = regs[off / 4];
        uint32_t rw = (1U << 12) | (1U << 8) | (1U << 7) | (1U << 6);
        regs[off / 4] = (prev & ~rw) | (value & rw);
        regs[off / 4] &= ~(value & 10U);
        if ((value & (1U << 8)) && !(prev & (1U << 8))) {
            reset_start = tick;
            regs[off / 4] &= ~4U;
        }
        if (!(value & (1U << 8)) && (prev & (1U << 8))) {
            reset_width = tick - reset_start;
            regs[off / 4] |= 4U | 8U;
        }
        return;
    }
    if (off >= 0x1000U) {
        uint32_t n = off / 0x1000U - 1U;
        if (n < 2U)
            tx[n].push_back(value);
        return;
    }
    for (unsigned n = 0; n < 2; n++) {
        if (off == ch(n, 8)) {
            regs[off / 4] &= ~value;
            return;
        }
        if (off == ch(n, 0)) {
            regs[off / 4] = value;
            if ((value & (enable | halt)) == (enable | halt) && !hold_channel)
                acknowledge(n, 0);
            return;
        }
    }
    regs[off / 4] = value;
}
TEST_F(GdHost,
       ControlSetupDataAndStatusObserveChannelHaltBeforePacketReclamation) {
    ASSERT_EQ(start(), NX_SUCCESS);
    EXPECT_TRUE(gd_host_irq);
    EXPECT_EQ(GPIO_OCTL(GPIOD) & 1U, 1U);
    connect();
    pipes();
    uint8_t data[64] = {0x80, 6, 0, 1, 0, 0, 18, 0};
    nx_usb_host_request_t q{};
    nx_request_initialize(&q.base);
    ASSERT_EQ(nx_usb_host_prepare(&q, data, 64, 8, true, false, tick + 4000),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_host_submit(&port, 0, &q), NX_SUCCESS);
    ASSERT_EQ(tx[0].size(), 2U);
    EXPECT_EQ(tx[0][0], 0x01000680U);
    EXPECT_EQ(regs[ch(0, 16) / 4] >> 29, 3U);
    hold_channel = true;
    acknowledge(0, 1U, false);
    nx_gd32_usb_host_irq(&h);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_DRAINING);
    acknowledge(0, 0);
    nx_gd32_usb_host_irq(&h);
    size_t count;
    nx_result_t wire;
    ASSERT_EQ(nx_request_result(&q.base, &wire, &count), NX_SUCCESS);
    EXPECT_EQ(wire, NX_SUCCESS);
    EXPECT_EQ(count, 8U);
    ASSERT_EQ(nx_usb_host_prepare(&q, data, 64, 18, false, true, tick + 4000),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_host_submit(&port, 1, &q), NX_SUCCESS);
    uint8_t reply[18] = {18, 1, 0, 2, 2, 0, 0, 64};
    receive(1, reply, 18);
    acknowledge(1, 1U);
    nx_gd32_usb_host_irq(&h);
    ASSERT_EQ(nx_request_result(&q.base, &wire, &count), NX_SUCCESS);
    EXPECT_EQ(wire, NX_SUCCESS);
    EXPECT_EQ(count, 18U);
    EXPECT_EQ(data[7], 64U);
    ASSERT_EQ(nx_usb_host_prepare(&q, data, 64, 0, false, true, tick + 4000),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_host_submit(&port, 0, &q), NX_SUCCESS);
    acknowledge(0, 1U);
    nx_gd32_usb_host_irq(&h);
    ASSERT_EQ(nx_request_result(&q.base, &wire, &count), NX_SUCCESS);
    EXPECT_EQ(wire, NX_SUCCESS);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(GPIO_OCTL(GPIOD) & 1U, 0U);
    EXPECT_EQ(RCU_AHB1EN, 0U);
    EXPECT_EQ(gd_host_priority, 11U);
    EXPECT_EQ(unclocked, 0);
    EXPECT_EQ(host_bank_while_device, 0);
}
TEST_F(GdHost,
       LateInPacketAfterChannelHaltAndOversizeNeverReuseOrOverwriteTheLoan) {
    ASSERT_EQ(start(), NX_SUCCESS);
    connect();
    pipes();
    uint8_t buf[65];
    memset(buf, 0xcc, sizeof(buf));
    nx_usb_host_request_t q{};
    nx_request_initialize(&q.base);
    ASSERT_EQ(nx_usb_host_prepare(&q, buf, 64, 8, false, true, tick + 5000),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_host_submit(&port, 1, &q), NX_SUCCESS);
    acknowledge(1, 1);
    nx_gd32_usb_host_irq(&h);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_DRAINING);
    uint8_t short_reply[] = {1, 2, 3};
    receive(1, short_reply, 3);
    nx_gd32_usb_host_irq(&h);
    size_t n = 0;
    nx_result_t wire;
    ASSERT_EQ(nx_request_result(&q.base, &wire, &n), NX_SUCCESS);
    EXPECT_EQ(wire, NX_SUCCESS);
    EXPECT_EQ(n, 3U);
    EXPECT_EQ(buf[2], 3U);
    uint8_t over[65] = {0};
    ASSERT_EQ(nx_usb_host_prepare(&q, buf, 64, 64, false, true, tick + 5000),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_host_submit(&port, 1, &q), NX_SUCCESS);
    receive(1, over, 65);
    acknowledge(1, 1);
    nx_gd32_usb_host_irq(&h);
    ASSERT_EQ(nx_request_result(&q.base, &wire, &n), NX_SUCCESS);
    EXPECT_EQ(wire, NX_ERROR_OVERFLOW);
    EXPECT_EQ(n, 0U);
    EXPECT_EQ(buf[64], 0xcc);
    EXPECT_TRUE(rx_fifo.empty());
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(
    GdHost,
    RefusedFifoDrainQuarantinesCopiedSetupAndNakOrStallIsNeverImplicitlyRetried) {
    ASSERT_EQ(start(), NX_SUCCESS);
    connect();
    pipes();
    uint8_t bytes[8] = {0};
    nx_usb_host_request_t q{};
    nx_request_initialize(&q.base);
    for (bool stalled : {false, true}) {
        ASSERT_EQ(
            nx_usb_host_prepare(&q, bytes, 8, 8, true, false, tick + 5000),
            NX_SUCCESS);
        ASSERT_EQ(nx_usb_host_submit(&port, 0, &q), NX_SUCCESS);
        hold_flush = true;
        acknowledge(0, 1U << (stalled ? 3U : 4U));
        nx_gd32_usb_host_irq(&h);
        EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_DRAINING);
        tick += 2000;
        (void)nx_usb_host_service(&port);
        EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_QUARANTINED);
        EXPECT_EQ(nx_usb_host_close(&port, 0), NX_ERROR_BUSY);
        hold_flush = false;
        (void)nx_usb_host_service(&port);
        nx_result_t wire;
        size_t n;
        ASSERT_EQ(nx_request_result(&q.base, &wire, &n), NX_SUCCESS);
        EXPECT_EQ(wire, stalled ? NX_ERROR_PERMISSION : NX_ERROR_NACK);
        EXPECT_EQ(n, 0U);
        EXPECT_EQ(tx[0].size(), stalled ? 4U : 2U);
    }
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(GdHost,
       ForeignVbusWakeAndDefaultDeviceRoleDoNotGrantTheHostRegisterWindow) {
    foreign_vbus = true;
    observe_power();
    ASSERT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(GPIO_OCTL(GPIOD) & 1U, 0U);
    EXPECT_FALSE(h.io.gate);
    EXPECT_EQ(stop(), NX_SUCCESS);
    foreign_vbus = false;
    observe_power();
    gd_host_wake = true;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(RCU_AHB1EN, 0U);
    gd_host_wake = false;
    hold_force = true;
    EXPECT_EQ(start(), NX_ERROR_STATE);
    EXPECT_EQ(host_bank_while_device, 0);
    EXPECT_EQ(GPIO_OCTL(GPIOD) & 1U, 0U);
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB1EN, 0U);
}
TEST_F(GdHost,
       UlpiFreezeRetainsRequestAndPowerOffWaitsForARealPostSwitchDischarge) {
    f.core = NX_USB_CORE_HS_ULPI;
    f.ulpi_clock_hz = 60000000;
    ASSERT_EQ(start(), NX_SUCCESS);
    EXPECT_NE(RCU_AHB1EN & (1U << 30), 0U);
    EXPECT_EQ((GPIO_AFSEL1(GPIOB) >> 20) & 15U, 10U);
    connect();
    pipes();
    nx_usb_host_request_t q{};
    nx_request_initialize(&q.base);
    uint8_t data[64] = {0};
    ASSERT_EQ(nx_usb_host_prepare(&q, data, 64, 8, false, true, tick + 5000),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_host_submit(&port, 1, &q), NX_SUCCESS);
    RCU_AHB1EN &= ~(1U << 30);
    EXPECT_EQ(nx_usb_host_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_DRAINING);
    tick += 2000U;
    EXPECT_EQ(nx_usb_host_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(h.request, &q);
    EXPECT_EQ(nx_usb_host_stop(&port), NX_ERROR_BUSY);
    EXPECT_TRUE(h.io.gate);
    EXPECT_EQ(unclocked, 0);
    RCU_AHB1EN |= 1U << 30;
    hold_discharge = true;
    acknowledge(1, 0);
    (void)nx_usb_host_service(&port);
    gd_host_irq_hold = true;
    EXPECT_EQ(nx_usb_host_stop(&port), NX_ERROR_BUSY);
    EXPECT_TRUE(h.io.gate);
    gd_host_irq_hold = false;
    EXPECT_EQ(nx_usb_host_stop(&port), NX_ERROR_BUSY);
    EXPECT_TRUE(h.io.gate);
    hold_discharge = false;
    observe_power();
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB1EN, 0U);
}
TEST_F(
    GdHost,
    OvercurrentCutsTheExternalSwitchAndInsufficientResetBudgetHasNoPortEffect) {
    ASSERT_EQ(start(), NX_SUCCESS);
    regs[port_reg / 4] |= 1U << 0;
    auto old = regs[port_reg / 4];
    EXPECT_EQ(nx_usb_host_reset(&port, tick + 9000), NX_ERROR_TIMEOUT);
    EXPECT_EQ(old, regs[port_reg / 4]);
    overcurrent = true;
    observe_power();
    EXPECT_EQ(nx_usb_host_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(GPIO_OCTL(GPIOD) & 1U, 0U);
    EXPECT_TRUE(h.state.closing);
    EXPECT_EQ(stop(), NX_SUCCESS);
}

TEST_F(GdHost, PublicDescriptorProbeUsesAssignedAddressAndAlternatingDataPids) {
    ASSERT_EQ(start(), NX_SUCCESS);
    regs[port_reg / 4] |= 1U | (1U << 17);
    emulate_device = true;
    ASSERT_EQ(gd_host_read_descriptor(&port), NX_SUCCESS);
    EXPECT_EQ(setup_count, 3U);
    EXPECT_EQ(device_address, 1U);
    EXPECT_EQ(data_offset, 18U);
    EXPECT_GE(reset_width, 10000U);
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB1EN, 0U);
}

TEST_F(GdHost, UnreadableOrReassertedVbusDuringRoleDelayRetainsPortOwnership) {
    ASSERT_EQ(start(), NX_SUCCESS);
    EXPECT_EQ(nx_usb_host_stop(&port), NX_ERROR_BUSY);
    EXPECT_NE(h.role_until, 0U);
    EXPECT_EQ(GPIO_OCTL(GPIOD) & 1U, 0U);
    tick += 30000;
    RCU_AHB1EN &= ~RCU_AHB1EN_PDEN;
    EXPECT_EQ(nx_usb_host_stop(&port), NX_ERROR_BUSY);
    EXPECT_TRUE(h.io.gate);
    RCU_AHB1EN |= RCU_AHB1EN_PDEN;
    foreign_vbus = true;
    observe_power();
    EXPECT_EQ(nx_usb_host_stop(&port), NX_ERROR_BUSY);
    EXPECT_TRUE(h.io.gate);
    foreign_vbus = false;
    observe_power();
    EXPECT_EQ(stop(), NX_SUCCESS);
}

TEST_F(GdHost, RefusedChannelMaskQuarantinesTheHaltedPacketUntilReadback) {
    ASSERT_EQ(start(), NX_SUCCESS);
    connect();
    pipes();
    uint8_t setup[8] = {};
    nx_usb_host_request_t q{};
    nx_request_initialize(&q.base);
    ASSERT_EQ(nx_usb_host_prepare(&q, setup, sizeof(setup), 8, true, false,
                                  tick + 5000U),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_host_submit(&port, 0, &q), NX_SUCCESS);
    hold_mask = true;
    acknowledge(0, 1U);
    nx_gd32_usb_host_irq(&h);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_DRAINING);
    tick += 2000U;
    (void)nx_usb_host_service(&port);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_QUARANTINED);
    EXPECT_NE(regs[ch(0, 12) / 4], 0U);
    EXPECT_EQ(h.request, &q);
    EXPECT_EQ(nx_usb_host_close(&port, 0), NX_ERROR_BUSY);
    hold_mask = false;
    (void)nx_usb_host_service(&port);
    nx_result_t wire;
    size_t count;
    ASSERT_EQ(nx_request_result(&q.base, &wire, &count), NX_SUCCESS);
    EXPECT_EQ(wire, NX_SUCCESS);
    EXPECT_EQ(count, sizeof(setup));
    EXPECT_EQ(regs[ch(0, 12) / 4], 0U);
    EXPECT_EQ(h.request, nullptr);
    EXPECT_EQ(stop(), NX_SUCCESS);
}

TEST_F(GdHost, LastChannelAndGlobalMaskReadCannotReleaseAnUnverifiedLoanOrIrq) {
    ASSERT_EQ(start(), NX_SUCCESS);
    connect();
    pipes();
    uint8_t bytes[8] = {0};
    nx_usb_host_request_t q{};
    nx_request_initialize(&q.base);
    ASSERT_EQ(nx_usb_host_prepare(&q, bytes, sizeof(bytes), 8, true, false,
                                  tick + 5000),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_host_submit(&port, 0, &q), NX_SUCCESS);
    acknowledge(0, 1U);
    cut_halt_read = true;
    EXPECT_EQ(nx_usb_host_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_DRAINING);
    EXPECT_EQ(h.request, &q);
    RCU_AHB1EN |= RCU_AHB1EN_USBHSEN;
    (void)nx_usb_host_service(&port);
    size_t n;
    nx_result_t wire;
    ASSERT_EQ(nx_request_result(&q.base, &wire, &n), NX_SUCCESS);
    EXPECT_EQ(wire, NX_ERROR_IO);
    cut_global_read = true;
    EXPECT_EQ(nx_usb_host_stop(&port), NX_ERROR_BUSY);
    EXPECT_TRUE(h.irq);
    RCU_AHB1EN |= RCU_AHB1EN_USBHSEN;
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_FALSE(h.irq);
}

TEST_F(GdHost, FsUsesDedicatedClockPadsAndVectorWithAnotherHsOwnerPresent) {
    select_fs();
    RCU_AHB1EN |= RCU_AHB1EN_USBHSEN;
    EXTI_EVEN = EXTI_20;
    ASSERT_EQ(start(), NX_SUCCESS);
    ASSERT_TRUE(gd_host_irq);
    EXPECT_NE(RCU_AHB2EN & RCU_AHB2EN_USBFSEN, 0U);
    EXPECT_EQ((GPIO_AFSEL1(GPIOA) >> 12) & 255U, 0xaaU);
    EXPECT_EQ(GPIO_CTL(GPIOD) & 255U, 1U);
    EXPECT_EQ(regs[0x400 / 4] & 3U, 1U);
    regs[port_reg / 4] |= 1U | (1U << 17);
    emulate_device = true;
    ASSERT_EQ(gd_host_read_descriptor(&port), NX_SUCCESS);
    EXPECT_EQ(setup_count, 3U);
    EXPECT_EQ(device_address, 1U);
    EXPECT_EQ(data_offset, 18U);
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB2EN, 0U);
    EXPECT_EQ(RCU_AHB1EN, RCU_AHB1EN_USBHSEN);
    EXPECT_EQ(EXTI_EVEN, EXTI_20);
    EXPECT_EQ(unclocked, 0);
}
TEST_F(GdHost, FsMidlevelBusBlocksSourcingAndFinalHandoverDespitePowerGoodLow) {
    select_fs();
    middle_voltage = true;
    ASSERT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(GPIO_OCTL(GPIOD) & 1U, 0U);
    EXPECT_EQ(RCU_AHB2EN, 0U);
    EXPECT_EQ(stop(), NX_SUCCESS);
    middle_voltage = false;
    ASSERT_EQ(start(), NX_SUCCESS);
    middle_voltage = true;
    EXPECT_EQ(nx_usb_host_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(GPIO_OCTL(GPIOD) & 1U, 0U);
    EXPECT_FALSE(GPIO_ISTAT(GPIOD) & (4U | 8U));
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_TRUE(h.ever_powered);
    EXPECT_TRUE(h.io.gate);
    middle_voltage = false;
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(GdHost, FsOvercurrentAndDisconnectRetainLoanUntilHardwareHalt) {
    select_fs();
    ASSERT_EQ(start(), NX_SUCCESS);
    connect();
    pipes();
    nx_usb_host_request_t q{};
    nx_request_initialize(&q.base);
    uint8_t bytes[64] = {};
    ASSERT_EQ(nx_usb_host_prepare(&q, bytes, sizeof(bytes), 8, false, true,
                                  tick + 2000),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_host_submit(&port, 1, &q), NX_SUCCESS);
    hold_channel = true;
    regs[port_reg / 4] &= ~5U;
    regs[irq_reg / 4] |= 1U << 29;
    overcurrent = true;
    nx_usb_host_service(&port);
    EXPECT_EQ(h.request, &q);
    EXPECT_EQ(GPIO_OCTL(GPIOD) & 1U, 0U);
    EXPECT_EQ(nx_usb_host_stop(&port), NX_ERROR_BUSY);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_DRAINING);
    acknowledge(1, 0);
    (void)nx_usb_host_service(&port);
    nx_result_t wire;
    size_t count;
    ASSERT_EQ(nx_request_result(&q.base, &wire, &count), NX_SUCCESS);
    EXPECT_EQ(wire, NX_ERROR_IO);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(GdHost, FsCancelWhileClockLostWaitsForOwnWakeAndHaltReceipts) {
    select_fs();
    EXTI_PD = EXTI_18;
    ASSERT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_FALSE(h.config);
    EXTI_PD = 0;
    ASSERT_EQ(start(), NX_SUCCESS);
    connect();
    pipes();
    nx_usb_host_request_t q{};
    nx_request_initialize(&q.base);
    uint8_t bytes[8] = {};
    ASSERT_EQ(nx_usb_host_prepare(&q, bytes, sizeof(bytes), 8, true, false,
                                  tick + 2000),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_host_submit(&port, 0, &q), NX_SUCCESS);
    hold_channel = true;
    ASSERT_EQ(nx_usb_host_cancel(&port, 0, &q), NX_SUCCESS);
    RCU_AHB2EN &= ~RCU_AHB2EN_USBFSEN;
    tick += 2000U;
    EXPECT_EQ(nx_usb_host_stop(&port), NX_ERROR_BUSY);
    EXPECT_EQ(nx_request_state(&q.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(h.request, &q);
    EXPECT_EQ(unclocked, 0);
    RCU_AHB2EN |= RCU_AHB2EN_USBFSEN;
    gd_host_wake = true;
    acknowledge(0, 0);
    EXPECT_EQ(nx_usb_host_stop(&port), NX_ERROR_BUSY);
    EXPECT_EQ(h.request, &q);
    gd_host_wake = false;
    EXPECT_EQ(stop(), NX_SUCCESS);
    nx_result_t wire;
    size_t count;
    ASSERT_EQ(nx_request_result(&q.base, &wire, &count), NX_SUCCESS);
    EXPECT_EQ(wire, NX_ERROR_CANCELLED);
    EXPECT_EQ(count, 0U);
}

TEST_F(GdHost,
       FsFinalDividerSampleCannotReturnPowerPinsAfterClockLossOrBackfeed) {
    select_fs();
    ASSERT_EQ(start(), NX_SUCCESS);
    ASSERT_EQ(nx_usb_host_stop(&port), NX_ERROR_BUSY);
    tick += 30000;
    cut_final_power_sample = true;
    ASSERT_EQ(nx_usb_host_stop(&port), NX_ERROR_BUSY);
    EXPECT_FALSE(cut_final_power_sample);
    EXPECT_TRUE(h.power_pins);
    EXPECT_TRUE(h.power_gpio_gate);
    RCU_AHB1EN |= RCU_AHB1EN_PDEN;
    backfeed_final_power_sample = true;
    ASSERT_EQ(nx_usb_host_stop(&port), NX_ERROR_BUSY);
    EXPECT_FALSE(backfeed_final_power_sample);
    EXPECT_TRUE(h.power_pins);
    middle_voltage = false;
    observe_power();
    EXPECT_EQ(stop(), NX_SUCCESS);
}

TEST_F(GdHost, FsMissingPowerGoodWithdrawsEnableWithoutAdvertisingPortPower) {
    select_fs();
    lost_power_good = true;
    ASSERT_EQ(start(), NX_ERROR_TIMEOUT);
    EXPECT_EQ(GPIO_OCTL(GPIOD) & 1U, 0U);
    EXPECT_FALSE(regs[port_reg / 4] & (1U << 12));
    EXPECT_FALSE(h.state.started);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(GdHost,
       FsDisconnectDominatesSimultaneousCompletionAndStaleConnectedBit) {
    select_fs();
    ASSERT_EQ(start(), NX_SUCCESS);
    connect();
    pipes();
    nx_usb_host_request_t q{};
    nx_request_initialize(&q.base);
    uint8_t bytes[8] = {};
    ASSERT_EQ(nx_usb_host_prepare(&q, bytes, sizeof(bytes), 8, true, false,
                                  tick + 2000),
              NX_SUCCESS);
    ASSERT_EQ(nx_usb_host_submit(&port, 0, &q), NX_SUCCESS);
    acknowledge(0, 1U);
    regs[irq_reg / 4] |= 1U << 29;
    ASSERT_EQ(nx_usb_host_service(&port), NX_ERROR_BUSY);
    nx_result_t wire;
    size_t count;
    ASSERT_EQ(nx_request_result(&q.base, &wire, &count), NX_SUCCESS);
    EXPECT_EQ(wire, NX_ERROR_IO);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(GPIO_OCTL(GPIOD) & 1U, 0U);
    EXPECT_EQ(stop(), NX_SUCCESS);
}

TEST_F(GdHost, FsDamagedDischargeInputStillCutsEnableAndRetainsPort) {
    select_fs();
    ASSERT_EQ(start(), NX_SUCCESS);
    GPIO_CTL(GPIOD) |= (1U << 6);
    EXPECT_EQ(nx_usb_host_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(GPIO_OCTL(GPIOD) & 1U, 0U);
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_TRUE(h.power_pins);
    GPIO_CTL(GPIOD) &= ~(3U << 6);
    EXPECT_EQ(stop(), NX_SUCCESS);
}

TEST_F(GdHost, FsRejectsAnEnableStateWhoseRestorationCouldRepowerThePort) {
    select_fs();
    RCU_AHB1EN |= RCU_AHB1EN_PDEN;
    GPIO_CTL(GPIOD) = 2U;
    ASSERT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL(GPIOD), 2U);
    GPIO_CTL(GPIOD) = 0;
    GPIO_PUD(GPIOD) = 1U;
    ASSERT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(GPIO_PUD(GPIOD), 1U);
    EXPECT_EQ(RCU_AHB2EN, 0U);
    EXPECT_EQ(RCU_AHB1EN, RCU_AHB1EN_PDEN);
}
