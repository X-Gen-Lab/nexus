/**
 * \file audio_test.cpp
 * \brief Exercise F403 stereo transfers and ownership through public audio I/O
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "drivers/audio/hardware.h"
}
#include <algorithm>
#include <cstring>
#include <gtest/gtest.h>
#include <sys/mman.h>
uint32_t audio_irq_enabled[80], audio_irq_pending[80], audio_irq_active[80],
    audio_irq_priority[80];
namespace {
uint64_t now;
bool masked, force_lane, move_during_copy, inject_active;
struct Storage {
    nx_gd403_audio_t owner{};
    nx_audio_blocks_request_t session{};
    nx_stream_slot_t slots[3]{};
    nx_stream_t stream{};
    uint16_t pcm[3][32]{};
};
class Gd403Audio : public testing::Test {
  protected:
    Storage data{};
    nx_dma_memory_region_t ram{reinterpret_cast<uintptr_t>(&data), sizeof(data),
                               NX_DMA_MEMORY_READ | NX_DMA_MEMORY_WRITE};
    nx_gd403_audio_config_t config{&ram,  1, {15625, 1}, 8,
                                   false, 5, 17000,      300};
    nx_audio_port_t sound{&nx_gd403_audio_ops, &data.owner};
    void* mmio{MAP_FAILED};
    void SetUp() override {
        mmio = mmap(reinterpret_cast<void*>(0x40000000U), 0x30000,
                    PROT_READ | PROT_WRITE,
                    MAP_ANONYMOUS | MAP_PRIVATE | MAP_FIXED, -1, 0);
        ASSERT_NE(mmio, MAP_FAILED);
        memset(audio_irq_enabled, 0, sizeof(audio_irq_enabled));
        memset(audio_irq_pending, 0, sizeof(audio_irq_pending));
        memset(audio_irq_active, 0, sizeof(audio_irq_active));
        memset(audio_irq_priority, 0, sizeof(audio_irq_priority));
        audio_irq_priority[DMA0_Channel4_IRQn] = 7;
        now = 100;
        masked = false;
        force_lane = false;
        move_during_copy = false;
        inject_active = false;
        SPI_STAT(SPI1) = SPI_STAT_TBE;
        SPI_I2SPSC(SPI1) = 2;
        for (size_t i = 0; i < 3; i++) {
            data.slots[i].data = reinterpret_cast<uint8_t*>(data.pcm[i]);
            data.slots[i].capacity = 64;
        }
        ASSERT_EQ(nx_stream_initialize(&data.stream, data.slots, 3),
                  NX_SUCCESS);
        nx_request_initialize(&data.session.base);
        ASSERT_EQ(nx_request_prepare(&data.session.base, 5000), NX_SUCCESS);
        data.session.tx = &data.stream;
        data.session.block_bytes = 64;
    }
    void TearDown() override {
        if (mmio != MAP_FAILED) {
            EXPECT_EQ(munmap(mmio, 0x30000), 0);
        }
    }
    void publish(unsigned value) {
        nx_stream_fill_t fill{};
        ASSERT_EQ(nx_stream_reserve(&data.stream, &fill), NX_SUCCESS);
        std::fill_n(fill.data, 64, static_cast<uint8_t>(value));
        ASSERT_EQ(nx_stream_publish(&data.stream, &fill, 64, 0), NX_SUCCESS);
    }
    void open() {
        ASSERT_EQ(nx_gd403_audio_prepare(&data.owner, &config), NX_SUCCESS);
    }
    void start() {
        ASSERT_NO_FATAL_FAILURE(open());
        publish(1);
        publish(2);
        publish(3);
        ASSERT_EQ(nx_audio_port_start_blocks(&sound, &data.session),
                  NX_SUCCESS);
        ASSERT_TRUE(data.owner.armed);
    }
    void event(uint32_t flags, uint32_t remaining) {
        DMA_INTF(DMA0) = flags << 16U;
        DMA_CHCNT(DMA0, DMA_CH4) = remaining;
        ++now;
        nx_gd403_audio_irq(&data.owner);
    }
    void settled(nx_result_t error, size_t bytes) {
        nx_result_t result;
        size_t count = 99;
        ASSERT_EQ(nx_request_result(&data.session.base, &result, &count),
                  NX_SUCCESS);
        EXPECT_EQ(result, error);
        EXPECT_EQ(count, bytes);
    }
};
} /* namespace */
extern "C" bool nx_gd403_system_ready(void) {
    return true;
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
    return masked;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    nx_arch_irq_state_t g{static_cast<uint32_t>(masked)};
    masked = true;
    return g;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t g) {
    masked = g.value != 0;
}
extern "C" void nx_arch_dsb(void) {
    DMA_INTF(DMA0) &= ~DMA_INTC(DMA0);
    DMA_INTC(DMA0) = 0;
    if (force_lane)
        DMA_CHCTL(DMA0, DMA_CH4) |= DMA_CHXCTL_CHEN;
    if (inject_active)
        audio_irq_active[DMA0_Channel4_IRQn] = 1;
}
extern "C" void nx_arch_dmb(void) {
    if (move_during_copy) {
        DMA_INTF(DMA0) |= NX_AUDIO_TC << 16U;
        DMA_CHCNT(DMA0, DMA_CH4) = 64;
    }
}
extern "C" void __real_spi_i2s_deinit(uint32_t);
extern "C" void __wrap_spi_i2s_deinit(uint32_t base) {
    __real_spi_i2s_deinit(base);
    SPI_CTL0(base) = 0;
    SPI_CTL1(base) = 0;
    SPI_I2SCTL(base) = 0;
    SPI_I2SPSC(base) = 2;
    SPI_STAT(base) = SPI_STAT_TBE;
}

