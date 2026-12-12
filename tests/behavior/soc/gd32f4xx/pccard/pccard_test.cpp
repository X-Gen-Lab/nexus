/**
 * \file pccard_test.cpp
 * \brief Real EXMC/SPL with traced PC Card byte and halfword bus transactions
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_exmc.h"
#include "model.h"
#include "nexus/arch/arch.h"
#include "pccard.h"
#include <algorithm>
#include <array>
#include <gtest/gtest.h>
#include <map>
#include <sys/mman.h>
#include <vector>
MPU_Type nx_test_exmc_mpu{};
namespace {
constexpr uint32_t attribute = 0x98000000, io = 0x9c000000;
constexpr uintptr_t ram = 0x20060000;
std::map<uint32_t, uint32_t> regs;
bool hold_gate;
std::array<uint8_t, 16> taskfile;
std::vector<uint8_t> commands;
std::vector<uint32_t> lbas;
nx_time_us_t tick;
unsigned words, common_reads, cf_access, fail_after;
uint8_t cor, cmd;
bool stuck, bad_cis, bad_size, frozen;
class PcCard : public testing::Test {
  protected:
    nx_gd_cf_t s{};
    nx_gd_cf_config_t cfg{2048, 1000000};
    nx_block_port_t port{&nx_gd_cf_ops, &s};
    void SetUp() override {
        ASSERT_NE(
            mmap(reinterpret_cast<void*>(ram), 4096, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0),
            MAP_FAILED);
        regs.clear();
        hold_gate = false;
        commands.clear();
        lbas.clear();
        taskfile.fill(0);
        tick = words = common_reads = cf_access = fail_after = 0;
        cor = cmd = 0;
        frozen = stuck = bad_cis = bad_size = false;
        EXMC_NPCTL3 = 8;
        EXMC_NPINTEN3 = EXMC_NPINTEN_FFEPT;
        EXMC_NPCTCFG3 = EXMC_NPATCFG3 = EXMC_PIOTCFG3 = UINT32_MAX;
        RCU_AHB1EN = RCU_AHB1EN_PDEN | RCU_AHB1EN_PEEN | RCU_AHB1EN_PFEN |
                     RCU_AHB1EN_PGEN;
        GPIO_ISTAT(GPIOF) = GPIO_PIN_9;
    }
    void TearDown() override {
        munmap(reinterpret_cast<void*>(ram), 4096);
    }
    nx_result_t open() {
        return nx_gd_cf_prepare(&s, &cfg);
    }
    nx_result_t activate() {
        return nx_block_port_activate(&port, tick + 4000);
    }
    nx_block_io_result_t read(uint64_t lba, nx_time_us_t t) {
        return nx_block_port_read(&port, lba, reinterpret_cast<void*>(ram), 512,
                                  1, t);
    }
};
TEST_F(PcCard, LostAlternateFunctionRefusesNewAccessBeforeBusActivity) {
    ASSERT_EQ(open(), NX_SUCCESS);
    GPIO_AFSEL0(GPIOD) ^= 1U;
    EXPECT_EQ(activate(), NX_ERROR_IO);
    EXPECT_EQ(cf_access, 0U);
    GPIO_AFSEL0(GPIOD) ^= 1U;
    EXPECT_EQ(nx_gd_cf_close(&s), NX_SUCCESS);
}
TEST_F(PcCard, CommonAttributeIoHaveDistinctWidthsAndLastSectorUsesLba) {
    ASSERT_EQ(open(), NX_SUCCESS);
    EXPECT_EQ(cf_access, 0U);
    EXPECT_EQ(EXMC_NPCTL3, 0x14U);
    EXPECT_EQ(EXMC_NPCTCFG3, 0x03030903U);
    EXPECT_EQ(EXMC_NPATCFG3, EXMC_NPCTCFG3);
    EXPECT_EQ(EXMC_PIOTCFG3, EXMC_NPCTCFG3);
    ASSERT_EQ(activate(), NX_SUCCESS);
    EXPECT_GT(common_reads, 0U);
    EXPECT_EQ(cor, 1U);
    const auto* g = nx_block_port_geometry(&port);
    ASSERT_NE(g, nullptr);
    EXPECT_FALSE(g->writable);
    EXPECT_EQ(g->block_count, 250880U);
    ASSERT_EQ(read(250879, tick + 3000).result, NX_SUCCESS);
    EXPECT_EQ((std::vector<uint32_t>{250879}), lbas);
    EXPECT_EQ((std::vector<uint8_t>{0xec, 0x20}), commands);
    EXPECT_EQ(*reinterpret_cast<uint16_t*>(ram + 510), 0xb0ff);
    auto before = cf_access;
    EXPECT_EQ(read(250880, tick + 3000).result, NX_ERROR_INVALID);
    EXPECT_EQ(nx_block_port_write(&port, 0, reinterpret_cast<void*>(ram), 512,
                                  1, tick + 3000)
                  .result,
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(cf_access, before);
    ASSERT_EQ(nx_block_port_stop(&port, tick + 3000), NX_SUCCESS);
    EXPECT_EQ(cor, 0);
    ASSERT_EQ(nx_gd_cf_close(&s), NX_SUCCESS);
    EXPECT_EQ(EXMC_NPCTL3, 8U);
    EXPECT_EQ(EXMC_PIOTCFG3, UINT32_MAX);
    EXPECT_EQ(RCU_AHB3EN, 0U);
}
TEST_F(PcCard, NoMediaNoCisAndForeignCapacityNeverPublishGeometry) {
    ASSERT_EQ(open(), NX_SUCCESS);
    GPIO_ISTAT(GPIOF) = 0;
    EXPECT_EQ(activate(), NX_ERROR_IO);
    EXPECT_EQ(cf_access, 0U);
    GPIO_ISTAT(GPIOF) = GPIO_PIN_9;
    bad_cis = true;
    EXPECT_EQ(activate(), NX_ERROR_UNSUPPORTED);
    EXPECT_TRUE(commands.empty());
    bad_cis = false;
    bad_size = true;
    EXPECT_EQ(activate(), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(nx_block_port_stop(&port, tick + 3000), NX_SUCCESS);
    EXPECT_EQ(cor, 0);
    EXPECT_EQ(nx_gd_cf_close(&s), NX_SUCCESS);
}
TEST_F(PcCard, TimeoutReturnsNoSectorAndDrainNeverTouchesReleasedBuffer) {
    ASSERT_EQ(open(), NX_SUCCESS);
    ASSERT_EQ(activate(), NX_SUCCESS);
    auto r = read(12, tick + 48);
    EXPECT_EQ(r.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(r.completed_blocks, 0U);
    ASSERT_GT(words, 0U);
    ASSERT_LT(words, 256U);
    auto* out = reinterpret_cast<uint8_t*>(ram);
    std::fill(out, out + 512, 0xa5);
    stuck = true;
    EXPECT_NE(nx_gd_cf_close(&s), NX_SUCCESS);
    EXPECT_EQ(cor, 1);
    EXPECT_NE(RCU_AHB3EN, 0U);
    EXPECT_EQ(nx_block_port_media_removed(&port), NX_ERROR_STATE);
    stuck = false;
    EXPECT_EQ(nx_block_port_stop(&port, tick + 4000), NX_SUCCESS);
    EXPECT_EQ(words, 256U);
    EXPECT_TRUE(std::all_of(out, out + 512, [](auto v) { return v == 0xa5; }));
    EXPECT_EQ(nx_gd_cf_close(&s), NX_SUCCESS);
}
TEST_F(PcCard, LostDrqAndConfirmedPhysicalRemovalRequireExplicitStop) {
    ASSERT_EQ(open(), NX_SUCCESS);
    ASSERT_EQ(activate(), NX_SUCCESS);
    fail_after = 25;
    auto r = read(1, tick + 4000);
    EXPECT_EQ(r.result, NX_ERROR_IO);
    EXPECT_EQ(r.completed_blocks, 0U);
    GPIO_ISTAT(GPIOF) = 0;
    EXPECT_EQ(nx_block_port_stop(&port, tick + 100), NX_ERROR_IO);
    auto before = cf_access;
    EXPECT_EQ(nx_block_port_media_removed(&port), NX_SUCCESS);
    EXPECT_EQ(nx_block_port_activate(&port, tick + 100), NX_ERROR_STATE);
    EXPECT_EQ(nx_block_port_stop(&port, tick + 100), NX_SUCCESS);
    EXPECT_EQ(cf_access, before);
    EXPECT_EQ(nx_gd_cf_close(&s), NX_SUCCESS);
}
TEST_F(PcCard, AnyOtherPhysicalBankAndNoncoldPinsRefuseBeforeMedia) {
    EXMC_SDCTL1 = EXMC_SDCTL_SDCLK;
    EXPECT_EQ(open(), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd_cf_close(&s), NX_SUCCESS);
    EXMC_SDCTL1 = 0;
    EXMC_NPCTL1 = EXMC_NPCTL_NDBKEN;
    EXPECT_EQ(open(), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd_cf_close(&s), NX_SUCCESS);
    EXMC_NPCTL1 = 0;
    GPIO_CTL(GPIOF) = 1;
    EXPECT_EQ(open(), NX_ERROR_BUSY);
    EXPECT_EQ(nx_gd_cf_close(&s), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL(GPIOF), 1U);
    EXPECT_EQ(cf_access, 0U);
}
TEST_F(PcCard, MissingContactRevokesGeometryBeforeStartingAnotherCommand) {
    ASSERT_EQ(open(), NX_SUCCESS);
    ASSERT_EQ(activate(), NX_SUCCESS);
    GPIO_ISTAT(GPIOF) = 0;
    EXPECT_EQ(read(7, tick + 3000).result, NX_ERROR_IO);
    EXPECT_EQ(commands.size(), 1U);
    EXPECT_EQ(nx_block_port_state(&port), NX_BLOCK_UNCERTAIN);
    EXPECT_EQ(nx_block_port_geometry(&port), nullptr);
    EXPECT_EQ(nx_block_port_media_removed(&port), NX_SUCCESS);
    EXPECT_EQ(nx_gd_cf_close(&s), NX_SUCCESS);
}
TEST_F(PcCard, FrozenClockAndPostCommandBusyHaveFiniteExit) {
    ASSERT_EQ(open(), NX_SUCCESS);
    frozen = true;
    EXPECT_EQ(activate(), NX_ERROR_TIMEOUT);
    frozen = false;
    ASSERT_EQ(activate(), NX_SUCCESS);
    stuck = true;
    EXPECT_EQ(read(5, tick + 30).result, NX_ERROR_TIMEOUT);
    EXPECT_NE(nx_gd_cf_close(&s), NX_SUCCESS);
    EXPECT_EQ(cor, 1);
    stuck = false;
    EXPECT_EQ(nx_gd_cf_close(&s), NX_SUCCESS);
}
TEST_F(PcCard, SharedClockRetryRejectsANewForeignBank) {
    ASSERT_EQ(open(), NX_SUCCESS);
    hold_gate = true;
    ASSERT_EQ(nx_gd_cf_close(&s), NX_ERROR_IO);
    hold_gate = false;
    EXMC_SNCTL2 = EXMC_SNCTL_NRBKEN;
    EXPECT_EQ(nx_gd_cf_close(&s), NX_ERROR_BUSY);
    EXPECT_NE(RCU_AHB3EN & RCU_AHB3EN_EXMCEN, 0U);
    EXPECT_EQ(EXMC_SNCTL2, EXMC_SNCTL_NRBKEN);
    EXMC_SNCTL2 = 0U;
    EXPECT_EQ(nx_gd_cf_close(&s), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB3EN & RCU_AHB3EN_EXMCEN, 0U);
    EXPECT_EQ(cf_access, 0U);
}
} /* namespace */
extern "C" volatile uint32_t* nx_test_exmc_register(uint32_t a) {
    return &regs[a];
}
extern "C" uint8_t nx_test_cf_r8(uint32_t a) {
    ++cf_access;
    if (a == 0x9000000e) {
        EXPECT_EQ(cor, 0);
        ++common_reads;
        return 0x50;
    }
    if (a == attribute + 0x200)
        return cor;
    if (a >= attribute + 0x20 && a <= attribute + 0x2a) {
        EXPECT_EQ(a % 2, 0U);
        static const uint8_t tuple[] = {0x20, 4, 0x45, 0, 1, 4};
        return bad_cis ? 0xff : tuple[(a - attribute - 0x20) / 2];
    }
    EXPECT_EQ(a, io + 14);
    EXPECT_EQ(cor, 1);
    if (stuck)
        return 0x80;
    if (fail_after && words >= fail_after)
        return 0x51;
    return cmd && words < 256 ? 0x58 : 0x50;
}
extern "C" uint16_t nx_test_cf_r16(uint32_t a) {
    ++cf_access;
    EXPECT_EQ(a, io);
    EXPECT_EQ(cor, 1);
    EXPECT_LT(words, 256U);
    unsigned i = words++;
    if (cmd == 0x20)
        return static_cast<uint16_t>(0xb000 + i);
    EXPECT_EQ(cmd, 0xec);
    if (i == 0)
        return 0x848a;
    if (i == 49)
        return 0x200;
    uint32_t count = bad_size ? 501760 : 250880;
    if (i == 60)
        return static_cast<uint16_t>(count);
    if (i == 61)
        return static_cast<uint16_t>(count >> 16);
    return 0;
}
extern "C" void nx_test_cf_w8(uint32_t a, uint8_t v) {
    ++cf_access;
    if (a == attribute + 0x200) {
        EXPECT_LE(v, 1);
        cor = v;
        return;
    }
    ASSERT_EQ(cor, 1);
    ASSERT_GE(a, io + 2);
    ASSERT_LE(a, io + 7);
    taskfile[a - io] = v;
    if (a == io + 7) {
        EXPECT_TRUE(v == 0xec || v == 0x20);
        cmd = v;
        words = 0;
        commands.push_back(v);
        if (v == 0x20)
            lbas.push_back(taskfile[3] | (uint32_t(taskfile[4]) << 8) |
                           (uint32_t(taskfile[5]) << 16) |
                           (uint32_t(taskfile[6] & 15) << 24));
    }
}
extern "C" bool nx_gd32_system_ready(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return false;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    if (!frozen)
        ++tick;
    return tick;
}
extern "C" void nx_arch_dsb(void) {
    if (hold_gate)
        RCU_AHB3EN |= RCU_AHB3EN_EXMCEN;
}
