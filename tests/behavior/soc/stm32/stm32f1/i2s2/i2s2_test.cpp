/**
 * \file            i2s2_test.cpp
 * \brief           F103ZE I2S transmit clock, DMA and frame loan tests
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/audio/i2s_tx.h"
#include "system/platform.h"
#include <gtest/gtest.h>
#include <new>
#include <sys/mman.h>

namespace {
constexpr uintptr_t mmio = 0x40000000U;
constexpr uintptr_t sram = 0x20000000U;
constexpr size_t mmio_bytes = 0x24000U;
constexpr size_t sram_bytes = 0x2000U;
struct Vector {
    bool enabled;
    bool pending;
    bool active;
    uint32_t priority;
};
Vector dma_irq;
Vector spi_irq;
nx_time_us_t now;
bool refuse_dma_stop;
bool refuse_address_clear;
bool late_dma_error;
bool late_full_boundary;
bool use_i2s3;
uint32_t swj_command;
unsigned enables;
unsigned disables;

SPI_TypeDef* spi() {
    return use_i2s3 ? SPI3 : SPI2;
}

DMA_TypeDef* dma() {
    return use_i2s3 ? DMA2 : DMA1;
}

DMA_Channel_TypeDef* lane() {
    return use_i2s3 ? DMA2_Channel2 : DMA1_Channel5;
}

uint32_t lane_event_shift() {
    return use_i2s3 ? DMA_ISR_TCIF2_Pos - DMA_ISR_TCIF1_Pos
                    : DMA_ISR_TCIF5_Pos - DMA_ISR_TCIF1_Pos;
}

Vector& vector(IRQn_Type irq) {
    const IRQn_Type dma_number =
        use_i2s3 ? DMA2_Channel2_IRQn : DMA1_Channel5_IRQn;
    EXPECT_TRUE(irq == dma_number || irq == (use_i2s3 ? SPI3_IRQn : SPI2_IRQn));
    return irq == dma_number ? dma_irq : spi_irq;
}

void* map_at(uintptr_t address, size_t bytes) {
    return mmap(reinterpret_cast<void*>(address), bytes, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
}

class F103I2s2 : public testing::Test {
  protected:
    void* bus = MAP_FAILED;
    void* ram = MAP_FAILED;
    nx_dma_memory_region_t region{sram, sram_bytes, NX_DMA_MEMORY_READ};
    nx_stm32f1_pads_t ws_pad{};
    nx_stm32f1_i2s_tx_config_t config{
        &region, 1U, {15625U, 1U},           8U,
        false,   5U, NX_STM32F1_I2S_TX_I2S2, nullptr};
    nx_stm32f1_i2s_tx_t owner{};
    const nx_audio_port_t face{&nx_stm32f1_i2s_tx_ops, &owner};
    nx_stream_t stream{};
    nx_stream_slot_t slots[1]{};
    nx_frame_stream_t framed{};
    nx_frame_dma_loan_t loan{};
    nx_audio_request_t request{};

    void SetUp() override {
        bus = map_at(mmio, mmio_bytes);
        ASSERT_EQ(bus, reinterpret_cast<void*>(mmio));
        ram = map_at(sram, sram_bytes);
        ASSERT_EQ(ram, reinterpret_cast<void*>(sram));
        now = 10U;
        dma_irq = {false, false, false, 7U};
        spi_irq = {false, false, false, 9U};
        refuse_dma_stop = refuse_address_clear = late_dma_error =
            late_full_boundary = use_i2s3 = false;
        swj_command = 0U;
        enables = disables = 0U;
        GPIOB->CRL = GPIOB->CRH = 0x44444444U;
        RCC->CR = RCC_CR_HSION | RCC_CR_HSIRDY;
        SPI2->I2SPR = SPI3->I2SPR = 2U;
        slots[0].data = reinterpret_cast<uint8_t*>(sram);
        slots[0].capacity = 8U;
        ASSERT_EQ(NX_SUCCESS, nx_stream_initialize(&stream, slots, 1U));
        nx_frame_audio_format_t format{};
        format.kind = NX_FRAME_AUDIO_I2S;
        format.sample = NX_FRAME_PCM_SIGNED;
        format.alignment = NX_FRAME_SAMPLE_LSB;
        format.frames = 2U;
        format.active_slots = 3U;
        format.slots = 2U;
        format.sample_bits = 16U;
        format.slot_bits = 16U;
        nx_frame_layout_t geometry{};
        ASSERT_EQ(NX_SUCCESS, nx_frame_layout_audio(&format, &geometry));
        ASSERT_EQ(NX_SUCCESS,
                  nx_frame_stream_initialize(&framed, &stream, &geometry));
        nx_stream_fill_t fill{};
        ASSERT_EQ(NX_SUCCESS, nx_stream_reserve(&stream, &fill));
        fill.data[0] = 0x21U;
        ASSERT_EQ(NX_SUCCESS, nx_frame_stream_publish(&framed, &fill, 0U));
        ASSERT_EQ(NX_SUCCESS, nx_frame_stream_acquire(&framed, &loan));
        nx_request_initialize(&request.base);
        ASSERT_EQ(NX_SUCCESS, nx_request_prepare(&request.base, 1000U));
        request.tx = &loan;
    }

    void TearDown() override {
        if (bus != MAP_FAILED) {
            EXPECT_EQ(0, munmap(bus, mmio_bytes));
        }
        if (ram != MAP_FAILED) {
            EXPECT_EQ(0, munmap(ram, sram_bytes));
        }
    }

    void Prepare() {
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2s_tx_prepare(&owner, &config));
    }

    void Start() {
        ASSERT_EQ(NX_SUCCESS, nx_audio_port_submit(&face, &request));
        EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
        EXPECT_EQ(4U, lane()->CNDTR);
        EXPECT_EQ(sram, lane()->CMAR);
        EXPECT_EQ(
            static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&spi()->DR)),
            lane()->CPAR);
        EXPECT_EQ(1U, enables);
    }

    void Signal(uint32_t status) {
        if ((status & (DMA_ISR_TCIF1 << lane_event_shift())) != 0U)
            lane()->CNDTR = 0U;
        *const_cast<volatile uint32_t*>(&dma()->ISR) |= status;
        dma_irq.active = true;
        nx_stm32f1_i2s_tx_irq(&owner);
        dma_irq.active = false;
    }

    void Settled(nx_result_t expected, size_t bytes) {
        nx_result_t result{};
        size_t transferred{};
        ASSERT_EQ(NX_SUCCESS,
                  nx_request_result(&request.base, &result, &transferred));
        EXPECT_EQ(expected, result);
        EXPECT_EQ(bytes, transferred);
        EXPECT_EQ(nullptr, loan.identity);
        EXPECT_EQ(NX_STREAM_SLOT_FREE, slots[0].state);
    }
};

class F103I2s3Blocks : public F103I2s2 {
  protected:
    static constexpr size_t block_bytes = 64U;
    static constexpr uint32_t halfwords = 32U;
    static constexpr uint32_t service_gap_us = 400U;
    nx_stm32f1_i2s_tx_blocks_t* playback_owner = nullptr;
    nx_stm32f1_i2s_tx_blocks_config_t playback_config{};
    nx_audio_port_t playback_face{};
    nx_stream_t playback{};
    nx_stream_slot_t playback_slots[3]{};
    nx_audio_blocks_request_t session{};

    void SetUp() override {
        ASSERT_NO_FATAL_FAILURE(F103I2s2::SetUp());
        use_i2s3 = true;
        config.route = NX_STM32F1_I2S_TX_I2S3;
        config.ws_pad = &ws_pad;
        playback_config.transmitter = config;
        playback_config.max_sample_rate_hz = 16100U;
        playback_config.max_service_gap_us = service_gap_us;
        playback_owner = new (reinterpret_cast<void*>(sram + 0x1000U))
            nx_stm32f1_i2s_tx_blocks_t{};
        playback_face = {&nx_stm32f1_i2s_tx_blocks_ops, playback_owner};
        for (size_t i = 0U; i < 3U; ++i) {
            playback_slots[i].data =
                reinterpret_cast<uint8_t*>(sram + (i + 1U) * block_bytes);
            playback_slots[i].capacity = block_bytes;
        }
        ASSERT_EQ(NX_SUCCESS,
                  nx_stream_initialize(&playback, playback_slots, 3U));
        nx_request_initialize(&session.base);
        ASSERT_EQ(NX_SUCCESS,
                  nx_request_prepare(&session.base, NX_DEADLINE_NEVER));
        session.tx = &playback;
        session.block_bytes = block_bytes;
    }

    void Publish(uint8_t first, size_t length = block_bytes) {
        nx_stream_fill_t fill{};
        ASSERT_EQ(NX_SUCCESS, nx_stream_reserve(&playback, &fill));
        for (size_t i = 0U; i < length; ++i)
            fill.data[i] = static_cast<uint8_t>(first + i);
        ASSERT_EQ(NX_SUCCESS, nx_stream_publish(&playback, &fill, length, 0U));
    }

    void StartBlocks() {
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2s_tx_blocks_prepare(
                                  playback_owner, &playback_config));
        ASSERT_EQ(NX_SUCCESS,
                  nx_audio_port_start_blocks(&playback_face, &session));
        EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&session.base));
        EXPECT_EQ(2U * halfwords, lane()->CNDTR);
        EXPECT_EQ(reinterpret_cast<uintptr_t>(playback_owner->staging),
                  lane()->CMAR);
        EXPECT_EQ(DMA_CCR_CIRC | DMA_CCR_HTIE,
                  lane()->CCR & (DMA_CCR_CIRC | DMA_CCR_HTIE));
    }

    void AdvanceBoundary(uint32_t flag, uint32_t remaining,
                         bool interrupt = true) {
        for (unsigned i = 0U; i < 2U; ++i) {
            now += 342U;
            EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_service(&playback_face));
        }
        now += 340U;
        lane()->CNDTR = remaining;
        *const_cast<volatile uint32_t*>(&dma()->ISR) |= flag;
        if (interrupt) {
            dma_irq.active = true;
            nx_stm32f1_i2s_tx_blocks_irq(playback_owner);
            dma_irq.active = false;
        } else {
            EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_service(&playback_face));
        }
    }

    void CheckHalf(size_t half, uint8_t first) {
        for (size_t i = 0U; i < halfwords; ++i) {
            const uint16_t lo = static_cast<uint8_t>(first + 2U * i);
            const uint16_t hi = static_cast<uint8_t>(first + 2U * i + 1U);
            EXPECT_EQ(static_cast<uint16_t>(lo | (hi << 8U)),
                      playback_owner->staging[half * halfwords + i]);
        }
    }

    void CheckSettled(nx_result_t expected, size_t bytes) {
        nx_result_t result{};
        size_t transferred{};
        ASSERT_EQ(NX_SUCCESS,
                  nx_request_result(&session.base, &result, &transferred));
        EXPECT_EQ(expected, result);
        EXPECT_EQ(bytes, transferred);
        EXPECT_EQ(0U, lane()->CMAR | lane()->CPAR);
        EXPECT_FALSE(dma_irq.enabled);
        for (const nx_stream_slot_t& slot : playback_slots)
            EXPECT_NE(NX_STREAM_SLOT_BORROWED, slot.state);
        EXPECT_EQ(NX_SUCCESS, nx_stm32f1_i2s_tx_blocks_close(playback_owner));
    }
};
} /* namespace */

