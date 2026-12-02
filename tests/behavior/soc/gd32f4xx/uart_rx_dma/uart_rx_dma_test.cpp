/**
 * \file            uart_rx_dma_test.cpp
 * \brief           GD32 USART0 DMA receive borrow and interrupt withdrawal
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dma_rx.h"
#include "gd32f4xx_dma.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_usart.h"
#include "nexus/arch/arch.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <gtest/gtest.h>
#include <new>
#include <sys/mman.h>

namespace {
constexpr unsigned shift = 16U;
constexpr uintptr_t ram_base = 0x20000000U;
constexpr unsigned ram_size = 4096U;
unsigned reads, masks;
bool hold_dma, hold_clear;
bool enabled[96], pending[96], executing[96];
constexpr uint32_t receive_flags = USART_STAT0_IDLEF | USART_STAT0_RBNE |
                                   USART_STAT0_ORERR | USART_STAT0_NERR |
                                   USART_STAT0_FERR | USART_STAT0_PERR;

class ReceiveDMA : public testing::Test {
  protected:
    struct Metadata {
        nx_gd32_uart_rx_dma_t state;
        nx_stream_t stream;
        nx_stream_slot_t slots[2];
    };
    nx_gd32_uart_rx_dma_t* state = nullptr;
    nx_stream_t* stream = nullptr;
    nx_stream_slot_t* slots = nullptr;
    nx_dma_memory_region_t memory{ram_base, ram_size,
                                  NX_DMA_MEMORY_READ | NX_DMA_MEMORY_WRITE};
    nx_gd32_uart_rx_dma_config_t config{&memory, 1U, 115200U, 5U};
    nx_uart_port_t port{&nx_gd32_uart_rx_dma_ops, nullptr};
    void* peripheral = MAP_FAILED;
    void* cortex = MAP_FAILED;
    void* ram = MAP_FAILED;

    void SetUp() override {
        const int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE;
        peripheral = mmap(reinterpret_cast<void*>(0x40000000U), 0x30000U,
                          PROT_READ | PROT_WRITE, flags, -1, 0);
        cortex = mmap(reinterpret_cast<void*>(0xe000e000U), 0x1000U,
                      PROT_READ | PROT_WRITE, flags, -1, 0);
        ram = mmap(reinterpret_cast<void*>(ram_base), ram_size,
                   PROT_READ | PROT_WRITE, flags, -1, 0);
        ASSERT_NE(peripheral, MAP_FAILED);
        ASSERT_NE(cortex, MAP_FAILED);
        ASSERT_NE(ram, MAP_FAILED);
        reads = masks = 0U;
        hold_dma = hold_clear = false;
        std::fill_n(enabled, 96, false);
        std::fill_n(pending, 96, false);
        std::fill_n(executing, 96, false);
        RCU_CTL = RCU_CTL_IRC16MEN | RCU_CTL_IRC16MSTB;
        RCU_APB2EN = RCU_APB2EN_USART0EN;
        RCU_AHB1EN = RCU_AHB1EN_DMA1EN;
        USART_STAT0(USART0) = USART_STAT0_TC | USART_STAT0_TBE;
        DMA_CH2FCTL(DMA1) = 0x21U;
        auto* metadata = new (static_cast<uint8_t*>(ram) + 256U) Metadata{};
        state = &metadata->state;
        stream = &metadata->stream;
        slots = metadata->slots;
        port.context = state;
        slots[0].data = static_cast<uint8_t*>(ram);
        slots[0].capacity = 8U;
        slots[1].data = static_cast<uint8_t*>(ram) + 16U;
        slots[1].capacity = 8U;
        ASSERT_EQ(nx_stream_initialize(stream, slots, 1), NX_SUCCESS);
    }

    void TearDown() override {
        if (peripheral != MAP_FAILED) {
            EXPECT_EQ(munmap(peripheral, 0x30000U), 0);
        }
        if (cortex != MAP_FAILED) {
            EXPECT_EQ(munmap(cortex, 0x1000U), 0);
        }
        if (ram != MAP_FAILED) {
            EXPECT_EQ(munmap(ram, ram_size), 0);
        }
    }

    void start() {
        ASSERT_EQ(nx_gd32_uart_rx_dma_prepare(state, &config), NX_SUCCESS);
        ASSERT_EQ(nx_uart_port_rx_start(&port, stream), NX_SUCCESS);
        ASSERT_EQ(slots[0].state, NX_STREAM_SLOT_FILLING);
    }

    void input(size_t count, uint32_t uart = 0U, uint32_t dma = 0U) {
        const nx_stream_slot_t& destination = slots[stream->producer];
        ASSERT_NE(USART_CTL2(USART0) & USART_CTL2_DENR, 0U);
        ASSERT_EQ(DMA_CH2PADDR(DMA1), USART0 + 4U);
        ASSERT_EQ(DMA_CH2M0ADDR(DMA1),
                  reinterpret_cast<uintptr_t>(destination.data));
        ASSERT_EQ((DMA_CH2CTL(DMA1) >> 25U) & 7U, 4U);
        ASSERT_EQ(DMA_CH2CNT(DMA1), destination.capacity);
        ASSERT_LE(count, destination.capacity);
        for (size_t i = 0; i < count; ++i)
            destination.data[i] = static_cast<uint8_t>(0x70U + i);
        DMA_CH2CNT(DMA1) = static_cast<uint32_t>(destination.capacity - count);
        if (count == destination.capacity) {
            DMA_CH2CTL(DMA1) &= ~static_cast<uint32_t>(DMA_CHXCTL_CHEN);
            dma |= DMA_INTF_FTFIF;
        }
        DMA_INTF0(DMA1) |= dma << shift;
        USART_STAT0(USART0) |= uart;
    }
};

TEST_F(ReceiveDMA, IdleReturnsOnlyDmaWrittenPrefixAfterBothVectorsQuiesce) {
    start();
    input(3U, USART_STAT0_IDLEF);
    /* FCNT is a hardware status field even in single-data mode. */
    DMA_CH2FCTL(DMA1) = 0x09U;
    executing[USART0_IRQn] = true;
    nx_gd32_uart_rx_dma_irq(state);
    EXPECT_EQ(reads, 0U);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FILLING);
    nx_uart_port_service(&port);
    EXPECT_EQ(reads, 0U);
    executing[USART0_IRQn] = false;
    nx_uart_port_service(&port);
    EXPECT_EQ(reads, 1U);
    EXPECT_EQ(DMA_CH2M0ADDR(DMA1), 0U);
    nx_stream_block_t block{};
    ASSERT_EQ(nx_stream_acquire(stream, &block), NX_SUCCESS);
    EXPECT_EQ(block.length, 3U);
    EXPECT_EQ(block.flags, NX_STREAM_BOUNDARY_IDLE);
    EXPECT_EQ(block.data[2], 0x72U);
    EXPECT_EQ(nx_uart_port_rx_stop(&port), NX_ERROR_BUSY);
    EXPECT_EQ(nx_stream_release(stream, &block), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_uart_rx_dma_close(state), NX_SUCCESS);
}

