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
unsigned reset_count;

Vector& vector(IRQn_Type irq) {
    EXPECT_TRUE(irq == DMA1_Channel4_IRQn || irq == SPI2_IRQn);
    return irq == DMA1_Channel4_IRQn ? dma_irq : spi_irq;
}

void* map_at(uintptr_t address, size_t bytes) {
    return mmap(reinterpret_cast<void*>(address), bytes, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
}

class F103I2s2Rx : public testing::Test {
  protected:
    void* bus = MAP_FAILED;
    void* ram = MAP_FAILED;
    nx_dma_memory_region_t memory{sram, sram_bytes, NX_DMA_MEMORY_WRITE};
    nx_stm32f1_i2s2_rx_config_t config{&memory, 1U, 5U};
    nx_stm32f1_i2s2_rx_t owner{};
    nx_audio_port_t face{&nx_stm32f1_i2s2_rx_ops, &owner};
    nx_stream_slot_t slot{};
    nx_stream_t stream{};
    nx_frame_stream_t framed{};
    nx_audio_request_t request{};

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
        dma_irq = {false, false, false, 4U};
        spi_irq = {false, false, false, 6U};
        GPIOB->CRL = GPIOB->CRH = 0x44444444U;
        RCC->CR = RCC_CR_HSIRDY;
        SPI2->I2SPR = 2U;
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

    void TearDown() override {
        if (bus != MAP_FAILED) {
            EXPECT_EQ(0, munmap(bus, mmio_bytes));
        }
        if (ram != MAP_FAILED) {
            EXPECT_EQ(0, munmap(ram, sram_bytes));
        }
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
