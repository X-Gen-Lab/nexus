/**
 * \file            sdram_test.cpp
 * \brief           Winbond startup, refresh ownership and original GD32 SPL
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_exmc.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_syscfg.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"
#include "sdram.h"
#include <array>
#include <gtest/gtest.h>
#include <map>
#include <vector>
MPU_Type nx_test_exmc_mpu{};
namespace {
std::map<uint32_t, uint32_t> regs;
std::vector<uint32_t> commands;
std::vector<uint64_t> times;
uint64_t tick;
bool running, pll, frozen, cmd_write, force_busy, irq;
unsigned stall_command;
const uint32_t bank_gates = 0x7cU;
class Sdram : public testing::Test {
  protected:
    nx_gd_sdram_t owner{};
    std::array<nx_gd_exmc_pin_t, 39> pins{};
    nx_gd_sdram_config_t config{pins.data(), pins.size(), 0xc0000000,
                                32U << 20U, false};
    nx_external_bus_port_t bus{&nx_gd_sdram_ops, &owner};
    nx_memory_window_port_t window{&nx_gd_sdram_window_ops, &owner};
    void SetUp() override {
        regs.clear();
        commands.clear();
        times.clear();
        tick = 0U;
        running = pll = true;
        frozen = cmd_write = force_busy = irq = false;
        stall_command = 9;
        nx_test_exmc_mpu.CTRL = 0;
        EXMC_SDCTL0 = EXMC_SDCTL1 = 0x2d0U;
        EXMC_SDTCFG0 = EXMC_SDTCFG1 = 0xfffffffU;
        RCU_AHB1EN = bank_gates | 1U;
        std::array<unsigned, 5> masks{0x000d, 0xc703, 0xff83, 0xf83f, 0x8137};
        size_t i = 0;
        for (unsigned g = 0; g < 5; ++g)
            for (uint8_t n = 0; n < 16; ++n)
                if (masks[g] & (1U << n))
                    pins[i++] = {GPIOC + g * (GPIOD - GPIOC), n};
        ASSERT_EQ(i, pins.size());
    }
    nx_result_t start() {
        return nx_gd_sdram_prepare(&owner, &config);
    }
    nx_result_t stop() {
        return nx_external_bus_port_stop(&bus);
    }
};
TEST_F(Sdram, ClockDwellEightRefreshModeAndSharedIntervalThenSelfRefresh) {
    GPIO_OCTL(GPIOE) = 0x1002U;
    GPIO_AFSEL1(GPIOG) = 0x1234U;
    GPIO_CTL(GPIOC) = 1U << 2U;
    ASSERT_EQ(start(), NX_SUCCESS);
    std::vector<uint32_t> expected{0x11, 0x12, 0xf3, 0x46014};
    EXPECT_EQ(commands, expected);
    ASSERT_EQ(times.size(), 4U);
    EXPECT_GE(times[1] - times[0], 201U);
    EXPECT_EQ(EXMC_SDTCFG0, 0x01115351U);
    EXPECT_EQ(EXMC_SDCTL0, 0x2dd9U);
    EXPECT_EQ(EXMC_SDARI, 1210U);
    EXPECT_EQ(EXMC_SDCTL1, 0x2d0U);
    EXPECT_EQ(nx_external_bus_port_state(&bus), NX_EXTERNAL_BUS_PREPARED);
    nx_memory_window_geometry_t geometry{};
    ASSERT_EQ(nx_memory_window_port_geometry(&window, &geometry), NX_SUCCESS);
    EXPECT_EQ(geometry.address, config.address);
    EXPECT_EQ(geometry.bytes, config.bytes);
    EXPECT_FALSE(geometry.startup_backing);
    ASSERT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(commands.back(), 0x15U);
    EXPECT_EQ(EXMC_SDSTAT, 2U);
    EXPECT_EQ(EXMC_SDARI, 0U);
    EXPECT_EQ(GPIO_CTL(GPIOC), 1U << 2U);
    EXPECT_EQ(GPIO_OCTL(GPIOE), 0x1002U);
    EXPECT_EQ(GPIO_AFSEL1(GPIOG), 0x1234U);
    EXPECT_EQ(RCU_AHB1EN, bank_gates | 1U);
    EXPECT_EQ(RCU_AHB3EN, 0U);
    ASSERT_EQ(start(), NX_SUCCESS);
    EXPECT_EQ(commands[6], 0x10U);
    ASSERT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Sdram, LeaseJoinsBeforeWithdrawalAndStaleCopiesCannotRelease) {
    ASSERT_EQ(start(), NX_SUCCESS);
    nx_memory_window_lease_t a{}, b{};
    ASSERT_EQ(nx_memory_window_port_acquire(&window, &a), NX_SUCCESS);
    auto copy = a;
    EXPECT_EQ(nx_memory_window_port_acquire(&window, &b), NX_ERROR_BUSY);
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_NE(nx_memory_window_port_release(&window, &copy, a.epoch),
              NX_SUCCESS);
    EXPECT_NE(nx_memory_window_port_release(&window, &a, a.epoch + 1),
              NX_SUCCESS);
    EXPECT_EQ(commands.size(), 4U);
    ASSERT_EQ(nx_memory_window_port_release(&window, &a, copy.epoch),
              NX_SUCCESS);
    ASSERT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Sdram, CpuAndScanoutAreMutuallyExclusiveUntilBusWithdrawal) {
    config.shared_graphics = true;
    nx_gd_sdram_graphics_t binding{&owner, 0, 0};
    unsigned master = 0, foreign = 0;
    nx_memory_window_lease_t loan{};
    ASSERT_EQ(start(), NX_SUCCESS);
    ASSERT_EQ(nx_gd_sdram_graphics_acquire(&binding, &master), NX_SUCCESS);
    ASSERT_EQ(nx_memory_window_port_acquire(&window, &loan), NX_SUCCESS);
    EXPECT_EQ(nx_gd_sdram_graphics_begin(&binding, &master), NX_ERROR_BUSY);
    ASSERT_EQ(nx_memory_window_port_release(&window, &loan, loan.epoch),
              NX_SUCCESS);
    ASSERT_EQ(nx_gd_sdram_graphics_begin(&binding, &master), NX_SUCCESS);
    EXPECT_EQ(nx_memory_window_port_acquire(&window, &loan), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd_sdram_graphics_release(&binding, &master), NX_ERROR_BUSY);
    ASSERT_EQ(nx_gd_sdram_graphics_fence(&binding, &master), NX_SUCCESS);
    ASSERT_EQ(commands.size(), 6U);
    EXPECT_EQ(commands[4], 0x15U);
    EXPECT_EQ(commands[5], 0x10U);
    EXPECT_GE(times[5] - times[4], 2U);
    nx_gd_sdram_graphics_end(&binding, &foreign);
    EXPECT_EQ(nx_memory_window_port_acquire(&window, &loan), NX_ERROR_BUSY);
    nx_gd_sdram_graphics_end(&binding, &master);
    ASSERT_EQ(nx_memory_window_port_acquire(&window, &loan), NX_SUCCESS);
    ASSERT_EQ(nx_memory_window_port_release(&window, &loan, loan.epoch),
              NX_SUCCESS);
    ASSERT_EQ(nx_gd_sdram_graphics_release(&binding, &master), NX_SUCCESS);
    ASSERT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Sdram, StalledParkKeepsWindowBorrowedAndResumesSameCommand) {
    config.shared_graphics = true;
    nx_gd_sdram_graphics_t binding{&owner, 0, 0};
    unsigned master = 0;
    nx_memory_window_lease_t loan{};
    ASSERT_EQ(start(), NX_SUCCESS);
    ASSERT_EQ(nx_gd_sdram_graphics_acquire(&binding, &master), NX_SUCCESS);
    ASSERT_EQ(nx_gd_sdram_graphics_begin(&binding, &master), NX_SUCCESS);
    stall_command = EXMC_SDRAM_SELF_REFRESH;
    ASSERT_EQ(nx_gd_sdram_graphics_fence(&binding, &master), NX_ERROR_TIMEOUT);
    EXPECT_EQ(commands.size(), 5U);
    nx_gd_sdram_graphics_end(&binding, &master);
    EXPECT_EQ(nx_memory_window_port_acquire(&window, &loan), NX_ERROR_BUSY);
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    stall_command = 9;
    EXMC_SDSTAT = 2;
    ASSERT_EQ(nx_gd_sdram_graphics_fence(&binding, &master), NX_SUCCESS);
    EXPECT_EQ(commands.size(), 6U);
    nx_gd_sdram_graphics_end(&binding, &master);
    ASSERT_EQ(nx_gd_sdram_graphics_release(&binding, &master), NX_SUCCESS);
    ASSERT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Sdram, ForeignRefreshAsyncBankSwappedMapPadLockAndWrongClock) {
    EXMC_SDARI = 22;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(EXMC_SDARI, 22U);
    ASSERT_EQ(stop(), NX_SUCCESS);
    EXMC_SDARI = 0;
    EXMC_SNCTL1 = 1;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(EXMC_SNCTL1, 1U);
    ASSERT_EQ(stop(), NX_SUCCESS);
    EXMC_SNCTL1 = 0;
    SYSCFG_CFG0 = SYSCFG_CFG0_EXMC_SWP;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    ASSERT_EQ(stop(), NX_SUCCESS);
    SYSCFG_CFG0 = 0;
    GPIO_LOCK(GPIOC) = GPIO_LOCK_LKK | 1U;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    ASSERT_EQ(stop(), NX_SUCCESS);
    GPIO_LOCK(GPIOC) = 0;
    pll = false;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    pll = true;
    pins[0] = pins[1];
    EXPECT_EQ(start(), NX_ERROR_INVALID);
    EXPECT_TRUE(commands.empty());
    EXPECT_EQ(RCU_AHB3EN, 0U);
    EXPECT_EQ(RCU_APB2EN, 0U);
}
TEST_F(Sdram, TimeoutDuringRefreshRetainsPadsThenCompletesExactlyOnce) {
    stall_command = EXMC_SDRAM_AUTO_REFRESH;
    ASSERT_EQ(start(), NX_ERROR_TIMEOUT);
    ASSERT_EQ(commands.size(), 3U);
    EXPECT_EQ(stop(), NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_external_bus_port_state(&bus),
              NX_EXTERNAL_BUS_CLEANUP_PENDING);
    EXPECT_EQ(commands.size(), 3U);
    EXPECT_NE(RCU_AHB3EN, 0U);
    EXPECT_NE(GPIO_CTL(GPIOG), 0U);
    stall_command = 9;
    EXMC_SDSTAT = 0;
    ASSERT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(commands.size(), 5U);
    EXPECT_EQ(commands[3], 0x46014U);
    EXPECT_EQ(commands[4], 0x15U);
}
TEST_F(Sdram, FrozenTimeCannotCompletePowerupOrDropOwnership) {
    frozen = true;
    EXPECT_EQ(start(), NX_ERROR_TIMEOUT);
    EXPECT_EQ(commands.size(), 1U);
    EXPECT_EQ(GPIO_CTL(GPIOE) & 15U, 5U);
    EXPECT_EQ(GPIO_OCTL(GPIOE) & 3U, 3U);
    EXPECT_EQ(stop(), NX_ERROR_TIMEOUT);
    EXPECT_NE(RCU_AHB3EN, 0U);
    frozen = false;
    ASSERT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Sdram, BusySelfRefreshClockLossAndRefreshErrorInvalidateNewLoans) {
    ASSERT_EQ(start(), NX_SUCCESS);
    nx_memory_window_lease_t a{};
    EXMC_SDSTAT = EXMC_SDSDAT_REIF;
    EXPECT_EQ(nx_memory_window_port_acquire(&window, &a), NX_ERROR_STATE);
    EXPECT_EQ(nx_external_bus_port_state(&bus),
              NX_EXTERNAL_BUS_CLEANUP_PENDING);
    stall_command = EXMC_SDRAM_SELF_REFRESH;
    EXPECT_EQ(stop(), NX_ERROR_TIMEOUT);
    pll = false;
    EXPECT_EQ(stop(), NX_ERROR_STATE);
    pll = true;
    EXMC_SDSTAT = 2 | EXMC_SDSDAT_REIF;
    stall_command = 9;
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(commands.size(), 5U);
}
} /* namespace */
extern "C" volatile uint32_t* nx_test_exmc_register(uint32_t address) {
    if (address == EXMC + 0x150U)
        cmd_write = true;
    return &regs[address];
}
extern "C" bool nx_gd32_system_ready(void) {
    return running;
}
extern "C" bool nx_gd32_pll240_ready(void) {
    return pll;
}
extern "C" bool nx_arch_in_isr(void) {
    return irq;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return false;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    if (!frozen)
        ++tick;
    return tick;
}
extern "C" void nx_arch_dsb(void) {
    uint32_t& bop = regs[GPIOE + 0x18U];
    GPIO_OCTL(GPIOE) = (GPIO_OCTL(GPIOE) | (bop & 65535U)) & ~(bop >> 16);
    bop = 0;
    if (cmd_write) {
        uint32_t word = regs[EXMC + 0x150U];
        uint32_t cmd = word & 7U;
        commands.push_back(word);
        times.push_back(tick);
        cmd_write = false;
        if (cmd == EXMC_SDRAM_CLOCK_ENABLE) {
            EXPECT_EQ(GPIO_OCTL(GPIOE) & 3U, 3U);
            EXPECT_EQ(GPIO_CTL(GPIOE) & 15U, 5U);
        }
        if (cmd == EXMC_SDRAM_PRECHARGE_ALL) {
            EXPECT_EQ(GPIO_CTL(GPIOE) & 15U, 10U);
        }
        if (cmd == EXMC_SDRAM_SELF_REFRESH)
            EXMC_SDSTAT = (EXMC_SDSTAT & 1U) | 2U;
        if (cmd == EXMC_SDRAM_NORMAL_OPERATION)
            EXMC_SDSTAT &= ~6U;
        if (cmd == stall_command)
            EXMC_SDSTAT |= EXMC_SDSDAT_NRDY;
    }
    if (EXMC_SDARI & 1U) {
        EXMC_SDARI &= ~1U;
        EXMC_SDSTAT &= ~1U;
    }
}