extern "C" void nx_i2s2_model_write(volatile uint32_t* reg, uint32_t value) {
    if (reg == &AFIO->MAPR) {
        EXPECT_TRUE(use_i2s3);
        EXPECT_NE(0U, RCC->APB2ENR & RCC_APB2ENR_AFIOEN);
        swj_command = value & AFIO_MAPR_SWJ_CFG;
        /* MAPR always supplies an unrelated, undefined SWJ_CFG read value. */
        *reg = (value & ~static_cast<uint32_t>(AFIO_MAPR_SWJ_CFG)) |
               AFIO_MAPR_SWJ_CFG;
        return;
    }
    if (reg == &dma()->IFCR) {
        const uint32_t ack =
            (DMA_IFCR_CTCIF1 | DMA_IFCR_CHTIF1 | DMA_IFCR_CTEIF1)
            << lane_event_shift();
        EXPECT_EQ(0U, value & ~ack);
        *const_cast<volatile uint32_t*>(&dma()->ISR) &= ~value;
        const uint32_t half_ack = static_cast<uint32_t>(DMA_IFCR_CHTIF1)
                                  << lane_event_shift();
        if (late_full_boundary && value == half_ack) {
            late_full_boundary = false;
            *const_cast<volatile uint32_t*>(&dma()->ISR) |=
                static_cast<uint32_t>(DMA_ISR_TCIF1) << lane_event_shift();
            lane()->CNDTR = 64U;
        }
        return;
    }
    if (reg == &lane()->CCR && (lane()->CCR & DMA_CCR_EN) != 0U &&
        (value & DMA_CCR_EN) == 0U) {
        EXPECT_EQ(0U, spi()->CR2 & SPI_CR2_TXDMAEN);
        if (refuse_dma_stop)
            return;
        if (late_dma_error)
            *const_cast<volatile uint32_t*>(&dma()->ISR) |=
                static_cast<uint32_t>(DMA_ISR_TEIF1) << lane_event_shift();
    }
    if (reg == &lane()->CMAR && value == 0U && refuse_address_clear)
        return;
    if (reg == &spi()->I2SCFGR) {
        const bool was_enabled = (spi()->I2SCFGR & SPI_I2SCFGR_I2SE) != 0U;
        const bool enabled = (value & SPI_I2SCFGR_I2SE) != 0U;
        if (!was_enabled && enabled) {
            EXPECT_EQ(SPI_I2SCFGR_I2SMOD | SPI_I2SCFGR_I2SCFG_1,
                      value & ~SPI_I2SCFGR_I2SE);
            EXPECT_NE(0U, spi()->CR2 & SPI_CR2_TXDMAEN);
            EXPECT_EQ(DMA_CCR_PSIZE_0 | DMA_CCR_MSIZE_0,
                      lane()->CCR & (DMA_CCR_PSIZE | DMA_CCR_MSIZE));
            EXPECT_NE(0U, lane()->CCR & DMA_CCR_EN);
            EXPECT_TRUE(dma_irq.enabled);
            ++enables;
            spi()->SR = SPI_SR_BSY;
        } else if (was_enabled && !enabled) {
            EXPECT_EQ(SPI_SR_TXE, spi()->SR & (SPI_SR_TXE | SPI_SR_BSY));
            EXPECT_EQ(0U, lane()->CCR & DMA_CCR_EN);
            ++disables;
            spi()->SR = 0U;
        }
    }
    *reg = value;
}
extern "C" void nx_i2s2_model_bsrr(GPIO_TypeDef* reg, uint32_t value) {
    reg->ODR = (reg->ODR | (value & 0xffffU)) & ~(value >> 16U);
}
extern "C" uint32_t nx_i2s2_model_status(SPI_TypeDef* reg) {
    return reg->SR;
}
extern "C" bool nx_i2s2_model_irq_enabled(IRQn_Type irq) {
    return vector(irq).enabled;
}
extern "C" bool nx_i2s2_model_irq_pending(IRQn_Type irq) {
    return vector(irq).pending;
}
extern "C" bool nx_i2s2_model_irq_active(IRQn_Type irq) {
    return vector(irq).active;
}
extern "C" uint32_t nx_i2s2_model_irq_priority(IRQn_Type irq) {
    return vector(irq).priority;
}
extern "C" void nx_i2s2_model_irq_priority_set(IRQn_Type irq, uint32_t value) {
    vector(irq).priority = value;
}
extern "C" void nx_i2s2_model_irq_enable(IRQn_Type irq) {
    vector(irq).enabled = true;
}
extern "C" void nx_i2s2_model_irq_disable(IRQn_Type irq) {
    vector(irq).enabled = false;
}
extern "C" void nx_i2s2_model_irq_clear(IRQn_Type irq) {
    vector(irq).pending = false;
}
extern "C" bool nx_stm32f1_system_live(void) {
    return true;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return now;
}

