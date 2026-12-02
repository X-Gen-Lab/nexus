/**
 * \file sqpi_test.cpp
 * \brief GD EXMC serial PSRAM command, identity, timing and window access
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_exmc.h"
#include "gd32f4xx_syscfg.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"
#include "probe.h"
#include "sqpi.h"
#include <array>
#include <cstring>
#include <gtest/gtest.h>
#include <map>
#include <sys/mman.h>
#include <vector>
MPU_Type nx_test_exmc_mpu{};
namespace {
std::map<uint32_t, uint32_t> regs;
std::vector<unsigned> issued;
uint64_t tick, last_command;
bool drop_at_fence, stall, little, stopped_time, power, corrupt_probe,
    drop_on_write;
uint8_t id[4], first_guard;
uint8_t* const ram = reinterpret_cast<uint8_t*>(0x60000000U);
class Sqpi : public testing::Test {
  protected:
    nx_gd_sqpi_t s{};
    std::array<nx_gd_exmc_pin_t, 6> pins{{{GPIOD, 3},
                                          {GPIOD, 7},
                                          {GPIOD, 14},
                                          {GPIOD, 15},
                                          {GPIOD, 0},
                                          {GPIOD, 1}}};
    nx_gd_sqpi_config_t c{pins.data(), pins.size(), 0x60000000, 0x800000, 8};
    nx_external_bus_port_t bus{&nx_gd_sqpi_ops, &s};
    nx_memory_window_port_t window{&nx_gd_sqpi_window_ops, &s};
    static void SetUpTestSuite() {
        ASSERT_EQ(mmap(ram, 0x800000, PROT_READ | PROT_WRITE,
                       MAP_FIXED_NOREPLACE | MAP_ANONYMOUS | MAP_PRIVATE, -1,
                       0),
                  ram);
    }
    static void TearDownTestSuite() {
        munmap(ram, 0x800000);
    }
    void SetUp() override {
        regs.clear();
        issued.clear();
        tick = last_command = 0;
        drop_at_fence = stall = little = stopped_time = corrupt_probe =
            drop_on_write = false;
        power = true;
        id[0] = 0x0d;
        id[1] = 0x5d;
        id[2] = 0x4f;
        id[3] = 0xbc;
        RCU_AHB1EN = RCU_AHB1EN_PDEN;
        EXMC_SNCTL0 = 0x30daU;
        EXMC_SNTCFG0 = 0x0fffffffU;
        EXMC_SINIT = 0x18010000U;
        std::memset(ram, 0x92, 0x800000);
        first_guard = 0x92;
    }
    nx_result_t start() {
        return nx_gd_sqpi_prepare(&s, &c);
    }
    nx_result_t stop() {
        return nx_gd_sqpi_stop(&s);
    }
};
} /* namespace */
extern "C" volatile uint32_t* nx_test_exmc_register(uint32_t addr) {
    return &regs[addr];
}
extern "C" bool nx_gd32_system_ready(void) {
    return power;
}
extern "C" bool nx_gd32_pll240_ready(void) {
    return power;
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
extern "C" nx_time_us_t nx_time_now_us(void) {
    return stopped_time ? tick : ++tick;
}
extern "C" void nx_arch_dsb(void) {
    if (drop_at_fence) {
        drop_at_fence = false;
        RCU_AHB3EN &= ~RCU_AHB3EN_EXMCEN;
        return;
    }
    if (!(RCU_AHB3EN & RCU_AHB3EN_EXMCEN))
        return;
    if ((EXMC_SWCMD & EXMC_SWCMD_SC) || (EXMC_SRCMD & EXMC_SRCMD_RDID)) {
        if (stall)
            return;
        EXPECT_GT(tick - last_command, 1U);
        EXPECT_GE(tick, 151U);
        uint32_t cmd = EXMC_SWCMD & EXMC_SWCMD_SC ? EXMC_SWCMD : EXMC_SRCMD;
        EXPECT_EQ((cmd >> 20U) & 3U, 1U);
        last_command = tick;
        issued.push_back(cmd & 255U);
        if (EXMC_SWCMD & EXMC_SWCMD_SC) {
            EXMC_SWCMD &= ~EXMC_SWCMD_SC;
        } else {
            EXPECT_GE(issued.size(), 3U);
            EXPECT_EQ(issued[issued.size() - 3U], 0x66U);
            EXPECT_EQ(issued[issued.size() - 2U], 0x99U);
            EXPECT_EQ(issued.back(), 0x9fU);
            unsigned length = 8U >> ((EXMC_SINIT >> 29U) & 3U);
            uint32_t word = 0;
            for (unsigned i = 0; i < length; ++i) {
                unsigned shift = little ? i : length - 1U - i;
                word |= static_cast<uint32_t>(id[i]) << (shift * 8U);
            }
            EXMC_SIDL = word;
            EXMC_SRCMD &= ~EXMC_SRCMD_RDID;
        }
    }
    if (ram[0] != first_guard && (corrupt_probe || drop_on_write)) {
        if (drop_on_write) {
            drop_on_write = false;
            RCU_AHB3EN &= ~RCU_AHB3EN_EXMCEN;
        }
        if (corrupt_probe && ram[1024] != first_guard) {
            corrupt_probe = false;
            ram[1024] ^= 0xffU;
        }
    }
}
TEST_F(Sqpi, DetectsBothIdRegisterPackingsAndUsesQuadAddressAndData) {
    for (bool reverse : {false, true}) {
        little = reverse;
        ASSERT_EQ(start(), NX_SUCCESS);
        EXPECT_EQ(issued.size(), 9U);
        EXPECT_EQ(EXMC_SNTCFG0, 7U << 20U);
        EXPECT_EQ(EXMC_SWCMD, 0x200038U);
        EXPECT_EQ(EXMC_SRCMD, 0x2600ebU);
        EXPECT_EQ(nx_external_bus_port_state(&bus), NX_EXTERNAL_BUS_PREPARED);
        EXPECT_EQ(stop(), NX_SUCCESS);
        EXPECT_EQ(EXMC_SNCTL0, 0x30daU);
        EXPECT_EQ(EXMC_SRCMD, 0U);
        EXPECT_EQ(EXMC_SWCMD, 0U);
        EXPECT_EQ(RCU_AHB3EN, 0U);
        issued.clear();
    }
}
TEST_F(Sqpi, FailedManufacturerKnownGoodDieAndDensityNeverExposeAWindow) {
    for (unsigned index = 0; index < 3; ++index) {
        uint8_t prior = id[index];
        id[index] = index == 1 ? 0x55U : 0U;
        EXPECT_EQ(start(), NX_ERROR_IO);
        nx_memory_window_lease_t loan{};
        EXPECT_NE(nx_memory_window_port_acquire(&window, &loan), NX_SUCCESS);
        EXPECT_FALSE(loan.owner);
        EXPECT_EQ(stop(), NX_SUCCESS);
        id[index] = prior;
    }
}
TEST_F(Sqpi, CommandsTimeOutWithoutRevokingAnActiveChipSelect) {
    stall = true;
    EXPECT_EQ(start(), NX_ERROR_TIMEOUT);
    EXPECT_TRUE(EXMC_SWCMD & EXMC_SWCMD_SC);
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_TRUE(s.exmc);
    EXPECT_TRUE(s.pads);
    stall = false;
    nx_arch_dsb();
    EXPECT_EQ(stop(), NX_SUCCESS);
    stopped_time = true;
    EXPECT_EQ(start(), NX_ERROR_TIMEOUT);
    EXPECT_FALSE(s.pads);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Sqpi, LossOfTheSharedDomainOrPortMuxRetainsTheOriginalLease) {
    ASSERT_EQ(start(), NX_SUCCESS);
    nx_memory_window_lease_t loan{};
    ASSERT_EQ(nx_memory_window_port_acquire(&window, &loan), NX_SUCCESS);
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    auto copy = loan;
    EXPECT_NE(nx_memory_window_port_release(&window, &copy, copy.epoch),
              NX_SUCCESS);
    GPIO_PUD(GPIOD) ^= 3U;
    EXPECT_EQ(nx_memory_window_port_release(&window, &loan, loan.epoch),
              NX_ERROR_STATE);
    EXPECT_EQ(s.loan, &loan);
    GPIO_PUD(GPIOD) ^= 3U;
    RCU_AHB3RST |= RCU_AHB3RST_EXMCRST;
    EXPECT_EQ(nx_memory_window_port_release(&window, &loan, loan.epoch),
              NX_ERROR_STATE);
    RCU_AHB3RST &= ~RCU_AHB3RST_EXMCRST;
    ASSERT_EQ(nx_memory_window_port_release(&window, &loan, loan.epoch),
              NX_SUCCESS);
    ASSERT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Sqpi, PublicProbeChecksWrapPageAndCapacityEdgesAndRestoresBytes) {
    ASSERT_EQ(start(), NX_SUCCESS);
    aps6404_probe_t probe{};
    ASSERT_EQ(aps6404_probe(&probe, &bus, &window), NX_SUCCESS);
    EXPECT_EQ(ram[0], first_guard);
    EXPECT_EQ(ram[1024], first_guard);
    EXPECT_EQ(ram[0x7fffff], first_guard);
    corrupt_probe = true;
    EXPECT_EQ(aps6404_probe(&probe, &bus, &window), NX_ERROR_IO);
    EXPECT_EQ(ram[1024], first_guard);
    EXPECT_FALSE(s.loan);
    ASSERT_EQ(stop(), NX_SUCCESS);
    EXPECT_NE(aps6404_probe(&probe, &bus, &window), NX_SUCCESS);
}
TEST_F(Sqpi, InterruptedProbeRetainsSavedBytesAndStableLoanAcrossRetry) {
    ASSERT_EQ(start(), NX_SUCCESS);
    aps6404_probe_t probe{};
    drop_on_write = true;
    EXPECT_NE(aps6404_probe(&probe, &bus, &window), NX_SUCCESS);
    EXPECT_EQ(s.loan, &probe.loan);
    EXPECT_EQ(probe.changed, 1U);
    EXPECT_NE(ram[0], first_guard);
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    RCU_AHB3EN |= RCU_AHB3EN_EXMCEN;
    EXPECT_EQ(aps6404_probe(&probe, &bus, &window), NX_ERROR_STATE);
    EXPECT_FALSE(probe.loan.owner);
    EXPECT_FALSE(s.loan);
    EXPECT_EQ(ram[0], first_guard);
    EXPECT_EQ(stop(), NX_SUCCESS);
}
TEST_F(Sqpi, ExistingSdramOrOtherBankIsNeverResetAndWrongPadIsRejected) {
    pins[0].pin = 4;
    EXPECT_EQ(start(), NX_ERROR_INVALID);
    pins[0].pin = 3;
    EXMC_SDARI = 1210;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_EQ(EXMC_SDARI, 1210U);
    EXMC_SDARI = 0;
    EXPECT_EQ(stop(), NX_SUCCESS);
    RCU_AHB3EN |= RCU_AHB3EN_EXMCEN;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_FALSE(s.config);
}
TEST_F(Sqpi, ForeignCommandAndClockLossDuringFinalFencePreserveOwnership) {
    ASSERT_EQ(start(), NX_SUCCESS);
    nx_memory_window_lease_t loan{};
    ASSERT_EQ(nx_memory_window_port_acquire(&window, &loan), NX_SUCCESS);
    drop_at_fence = true;
    EXPECT_EQ(nx_memory_window_port_release(&window, &loan, loan.epoch),
              NX_ERROR_STATE);
    EXPECT_EQ(s.loan, &loan);
    RCU_AHB3EN |= RCU_AHB3EN_EXMCEN;
    ASSERT_EQ(nx_memory_window_port_release(&window, &loan, loan.epoch),
              NX_SUCCESS);
    uint32_t saved = EXMC_SWCMD;
    EXMC_SWCMD = 0x00300002U;
    EXPECT_EQ(stop(), NX_ERROR_BUSY);
    EXPECT_EQ(EXMC_SWCMD, 0x00300002U);
    EXPECT_NE(EXMC_SNCTL0 & EXMC_SNCTL_NRBKEN, 0U);
    EXMC_SWCMD = saved;
    ASSERT_EQ(stop(), NX_SUCCESS);
    nx_memory_window_geometry_t g{};
    EXPECT_EQ(nx_memory_window_port_geometry(&window, &g), NX_ERROR_STATE);
}
