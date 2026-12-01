/**
 * \file            uart_rx_dma_test.cpp
 * \brief           F103 finite RX DMA detach, faults and immutable blocks
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/uart/uart_rx_dma.h"
#if defined(NEXUS_STM32F1_UART_POLL)
#include "drivers/uart/poll.h"
#endif
#include "system/platform.h"
#if defined(NEXUS_STM32F1_UART_DUPLEX)
#include "drivers/uart/uart_duplex.h"
#endif
#include <gtest/gtest.h>
#if defined(NEXUS_STM32F1_UART_CIRCULAR_RX)
#include <new>
#endif
#include <sys/mman.h>

namespace {
constexpr uintptr_t mmio = 0x40000000U;
constexpr uintptr_t sram = 0x20000000U;
constexpr size_t mmio_bytes = 0x24000U;
constexpr size_t sram_bytes = 0x2000U;
#if defined(STM32F103xE)
auto* const uart = UART4;
auto* const gpio = GPIOC;
auto* const dma = DMA2;
auto* const rx_lane = DMA2_Channel3;
#if defined(NEXUS_STM32F1_UART_DUPLEX)
auto* const tx_lane = DMA2_Channel5;
constexpr uint32_t tx_complete = DMA_ISR_TCIF5;
#endif
constexpr auto uart_vector = UART4_IRQn;
constexpr auto rx_vector = DMA2_Channel3_IRQn;
constexpr auto tx_vector = DMA2_Channel4_5_IRQn;
constexpr uint32_t rx_events = DMA_ISR_TCIF3 | DMA_ISR_HTIF3 | DMA_ISR_TEIF3;
constexpr uint32_t tx_events = DMA_ISR_TCIF5 | DMA_ISR_HTIF5 | DMA_ISR_TEIF5;
constexpr uint32_t rx_global = DMA_ISR_GIF3;
constexpr uint32_t tx_global = DMA_ISR_GIF5;
#if defined(NEXUS_STM32F1_UART_CIRCULAR_RX)
static_assert(rx_vector == 58);
constexpr uint32_t rx_half = DMA_ISR_HTIF3;
constexpr uint32_t rx_complete = DMA_ISR_TCIF3;
#endif
constexpr uint8_t tx_pin = 10U;
constexpr uint8_t rx_pin = 11U;
#else
auto* const uart = USART2;
auto* const gpio = GPIOA;
auto* const dma = DMA1;
auto* const rx_lane = DMA1_Channel6;
#if defined(NEXUS_STM32F1_UART_DUPLEX)
auto* const tx_lane = DMA1_Channel7;
constexpr uint32_t tx_complete = DMA_ISR_TCIF7;
#endif
constexpr auto uart_vector = USART2_IRQn;
constexpr auto rx_vector = DMA1_Channel6_IRQn;
constexpr auto tx_vector = DMA1_Channel7_IRQn;
constexpr uint32_t rx_events = DMA_ISR_TCIF6 | DMA_ISR_HTIF6 | DMA_ISR_TEIF6;
constexpr uint32_t tx_events = DMA_ISR_TCIF7 | DMA_ISR_HTIF7 | DMA_ISR_TEIF7;
constexpr uint32_t rx_global = DMA_ISR_GIF6;
constexpr uint32_t tx_global = DMA_ISR_GIF7;
#if defined(NEXUS_STM32F1_UART_CIRCULAR_RX)
constexpr uint32_t rx_half = DMA_ISR_HTIF6;
constexpr uint32_t rx_complete = DMA_ISR_TCIF6;
#endif
constexpr uint8_t tx_pin = 2U;
constexpr uint8_t rx_pin = 3U;
#endif
struct Vector {
    bool enabled;
    bool pending;
    bool active;
    unsigned priority;
};
Vector dma_irq;
Vector tx_irq;
Vector uart_irq;
bool refuse_dma_disable;
bool refuse_dma_clear;
bool refuse_dma_address_clear;
bool refuse_idle_irq_disable;
bool late_uart_error;
bool sr_sampled;
unsigned dr_reads;
unsigned dr_writes;
unsigned irq_mutations;
nx_time_us_t now;
#if defined(NEXUS_STM32F1_UART_IRQ_BLOCKS)
bool idle_after_dr_read;
nx_time_us_t time_step;
#endif
#if defined(NEXUS_STM32F1_UART_CIRCULAR_RX)
unsigned status_reads_until_wrap;
#endif

Vector& vector(IRQn_Type irq) {
    EXPECT_TRUE(irq == rx_vector || irq == tx_vector || irq == uart_vector);
    return irq == rx_vector ? dma_irq : irq == tx_vector ? tx_irq : uart_irq;
}

void* map_at(uintptr_t address, size_t bytes) {
    return mmap(reinterpret_cast<void*>(address), bytes, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
}

class F103ReceiveDma : public testing::Test {
  protected:
    void* bus = MAP_FAILED;
    void* ram = MAP_FAILED;
    nx_dma_memory_region_t region{sram, sram_bytes, NX_DMA_MEMORY_WRITE};
    nx_stm32f1_uart_rx_dma_t owner{};
    nx_stm32f1_uart_rx_dma_config_t config{};
    const nx_uart_port_t face{&nx_stm32f1_uart_rx_dma_ops, &owner};
    nx_stream_t stream{};
    nx_stream_slot_t slots[2]{};

    void SetUp() override {
        bus = map_at(mmio, mmio_bytes);
        ASSERT_EQ(bus, reinterpret_cast<void*>(mmio));
        ram = map_at(sram, sram_bytes);
        ASSERT_EQ(ram, reinterpret_cast<void*>(sram));

        dma_irq = {false, false, false, 7U};
        uart_irq = {false, false, false, 11U};
        tx_irq = {false, false, false, 9U};
        refuse_dma_disable = refuse_dma_clear = late_uart_error = false;
        sr_sampled = refuse_dma_address_clear = refuse_idle_irq_disable = false;
        dr_reads = dr_writes = irq_mutations = 0U;
        now = 30U;
#if defined(NEXUS_STM32F1_UART_IRQ_BLOCKS)
        idle_after_dr_read = false;
        time_step = 0U;
#endif
#if defined(NEXUS_STM32F1_UART_CIRCULAR_RX)
        status_reads_until_wrap = 0U;
#endif
        gpio->CRL = gpio->CRH = 0x44444444U;
        uart->SR = USART_SR_TC | USART_SR_TXE;
        config.uart = {uart,
                       nullptr,
                       gpio,
                       uart_vector,
                       8000000U,
                       115200U,
                       nullptr,
                       0U,
                       NX_UART_RX_BLOCKS,
                       0U,
                       rx_pin,
                       5U,
                       0U,
                       NX_STM32F1_UART_WIRE_NONE,
                       0U};
        config.dma = dma;
        config.channel = rx_lane;
        config.irq = rx_vector;
        config.regions = &region;
        config.region_count = 1U;
        slots[0].data = reinterpret_cast<uint8_t*>(sram);
        slots[0].capacity = 4U;
        slots[1].data = reinterpret_cast<uint8_t*>(sram + 16U);
        slots[1].capacity = 8U;
        ASSERT_EQ(NX_SUCCESS, nx_stream_initialize(&stream, slots, 2U));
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
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_rx_dma_prepare(&owner, &config));
    }

    void Start() {
        ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_start(&face, &stream));
        EXPECT_EQ(4U, rx_lane->CNDTR);
        EXPECT_EQ(sram, rx_lane->CMAR);
        EXPECT_EQ(0U, rx_lane->CCR & (DMA_CCR_DIR | DMA_CCR_CIRC));
        EXPECT_NE(0U, uart->CR3 & USART_CR3_DMAR);
        EXPECT_NE(0U, rx_lane->CCR & DMA_CCR_EN);
        EXPECT_EQ(0U, uart->CR1 & (USART_CR1_TE | USART_CR1_RXNEIE));
        const uint32_t control = tx_pin < 8U ? gpio->CRL : gpio->CRH;
        EXPECT_EQ(0x4U, (control >> (4U * (tx_pin % 8U))) & 0xfU);
    }

    void Signal(uint32_t dma_flags, uint32_t uart_flags, unsigned remaining,
                nx_stm32f1_uart_rx_dma_t* receiver = nullptr) {
        rx_lane->CNDTR = remaining;
        auto* const isr = const_cast<volatile uint32_t*>(&dma->ISR);
        *isr |= dma_flags == 0U ? 0U : dma_flags | rx_global;
        uart->SR |= uart_flags;
        auto& irq = dma_flags != 0U ? dma_irq : uart_irq;
        irq.active = true;
        nx_stm32f1_uart_rx_dma_irq(receiver == nullptr ? &owner : receiver);
        irq.active = false;
    }
};
} /* namespace */