TEST_F(ReceiveDMA, FullBlockWithoutIdleKeepsOlderConsumerDataUntilRelease) {
    start();
    input(8U);
    nx_gd32_uart_rx_dma_irq(state);
    nx_uart_port_service(&port);
    nx_stream_block_t block{};
    ASSERT_EQ(nx_stream_acquire(stream, &block), NX_SUCCESS);
    EXPECT_EQ(block.length, 8U);
    EXPECT_EQ(block.flags, 0U);
    nx_uart_port_service(&port);
    EXPECT_EQ(DMA_CH2CTL(DMA1), 0U);
    EXPECT_EQ(block.data[7], 0x77U);
    EXPECT_EQ(nx_stream_release(stream, &block), NX_SUCCESS);
    nx_uart_port_service(&port);
    EXPECT_EQ(DMA_CH2M0ADDR(DMA1), ram_base);
    EXPECT_EQ(nx_gd32_uart_rx_dma_close(state), NX_SUCCESS);
}

TEST_F(ReceiveDMA, OverrunAndDmaErrorNeverPublishAndMarkNextBlockLoss) {
    start();
    input(8U, USART_STAT0_ORERR | USART_STAT0_IDLEF, DMA_INTF_TAEIF);
    nx_gd32_uart_rx_dma_irq(state);
    nx_uart_port_service(&port);
    EXPECT_EQ(stream->losses, 1U);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FILLING);
    input(2U, USART_STAT0_IDLEF);
    nx_gd32_uart_rx_dma_irq(state);
    nx_uart_port_service(&port);
    nx_stream_block_t block{};
    ASSERT_EQ(nx_stream_acquire(stream, &block), NX_SUCCESS);
    EXPECT_EQ(block.length, 2U);
    EXPECT_EQ(block.flags, NX_STREAM_BOUNDARY_IDLE | NX_STREAM_BOUNDARY_LOSS);
    EXPECT_EQ(block.lost_blocks, 1U);
    EXPECT_EQ(nx_stream_release(stream, &block), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_uart_rx_dma_close(state), NX_SUCCESS);
}