TEST_F(F103I2s2, I2s3UsesDma2WithoutDisturbingOtherLanesOrDebugPads) {
    use_i2s3 = true;
    config.route = NX_STM32F1_I2S_TX_I2S3;
    config.ws_pad = &ws_pad;
    constexpr uint32_t remaps = AFIO_MAPR_TIM3_REMAP_PARTIALREMAP;
    constexpr uint32_t debug_pads = UINT32_C(0x0FF00000);
    constexpr uint32_t debug_settings = UINT32_C(0x06500000);
    GPIOA->CRH = debug_settings | UINT32_C(0x40444444);
    const uint32_t original_a = GPIOA->CRH;
    const uint32_t original_b = GPIOB->CRL;
    AFIO->MAPR = remaps | AFIO_MAPR_SWJ_CFG;
    RCC->AHBENR = RCC_AHBENR_DMA1EN | RCC_AHBENR_DMA2EN;
    *const_cast<volatile uint32_t*>(&DMA2->ISR) = DMA_ISR_TCIF1;
    DMA1_Channel5->CCR = DMA_CCR_EN;
    ASSERT_NO_FATAL_FAILURE(Prepare());
    EXPECT_EQ(swj_command, AFIO_MAPR_SWJ_CFG_JTAGDISABLE);
    EXPECT_EQ(AFIO->MAPR & ~static_cast<uint32_t>(AFIO_MAPR_SWJ_CFG), remaps);
    EXPECT_EQ(GPIOA->CRH & debug_pads, debug_settings);
    EXPECT_EQ(GPIOA->CRH >> 28U, 0xBU);
    EXPECT_EQ(GPIOB->CRL & UINT32_C(0x00F0F000), UINT32_C(0x00B0B000));
    EXPECT_EQ(RCC->APB1ENR, RCC_APB1ENR_SPI3EN);
    ASSERT_NO_FATAL_FAILURE(Start());
    Signal(DMA_ISR_TCIF2);
    EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_service(&face));
    EXPECT_NE(nullptr, loan.identity);
    SPI3->SR = SPI_SR_TXE;
    EXPECT_EQ(NX_SUCCESS, nx_audio_port_service(&face));
    Settled(NX_SUCCESS, 8U);
    EXPECT_EQ(DMA_ISR_TCIF1, DMA2->ISR);
    EXPECT_EQ(0U, DMA2_Channel2->CPAR | DMA2_Channel2->CMAR);
    EXPECT_EQ(DMA_CCR_EN, DMA1_Channel5->CCR);
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2s_tx_close(&owner));
    EXPECT_EQ(0U, RCC->APB1ENR | RCC->APB2ENR);
    EXPECT_EQ(RCC_AHBENR_DMA1EN | RCC_AHBENR_DMA2EN, RCC->AHBENR);
    EXPECT_EQ(GPIOA->CRH, original_a);
    EXPECT_EQ(GPIOB->CRL, original_b);
    EXPECT_EQ(swj_command, AFIO_MAPR_SWJ_CFG_JTAGDISABLE);
}