extern "C" void nx_dma_model_write(volatile uint32_t* reg, uint32_t value) {
    if (reg == &dma->IFCR) {
        EXPECT_EQ(0U, value & ~(rx_events | tx_events));
        EXPECT_TRUE((value & rx_events) == 0U || (value & tx_events) == 0U);
        auto* const isr = const_cast<volatile uint32_t*>(&dma->ISR);
        if (!refuse_dma_clear)
            *isr &=
                ~(value | ((value & rx_events) == 0U ? tx_global : rx_global));
        return;
    }
    if (reg == &rx_lane->CCR && (value & DMA_CCR_EN) == 0U &&
        (rx_lane->CCR & DMA_CCR_EN) != 0U) {
        EXPECT_EQ(0U, uart->CR3 & USART_CR3_DMAR);
        if (refuse_dma_disable)
            return;
        if (late_uart_error)
            uart->SR |= USART_SR_ORE;
    }
    if (reg == &rx_lane->CMAR && value == 0U && refuse_dma_address_clear)
        return;
    if (reg == &uart->CR1 && (value & USART_CR1_IDLEIE) == 0U &&
        (uart->CR1 & USART_CR1_IDLEIE) != 0U && refuse_idle_irq_disable)
        return;
    *reg = value;
}

extern "C" void nx_dma_model_bsrr(GPIO_TypeDef* reg, uint32_t value) {
    reg->ODR = (reg->ODR | (value & 0xffffU)) & ~(value >> 16U);
}

extern "C" uint32_t nx_dma_model_status(USART_TypeDef* reg) {
    EXPECT_EQ(uart, reg);
    sr_sampled = true;
#if defined(NEXUS_STM32F1_UART_CIRCULAR_RX)
    if (status_reads_until_wrap != 0U && --status_reads_until_wrap == 0U) {
        *const_cast<volatile uint32_t*>(&dma->ISR) |= rx_complete;
        rx_lane->CNDTR = 63U;
    }
#endif
    return reg->SR;
}

extern "C" uint8_t nx_dma_model_rx(USART_TypeDef* reg) {
    EXPECT_EQ(uart, reg);
    EXPECT_TRUE(sr_sampled);
    EXPECT_EQ(0U, reg->CR3 & USART_CR3_DMAR);
    EXPECT_EQ(0U, rx_lane->CCR & DMA_CCR_EN);
    sr_sampled = false;
    ++dr_reads;
    constexpr uint32_t read_to_clear = USART_SR_PE | USART_SR_FE | USART_SR_NE |
                                       USART_SR_ORE | USART_SR_RXNE |
                                       USART_SR_IDLE;
    reg->SR &= ~read_to_clear;
#if defined(NEXUS_STM32F1_UART_IRQ_BLOCKS)
    if (idle_after_dr_read) {
        reg->SR |= USART_SR_IDLE;
        idle_after_dr_read = false;
    }
#endif
    return static_cast<uint8_t>(reg->DR);
}

extern "C" void nx_dma_model_tc_clear(USART_TypeDef* reg) {
    reg->SR &= ~static_cast<uint32_t>(USART_SR_TC);
}
extern "C" void nx_dma_model_tx(USART_TypeDef* reg, uint8_t value) {
    EXPECT_EQ(uart, reg);
    EXPECT_TRUE(sr_sampled);
    sr_sampled = false;
    ++dr_writes;
    reg->DR = value;
    reg->SR &= ~static_cast<uint32_t>(USART_SR_TC | USART_SR_TXE);
}
extern "C" bool nx_dma_model_irq_enabled(IRQn_Type irq) {
    return vector(irq).enabled;
}
extern "C" bool nx_dma_model_irq_pending(IRQn_Type irq) {
    return vector(irq).pending;
}
extern "C" bool nx_dma_model_irq_active(IRQn_Type irq) {
    return vector(irq).active;
}
extern "C" uint32_t nx_dma_model_irq_priority(IRQn_Type irq) {
    return vector(irq).priority;
}
extern "C" void nx_dma_model_irq_priority_set(IRQn_Type irq, uint32_t value) {
    ++irq_mutations;
    vector(irq).priority = value;
}
extern "C" void nx_dma_model_irq_enable(IRQn_Type irq) {
    ++irq_mutations;
    vector(irq).enabled = true;
}
extern "C" void nx_dma_model_irq_disable(IRQn_Type irq) {
    ++irq_mutations;
    vector(irq).enabled = false;
}
extern "C" void nx_dma_model_irq_clear(IRQn_Type irq) {
    ++irq_mutations;
    vector(irq).pending = false;
}
extern "C" bool nx_stm32f1_system_live(void) {
    return true;
}
extern "C" nx_time_us_t nx_time_now_us(void) {
    const nx_time_us_t sample = now;
#if defined(NEXUS_STM32F1_UART_IRQ_BLOCKS)
    now += time_step;
#endif
    return sample;
}