TEST_F(ReceiveDMA, StopRetainsTheWholeLoanThroughRefusedDisableAndFlagClear) {
    start();
    input(2U);
    hold_dma = true;
    USART_STAT0(USART0) |= USART_STAT0_IDLEF;
    EXPECT_EQ(nx_uart_port_rx_stop(&port), NX_ERROR_BUSY);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FILLING);
    EXPECT_EQ(DMA_CH2M0ADDR(DMA1), ram_base);
    EXPECT_EQ(reads, 0U);
    hold_dma = false;
    hold_clear = true;
    DMA_INTF0(DMA1) |= DMA_INTF_FTFIF << shift;
    EXPECT_EQ(nx_uart_port_rx_stop(&port), NX_ERROR_BUSY);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FILLING);
    hold_clear = false;
    EXPECT_EQ(nx_uart_port_rx_stop(&port), NX_SUCCESS);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FREE);
    EXPECT_EQ(nx_gd32_uart_rx_dma_close(state), NX_SUCCESS);
}

TEST_F(ReceiveDMA, ForeignLaneAndLateInterruptCannotRevokeOrOverwriteLoan) {
    start();
    const uint32_t foreign = static_cast<uint32_t>(ram_base + 128U);
    DMA_CH2M0ADDR(DMA1) = foreign;
    DMA_INTF0(DMA1) = DMA_INTF_FTFIF << shift;
    nx_gd32_uart_rx_dma_irq(state);
    nx_uart_port_service(&port);
    EXPECT_EQ(DMA_CH2M0ADDR(DMA1), foreign);
    EXPECT_EQ(DMA_INTF0(DMA1), DMA_INTF_FTFIF << shift);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FILLING);
    EXPECT_EQ(nx_uart_port_rx_stop(&port), NX_ERROR_BUSY);
}

TEST_F(ReceiveDMA, StaleWakeIsColdAfterStopAndDoesNotClearUnrelatedDma) {
    start();
    EXPECT_EQ(nx_uart_port_rx_stop(&port), NX_SUCCESS);
    DMA_INTF0(DMA1) = DMA_INTF_FTFIF;
    nx_gd32_uart_rx_dma_irq(state);
    nx_uart_port_service(&port);
    EXPECT_EQ(DMA_INTF0(DMA1), DMA_INTF_FTFIF);
    EXPECT_EQ(reads, 0U);
    EXPECT_EQ(nx_gd32_uart_rx_dma_close(state), NX_SUCCESS);
}

