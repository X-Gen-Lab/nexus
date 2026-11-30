/**
 * \file            i2s2_rx_test.cpp
 * \brief           F103ZE I2S2 master receive ownership and tail tests.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/audio/i2s2_rx.h"
#include "system/platform.h"
#include <gtest/gtest.h>
#include <new>
#include <sys/mman.h>

namespace {
constexpr uintptr_t mmio = 0x40000000U;
constexpr uintptr_t sram = 0x20000000U;
constexpr size_t mmio_bytes = 0x24000U;
constexpr size_t sram_bytes = 0x2000U;
constexpr uint16_t sample = 0x76a3U;
struct Vector {
    bool enabled;
    bool pending;
    bool active;
    uint32_t priority;
};
Vector dma_irq;
Vector spi_irq;
nx_time_us_t now;
nx_time_us_t ready_at;
nx_time_us_t stopped_at;
bool clock_runs;
bool stale_tail;
bool sampled;
bool refuse_address_clear;
bool refuse_dma_stop;
bool refuse_peripheral_reset;
bool late_stop;
const uint8_t* advance_phase_after_copy;
unsigned reset_count;

Vector& vector(IRQn_Type irq) {
    EXPECT_TRUE(irq == DMA1_Channel4_IRQn || irq == SPI2_IRQn);
    return irq == DMA1_Channel4_IRQn ? dma_irq : spi_irq;
}

void* map_at(uintptr_t address, size_t bytes) {
    return mmap(reinterpret_cast<void*>(address), bytes, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
}

class F103I2s2RxRegisters : public testing::Test {
  protected:
    void* bus = MAP_FAILED;
    void* ram = MAP_FAILED;
    nx_dma_memory_region_t memory{sram, sram_bytes, NX_DMA_MEMORY_WRITE};

    void SetUp() override {
        bus = map_at(mmio, mmio_bytes);
        ASSERT_EQ(bus, reinterpret_cast<void*>(mmio));
        ram = map_at(sram, sram_bytes);
        ASSERT_EQ(ram, reinterpret_cast<void*>(sram));
        now = 10U;
        ready_at = stopped_at = reset_count = 0U;
        clock_runs = true;
        stale_tail = sampled = refuse_address_clear = refuse_dma_stop = false;
        refuse_peripheral_reset = late_stop = false;
        advance_phase_after_copy = nullptr;
        dma_irq = {false, false, false, 4U};
        spi_irq = {false, false, false, 6U};
        GPIOB->CRL = GPIOB->CRH = 0x44444444U;
        RCC->CR = RCC_CR_HSIRDY;
        SPI2->I2SPR = 2U;
    }

    void TearDown() override {
        if (bus != MAP_FAILED) {
            EXPECT_EQ(0, munmap(bus, mmio_bytes));
        }
        if (ram != MAP_FAILED) {
            EXPECT_EQ(0, munmap(ram, sram_bytes));
        }
    }
};

class F103I2s2Rx : public F103I2s2RxRegisters {
  protected:
    nx_stm32f1_i2s2_rx_config_t config{&memory, 1U, 5U};
    nx_stm32f1_i2s2_rx_t owner{};
    nx_audio_port_t face{&nx_stm32f1_i2s2_rx_ops, &owner};
    nx_stream_slot_t slot{};
    nx_stream_t stream{};
    nx_frame_stream_t framed{};
    nx_audio_request_t request{};

    void SetUp() override {
        ASSERT_NO_FATAL_FAILURE(F103I2s2RxRegisters::SetUp());
        slot.data = reinterpret_cast<uint8_t*>(sram);
        slot.capacity = 8U;
        ASSERT_EQ(NX_SUCCESS, nx_stream_initialize(&stream, &slot, 1U));
        nx_frame_audio_format_t format{};
        format.kind = NX_FRAME_AUDIO_I2S;
        format.sample = NX_FRAME_PCM_SIGNED;
        format.alignment = NX_FRAME_SAMPLE_LSB;
        format.frames = 2U;
        format.active_slots = 3U;
        format.slots = 2U;
        format.sample_bits = 16U;
        format.slot_bits = 16U;
        nx_frame_layout_t layout{};
        ASSERT_EQ(NX_SUCCESS, nx_frame_layout_audio(&format, &layout));
        ASSERT_EQ(8U, layout.bytes);
        ASSERT_EQ(NX_SUCCESS,
                  nx_frame_stream_initialize(&framed, &stream, &layout));
        nx_request_initialize(&request.base);
        ASSERT_EQ(NX_SUCCESS, nx_request_prepare(&request.base, 1000U));
        request.rx = &framed;
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2s2_rx_prepare(&owner, &config));
    }

    void Start() {
        ASSERT_EQ(NX_SUCCESS, nx_audio_port_submit(&face, &request));
        EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
        EXPECT_EQ(NX_STREAM_SLOT_FILLING, slot.state);
        EXPECT_EQ(3U, DMA1_Channel4->CNDTR);
        EXPECT_EQ(sram, DMA1_Channel4->CMAR);
        EXPECT_TRUE(dma_irq.enabled);
    }

    void Signal(uint32_t flags) {
        if ((flags & DMA_ISR_TCIF4) != 0U)
            DMA1_Channel4->CNDTR = 0U;
        *const_cast<volatile uint32_t*>(&DMA1->ISR) |= flags;
        dma_irq.active = true;
        nx_stm32f1_i2s2_rx_irq(&owner);
        dma_irq.active = false;
    }

    void Settled(nx_result_t expected, size_t bytes) {
        nx_result_t result{};
        size_t transferred{};
        ASSERT_EQ(NX_SUCCESS,
                  nx_request_result(&request.base, &result, &transferred));
        EXPECT_EQ(expected, result);
        EXPECT_EQ(bytes, transferred);
        EXPECT_EQ(0U, DMA1_Channel4->CMAR);
        EXPECT_FALSE(dma_irq.enabled);
    }
};

class F103I2s2RxBlocks : public F103I2s2RxRegisters {
  protected:
    static constexpr size_t block_bytes = 64U;
    static constexpr uint32_t halfwords = block_bytes / sizeof(uint16_t);
    static constexpr nx_time_us_t service_step = 480U;
    nx_stm32f1_i2s2_rx_blocks_config_t config{{&memory, 1U, 5U}, 8600U, 750U};
    nx_stm32f1_i2s2_rx_blocks_t* owner = nullptr;
    nx_audio_port_t face{&nx_stm32f1_i2s2_rx_blocks_ops, nullptr};
    nx_stream_slot_t slots[3]{};
    nx_stream_t stream{};
    nx_audio_blocks_request_t request{};

    void SetUp() override {
        ASSERT_NO_FATAL_FAILURE(F103I2s2RxRegisters::SetUp());
        auto* storage = reinterpret_cast<void*>(sram + sram_bytes / 2U);
        owner = new (storage) nx_stm32f1_i2s2_rx_blocks_t{};
        face.context = owner;
        for (size_t i = 0U; i < 3U; ++i) {
            slots[i].data = reinterpret_cast<uint8_t*>(sram + i * block_bytes);
            slots[i].capacity = block_bytes;
        }
        ASSERT_EQ(NX_SUCCESS, nx_stream_initialize(&stream, slots, 3U));
        nx_request_initialize(&request.base);
        ASSERT_EQ(NX_SUCCESS,
                  nx_request_prepare(&request.base, NX_DEADLINE_NEVER));
        request.rx = &stream;
        request.block_bytes = block_bytes;
        ASSERT_EQ(NX_SUCCESS,
                  nx_stm32f1_i2s2_rx_blocks_prepare(owner, &config));
    }

    void Start() {
        ASSERT_EQ(NX_SUCCESS, nx_audio_port_start_blocks(&face, &request));
        for (unsigned i = 0U;
             i < 3U && nx_request_state(&request.base) == NX_REQUEST_QUEUED;
             ++i) {
            now += 64U;
            (void)nx_audio_port_service(&face);
        }
        ASSERT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
        constexpr uint32_t mode =
            DMA_CCR_CIRC | DMA_CCR_MINC | DMA_CCR_PSIZE_0 | DMA_CCR_MSIZE_0 |
            DMA_CCR_HTIE | DMA_CCR_TCIE | DMA_CCR_TEIE | DMA_CCR_EN;
        EXPECT_EQ(mode, DMA1_Channel4->CCR & mode);
        EXPECT_EQ(0U, DMA1_Channel4->CCR & (DMA_CCR_DIR | DMA_CCR_PINC));
        EXPECT_EQ(2U * halfwords, DMA1_Channel4->CNDTR);
        EXPECT_EQ(reinterpret_cast<uintptr_t>(&SPI2->DR), DMA1_Channel4->CPAR);
        EXPECT_NE(0U, SPI2->CR2 & SPI_CR2_RXDMAEN);
        EXPECT_NE(0U, SPI2->I2SCFGR & SPI_I2SCFGR_I2SE);
        ASSERT_GE(DMA1_Channel4->CMAR, sram + 3U * block_bytes);
        ASSERT_LE(DMA1_Channel4->CMAR, sram + sram_bytes - 2U * block_bytes);
    }

    void FillHalf(unsigned half, uint16_t code) {
        auto* stage = reinterpret_cast<uint16_t*>(DMA1_Channel4->CMAR);
        for (size_t word = 0U; word < halfwords; ++word)
            stage[half * halfwords + word] = code;
    }

    void Boundary(uint32_t flags, uint32_t remaining) {
        /* Sixteen frames span 1920 us at the nominal 25,000/3 frames/s. */
        const uint32_t previous = DMA1_Channel4->CNDTR;
        for (uint32_t step = 1U; step < 4U; ++step) {
            DMA1_Channel4->CNDTR = previous - step * (halfwords / 4U);
            now += service_step;
            (void)nx_audio_port_service(&face);
        }
        now += service_step;
        Signal(flags, remaining);
    }

    void Signal(uint32_t flags, uint32_t remaining) {
        DMA1_Channel4->CNDTR = remaining;
        if ((flags & DMA_ISR_TEIF4) != 0U)
            DMA1_Channel4->CCR &= ~static_cast<uint32_t>(DMA_CCR_EN);
        *const_cast<volatile uint32_t*>(&DMA1->ISR) |= flags;
        dma_irq.active = true;
        nx_stm32f1_i2s2_rx_blocks_irq(owner);
        dma_irq.active = false;
        (void)nx_audio_port_service(&face);
    }

    void Join() {
        for (unsigned i = 0U;
             i < 8U && nx_request_state(&request.base) != NX_REQUEST_SETTLED;
             ++i) {
            now += 64U;
            (void)nx_audio_port_service(&face);
        }
    }

    void ExpectSettled(nx_result_t expected, size_t bytes) {
        nx_result_t result{};
        size_t transferred{};
        ASSERT_EQ(NX_SUCCESS,
                  nx_request_result(&request.base, &result, &transferred));
        EXPECT_EQ(expected, result);
        EXPECT_EQ(bytes, transferred);
        EXPECT_EQ(0U, SPI2->CR2 & SPI_CR2_RXDMAEN);
        EXPECT_EQ(0U, SPI2->I2SCFGR & SPI_I2SCFGR_I2SE);
        EXPECT_EQ(0U, DMA1_Channel4->CCR & DMA_CCR_EN);
        EXPECT_EQ(0U, DMA1_Channel4->CMAR);
        EXPECT_EQ(0U, DMA1_Channel4->CPAR);
        EXPECT_FALSE(dma_irq.enabled);
        EXPECT_FALSE(dma_irq.pending);
    }
};
} /* namespace */