#if defined(NEXUS_STM32F1_UART_POLL)
TEST_F(F103ReceiveDma, Usart2PioReadsRdrAndWaitsForFreshTcWithoutNvic) {
    nx_stm32f1_uart_poll_t state{};
    const nx_uart_port_t port{&nx_stm32f1_uart_poll_ops, &state};
    ASSERT_EQ(NX_SUCCESS,
              nx_stm32f1_uart_poll_prepare(&state, 8000000U, 115200U));
    EXPECT_EQ(USART_CR1_UE | USART_CR1_RE | USART_CR1_TE, uart->CR1);
    EXPECT_EQ(0U, uart->CR3);
    EXPECT_EQ(0U, irq_mutations);

    uint8_t out[2]{0xffU, 0xffU};
    size_t count = 99U;
    uart->SR |= USART_SR_RXNE | USART_SR_ORE;
    uart->DR = 0x47U;
    EXPECT_EQ(NX_ERROR_OVERFLOW,
              nx_uart_port_read_bytes(&port, out, 2U, &count));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(0x47U, out[0]);
    EXPECT_EQ(0xffU, out[1]);
    EXPECT_EQ(1U, dr_reads);
    EXPECT_EQ(NX_ERROR_EMPTY, nx_uart_port_read_bytes(&port, out, 2U, &count));
    EXPECT_EQ(0U, count);
    EXPECT_EQ(1U, dr_reads);

    const uint8_t payload[] = {0x55U, 0xaaU};
    nx_uart_tx_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&request, payload, 2U, 100U));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_submit(&port, &request));
    EXPECT_EQ(0U, dr_writes);
    nx_uart_port_service(&port);
    EXPECT_EQ(1U, dr_writes);
    EXPECT_EQ(payload[0], uart->DR);
    uart->SR |= USART_SR_TXE;
    nx_uart_port_service(&port);
    EXPECT_EQ(2U, dr_writes);
    EXPECT_EQ(payload[1], uart->DR);
    nx_uart_port_service(&port);
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
    uart->SR |= USART_SR_TXE | USART_SR_TC;
    nx_uart_port_service(&port);
    nx_result_t terminal;
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &terminal, &count));
    EXPECT_EQ(NX_SUCCESS, terminal);
    EXPECT_EQ(2U, count);

    ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&request, payload, 1U, 101U));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_submit(&port, &request));
    now = 101U;
    nx_uart_port_service(&port);
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &terminal, &count));
    EXPECT_EQ(NX_ERROR_TIMEOUT, terminal);
    EXPECT_EQ(0U, count);
    EXPECT_EQ(2U, dr_writes);
    EXPECT_EQ(USART_CR1_UE | USART_CR1_RE | USART_CR1_TE, uart->CR1);

    ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&request, payload, 2U, 500U));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_submit(&port, &request));
    nx_uart_port_service(&port);
    ASSERT_EQ(3U, dr_writes);
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_cancel(&port, &request));
    now = 1000U;
    nx_uart_port_service(&port);
    EXPECT_EQ(NX_REQUEST_QUARANTINED, nx_request_state(&request.base));
    EXPECT_EQ(NX_ERROR_BUSY, nx_uart_port_stop(&port));
    EXPECT_EQ(3U, dr_writes);
    uart->SR |= USART_SR_TC | USART_SR_TXE;
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_poll_close(&state));
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &terminal, &count));
    EXPECT_EQ(NX_ERROR_CANCELLED, terminal);
    EXPECT_EQ(1U, count);
    EXPECT_EQ(0U, irq_mutations);
    EXPECT_EQ(11U, uart_irq.priority);
    EXPECT_FALSE(uart_irq.enabled);
}
#endif

#if defined(NEXUS_STM32F1_UART_IRQ_BLOCKS)
TEST_F(F103ReceiveDma, Usart2IrqBlocksPreserveFullIdleLossAndStopLoans) {
    nx_stm32f1_uart_blocks_t state{};
    auto irq_config = config.uart;
    irq_config.tx_registers = gpio;
    irq_config.tx_pin = tx_pin;
    const nx_uart_port_t port{&nx_stm32f1_uart_blocks_ops, &state};
    slots[0].capacity = 2U;
    ASSERT_EQ(NX_SUCCESS, nx_stream_initialize(&stream, slots, 1U));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&state.uart, &irq_config));
    ASSERT_EQ(0U, uart->CR1 & (USART_CR1_RXNEIE | USART_CR1_IDLEIE));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_start(&port, &stream));
    EXPECT_EQ(USART_CR1_RXNEIE | USART_CR1_IDLEIE,
              uart->CR1 & (USART_CR1_RXNEIE | USART_CR1_IDLEIE));
    EXPECT_EQ(0U, uart->CR3 & (USART_CR3_DMAR | USART_CR3_DMAT));

    auto receive = [&](uint32_t status, uint8_t value = 0U) {
        uart->SR = status;
        uart->DR = value;
        sr_sampled = false;
        const unsigned before = dr_reads;
        uart_irq.active = true;
        nx_stm32f1_uart_blocks_irq(&state);
        uart_irq.active = false;
        EXPECT_EQ(before + 1U, dr_reads);
    };
    receive(USART_SR_RXNE, 0x31U);
    nx_stream_block_t block{};
    EXPECT_EQ(NX_ERROR_EMPTY, nx_stream_acquire(&stream, &block));
    receive(USART_SR_RXNE | USART_SR_IDLE, 0x32U);
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &block));
    ASSERT_EQ(2U, block.length);
    EXPECT_EQ(NX_STREAM_BOUNDARY_IDLE, block.flags);

    receive(USART_SR_RXNE | USART_SR_ORE, 0xFFU);
    EXPECT_EQ(0x31U, block.data[0]);
    EXPECT_EQ(0x32U, block.data[1]);
    ASSERT_EQ(NX_SUCCESS, nx_stream_release(&stream, &block));
    receive(USART_SR_RXNE, 0x41U);
    receive(USART_SR_FE, 0xFFU);
    refuse_idle_irq_disable = true;
    EXPECT_EQ(NX_ERROR_IO, nx_uart_port_rx_stop(&port));
    EXPECT_EQ(NX_ERROR_EMPTY, nx_stream_acquire(&stream, &block));
    refuse_idle_irq_disable = false;
    EXPECT_EQ(NX_ERROR_BUSY, nx_uart_port_rx_stop(&port));
    EXPECT_EQ(0U, uart->CR1 & (USART_CR1_RXNEIE | USART_CR1_IDLEIE));
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &block));
    ASSERT_EQ(1U, block.length);
    EXPECT_EQ(0x41U, block.data[0]);
    EXPECT_EQ(NX_STREAM_BOUNDARY_LOSS | NX_STREAM_BOUNDARY_ERROR, block.flags);
    EXPECT_NE(0U, block.lost_blocks);
    EXPECT_EQ(NX_ERROR_BUSY, nx_uart_port_rx_stop(&port));
    ASSERT_EQ(NX_SUCCESS, nx_stream_release(&stream, &block));
    EXPECT_EQ(NX_SUCCESS, nx_uart_port_rx_stop(&port));
    EXPECT_TRUE(uart_irq.enabled);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_blocks_close(&state));
    EXPECT_FALSE(uart_irq.enabled);
}