TEST_F(F103I2s3Blocks, RearmsBothInactiveHalvesAndReturnsExactPrefix) {
    ASSERT_NO_FATAL_FAILURE(Publish(0x11U));
    ASSERT_NO_FATAL_FAILURE(Publish(0x22U));
    ASSERT_NO_FATAL_FAILURE(Publish(0x33U));
    ASSERT_NO_FATAL_FAILURE(StartBlocks());
    CheckHalf(0U, 0x11U);
    CheckHalf(1U, 0x22U);
    EXPECT_EQ(NX_STREAM_SLOT_BORROWED, playback_slots[0].state);
    EXPECT_EQ(NX_STREAM_SLOT_BORROWED, playback_slots[1].state);

    AdvanceBoundary(DMA_ISR_HTIF2, halfwords);
    ASSERT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&session.base));
    EXPECT_EQ(NX_STREAM_SLOT_FREE, playback_slots[0].state);
    CheckHalf(0U, 0x33U);
    CheckHalf(1U, 0x22U);
    ASSERT_NO_FATAL_FAILURE(Publish(0x44U));

    AdvanceBoundary(DMA_ISR_TCIF2, 2U * halfwords, false);
    ASSERT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&session.base));
    EXPECT_EQ(NX_STREAM_SLOT_FREE, playback_slots[1].state);
    CheckHalf(0U, 0x33U);
    CheckHalf(1U, 0x44U);
    SPI3->SR = SPI_SR_TXE;
    ASSERT_EQ(NX_SUCCESS, nx_audio_port_stop(&playback_face));
    CheckSettled(NX_ERROR_CANCELLED, 2U * block_bytes);
}

