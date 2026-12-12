/**
 * \file            nand_test.cpp
 * \brief           F470 NAND command, ECC and withdrawal behavior
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_exmc.h"
#include "model.h"
#include "nand.h"
#include "nexus/arch/arch.h"
#include <algorithm>
#include <array>
#include <gtest/gtest.h>
#include <map>
#include <sys/mman.h>
#include <vector>
MPU_Type nx_test_exmc_mpu{};
namespace {
std::map<uint32_t, uint32_t> regs;
bool hold_gate;
std::array<uint8_t, 5> chip_id;
std::vector<uint8_t> commands, addresses;
unsigned id_idx, bytes, step;
nx_time_us_t tick;
uint8_t current;
bool protected_pin, running, frozen, page_fixture, injected;
unsigned page_index, page_offset, step_offset;
constexpr uintptr_t ram = 0x20060000;
class Nand : public testing::Test {
  protected:
    nx_gd_nand_t owner{};
    std::array<nx_gd_exmc_pin_t, 14> pins{};
    nx_gd_nand_config_t config{pins.data(),
                               pins.size(),
                               0x70000000,
                               {2048, 64, 64, 1024, 512, 8, 2, 2}};
    nx_nand_port_t face{&nx_gd_nand_ops, &owner};
    nx_nand_request_t* q = reinterpret_cast<nx_nand_request_t*>(ram);
    uint8_t* data = reinterpret_cast<uint8_t*>(ram + 256);
    uint8_t* oob = reinterpret_cast<uint8_t*>(ram + 2304);
    uint32_t* codes = reinterpret_cast<uint32_t*>(ram + 2400);
    void SetUp() override {
        ASSERT_NE(
            ::mmap(reinterpret_cast<void*>(ram), 4096, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0),
            MAP_FAILED);
        regs.clear();
        hold_gate = false;
        commands.clear();
        addresses.clear();
        chip_id = {0xef, 0xf1, 0, 0x95, 0};
        id_idx = bytes = step = 0;
        tick = 0;
        current = 0;
        running = protected_pin = true;
        frozen = page_fixture = injected = false;
        page_index = page_offset = step_offset = 0;
        const std::array<uint32_t, 3> ports{GPIOD, GPIOE, GPIOG};
        const std::array<unsigned, 3> masks{0xd8b3, 0x0780, 0x40};
        size_t index = 0;
        for (size_t g = 0; g < 3; ++g)
            for (uint8_t i = 0; i < 16U; ++i)
                if (masks[g] & (1U << i))
                    pins[index++] = {ports[g], i};
        ASSERT_EQ(index, pins.size());
        EXMC_NPCTL1 = 8;
        EXMC_NPCTCFG1 = EXMC_NPATCFG1 = UINT32_MAX;
        EXMC_NPINTEN1 = 0x42;
        GPIO_ISTAT(GPIOG) = GPIO_PIN_6;
        RCU_AHB1EN = RCU_AHB1EN_PDEN | RCU_AHB1EN_PEEN | RCU_AHB1EN_PGEN;
        nx_request_initialize(&q->base);
    }
    void TearDown() override {
        EXPECT_EQ(::munmap(reinterpret_cast<void*>(ram), 4096), 0);
    }
    nx_result_t open() {
        return nx_gd_nand_open(&owner, &config);
    }
    nx_result_t start(nx_time_us_t deadline = 100000, uint32_t page = 0x1234) {
        nx_result_t result = nx_nand_prepare(q, deadline);
        if (result != NX_SUCCESS)
            return result;
        q->operation = NX_NAND_READ_PAGE;
        q->page = page;
        q->data = data;
        q->bytes = 2048;
        q->oob = oob;
        q->oob_bytes = 64;
        q->ecc = codes;
        q->ecc_count = 4;
        return nx_nand_submit(&face, q);
    }
    void join(nx_result_t expected, size_t expected_bytes) {
        for (unsigned i = 0;
             i < 256U && nx_request_state(&q->base) != NX_REQUEST_SETTLED;
             ++i) {
            nx_result_t r = nx_nand_service(&face);
            ASSERT_TRUE(r == NX_SUCCESS || r == NX_ERROR_BUSY);
        }
        nx_result_t cause;
        size_t count;
        ASSERT_EQ(nx_request_result(&q->base, &cause, &count), NX_SUCCESS);
        EXPECT_EQ(cause, expected);
        EXPECT_EQ(count, expected_bytes);
    }
};
TEST_F(Nand, LostAlternateFunctionRefusesNewAccessBeforeBusActivity) {
    ASSERT_EQ(open(), NX_SUCCESS);
    GPIO_AFSEL0(GPIOD) ^= 1U;
    const auto prior = commands;
    EXPECT_EQ(start(), NX_ERROR_STATE);
    EXPECT_EQ(commands, prior);
    GPIO_AFSEL0(GPIOD) ^= 1U;
    EXPECT_EQ(nx_nand_stop(&face), NX_SUCCESS);
}
TEST_F(Nand, ReturnedEccIdentifiesTheChangedStepAndBothFactoryMarksSurvive) {
    ASSERT_EQ(open(), NX_SUCCESS);
    page_fixture = true;
    constexpr uint32_t first_page = 2U * 64U;
    ASSERT_EQ(start(100000, first_page), NX_SUCCESS);
    join(NX_SUCCESS, 2112);
    std::array<uint32_t, 4> reference_codes{};
    std::array<uint8_t, 2048> reference_page{};
    std::copy_n(codes, 4, reference_codes.begin());
    std::copy_n(data, 2048, reference_page.begin());
    EXPECT_EQ(oob[0], 0xffU);
    injected = true;
    ASSERT_EQ(start(100000, first_page), NX_SUCCESS);
    join(NX_SUCCESS, 2112);
    unsigned differences = 0;
    for (unsigned i = 0; i < 4; ++i)
        if (codes[i] != reference_codes[i])
            differences |= 1U << i;
    EXPECT_EQ(differences, 1U << 2);
    for (unsigned i = 0; i < 2048; ++i)
        EXPECT_EQ(data[i] ^ reference_page[i], i == 1031U ? 4U : 0U);
    EXPECT_EQ(oob[0], 0xffU);
    injected = false;
    ASSERT_EQ(start(100000, first_page + 1U), NX_SUCCESS);
    join(NX_SUCCESS, 2112);
    EXPECT_EQ(oob[0], 0x00U);
    EXPECT_EQ(commands,
              (std::vector<uint8_t>{0x90, 0x70, 0, 0x30, 0, 0x30, 0, 0x30}));
    EXPECT_EQ(nx_nand_stop(&face), NX_SUCCESS);
}
TEST_F(Nand, ReadsGeometryFourAddressCyclesAndFourIndependentEccWords) {
    ASSERT_EQ(open(), NX_SUCCESS);
    EXPECT_GE(tick, 1001U);
    ASSERT_EQ(start(), NX_SUCCESS);
    EXPECT_EQ(commands, (std::vector<uint8_t>{0x90, 0x70, 0, 0x30}));
    EXPECT_EQ(addresses, (std::vector<uint8_t>{0, 0, 0, 0x34, 0x12}));
    join(NX_SUCCESS, 2112);
    EXPECT_EQ(bytes, 2112U);
    for (unsigned i = 0; i < 4U; ++i)
        EXPECT_EQ(codes[i], 0xabc000U + i);
    for (unsigned i = 0; i < 2048; ++i)
        EXPECT_EQ(data[i], (i * 7U + 11U) & 255U);
    for (unsigned i = 0; i < 64; ++i)
        EXPECT_EQ(oob[i], (i * 7U + 11U) & 255U);
    EXPECT_EQ(nx_nand_stop(&face), NX_SUCCESS);
    EXPECT_EQ(EXMC_NPCTL1, 8U);
}
TEST_F(Nand, PCcardSdramAndForeignIrqBlockBeforeAnyCommand) {
    EXMC_NPCTL3 = 12;
    EXPECT_EQ(open(), NX_ERROR_BUSY);
    ASSERT_EQ(nx_nand_stop(&face), NX_SUCCESS);
    EXMC_NPCTL3 = 0;
    EXMC_SDARI = 1210;
    EXPECT_EQ(open(), NX_ERROR_BUSY);
    ASSERT_EQ(nx_nand_stop(&face), NX_SUCCESS);
    EXMC_SDARI = 0;
    EXMC_NPINTEN1 |= EXMC_NPINTEN_INTREN;
    EXPECT_EQ(open(), NX_ERROR_BUSY);
    ASSERT_EQ(nx_nand_stop(&face), NX_SUCCESS);
    EXPECT_TRUE(commands.empty());
    EXPECT_EQ(RCU_AHB3EN, 0U);
}
TEST_F(Nand, DeviceIdentityWriteProtectAndPowerDwellFailClosed) {
    frozen = true;
    EXPECT_EQ(open(), NX_ERROR_TIMEOUT);
    ASSERT_EQ(nx_nand_stop(&face), NX_SUCCESS);
    EXPECT_TRUE(commands.empty());
    frozen = false;
    chip_id[3] = 0x96;
    EXPECT_EQ(open(), NX_ERROR_IO);
    ASSERT_EQ(nx_nand_stop(&face), NX_SUCCESS);
    EXPECT_EQ(commands.back(), 0x90U);
    chip_id[3] = 0x95;
    protected_pin = false;
    EXPECT_EQ(open(), NX_ERROR_PERMISSION);
    ASSERT_EQ(nx_nand_stop(&face), NX_SUCCESS);
    EXPECT_EQ(commands.back(), 0x70U);
}
TEST_F(Nand, RejectsWriteRequestAndAliasesWithoutAnyReadPulse) {
    ASSERT_EQ(open(), NX_SUCCESS);
    ASSERT_EQ(nx_nand_prepare(q, 100000), NX_SUCCESS);
    q->operation = NX_NAND_PROGRAM_PAGE;
    EXPECT_EQ(nx_nand_submit(&face, q), NX_ERROR_UNSUPPORTED);
    q->operation = NX_NAND_READ_PAGE;
    q->data = q;
    q->bytes = 2048;
    EXPECT_EQ(nx_nand_submit(&face, q), NX_ERROR_INVALID);
    q->data = data;
    q->oob = data;
    q->oob_bytes = 64;
    EXPECT_EQ(nx_nand_submit(&face, q), NX_ERROR_INVALID);
    EXPECT_EQ(commands.size(), 2U);
    EXPECT_EQ(nx_request_state(&q->base), NX_REQUEST_READY);
    EXPECT_EQ(nx_nand_stop(&face), NX_SUCCESS);
}
TEST_F(Nand, StalledReadyDeadlineAndCancelKeepOriginalCauseUntilQualifiedJoin) {
    ASSERT_EQ(open(), NX_SUCCESS);
    ASSERT_EQ(start(tick + 6U), NX_SUCCESS);
    GPIO_ISTAT(GPIOG) = 0;
    for (unsigned i = 0; i < 1100U; ++i)
        (void)nx_nand_service(&face);
    EXPECT_EQ(nx_request_state(&q->base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(nx_nand_stop(&face), NX_ERROR_TIMEOUT);
    EXPECT_NE(EXMC_NPCTL1 & EXMC_NPCTL_NDBKEN, 0U);
    EXPECT_EQ(bytes, 0U);
    GPIO_ISTAT(GPIOG) = GPIO_PIN_6;
    join(NX_ERROR_TIMEOUT, 0);
    EXPECT_EQ(nx_nand_stop(&face), NX_SUCCESS);
}
TEST_F(Nand, PartialEccChunkAndLostClockKeepBuffersTillFifoIsEmpty) {
    ASSERT_EQ(open(), NX_SUCCESS);
    ASSERT_EQ(start(), NX_SUCCESS);
    while (bytes < 64U)
        ASSERT_EQ(nx_nand_service(&face), NX_ERROR_BUSY);
    ASSERT_NE(EXMC_NPCTL1 & EXMC_NPCTL_ECCEN, 0U);
    ASSERT_EQ(nx_nand_cancel(&face, q), NX_SUCCESS);
    EXMC_NPINTEN1 &= ~(uint32_t)EXMC_NPINTEN_FFEPT;
    EXPECT_EQ(nx_nand_service(&face), NX_ERROR_BUSY);
    running = false;
    EXPECT_EQ(nx_nand_service(&face), NX_ERROR_IO);
    EXPECT_EQ(nx_request_state(&q->base), NX_REQUEST_QUARANTINED);
    running = true;
    EXMC_NPINTEN1 |= EXMC_NPINTEN_FFEPT;
    join(NX_ERROR_CANCELLED, 0);
    EXPECT_EQ(bytes, 64U);
    EXPECT_EQ(EXMC_NPCTL1 & EXMC_NPCTL_ECCEN, 0U);
    ASSERT_EQ(nx_nand_stop(&face), NX_SUCCESS);
}
TEST_F(Nand, SharedClockRetryRejectsANewForeignBank) {
    ASSERT_EQ(open(), NX_SUCCESS);
    hold_gate = true;
    ASSERT_EQ(nx_nand_stop(&face), NX_ERROR_IO);
    hold_gate = false;
    EXMC_SNCTL2 = EXMC_SNCTL_NRBKEN;
    EXPECT_EQ(nx_nand_stop(&face), NX_ERROR_BUSY);
    EXPECT_NE(RCU_AHB3EN & RCU_AHB3EN_EXMCEN, 0U);
    EXPECT_EQ(EXMC_SNCTL2, EXMC_SNCTL_NRBKEN);
    EXMC_SNCTL2 = 0U;
    EXPECT_EQ(nx_nand_stop(&face), NX_SUCCESS);
    EXPECT_EQ(RCU_AHB3EN & RCU_AHB3EN_EXMCEN, 0U);
}
TEST_F(Nand, AForeignRefreshCannotLoseTheGateOnFirstStop) {
    ASSERT_EQ(open(), NX_SUCCESS);
    EXMC_SDARI = 240U;
    EXPECT_EQ(nx_nand_stop(&face), NX_ERROR_BUSY);
    EXPECT_NE(RCU_AHB3EN & RCU_AHB3EN_EXMCEN, 0U);
    EXPECT_NE(EXMC_NPCTL1 & EXMC_NPCTL_NDBKEN, 0U);
    EXPECT_EQ(EXMC_SDARI, 240U);
    EXMC_SDARI = 0U;
    EXPECT_EQ(nx_nand_stop(&face), NX_SUCCESS);
}
} /* namespace */
extern "C" volatile uint32_t* nx_test_exmc_register(uint32_t a) {
    return &regs[a];
}
extern "C" uint8_t nx_test_gd_nand_read(uint32_t a) {
    EXPECT_EQ(a, 0x70000000U);
    if (current == 0x90U)
        return chip_id.at(id_idx++);
    if (current == 0x70U)
        return protected_pin ? 0x40 : 0xc0;
    EXPECT_EQ(current, 0x30U);
    if (page_fixture) {
        const unsigned offset = page_offset++;
        ++bytes;
        if (EXMC_NPCTL1 & EXMC_NPCTL_ECCEN) {
            ++step_offset;
            if (step_offset % 512U == 0U) {
                const unsigned index = step_offset / 512U - 1U;
                /* Two synthetic NECCx receipts for one changed word. The
                 * simulator does not implement the silicon Hamming encoding. */
                EXMC_NECC(1) = (0xabc000U + index) ^
                               (injected && index == 2U ? 0x001013U : 0U);
            }
        }
        if (offset == 2048U)
            return page_index % 64U == 1U ? 0x00U : 0xffU;
        const unsigned value = (7U * offset + 11U) & 255U;
        return static_cast<uint8_t>(injected && offset == 1031U ? value ^ 4U
                                                                : value);
    }
    if (EXMC_NPCTL1 & EXMC_NPCTL_ECCEN) {
        ++step;
        if (step % 512U == 0)
            EXMC_NECC(1) = 0xabc000U + step / 512U - 1U;
    }
    return (uint8_t)((bytes++ * 7U + 11U) & 255U);
}
extern "C" void nx_test_gd_nand_write(uint32_t a, uint8_t v) {
    if (a == 0x70020000U) {
        addresses.push_back(v);
        return;
    }
    EXPECT_EQ(a, 0x70010000U);
    commands.push_back(v);
    if (v == 0x30 && page_fixture) {
        ASSERT_GE(addresses.size(), 4U);
        page_index = addresses[addresses.size() - 2U] |
                     (static_cast<unsigned>(addresses.back()) << 8U);
        page_offset = step_offset = 0;
    }
    current = v;
    id_idx = 0;
}
extern "C" bool nx_gd32_system_ready(void) {
    return running;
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