TEST_F(F103ReceiveDma, IrqBlockTxRechecksDeadlineBeforeBorrowing) {
    nx_stm32f1_uart_blocks_t state{};
    auto irq_config = config.uart;
    irq_config.tx_registers = gpio;
    irq_config.tx_pin = tx_pin;
    const nx_uart_port_t port{&nx_stm32f1_uart_blocks_ops, &state};
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&state.uart, &irq_config));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_start(&port, &stream));
    const uint8_t data = 0x53U;
    nx_uart_tx_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&request, &data, 1U, now + 1U));
    const uint32_t before = uart->CR1;
    time_step = 1U;
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_uart_port_submit(&port, &request));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&request.base));
    EXPECT_EQ(nullptr, state.uart.active);
    EXPECT_EQ(before, uart->CR1);
}

TEST_F(F103ReceiveDma, IrqBlockStopReportsByteDrainedBeforeFailedReadback) {
    nx_stm32f1_uart_blocks_t state{};
    auto irq_config = config.uart;
    irq_config.tx_registers = gpio;
    irq_config.tx_pin = tx_pin;
    const nx_uart_port_t port{&nx_stm32f1_uart_blocks_ops, &state};
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&state.uart, &irq_config));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_start(&port, &stream));
    uart->DR = 0x41U;
    uart->SR = USART_SR_RXNE;
    nx_stm32f1_uart_blocks_irq(&state);

    uart->DR = 0x42U;
    uart->SR = USART_SR_RXNE;
    idle_after_dr_read = true;
    ASSERT_EQ(NX_ERROR_IO, nx_uart_port_rx_stop(&port));
    EXPECT_EQ(&stream, state.stream);
    nx_stream_block_t block{};
    EXPECT_EQ(NX_ERROR_EMPTY, nx_stream_acquire(&stream, &block));
    ASSERT_EQ(NX_ERROR_BUSY, nx_uart_port_rx_stop(&port));
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &block));
    ASSERT_EQ(1U, block.length);
    EXPECT_EQ(0x41U, block.data[0]);
    EXPECT_EQ(NX_STREAM_BOUNDARY_LOSS, block.flags);
    EXPECT_EQ(1U, block.lost_blocks);
    ASSERT_EQ(NX_SUCCESS, nx_stream_release(&stream, &block));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_blocks_close(&state));
}
#endif

#if defined(NEXUS_STM32F1_UART_CIRCULAR_RX)
TEST_F(F103ReceiveDma, CircularCopiesOnlyStableHalvesAndStopsOnLostPhase) {
    constexpr size_t half = 32U;
    auto* receiver =
        new (reinterpret_cast<void*>(sram + 4096U)) nx_stm32f1_uart_rx_dma_t{};
    const nx_uart_port_t port{&nx_stm32f1_uart_rx_dma_ops, receiver};
    slots[0].capacity = slots[1].capacity = half;
    slots[1].data = reinterpret_cast<uint8_t*>(sram + half);
    ASSERT_EQ(NX_SUCCESS, nx_stream_initialize(&stream, slots, 2U));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_rx_dma_prepare(receiver, &config));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_start(&port, &stream));
    ASSERT_NE(0U, rx_lane->CCR & DMA_CCR_CIRC);
    ASSERT_EQ(2U * half, rx_lane->CNDTR);
    ASSERT_EQ(reinterpret_cast<uintptr_t>(receiver->rx.staging), rx_lane->CMAR);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(&uart->DR), rx_lane->CPAR);
    EXPECT_EQ(0U, uart->CR1 & (USART_CR1_TE | USART_CR1_IDLEIE));
    const uint32_t tx_control = tx_pin < 8U ? gpio->CRL : gpio->CRH;
    EXPECT_EQ(0x4U, (tx_control >> (4U * (tx_pin % 8U))) & 0xfU);
    constexpr uint32_t other_lane = tx_events | tx_global;
    *const_cast<volatile uint32_t*>(&dma->ISR) |= other_lane;
    auto* staging = reinterpret_cast<uint8_t*>(rx_lane->CMAR);
    for (size_t i = 0U; i < 2U * half; ++i)
        staging[i] = static_cast<uint8_t>(i);

    nx_stream_block_t first{}, second{};
    Signal(0U, USART_SR_IDLE, 2U * half, receiver);
    EXPECT_EQ(NX_ERROR_EMPTY, nx_stream_acquire(&stream, &first));
    Signal(rx_half, 0U, half, receiver);
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &first));
    ASSERT_EQ(half, first.length);
    EXPECT_EQ(0U, first.data[0]);
    EXPECT_EQ(31U, first.data[half - 1U]);
    EXPECT_NE(0U, rx_lane->CCR & DMA_CCR_EN);

    Signal(rx_complete, 0U, 2U * half - 1U, receiver);
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &second));
    ASSERT_EQ(half, second.length);
    EXPECT_EQ(32U, second.data[0]);
    staging[0] = 0xA5U;
    EXPECT_EQ(0U, first.data[0]);

    refuse_dma_disable = true;
    Signal(rx_half | rx_complete, 0U, half - 1U, receiver);
    EXPECT_EQ(0U, uart->CR3 & USART_CR3_DMAR);
    EXPECT_EQ(NX_ERROR_BUSY, nx_uart_port_rx_stop(&port));
    EXPECT_EQ(1U, stream.losses);
    EXPECT_NE(0U, rx_lane->CCR & DMA_CCR_EN);
    refuse_dma_disable = false;
    refuse_dma_address_clear = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_uart_port_rx_stop(&port));
    EXPECT_EQ(0U, rx_lane->CCR & DMA_CCR_EN);
    EXPECT_NE(0U, rx_lane->CMAR);
    refuse_dma_address_clear = false;
    EXPECT_EQ(NX_ERROR_BUSY, nx_uart_port_rx_stop(&port));
    EXPECT_EQ(0U, rx_lane->CPAR | rx_lane->CMAR);
    EXPECT_FALSE(dma_irq.enabled);
    EXPECT_FALSE(uart_irq.enabled);
    EXPECT_EQ(other_lane, dma->ISR);
    EXPECT_EQ(0U, first.data[0]);
    EXPECT_EQ(32U, second.data[0]);
    EXPECT_EQ(NX_SUCCESS, nx_stream_release(&stream, &first));
    EXPECT_EQ(NX_ERROR_BUSY, nx_uart_port_rx_stop(&port));
    EXPECT_EQ(NX_SUCCESS, nx_stream_release(&stream, &second));
    EXPECT_EQ(NX_SUCCESS, nx_uart_port_rx_stop(&port));
    EXPECT_EQ(1U, stream.losses);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_rx_dma_close(receiver));
}