TEST_F(F103I2s3Blocks, RejectsLateHalfFlagWhenDmaIsReadingThatHalf) {
    ASSERT_NO_FATAL_FAILURE(Publish(0x11U));
    ASSERT_NO_FATAL_FAILURE(Publish(0x22U));
    ASSERT_NO_FATAL_FAILURE(Publish(0x33U));
    ASSERT_NO_FATAL_FAILURE(StartBlocks());
    AdvanceBoundary(DMA_ISR_HTIF2, halfwords + 1U);
    CheckHalf(0U, 0x11U);
    CheckHalf(1U, 0x22U);
    SPI3->SR = SPI_SR_TXE;
    EXPECT_EQ(NX_ERROR_OVERFLOW, nx_audio_port_service(&playback_face));
    CheckSettled(NX_ERROR_OVERFLOW, 0U);
}

TEST_F(F103I2s3Blocks, RejectsLateFullFlagAndKeepsPreviouslyRetiredPrefix) {
    ASSERT_NO_FATAL_FAILURE(Publish(0x11U));
    ASSERT_NO_FATAL_FAILURE(Publish(0x22U));
    ASSERT_NO_FATAL_FAILURE(Publish(0x33U));
    ASSERT_NO_FATAL_FAILURE(StartBlocks());
    AdvanceBoundary(DMA_ISR_HTIF2, halfwords);
    ASSERT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&session.base));
    ASSERT_NO_FATAL_FAILURE(Publish(0x44U));
    AdvanceBoundary(DMA_ISR_TCIF2, halfwords);
    CheckHalf(1U, 0x22U);
    SPI3->SR = SPI_SR_TXE;
    EXPECT_EQ(NX_ERROR_OVERFLOW, nx_audio_port_service(&playback_face));
    CheckSettled(NX_ERROR_OVERFLOW, block_bytes);
}

