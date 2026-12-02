/**
 * \file            data_test.cpp
 * \brief           GD32F470 main-array data program and erase contract
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "data_model.h"
#include "drivers/flash/data.h"
#include "nexus/arch/arch.h"
#include "nexus/core/time.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <gtest/gtest.h>
#include <setjmp.h>

constexpr uint32_t code_bytes = 768U * 1024U;
constexpr uint32_t page_bytes = 4096U;
constexpr uint32_t physical_bytes = 1024U * 1024U;
constexpr uint32_t option_open =
    FMC_OBCTL0_OB_LK | (0xfffU << 16U) | (0xaau << 8U) | FMC_OBCTL0_NWDG_HW;
constexpr nx_flash_erase_span_t pages{0U, page_bytes,
                                      physical_bytes / page_bytes};
constexpr nx_flash_geometry_t physical{
    FLASH_BASE, physical_bytes, 4U, &pages, 1U, 0U};
static uint32_t pulses;
static uint32_t terminal_flags;
static uint32_t last_ctl, last_page, last_addr;
static bool masked, stall, fault_lock, wrong_readback, fail_unlock;
static jmp_buf fault_boundary;

extern "C" {
uint32_t gd_fmc_density, gd_fmc_ob0, gd_fmc_ob1, gd_fmc_status;
uint32_t gd_fmc_control, gd_fmc_page, gd_fmc_page_key, gd_fmc_tick;
uintptr_t gd_fmc_image_end;
bool gd_fmc_quiet;
alignas(uint32_t) uint8_t gd_fmc_array[physical_bytes];
uint8_t gd_fmc_otp[528];
bool nx_arch_is_privileged(void) {
    return true;
}
bool nx_arch_in_isr(void) {
    return false;
}
bool nx_arch_irq_is_masked(void) {
    return masked;
}
nx_arch_irq_state_t nx_arch_irq_save(void) {
    const uint32_t previous = masked;
    masked = true;
    return nx_arch_irq_state_t{previous};
}
void nx_arch_irq_restore(nx_arch_irq_state_t previous) {
    masked = previous.value != 0U;
}
void nx_arch_dsb(void) {
}
void nx_arch_isb(void) {
}
nx_time_us_t nx_time_now_us(void) {
    return gd_fmc_tick;
}
bool nx_gd32_system_ready(void) {
    return true;
}
void gd_fmc_unlock(void) {
    EXPECT_TRUE(masked);
    if (!fail_unlock)
        gd_fmc_control = 0U;
}
void gd_fmc_lock(void) {
    EXPECT_TRUE(masked);
    if (!fault_lock)
        gd_fmc_control = FMC_CTL_LK;
}
void gd_fmc_launch(uint32_t offset, uint32_t word, bool erase) {
    EXPECT_TRUE(masked);
    ++pulses;
    last_ctl = gd_fmc_control;
    last_page = gd_fmc_page;
    last_addr = offset;
    gd_fmc_status |= FMC_STAT_BUSY;
    if (stall || terminal_flags != FMC_STAT_END || wrong_readback)
        return;
    if (erase)
        std::fill_n(gd_fmc_array + offset, page_bytes, UINT8_MAX);
    else
        std::memcpy(gd_fmc_array + offset, &word, sizeof word);
}
void gd_fmc_progress(void) {
    ++gd_fmc_tick;
    if (!stall)
        gd_fmc_status = terminal_flags;
}
void gd_fmc_park(void) {
    longjmp(fault_boundary, 1);
}
}

class GdF470DataFlash : public testing::Test {
  protected:
    nx_gd_fmc_data_t owner{};
    nx_flash_port_t port{&nx_gd_fmc_data_ops, &owner};

    void SetUp() override {
        gd_fmc_density = 1024U << 16U;
        gd_fmc_control = FMC_CTL_LK;
        gd_fmc_page = gd_fmc_page_key = gd_fmc_status = gd_fmc_ob1 =
            gd_fmc_tick = 0U;
        gd_fmc_ob0 = option_open;
        gd_fmc_image_end = FLASH_BASE + code_bytes;
        gd_fmc_quiet = true;
        masked = stall = fault_lock = wrong_readback = fail_unlock = false;
        pulses = 0U;
        terminal_flags = FMC_STAT_END;
        std::fill_n(gd_fmc_array + code_bytes, 2U * page_bytes, UINT8_MAX);
        ASSERT_EQ(nx_gd_fmc_data_prepare(&owner, &physical, code_bytes, 3300U),
                  NX_SUCCESS);
    }

    nx_result_t Program(uint32_t word, uint32_t offset = code_bytes,
                        nx_time_us_t deadline = 500U) {
        return nx_flash_port_program(&port, offset, &word, sizeof word,
                                     deadline);
    }
};

TEST_F(GdF470DataFlash, ExactWordModeAndIdempotenceWithoutAnotherPulse) {
    ASSERT_EQ(Program(0x12345678), NX_SUCCESS);
    EXPECT_EQ(last_ctl, static_cast<uint32_t>(FMC_CTL_PG | CTL_PSZ_WORD));
    EXPECT_EQ(last_addr, code_bytes);
    EXPECT_EQ(last_page, 0U);
    EXPECT_EQ(gd_fmc_control, FMC_CTL_LK);
    EXPECT_EQ(gd_fmc_status, 0U);
    EXPECT_EQ(Program(0x12345678), NX_SUCCESS);
    EXPECT_EQ(Program(0xffffffff), NX_ERROR_IO);
    EXPECT_EQ(Program(0x12345670), NX_ERROR_IO);
    EXPECT_EQ(pulses, 1U);
    EXPECT_FALSE(masked);
}

TEST_F(GdF470DataFlash, EraseUsesPageAddressAndRetainsAdjacentData) {
    ASSERT_EQ(Program(0xa1234567), NX_SUCCESS);
    gd_fmc_array[code_bytes - 1U] = 0x33U;
    gd_fmc_array[code_bytes + page_bytes] = 0x66U;
    EXPECT_EQ(nx_flash_port_erase(&port, code_bytes, page_bytes, 500U),
              NX_SUCCESS);
    EXPECT_EQ(gd_fmc_page_key, UNLOCK_PE_KEY);
    EXPECT_EQ(last_page, FMC_PE_EN | (FLASH_BASE + code_bytes));
    EXPECT_EQ(last_ctl, static_cast<uint32_t>(FMC_CTL_SER));
    EXPECT_EQ(gd_fmc_page & FMC_PE_EN, 0U);
    EXPECT_EQ(gd_fmc_control, FMC_CTL_LK);
    EXPECT_EQ(gd_fmc_array[code_bytes - 1U], 0x33U);
    EXPECT_EQ(gd_fmc_array[code_bytes], 0xffU);
    EXPECT_EQ(gd_fmc_array[code_bytes + page_bytes], 0x66U);
}

TEST_F(GdF470DataFlash, RejectsCodeAreaOrLockedProtectorsBeforePulse) {
    EXPECT_EQ(Program(0x1234U, code_bytes - 4U), NX_ERROR_PERMISSION);
    gd_fmc_ob0 &= ~(1U << 26U);
    EXPECT_EQ(Program(0x1234U), NX_ERROR_PERMISSION);
    gd_fmc_ob0 = option_open | FMC_OBCTL0_DBS;
    EXPECT_EQ(Program(0x1234U), NX_ERROR_PERMISSION);
    gd_fmc_ob0 = option_open;
    EXPECT_EQ(Program(0x1234U, code_bytes, 0U), NX_ERROR_TIMEOUT);
    gd_fmc_quiet = false;
    EXPECT_EQ(Program(0x1234U), NX_ERROR_BUSY);
    EXPECT_EQ(pulses, 0U);
    EXPECT_EQ(gd_fmc_control, FMC_CTL_LK);
}

TEST_F(GdF470DataFlash, ReturnsOnlyAfterActingPulseAndClearsOwnErrors) {
    terminal_flags = FMC_STAT_WPERR;
    EXPECT_EQ(Program(0x1234U), NX_ERROR_PERMISSION);
    EXPECT_EQ(gd_fmc_status, 0U);
    terminal_flags = FMC_STAT_END;
    wrong_readback = true;
    EXPECT_EQ(Program(0x1234U), NX_ERROR_IO);
    wrong_readback = false;
    EXPECT_EQ(Program(0x1234U, code_bytes, gd_fmc_tick + 1U), NX_ERROR_TIMEOUT);
    EXPECT_EQ(gd_fmc_control, FMC_CTL_LK);
    EXPECT_EQ(pulses, 3U);
    EXPECT_FALSE(masked);
}

TEST_F(GdF470DataFlash, LockFailureRetainsOwnerUntilExplicitRecovery) {
    fault_lock = true;
    EXPECT_EQ(Program(0x1234U), NX_ERROR_IO);
    EXPECT_TRUE(owner.owned);
    EXPECT_EQ(nx_gd_fmc_data_close(&owner), NX_ERROR_IO);
    EXPECT_NE(nx_flash_port_geometry(&port), nullptr);
    fault_lock = false;
    EXPECT_EQ(nx_flash_port_recover(&port), NX_SUCCESS);
    EXPECT_FALSE(owner.owned);
    EXPECT_EQ(nx_gd_fmc_data_close(&owner), NX_SUCCESS);
    EXPECT_EQ(nx_flash_port_geometry(&port), nullptr);
}

TEST_F(GdF470DataFlash, StuckBusCannotResumeFlashExecution) {
    stall = true;
    if (setjmp(fault_boundary) == 0) {
        (void)Program(0x1234U);
        FAIL() << "FMC can still own the main-array bus";
    }
    EXPECT_TRUE(masked);
    EXPECT_TRUE(owner.owned);
    EXPECT_NE(gd_fmc_status & FMC_STAT_BUSY, 0U);
}