extern "C" void nx_i2s2_rx_model_write(volatile uint32_t* reg, uint32_t value) {
    if (reg == &DMA1->IFCR) {
        EXPECT_EQ(
            0U, value & ~(DMA_IFCR_CTCIF4 | DMA_IFCR_CHTIF4 | DMA_IFCR_CTEIF4));
        *const_cast<volatile uint32_t*>(&DMA1->ISR) &= ~value;
        return;
    }
    if (reg == &DMA1_Channel4->CCR && refuse_dma_stop &&
        (*reg & DMA_CCR_EN) != 0U && (value & DMA_CCR_EN) == 0U)
        return;
    if (reg == &DMA1_Channel4->CMAR && refuse_address_clear && value == 0U)
        return;
    if (reg == &RCC->APB1RSTR && (value & RCC_APB1RSTR_SPI2RST) != 0U) {
        if (refuse_peripheral_reset)
            return;
        ++reset_count;
        SPI2->I2SCFGR = SPI2->CR2 = SPI2->SR = 0U;
        SPI2->I2SPR = 2U;
    }
    if (reg == &SPI2->I2SCFGR && (*reg & SPI_I2SCFGR_I2SE) != 0U &&
        (value & SPI_I2SCFGR_I2SE) == 0U) {
        if (late_stop)
            now += 32U;
        stopped_at = now;
    }
    *reg = value;
}
extern "C" void nx_i2s2_rx_model_bsrr(GPIO_TypeDef* reg, uint32_t value) {
    reg->ODR = (reg->ODR | (value & 0xffffU)) & ~(value >> 16U);
}
extern "C" uint32_t nx_i2s2_rx_model_status(SPI_TypeDef* reg) {
    if (advance_phase_after_copy != nullptr &&
        *advance_phase_after_copy != 0U) {
        advance_phase_after_copy = nullptr;
        DMA1_Channel4->CNDTR = 63U;
        *const_cast<volatile uint32_t*>(&DMA1->ISR) |= DMA_ISR_TCIF4;
    }
    if (!sampled && (stale_tail || (ready_at != 0U && now >= ready_at)))
        return SPI_SR_RXNE | SPI_SR_CHSIDE;
    return reg->SR;
}
extern "C" uint16_t nx_i2s2_rx_model_receive(SPI_TypeDef*) {
    EXPECT_EQ(0U, SPI2->I2SCFGR & SPI_I2SCFGR_I2SE);
    EXPECT_EQ(0U, DMA1_Channel4->CCR & DMA_CCR_EN);
    sampled = true;
    return sample;
}
extern "C" bool nx_i2s2_rx_model_irq_enabled(IRQn_Type irq) {
    return vector(irq).enabled;
}
extern "C" bool nx_i2s2_rx_model_irq_pending(IRQn_Type irq) {
    return vector(irq).pending;
}
extern "C" bool nx_i2s2_rx_model_irq_active(IRQn_Type irq) {
    return vector(irq).active;
}
extern "C" uint32_t nx_i2s2_rx_model_irq_priority(IRQn_Type irq) {
    return vector(irq).priority;
}
extern "C" void nx_i2s2_rx_model_priority_set(IRQn_Type irq, uint32_t value) {
    vector(irq).priority = value;
}
extern "C" void nx_i2s2_rx_model_irq_enable(IRQn_Type irq) {
    vector(irq).enabled = true;
}
extern "C" void nx_i2s2_rx_model_irq_disable(IRQn_Type irq) {
    vector(irq).enabled = false;
}
extern "C" void nx_i2s2_rx_model_irq_clear(IRQn_Type irq) {
    vector(irq).pending = false;
}
extern "C" bool nx_stm32f1_system_live(void) {
    return true;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    return clock_runs ? ++now : now;
}

