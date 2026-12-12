/**
 * \file            flash_test.cpp
 * \brief           Main Flash geometry, option state and read isolation
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/flash/flash.h"
#include "nexus/io/flash_maintenance.h"
#include <algorithm>
#include <array>
#include <gtest/gtest.h>

extern "C" {
uint32_t gd_fmc_density, gd_fmc_ob0, gd_fmc_ob1, gd_fmc_status;
uint8_t gd_fmc_array[3U << 20U];
uint8_t gd_fmc_otp[528];
bool gd_fmc_task, gd_fmc_masked;
bool nx_arch_irq_is_masked(void) {
    return gd_fmc_masked;
}
bool nx_arch_in_isr(void) {
    return false;
}
bool nx_arch_is_privileged(void) {
    return gd_fmc_task;
}
}

namespace {
#if defined(GD32F470)
constexpr nx_flash_erase_span_t spans[] = {{0U, 4096U, 256U}};
#else
constexpr nx_flash_erase_span_t spans[] = {
    {0U, 16384U, 4U}, {65536U, 65536U, 1U}, {131072U, 131072U, 7U}};
#endif
constexpr nx_flash_geometry_t physical{
    0x08000000U, 1U << 20U, 4U, spans, sizeof(spans) / sizeof(spans[0]), 0U};
class GdF4Flash : public testing::Test {
  protected:
    nx_gd_fmc_read_t owner{};
    nx_flash_port_t port{&nx_gd_fmc_read_ops, &owner};
    nx_flash_maintenance_port_t inspection{&nx_gd_fmc_inspect_ops, &owner};
    void SetUp() override {
        gd_fmc_task = true;
        gd_fmc_masked = false;
        std::fill_n(gd_fmc_otp, sizeof(gd_fmc_otp), 0xffU);
        gd_fmc_status = gd_fmc_ob0 = gd_fmc_ob1 = 0U;
        gd_fmc_density = 1024U << 16U;
    }
};
TEST_F(GdF4Flash, ReportsPhysicalBankGeometryForBothOneMiBOrganizations) {
    for (unsigned dual = 0; dual < 2; ++dual) {
        gd_fmc_ob0 = dual << 30U;
        ASSERT_EQ(nx_gd_fmc_read_prepare(&owner, &physical), NX_SUCCESS);
        uint32_t n = 0;
        ASSERT_EQ(
            nx_flash_geometry_sector_count(nx_flash_port_geometry(&port), &n),
            NX_SUCCESS);
#if defined(GD32F470)
        EXPECT_EQ(n, 256U);
#elif defined(GD32F450)
        EXPECT_EQ(n, dual ? 16U : 12U);
#else
        EXPECT_EQ(n, 12U);
#endif
        nx_flash_sector_t sector{};
        ASSERT_EQ(nx_flash_geometry_sector_at(nx_flash_port_geometry(&port), 8U,
                                              &sector),
                  NX_SUCCESS);
#if defined(GD32F470)
        EXPECT_EQ(sector.size, 4096U);
#elif defined(GD32F450)
        EXPECT_EQ(sector.size, dual ? 16384U : 131072U);
#else
        EXPECT_EQ(sector.size, 131072U);
#endif
        EXPECT_EQ(nx_gd_fmc_read_close(&owner), NX_SUCCESS);
    }
}
TEST_F(GdF4Flash, RejectsMismatchedFactoryCapacityAndPreservesCallerOnBusy) {
    gd_fmc_density = 512U << 16U;
    EXPECT_NE(nx_gd_fmc_read_prepare(&owner, &physical), NX_SUCCESS);
    EXPECT_EQ(nx_flash_port_geometry(&port), nullptr);
    gd_fmc_density = 1024U << 16U;
    ASSERT_EQ(nx_gd_fmc_read_prepare(&owner, &physical), NX_SUCCESS);
    std::array<uint8_t, 2> value{0x88, 0x77};
    gd_fmc_status = 1U << 16U;
    EXPECT_EQ(nx_flash_port_read(&port, 0U, value.data(), value.size()),
              NX_ERROR_BUSY);
    EXPECT_EQ(value, (std::array<uint8_t, 2>{0x88, 0x77}));
}
TEST_F(GdF4Flash, CopiesOnlyReadableRangesIncludingTheFinalPhysicalByte) {
    ASSERT_EQ(nx_gd_fmc_read_prepare(&owner, &physical), NX_SUCCESS);
    uint8_t out = 0;
    gd_fmc_array[physical.size - 1U] = 0xa5;
    EXPECT_EQ(nx_flash_port_read(&port, physical.size - 1U, &out, 1U),
              NX_SUCCESS);
    EXPECT_EQ(out, 0xa5);
    EXPECT_EQ(nx_flash_port_read(&port, physical.size, &out, 1U),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_flash_port_read(&port, physical.size, nullptr, 0U),
              NX_SUCCESS);
    EXPECT_EQ(nx_flash_port_program(&port, 0U, &out, 1U, 10U),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_flash_port_erase(&port, 0U, 16384U, 10U),
              NX_ERROR_UNSUPPORTED);
    gd_fmc_task = false;
    EXPECT_EQ(nx_flash_port_read(&port, 0U, &out, 1U), NX_ERROR_CONTEXT);
}
#if defined(GD32F450) || defined(GD32F470)
TEST_F(GdF4Flash, ChecksBothBanksBeforeCrossingIntoProtectedSector) {
    gd_fmc_ob0 = (1U << 31U) | (1U << 30U);
    gd_fmc_ob1 = 1U << 16U;
    ASSERT_EQ(nx_gd_fmc_read_prepare(&owner, &physical), NX_SUCCESS);
    std::array<uint8_t, 2> out{0xAA, 0xBB};
    EXPECT_EQ(nx_flash_port_read(&port, 524287U, out.data(), 2U),
              NX_ERROR_PERMISSION);
    EXPECT_EQ(out, (std::array<uint8_t, 2>{0xAA, 0xBB}));
    EXPECT_EQ(nx_flash_port_read(&port, 524287U, out.data(), 1U), NX_SUCCESS);
}
#endif
#if defined(GD32F470)
TEST_F(GdF4Flash, FinalProtectionBitCoversEveryAdditional256KiBSector) {
    const nx_flash_erase_span_t pages[] = {{0U, 4096U, 768U}};
    const nx_flash_geometry_t full = {0x08000000U, 3U << 20U, 4U,
                                      pages,       1U,        0U};
    gd_fmc_density = 3072U << 16U;
    gd_fmc_ob0 = 1U << 31U;
    gd_fmc_ob1 = 1U << 27U;
    ASSERT_EQ(nx_gd_fmc_read_prepare(&owner, &full), NX_SUCCESS);
    nx_flash_maintenance_snapshot_t options{};
    ASSERT_EQ(nx_flash_maintenance_snapshot(&inspection, &options), NX_SUCCESS);
    EXPECT_EQ(options.sector_count, 28U);
    EXPECT_EQ(options.options.write_protected_sectors, 0x0f800000U);
    uint8_t value = 0xaeU;
    EXPECT_EQ(nx_flash_port_read(&port, full.size - 1U, &value, 1U),
              NX_ERROR_PERMISSION);
    EXPECT_EQ(value, 0xaeU);
    EXPECT_EQ(nx_flash_port_read(&port, 0U, &owner, sizeof(owner)),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_flash_port_read(&port, 0U, gd_fmc_array, 1U),
              NX_ERROR_INVALID);
}
#endif
TEST_F(GdF4Flash, ReportsOptionProtectionAndLocksWithoutChangingThem) {
    gd_fmc_ob0 = (0xffeU << 16U) | (0xaau << 8U) | (2U << 2U);
    gd_fmc_otp[512 + 15] = 0;
    ASSERT_EQ(nx_gd_fmc_read_prepare(&owner, &physical), NX_SUCCESS);
    nx_flash_maintenance_snapshot_t result{};
    ASSERT_EQ(nx_flash_maintenance_snapshot(&inspection, &result), NX_SUCCESS);
    EXPECT_EQ(result.otp_bytes, 512U);
    EXPECT_EQ(result.otp_block_bytes, 32U);
    EXPECT_EQ(result.otp_locked_blocks, 1U << 15);
    EXPECT_EQ(result.sector_count, 12U);
    EXPECT_EQ(result.options.write_protected_sectors, 1U);
    EXPECT_EQ(result.options.read_protection, NX_FLASH_READ_OPEN);
    EXPECT_EQ(result.options.brownout, NX_FLASH_BROWNOUT_SUPPLY_2V2);
    EXPECT_TRUE(result.options.hardware_watchdog);
    EXPECT_TRUE(result.options.reset_on_stop);
    EXPECT_FALSE(result.power_on_reset_required);
    gd_fmc_otp[513] = 0x7f;
    EXPECT_EQ(nx_flash_maintenance_snapshot(&inspection, &result), NX_ERROR_IO);
    EXPECT_EQ(result.otp_locked_blocks, 1U << 15);
}
TEST_F(GdF4Flash, OtpReadExcludesLockBytesAndRespectsOwnerAndContext) {
    uint8_t out = 0x96;
    EXPECT_EQ(nx_flash_maintenance_otp_read(&inspection, 0, &out, 1),
              NX_ERROR_STATE);
    ASSERT_EQ(nx_gd_fmc_read_prepare(&owner, &physical), NX_SUCCESS);
    gd_fmc_otp[511] = 0xab;
    EXPECT_EQ(nx_flash_maintenance_otp_read(&inspection, 511, &out, 1),
              NX_SUCCESS);
    EXPECT_EQ(out, 0xab);
    EXPECT_EQ(nx_flash_maintenance_otp_read(&inspection, 511, &out, 2),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_flash_maintenance_otp_read(&inspection, UINT32_MAX, &out, 1),
              NX_ERROR_INVALID);
    gd_fmc_masked = true;
    EXPECT_EQ(nx_flash_maintenance_otp_read(&inspection, 0, &out, 1),
              NX_ERROR_CONTEXT);
    gd_fmc_masked = false;
    gd_fmc_status = 1U << 16;
    EXPECT_EQ(nx_flash_maintenance_otp_read(&inspection, 0, &out, 1),
              NX_ERROR_BUSY);
    EXPECT_EQ(nx_flash_maintenance_otp_program(
                  &inspection, 0, &out, 1, NX_FLASH_MAINTAIN_OTP_PROGRAM, 42),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(out, 0xab);
}
#if defined(GD32F450) || defined(GD32F470)
TEST_F(GdF4Flash, ReportsProtectionInPhysicalOrderAcrossSplitBanks) {
    gd_fmc_ob0 = (1U << 31) | (1U << 30) | (0x801U << 16) | (0xccU << 8);
    gd_fmc_ob1 = 0x881U << 16;
    ASSERT_EQ(nx_gd_fmc_read_prepare(&owner, &physical), NX_SUCCESS);
    nx_flash_maintenance_snapshot_t result{};
    ASSERT_EQ(nx_flash_maintenance_snapshot(&inspection, &result), NX_SUCCESS);
    EXPECT_EQ(result.sector_count, 16U);
    EXPECT_EQ(result.options.write_protected_sectors, 0x8101U);
    EXPECT_EQ(result.options.read_protection, NX_FLASH_READ_PERMANENT);
}
#endif
} /* namespace */
