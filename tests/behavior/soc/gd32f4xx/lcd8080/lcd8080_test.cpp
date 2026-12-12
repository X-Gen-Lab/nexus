/**
 * \file            lcd8080_test.cpp
 * \brief           Exercise real Mode A registers, selected addresses and
 * settled bounds \author          Nexus Team \version         1.0.0 \date
 * 2026-12-02 \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_exmc.h"
#include "lcd8080.h"
#include "model.h"
#include "nexus/arch/arch.h"
#include <array>
#include <gtest/gtest.h>
#include <map>
#include <sys/mman.h>
#include <vector>
MPU_Type nx_test_exmc_mpu{};
namespace {
constexpr uintptr_t ram = 0x20027000;
constexpr uintptr_t optional_ram = 0x20060000;
constexpr uint32_t command = 0x68000000, data = 0x68020000;
std::map<uint32_t, uint32_t> regs;
std::vector<std::pair<uint32_t, uint16_t>> writes;
std::vector<uint32_t> reads;
nx_time_us_t tick;
bool in_irq, clock_on;
class Lcd8080 : public testing::Test {
  protected:
    nx_gd_exmc_t s{};
    std::array<nx_gd_exmc_pin_t, 20> pins{};
    nx_gd_lcd_config_t config{
        {pins.data(), pins.size(), command, 0x20002, {8, 1, 8, 3}},
        data,
        {3, 1, 3, 3}};
    nx_parallel16_endpoint_t panel{&nx_gd_lcd_ops, &s};
    nx_external_bus_port_t ext{&nx_gd_exmc_ops, &s};
    uint16_t* words = reinterpret_cast<uint16_t*>(ram);
    size_t* done = reinterpret_cast<size_t*>(ram + 32);
    void SetUp() override {
        ASSERT_NE(
            mmap(reinterpret_cast<void*>(ram), 4096, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0),
            MAP_FAILED);
        regs.clear();
        reads.clear();
        writes.clear();
        tick = 0;
        in_irq = false;
        clock_on = true;
        EXMC_SNCTL2 = 0x30da;
        EXMC_SNTCFG2 = EXMC_SNWTCFG2 = 0x0fffffff;
        const std::array<uint32_t, 3> ports{GPIOD, GPIOE, GPIOG};
        const std::array<uint16_t, 3> masks{0xcf33, 0xff80, 0x400};
        size_t n = 0;
        for (size_t i = 0; i < ports.size(); ++i)
            for (uint8_t p = 0; p < 16U; ++p)
                if (masks[i] & (1U << p))
                    pins[n++] = {ports[i], p};
        ASSERT_EQ(n, 20U);
    }
    void TearDown() override {
        munmap(reinterpret_cast<void*>(ram), 4096);
    }
    nx_result_t open() {
        return nx_gd_lcd_prepare(&s, &config);
    }
};
TEST_F(Lcd8080, LostAlternateFunctionRefusesNewAccessBeforeBusActivity) {
    ASSERT_EQ(open(), NX_SUCCESS);
    GPIO_AFSEL1(GPIOG) ^= 1U << 8U;
    EXPECT_EQ(nx_parallel16_endpoint_command(&panel, 0x11, 100),
              NX_ERROR_STATE);
    EXPECT_EQ(nx_parallel16_endpoint_write(&panel, words, 1, done, 100),
              NX_ERROR_STATE);
    EXPECT_TRUE(writes.empty());
    GPIO_AFSEL1(GPIOG) ^= 1U << 8U;
    EXPECT_EQ(nx_external_bus_port_stop(&ext), NX_SUCCESS);
}
TEST_F(Lcd8080, WidthAddressStrideAndSeparateTimingReachThePublicFace) {
    ASSERT_EQ(open(), NX_SUCCESS);
    EXPECT_EQ(EXMC_SNCTL2, 0x5091U);
    EXPECT_EQ(EXMC_SNTCFG2, 0x30818U);
    EXPECT_EQ(EXMC_SNWTCFG2, 0x30313U);
    EXPECT_FALSE(RCU_AHB1EN & RCU_AHB1EN_PFEN);
    EXPECT_EQ(nx_external_bus_port_state(&ext), NX_EXTERNAL_BUS_PREPARED);
    ASSERT_EQ(nx_parallel16_endpoint_command(&panel, 0xd3, 100), NX_SUCCESS);
    ASSERT_EQ(nx_parallel16_endpoint_read(&panel, words, 4, done, 100),
              NX_SUCCESS);
    EXPECT_EQ(*done, 4U);
    EXPECT_EQ(reads, (std::vector<uint32_t>{data, data, data, data}));
    ASSERT_EQ(nx_parallel16_endpoint_write(&panel, words, 4, done, 100),
              NX_SUCCESS);
    EXPECT_EQ(writes.front(), std::make_pair(command, (uint16_t)0xd3));
    EXPECT_EQ(writes.back(), std::make_pair(data, (uint16_t)4));
    EXPECT_EQ(nx_external_bus_port_stop(&ext), NX_SUCCESS);
    EXPECT_EQ(EXMC_SNCTL2, 0x30daU);
    EXPECT_EQ(EXMC_SNWTCFG2, 0x0fffffffU);
}
TEST_F(Lcd8080, TimeoutReturnsExactCompletedPrefixWithoutLaterWrites) {
    ASSERT_EQ(open(), NX_SUCCESS);
    for (unsigned i = 0; i < 6; ++i)
        words[i] = (uint16_t)(0xf800 + i);
    ASSERT_EQ(nx_parallel16_endpoint_write(&panel, words, 6, done, 4),
              NX_ERROR_TIMEOUT);
    ASSERT_EQ(*done, 3U);
    ASSERT_EQ(writes.size(), 3U);
    EXPECT_EQ(writes[2].second, 0xf802);
    words[2] = 0;
    EXPECT_EQ(nx_external_bus_port_stop(&ext), NX_SUCCESS);
    EXPECT_EQ(writes.size(), 3U);
    EXPECT_EQ(writes[2].second, 0xf802);
}
TEST_F(Lcd8080, InvalidAliasesAndClockOrIrqRejectBeforeTheNextBusCycle) {
    ASSERT_EQ(open(), NX_SUCCESS);
    *done = 49;
    EXPECT_EQ(nx_parallel16_endpoint_read(
                  &panel, words, 2, reinterpret_cast<size_t*>(words), 100),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_parallel16_endpoint_read(&panel, words, 76801, done, 100),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_parallel16_endpoint_read(
                  &panel, reinterpret_cast<uint16_t*>(data), 1, done, 100),
              NX_ERROR_INVALID);
    EXPECT_EQ(*done, 49U);
    in_irq = true;
    EXPECT_EQ(nx_parallel16_endpoint_command(&panel, 0x2c, 100),
              NX_ERROR_CONTEXT);
    in_irq = false;
    clock_on = false;
    EXPECT_EQ(nx_parallel16_endpoint_command(&panel, 0x2c, 100),
              NX_ERROR_STATE);
    EXPECT_TRUE(writes.empty());
    EXPECT_TRUE(reads.empty());
}
TEST_F(Lcd8080, OptionalUnselectedRamIsRejectedBeforeBusAccess) {
    ASSERT_EQ(open(), NX_SUCCESS);
    auto* buffer = static_cast<uint16_t*>(mmap(
        reinterpret_cast<void*>(optional_ram), 4096, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0));
    ASSERT_NE(buffer, MAP_FAILED);
    *done = 17;
    EXPECT_EQ(nx_parallel16_endpoint_read(&panel, buffer, 1, done, 100),
              NX_ERROR_INVALID);
    EXPECT_TRUE(reads.empty());
    EXPECT_EQ(*done, 17U);
    EXPECT_EQ(munmap(buffer, 4096), 0);
}
TEST_F(Lcd8080, ActiveSdramAndAlteredSplitTimingRetainTheOwner) {
    EXMC_SDCTL0 = EXMC_SDCTL_SDCLK;
    EXPECT_EQ(open(), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd_exmc_stop(&s), NX_SUCCESS);
    EXMC_SDCTL0 = 0;
    ASSERT_EQ(open(), NX_SUCCESS);
    EXMC_SNWTCFG2 = 0;
    EXPECT_EQ(nx_parallel16_endpoint_command(&panel, 0x11, 100),
              NX_ERROR_STATE);
    EXPECT_NE(nx_external_bus_port_stop(&ext), NX_SUCCESS);
    EXPECT_TRUE(RCU_AHB3EN & RCU_AHB3EN_EXMCEN);
    EXMC_SNWTCFG2 = 0x30313U;
    EXPECT_EQ(nx_external_bus_port_stop(&ext), NX_SUCCESS);
    EXPECT_TRUE(writes.empty());
}
TEST_F(Lcd8080, WrongBoardDCLineAndWriteTimingNeverAcquireClocks) {
    config.data_address = command + (1U << 16);
    EXPECT_EQ(open(), NX_ERROR_INVALID);
    config.data_address = data;
    config.write.data_setup = 8;
    EXPECT_EQ(open(), NX_ERROR_INVALID);
    EXPECT_EQ(RCU_AHB3EN, 0U);
    EXPECT_EQ(RCU_AHB1EN, 0U);
}
} /* namespace */
extern "C" volatile uint32_t* nx_test_exmc_register(uint32_t a) {
    return &regs[a];
}
extern "C" uint16_t nx_test_gd_lcd_read(uint32_t a) {
    reads.push_back(a);
    return static_cast<uint16_t>(reads.size());
}
extern "C" void nx_test_gd_lcd_write(uint32_t a, uint16_t word) {
    writes.emplace_back(a, word);
}
extern "C" bool nx_gd32_system_ready(void) {
    return clock_on;
}
extern "C" bool nx_arch_in_isr(void) {
    return in_irq;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return false;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return ++tick;
}
extern "C" void nx_arch_dsb(void) {
}