TEST_F(ReceiveDMA, RejectsInvalidCapacityAndWrongDmaMemoryBeforeBorrow) {
    ASSERT_EQ(nx_gd32_uart_rx_dma_prepare(state, &config), NX_SUCCESS);
    slots[0].capacity = UINT16_MAX + 1U;
    EXPECT_EQ(nx_uart_port_rx_start(&port, stream), NX_ERROR_INVALID);
    slots[0].capacity = 2U;
    slots[0].data = static_cast<uint8_t*>(ram) + ram_size - 1U;
    EXPECT_EQ(nx_uart_port_rx_start(&port, stream), NX_ERROR_PERMISSION);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FREE);
    EXPECT_EQ(DMA_CH2CTL(DMA1), 0U);
    EXPECT_EQ(nx_gd32_uart_rx_dma_close(state), NX_SUCCESS);
}
TEST_F(ReceiveDMA, RefusesDriverStateInPeripheralAddressSpace) {
    auto* bad_state =
        new (reinterpret_cast<void*>(0x40012000U)) nx_gd32_uart_rx_dma_t{};
    std::array<uint8_t, sizeof(*bad_state)> before{};
    std::memcpy(before.data(), bad_state, before.size());
    EXPECT_EQ(nx_gd32_uart_rx_dma_prepare(bad_state, &config),
              NX_ERROR_INVALID);
    EXPECT_EQ(std::memcmp(before.data(), bad_state, before.size()), 0);
    EXPECT_EQ(USART_CTL0(USART0), 0U);
    EXPECT_EQ(USART_BAUD(USART0), 0U);
    EXPECT_EQ(DMA_CH2CTL(DMA1), 0U);
}

TEST_F(ReceiveDMA, RefusesStreamInPeripheralAddressSpaceBeforeDmaOrMutation) {
    ASSERT_EQ(nx_gd32_uart_rx_dma_prepare(state, &config), NX_SUCCESS);
    auto* bad_stream =
        new (reinterpret_cast<void*>(0x40012000U)) nx_stream_t(*stream);
    std::array<uint8_t, sizeof(*bad_stream)> before{};
    std::memcpy(before.data(), bad_stream, before.size());
    EXPECT_EQ(nx_uart_port_rx_start(&port, bad_stream), NX_ERROR_INVALID);
    EXPECT_EQ(std::memcmp(before.data(), bad_stream, before.size()), 0);
    EXPECT_EQ(slots[0].state, NX_STREAM_SLOT_FREE);
    EXPECT_EQ(USART_CTL2(USART0) & USART_CTL2_DENR, 0U);
    EXPECT_EQ(DMA_CH2CTL(DMA1), 0U);
    EXPECT_FALSE(enabled[USART0_IRQn]);
}

TEST_F(ReceiveDMA, RefusesSlotMetadataInPeripheralAddressSpaceBeforeBorrow) {
    ASSERT_EQ(nx_gd32_uart_rx_dma_prepare(state, &config), NX_SUCCESS);
    auto* bad_slot =
        new (reinterpret_cast<void*>(0x40012800U)) nx_stream_slot_t(slots[0]);
    std::array<uint8_t, sizeof(*bad_slot)> before{};
    std::memcpy(before.data(), bad_slot, before.size());
    stream->slots = bad_slot;
    EXPECT_EQ(nx_uart_port_rx_start(&port, stream), NX_ERROR_INVALID);
    EXPECT_EQ(std::memcmp(before.data(), bad_slot, before.size()), 0);
    EXPECT_EQ(stream->outstanding, 0U);
    EXPECT_EQ(USART_CTL2(USART0) & USART_CTL2_DENR, 0U);
    EXPECT_EQ(DMA_CH2M0ADDR(DMA1), 0U);
    EXPECT_FALSE(enabled[DMA1_Channel2_IRQn]);
}