TEST_F(F103I2s2Rx, ProgramsTheRatedReceiveClockAndReportsItsNominalRate) {
    EXPECT_EQ(7U | SPI_I2SPR_ODD, SPI2->I2SPR);
    nx_audio_rate_t observed{};
    ASSERT_EQ(NX_SUCCESS, nx_audio_port_rate(&face, &observed));
    EXPECT_EQ(25000U, observed.numerator_hz);
    EXPECT_EQ(3U, observed.denominator);
}

TEST_F(F103I2s2Rx, PublishesOnlyAfterTheTimedTailAndAddressWithdrawal) {
    Start();
    ready_at = now + 6U;
    Signal(DMA_ISR_TCIF4);
    EXPECT_TRUE(sampled);
    EXPECT_GE(stopped_at, ready_at + 3U);
    EXPECT_LT(stopped_at, ready_at + 24U);
    EXPECT_EQ(NX_STREAM_SLOT_FILLING, slot.state);
    EXPECT_EQ(0U, slot.data[6]);
    now += 65U;
    refuse_address_clear = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_service(&face));
    EXPECT_EQ(NX_STREAM_SLOT_FILLING, slot.state);
    refuse_address_clear = false;
    EXPECT_EQ(NX_SUCCESS, nx_audio_port_service(&face));
    Settled(NX_SUCCESS, 8U);
    EXPECT_EQ(NX_STREAM_SLOT_READY, slot.state);
    EXPECT_EQ(sample & 0xffU, slot.data[6]);
    EXPECT_EQ(sample >> 8U, slot.data[7]);
}

