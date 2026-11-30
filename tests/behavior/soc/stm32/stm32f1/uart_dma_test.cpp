/**
 * \file            uart_dma_test.cpp
 * \brief           F103 DMA request borrowing and physical USART drain.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "system/platform.h"
#include "uart_dma.h"
#include <gtest/gtest.h>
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
auto* const lane = DMA2_Channel5;
constexpr auto uart_vector = UART4_IRQn;
constexpr auto dma_vector = DMA2_Channel4_5_IRQn;
constexpr uint32_t global_flag = DMA_ISR_GIF5;
constexpr uint32_t complete_flag = DMA_ISR_TCIF5;
constexpr uint32_t half_flag = DMA_ISR_HTIF5;
constexpr uint32_t error_flag = DMA_ISR_TEIF5;
constexpr uint8_t tx_pin = 10U;
constexpr uint8_t rx_pin = 11U;
#else
auto* const uart = USART2;
auto* const gpio = GPIOA;
auto* const dma = DMA1;
auto* const lane = DMA1_Channel7;
constexpr auto uart_vector = USART2_IRQn;
constexpr auto dma_vector = DMA1_Channel7_IRQn;
constexpr uint32_t global_flag = DMA_ISR_GIF7;
constexpr uint32_t complete_flag = DMA_ISR_TCIF7;
constexpr uint32_t half_flag = DMA_ISR_HTIF7;
constexpr uint32_t error_flag = DMA_ISR_TEIF7;
constexpr uint8_t tx_pin = 2U;
constexpr uint8_t rx_pin = 3U;
#endif
struct Vector {
    bool enabled;
    bool pending;
    unsigned priority;
};
Vector dma_irq;
Vector uart_irq;
bool block_lane_disable;
bool block_tc_disable;
bool late_transfer_error;
nx_time_us_t now;

Vector& vector(IRQn_Type irq) {
    EXPECT_TRUE(irq == dma_vector || irq == uart_vector);
    return irq == dma_vector ? dma_irq : uart_irq;
}

void* map_at(uintptr_t address, size_t bytes) {
    return mmap(reinterpret_cast<void*>(address), bytes, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
}

class F1UartDma : public testing::Test {
  protected:
    void* bus = MAP_FAILED;
    void* ram = MAP_FAILED;
    const nx_dma_memory_region_t region{sram, sram_bytes, NX_DMA_MEMORY_READ};
    nx_stm32f1_uart_dma_t owner{};
    nx_stm32f1_uart_dma_config_t config{};
    const nx_uart_port_t face{&nx_stm32f1_uart_dma_ops, &owner};
    nx_uart_tx_request_t request{};
    uint8_t receive_buffer[4]{};
    const uint8_t* packet{reinterpret_cast<const uint8_t*>(sram)};

    void SetUp() override {
        bus = map_at(mmio, mmio_bytes);
        ASSERT_EQ(bus, reinterpret_cast<void*>(mmio));
        ram = map_at(sram, sram_bytes);
        ASSERT_EQ(ram, reinterpret_cast<void*>(sram));
        dma_irq = {false, false, 7U};
        uart_irq = {false, false, 11U};
        block_lane_disable = block_tc_disable = late_transfer_error = false;
        now = 10U;
        gpio->CRL = gpio->CRH = UINT32_C(0x44444444);
        uart->SR = USART_SR_TC | USART_SR_TXE;
        config.uart = {uart,
                       gpio,
                       gpio,
                       uart_vector,
                       8000000U,
                       115200U,
                       receive_buffer,
                       sizeof(receive_buffer),
                       NX_UART_RX_BYTES,
                       tx_pin,
                       rx_pin,
                       5U,
                       0U,
                       NX_STM32F1_UART_WIRE_NONE,
                       0U};
        config.dma = dma;
        config.channel = lane;
        config.irq = dma_vector;
        config.regions = &region;
        config.region_count = 1U;
        nx_request_initialize(&request.base);
    }

    void TearDown() override {
        if (bus != MAP_FAILED) {
            EXPECT_EQ(munmap(bus, mmio_bytes), 0);
        }
        if (ram != MAP_FAILED) {
            EXPECT_EQ(munmap(ram, sram_bytes), 0);
        }
    }

    void prepare() {
        ASSERT_EQ(nx_stm32f1_uart_dma_prepare(&owner, &config), NX_SUCCESS);
    }

    void submit() {
        ASSERT_EQ(nx_uart_tx_prepare(&request, packet, 4U, 1000U), NX_SUCCESS);
        ASSERT_EQ(nx_uart_port_submit(&face, &request), NX_SUCCESS);
    }

    void signal_dma(uint32_t flags, uint32_t remaining) {
        lane->CNDTR = remaining;
        *const_cast<volatile uint32_t*>(&dma->ISR) |= flags | global_flag;
        nx_stm32f1_uart_dma_irq(&owner);
    }

    void signal_wire() {
        uart->SR |= USART_SR_TC;
        nx_stm32f1_uart_dma_usart_irq(&owner);
    }
};

#if defined(STM32F103xE)
TEST_F(F1UartDma, Uart4RetiresChannel5AndWaitsForItsOwnWireTc) {
    ASSERT_NO_FATAL_FAILURE(prepare());
    EXPECT_EQ(RCC_AHBENR_DMA2EN, RCC->AHBENR);
    EXPECT_EQ(RCC_APB1ENR_UART4EN, RCC->APB1ENR);
    EXPECT_TRUE(dma_irq.enabled);
    EXPECT_TRUE(uart_irq.enabled);
    ASSERT_NO_FATAL_FAILURE(submit());
    EXPECT_EQ(reinterpret_cast<uintptr_t>(&UART4->DR), DMA2_Channel5->CPAR);
    EXPECT_EQ(sram, DMA2_Channel5->CMAR);
    EXPECT_EQ(4U, DMA2_Channel5->CNDTR);
    EXPECT_EQ(0U, DMA1_Channel7->CCR);
    EXPECT_EQ(0U, UART4->SR & USART_SR_TC);

    constexpr uint32_t other_lane = DMA_ISR_GIF4 | DMA_ISR_TCIF4;
    *const_cast<volatile uint32_t*>(&DMA2->ISR) |= other_lane;
    nx_stm32f1_uart_dma_irq(&owner);
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
    signal_dma(DMA_ISR_TCIF5, 0U);
    EXPECT_EQ(other_lane, DMA2->ISR);
    EXPECT_EQ(0U, DMA2_Channel5->CCR & DMA_CCR_EN);
    EXPECT_EQ(0U, UART4->CR3 & USART_CR3_DMAT);

    USART2->SR = USART_SR_TC;
    nx_uart_port_service(&face);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    EXPECT_NE(0U, UART4->CR1 & USART_CR1_TCIE);
    signal_wire();
    nx_uart_port_service(&face);
    nx_result_t result{};
    size_t count{};
    ASSERT_EQ(NX_SUCCESS, nx_request_result(&request.base, &result, &count));
    EXPECT_EQ(NX_SUCCESS, result);
    EXPECT_EQ(4U, count);
    EXPECT_EQ(0U, DMA2_Channel5->CPAR | DMA2_Channel5->CMAR);
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_dma_close(&owner));
    EXPECT_EQ(other_lane, DMA2->ISR);
    EXPECT_EQ(7U, dma_irq.priority);
    EXPECT_EQ(11U, uart_irq.priority);
    EXPECT_EQ(0U, RCC->AHBENR & RCC_AHBENR_DMA2EN);
}

TEST_F(F1UartDma, Uart4RejectsAdjacentLaneAndPendingSharedVector) {
    config.channel = DMA2_Channel4;
    EXPECT_EQ(NX_ERROR_INVALID, nx_stm32f1_uart_dma_admit(&owner, &config));
    config.channel = DMA2_Channel5;
    dma_irq.pending = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_uart_dma_admit(&owner, &config));
    EXPECT_EQ(0U, RCC->AHBENR);
    EXPECT_EQ(0U, RCC->APB1ENR);
    EXPECT_EQ(0U, DMA2_Channel4->CCR | DMA2_Channel5->CCR);

    dma_irq.pending = false;
    RCC->AHBENR = RCC_AHBENR_DMA2EN;
    DMA2_Channel4->CCR = DMA_CCR_TCIE;
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_uart_dma_admit(&owner, &config));
    EXPECT_EQ(DMA_CCR_TCIE, DMA2_Channel4->CCR);
    EXPECT_EQ(0U, DMA2_Channel5->CCR | RCC->APB1ENR);
}
#else
TEST_F(F1UartDma, DmaCompletionAndWireTcAreIndependent) {
    prepare();
    submit();
    EXPECT_EQ(DMA1_Channel7->CPAR,
              static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&USART2->DR)));
    EXPECT_EQ(DMA1_Channel7->CMAR, sram);
    EXPECT_EQ(DMA1_Channel7->CNDTR, 4U);
    EXPECT_NE(DMA1_Channel7->CCR & DMA_CCR_EN, 0U);
    EXPECT_NE(USART2->CR3 & USART_CR3_DMAT, 0U);
    EXPECT_EQ(USART2->SR & USART_SR_TC, 0U);
    signal_dma(DMA_ISR_TCIF7, 0U);
    EXPECT_EQ(DMA1_Channel7->CCR & DMA_CCR_EN, 0U);
    EXPECT_EQ(USART2->CR3 & USART_CR3_DMAT, 0U);
    nx_uart_port_service(&face);
    EXPECT_NE(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    signal_wire();
    now = 2000U;
    nx_uart_port_service(&face);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(request.base.result, NX_SUCCESS);
    EXPECT_EQ(request.base.transferred, 4U);
    ASSERT_EQ(nx_stm32f1_uart_dma_close(&owner), NX_SUCCESS);
    EXPECT_EQ(dma_irq.priority, 7U);
    EXPECT_EQ(RCC->AHBENR & RCC_AHBENR_DMA1EN, 0U);
}

TEST_F(F1UartDma, CancellationKeepsLoanWhileChannelCannotStop) {
    prepare();
    submit();
    DMA1_Channel7->CNDTR = 3U;
    block_lane_disable = true;
    ASSERT_EQ(nx_uart_port_cancel(&face, &request), NX_SUCCESS);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_DRAINING);
    EXPECT_EQ(USART2->CR3 & USART_CR3_DMAT, 0U);
    EXPECT_FALSE(dma_irq.enabled);
    signal_wire();
    now = 2000U;
    nx_uart_port_service(&face);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    block_lane_disable = false;
    nx_uart_port_service(&face);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(request.base.result, NX_ERROR_CANCELLED);
    EXPECT_EQ(request.base.transferred, 0U);
}

TEST_F(F1UartDma, LateTransferErrorSurvivesCompletionAck) {
    prepare();
    submit();
    late_transfer_error = true;
    *const_cast<volatile uint32_t*>(&DMA1->ISR) |= DMA_ISR_TCIF6 | DMA_ISR_GIF6;
    signal_dma(DMA_ISR_TCIF7, 0U);
    signal_wire();
    nx_uart_port_service(&face);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(request.base.result, NX_ERROR_IO);
    EXPECT_EQ(DMA1->ISR & DMA_ISR_TCIF6, DMA_ISR_TCIF6);
}

TEST_F(F1UartDma, FailedTcSourceIsolationMasksIrqAndKeepsTheLoan) {
    prepare();
    submit();
    signal_dma(DMA_ISR_TCIF7, 0U);
    block_tc_disable = true;
    signal_wire();
    EXPECT_FALSE(uart_irq.enabled);
    nx_uart_port_service(&face);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    block_tc_disable = false;
    nx_uart_port_service(&face);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(request.base.result, NX_SUCCESS);
}

TEST_F(F1UartDma, OldUnqualifiedIrqCannotCompleteNextLoan) {
    prepare();
    submit();
    ASSERT_EQ(nx_uart_port_cancel(&face, &request), NX_SUCCESS);
    nx_uart_port_service(&face);
    ASSERT_EQ(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    dma_irq.pending = true;
    *const_cast<volatile uint32_t*>(&DMA1->ISR) |= DMA_ISR_TCIF7 | DMA_ISR_GIF7;
    submit();
    EXPECT_FALSE(dma_irq.pending);
    EXPECT_EQ(DMA1->ISR & DMA_ISR_TCIF7, 0U);
    nx_stm32f1_uart_dma_irq(&owner);
    nx_uart_port_service(&face);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
    signal_dma(DMA_ISR_TCIF7, 0U);
    signal_wire();
    nx_uart_port_service(&face);
    EXPECT_EQ(request.base.result, NX_SUCCESS);
}

TEST_F(F1UartDma, DeadlineRemainsTimeoutWhileWaitingForWireThenQuarantined) {
    prepare();
    submit();
    signal_dma(DMA_ISR_TCIF7, 0U);
    now = 2000U;
    nx_uart_port_service(&face);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_QUARANTINED);
    signal_wire();
    nx_uart_port_service(&face);
    ASSERT_EQ(nx_request_state(&request.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(request.base.result, NX_ERROR_TIMEOUT);
}

TEST_F(F1UartDma, IrqAfterColdCloseIsHarmless) {
    prepare();
    ASSERT_EQ(nx_stm32f1_uart_dma_close(&owner), NX_SUCCESS);
    nx_stm32f1_uart_dma_irq(&owner);
    nx_stm32f1_uart_dma_usart_irq(&owner);
}

TEST_F(F1UartDma, ActiveDmaSharesTheIrqEventRingWithoutAliasingPayload) {
    nx_uart_rx_event_t storage[2]{};
    config.uart.profile = NX_UART_RX_EVENTS;
    config.uart.rx_storage = storage;
    config.uart.rx_capacity = 2U;
    prepare();
    submit();
    USART2->DR = 0x8AU;
    USART2->SR = USART_SR_RXNE | USART_SR_NE;
    nx_stm32f1_uart_dma_usart_irq(&owner);
    nx_uart_rx_event_t event{};
    size_t count = 0U;
    EXPECT_EQ(
        nx_uart_port_read_events(
            &face, reinterpret_cast<nx_uart_rx_event_t*>(sram), 1U, &count),
        NX_ERROR_INVALID);
    EXPECT_EQ(nx_uart_port_read_events(&face, &event, 1U, &count), NX_SUCCESS);
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(event.byte, 0x8AU);
    EXPECT_EQ(event.flags, NX_UART_EVENT_NOISE);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_ACTIVE);
}

TEST_F(F1UartDma, RejectsUnreachablePayloadAndKeepsIrqRx) {
    prepare();
    const uint8_t data = 0x2AU;
    ASSERT_EQ(nx_uart_tx_prepare(&request, &data, 1U, 1000U), NX_SUCCESS);
    EXPECT_EQ(nx_uart_port_submit(&face, &request), NX_ERROR_PERMISSION);
    EXPECT_EQ(nx_request_state(&request.base), NX_REQUEST_READY);
    EXPECT_EQ(DMA1_Channel7->CCR, 0U);
    USART2->DR = data;
    USART2->SR = USART_SR_RXNE;
    nx_stm32f1_uart_dma_usart_irq(&owner);
    uint8_t byte = 0U;
    size_t count = 0U;
    EXPECT_EQ(nx_uart_port_read_bytes(&face, &byte, 1U, &count), NX_SUCCESS);
    EXPECT_EQ(byte, data);
    EXPECT_EQ(count, 1U);
    ASSERT_EQ(nx_uart_port_stop(&face), NX_SUCCESS);
    EXPECT_NE(RCC->AHBENR & RCC_AHBENR_DMA1EN, 0U);
}
#endif
} /* namespace */

