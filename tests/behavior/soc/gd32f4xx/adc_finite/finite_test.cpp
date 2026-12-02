/**
 * \file finite_test.cpp
 * \brief GD32F470 finite ADC burst, DMA errors and retained buffer evidence
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-02
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "finite.h"
#include "gd32f4xx_dma.h"
#include "gd32f4xx_timer.h"
#include "gd_adc_ip.h"
#include "nexus/arch/arch.h"
#include <array>
#include <gtest/gtest.h>
#include <sys/mman.h>
bool gd_finite_irq, gd_finite_pending, gd_finite_active;
uint32_t gd_finite_priority;
namespace {
std::array<uint32_t, 256> adc, rcu, gpio, timer, dma;
uint32_t reps, transfers, periods, drops;
nx_time_us_t now;
bool hold_channel, hold_ack, late_error, late_overrun, hold_timer_flag;
bool hold_calibration;
constexpr uintptr_t sram = 0x20000000;
uint16_t* bytes = reinterpret_cast<uint16_t*>(sram);
void compare_and_overflow() {
    if (!(timer[0] & TIMER_CTL0_CEN))
        return;
    ++periods;
    EXPECT_EQ(timer[0x20 / 4], 0U);
    EXPECT_EQ(timer[0x44 / 4], 0U);
    EXPECT_GT(timer[0x38 / 4], 0U);
    EXPECT_LT(timer[0x38 / 4], timer[0x2c / 4]);
    timer[0x10 / 4] |= TIMER_INTF_CH1IF;
    if ((adc[2] & ADC_CTL1_ETMRC) == (1U << 28) &&
        (adc[2] & ADC_CTL1_ETSRC) == (1U << 24) && (adc[2] & ADC_CTL1_DMA)) {
        if ((dma[0x10 / 4] & 1U) && dma[0x14 / 4]) {
            EXPECT_EQ(dma[0x18 / 4], ADC0 + 0x4cU);
            EXPECT_EQ((dma[0x10 / 4] >> 25) & 7U, 0U);
            EXPECT_EQ((dma[0x10 / 4] >> 11) & 15U, 5U);
            auto* target = reinterpret_cast<uint16_t*>(
                static_cast<uintptr_t>(dma[0x1c / 4]));
            target[transfers] = static_cast<uint16_t>(transfers + 0x30U);
            ++transfers;
            if (!--dma[0x14 / 4]) {
                dma[0] |= DMA_INTF_FTFIF;
                dma[0x10 / 4] &= ~1U;
                gd_finite_pending = true;
            }
        } else
            ++drops;
    }
    if (!reps) {
        timer[0x10 / 4] |= TIMER_INTF_UPIF;
        if (timer[0] & TIMER_CTL0_SPM)
            timer[0] &= ~1U;
    } else
        --reps;
}
class GdAdcFinite : public testing::Test {
  protected:
    nx_gd_adc_finite_t owner{};
    nx_dma_memory_region_t region{sram, 4096,
                                  NX_DMA_MEMORY_READ | NX_DMA_MEMORY_WRITE};
    nx_gd_adc_finite_config_t config{&region, 1, 5};
    nx_adc_port_t port{&nx_gd_adc_finite_ops, &owner};
    nx_stream_t stream{};
    nx_stream_slot_t slot{};
    static void SetUpTestSuite() {
        ASSERT_EQ(mmap(bytes, 4096, PROT_READ | PROT_WRITE,
                       MAP_FIXED_NOREPLACE | MAP_PRIVATE | MAP_ANONYMOUS, -1,
                       0),
                  bytes);
    }
    static void TearDownTestSuite() {
        munmap(bytes, 4096);
    }
    void SetUp() override {
        adc = {};
        rcu = {};
        gpio = {};
        timer = {};
        dma = {};
        dma[0x24 / 4] = 0x21U;
        timer[0x2c / 4] = 0xffff;
        rcu[0x30 / 4] = RCU_AHB1EN_DMA1EN;
        now = 0;
        reps = transfers = periods = drops = 0;
        gd_finite_irq = gd_finite_pending = gd_finite_active = hold_channel =
            hold_ack = late_error = late_overrun = hold_timer_flag = false;
        hold_calibration = false;
        gd_finite_priority = 11;
        std::fill(bytes, bytes + 258, 0xbeef);
    }
    void begin(size_t n) {
        ASSERT_EQ(nx_gd_adc_finite_prepare(&owner, &config), NX_SUCCESS);
        slot.data = reinterpret_cast<uint8_t*>(bytes);
        slot.capacity = 2U * n;
        ASSERT_EQ(nx_stream_initialize(&stream, &slot, 1), NX_SUCCESS);
        ASSERT_EQ(nx_adc_port_stream_start(&port, &stream, 1000), NX_SUCCESS);
    }
};
TEST_F(GdAdcFinite, HardwareStopsAtOneTwoAndMaximumCountAndKeepsCanary) {
    for (auto n : {1U, 2U, 256U}) {
        SCOPED_TRACE(n);
        SetUp();
        begin(n);
        for (unsigned i = 0; i < n + 3U; i++)
            compare_and_overflow();
        EXPECT_EQ(transfers, n);
        EXPECT_EQ(periods, n);
        EXPECT_EQ(drops, 0U);
        EXPECT_EQ(bytes[n], 0xbeefU);
        nx_gd_adc_finite_irq(&owner);
        ASSERT_EQ(nx_adc_port_stream_service(&port), NX_SUCCESS);
        nx_stream_block_t block{};
        ASSERT_EQ(nx_stream_acquire(&stream, &block), NX_SUCCESS);
        EXPECT_EQ(block.length, n * 2U);
        EXPECT_EQ(block.flags, NX_STREAM_BOUNDARY_TRIGGER);
        EXPECT_EQ(nx_adc_port_stream_stop(&port), NX_ERROR_BUSY);
        ASSERT_EQ(nx_stream_release(&stream, &block), NX_SUCCESS);
        EXPECT_EQ(nx_adc_port_stream_stop(&port), NX_SUCCESS);
        EXPECT_EQ(nx_gd_adc_finite_close(&owner), NX_SUCCESS);
        EXPECT_EQ(rcu[0x44 / 4], 0U);
        EXPECT_EQ(rcu[0x30 / 4], RCU_AHB1EN_DMA1EN);
    }
}
TEST_F(GdAdcFinite,
       CancellationCannotReturnStorageUntilDisabledChannelIsReadBack) {
    begin(8);
    compare_and_overflow();
    hold_channel = true;
    EXPECT_EQ(nx_adc_port_stream_stop(&port), NX_ERROR_BUSY);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FILLING);
    EXPECT_EQ(timer[0], 0U);
    EXPECT_EQ(adc[2] & ADC_CTL1_ADCON, 0U);
    hold_channel = false;
    EXPECT_EQ(nx_adc_port_stream_stop(&port), NX_SUCCESS);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FREE);
    EXPECT_EQ(dma[0x1c / 4], 0U);
    ASSERT_EQ(nx_stream_initialize(&stream, &slot, 1), NX_SUCCESS);
    EXPECT_EQ(nx_adc_port_stream_start(&port, &stream, 1000), NX_SUCCESS);
    EXPECT_EQ(nx_gd_adc_finite_close(&owner), NX_SUCCESS);
}
TEST_F(GdAdcFinite,
       ForeignAddressPreventsAcknowledgingFlagsOrAbortingUntilRestored) {
    begin(8);
    dma[0x1c / 4] += 32;
    dma[0] = DMA_INTF_TAEIF;
    nx_gd_adc_finite_irq(&owner);
    EXPECT_EQ(dma[0], DMA_INTF_TAEIF);
    EXPECT_EQ(nx_adc_port_stream_stop(&port), NX_ERROR_BUSY);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FILLING);
    dma[0x1c / 4] -= 32;
    EXPECT_EQ(nx_adc_port_stream_stop(&port), NX_SUCCESS);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FREE);
    EXPECT_EQ(nx_gd_adc_finite_close(&owner), NX_SUCCESS);
}
TEST_F(GdAdcFinite, DmaErrorAfterTransferAndUnclearedFlagCannotPublish) {
    begin(2);
    compare_and_overflow();
    compare_and_overflow();
    late_error = hold_ack = true;
    EXPECT_EQ(nx_adc_port_stream_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FILLING);
    hold_ack = false;
    EXPECT_EQ(nx_adc_port_stream_service(&port), NX_ERROR_IO);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FREE);
    EXPECT_EQ(nx_adc_port_stream_stop(&port), NX_SUCCESS);
    EXPECT_EQ(nx_gd_adc_finite_close(&owner), NX_SUCCESS);
}
TEST_F(GdAdcFinite, AdcOverrunAndClockLossDoNotPublishPartialData) {
    begin(6);
    compare_and_overflow();
    adc[0] |= ADC_STAT_ROVF;
    rcu[0x30 / 4] &= ~RCU_AHB1EN_DMA1EN;
    EXPECT_EQ(nx_adc_port_stream_service(&port), NX_ERROR_BUSY);
    EXPECT_TRUE(dma[0x10 / 4] & 1U);
    EXPECT_EQ(timer[0], 0U);
    EXPECT_EQ(adc[2], 0U);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FILLING);
    rcu[0x30 / 4] |= RCU_AHB1EN_DMA1EN;
    EXPECT_EQ(nx_adc_port_stream_service(&port), NX_ERROR_IO);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FREE);
    EXPECT_EQ(nx_gd_adc_finite_close(&owner), NX_SUCCESS);
}
TEST_F(GdAdcFinite, RejectsInvalidTimerRateStorageAndOverlapBeforeBorrow) {
    ASSERT_EQ(nx_gd_adc_finite_prepare(&owner, &config), NX_SUCCESS);
    slot.data = reinterpret_cast<uint8_t*>(bytes);
    slot.capacity = 514;
    ASSERT_EQ(nx_stream_initialize(&stream, &slot, 1), NX_SUCCESS);
    EXPECT_EQ(nx_adc_port_stream_start(&port, &stream, 1000), NX_ERROR_INVALID);
    slot.capacity = 32;
    for (uint32_t rate : {0U, 100U, 16001U, 32000U})
        EXPECT_EQ(nx_adc_port_stream_start(&port, &stream, rate),
                  NX_ERROR_INVALID);
    slot.data = reinterpret_cast<uint8_t*>(sram + 4090);
    EXPECT_EQ(nx_adc_port_stream_start(&port, &stream, 1000),
              NX_ERROR_PERMISSION);
    EXPECT_EQ(stream.outstanding, 0U);
    EXPECT_EQ(timer[0], 0U);
    slot.data = reinterpret_cast<uint8_t*>(bytes);
    ASSERT_EQ(nx_adc_port_stream_start(&port, &stream, 1000), NX_SUCCESS);
    EXPECT_EQ(nx_adc_port_info(&port, reinterpret_cast<nx_adc_info_t*>(bytes)),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_gd_adc_finite_close(&owner), NX_SUCCESS);
}
TEST_F(GdAdcFinite, FalseDmaCompletionAndExpiredTimerNeverPublishShortPrefix) {
    begin(16);
    compare_and_overflow();
    dma[0] |= DMA_INTF_FTFIF;
    dma[0x10 / 4] &= ~1U;
    nx_gd_adc_finite_irq(&owner);
    EXPECT_EQ(nx_adc_port_stream_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FILLING);
    now += 30000;
    EXPECT_EQ(nx_adc_port_stream_service(&port), NX_ERROR_IO);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FREE);
    EXPECT_EQ(nx_gd_adc_finite_close(&owner), NX_SUCCESS);
}
TEST_F(GdAdcFinite,
       ReplacedTriggerTimingStopsAdcAndNeverPublishesAsSelectedRate) {
    begin(4);
    compare_and_overflow();
    ++timer[0x38 / 4];
    EXPECT_EQ(nx_adc_port_stream_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(adc[2], 0U);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FILLING);
    --timer[0x38 / 4];
    EXPECT_EQ(nx_adc_port_stream_service(&port), NX_ERROR_IO);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FREE);
    EXPECT_EQ(nx_gd_adc_finite_close(&owner), NX_SUCCESS);
}

TEST_F(GdAdcFinite, LateAdcOverrunPowersDownAndNextSessionCalibratesAgain) {
    begin(2);
    compare_and_overflow();
    compare_and_overflow();
    late_overrun = true;
    EXPECT_EQ(nx_adc_port_stream_service(&port), NX_ERROR_IO);
    EXPECT_FALSE(late_overrun);
    EXPECT_EQ(adc[2], 0U);
    EXPECT_FALSE(owner.adc.calibrated);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FREE);
    ASSERT_EQ(nx_adc_port_stream_stop(&port), NX_SUCCESS);
    ASSERT_EQ(nx_stream_initialize(&stream, &slot, 1), NX_SUCCESS);
    ASSERT_EQ(nx_adc_port_stream_start(&port, &stream, 1000), NX_SUCCESS);
    EXPECT_TRUE(owner.adc.calibrated);
    EXPECT_EQ(nx_gd_adc_finite_close(&owner), NX_SUCCESS);
}
TEST_F(GdAdcFinite, RecalibrationTimeoutCanBeRetriedWithoutAPayloadBorrow) {
    begin(2);
    ASSERT_EQ(nx_adc_port_stream_stop(&port), NX_SUCCESS);
    ASSERT_FALSE(owner.adc.calibrated);
    ASSERT_EQ(nx_stream_initialize(&stream, &slot, 1), NX_SUCCESS);

    hold_calibration = true;
    EXPECT_EQ(nx_adc_port_stream_start(&port, &stream, 1000), NX_ERROR_TIMEOUT);
    EXPECT_EQ(adc[2], 0U);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FREE);
    EXPECT_FALSE(owner.adc.converter);
    EXPECT_EQ(dma[0x1c / 4], 0U);

    hold_calibration = false;
    ASSERT_EQ(nx_adc_port_stream_start(&port, &stream, 1000), NX_SUCCESS);
    EXPECT_EQ(nx_gd_adc_finite_close(&owner), NX_SUCCESS);
}
TEST_F(GdAdcFinite, InterruptWitnessedSubstitutionAndStuckTimerFlagRetainLoan) {
    begin(2);
    compare_and_overflow();
    compare_and_overflow();
    dma[0x18 / 4] += 4U;
    nx_gd_adc_finite_irq(&owner);
    EXPECT_NE(dma[0] & DMA_INTF_FTFIF, 0U);
    dma[0x18 / 4] -= 4U;
    hold_timer_flag = true;
    EXPECT_EQ(nx_adc_port_stream_service(&port), NX_ERROR_BUSY);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FILLING);
    hold_timer_flag = false;
    EXPECT_EQ(nx_adc_port_stream_service(&port), NX_ERROR_IO);
    EXPECT_EQ(slot.state, NX_STREAM_SLOT_FREE);
    EXPECT_EQ(nx_gd_adc_finite_close(&owner), NX_SUCCESS);
}

} /* namespace */
extern "C" volatile uint32_t* gd_finite_reg(uint32_t addr) {
    if (addr == ADC0 + 8U && !(adc[2] & ADC_CTL1_ADCON))
        adc[2] &= ~static_cast<uint32_t>(ADC_CTL1_CLB);
    if (addr >= ADC0 && addr < ADC0 + sizeof(adc))
        return &adc[(addr - ADC0) / 4];
    if (addr >= TIMER0 && addr < TIMER0 + sizeof(timer))
        return &timer[(addr - TIMER0) / 4];
    if (addr >= GPIOC && addr < GPIOC + sizeof(gpio))
        return &gpio[(addr - GPIOC) / 4];
    if (addr >= DMA1 && addr < DMA1 + sizeof(dma))
        return &dma[(addr - DMA1) / 4];
    EXPECT_GE(addr, RCU_BASE);
    EXPECT_LT(addr, RCU_BASE + sizeof(rcu));
    return &rcu[(addr - RCU_BASE) / 4];
}
extern "C" void gd_finite_write(volatile uint32_t* p, uint32_t v) {
    if (p == &dma[8 / 4]) {
        if (!hold_ack)
            dma[0] &= ~v;
        return;
    }
    if (p == &timer[0x10 / 4] && hold_timer_flag)
        return;
    if (p == &adc[0] || p == &timer[0x10 / 4]) {
        *p &= v;
        return;
    }
    if (p == &timer[0x14 / 4]) {
        reps = timer[0x30 / 4];
        timer[0x24 / 4] = 0;
        timer[0x10 / 4] |= 1U;
        return;
    }
    if (p == &dma[0x1c / 4] && v == 0 && late_error) {
        late_error = false;
        dma[0] |= DMA_INTF_TAEIF;
    }
    if (p == &dma[0x1c / 4] && v == 0 && late_overrun) {
        late_overrun = false;
        adc[0] |= ADC_STAT_ROVF;
    }
    if (p == &dma[0x10 / 4] && hold_channel && (*p & 1U) && !(v & 1U))
        return;
    *p = v;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    if (!hold_calibration && (adc[2] & ADC_CTL1_CLB))
        adc[2] &= ~static_cast<uint32_t>(ADC_CTL1_CLB);
    return ++now;
}
extern "C" bool nx_gd32_system_ready(void) {
    return true;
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
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    return {};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t) {
}
extern "C" void nx_arch_dsb(void) {
}