TEST_F(F103I2s2Rx, StaleTailFailsClosedAndResetsBeforeReturningTheBlock) {
    Start();
    stale_tail = true;
    Signal(DMA_ISR_TCIF4);
    EXPECT_FALSE(sampled);
    refuse_peripheral_reset = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_service(&face));
    EXPECT_EQ(NX_STREAM_SLOT_FILLING, slot.state);
    refuse_peripheral_reset = false;
    stale_tail = false;
    EXPECT_EQ(NX_ERROR_IO, nx_audio_port_service(&face));
    Settled(NX_ERROR_IO, 0U);
    EXPECT_EQ(1U, reset_count);
    EXPECT_EQ(NX_STREAM_SLOT_FREE, slot.state);
}

TEST_F(F103I2s2Rx, CancelRetainsTheFrameThroughFailedDmaStop) {
    Start();
    refuse_dma_stop = true;
    EXPECT_EQ(NX_SUCCESS, nx_audio_port_cancel(&face, &request));
    now += 1500U;
    EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_service(&face));
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_EQ(NX_STREAM_SLOT_FILLING, slot.state);
    refuse_dma_stop = false;
    EXPECT_EQ(NX_ERROR_CANCELLED, nx_audio_port_service(&face));
    Settled(NX_ERROR_CANCELLED, 0U);
    EXPECT_EQ(NX_STREAM_SLOT_FREE, slot.state);
}