TEST_F(F103ReceiveDma, CircularRejectsSmallBlocksAndDiscardsRacingCopy) {
    auto* receiver =
        new (reinterpret_cast<void*>(sram + 4096U)) nx_stm32f1_uart_rx_dma_t{};
    const nx_uart_port_t port{&nx_stm32f1_uart_rx_dma_ops, receiver};
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_rx_dma_prepare(receiver, &config));
    EXPECT_EQ(NX_ERROR_INVALID, nx_uart_port_rx_start(&port, &stream));
    EXPECT_EQ(0U, rx_lane->CMAR);
    slots[0].capacity = slots[1].capacity = 32U;
    slots[1].data = reinterpret_cast<uint8_t*>(sram + 32U);
    ASSERT_EQ(NX_SUCCESS, nx_stream_initialize(&stream, slots, 2U));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_start(&port, &stream));

    status_reads_until_wrap = 3U;
    Signal(rx_half, 0U, 32U, receiver);
    nx_stream_block_t block{};
    EXPECT_EQ(NX_ERROR_EMPTY, nx_stream_acquire(&stream, &block));
    EXPECT_EQ(1U, stream.losses);
    EXPECT_EQ(0U, stream.outstanding);
    EXPECT_EQ(0U, rx_lane->CCR & DMA_CCR_EN);
    EXPECT_EQ(NX_SUCCESS, nx_uart_port_rx_stop(&port));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_rx_dma_close(receiver));
}
#elif defined(STM32F103xE)
TEST_F(F103ReceiveDma, Uart4PublishesIdleAndFullBlocksThroughDma2Channel3) {
    config.channel = DMA2_Channel5;
    EXPECT_EQ(NX_ERROR_INVALID, nx_stm32f1_uart_rx_dma_admit(&owner, &config));
    config.channel = DMA2_Channel3;
    config.irq = DMA2_Channel4_5_IRQn;
    EXPECT_EQ(NX_ERROR_INVALID, nx_stm32f1_uart_rx_dma_admit(&owner, &config));
    config.irq = DMA2_Channel3_IRQn;
    ASSERT_NO_FATAL_FAILURE(Prepare());
    ASSERT_NO_FATAL_FAILURE(Start());
    EXPECT_EQ(RCC_AHBENR_DMA2EN, RCC->AHBENR);
    EXPECT_EQ(RCC_APB1ENR_UART4EN, RCC->APB1ENR);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(&UART4->DR), DMA2_Channel3->CPAR);
    EXPECT_EQ(0U, DMA1_Channel6->CCR);
    EXPECT_TRUE(dma_irq.enabled);
    EXPECT_FALSE(tx_irq.enabled);
    EXPECT_TRUE(uart_irq.enabled);

    constexpr uint32_t other_lane = DMA_ISR_GIF5 | DMA_ISR_TCIF5;
    *const_cast<volatile uint32_t*>(&DMA2->ISR) |= other_lane;
    USART2->SR = USART_SR_IDLE;
    nx_uart_port_service(&face);
    nx_stream_block_t tail{};
    EXPECT_EQ(NX_ERROR_EMPTY, nx_stream_acquire(&stream, &tail));
    EXPECT_EQ(NX_STREAM_SLOT_FILLING, slots[0].state);

    slots[0].data[0] = 0x41U;
    slots[0].data[1] = 0x52U;
    refuse_dma_address_clear = true;
    Signal(0U, USART_SR_IDLE, 2U);
    nx_uart_port_service(&face);
    EXPECT_EQ(NX_ERROR_EMPTY, nx_stream_acquire(&stream, &tail));
    refuse_dma_address_clear = false;
    nx_uart_port_service(&face);
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &tail));
    EXPECT_EQ(2U, tail.length);
    EXPECT_EQ(NX_STREAM_BOUNDARY_IDLE, tail.flags);
    EXPECT_EQ(0x41U, tail.data[0]);
    EXPECT_EQ(0x52U, tail.data[1]);
    EXPECT_EQ(USART_SR_IDLE, USART2->SR);
    EXPECT_EQ(other_lane, DMA2->ISR);

    Signal(DMA_ISR_TCIF3, 0U, 0U);
    nx_uart_port_service(&face);
    nx_stream_block_t full{};
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &full));
    EXPECT_EQ(8U, full.length);
    EXPECT_EQ(0U, DMA2_Channel3->CPAR | DMA2_Channel3->CMAR);
    EXPECT_EQ(other_lane, DMA2->ISR);
    EXPECT_EQ(NX_ERROR_BUSY, nx_uart_port_rx_stop(&face));
    ASSERT_EQ(NX_SUCCESS, nx_stream_release(&stream, &tail));
    ASSERT_EQ(NX_SUCCESS, nx_stream_release(&stream, &full));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_stop(&face));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_rx_dma_close(&owner));
    EXPECT_EQ(7U, dma_irq.priority);
    EXPECT_EQ(11U, uart_irq.priority);
    EXPECT_EQ(0U, RCC->AHBENR & RCC_AHBENR_DMA2EN);
}
#else
TEST_F(F103ReceiveDma, AdmitsOnlyExactWriteableBuffersAndFixedLane) {
    config.channel = DMA1_Channel7;
    EXPECT_EQ(NX_ERROR_INVALID,
              nx_stm32f1_uart_rx_dma_prepare(&owner, &config));
    config.channel = DMA1_Channel6;
    dma_irq.pending = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_uart_rx_dma_prepare(&owner, &config));
    dma_irq.pending = false;
    Prepare();
    region.permissions = NX_DMA_MEMORY_READ;
    EXPECT_EQ(NX_ERROR_PERMISSION, nx_uart_port_rx_start(&face, &stream));
    EXPECT_EQ(0U, stream.outstanding);
    EXPECT_EQ(0U, DMA1_Channel6->CCR);
    EXPECT_EQ(0U, USART2->CR3);
}

