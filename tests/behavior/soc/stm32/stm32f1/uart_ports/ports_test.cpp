/**
 * \file            ports_test.cpp
 * \brief           Independent F103 USART1/2/3 and UART4/5 IRQ ownership
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/uart/instance.h"
#include "model.h"
#include "system/platform.h"
#include <gtest/gtest.h>
#include <sys/mman.h>

namespace {
constexpr uintptr_t mmio = 0x40000000U;
constexpr size_t length = 0x24000U;
bool irq_enabled[5];
bool irq_pending[5];
bool irq_active[5];
uint32_t irq_priority[5];
bool block_pd2_restore;
USART_TypeDef* status_observed;
nx_time_us_t now;

size_t irq_slot(IRQn_Type irq) {
    if (irq == UART4_IRQn)
        return 3U;
    if (irq == UART5_IRQn)
        return 4U;
    EXPECT_GE(irq, USART1_IRQn);
    EXPECT_LE(irq, USART3_IRQn);
    return static_cast<size_t>(irq - USART1_IRQn);
}

class F103UartPorts : public testing::Test {
  protected:
    void* region = MAP_FAILED;
    nx_stm32f1_uart_t first{};
    nx_stm32f1_uart_t second{};
    nx_stm32f1_uart_t third{};
    const nx_uart_port_t link1{&nx_stm32f1_uart_ops, &first};
    const nx_uart_port_t link2{&nx_stm32f1_uart_ops, &second};
    nx_stm32f1_uart_config_t config1{};
    nx_stm32f1_uart_config_t config2{};
    nx_stm32f1_uart_config_t config3{};
    uint8_t data1[2]{};
    nx_uart_rx_event_t data2[2]{};
    uint8_t data3[2]{};

    void SetUp() override {
        auto* address = reinterpret_cast<void*>(mmio);
        region = mmap(address, length, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
        ASSERT_EQ(address, region);
        for (size_t i = 0U; i < 5U; ++i) {
            irq_enabled[i] = irq_pending[i] = irq_active[i] = false;
            irq_priority[i] = static_cast<uint32_t>(13U + i);
        }
        irq_priority[3] = 9U;
        irq_priority[4] = 10U;
        block_pd2_restore = false;
        now = 10U;
        GPIOA->CRL = 0x44444444U;
        GPIOA->CRH = 0xBBBBBBBBU;
        USART1->SR = USART2->SR = USART3->SR = USART_SR_TXE | USART_SR_TC;
        config1.registers = USART1;
        config1.tx_registers = config1.rx_registers = GPIOA;
        config1.tx_pin = 9U;
        config1.rx_pin = 10U;
        config1.irq = USART1_IRQn;
        config1.clock_hz = 8000000U;
        config1.baud = 115200U;
        config1.rx_storage = data1;
        config1.rx_capacity = 2U;
        config1.profile = NX_UART_RX_BYTES;
        config1.wire = NX_STM32F1_UART_WIRE_NONE;
        config1.priority = 5U;
        config2 = config1;
        config2.registers = USART2;
        config2.tx_pin = 2U;
        config2.rx_pin = 3U;
        config2.irq = USART2_IRQn;
        config2.baud = 57600U;
        config2.rx_storage = data2;
        config2.profile = NX_UART_RX_EVENTS;
        config2.wire = NX_UART_WIRE_ASYNCHRONOUS;
        config2.priority = 6U;
        config3 = config1;
        config3.registers = USART3;
        config3.tx_registers = config3.rx_registers = GPIOB;
        config3.tx_pin = 10U;
        config3.rx_pin = 11U;
        config3.irq = USART3_IRQn;
        config3.rx_storage = data3;
        config3.priority = 7U;
    }

    void TearDown() override {
        if (region != MAP_FAILED) {
            EXPECT_EQ(0, munmap(region, length));
        }
    }

    static void Irq(nx_stm32f1_uart_t& state, USART_TypeDef* registers,
                    uint32_t status, uint8_t value = 0U) {
        registers->SR = status;
        if ((status & USART_SR_RXNE) != 0U)
            registers->DR = value;
        status_observed = nullptr;
        const size_t irq = irq_slot(state.config->irq);
        irq_active[irq] = true;
        nx_stm32f1_uart_irq(&state);
        irq_active[irq] = false;
    }
};

TEST_F(F103UartPorts, MixedWireImageKeepsUsart1PlainAndBothLoansIndependent) {
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&first, &config1));
    EXPECT_EQ(0x44444444U, GPIOA->CRL);
    EXPECT_EQ(0xBBBBB4ABU, GPIOA->CRH);
    EXPECT_EQ(0U, RCC->APB1ENR);
    EXPECT_EQ(RCC_APB2ENR_IOPAEN | RCC_APB2ENR_USART1EN, RCC->APB2ENR);
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&second, &config2));
    EXPECT_EQ(USART_CR3_EIE, USART1->CR3);
    EXPECT_EQ(USART_CR3_EIE | USART_CR3_RTSE | USART_CR3_CTSE, USART2->CR3);
    EXPECT_EQ(RCC_APB1ENR_USART2EN, RCC->APB1ENR);
    EXPECT_EQ(69U, USART1->BRR);
    EXPECT_EQ(139U, USART2->BRR);
    ASSERT_TRUE(irq_enabled[0] && irq_enabled[1]);
    EXPECT_EQ(5U, irq_priority[0]);
    EXPECT_EQ(6U, irq_priority[1]);

    const uint8_t a = 0x21U, b = 0x32U;
    nx_uart_tx_request_t send1{}, send2{};
    nx_request_initialize(&send1.base);
    nx_request_initialize(&send2.base);
    ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&send1, &a, 1U, 10000U));
    ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&send2, &b, 1U, 10000U));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_submit(&link1, &send1));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_submit(&link2, &send2));
    Irq(second, USART2, USART_SR_TXE | USART_SR_RXNE | USART_SR_TC, 0x62U);
    EXPECT_EQ(0U, USART1->DR);
    EXPECT_EQ(b, USART2->DR);
    Irq(first, USART1, USART_SR_TXE | USART_SR_RXNE | USART_SR_TC, 0x51U);
    EXPECT_EQ(a, USART1->DR);
    Irq(first, USART1, USART_SR_TC);
    nx_uart_port_service(&link1);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&send1.base));
    EXPECT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&send2.base));
    size_t count = 0U;
    uint8_t received{};
    nx_uart_rx_event_t event{};
    ASSERT_EQ(NX_SUCCESS,
              nx_uart_port_read_bytes(&link1, &received, 1U, &count));
    EXPECT_EQ(0x51U, received);
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_read_events(&link2, &event, 1U, &count));
    EXPECT_EQ(0x62U, event.byte);
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_stop(&link1));
    EXPECT_FALSE(irq_enabled[0]);
    EXPECT_TRUE(irq_enabled[1]);
    EXPECT_NE(0U, RCC->APB2ENR & RCC_APB2ENR_IOPAEN);

    Irq(second, USART2, USART_SR_TC);
    nx_uart_port_service(&link2);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&send2.base));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_close(&second));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_close(&first));
    EXPECT_EQ(0x44444444U, GPIOA->CRL);
    EXPECT_EQ(0xBBBBBBBBU, GPIOA->CRH);
    EXPECT_EQ(0U, RCC->APB1ENR | RCC->APB2ENR);
    EXPECT_EQ(13U, irq_priority[0]);
    EXPECT_EQ(14U, irq_priority[1]);
}

TEST_F(F103UartPorts, Usart1ChecksItsOwnRemapAndControllerVector) {
    AFIO->MAPR = AFIO_MAPR_USART2_REMAP;
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&first, &config1));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_close(&first));
    EXPECT_EQ(AFIO_MAPR_USART2_REMAP, AFIO->MAPR);
    AFIO->MAPR |= AFIO_MAPR_USART1_REMAP;
    ASSERT_EQ(NX_ERROR_BUSY, nx_stm32f1_uart_prepare(&first, &config1));
    EXPECT_EQ(0U, RCC->APB1ENR | RCC->APB2ENR);
    AFIO->MAPR &= ~static_cast<uint32_t>(AFIO_MAPR_USART1_REMAP);
    irq_pending[0] = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_uart_prepare(&first, &config1));
    EXPECT_TRUE(irq_pending[0]);
    EXPECT_EQ(0xBBBBBBBBU, GPIOA->CRH);
}
TEST_F(F103UartPorts, Usart3OwnsOnlyItsDefaultGatesPadsAndVector) {
    const uint32_t original = 0x4b4b4b4bU;
    GPIOB->CRH = original;
    AFIO->MAPR = AFIO_MAPR_USART3_REMAP_0;
    ASSERT_EQ(NX_ERROR_BUSY, nx_stm32f1_uart_prepare(&third, &config3));
    EXPECT_EQ(0U, RCC->APB1ENR | RCC->APB2ENR);
    EXPECT_EQ(original, GPIOB->CRH);
    AFIO->MAPR = 0U;
    config3.irq = USART2_IRQn;
    EXPECT_EQ(NX_ERROR_INVALID, nx_stm32f1_uart_prepare(&third, &config3));
    config3.irq = USART3_IRQn;

    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&first, &config1));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&second, &config2));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&third, &config3));
    EXPECT_EQ(RCC_APB1ENR_USART2EN | RCC_APB1ENR_USART3EN, RCC->APB1ENR);
    EXPECT_EQ(69U, USART3->BRR);
    EXPECT_NE(original, GPIOB->CRH);
    EXPECT_EQ(7U, irq_priority[2]);
    Irq(third, USART3, USART_SR_RXNE | USART_SR_TC, 0x74U);
    const nx_uart_port_t link3{&nx_stm32f1_uart_ops, &third};
    size_t count = 0U;
    uint8_t value{};
    EXPECT_EQ(NX_SUCCESS, nx_uart_port_read_bytes(&link3, &value, 1U, &count));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(0x74U, value);

    const uint8_t tx = 0x82U;
    nx_uart_tx_request_t send{};
    nx_request_initialize(&send.base);
    ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&send, &tx, 1U, 10000U));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_submit(&link3, &send));
    Irq(third, USART3, USART_SR_TXE | USART_SR_TC);
    EXPECT_EQ(tx, USART3->DR);
    EXPECT_EQ(0U, USART1->DR | USART2->DR);
    Irq(third, USART3, USART_SR_TC);
    nx_uart_port_service(&link3);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&send.base));

    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_close(&third));
    EXPECT_FALSE(irq_enabled[2]);
    EXPECT_TRUE(irq_enabled[0] && irq_enabled[1]);
    EXPECT_EQ(15U, irq_priority[2]);
    EXPECT_EQ(original, GPIOB->CRH);
    EXPECT_EQ(RCC_APB1ENR_USART2EN, RCC->APB1ENR);
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_close(&second));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_close(&first));
    EXPECT_EQ(0U, RCC->APB1ENR | RCC->APB2ENR);
}
TEST_F(F103UartPorts, Uart4OwnsPc10Pc11WithoutAfioOrUsart2Interference) {
    nx_stm32f1_uart_t fourth{};
    uint8_t receive[2]{};
    auto config4 = config3;
    config4.registers = UART4;
    config4.tx_registers = config4.rx_registers = GPIOC;
    config4.irq = UART4_IRQn;
    config4.rx_storage = receive;
    config4.baud = 57600U;
    const nx_uart_port_t link4{&nx_stm32f1_uart_ops, &fourth};
    const uint32_t pads = 0x44444444U;
    GPIOC->CRL = GPIOC->CRH = pads;
    UART4->SR = USART_SR_TXE | USART_SR_TC;
    const uint32_t map = AFIO_MAPR_USART3_REMAP_0;
    AFIO->MAPR = map;

    config4.rx_pin = 12U;
    EXPECT_EQ(NX_ERROR_INVALID, nx_stm32f1_uart_admit(&fourth, &config4));
    config4.rx_pin = 11U;
    irq_pending[3] = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_uart_prepare(&fourth, &config4));
    irq_pending[3] = false;
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&second, &config2));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&fourth, &config4));
    EXPECT_EQ(0U, RCC->APB2ENR & RCC_APB2ENR_AFIOEN);
    EXPECT_EQ(map, AFIO->MAPR);
    EXPECT_EQ(pads, GPIOC->CRL);
    EXPECT_EQ(0x44444a44U, GPIOC->CRH);
    EXPECT_TRUE(irq_enabled[3]);
    EXPECT_EQ(config4.priority, irq_priority[3]);
    EXPECT_EQ(139U, UART4->BRR);
    EXPECT_EQ(RCC_APB1ENR_UART4EN | RCC_APB1ENR_USART2EN, RCC->APB1ENR);

    Irq(fourth, UART4, USART_SR_RXNE | USART_SR_TC, 0x57U);
    size_t received = 0U;
    uint8_t value = 0U;
    ASSERT_EQ(NX_SUCCESS,
              nx_uart_port_read_bytes(&link4, &value, 1U, &received));
    EXPECT_EQ(1U, received);
    EXPECT_EQ(0x57U, value);

    const uint8_t tx = 0x84U;
    nx_uart_tx_request_t send{};
    nx_request_initialize(&send.base);
    ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&send, &tx, 1U, 10000U));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_submit(&link4, &send));
    Irq(fourth, UART4, USART_SR_TXE | USART_SR_TC);
    EXPECT_EQ(tx, UART4->DR);
    EXPECT_EQ(0U, USART2->DR);
    Irq(fourth, UART4, USART_SR_TC);
    nx_uart_port_service(&link4);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&send.base));

    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_close(&fourth));
    EXPECT_EQ(pads, GPIOC->CRH);
    EXPECT_EQ(map, AFIO->MAPR);
    EXPECT_TRUE(irq_enabled[1]);
    EXPECT_FALSE(irq_enabled[3]);
    EXPECT_EQ(9U, irq_priority[3]);
    EXPECT_EQ(RCC_APB1ENR_USART2EN, RCC->APB1ENR);
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_close(&second));
}

TEST_F(F103UartPorts, Uart5OwnsTwoBanksAndItsOwnIrq) {
    uint8_t receive[2]{};
    auto config5 = config3;
    config5.registers = UART5;
    config5.tx_registers = GPIOC;
    config5.rx_registers = GPIOD;
    config5.tx_pin = 12U;
    config5.rx_pin = 2U;
    config5.irq = UART5_IRQn;
    config5.rx_storage = receive;
    config5.baud = 57600U;
    UART5->SR = USART_SR_TXE | USART_SR_TC;
    GPIOC->CRH = 0x44444444U;
    GPIOC->ODR = 1U << 11U;
    GPIOD->CRL = 0xBBBBBBBBU;
    GPIOD->ODR = 3U;
    nx_stm32f1_uart5_t fifth{};
    EXPECT_EQ(NX_ERROR_INVALID, nx_stm32f1_uart_prepare(&fifth.uart, &config5));
    irq_pending[4] = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_stm32f1_uart5_prepare(&fifth, &config5));
    irq_pending[4] = false;
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&second, &config2));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart5_prepare(&fifth, &config5));
    EXPECT_EQ(RCC_APB1ENR_UART5EN | RCC_APB1ENR_USART2EN, RCC->APB1ENR);
    EXPECT_EQ(RCC_APB2ENR_IOPAEN | RCC_APB2ENR_IOPCEN | RCC_APB2ENR_IOPDEN,
              RCC->APB2ENR);
    EXPECT_EQ(0x444A4444U, GPIOC->CRH);
    EXPECT_EQ(0xBBBBB4BBU, GPIOD->CRL);
    EXPECT_EQ((1U << 12U) | (1U << 11U), GPIOC->ODR);
    EXPECT_EQ(139U, UART5->BRR);
    EXPECT_TRUE(irq_enabled[4]);
    EXPECT_EQ(config5.priority, irq_priority[4]);

    const nx_uart_port_t fifth_link{&nx_stm32f1_uart_ops, &fifth};
    Irq(fifth.uart, UART5, USART_SR_RXNE | USART_SR_TC, 0x58U);
    size_t received = 0U;
    uint8_t value = 0U;
    ASSERT_EQ(NX_SUCCESS,
              nx_uart_port_read_bytes(&fifth_link, &value, 1U, &received));
    EXPECT_EQ(1U, received);
    EXPECT_EQ(0x58U, value);
    EXPECT_EQ(NX_ERROR_INVALID,
              nx_uart_port_read_bytes(
                  &fifth_link, reinterpret_cast<uint8_t*>(&fifth.rx_pads), 1U,
                  &received));

    const uint8_t tx = 0x85U;
    nx_uart_tx_request_t send{};
    nx_request_initialize(&send.base);
    ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&send, &tx, 1U, 10000U));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_submit(&fifth_link, &send));
    Irq(fifth.uart, UART5, USART_SR_TXE | USART_SR_TC);
    EXPECT_EQ(tx, UART5->DR);
    EXPECT_EQ(0U, USART2->DR);
    Irq(fifth.uart, UART5, USART_SR_TC);
    nx_uart_port_service(&fifth_link);
    EXPECT_EQ(NX_REQUEST_SETTLED, nx_request_state(&send.base));

    block_pd2_restore = true;
    EXPECT_EQ(NX_ERROR_IO, nx_stm32f1_uart5_close(&fifth));
    EXPECT_EQ(0x444A4444U, GPIOC->CRH);
    EXPECT_EQ(0xBBBBB4BBU, GPIOD->CRL);
    EXPECT_NE(0U, RCC->APB1ENR & RCC_APB1ENR_UART5EN);
    EXPECT_FALSE(irq_enabled[4]);
    EXPECT_TRUE(irq_enabled[1]);
    block_pd2_restore = false;
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart5_close(&fifth));
    EXPECT_EQ(0x44444444U, GPIOC->CRH);
    EXPECT_EQ(0xBBBBBBBBU, GPIOD->CRL);
    EXPECT_EQ(1U << 11U, GPIOC->ODR);
    EXPECT_EQ(3U, GPIOD->ODR);
    EXPECT_EQ(RCC_APB1ENR_USART2EN, RCC->APB1ENR);
    EXPECT_EQ(10U, irq_priority[4]);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_close(&second));
}
TEST_F(F103UartPorts, Uart5SevenEvenTwoKeepsUsart2ReceiveIndependent) {
    nx_stm32f1_uart5_t fifth{};
    nx_uart_rx_event_t receive[2]{};
    auto selected = config3;
    selected.registers = UART5;
    selected.tx_registers = GPIOC;
    selected.rx_registers = GPIOD;
    selected.tx_pin = 12U;
    selected.rx_pin = 2U;
    selected.irq = UART5_IRQn;
    selected.baud = 57600U;
    selected.profile = NX_UART_RX_EVENTS;
    selected.rx_storage = receive;
    selected.frame = NX_STM32F1_UART_FRAME(7U, NX_STM32F1_UART_PARITY, 2U);
    const nx_uart_port_t link5{&nx_stm32f1_uart_ops, &fifth};
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&second, &config2));
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart5_prepare(&fifth, &selected));
    EXPECT_EQ(USART_CR1_PCE, UART5->CR1 & (USART_CR1_M | USART_CR1_PCE |
                                           USART_CR1_PS | USART_CR1_PEIE));
    EXPECT_EQ(USART_CR2_STOP_1, UART5->CR2 & USART_CR2_STOP);
    EXPECT_EQ(0U, USART2->CR1 & (USART_CR1_M | USART_CR1_PCE));
    EXPECT_EQ(0U, USART2->CR2 & USART_CR2_STOP);
    UART5->DR = 0xb6U;
    UART5->SR = USART_SR_RXNE | USART_SR_PE;
    irq_active[4] = true;
    nx_stm32f1_uart_parity_irq(&fifth.uart);
    irq_active[4] = false;
    Irq(second, USART2, USART_SR_RXNE, 0xb6U);

    nx_uart_rx_event_t event{};
    size_t count = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_read_events(&link5, &event, 1U, &count));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(0x36U, event.byte);
    EXPECT_EQ(NX_UART_EVENT_PARITY, event.flags);
    ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart5_close(&fifth));
    EXPECT_FALSE(irq_enabled[4]);
    EXPECT_TRUE(irq_enabled[1]);
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_read_events(&link2, &event, 1U, &count));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(0xb6U, event.byte);
    EXPECT_EQ(0U, event.flags);
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_close(&second));
}

class F103Uart4Parity : public F103UartPorts {
  protected:
    nx_stm32f1_uart_t uart4{};
    nx_stm32f1_uart_config_t config4{};
    nx_uart_rx_event_t storage[2]{};
    const nx_uart_port_t port{&nx_stm32f1_uart_ops, &uart4};

    void SetUp() override {
        ASSERT_NO_FATAL_FAILURE(F103UartPorts::SetUp());
        config4 = config3;
        config4.registers = UART4;
        config4.tx_registers = config4.rx_registers = GPIOC;
        config4.irq = UART4_IRQn;
        config4.baud = 57600U;
        config4.rx_storage = storage;
        config4.profile = NX_UART_RX_EVENTS;
        config4.frame = NX_STM32F1_UART_FRAME(7U, NX_STM32F1_UART_PARITY, 2U);
        GPIOC->CRH = 0x44444444U;
        UART4->SR = USART_SR_TXE | USART_SR_TC;
        ASSERT_EQ(NX_SUCCESS, nx_stm32f1_uart_prepare(&uart4, &config4));
    }

    void ServiceIrq() {
        status_observed = nullptr;
        irq_active[3] = true;
        nx_stm32f1_uart_parity_irq(&uart4);
        irq_active[3] = false;
    }

    void Rx(uint32_t flags, uint8_t value) {
        UART4->DR = value;
        UART4->SR = USART_SR_RXNE | flags;
        ServiceIrq();
    }
};

TEST_F(F103Uart4Parity, ReportsSevenBitPayloadAndPreservesOverrunOrder) {
    EXPECT_EQ(USART_CR1_PCE,
              UART4->CR1 & (USART_CR1_M | USART_CR1_PCE | USART_CR1_PS));
    EXPECT_EQ(USART_CR2_STOP_1, UART4->CR2 & USART_CR2_STOP);
    EXPECT_EQ(139U, UART4->BRR);
    EXPECT_TRUE(irq_enabled[3]);
    Rx(0U, 0xd1U);
    Rx(USART_SR_PE | USART_SR_ORE, 0xb6U);
    Rx(0U, 0x42U);
    nx_uart_rx_event_t events[3]{};
    size_t count = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_read_events(&port, events, 3U, &count));
    ASSERT_EQ(3U, count);
    EXPECT_EQ(0x51U, events[0].byte);
    EXPECT_EQ(0U, events[0].flags);
    EXPECT_EQ(0x36U, events[1].byte);
    EXPECT_EQ(NX_UART_EVENT_PARITY | NX_UART_EVENT_OVERRUN, events[1].flags);
    EXPECT_EQ(NX_UART_EVENT_LOSS | NX_UART_EVENT_NO_BYTE, events[2].flags);
    EXPECT_EQ(0U, UART4->SR & (USART_SR_RXNE | USART_SR_PE | USART_SR_ORE));
}

TEST_F(F103Uart4Parity, RetainsTheTxLoanAndPadsThroughWithdrawal) {
    const uint8_t byte = 0x55U;
    nx_uart_tx_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&request, &byte, 1U, 10000U));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_submit(&port, &request));
    UART4->SR = USART_SR_TXE | USART_SR_TC;
    ServiceIrq();
    EXPECT_EQ(byte, UART4->DR);
    EXPECT_EQ(NX_ERROR_BUSY, nx_uart_port_stop(&port));
    nx_uart_port_service(&port);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    EXPECT_EQ(RCC_APB1ENR_UART4EN, RCC->APB1ENR);

    UART4->SR = USART_SR_TC;
    ServiceIrq();
    nx_uart_port_service(&port);
    nx_result_t result{};
    size_t transferred = 0U;
    ASSERT_EQ(NX_SUCCESS,
              nx_request_result(&request.base, &result, &transferred));
    EXPECT_EQ(NX_ERROR_CANCELLED, result);
    EXPECT_EQ(1U, transferred);

    irq_active[3] = irq_pending[3] = true;
    EXPECT_EQ(NX_ERROR_IO, nx_stm32f1_uart_close(&uart4));
    EXPECT_NE(0x44444444U, GPIOC->CRH);
    EXPECT_EQ(RCC_APB1ENR_UART4EN, RCC->APB1ENR);
    irq_active[3] = false;
    EXPECT_EQ(NX_SUCCESS, nx_stm32f1_uart_close(&uart4));
    EXPECT_EQ(0x44444444U, GPIOC->CRH);
    EXPECT_EQ(0U, RCC->APB1ENR & RCC_APB1ENR_UART4EN);
    EXPECT_EQ(0U, UART4->CR1 | UART4->CR2 | UART4->CR3 | UART4->BRR);
    EXPECT_EQ(9U, irq_priority[3]);
    EXPECT_FALSE(irq_pending[3]);
}

TEST_F(F103Uart4Parity, DefersEarlyParityUntilACompletedReceive) {
    /* ES0340 2.10.1 sets PE before RXNE. No receive data exist yet. */
    UART4->SR = USART_SR_PE;
    ServiceIrq();
    EXPECT_NE(0U, UART4->SR & USART_SR_PE);
    EXPECT_EQ(0U, UART4->CR1 & USART_CR1_PEIE);
    EXPECT_NE(0U, UART4->CR1 & USART_CR1_RXNEIE);
    nx_uart_rx_event_t event{};
    size_t count = 0U;
    EXPECT_EQ(NX_ERROR_EMPTY,
              nx_uart_port_read_events(&port, &event, 1U, &count));
    EXPECT_EQ(0U, count);

    UART4->DR = 0xb6U;
    UART4->SR |= USART_SR_RXNE;
    ServiceIrq();
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_read_events(&port, &event, 1U, &count));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(0x36U, event.byte);
    EXPECT_EQ(NX_UART_EVENT_PARITY, event.flags);
    EXPECT_EQ(0U, UART4->SR & (USART_SR_RXNE | USART_SR_PE));
    EXPECT_EQ(NX_ERROR_EMPTY,
              nx_uart_port_read_events(&port, &event, 1U, &count));
}