TEST_F(F103I2s2Rx, StalledTimeFailsWithoutPublishing) {
    Start();
    clock_runs = false;
    Signal(DMA_ISR_TCIF4);
    EXPECT_FALSE(sampled);
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_audio_port_service(&face));
    Settled(NX_ERROR_TIMEOUT, 0U);
    EXPECT_EQ(NX_STREAM_SLOT_FREE, slot.state);
}

TEST_F(F103I2s2Rx, PreemptionBeforeStopCannotPublishAnExtraWireCycle) {
    Start();
    ready_at = now + 6U;
    late_stop = true;
    Signal(DMA_ISR_TCIF4);
    EXPECT_FALSE(sampled);
    EXPECT_GE(stopped_at, ready_at + 32U);
    EXPECT_EQ(NX_ERROR_IO, nx_audio_port_service(&face));
    Settled(NX_ERROR_IO, 0U);
    EXPECT_EQ(NX_STREAM_SLOT_FREE, slot.state);
}

TEST_F(F103I2s2RxBlocks, RejectsACeilingBelowTheFastestFactoryHsiRate) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_i2s2_rx_blocks_close(owner));
    config.max_sample_rate_hz = 8400U;
    EXPECT_EQ(NX_ERROR_UNSUPPORTED,
              nx_stm32f1_i2s2_rx_blocks_admit(owner, &config));
}