TEST_F(F103ReceiveDma, FullCountNeverPublishesWhileChannelOrVectorIsLive) {
    Prepare();
    Start();
    refuse_dma_disable = true;
    Signal(DMA_ISR_TCIF6, 0U, 0U);
    EXPECT_FALSE(dma_irq.enabled);
    EXPECT_FALSE(uart_irq.enabled);
    const unsigned reads = dr_reads;
    nx_uart_port_service(&face);
    nx_stream_block_t block{};
    EXPECT_EQ(NX_ERROR_EMPTY, nx_stream_acquire(&stream, &block));
    EXPECT_EQ(reads, dr_reads);
    EXPECT_EQ(NX_STREAM_SLOT_FILLING, slots[0].state);

    refuse_dma_disable = false;
    RCC->APB1ENR &= ~static_cast<uint32_t>(RCC_APB1ENR_USART2EN);
    nx_uart_port_service(&face);
    EXPECT_EQ(NX_ERROR_EMPTY, nx_stream_acquire(&stream, &block));
    EXPECT_EQ(reads, dr_reads);
    RCC->APB1ENR |= RCC_APB1ENR_USART2EN;
    dma_irq.active = true;
    nx_uart_port_service(&face);
    EXPECT_EQ(NX_ERROR_EMPTY, nx_stream_acquire(&stream, &block));
    dma_irq.active = false;
    nx_uart_port_service(&face);
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &block));
    EXPECT_EQ(4U, block.length);
    EXPECT_EQ(slots[0].data, block.data);
    EXPECT_EQ(sram + 16U, DMA1_Channel6->CMAR);
}

TEST_F(F103ReceiveDma, IdlePublishesOnlyConfirmedBytesAndPreservesOldLoan) {
    Prepare();
    Start();
    slots[0].data[0] = 0x41U;
    slots[0].data[1] = 0x52U;
    Signal(0U, USART_SR_IDLE, 2U);
    nx_uart_port_service(&face);
    nx_stream_block_t first{};
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &first));
    EXPECT_EQ(2U, first.length);
    EXPECT_EQ(NX_STREAM_BOUNDARY_IDLE, first.flags);
    slots[1].data[0] = 0x63U;
    Signal(DMA_ISR_TCIF6, 0U, 0U);
    nx_uart_port_service(&face);
    EXPECT_EQ(0x41U, first.data[0]);
    EXPECT_EQ(0x52U, first.data[1]);
    EXPECT_EQ(0U, DMA1_Channel6->CCR & DMA_CCR_EN);
    EXPECT_EQ(NX_ERROR_BUSY, nx_uart_port_rx_stop(&face));
    nx_stream_block_t second{};
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &second));
    EXPECT_EQ(8U, second.length);
    EXPECT_EQ(0x63U, second.data[0]);
    EXPECT_EQ(NX_SUCCESS, nx_stream_release(&stream, &second));
    EXPECT_EQ(NX_ERROR_BUSY, nx_uart_port_rx_stop(&face));
    EXPECT_EQ(NX_SUCCESS, nx_stream_release(&stream, &first));
    EXPECT_EQ(NX_SUCCESS, nx_uart_port_rx_stop(&face));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_rx_dma_close(&owner));
    EXPECT_EQ(7U, dma_irq.priority);
    EXPECT_EQ(11U, uart_irq.priority);
    EXPECT_EQ(0U, RCC->AHBENR & RCC_AHBENR_DMA1EN);
}

TEST_F(F103ReceiveDma, LateErrorAndUnretiredFlagsBlockPublication) {
    Prepare();
    Start();
    late_uart_error = true;
    refuse_dma_clear = true;
    Signal(DMA_ISR_TCIF6, USART_SR_IDLE, 0U);
    *const_cast<volatile uint32_t*>(&DMA1->ISR) |= DMA_ISR_TCIF7;
    nx_uart_port_service(&face);
    EXPECT_EQ(NX_STREAM_SLOT_FILLING, slots[0].state);
    EXPECT_EQ(0U, stream.losses);
    late_uart_error = false;
    refuse_dma_clear = false;
    nx_uart_port_service(&face);
    nx_stream_block_t block{};
    EXPECT_EQ(NX_ERROR_EMPTY, nx_stream_acquire(&stream, &block));
    EXPECT_EQ(1U, stream.losses);
    EXPECT_NE(0U, DMA1->ISR & DMA_ISR_TCIF7);
    Signal(DMA_ISR_TCIF6, 0U, 0U);
    nx_uart_port_service(&face);
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &block));
    EXPECT_EQ(NX_STREAM_BOUNDARY_LOSS, block.flags);
    EXPECT_EQ(1U, block.lost_blocks);
}

TEST_F(F103ReceiveDma, StopDetachesAnEmptyFillWithoutPublishingAFakeBoundary) {
    Prepare();
    Start();
    EXPECT_EQ(NX_SUCCESS, nx_uart_port_rx_stop(&face));
    EXPECT_EQ(0U, stream.outstanding);
    EXPECT_EQ(0U, DMA1_Channel6->CCR & DMA_CCR_EN);
    EXPECT_EQ(0U, USART2->CR3 & USART_CR3_DMAR);
    EXPECT_FALSE(uart_irq.enabled);
    EXPECT_FALSE(dma_irq.enabled);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_rx_dma_close(&owner));
}

TEST_F(F103ReceiveDma, TargetWithdrawalFailureRetainsPartialBlockAndCount) {
    Prepare();
    Start();
    refuse_dma_address_clear = true;
    Signal(0U, USART_SR_IDLE, 2U);
    nx_uart_port_service(&face);
    nx_stream_block_t block{};
    EXPECT_EQ(NX_ERROR_EMPTY, nx_stream_acquire(&stream, &block));
    EXPECT_EQ(NX_STREAM_SLOT_FILLING, slots[0].state);
    EXPECT_EQ(sram, DMA1_Channel6->CMAR);
    EXPECT_EQ(2U, DMA1_Channel6->CNDTR);
    EXPECT_EQ(NX_ERROR_BUSY, nx_uart_port_rx_stop(&face));

    refuse_dma_address_clear = false;
    nx_uart_port_service(&face);
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &block));
    EXPECT_EQ(2U, block.length);
    EXPECT_EQ(NX_STREAM_BOUNDARY_IDLE, block.flags);
    EXPECT_EQ(0U, DMA1_Channel6->CMAR | DMA1_Channel6->CPAR);
    ASSERT_EQ(NX_SUCCESS, nx_stream_release(&stream, &block));
    EXPECT_EQ(NX_SUCCESS, nx_uart_port_rx_stop(&face));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_rx_dma_close(&owner));
}
#endif