TEST_F(F103I2s3Blocks, StarvationStopsWithoutReplayingOrInventingSamples) {
    ASSERT_NO_FATAL_FAILURE(Publish(0x11U));
    ASSERT_NO_FATAL_FAILURE(Publish(0x22U));
    ASSERT_NO_FATAL_FAILURE(StartBlocks());
    AdvanceBoundary(DMA_ISR_HTIF2, halfwords);
    EXPECT_EQ(0U, SPI3->CR2 & SPI_CR2_TXDMAEN);
    EXPECT_EQ(0U, lane()->CCR & DMA_CCR_EN);
    CheckHalf(0U, 0x11U);
    SPI3->SR = SPI_SR_TXE;
    EXPECT_EQ(NX_ERROR_OVERFLOW, nx_audio_port_service(&playback_face));
    CheckSettled(NX_ERROR_OVERFLOW, block_bytes);
}

TEST_F(F103I2s3Blocks, DetectsAnOppositeBoundaryDuringFlagAcknowledge) {
    ASSERT_NO_FATAL_FAILURE(Publish(0x11U));
    ASSERT_NO_FATAL_FAILURE(Publish(0x22U));
    ASSERT_NO_FATAL_FAILURE(Publish(0x33U));
    ASSERT_NO_FATAL_FAILURE(StartBlocks());
    late_full_boundary = true;
    AdvanceBoundary(DMA_ISR_HTIF2, 1U);
    EXPECT_FALSE(late_full_boundary);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&session.base));
    EXPECT_EQ(NX_STREAM_SLOT_FREE, playback_slots[0].state);
    EXPECT_EQ(NX_STREAM_SLOT_BORROWED, playback_slots[2].state);
    SPI3->SR = SPI_SR_TXE;
    EXPECT_EQ(NX_ERROR_OVERFLOW, nx_audio_port_service(&playback_face));
    CheckSettled(NX_ERROR_OVERFLOW, block_bytes);
}

