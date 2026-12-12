/**
 * \file spi_quad_cases.hpp
 * \brief Exercise the shared phase engine through each family's real SPI SPL.
 * \author Nexus Team
 */
#include <gtest/gtest.h>
#include <sys/mman.h>
#include <vector>
namespace {
struct Byte {
    uint32_t mode;
    uint8_t value;
};
struct Hardware {
    uint64_t now{};
    uint32_t mode_on_select{};
    unsigned tail{}, assertions{}, deselections{}, reads{}, resets{};
    bool stall{}, no_clock{}, fail_release{}, steal_cs{}, frozen_cs{};
    std::vector<Byte> frames;
} hw;
class Quad : public testing::Test {
  protected:
    nx_gd_quad_t owner{};
    nx_gd_quad_config_t cfg{quad_base, quad_gpio, quad_clock, 1000000U};
    nx_spi_multiline_port_t port{&nx_gd_quad_ops, &owner};
    size_t complete{91};
    void* area{MAP_FAILED};
    void SetUp() override {
        area = mmap(reinterpret_cast<void*>(0x40000000U), 0x30000,
                    PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        ASSERT_NE(area, MAP_FAILED);
        hw = {};
        enable_banks();
    }
    void TearDown() override {
        if (area == MAP_FAILED)
            return;
        hw.fail_release = hw.frozen_cs = false;
        if (owner.ready && owner.fault) {
            (void)nx_spi_multiline_recover(&port);
        }
        EXPECT_EQ(nx_gd_quad_close(&owner), NX_SUCCESS);
        munmap(area, 0x30000);
    }
    nx_result_t run(const nx_spi_segment_t* s, const uint8_t* l, size_t n,
                    nx_time_us_t d = 1000) {
        return nx_spi_multiline_transfer(&port, s, l, n, d, &complete);
    }
};
TEST_F(Quad, SingleCommandQuadInputDummyAndPayloadUseOneCsAndDrainEveryTail) {
    ASSERT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_SUCCESS);
    const uint8_t header[]{0xeb, 0x21}, address[]{1, 2, 3};
    uint8_t data[2]{};
    nx_spi_segment_t phases[]{{header, nullptr, 2, 0},
                              {address, nullptr, 3, 0},
                              {nullptr, nullptr, 1, 0xa5},
                              {nullptr, data, 2, 0xff}};
    const uint8_t lanes[]{1, 4, 4, 4};
    ASSERT_EQ(run(phases, lanes, 4), NX_SUCCESS);
    EXPECT_EQ(complete, 8U);
    ASSERT_EQ(hw.frames.size(), 8U);
    EXPECT_EQ(hw.frames[1].mode, single_mode);
    EXPECT_EQ(hw.frames[2].mode, SPI_QCTL_QMOD);
    EXPECT_EQ(hw.frames[4].value, 3U);
    EXPECT_EQ(hw.frames[5].mode, SPI_QCTL_QMOD | SPI_QCTL_QRD);
    EXPECT_EQ(hw.frames[5].value, 0xa5U);
    EXPECT_EQ(data[0], 0xa7U);
    EXPECT_EQ(data[1], 0xa8U);
    EXPECT_EQ(hw.reads, 5U);
    EXPECT_EQ(hw.assertions, 1U);
    EXPECT_EQ(hw.deselections, 2U);
    EXPECT_EQ(SPI_CTL0(quad_base), 0U);
    EXPECT_EQ(SPI_QCTL(quad_base), 0U);
}
TEST_F(Quad, SingleQuadSingleTransfersAndNoImplicitReadForQuadWrites) {
    ASSERT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_SUCCESS);
    uint8_t bytes[]{0x32, 0xf1, 0x7e, 0x80}, out{};
    const nx_spi_segment_t s[]{{bytes, nullptr, 1, 0},
                               {bytes + 1, nullptr, 3, 0},
                               {nullptr, &out, 1, 0xff}};
    const uint8_t lanes[]{1, 4, 1};
    ASSERT_EQ(run(s, lanes, 3), NX_SUCCESS);
    EXPECT_EQ(complete, 5U);
    EXPECT_EQ(hw.reads, 2U);
    EXPECT_EQ(out, 0xa5U);
    EXPECT_EQ(hw.frames[4].mode, single_mode);
}
TEST_F(Quad, FirstQuadReadReleasesAllDataLanesBeforeSelectingThePeer) {
    ASSERT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_SUCCESS);
    uint8_t byte{}, width = 4;
    const nx_spi_segment_t phase{nullptr, &byte, 1, 0xff};
    ASSERT_EQ(run(&phase, &width, 1), NX_SUCCESS);
    EXPECT_EQ(hw.mode_on_select, SPI_QCTL_QMOD | SPI_QCTL_QRD);
}
TEST_F(Quad, UnsupportedDualDuplexAndStorageAliasesHaveNoEffects) {
    ASSERT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_SUCCESS);
    uint8_t data[3]{}, tx[3]{}, lanes[1]{2U};
    nx_spi_segment_t s{nullptr, data, 3, 0};
    EXPECT_EQ(run(&s, lanes, 1), NX_ERROR_UNSUPPORTED);
    lanes[0] = 4U;
    s.tx = tx;
    EXPECT_EQ(run(&s, lanes, 1), NX_ERROR_INVALID);
    s.tx = nullptr;
    s.rx = lanes;
    EXPECT_EQ(run(&s, lanes, 1), NX_ERROR_INVALID);
    s.rx = &owner;
    EXPECT_EQ(run(&s, lanes, 1), NX_ERROR_INVALID);
    s.rx = nullptr;
    s.words = 257;
    EXPECT_EQ(run(&s, lanes, 1), NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(complete, 91U);
    EXPECT_EQ(hw.assertions, 0U);
}
TEST_F(Quad, DeadlineAndStalledTimebaseQuarantineTransferUntilRecovery) {
    ASSERT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_SUCCESS);
    uint8_t data[]{0x38};
    const uint8_t widths[]{4};
    nx_spi_segment_t s{data, nullptr, 1, 0};
    hw.stall = true;
    EXPECT_EQ(run(&s, widths, 1, 15), NX_ERROR_TIMEOUT);
    EXPECT_EQ(complete, 0U);
    EXPECT_EQ(run(&s, widths, 1), NX_ERROR_STATE);
    EXPECT_NE(GPIO_OCTL(quad_gpio) & quad_cs, 0U);
    ASSERT_EQ(nx_spi_multiline_recover(&port), NX_SUCCESS);
    hw.no_clock = true;
    EXPECT_EQ(run(&s, widths, 1), NX_ERROR_IO);
    hw.no_clock = hw.stall = false;
    ASSERT_EQ(nx_spi_multiline_recover(&port), NX_SUCCESS);
    EXPECT_EQ(run(&s, widths, 1), NX_SUCCESS);
    EXPECT_EQ(hw.frames.size(), 3U);
}
TEST_F(Quad,
       EarlyChipSelectWithdrawalInvalidatesTheFrameAndPreventsTheNextByte) {
    ASSERT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_SUCCESS);
    uint8_t data[]{1, 2};
    const uint8_t widths[]{4};
    nx_spi_segment_t s{data, nullptr, 2, 0};
    hw.steal_cs = true;
    EXPECT_EQ(run(&s, widths, 1), NX_ERROR_IO);
    EXPECT_EQ(hw.frames.size(), 1U);
    EXPECT_EQ(complete, 0U);
}
TEST_F(Quad, FailedOwnedResetCanBeRetriedThroughColdClose) {
    ASSERT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_SUCCESS);
    uint8_t data{};
    const uint8_t lanes[]{4};
    nx_spi_segment_t s{nullptr, &data, 1, 0};
    hw.stall = hw.fail_release = true;
    EXPECT_EQ(run(&s, lanes, 1, 11), NX_ERROR_IO);
    EXPECT_NE(RCU_APB2RST & quad_reset_bit, 0U);
    EXPECT_NE(RCU_APB2EN & quad_gate_bit, 0U);
    hw.stall = hw.fail_release = false;
    EXPECT_EQ(nx_gd_quad_close(&owner), NX_SUCCESS);
    EXPECT_EQ(RCU_APB2EN & quad_gate_bit, 0U);
}
TEST_F(Quad, FailedCsWithdrawalRetainsRecoveryWithoutReplayingTheFrame) {
    ASSERT_EQ(nx_gd_quad_prepare(&owner, &cfg), NX_SUCCESS);
    uint8_t byte = 0x09, width = 4;
    const nx_spi_segment_t s{&byte, nullptr, 1, 0};
    hw.frozen_cs = true;
    EXPECT_EQ(run(&s, &width, 1), NX_ERROR_IO);
    EXPECT_EQ(complete, 1U);
    EXPECT_EQ(GPIO_OCTL(quad_gpio) & quad_cs, 0U);
    EXPECT_EQ(run(&s, &width, 1), NX_ERROR_STATE);
    EXPECT_EQ(nx_spi_multiline_recover(&port), NX_ERROR_IO);
    hw.frozen_cs = false;
    ASSERT_EQ(nx_spi_multiline_recover(&port), NX_SUCCESS);
    EXPECT_EQ(hw.frames.size(), 1U);
    EXPECT_NE(GPIO_OCTL(quad_gpio) & quad_cs, 0U);
}
} /* namespace */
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
    if (hw.tail && !hw.stall && !--hw.tail) {
        SPI_STAT(quad_base) &= ~SPI_STAT_TRANS;
        SPI_STAT(quad_base) |= SPI_STAT_TBE;
    }
    return hw.no_clock ? hw.now : ++hw.now;
}
extern "C" void nx_arch_dsb(void) {
    const auto step = GPIO_BOP(quad_gpio), old = GPIO_OCTL(quad_gpio);
    if (!hw.frozen_cs || !(step & quad_cs))
        GPIO_OCTL(quad_gpio) = (old | (step & 0xffffU)) & ~(step >> 16U);
    GPIO_BOP(quad_gpio) = 0;
    if ((GPIO_OCTL(quad_gpio) ^ old) & quad_cs) {
        if (old & quad_cs) {
            ++hw.assertions;
            hw.mode_on_select = SPI_QCTL(quad_base);
            if (SPI_CTL0(quad_base) & SPI_CTL0_SPIEN)
                check_pad_mode(hw.mode_on_select);
        } else {
            ++hw.deselections;
            EXPECT_FALSE(SPI_STAT(quad_base) & SPI_STAT_TRANS);
        }
    }
}
extern "C" void __real_rcu_periph_reset_disable(rcu_periph_reset_enum);
extern "C" void __wrap_rcu_periph_reset_disable(rcu_periph_reset_enum reg) {
    EXPECT_EQ(reg, quad_reset);
    if (hw.fail_release)
        return;
    __real_rcu_periph_reset_disable(reg);
    ++hw.resets;
    hw.tail = 0;
    SPI_CTL0(quad_base) = 0;
    SPI_CTL1(quad_base) = 0;
    SPI_QCTL(quad_base) = 0;
    SPI_STAT(quad_base) = SPI_STAT_TBE;
}
extern "C" void __real_spi_i2s_data_transmit(uint32_t, uint16_t);
extern "C" void __wrap_spi_i2s_data_transmit(uint32_t base, uint16_t byte) {
    EXPECT_EQ(base, quad_base);
    EXPECT_FALSE(SPI_STAT(base) & SPI_STAT_TRANS);
    EXPECT_FALSE(GPIO_OCTL(quad_gpio) & quad_cs);
    check_pad_mode(SPI_QCTL(base));
    __real_spi_i2s_data_transmit(base, byte);
    hw.frames.push_back({SPI_QCTL(base), static_cast<uint8_t>(SPI_DATA(base))});
    SPI_DATA(base) = static_cast<uint32_t>(0xa0U + hw.frames.size());
    SPI_STAT(base) =
        SPI_STAT_TRANS | (SPI_QCTL(base) == SPI_QCTL_QMOD
                              ? 0U
                              : static_cast<uint32_t>(SPI_STAT_RBNE));
    hw.tail = 3;
    if (hw.steal_cs)
        GPIO_OCTL(quad_gpio) |= quad_cs;
}
extern "C" uint16_t __real_spi_i2s_data_receive(uint32_t);
extern "C" uint16_t __wrap_spi_i2s_data_receive(uint32_t base) {
    EXPECT_TRUE(SPI_STAT(base) & SPI_STAT_RBNE);
    auto value = __real_spi_i2s_data_receive(base);
    SPI_STAT(base) &= ~SPI_STAT_RBNE;
    ++hw.reads;
    return value;
}