#if !defined(NEXUS_STM32F1_UART_CIRCULAR_RX)
#if defined(NEXUS_STM32F1_UART_DUPLEX)
namespace {
class F103DuplexDma : public F103ReceiveDma {
  protected:
    nx_stm32f1_uart_duplex_t duplex{};
    nx_stm32f1_uart_duplex_config_t wiring{};
    nx_uart_tx_request_t tx{};
    const nx_uart_port_t port{&nx_stm32f1_uart_duplex_ops, &duplex};

    void Bind() {
        region.permissions |= NX_DMA_MEMORY_READ;
        wiring.tx = {config.uart, dma, tx_lane, tx_vector, &region, 1U};
        wiring.tx.uart.tx_registers = gpio;
        wiring.tx.uart.tx_pin = tx_pin;
        wiring.tx.uart.wire = NX_STM32F1_UART_WIRE_NONE;
        wiring.rx_channel = rx_lane;
        wiring.rx_irq = rx_vector;
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_duplex_prepare(&duplex, &wiring));
        nx_request_initialize(&tx.base);
    }

    void Transmit(const uint8_t* payload = reinterpret_cast<uint8_t*>(sram +
                                                                      64U)) {
        ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&tx, payload, 4U, 1000U));
        ASSERT_EQ(NX_SUCCESS, nx_uart_port_submit(&port, &tx));
    }

    void TxDmaComplete() {
        tx_lane->CNDTR = 0U;
        *const_cast<volatile uint32_t*>(&dma->ISR) |= tx_complete | tx_global;
        tx_irq.active = true;
        nx_stm32f1_uart_duplex_tx_irq(&duplex);
        tx_irq.active = false;
    }

    void UartInterrupt(uint32_t status) {
        uart->SR |= status;
        uart_irq.active = true;
        nx_stm32f1_uart_duplex_usart_irq(&duplex);
        uart_irq.active = false;
    }
};
} /* namespace */

#if defined(STM32F103xE)
TEST_F(F103DuplexDma, Uart4RxIrqAndTxDmaIrqDrainIndependentlyBeforeWireTc) {
    RCC->AHBENR = RCC_AHBENR_DMA2EN;
    ASSERT_NO_FATAL_FAILURE(Bind());
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_start(&port, &stream));
    ASSERT_NO_FATAL_FAILURE(Transmit());
    EXPECT_TRUE(dma_irq.enabled);
    EXPECT_TRUE(tx_irq.enabled);
    EXPECT_TRUE(uart_irq.enabled);
    EXPECT_EQ(USART_CR3_DMAR | USART_CR3_DMAT,
              UART4->CR3 & (USART_CR3_DMAR | USART_CR3_DMAT));
    EXPECT_EQ(reinterpret_cast<uintptr_t>(&UART4->DR), DMA2_Channel3->CPAR);
    EXPECT_EQ(DMA2_Channel3->CPAR, DMA2_Channel5->CPAR);
    EXPECT_EQ(sram, DMA2_Channel3->CMAR);
    EXPECT_EQ(sram + 64U, DMA2_Channel5->CMAR);
    EXPECT_EQ(0U, DMA1_Channel6->CCR | DMA1_Channel7->CCR);
    EXPECT_EQ(0U, USART2->CR3);

    constexpr uint32_t sibling = DMA_ISR_GIF4 | DMA_ISR_TCIF4;
    auto* const isr = const_cast<volatile uint32_t*>(&DMA2->ISR);
    *isr |= sibling | DMA_ISR_GIF3 | DMA_ISR_TCIF3;
    DMA2_Channel3->CNDTR = 0U;
    dma_irq.active = true;
    nx_stm32f1_uart_duplex_rx_irq(&duplex);
    dma_irq.active = false;
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&tx.base));
    EXPECT_EQ(USART_CR3_DMAT, UART4->CR3 & (USART_CR3_DMAR | USART_CR3_DMAT));
    EXPECT_NE(0U, DMA2_Channel5->CCR & DMA_CCR_EN);
    nx_uart_port_service(&port);

    nx_stream_block_t rx{};
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &rx));
    EXPECT_EQ(4U, rx.length);
    EXPECT_EQ(sibling, DMA2->ISR);
    EXPECT_NE(0U, DMA2_Channel3->CCR & DMA_CCR_EN);
    TxDmaComplete();
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&tx.base));
    EXPECT_NE(0U, DMA2_Channel3->CCR & DMA_CCR_EN);
    EXPECT_EQ(sibling, DMA2->ISR);

    DMA2_Channel3->CNDTR = 6U;
    UartInterrupt(USART_SR_IDLE);
    nx_uart_port_service(&port);
    nx_stream_block_t tail{};
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &tail));
    EXPECT_EQ(2U, tail.length);
    EXPECT_EQ(NX_STREAM_BOUNDARY_IDLE, tail.flags);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&tx.base));
    UartInterrupt(USART_SR_TC);
    nx_uart_port_service(&port);
    nx_result_t result{};
    size_t count{};
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&tx.base, &result, &count));
    EXPECT_EQ(NX_SUCCESS, result);
    EXPECT_EQ(4U, count);
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_uart_duplex_close(&duplex));
    ASSERT_EQ(NX_SUCCESS, nx_stream_release(&stream, &rx));
    ASSERT_EQ(NX_SUCCESS, nx_stream_release(&stream, &tail));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_duplex_close(&duplex));
    EXPECT_EQ(sibling, DMA2->ISR);
    EXPECT_EQ(7U, dma_irq.priority);
    EXPECT_EQ(9U, tx_irq.priority);
    EXPECT_EQ(11U, uart_irq.priority);
    EXPECT_EQ(RCC_AHBENR_DMA2EN, RCC->AHBENR & RCC_AHBENR_DMA2EN);
}
#else
TEST_F(F103DuplexDma,
       IndependentLanesShareOneUartAndWaitForFreshWireCompletion) {
    Bind();
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_start(&port, &stream));
    Transmit();
    EXPECT_EQ(USART_CR3_DMAR | USART_CR3_DMAT,
              USART2->CR3 & (USART_CR3_DMAR | USART_CR3_DMAT));
    EXPECT_EQ(0U, USART2->CR1 & USART_CR1_RXNEIE);
    EXPECT_EQ(4U, DMA1_Channel6->CNDTR);
    EXPECT_EQ(4U, DMA1_Channel7->CNDTR);
    TxDmaComplete();
    nx_uart_port_service(&port);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&tx.base));
    EXPECT_NE(0U, DMA1_Channel6->CCR & DMA_CCR_EN);

    DMA1_Channel6->CNDTR = 2U;
    UartInterrupt(USART_SR_IDLE);
    EXPECT_EQ(0U, dr_reads);
    EXPECT_TRUE(uart_irq.enabled);
    nx_uart_port_service(&port);
    nx_stream_block_t rx{};
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &rx));
    EXPECT_EQ(2U, rx.length);
    EXPECT_EQ(NX_STREAM_BOUNDARY_IDLE, rx.flags);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&tx.base));

    UartInterrupt(USART_SR_TC);
    nx_uart_port_service(&port);
    nx_result_t result{};
    size_t count{};
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&tx.base, &result, &count));
    EXPECT_EQ(NX_SUCCESS, result);
    EXPECT_EQ(4U, count);
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_uart_duplex_close(&duplex));
    ASSERT_EQ(NX_SUCCESS, nx_stream_release(&stream, &rx));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_duplex_close(&duplex));
    EXPECT_EQ(7U, dma_irq.priority);
    EXPECT_EQ(9U, tx_irq.priority);
    EXPECT_EQ(11U, uart_irq.priority);
}
TEST_F(F103DuplexDma, TxCancellationDoesNotWithdrawReceiveLane) {
    Bind();
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_start(&port, &stream));
    Transmit();
    DMA1_Channel7->CNDTR = 2U;
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_cancel(&port, &tx));
    EXPECT_NE(0U, USART2->CR3 & USART_CR3_DMAR);
    EXPECT_EQ(0U, USART2->CR3 & USART_CR3_DMAT);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&tx.base));
    EXPECT_EQ(4U, DMA1_Channel6->CNDTR);
    EXPECT_TRUE(uart_irq.enabled);
    UartInterrupt(USART_SR_TC);
    nx_uart_port_service(&port);
    nx_result_t result{};
    size_t size{};
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&tx.base, &result, &size));
    EXPECT_EQ(NX_ERROR_CANCELLED, result);
    EXPECT_EQ(0U, size);
    EXPECT_NE(0U, DMA1_Channel6->CCR & DMA_CCR_EN);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_duplex_close(&duplex));
}