TEST_F(F103I2s3Blocks, QuarantinedStopKeepsLiveLoansUntilHardwareWithdraws) {
    ASSERT_NO_FATAL_FAILURE(Publish(0x11U));
    ASSERT_NO_FATAL_FAILURE(Publish(0x22U));
    ASSERT_NO_FATAL_FAILURE(StartBlocks());
    refuse_dma_stop = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_stop(&playback_face));
    now += 100000U;
    EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_service(&playback_face));
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&session.base));
    EXPECT_EQ(NX_STREAM_SLOT_BORROWED, playback_slots[0].state);
    EXPECT_EQ(NX_STREAM_SLOT_BORROWED, playback_slots[1].state);

    refuse_dma_stop = false;
    refuse_address_clear = true;
    SPI3->SR = SPI_SR_TXE;
    EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_service(&playback_face));
    EXPECT_EQ(NX_STREAM_SLOT_BORROWED, playback_slots[0].state);
    EXPECT_EQ(NX_STREAM_SLOT_BORROWED, playback_slots[1].state);
    refuse_address_clear = false;
    EXPECT_EQ(NX_ERROR_CANCELLED, nx_audio_port_service(&playback_face));
    CheckSettled(NX_ERROR_CANCELLED, 0U);
}

TEST_F(F103I2s3Blocks, RejectsAnUnprimedStreamWithoutTakingItsReadyBlock) {
    ASSERT_NO_FATAL_FAILURE(Publish(0x11U));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2s_tx_blocks_prepare(playback_owner,
                                                           &playback_config));
    EXPECT_EQ(NX_ERROR_EMPTY,
              nx_audio_port_start_blocks(&playback_face, &session));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&session.base));
    EXPECT_EQ(NX_STREAM_SLOT_READY, playback_slots[0].state);
    EXPECT_EQ(0U, SPI3->CR2 & SPI_CR2_TXDMAEN);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_i2s_tx_blocks_close(playback_owner));
}

TEST_F(F103I2s2, RejectsWrongStaticRateBeforeAnyEffects) {
    config.rate.numerator_hz = 16000U;
    EXPECT_EQ(NX_ERROR_INVALID, nx_stm32f1_i2s_tx_admit(&owner, &config));
    EXPECT_EQ(0U, RCC->APB1ENR & RCC_APB1ENR_SPI2EN);
    EXPECT_EQ(0U, RCC->AHBENR & RCC_AHBENR_DMA1EN);
    config.rate = {15625U, 1U};
    Prepare();
    nx_audio_rate_t rate{};
    ASSERT_EQ(NX_SUCCESS, nx_audio_port_rate(&face, &rate));
    EXPECT_EQ(15625U, rate.numerator_hz);
    EXPECT_EQ(1U, rate.denominator);
    SPI2->I2SPR ^= SPI_I2SPR_ODD;
    EXPECT_EQ(NX_ERROR_STATE, nx_audio_port_rate(&face, &rate));
}

