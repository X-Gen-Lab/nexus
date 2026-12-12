/**
 * \file            flash_test.cpp
 * \brief           GD32F403 physical FMC boundaries and pulse ownership
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "drivers/flash/flash.h"
#include "gd32f403_fmc.h"
#include "gd32f403_timer.h"
#include "nexus/arch/arch.h"
#include "system.h"
}
#include <array>
#include <cstdlib>
#include <cstring>
#include <gtest/gtest.h>
alignas(4) uint8_t gd_flash_model_array[1024U * 1024U];
uint32_t gd_flash_density, gd_flash_image_end;
bool gd_flash_mcu_quiet;
namespace {
constexpr uint32_t base = 0x08000000U, code = 256U * 1024U, bank = 2U * code;
std::array<uint32_t, 0x30000U / 4U> regs;
uint32_t mask, now, wraps, ticks, operation, word, duration, unlocks[2],
    locks[2], pulses, bank1_reads;
bool erasing, deny_lock, sticky_busy, sticky_update;
nx_gd403_flash_state_t* fault_owner;
class F403Flash : public testing::Test {
  protected:
    nx_flash_erase_span_t spans[2] = {{0, 2048U, 256U}, {bank, 4096U, 128U}};
    nx_flash_geometry_t geometry{base, bank * 2U, 4, spans, 2, 0};
    nx_gd403_flash_state_t state{};
    nx_flash_port_t port{&nx_gd403_flash_ops, &state};
    void SetUp() override {
        regs.fill(0U);
        std::memset(gd_flash_model_array, 0xff, sizeof gd_flash_model_array);
        gd_flash_density = 1024U;
        gd_flash_image_end = base + 255U;
        gd_flash_mcu_quiet = true;
        mask = now = wraps = ticks = operation = word = pulses = bank1_reads =
            0U;
        unlocks[0] = unlocks[1] = locks[0] = locks[1] = 0;
        duration = 3;
        erasing = deny_lock = sticky_busy = sticky_update = false;
        FMC_CTL0 = FMC_CTL0_LK;
        FMC_CTL1 = FMC_CTL1_LK;
        FMC_WP = UINT32_MAX;
        bank1_reads = 0;
    }
    void prepare() {
        ASSERT_EQ(nx_gd403_flash_prepare(&state, &geometry, 3300), NX_SUCCESS);
    }
};
} /* namespace */
TEST_F(F403Flash, SmallerDensityDoesNotAccessBankOneAndReadOnlyCannotWrite) {
    gd_flash_density = 256;
    geometry.size = code;
    geometry.erase_span_count = 1;
    spans[0].count = 128;
    ASSERT_EQ(nx_gd403_flash_read_only_prepare(&state, &geometry), NX_SUCCESS);
    nx_flash_port_t ro{&nx_gd403_flash_read_only_ops, &state};
    uint32_t out = 0;
    EXPECT_EQ(nx_flash_port_read(&ro, code - 4, &out, 4), NX_SUCCESS);
    EXPECT_EQ(out, UINT32_MAX);
    EXPECT_EQ(nx_flash_port_program(&ro, code - 4, &out, 4, 100),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_gd403_flash_read_only_close(&state), NX_SUCCESS);
    EXPECT_EQ(nx_gd403_flash_prepare(&state, &geometry, 3300),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(bank1_reads, 0U);
    EXPECT_EQ(pulses, 0U);
}
TEST_F(F403Flash, CodeImageCrossBankAndProtectionRejectBeforeAnyUnlock) {
    prepare();
    uint32_t input = 12U;
    EXPECT_EQ(nx_flash_port_program(&port, 0, &input, 4, 100),
              NX_ERROR_PERMISSION);
    gd_flash_image_end = base + code + 200;
    EXPECT_EQ(nx_flash_port_erase(&port, code, 2048, 100), NX_ERROR_PERMISSION);
    uint32_t data[2] = {0, 0};
    EXPECT_EQ(nx_flash_port_program(&port, bank - 4U, data, sizeof data, 100),
              NX_ERROR_UNSUPPORTED);
    FMC_OBSTAT = FMC_OBSTAT_SPC;
    EXPECT_EQ(nx_flash_port_erase(&port, bank, 4096, 100), NX_ERROR_PERMISSION);
    EXPECT_EQ(unlocks[0] + unlocks[1], 0U);
}
TEST_F(F403Flash, SkipsOnlyAnAlreadyMatchingWordAndCannotEraseByProgramming) {
    prepare();
    uint32_t input = UINT32_MAX;
    ASSERT_EQ(nx_flash_port_program(&port, bank, &input, sizeof(input), 100),
              NX_SUCCESS);
    EXPECT_EQ(pulses, 0U);
    gd_flash_model_array[bank] = 0;
    EXPECT_EQ(nx_flash_port_program(&port, bank, &input, sizeof(input), 100),
              NX_ERROR_IO);
    EXPECT_EQ(gd_flash_model_array[bank], 0);
    EXPECT_EQ(pulses, 0U);
    input = 0xFFFFFF00U;
    EXPECT_EQ(nx_flash_port_program(&port, bank, &input, sizeof(input), 100),
              NX_SUCCESS);
    EXPECT_EQ(pulses, 0U);
}
TEST_F(F403Flash, WritesEachBankAndVerifiesTheRealPageSizes) {
    prepare();
    uint32_t input = 0xffa35678U, out = 0;
    for (uint32_t offset : {code, bank}) {
        ASSERT_EQ(nx_flash_port_program(&port, offset, &input, 4, 1000000),
                  NX_SUCCESS);
        ASSERT_EQ(nx_flash_port_read(&port, offset, &out, 4), NX_SUCCESS);
        EXPECT_EQ(out, input);
    }
    EXPECT_EQ(nx_flash_port_erase(&port, bank, 2048, 1000000),
              NX_ERROR_INVALID);
    gd_flash_model_array[bank + 4096U] = 0x55U;
    EXPECT_EQ(nx_flash_port_erase(&port, bank, 4096, 1000000), NX_SUCCESS);
    EXPECT_EQ(gd_flash_model_array[bank], 0xff);
    EXPECT_EQ(gd_flash_model_array[bank + 4096], 0x55);
    EXPECT_EQ(unlocks[0], 1U);
    EXPECT_EQ(unlocks[1], 2U);
    EXPECT_EQ(locks[0], 1U);
    EXPECT_EQ(locks[1], 2U);
    EXPECT_EQ(FMC_CTL0, static_cast<uint32_t>(FMC_CTL0_LK));
    EXPECT_EQ(FMC_CTL1, static_cast<uint32_t>(FMC_CTL1_LK));
}
TEST_F(F403Flash, ExpiredOrBusyOrUnsettledCleanupNeverReplaysAPulse) {
    prepare();
    uint32_t data = 0x6688U;
    now = 100;
    EXPECT_EQ(nx_flash_port_program(&port, code, &data, 4, 90),
              NX_ERROR_TIMEOUT);
    EXPECT_EQ(pulses, 0U);
    FMC_STAT0 = FMC_STAT0_BUSY;
    EXPECT_EQ(nx_flash_port_program(&port, code, &data, 4, 20000),
              NX_ERROR_BUSY);
    FMC_STAT0 = 0U;
    deny_lock = true;
    EXPECT_EQ(nx_flash_port_program(&port, code, &data, 4, 20000), NX_ERROR_IO);
    EXPECT_EQ(pulses, 1U);
    EXPECT_NE(nx_gd403_flash_close(&state), NX_SUCCESS);
    deny_lock = false;
    EXPECT_EQ(nx_flash_port_recover(&port), NX_SUCCESS);
    EXPECT_EQ(pulses, 1U);
    EXPECT_EQ(nx_gd403_flash_close(&state), NX_SUCCESS);
}
TEST_F(F403Flash,
       LongPagePulseMaintainsTimerWrapsAndReturnsTimeoutOnlyAfterIdle) {
    prepare();
    duration = 140000U;
    gd_flash_model_array[bank] = 0;
    EXPECT_EQ(nx_flash_port_erase(&port, bank, 4096, 100), NX_ERROR_TIMEOUT);
    EXPECT_EQ(wraps, 2U);
    EXPECT_EQ(FMC_STAT1 & FMC_STAT1_BUSY, 0U);
    EXPECT_EQ(locks[1], 1U);
}
TEST_F(F403Flash,
       FactoryDensityBadGeometryForeignPublisherAndFreshEraseAreChecked) {
    gd_flash_density = 512U;
    EXPECT_EQ(nx_gd403_flash_prepare(&state, &geometry, 3300),
              NX_ERROR_INVALID);
    gd_flash_density = 1024U;
    spans[1].erase_bytes = 2048U;
    spans[1].count = 256U;
    EXPECT_EQ(nx_gd403_flash_prepare(&state, &geometry, 3300),
              NX_ERROR_INVALID);
    spans[1].erase_bytes = 4096U;
    spans[1].count = 128U;
    prepare();
    uint32_t data = UINT32_MAX;
    ASSERT_EQ(nx_flash_port_program(&port, bank, &data, 4, 10000), NX_SUCCESS);
    EXPECT_EQ(pulses, 0U);
    gd_flash_mcu_quiet = false;
    data = 1U;
    EXPECT_EQ(nx_flash_port_program(&port, bank, &data, 4, 10000),
              NX_ERROR_BUSY);
    gd_flash_mcu_quiet = true;
    gd_flash_model_array[bank] = 0xc0U;
    EXPECT_EQ(nx_flash_port_program(&port, bank, &data, 4, 10000), NX_ERROR_IO);
    EXPECT_EQ(pulses, 0U);
    EXPECT_EQ(nx_flash_port_read(&port, 0, &state, 4), NX_ERROR_INVALID);
}
TEST_F(F403Flash, FailedTimerAcknowledgementRetainsMaskUntilFlashIsIdle) {
    prepare();
    now = UINT16_MAX;
    sticky_update = true;
    fault_owner = &state;
    uint32_t word_in = 0;
    EXPECT_EXIT(
        {
            (void)nx_flash_port_program(&port, code, &word_in, 4, 1000000);
            std::_Exit(100);
        },
        testing::ExitedWithCode(87), "");
}
TEST_F(F403Flash,
       StuckHardwareTransfersToRetainedFaultWithoutPublishingCompletion) {
    prepare();
    fault_owner = &state;
    sticky_busy = true;
    uint32_t word_in = 0;
    EXPECT_EXIT((void)nx_flash_port_program(&port, code, &word_in, 4, 1000000),
                testing::ExitedWithCode(86), "");
}
extern "C" volatile uint32_t* gd_flash_model_reg(uint32_t addr) {
    if (addr >= FMC + 0x44U && addr <= FMC + 0x54U)
        ++bank1_reads;
    auto& reg = regs.at((addr - 0x40000000U) / 4U);
    if (sticky_update && ticks && addr == TIMER1 + 0x10U)
        reg |= TIMER_INTF_UPIF;
    return &reg;
}
extern "C" void gd_flash_status_clear(bool b, uint32_t flags) {
    (b ? FMC_STAT1 : FMC_STAT0) &= ~flags;
}
extern "C" void gd_flash_model_unlock(bool b) {
    ++unlocks[b];
    (b ? FMC_CTL1 : FMC_CTL0) &= ~(uint32_t)FMC_CTL0_LK;
}
extern "C" void gd_flash_model_lock(bool b) {
    ++locks[b];
    if (!deny_lock)
        (b ? FMC_CTL1 : FMC_CTL0) |= FMC_CTL0_LK;
}
extern "C" void gd_flash_model_launch(bool erase, uint32_t offset,
                                      uint32_t value) {
    erasing = erase;
    operation = offset;
    word = value;
    ++pulses;
    ticks = 0;
    (offset >= bank ? FMC_STAT1 : FMC_STAT0) = FMC_STAT0_BUSY;
}
extern "C" void gd_flash_model_tick(void) {
    ++ticks;
    ++now;
    TIMER_CNT(TIMER1) = now & 0xffffU;
    if ((now & 0xffffU) == 0U)
        TIMER_INTF(TIMER1) = TIMER_INTF_UPIF;
    if (!sticky_busy && ticks == duration) {
        uint32_t page = operation >= bank ? 4096U : 2048U;
        if (erasing)
            std::memset(gd_flash_model_array + operation, 0xff, page);
        else
            std::memcpy(gd_flash_model_array + operation, &word, 4U);
        (operation >= bank ? FMC_STAT1 : FMC_STAT0) = FMC_STAT0_ENDF;
    }
}
extern "C" void gd_flash_model_hard_fault(void) {
    const bool retained = fault_owner &&
                          fault_owner->phase == GD403_FLASH_HARD_FAULT &&
                          (FMC_STAT0 & FMC_STAT0_BUSY) != 0U &&
                          (FMC_CTL0 & FMC_CTL0_LK) == 0U && pulses == 1U;
    std::_Exit(retained ? 86 : 1);
}
extern "C" bool nx_gd403_system_ready(void) {
    return true;
}
extern "C" void nx_gd403_flash_time_lost(void) {
    const bool retained = fault_owner &&
                          fault_owner->phase == GD403_FLASH_HARD_FAULT &&
                          (FMC_STAT0 & FMC_STAT0_BUSY) == 0U && mask != 0U &&
                          ticks == duration && pulses == 1U && wraps == 0U;
    std::_Exit(retained ? 87 : 1);
}
extern "C" void nx_gd403_flash_account_wraps(uint32_t count) {
    wraps += count;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return now;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return mask != 0;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t saved{mask};
    mask = 1;
    return saved;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t saved) {
    mask = saved.value;
}
extern "C" void nx_arch_dsb(void) {
}
extern "C" void nx_arch_isb(void) {
}
