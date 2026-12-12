/**
 * \file spi_words_test.cpp
 * \brief Two live GD32 SPI masters using real family SPL read/write accessors.
 * \author Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "gd_spi.h"
#include "gd_spi_device.h"
#include "nexus/arch/arch.h"
}
#include <gtest/gtest.h>
#include <sys/mman.h>
#include <vector>
namespace {
constexpr uint32_t regs[] = {SPI0, SPI1}, banks[] = {GPIOA, GPIOB},
                   pins[] = {4, 12};
struct Frame {
    uint32_t control;
    uint16_t value;
};
struct Wire {
    std::vector<Frame> words;
    unsigned remaining{}, selected{}, released{};
    size_t fail_at{SIZE_MAX}, steal_at{SIZE_MAX};
    uint32_t errors{};
    bool freeze{}, reset_stuck{};
} wire[2];
uint64_t ticks;
bool stopped_time;
unsigned index_for(uint32_t spi) {
    return spi == SPI0 ? 0U : 1U;
}
class SpiWords : public testing::Test {
  protected:
    nx_gd32_spi_t owner[2]{};
    nx_gd32_spi_config_t cfg[2]{{SPI0, GPIOA, GD_SPI_CLOCK_HZ, 5, 6, 7, 4},
                                {SPI1, GPIOB, GD_SPI_CLOCK_HZ, 13, 14, 15, 12}};
    nx_gd32_spi_endpoint_t child[2]{{&owner[0], GPIOA, 1000000, 4, 0, false},
                                    {&owner[1], GPIOB, 1000000, 12, 3, true}};
    nx_spi_transaction_endpoint_t words[2]{
        {&nx_gd32_spi_transaction_ops, &child[0]},
        {&nx_gd32_spi_transaction_ops, &child[1]}};
    nx_spi_port_t bus[2]{{&nx_gd32_spi_ops, &owner[0]},
                         {&nx_gd32_spi_ops, &owner[1]}};
    size_t done{53};
    void* mmio{MAP_FAILED};
    void* core{MAP_FAILED};
    void SetUp() override {
        mmio = mmap(reinterpret_cast<void*>(0x40000000U), 0x30000,
                    PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        core = mmap(reinterpret_cast<void*>(SCS_BASE), 0x2000,
                    PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_NE(mmio, MAP_FAILED);
        ASSERT_NE(core, MAP_FAILED);
        ticks = 0;
        stopped_time = false;
        for (auto& w : wire)
            w = {};
#ifdef GD32F403
        RCU_APB2EN = RCU_APB2EN_AFEN | RCU_APB2EN_PAEN | RCU_APB2EN_PBEN;
        GPIO_CTL0(GPIOA) = GPIO_CTL1(GPIOB) = UINT32_C(0x44444444);
#else
        RCU_AHB1EN = RCU_AHB1EN_PAEN | RCU_AHB1EN_PBEN;
#endif
    }
    void detach() {
        for (unsigned n = 0; n < 2U; ++n) {
            wire[n].reset_stuck = wire[n].freeze = false;
            if (owner[n].fault && owner[n].ready)
                (void)nx_spi_port_recover(&bus[n]);
            EXPECT_EQ(nx_gd32_spi_close(&owner[n]), NX_SUCCESS);
        }
    }
    void TearDown() override {
        if (mmio != MAP_FAILED && core != MAP_FAILED)
            detach();
        if (mmio != MAP_FAILED)
            munmap(mmio, 0x30000);
        if (core != MAP_FAILED)
            munmap(core, 0x2000);
    }
    nx_result_t start(unsigned i) {
        return nx_gd32_spi_prepare(&owner[i], &cfg[i]);
    }
    nx_result_t go(unsigned i, const nx_spi_segment_t* seg, size_t count,
                   uint8_t bits, nx_time_us_t deadline = 10000) {
        return nx_spi_transaction_transfer(&words[i], seg, count, bits,
                                           deadline, &done);
    }
};
TEST_F(SpiWords, BothControllersDriveNativeWordWidthOrderPolarityAndOneCs) {
    ASSERT_EQ(start(0), NX_SUCCESS);
    ASSERT_EQ(start(1), NX_SUCCESS);
    const uint16_t request[]{0x8001, 0x1234};
    uint16_t answer[2]{};
    const nx_spi_segment_t seq[]{{request, answer, 2, 0},
                                 {nullptr, nullptr, 1, 0xa55a}};
    ASSERT_EQ(go(1, seq, 2, 16), NX_SUCCESS);
    ASSERT_EQ(wire[1].words.size(), 3U);
    EXPECT_EQ(done, 3U);
    EXPECT_EQ(wire[1].words[0].value, 0x8001U);
    EXPECT_EQ(wire[1].words[1].value, 0x1234U);
    EXPECT_EQ(wire[1].words[2].value, 0xa55aU);
    EXPECT_EQ(answer[0], 0xb001U);
    EXPECT_EQ(answer[1], 0xb002U);
    EXPECT_NE(wire[1].words[0].control & SPI_CTL0_FF16, 0U);
    EXPECT_EQ(wire[1].words[0].control & (SPI_CTL0_LF | 3U), SPI_CTL0_LF | 3U);
    EXPECT_EQ(wire[1].selected, 1U);
    EXPECT_EQ(wire[1].released, 2U);
    uint8_t byte = 0;
    nx_spi_segment_t seg{nullptr, &byte, 1, 0xcd};
    ASSERT_EQ(go(0, &seg, 1, 8), NX_SUCCESS);
    EXPECT_EQ(byte, 1U);
    EXPECT_EQ(wire[0].words[0].value, 0xcdU);
    EXPECT_EQ(wire[0].words[0].control & (SPI_CTL0_FF16 | SPI_CTL0_LF | 3U),
              0U);
    EXPECT_EQ(wire[0].words[0].control & SPI_CTL0_PSC,
              GD_SPI_CLOCK_HZ == 8000000U ? SPI_PSC_8 : SPI_PSC_16);
    ASSERT_EQ(go(1, &seg, 1, 8), NX_SUCCESS);
    EXPECT_EQ(wire[1].words.back().control & SPI_CTL0_FF16, 0U);
}
TEST_F(SpiWords, CompletionCountsOnlyDrainedWordsAndTheOtherMasterCanProceed) {
    ASSERT_EQ(start(0), NX_SUCCESS);
    ASSERT_EQ(start(1), NX_SUCCESS);
    uint16_t rx[3]{0xff, 0xff, 0xff};
    const nx_spi_segment_t seg{nullptr, rx, 3, 0xbeef};
    wire[0].fail_at = 2;
    EXPECT_EQ(go(0, &seg, 1, 16, 18), NX_ERROR_TIMEOUT);
    EXPECT_EQ(done, 1U);
    EXPECT_EQ(rx[0], 0xb001U);
    EXPECT_EQ(rx[1], 0xffU);
    EXPECT_EQ(rx[2], 0xffU);
    EXPECT_EQ(go(0, &seg, 1, 16), NX_ERROR_STATE);
    EXPECT_EQ(wire[0].words.size(), 2U);
    ASSERT_EQ(go(1, &seg, 1, 16), NX_SUCCESS);
    EXPECT_EQ(nx_spi_port_recover(&bus[0]), NX_SUCCESS);
    EXPECT_EQ(wire[0].words.size(), 2U);
}
TEST_F(SpiWords, CsLossNeverReportsAnUnfinishedWordOrReplaysIt) {
    ASSERT_EQ(start(1), NX_SUCCESS);
    uint8_t input[2]{0x7c, 0x7c};
    nx_spi_segment_t seg{nullptr, input, 2, 0xff};
    wire[1].steal_at = 1;
    EXPECT_EQ(go(1, &seg, 1, 8), NX_ERROR_IO);
    EXPECT_EQ(done, 0U);
    EXPECT_EQ(input[0], 0x7cU);
    EXPECT_EQ(wire[1].words.size(), 1U);
    EXPECT_EQ(nx_spi_port_recover(&bus[1]), NX_SUCCESS);
    wire[1].fail_at = 2;
    wire[1].reset_stuck = true;
    EXPECT_EQ(go(1, &seg, 1, 8, 30), NX_ERROR_IO);
    EXPECT_EQ(done, 0U);
    EXPECT_TRUE(RCU_APB1RST & RCU_APB1RST_SPI1RST);
    EXPECT_EQ(nx_spi_port_recover(&bus[1]), NX_ERROR_IO);
    wire[1].reset_stuck = false;
    EXPECT_EQ(nx_spi_port_recover(&bus[1]), NX_SUCCESS);
    EXPECT_EQ(wire[1].words.size(), 2U);
}
TEST_F(SpiWords, StatusFaultsAtTheFirstReceiveLeaveTheWordAndPeerUntouched) {
    ASSERT_EQ(start(0), NX_SUCCESS);
    uint16_t receive = 0x73dc;
    const nx_spi_segment_t seg{nullptr, &receive, 1, 0};
    for (uint32_t error :
         {SPI_STAT_RXORERR, SPI_STAT_CONFERR, SPI_STAT_CRCERR, SPI_STAT_FERR}) {
        wire[0].errors = error;
        EXPECT_EQ(go(0, &seg, 1, 16), NX_ERROR_IO);
        EXPECT_EQ(done, 0U);
        EXPECT_EQ(receive, 0x73dcU);
        EXPECT_TRUE(owner[0].fault);
        EXPECT_EQ(nx_spi_port_recover(&bus[0]), NX_SUCCESS);
    }
}
TEST_F(SpiWords, ASecondControllersRegistersCannotBeUserReceiveStorage) {
    ASSERT_EQ(start(1), NX_SUCCESS);
    const nx_spi_segment_t seg{nullptr, reinterpret_cast<void*>(SPI0), 1, 0};
    EXPECT_EQ(go(1, &seg, 1, 16), NX_ERROR_INVALID);
    EXPECT_EQ(done, 53U);
    EXPECT_EQ(wire[1].selected, 0U);
}
TEST_F(SpiWords, StoppedTimeIsBoundedAndForeignChipSelectIsNotReleased) {
    ASSERT_EQ(start(0), NX_SUCCESS);
    uint8_t data{};
    nx_spi_segment_t seg{nullptr, &data, 1, 0xff};
    wire[0].fail_at = 1;
    wire[0].freeze = true;
    stopped_time = true;
    EXPECT_EQ(go(0, &seg, 1, 8), NX_ERROR_IO);
    EXPECT_EQ(done, 0U);
    EXPECT_TRUE(owner[0].fault);
    EXPECT_EQ(nx_spi_port_recover(&bus[0]), NX_ERROR_IO);
    wire[0].freeze = false;
    stopped_time = false;
    EXPECT_EQ(nx_spi_port_recover(&bus[0]), NX_SUCCESS);
    EXPECT_EQ(wire[0].words.size(), 1U);
}
TEST_F(SpiWords, RejectAlignmentAliasesAndForeignPinsBeforeChipSelect) {
    ASSERT_EQ(start(1), NX_SUCCESS);
    alignas(2) uint8_t raw[4]{};
    nx_spi_segment_t seg{nullptr, &raw[1], 1, 0};
    EXPECT_EQ(go(1, &seg, 1, 16), NX_ERROR_INVALID);
    seg.rx = &owner[1];
    EXPECT_EQ(go(1, &seg, 1, 16), NX_ERROR_INVALID);
    seg.rx = reinterpret_cast<void*>(SPI1);
    EXPECT_EQ(go(1, &seg, 1, 16), NX_ERROR_INVALID);
    seg.rx = nullptr;
    seg.words = 257;
    EXPECT_EQ(go(1, &seg, 1, 16), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(done, 53U);
    EXPECT_EQ(wire[1].selected, 0U);
#ifdef GD32F403
    GPIO_CTL1(GPIOB) ^= UINT32_C(2) << 20;
#else
    GPIO_AFSEL1(GPIOB) ^= UINT32_C(2) << 20;
#endif
    EXPECT_EQ(nx_gd32_spi_close(&owner[1]), NX_ERROR_BUSY);
#ifdef GD32F403
    GPIO_CTL1(GPIOB) ^= UINT32_C(2) << 20;
#else
    GPIO_AFSEL1(GPIOB) ^= UINT32_C(2) << 20;
#endif
    EXPECT_EQ(nx_gd32_spi_close(&owner[1]), NX_SUCCESS);
}
TEST_F(SpiWords,
       ExistingByteFaceStillAcceptsInPlaceDataAndPreservesInactiveGate) {
    ASSERT_EQ(start(0), NX_SUCCESS);
    nx_spi_endpoint_t ep{&nx_gd32_spi_endpoint_ops, &child[0]};
    uint8_t buf[] = {0x23, 0xa3};
    ASSERT_EQ(nx_spi_endpoint_transfer(&ep, buf, buf, 2, 1000, &done),
              NX_SUCCESS);
    EXPECT_EQ(done, 2U);
    EXPECT_EQ(buf[0], 1U);
    EXPECT_EQ(buf[1], 2U);
    EXPECT_EQ(wire[0].words[1].value, 0xa3U);
    RCU_APB1EN |= RCU_APB1EN_SPI1EN;
    EXPECT_EQ(start(1), NX_ERROR_BUSY);
    EXPECT_TRUE(RCU_APB1EN & RCU_APB1EN_SPI1EN);
    uint8_t x{};
    nx_spi_segment_t seg{nullptr, &x, 1, 0};
    child[0].max_hz = 1;
    EXPECT_EQ(go(0, &seg, 1, 8), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(wire[0].selected, 1U);
}
} /* namespace */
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
extern "C" nx_time_us_t nx_time_now_us(void) {
    for (unsigned i = 0; i < 2U; ++i)
        if (wire[i].remaining && wire[i].words.size() != wire[i].fail_at &&
            !--wire[i].remaining) {
            SPI_STAT(regs[i]) &= ~SPI_STAT_TRANS;
            SPI_STAT(regs[i]) |= SPI_STAT_TBE;
        }
    return stopped_time ? ticks : ++ticks;
}
extern "C" void nx_arch_dsb(void) {
    for (unsigned i = 0; i < 2U; ++i) {
        const uint32_t bit = 1U << pins[i], op = GPIO_BOP(banks[i]),
                       old = GPIO_OCTL(banks[i]);
        if (!wire[i].freeze || !(op & bit))
            GPIO_OCTL(banks[i]) = (old | (op & 0xffffU)) & ~(op >> 16);
        GPIO_BOP(banks[i]) = 0U;
        if ((GPIO_OCTL(banks[i]) ^ old) & bit) {
            if (old & bit) {
                if (SPI_CTL0(regs[i]) & SPI_CTL0_SPIEN)
                    ++wire[i].selected;
            } else {
                EXPECT_FALSE(SPI_STAT(regs[i]) & SPI_STAT_TRANS);
                ++wire[i].released;
            }
        }
    }
}
extern "C" void __real_rcu_periph_reset_disable(rcu_periph_reset_enum);
extern "C" void __wrap_rcu_periph_reset_disable(rcu_periph_reset_enum line) {
    const unsigned i = line == RCU_SPI0RST ? 0U : 1U;
    ASSERT_EQ(line, i == 0 ? RCU_SPI0RST : RCU_SPI1RST);
    if (wire[i].reset_stuck)
        return;
    __real_rcu_periph_reset_disable(line);
    SPI_CTL0(regs[i]) = SPI_CTL1(regs[i]) = 0;
    SPI_STAT(regs[i]) = SPI_STAT_TBE;
    wire[i].remaining = 0;
}
extern "C" void __real_spi_i2s_data_transmit(uint32_t, uint16_t);
extern "C" void __wrap_spi_i2s_data_transmit(uint32_t spi, uint16_t data) {
    const unsigned i = index_for(spi);
    auto& w = wire[i];
    ASSERT_FALSE(GPIO_OCTL(banks[i]) & (1U << pins[i]));
    ASSERT_FALSE(SPI_STAT(spi) & SPI_STAT_TRANS);
    __real_spi_i2s_data_transmit(spi, data);
    w.words.push_back({SPI_CTL0(spi), static_cast<uint16_t>(SPI_DATA(spi))});
    SPI_DATA(spi) = static_cast<uint32_t>(0xb000U + w.words.size());
    SPI_STAT(spi) = SPI_STAT_TRANS | SPI_STAT_RBNE | w.errors;
    w.remaining = 3;
    if (w.steal_at == w.words.size())
        GPIO_OCTL(banks[i]) |= 1U << pins[i];
}
extern "C" uint16_t __real_spi_i2s_data_receive(uint32_t);
extern "C" uint16_t __wrap_spi_i2s_data_receive(uint32_t spi) {
    EXPECT_TRUE(SPI_STAT(spi) & SPI_STAT_RBNE);
    uint16_t r = __real_spi_i2s_data_receive(spi);
    SPI_STAT(spi) &= ~SPI_STAT_RBNE;
    return r;
}