TEST_F(F103I2s2, KeepsTheLoanUntilWireAndDmaAddressBothRetire) {
    Prepare();
    Start();
    SPI2->SR = SPI_SR_TXE | SPI_SR_BSY;
    Signal(DMA_ISR_TCIF5);
    EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_service(&face));
    EXPECT_EQ(0U, disables);
    EXPECT_NE(nullptr, loan.identity);
    SPI2->SR = SPI_SR_TXE;
    refuse_address_clear = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_service(&face));
    EXPECT_EQ(1U, disables);
    EXPECT_NE(nullptr, loan.identity);
    refuse_address_clear = false;
    EXPECT_EQ(NX_SUCCESS, nx_audio_port_service(&face));
    Settled(NX_SUCCESS, 8U);
    EXPECT_EQ(0U, DMA1_Channel5->CMAR);
    EXPECT_EQ(0U, DMA1_Channel5->CPAR);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_i2s_tx_close(&owner));
    EXPECT_EQ(7U, dma_irq.priority);
    EXPECT_EQ(0x44444444U, GPIOB->CRH);
}

TEST_F(F103I2s2, CancellationCannotReclaimAnIncompleteWireOrStuckDma) {
    Prepare();
    Start();
    refuse_dma_stop = true;
    DMA1_Channel5->CNDTR = 3U;
    EXPECT_EQ(NX_SUCCESS, nx_audio_port_cancel(&face, &request));
    now = 100000U;
    EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_service(&face));
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_NE(nullptr, loan.identity);
    refuse_dma_stop = false;
    SPI2->SR = SPI_SR_TXE | SPI_SR_BSY;
    EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_service(&face));
    SPI2->SR = SPI_SR_TXE;
    EXPECT_EQ(NX_ERROR_CANCELLED, nx_audio_port_service(&face));
    Settled(NX_ERROR_CANCELLED, 0U);
}

TEST_F(F103I2s2, LateTransferErrorCannotReportSuccess) {
    Prepare();
    Start();
    late_dma_error = true;
    SPI2->SR = SPI_SR_TXE;
    Signal(DMA_ISR_TCIF5);
    EXPECT_EQ(NX_ERROR_IO, nx_audio_port_service(&face));
    Settled(NX_ERROR_IO, 0U);
}

TEST_F(F103I2s2, RejectsForeignControllerAndUnreadableLoan) {
    RCC->APB1ENR |= RCC_APB1ENR_SPI2EN;
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_i2s_tx_prepare(&owner, &config));
    RCC->APB1ENR &= ~static_cast<uint32_t>(RCC_APB1ENR_SPI2EN);
    Prepare();
    region.permissions = NX_DMA_MEMORY_WRITE;
    EXPECT_EQ(NX_ERROR_PERMISSION, nx_audio_port_submit(&face, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_EQ(0U, enables);
    EXPECT_NE(nullptr, loan.identity);
}

TEST_F(F103I2s2, PublicStopLeavesPreparedPortAvailableForTheNextRequest) {
    Prepare();
    EXPECT_EQ(NX_SUCCESS, nx_audio_port_stop(&face));
    EXPECT_EQ(NX_SUCCESS, nx_audio_port_submit(&face, &request));
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
}

TEST_F(F103I2s2, QueriesCannotModifyTheActiveFrameOrItsLoan) {
    Prepare();
    Start();
    const uint8_t first_sample = slots[0].data[0];
    EXPECT_EQ(
        NX_ERROR_INVALID,
        nx_audio_port_rate(&face, reinterpret_cast<nx_audio_rate_t*>(sram)));
    EXPECT_EQ(NX_ERROR_INVALID,
              nx_audio_port_layout(
                  &face, reinterpret_cast<nx_audio_layout_t*>(&loan)));
    EXPECT_EQ(first_sample, slots[0].data[0]);
    EXPECT_EQ(&loan, loan.identity);
}