TEST_F(ReceiveDMA,
       OverlapOfTwoLoansPreservesFullPrefixAndMarksInterruptedFrame) {
    ASSERT_EQ(nx_stream_initialize(stream, slots, 2U), NX_SUCCESS);
    start();
    input(8U);
    USART_STAT1(USART0) = USART_STAT1_BSY;
    nx_gd32_uart_rx_dma_irq(state);
    nx_uart_port_service(&port);
    nx_stream_block_t first{};
    ASSERT_EQ(nx_stream_acquire(stream, &first), NX_SUCCESS);
    EXPECT_EQ(first.length, 8U);
    EXPECT_EQ(first.flags, 0U);
    EXPECT_EQ(first.data[7], 0x77U);
    EXPECT_EQ(DMA_CH2M0ADDR(DMA1), ram_base + 16U);
    input(2U, USART_STAT0_IDLEF);
    nx_gd32_uart_rx_dma_irq(state);
    nx_uart_port_service(&port);
    nx_stream_block_t second{};
    ASSERT_EQ(nx_stream_acquire(stream, &second), NX_SUCCESS);
    EXPECT_EQ(second.length, 2U);
    EXPECT_EQ(second.flags, NX_STREAM_BOUNDARY_IDLE | NX_STREAM_BOUNDARY_LOSS);
    EXPECT_EQ(second.lost_blocks, 1U);
    EXPECT_EQ(first.data[7], 0x77U);
    EXPECT_EQ(DMA_CH2M0ADDR(DMA1), 0U);
    EXPECT_EQ(nx_uart_port_rx_stop(&port), NX_ERROR_BUSY);
    EXPECT_EQ(nx_stream_release(stream, &first), NX_SUCCESS);
    EXPECT_EQ(nx_uart_port_rx_stop(&port), NX_ERROR_BUSY);
    EXPECT_EQ(nx_stream_release(stream, &second), NX_SUCCESS);
    EXPECT_EQ(nx_gd32_uart_rx_dma_close(state), NX_SUCCESS);
}
} /* namespace */

extern "C" uint32_t nx_gd32_uart_rx_test_status(void) {
    return USART_STAT0(USART0);
}
extern "C" uint16_t nx_gd32_uart_rx_test_data(void) {
    EXPECT_EQ(DMA_CH2CTL(DMA1) & DMA_CHXCTL_CHEN, 0U);
    EXPECT_EQ(USART_CTL2(USART0) & USART_CTL2_DENR, 0U);
    USART_STAT0(USART0) &= ~receive_flags;
    ++reads;
    return static_cast<uint16_t>(USART_DATA(USART0));
}
extern "C" bool nx_arch_is_privileged(void) {
    return true;
}
extern "C" bool nx_arch_in_isr(void) {
    return false;
}
extern "C" bool nx_arch_irq_is_masked(void) {
    return masks != 0U;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    return nx_arch_irq_state_t{masks++};
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t value) {
    masks = value.value;
}
extern "C" void nx_arch_isb(void) {
}
extern "C" void nx_arch_dsb(void) {
    if (!(USART_CTL0(USART0) & USART_CTL0_REN))
        USART_STAT1(USART0) &= ~static_cast<uint32_t>(USART_STAT1_BSY);
    if (!hold_clear)
        DMA_INTF0(DMA1) &= ~DMA_INTC0(DMA1);
    DMA_INTC0(DMA1) = 0U;
    if (hold_dma)
        DMA_CH2CTL(DMA1) |= DMA_CHXCTL_CHEN;
    if (!(DMA_CH2CTL(DMA1) & DMA_CHXCTL_CHEN))
        DMA_CH2FCTL(DMA1) = 0x21U;
}
extern "C" uint32_t nx_gd32_system_irq_enabled(IRQn_Type irq) {
    return enabled[irq];
}
extern "C" uint32_t nx_gd32_system_irq_pending(IRQn_Type irq) {
    return pending[irq];
}
extern "C" uint32_t nx_gd32_system_irq_active(IRQn_Type irq) {
    return executing[irq];
}
extern "C" uint32_t nx_gd32_system_irq_get_priority(IRQn_Type irq) {
    return __NVIC_GetPriority(irq);
}
extern "C" void nx_gd32_system_irq_priority(IRQn_Type irq, uint32_t value) {
    __NVIC_SetPriority(irq, value);
}
extern "C" void nx_gd32_system_irq_enable(IRQn_Type irq) {
    enabled[irq] = true;
}
extern "C" void nx_gd32_system_irq_disable(IRQn_Type irq) {
    enabled[irq] = false;
}
extern "C" void nx_gd32_system_irq_clear(IRQn_Type irq) {
    pending[irq] = false;
}