TEST_F(F103DuplexDma, ReceiveFaultAndStopKeepTheTransmitVectorAndLoan) {
    Bind();
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_start(&port, &stream));
    Transmit();
    *const_cast<volatile uint32_t*>(&DMA1->ISR) |= DMA_ISR_TEIF6;
    nx_stm32f1_uart_duplex_rx_irq(&duplex);
    EXPECT_TRUE(uart_irq.enabled);
    nx_uart_port_service(&port);
    EXPECT_EQ(1U, stream.losses);
    EXPECT_NE(0U, USART2->CR3 & USART_CR3_DMAT);
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&tx.base));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_stop(&port));
    EXPECT_TRUE(uart_irq.enabled);
    EXPECT_NE(0U, DMA1_Channel7->CCR & DMA_CCR_EN);
    TxDmaComplete();
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&tx.base));
    UartInterrupt(USART_SR_TC);
    nx_uart_port_service(&port);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&tx.base));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_duplex_close(&duplex));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_duplex_prepare(&duplex, &wiring));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_duplex_close(&duplex));
}

TEST_F(F103DuplexDma, BothAdmissionOrdersExcludeTheCompleteReceivePool) {
    Bind();
    Transmit(slots[1].data);
    EXPECT_EQ(NX_ERROR_INVALID, nx_uart_port_rx_start(&port, &stream));
    EXPECT_EQ(0U, DMA1_Channel6->CMAR);
    TxDmaComplete();
    UartInterrupt(USART_SR_TC);
    nx_uart_port_service(&port);
    ASSERT_EQ(NX_REQUEST_SETTLED, nx_request_state(&tx.base));

    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_start(&port, &stream));
    ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&tx, slots[1].data, 4U, 1000U));
    EXPECT_EQ(NX_ERROR_INVALID, nx_uart_port_submit(&port, &tx));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&tx.base));
    EXPECT_EQ(0U, USART2->CR3 & USART_CR3_DMAT);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_duplex_close(&duplex));
}
TEST_F(F103DuplexDma, StuckReceiverIrqQuarantinesSharedVectorUntilClose) {
    Bind();
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_start(&port, &stream));
    Transmit();
    refuse_idle_irq_disable = true;
    UartInterrupt(USART_SR_IDLE);
    EXPECT_FALSE(uart_irq.enabled);
    EXPECT_NE(0U, USART2->CR3 & USART_CR3_DMAT);
    EXPECT_EQ(NX_STREAM_SLOT_FILLING, slots[0].state);
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_uart_duplex_close(&duplex));

    refuse_idle_irq_disable = false;
    USART2->SR |= USART_SR_TC;
    nx_uart_port_service(&port);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&tx.base));
    EXPECT_EQ(0U, stream.outstanding);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_duplex_close(&duplex));
    EXPECT_EQ(11U, uart_irq.priority);
}
TEST_F(F103DuplexDma, ClosingGuardRejectsBeforeEitherDirectionBorrows) {
    Bind();
    const auto* payload = reinterpret_cast<const uint8_t*>(sram + 64U);
    ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&tx, payload, 4U, 1000U));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_duplex_validate(&duplex, &tx));
    /* Simulate the RX ISR shutting the shared vector after TX preflight. */
    duplex.rx.closing = true;
    uart_irq.enabled = false;
    EXPECT_EQ(NX_ERROR_STATE, nx_stm32f1_uart_tx_engine_commit(
                                  &duplex.tx, &tx, false, &duplex.rx.closing));
    EXPECT_EQ(NX_REQUEST_READY, nx_request_state(&tx.base));
    EXPECT_EQ(0U, DMA1_Channel7->CMAR);
    /* A masked shared vector also cannot admit a new receive pool. */
    duplex.rx.closing = false;
    EXPECT_EQ(NX_ERROR_STATE, nx_uart_port_rx_start(&port, &stream));
    EXPECT_EQ(0U, stream.outstanding);
    EXPECT_EQ(0U, DMA1_Channel6->CMAR);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_duplex_close(&duplex));
}
TEST_F(F103DuplexDma, PeerClosurePreventsReservingTheNextReceiveSlot) {
    Bind();
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_rx_start(&port, &stream));
    DMA1_Channel6->CNDTR = 0U;
    *const_cast<volatile uint32_t*>(&DMA1->ISR) |= DMA_ISR_TCIF6;
    nx_stm32f1_uart_duplex_rx_irq(&duplex);
    duplex.tx.closing = true;
    nx_stm32f1_uart_rx_engine_service(&duplex.rx, true, &duplex.tx.closing);
    nx_stream_block_t rx{};
    ASSERT_EQ(NX_SUCCESS, nx_stream_acquire(&stream, &rx));
    EXPECT_EQ(4U, rx.length);
    EXPECT_EQ(NX_STREAM_SLOT_FREE, slots[1].state);
    EXPECT_EQ(0U, DMA1_Channel6->CMAR);
    EXPECT_EQ(NX_SUCCESS, nx_stream_release(&stream, &rx));
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_duplex_close(&duplex));
}
#endif
#endif
#endif