TEST_F(Gd403Audio, PublicSessionRefillsBothHalvesAndReturnsWholeStereoBlocks) {
    GPIO_CTL1(GPIOB) = 0x12345678;
    ASSERT_NO_FATAL_FAILURE(start());
    nx_audio_rate_t rate{};
    nx_audio_layout_t layout{};
    ASSERT_EQ(nx_audio_port_rate(&sound, &rate), NX_SUCCESS);
    EXPECT_EQ(rate.numerator_hz, 15625U);
    ASSERT_EQ(nx_audio_port_layout(&sound, &layout), NX_SUCCESS);
    EXPECT_EQ(layout.slots, 2U);
    EXPECT_EQ(data.owner.staging[0], 0x0101);
    EXPECT_EQ(data.owner.staging[32], 0x0202);
    event(NX_AUDIO_HT, 30);
    EXPECT_EQ(data.owner.staging[0], 0x0303);
    EXPECT_EQ(data.owner.transferred, 64U);
    publish(4);
    event(NX_AUDIO_TC, 60);
    EXPECT_EQ(data.owner.staging[32], 0x0404);
    EXPECT_EQ(nx_audio_port_stop(&sound), NX_SUCCESS);
    settled(NX_ERROR_CANCELLED, 128U);
    EXPECT_EQ(nx_gd403_audio_close(&data.owner), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL1(GPIOB), 0x12345678U);
    EXPECT_EQ(audio_irq_priority[DMA0_Channel4_IRQn], 7U);
    EXPECT_EQ(RCU_APB1EN & RCU_APB1EN_SPI1EN, 0U);
}
TEST_F(Gd403Audio,
       SimultaneousFlagsRejectAnAmbiguousLapWithoutDetachingBlocks) {
    ASSERT_NO_FATAL_FAILURE(start());
    event(NX_AUDIO_HT | NX_AUDIO_TC, 32);
    EXPECT_EQ(audio_irq_enabled[DMA0_Channel4_IRQn], 0U);
    EXPECT_EQ(nx_audio_port_service(&sound), NX_ERROR_OVERFLOW);
    settled(NX_ERROR_OVERFLOW, 0);
}
TEST_F(Gd403Audio, PhaseChangeDuringTheRefillPreservesOnlyTheDetachedPrefix) {
    ASSERT_NO_FATAL_FAILURE(start());
    move_during_copy = true;
    event(NX_AUDIO_HT, 30);
    move_during_copy = false;
    EXPECT_EQ(nx_audio_port_service(&sound), NX_ERROR_OVERFLOW);
    settled(NX_ERROR_OVERFLOW, 64);
}
TEST_F(Gd403Audio, HardwareErrorKeepsCallerStorageWhileDmaDisableIsRefused) {
    ASSERT_NO_FATAL_FAILURE(start());
    force_lane = true;
    event(NX_AUDIO_ERR, 40);
    now += 1200;
    EXPECT_EQ(nx_audio_port_service(&sound), NX_ERROR_BUSY);
    EXPECT_EQ(nx_request_state(&data.session.base), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(data.slots[0].state, NX_STREAM_SLOT_BORROWED);
    EXPECT_EQ(data.slots[1].state, NX_STREAM_SLOT_BORROWED);
    EXPECT_EQ(data.slots[2].state, NX_STREAM_SLOT_READY);
    EXPECT_NE(DMA_CHMADDR(DMA0, DMA_CH4), 0U);
    force_lane = false;
    EXPECT_EQ(nx_audio_port_service(&sound), NX_ERROR_IO);
    settled(NX_ERROR_IO, 0);
    EXPECT_EQ(data.stream.outstanding, 1U);
    EXPECT_EQ(data.slots[2].state, NX_STREAM_SLOT_READY);
    EXPECT_EQ(DMA_CHMADDR(DMA0, DMA_CH4), 0U);
}
TEST_F(Gd403Audio, StopWaitsForAnEmptyWireAndInactiveIrqBeforeRelease) {
    ASSERT_NO_FATAL_FAILURE(start());
    SPI_STAT(SPI1) = SPI_STAT_TBE | SPI_STAT_TRANS;
    EXPECT_EQ(nx_audio_port_stop(&sound), NX_ERROR_BUSY);
    EXPECT_EQ(data.slots[0].state, NX_STREAM_SLOT_BORROWED);
    EXPECT_EQ(data.slots[1].state, NX_STREAM_SLOT_BORROWED);
    EXPECT_EQ(data.slots[2].state, NX_STREAM_SLOT_READY);
    SPI_STAT(SPI1) = SPI_STAT_TBE;
    inject_active = true;
    EXPECT_EQ(nx_audio_port_stop(&sound), NX_ERROR_BUSY);
    EXPECT_EQ(data.slots[0].state, NX_STREAM_SLOT_BORROWED);
    EXPECT_EQ(data.slots[1].state, NX_STREAM_SLOT_BORROWED);
    EXPECT_EQ(data.slots[2].state, NX_STREAM_SLOT_READY);
    inject_active = false;
    audio_irq_active[DMA0_Channel4_IRQn] = 0;
    EXPECT_EQ(nx_audio_port_stop(&sound), NX_SUCCESS);
    settled(NX_ERROR_CANCELLED, 0);
}
TEST_F(Gd403Audio, MissingReplacementReportsGapAndNeverPublishesSilence) {
    ASSERT_NO_FATAL_FAILURE(start());
    event(NX_AUDIO_HT, 32);
    event(NX_AUDIO_TC, 64);
    EXPECT_EQ(nx_audio_port_service(&sound), NX_ERROR_OVERFLOW);
    settled(NX_ERROR_OVERFLOW, 128);
    EXPECT_EQ(data.owner.staging[32], 0x0202);
}
TEST_F(Gd403Audio, DeadlineAndLateServiceDoNotMasqueradeAsDmaCompletion) {
    ASSERT_NO_FATAL_FAILURE(start());
    now = 5000;
    EXPECT_EQ(nx_audio_port_service(&sound), NX_ERROR_TIMEOUT);
    settled(NX_ERROR_TIMEOUT, 0);
}
TEST_F(Gd403Audio, LateServiceFailsBeforeTouchingTheNextHalf) {
    ASSERT_NO_FATAL_FAILURE(start());
    now += 301;
    EXPECT_EQ(nx_audio_port_service(&sound), NX_ERROR_OVERFLOW);
    settled(NX_ERROR_OVERFLOW, 0);
}
TEST_F(Gd403Audio, ForeignDmaIrqClockAndLockedPadsArePreserved) {
    RCU_AHBEN = RCU_AHBEN_DMA0EN;
    DMA_CHCTL(DMA0, DMA_CH4) = DMA_CHXCTL_CHEN;
    EXPECT_EQ(nx_gd403_audio_prepare(&data.owner, &config), NX_ERROR_BUSY);
    EXPECT_EQ(DMA_CHCTL(DMA0, DMA_CH4), DMA_CHXCTL_CHEN);
    EXPECT_EQ(RCU_AHBEN, RCU_AHBEN_DMA0EN);
    DMA_CHCTL(DMA0, DMA_CH4) = 0;
    audio_irq_pending[DMA0_Channel4_IRQn] = 1;
    EXPECT_EQ(nx_gd403_audio_admit(&data.owner, &config), NX_ERROR_BUSY);
    audio_irq_pending[DMA0_Channel4_IRQn] = 0;
    GPIO_LOCK(GPIOB) = GPIO_LOCK_LKK | GPIO_PIN_12;
    EXPECT_EQ(nx_gd403_audio_prepare(&data.owner, &config), NX_ERROR_BUSY);
    EXPECT_EQ(GPIO_CTL1(GPIOB), 0U);
}
TEST_F(Gd403Audio, AliasAndUnfilledQueueRejectBeforeStarting) {
    ASSERT_NO_FATAL_FAILURE(open());
    publish(1);
    EXPECT_EQ(nx_audio_port_start_blocks(&sound, &data.session),
              NX_ERROR_EMPTY);
    publish(2);
    data.slots[2].data = reinterpret_cast<uint8_t*>(&data.owner);
    EXPECT_EQ(nx_audio_port_start_blocks(&sound, &data.session),
              NX_ERROR_INVALID);
    EXPECT_FALSE(data.owner.armed);
    EXPECT_EQ(DMA_CHCTL(DMA0, DMA_CH4), 0U);
}

TEST_F(Gd403Audio, CloseRetainsNewForeignIrqAndSharedDmaGate) {
    ASSERT_NO_FATAL_FAILURE(open());
    audio_irq_enabled[SPI1_IRQn] = 1U;
    EXPECT_EQ(nx_gd403_audio_close(&data.owner), NX_ERROR_BUSY);
    EXPECT_NE(SPI_I2SCTL(SPI1), 0U);
    audio_irq_enabled[SPI1_IRQn] = 0U;
    DMA_CHCTL(DMA0, DMA_CH1) = DMA_CHXCTL_CHEN;
    EXPECT_EQ(nx_gd403_audio_close(&data.owner), NX_ERROR_BUSY);
    EXPECT_NE(RCU_AHBEN & RCU_AHBEN_DMA0EN, 0U);
    DMA_CHCTL(DMA0, DMA_CH1) = 0U;
    EXPECT_EQ(nx_gd403_audio_close(&data.owner), NX_SUCCESS);
}
