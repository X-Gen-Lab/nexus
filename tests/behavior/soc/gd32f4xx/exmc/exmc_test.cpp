/**
 * \file            exmc_test.cpp
 * \brief           Original GD32 SPL, observable bus registers and CPU leases
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "exmc.h"
#include "gd32f4xx_exmc.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_syscfg.h"
#include "nexus/arch/arch.h"
#include <array>
#include <gtest/gtest.h>
#include <map>

MPU_Type nx_test_exmc_mpu{};
namespace {
std::map<uint32_t, uint32_t> regs;
bool irq, ready, stick;
unsigned barriers;
constexpr uint32_t region = EXMC + 0x10U;
constexpr uint32_t reset = 0x30daU, timing = 0x0fffffffU;
class Sram : public testing::Test {
  protected:
    nx_gd_exmc_t state{};
    std::array<nx_gd_exmc_pin_t, 40> pins{};
    nx_gd_exmc_config_t config{
        pins.data(), pins.size(), 0x68000000, 1048576, {1, 1, 3, 1}};
    nx_external_bus_port_t bus{&nx_gd_exmc_ops, &state};
    nx_memory_window_port_t window{&nx_gd_exmc_window_ops, &state};
    void SetUp() override {
        regs.clear();
        irq = false;
        ready = true;
        stick = false;
        barriers = 0;
        nx_test_exmc_mpu.CTRL = 0;
        for (unsigned n = 0; n < 4; ++n) {
            regs[EXMC + 8 * n] = reset;
            regs[EXMC + 8 * n + 4] = timing;
            regs[EXMC + 0x104 + 8 * n] = timing;
        }
        std::array<uint16_t, 4> masks{0xff33, 0xff83, 0xf03f, 0x043f};
        size_t i = 0;
        for (unsigned g = 0; g < 4; ++g)
            for (uint8_t p = 0; p < 16; ++p)
                if (masks[g] & (1U << p))
                    pins[i++] = {GPIOD + (GPIOE - GPIOD) * g, p};
        ASSERT_EQ(i, pins.size());
    }
    nx_result_t start() {
        return nx_gd_exmc_prepare(&state, &config);
    }
    nx_result_t stop() {
        return nx_external_bus_port_stop(&bus);
    }
};
TEST_F(Sram, LostAlternateFunctionRefusesNewAccessBeforeBusActivity) {
    ASSERT_EQ(start(), NX_SUCCESS);
    GPIO_AFSEL1(GPIOG) ^= 1U << 8U;
    nx_memory_window_lease_t loan{};
    EXPECT_EQ(nx_external_bus_port_state(&bus),
              NX_EXTERNAL_BUS_CLEANUP_PENDING);
    EXPECT_EQ(nx_memory_window_port_acquire(&window, &loan), NX_ERROR_STATE);
    EXPECT_EQ(loan.owner, nullptr);
    GPIO_AFSEL1(GPIOG) ^= 1U << 8U;
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Sram,
       ProgramsOnlyRegionTwoWithoutWaitOrSdramAndRestoresSharedRegisters) {
    RCU_AHB1EN = RCU_AHB1EN_PDEN | RCU_AHB1EN_PAEN;
    RCU_APB2EN = RCU_APB2EN_SYSCFGEN;
    GPIO_OMODE(GPIOF) = 0xaaaaU;
    GPIO_AFSEL1(GPIOE) = 0xba670abc;
    GPIO_CTL(GPIOD) = 2U << (7U * 2U);
    EXMC_SNTCFG1 = 0x4632;
    ASSERT_EQ(start(), NX_SUCCESS);
    EXPECT_EQ(EXMC_SNCTL2, 0x1091U);
    EXPECT_EQ(EXMC_SNTCFG2, 0x10311U);
    EXPECT_EQ(nx_external_bus_port_state(&bus), NX_EXTERNAL_BUS_PREPARED);
    EXPECT_EQ(GPIO_CTL(GPIOG) & (3U << 20), 2U << 20);
    EXPECT_EQ(GPIO_AFSEL1(GPIOG) & (15U << 8), 12U << 8);
    GPIO_CTL(GPIOD) = (GPIO_CTL(GPIOD) & ~(3U << 14)) | (1U << 14);
    ASSERT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(EXMC_SNCTL2, reset);
    EXPECT_EQ(EXMC_SNTCFG2, timing);
    EXPECT_EQ(EXMC_SNTCFG1, 0x4632U);
    EXPECT_EQ(GPIO_OMODE(GPIOF), 0xaaaaU);
    EXPECT_EQ(GPIO_AFSEL1(GPIOE), 0xba670abcU);
    EXPECT_EQ(GPIO_CTL(GPIOD), 1U << 14);
    EXPECT_EQ(RCU_AHB1EN, RCU_AHB1EN_PDEN | RCU_AHB1EN_PAEN);
    EXPECT_EQ(RCU_APB2EN, RCU_APB2EN_SYSCFGEN);
    EXPECT_EQ(RCU_AHB3EN, 0U);
}
TEST_F(Sram, OriginalLeaseOwnsWithdrawalAndGenerationAcrossRestart) {
    ASSERT_EQ(start(), NX_SUCCESS);
    nx_memory_window_geometry_t geo{};
    nx_memory_window_lease_t loan{}, second{};
    EXPECT_EQ(nx_memory_window_port_geometry(&window, &geo), NX_SUCCESS);
    EXPECT_EQ(geo.address, config.address);
    EXPECT_EQ(geo.bytes, config.bytes);
    EXPECT_FALSE(geo.startup_backing);
    ASSERT_EQ(nx_memory_window_port_acquire(&window, &loan), NX_SUCCESS);
    const auto epoch = loan.epoch;
    auto copy = loan;
    EXPECT_EQ(nx_memory_window_port_acquire(&window, &second), NX_ERROR_BUSY);
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_NE(nx_memory_window_port_release(&window, &copy, epoch), NX_SUCCESS);
    EXPECT_NE(nx_memory_window_port_release(&window, &loan, epoch + 1U),
              NX_SUCCESS);
    EXPECT_EQ(
        nx_memory_window_port_geometry(
            &window, reinterpret_cast<nx_memory_window_geometry_t*>(&loan)),
        NX_ERROR_INVALID);
    auto before = barriers;
    ASSERT_EQ(nx_memory_window_port_release(&window, &loan, epoch), NX_SUCCESS);
    EXPECT_GT(barriers, before);
    EXPECT_EQ(loan.owner, nullptr);
    ASSERT_EQ(stop(), NX_SUCCESS);
    ASSERT_EQ(start(), NX_SUCCESS);
    ASSERT_EQ(nx_memory_window_port_acquire(&window, &loan), NX_SUCCESS);
    EXPECT_GT(loan.epoch, epoch);
    EXPECT_EQ(nx_memory_window_port_release(&window, &loan, loan.epoch),
              NX_SUCCESS);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Sram, ErratumAndNondefaultMapDoNotTouchBankOrPads) {
    for (auto edge : std::array<std::pair<uint32_t, uint32_t>, 7>{
             {{EXMC + 0x140, 1U << 11},
              {EXMC + 0x154, 240U},
              {EXMC + 0x158, 32U},
              {EXMC + 0x80, 4},
              {EXMC + 0x18, reset | 1U},
              {SYSCFG_BASE, 1U << 10},
              {GPIOG, 1U << 20}}}) {
        auto before = regs[edge.first];
        regs[edge.first] = edge.second;
        EXPECT_EQ(start(), NX_ERROR_BUSY);
        EXPECT_EQ(EXMC_SNCTL2, reset);
        EXPECT_EQ(stop(), NX_SUCCESS);
        EXPECT_EQ(regs[edge.first], edge.second);
        EXPECT_EQ(RCU_AHB3EN, 0U);
        EXPECT_EQ(RCU_AHB1EN, 0U);
        EXPECT_EQ(RCU_APB2EN, 0U);
        regs[edge.first] = before;
    }
}
TEST_F(Sram, RejectsInvalidClockContextGenerationAndDuplicatePad) {
    irq = true;
    EXPECT_EQ(start(), NX_ERROR_CONTEXT);
    irq = false;
    ready = false;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    ready = true;
    MPU->CTRL = 1;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    MPU->CTRL = 0;
    RCU_AHB3EN = 1;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    RCU_AHB3EN = 0;
    auto p = pins[0];
    pins[0] = pins[1];
    EXPECT_EQ(start(), NX_ERROR_INVALID);
    pins[0] = p;
    ASSERT_EQ(start(), NX_SUCCESS);
    nx_memory_window_lease_t loan{};
    state.epoch = UINT64_MAX;
    EXPECT_EQ(nx_memory_window_port_acquire(&window, &loan), NX_ERROR_STATE);
    state.epoch = 0;
    RCU_CFG0 = 2;
    EXPECT_EQ(nx_memory_window_port_acquire(&window, &loan), NX_ERROR_STATE);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Sram, ResetOrForeignBankAfterStartRefusesANewCpuLease) {
    ASSERT_EQ(start(), NX_SUCCESS);
    for (const auto& edge :
         std::array<std::pair<volatile uint32_t*, uint32_t>, 6>{
             {{&RCU_AHB1RST, RCU_AHB1RST_PDRST},
              {&RCU_AHB3RST, RCU_AHB3RST_EXMCRST},
              {&RCU_APB2RST, RCU_APB2RST_SYSCFGRST},
              {&EXMC_SNCTL0, EXMC_SNCTL_NRBKEN},
              {&EXMC_NPCTL1, EXMC_NPCTL_NDBKEN},
              {&EXMC_SDARI, 240U}}}) {
        const uint32_t saved = *edge.first;
        *edge.first |= edge.second;
        nx_memory_window_lease_t loan{};
        nx_memory_window_geometry_t geometry{};
        EXPECT_EQ(nx_external_bus_port_state(&bus),
                  NX_EXTERNAL_BUS_CLEANUP_PENDING);
        EXPECT_EQ(nx_memory_window_port_geometry(&window, &geometry),
                  NX_ERROR_STATE);
        EXPECT_EQ(nx_memory_window_port_acquire(&window, &loan),
                  NX_ERROR_STATE);
        EXPECT_EQ(loan.owner, nullptr);
        *edge.first = saved;
        if (loan.owner) {
            ASSERT_EQ(nx_memory_window_port_release(&window, &loan, loan.epoch),
                      NX_SUCCESS);
        }
    }
    EXPECT_EQ(state.epoch, 0U);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Sram, AForeignRefreshCannotLoseTheSharedGateDuringStop) {
    ASSERT_EQ(start(), NX_SUCCESS);
    EXMC_SDARI = 240U;
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_NE(RCU_AHB3EN & RCU_AHB3EN_EXMCEN, 0U);
    EXPECT_NE(EXMC_SNCTL2 & EXMC_SNCTL_NRBKEN, 0U);
    EXPECT_EQ(EXMC_SDARI, 240U);
    EXMC_SDARI = 0U;
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB3EN, 0U);
}
TEST_F(Sram, AStopRetryRechecksTheOtherBanksBeforeChangingRegisters) {
    ASSERT_EQ(start(), NX_SUCCESS);
    stick = true;
    ASSERT_EQ(stop(), NX_ERROR_IO);
    stick = false;
    EXMC_NPCTL1 = EXMC_NPCTL_NDBKEN;
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_NE(RCU_AHB3EN & RCU_AHB3EN_EXMCEN, 0U);
    EXPECT_NE(EXMC_SNCTL2 & EXMC_SNCTL_NRBKEN, 0U);
    EXMC_NPCTL1 = 0U;
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Sram, UnconfirmedDisableRetainsPadsAndGateForExplicitRetry) {
    ASSERT_EQ(start(), NX_SUCCESS);
    stick = true;
    EXPECT_EQ(stop(), NX_ERROR_IO);
    EXPECT_EQ(nx_external_bus_port_state(&bus),
              NX_EXTERNAL_BUS_CLEANUP_PENDING);
    EXPECT_NE(RCU_AHB3EN & RCU_AHB3EN_EXMCEN, 0U);
    EXPECT_NE(GPIO_CTL(GPIOG) & (3U << 20), 0U);
    stick = false;
    EXPECT_EQ(stop(), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB3EN, 0U);
}
} /* namespace */
extern "C" volatile uint32_t* nx_test_exmc_register(uint32_t address) {
    return &regs[address];
}
extern "C" bool nx_gd32_system_ready(void) {
    return ready;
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
    ++barriers;
    if (stick)
        regs[region] |= 1U;
}