extern "C" {
bool nx_stm32f1_system_live(void) {
    return true;
}
nx_time_us_t nx_time_now_us(void) {
    return now;
}
void nx_dma_model_write(volatile uint32_t* reg, uint32_t value) {
    if (reg == &dma->IFCR) {
        constexpr auto events = complete_flag | error_flag | half_flag;
        EXPECT_EQ(value & ~events, 0U);
        auto* const isr = const_cast<volatile uint32_t*>(&dma->ISR);
        *isr &= ~value;
        if ((*isr & events) == 0U) {
            *isr &= ~global_flag;
        }
    }
    if (reg == &lane->CCR && (lane->CCR & DMA_CCR_EN) != 0U &&
        (value & DMA_CCR_EN) == 0U) {
        if (block_lane_disable) {
            return;
        }
        if (late_transfer_error) {
            late_transfer_error = false;
            *const_cast<volatile uint32_t*>(&dma->ISR) |=
                error_flag | global_flag;
        }
    }
    if (reg != &uart->CR1 || !block_tc_disable ||
        (value & USART_CR1_TCIE) != 0U) {
        *reg = value;
    }
}
void nx_dma_model_bsrr(GPIO_TypeDef* reg, uint32_t value) {
    reg->ODR = (reg->ODR & ~(value >> 16U)) | (value & 0xFFFFU);
}
uint8_t nx_dma_model_rx(USART_TypeDef* reg) {
    reg->SR &= ~static_cast<uint32_t>(USART_SR_RXNE | USART_SR_ORE |
                                      USART_SR_NE | USART_SR_FE | USART_SR_PE);
    return static_cast<uint8_t>(reg->DR);
}
void nx_dma_model_tc_clear(USART_TypeDef* reg) {
    reg->SR &= ~static_cast<uint32_t>(USART_SR_TC);
}
bool nx_dma_model_irq_enabled(IRQn_Type irq) {
    return vector(irq).enabled;
}
bool nx_dma_model_irq_pending(IRQn_Type irq) {
    return vector(irq).pending;
}
bool nx_dma_model_irq_active(IRQn_Type irq) {
    (void)irq;
    return false;
}
uint32_t nx_dma_model_irq_priority(IRQn_Type irq) {
    return vector(irq).priority;
}
void nx_dma_model_irq_priority_set(IRQn_Type irq, uint32_t value) {
    vector(irq).priority = value;
}
void nx_dma_model_irq_enable(IRQn_Type irq) {
    vector(irq).enabled = true;
}
void nx_dma_model_irq_disable(IRQn_Type irq) {
    vector(irq).enabled = false;
}
void nx_dma_model_irq_clear(IRQn_Type irq) {
    vector(irq).pending = false;
}
}