TEST_F(F103I2s2RxBlocks, PublishesCompletedHalvesWithoutOverwritingAConsumer) {
    ASSERT_NO_FATAL_FAILURE(Start());
    FillHalf(0U, 0x2211U);
    EXPECT_NE(NX_STREAM_SLOT_READY, slots[0].state);
    Boundary(DMA_ISR_HTIF4, halfwords);
    nx_stream_block_t first{};
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &first));
    ASSERT_EQ(block_bytes, first.length);
    EXPECT_EQ(0x11U, first.data[0]);
    EXPECT_EQ(0x22U, first.data[block_bytes - 1U]);

    FillHalf(1U, 0x4433U);
    Boundary(DMA_ISR_TCIF4, 2U * halfwords);
    FillHalf(0U, 0x6655U);
    nx_stream_block_t second{};
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &second));
    EXPECT_EQ(0x33U, second.data[0]);
    EXPECT_EQ(0x11U, first.data[0]);
    EXPECT_EQ(0x22U, first.data[block_bytes - 1U]);
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
    EXPECT_EQ(0U, stream.losses);

    (void)nx_audio_port_stop(&face);
    Join();
    ExpectSettled(NX_ERROR_CANCELLED, 2U * block_bytes);
    EXPECT_EQ(NX_SUCCESS, nx_stream_release(&stream, &second));
    EXPECT_EQ(NX_SUCCESS, nx_stream_release(&stream, &first));
}

TEST_F(F103I2s2RxBlocks, AmbiguousHalfFlagsStopAndRecordALoss) {
    ASSERT_NO_FATAL_FAILURE(Start());
    FillHalf(0U, 0x8091U);
    Boundary(DMA_ISR_HTIF4 | DMA_ISR_TCIF4, 2U * halfwords - 1U);
    Join();
    EXPECT_GT(stream.losses, 0U);
    EXPECT_EQ(NX_STREAM_SLOT_FREE, slots[0].state);
    EXPECT_EQ(0U, stream.outstanding);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&request.base));
    nx_result_t result{};
    size_t bytes{};
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &result, &bytes));
    EXPECT_NE(NX_SUCCESS, result);
    EXPECT_EQ(0U, bytes);
    EXPECT_EQ(0U, DMA1_Channel4->CMAR);
}

TEST_F(F103I2s2RxBlocks, AServiceGapCannotPublishAValidLookingHalf) {
    ASSERT_NO_FATAL_FAILURE(Start());
    FillHalf(0U, 0x0908U);
    now += 2048U;
    Signal(DMA_ISR_HTIF4, halfwords);
    Join();
    EXPECT_GT(stream.losses, 0U);
    EXPECT_EQ(0U, stream.outstanding);
    nx_result_t result{};
    size_t bytes{};
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &result, &bytes));
    EXPECT_NE(NX_SUCCESS, result);
    EXPECT_EQ(0U, bytes);
}

TEST_F(F103I2s2RxBlocks, AHalfFlagCannotPublishTheStillActiveHalf) {
    ASSERT_NO_FATAL_FAILURE(Start());
    FillHalf(0U, 0x5731U);
    now += service_step;
    Signal(DMA_ISR_HTIF4, 2U * halfwords - 1U);
    Join();
    EXPECT_GT(stream.losses, 0U);
    EXPECT_EQ(0U, stream.outstanding);
    nx_result_t result{};
    size_t bytes{};
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &result, &bytes));
    EXPECT_NE(NX_SUCCESS, result);
    EXPECT_EQ(0U, bytes);
}

TEST_F(F103I2s2RxBlocks, ActiveHalfChangingThroughTheCopyDiscardsTheLoan) {
    ASSERT_NO_FATAL_FAILURE(Start());
    FillHalf(0U, 0x5731U);
    advance_phase_after_copy = slots[0].data + block_bytes - 1U;
    Boundary(DMA_ISR_HTIF4, halfwords);
    ASSERT_EQ(nullptr, advance_phase_after_copy);
    Join();
    ExpectSettled(NX_ERROR_OVERFLOW, 0U);
    EXPECT_EQ(1U, stream.losses);
    EXPECT_EQ(NX_STREAM_SLOT_FREE, slots[0].state);
    EXPECT_EQ(0U, stream.outstanding);
}