TEST_F(F103Uart4Parity, EarlyParityWithdrawsAQueuedTransmitBeforeItsFirstByte) {
    EXPECT_EQ(USART_CR1_RXNEIE,
              UART4->CR1 & (USART_CR1_RXNEIE | USART_CR1_PEIE));
    const uint8_t outgoing = 0x55U;
    nx_uart_tx_request_t request{};
    nx_request_initialize(&request.base);
    ASSERT_EQ(NX_SUCCESS, nx_uart_tx_prepare(&request, &outgoing, 1U, 10000U));
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_submit(&port, &request));
    ASSERT_EQ(NX_REQUEST_ACTIVE, nx_request_state(&request.base));
    ASSERT_NE(0U, UART4->CR1 & USART_CR1_TXEIE);

    UART4->DR = 0x6bU;
    UART4->SR = USART_SR_PE | USART_SR_TXE | USART_SR_TC;
    ServiceIrq();
    EXPECT_EQ(0x6bU, UART4->DR);
    EXPECT_NE(0U, UART4->SR & USART_SR_PE);
    EXPECT_EQ(NX_REQUEST_DRAINING, nx_request_state(&request.base));
    EXPECT_EQ(0U, UART4->CR1 & (USART_CR1_TXEIE | USART_CR1_TCIE));
    nx_result_t result{};
    size_t transferred = 0U;
    EXPECT_EQ(NX_ERROR_BUSY,
              nx_request_result(&request.base, &result, &transferred));

    UART4->DR = 0xb6U;
    UART4->SR |= USART_SR_RXNE;
    ServiceIrq();
    nx_uart_rx_event_t event{};
    size_t count = 0U;
    ASSERT_EQ(NX_SUCCESS, nx_uart_port_read_events(&port, &event, 1U, &count));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(0x36U, event.byte);
    EXPECT_EQ(NX_UART_EVENT_PARITY, event.flags);

    nx_uart_port_service(&port);
    ASSERT_EQ(NX_SUCCESS,
              nx_request_result(&request.base, &result, &transferred));
    EXPECT_EQ(NX_ERROR_BUSY, result);
    EXPECT_EQ(0U, transferred);
}
} /* namespace */
extern "C" {
bool nx_stm32f1_system_live(void) {
    return true;
}
nx_time_us_t nx_time_now_us(void) {
    return now;
}
uint32_t nx_f1_model_status(USART_TypeDef* registers) {
    status_observed = registers;
    return registers->SR;
}
uint8_t nx_f1_model_receive(USART_TypeDef* registers) {
    EXPECT_EQ(registers, status_observed);
    status_observed = nullptr;
    registers->SR &= ~static_cast<uint32_t>(
        USART_SR_RXNE | USART_SR_PE | USART_SR_FE | USART_SR_NE | USART_SR_ORE);
    return static_cast<uint8_t>(registers->DR);
}
void nx_f1_model_transmit(USART_TypeDef* registers, uint8_t value) {
    EXPECT_EQ(registers, status_observed);
    status_observed = nullptr;
    registers->DR = value;
    registers->SR &= ~static_cast<uint32_t>(USART_SR_TXE | USART_SR_TC);
}
void nx_f1_model_gpio_bsrr(GPIO_TypeDef* registers, uint32_t value) {
    registers->BSRR = value;
    registers->ODR = (registers->ODR & ~(value >> 16U)) | (value & 0xffffU);
}
void nx_f1_model_write(volatile uint32_t* registers, uint32_t value) {
    EXPECT_NE(registers, &AFIO->MAPR);
    if (block_pd2_restore && registers == &GPIOD->CRL &&
        (value & 0xF00U) == 0xB00U) {
        return;
    }
    *registers = value;
}
bool nx_f1_model_irq_enabled(IRQn_Type irq) {
    return irq_enabled[irq_slot(irq)];
}
bool nx_f1_model_irq_pending(IRQn_Type irq) {
    return irq_pending[irq_slot(irq)];
}
bool nx_f1_model_irq_active(IRQn_Type irq) {
    return irq_active[irq_slot(irq)];
}
uint32_t nx_f1_model_irq_priority(IRQn_Type irq) {
    return irq_priority[irq_slot(irq)];
}
void nx_f1_model_irq_set_priority(IRQn_Type irq, uint32_t value) {
    irq_priority[irq_slot(irq)] = value;
}
void nx_f1_model_irq_enable(IRQn_Type irq) {
    irq_enabled[irq_slot(irq)] = true;
}
void nx_f1_model_irq_disable(IRQn_Type irq) {
    irq_enabled[irq_slot(irq)] = false;
}
void nx_f1_model_irq_clear(IRQn_Type irq) {
    irq_pending[irq_slot(irq)] = false;
}
}