TEST_F(F103I2s2RxBlocks, ExhaustedPoolPreservesReadyAndBorrowedBlocks) {
    ASSERT_NO_FATAL_FAILURE(Start());
    FillHalf(0U, 0x1101U);
    Boundary(DMA_ISR_HTIF4, halfwords);
    nx_stream_block_t retained{};
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &retained));
    FillHalf(1U, 0x2202U);
    Boundary(DMA_ISR_TCIF4, 2U * halfwords);
    FillHalf(0U, 0x3303U);
    Boundary(DMA_ISR_HTIF4, halfwords);
    FillHalf(1U, 0x4404U);
    Boundary(DMA_ISR_TCIF4, 2U * halfwords);
    Join();
    ExpectSettled(NX_ERROR_OVERFLOW, 3U * block_bytes);
    EXPECT_EQ(1U, stream.losses);
    EXPECT_EQ(0x01U, retained.data[0]);
    EXPECT_EQ(NX_STREAM_SLOT_BORROWED, slots[0].state);
    EXPECT_EQ(NX_STREAM_SLOT_READY, slots[1].state);
    EXPECT_EQ(NX_STREAM_SLOT_READY, slots[2].state);
    EXPECT_EQ(0x02U, slots[1].data[0]);
    EXPECT_EQ(0x03U, slots[2].data[0]);
    EXPECT_EQ(NX_SUCCESS, nx_stream_release(&stream, &retained));
}

TEST_F(F103I2s2RxBlocks, AStoppedClockCannotProveTheBoundaryTime) {
    clock_runs = false;
    ASSERT_NO_FATAL_FAILURE(Start());
    FillHalf(0U, 0x5731U);
    Signal(DMA_ISR_HTIF4, halfwords);
    Join();
    ExpectSettled(NX_ERROR_OVERFLOW, 0U);
    EXPECT_EQ(1U, stream.losses);
    EXPECT_EQ(NX_STREAM_SLOT_FREE, slots[0].state);
}

TEST_F(F103I2s2RxBlocks, RejectsAnApplicationBlockOutsideWritableSram) {
    slots[0].data = reinterpret_cast<uint8_t*>(0x08000000U);
    EXPECT_EQ(NX_ERROR_PERMISSION, nx_audio_port_start_blocks(&face, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_EQ(0U, DMA1_Channel4->CMAR);
    EXPECT_EQ(0U, SPI2->CR2 & SPI_CR2_RXDMAEN);
    EXPECT_FALSE(dma_irq.enabled);
}

TEST_F(F103I2s2RxBlocks, ATransferErrorPreservesThePublishedPrefix) {
    ASSERT_NO_FATAL_FAILURE(Start());
    FillHalf(0U, 0x9876U);
    Boundary(DMA_ISR_HTIF4, halfwords);
    ASSERT_EQ(NX_STREAM_SLOT_READY, slots[0].state);
    FillHalf(1U, 0xabcdU);
    Boundary(DMA_ISR_TCIF4 | DMA_ISR_TEIF4, 2U * halfwords);
    Join();
    EXPECT_GT(stream.losses, 0U);
    ExpectSettled(NX_ERROR_IO, block_bytes);
    EXPECT_EQ(NX_STREAM_SLOT_READY, slots[0].state);
    EXPECT_EQ(NX_STREAM_SLOT_FREE, slots[1].state);
    EXPECT_EQ(0x76U, slots[0].data[0]);
}

TEST_F(F103I2s2RxBlocks, ATransferErrorDuringWithdrawalOverridesCancellation) {
    ASSERT_NO_FATAL_FAILURE(Start());
    refuse_dma_stop = true;
    ASSERT_EQ(NX_ERROR_BUSY, nx_audio_port_stop(&face));
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    Signal(DMA_ISR_TEIF4, halfwords);
    Join();
    ExpectSettled(NX_ERROR_IO, 0U);
    EXPECT_EQ(1U, stream.losses);
}

TEST_F(F103I2s2RxBlocks, StopKeepsTheSessionUntilDmaAndAddressesWithdraw) {
    ASSERT_NO_FATAL_FAILURE(Start());
    refuse_dma_stop = true;
    ASSERT_EQ(NX_ERROR_BUSY, nx_audio_port_stop(&face));
    now += 2000U;
    (void)nx_audio_port_service(&face);
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_NE(0U, DMA1_Channel4->CMAR);

    refuse_dma_stop = false;
    refuse_address_clear = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_audio_port_service(&face));
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));

    refuse_address_clear = false;
    Join();
    ExpectSettled(NX_ERROR_CANCELLED, 0U);
}
