/**
 * \file            uart_test.cpp
 * \brief           F403 USART0 route, RX and TX with the genuine F403 SPL
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
extern "C" {
#include "gd32f403_gpio.h"
#include "gd32f403_rcu.h"
#include "gd_uart.h"
#include "nexus/arch/arch.h"
#include "system.h"
}
#include <array>
#include <gtest/gtest.h>

SCB_Type gd403_scb{};
uint32_t gd403_enabled, gd403_pending, gd403_active, gd403_priority;
namespace {
std::array<uint32_t, 0x30000U / sizeof(uint32_t)> registers;
constexpr uint32_t pad_fields = 0x0ff0U;
constexpr uint32_t uart_gates =
    RCU_APB2EN_AFEN | RCU_APB2EN_PAEN | RCU_APB2EN_USART0EN;
uint32_t mask;
bool ready, deny_baud;
nx_time_us_t now;
class F403Serial : public testing::Test {
  protected:
    nx_gd32_uart_state_t uart{};
    nx_uart_rx_event_t ring[2]{};
    nx_gd32_uart_config_t config{USART0, 115200U, ring, 2U, 5U, 0U};
    nx_uart_port_t port{&nx_gd32_uart_ops, &uart};
    void SetUp() override {
        registers.fill(0U);
        gd403_enabled = gd403_pending = gd403_active = mask = 0U;
        gd403_priority = 7U;
        now = 10U;
        ready = true;
        deny_baud = false;
        RCU_CTL = RCU_CTL_IRC8MEN | RCU_CTL_IRC8MSTB;
        GPIO_CTL1(GPIOA) = 0x44444444U;
        USART_STAT0(USART0) = USART_STAT0_TC | USART_STAT0_TBE;
    }
    void start() {
        ASSERT_EQ(nx_gd403_resources_acquire(), NX_SUCCESS);
        ASSERT_EQ(nx_gd32_uart_prepare(&uart, &config), NX_SUCCESS);
    }
    void irq(uint32_t status) {
        USART_STAT0(USART0) = status;
        nx_gd32_uart_irq(&uart);
    }
};
} /* namespace */

TEST_F(F403Serial, UsesResetRemapAndOriginalClockOwnership) {
    GPIO_CTL1(GPIOA) = 0x77aa7444U;
    RCU_APB2EN = RCU_APB2EN_PAEN;
    ASSERT_EQ(nx_gd403_resources_acquire(), NX_SUCCESS);
    EXPECT_EQ(RCU_APB2EN, uart_gates);
    EXPECT_EQ(GPIO_CTL1(GPIOA), 0x77aa74a4U);
    EXPECT_EQ(nx_gd403_resources_release(), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL1(GPIOA), 0x77aa7444U);
    EXPECT_EQ(RCU_APB2EN, static_cast<uint32_t>(RCU_APB2EN_PAEN));
}

TEST_F(F403Serial, ForeignRemapAndLockedPadsRetainAllIncomingState) {
    AFIO_PCF0 = AFIO_PCF0_USART0_REMAP;
    EXPECT_EQ(nx_gd403_resources_acquire(), NX_ERROR_BUSY);
    EXPECT_EQ(GPIO_CTL1(GPIOA), 0x44444444U);
    EXPECT_EQ(RCU_APB2EN, 0U);
    AFIO_PCF0 = 0U;
    GPIO_LOCK(GPIOA) = GPIO_LOCK_LKK | GPIO_PIN_9;
    EXPECT_EQ(nx_gd403_resources_acquire(), NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB2EN, 0U);
    gd403_pending = 1U;
    GPIO_LOCK(GPIOA) = 0U;
    EXPECT_EQ(nx_gd403_resources_acquire(), NX_ERROR_BUSY);
    EXPECT_EQ(gd403_pending, 1U);
}

TEST_F(F403Serial, RejectsForeignUsartExtensionAndUnsupportedBoardBaud) {
    ASSERT_EQ(nx_gd403_resources_acquire(), NX_SUCCESS);
    USART_CTL3(USART0) = USART_CTL3_RTEN;
    EXPECT_EQ(nx_gd32_uart_prepare(&uart, &config), NX_ERROR_BUSY);
    EXPECT_EQ(USART_CTL3(USART0), static_cast<uint32_t>(USART_CTL3_RTEN));
    EXPECT_EQ(gd403_enabled, 0U);
    config.baud = 1000000U;
    EXPECT_EQ(nx_gd32_uart_admit(&uart, &config), NX_ERROR_INVALID);
    EXPECT_EQ(nx_gd403_resources_release(), NX_SUCCESS);
}

TEST_F(F403Serial, FailedBaudReadbackRetainsReceiptAndClosesAdmission) {
    ASSERT_EQ(nx_gd403_resources_acquire(), NX_SUCCESS);
    deny_baud = true;
    EXPECT_EQ(nx_gd32_uart_prepare(&uart, &config), NX_ERROR_IO);
    EXPECT_EQ(gd403_enabled, 0U);
    EXPECT_EQ(uart.config, &config);
    EXPECT_TRUE(uart.closing);
    deny_baud = false;
    EXPECT_EQ(nx_gd32_uart_close(&uart), NX_SUCCESS);
    EXPECT_EQ(nx_gd403_resources_release(), NX_SUCCESS);
}

TEST_F(F403Serial, DuplexIrqUsesIrc8DivisorAndWaitsForTcBeforeSettlement) {
    ASSERT_NO_FATAL_FAILURE(start());
    EXPECT_EQ(USART_BAUD(USART0), 69U);
    EXPECT_EQ(gd403_priority, 5U);
    EXPECT_EQ(gd403_enabled, 1U);
    const uint8_t bytes[] = {0x3aU, 0xf3U};
    nx_uart_tx_request_t tx{};
    nx_request_initialize(&tx.base);
    ASSERT_EQ(nx_uart_tx_prepare(&tx, bytes, sizeof bytes, 100U), NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&port, &tx), NX_SUCCESS);
    USART_DATA(USART0) = 0x28U;
    irq(USART_STAT0_RBNE | USART_STAT0_NERR | USART_STAT0_TBE);
    EXPECT_EQ(USART_DATA(USART0), bytes[0]);
    nx_uart_rx_event_t sample{};
    size_t count{};
    ASSERT_EQ(nx_uart_port_read_events(&port, &sample, 1U, &count), NX_SUCCESS);
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(sample.byte, 0x28U);
    EXPECT_EQ(sample.flags, static_cast<uint32_t>(NX_UART_EVENT_NOISE));
    irq(USART_STAT0_TBE);
    EXPECT_EQ(USART_DATA(USART0), bytes[1]);
    nx_uart_port_service(&port);
    EXPECT_EQ(nx_request_state(&tx.base), NX_REQUEST_ACTIVE);
    irq(USART_STAT0_TC);
    nx_uart_port_service(&port);
    EXPECT_EQ(nx_request_state(&tx.base), NX_REQUEST_SETTLED);
    ASSERT_EQ(nx_gd32_uart_close(&uart), NX_SUCCESS);
    EXPECT_EQ(gd403_priority, 7U);
    EXPECT_EQ(nx_gd403_resources_release(), NX_SUCCESS);
    EXPECT_EQ(GPIO_CTL1(GPIOA) & pad_fields, 0x440U);
}

TEST_F(F403Serial, ReceiveOverrunAndExpiredTransmitPreserveTheirOrdering) {
    ASSERT_NO_FATAL_FAILURE(start());
    irq(USART_STAT0_ORERR);
    nx_uart_rx_event_t fact{};
    size_t count{};
    ASSERT_EQ(nx_uart_port_read_events(&port, &fact, 1U, &count), NX_SUCCESS);
    EXPECT_EQ(fact.flags, NX_UART_EVENT_OVERRUN | NX_UART_EVENT_NO_BYTE);
    const uint8_t data[] = {0xa5U, 0x5aU};
    nx_uart_tx_request_t tx{};
    nx_request_initialize(&tx.base);
    ASSERT_EQ(nx_uart_tx_prepare(&tx, data, sizeof data, 100U), NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&port, &tx), NX_SUCCESS);
    irq(USART_STAT0_TBE);
    now = 100U;
    nx_uart_port_service(&port);
    EXPECT_EQ(nx_request_state(&tx.base), NX_REQUEST_DRAINING);
    EXPECT_EQ(nx_gd32_uart_close(&uart), NX_ERROR_BUSY);
    irq(USART_STAT0_TBE);
    EXPECT_EQ(USART_DATA(USART0), data[0]);
    irq(USART_STAT0_TC);
    nx_uart_port_service(&port);
    nx_result_t final = NX_SUCCESS;
    ASSERT_EQ(nx_request_result(&tx.base, &final, &count), NX_SUCCESS);
    EXPECT_EQ(final, NX_ERROR_TIMEOUT);
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(nx_gd32_uart_close(&uart), NX_SUCCESS);
    EXPECT_EQ(nx_gd403_resources_release(), NX_SUCCESS);
}
TEST_F(F403Serial, RouteRetainsGatesUntilPeripheralAndNvicStop) {
    ASSERT_NO_FATAL_FAILURE(start());
    EXPECT_EQ(nx_gd403_resources_release(), NX_ERROR_BUSY);
    EXPECT_EQ(RCU_APB2EN, uart_gates);
    ASSERT_EQ(nx_gd32_uart_close(&uart), NX_SUCCESS);
    gd403_active = 1U;
    EXPECT_EQ(nx_gd403_resources_release(), NX_ERROR_BUSY);
    gd403_active = 0U;
    EXPECT_EQ(nx_gd403_resources_release(), NX_SUCCESS);
    EXPECT_EQ(RCU_APB2EN, 0U);
}
extern "C" volatile uint32_t* gd403_model_reg(uint32_t address) {
    return &registers.at((address - 0x40000000U) / sizeof(uint32_t));
}
extern "C" bool nx_gd403_system_ready(void) {
    return ready;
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
    return mask != 0U;
}
extern "C" nx_arch_irq_state_t nx_arch_irq_save(void) {
    const nx_arch_irq_state_t saved{mask};
    mask = 1U;
    return saved;
}
extern "C" void nx_arch_irq_restore(nx_arch_irq_state_t saved) {
    mask = saved.value;
}
extern "C" void nx_arch_dsb(void) {
    if (deny_baud)
        USART_BAUD(USART0) = 0U;
}
extern "C" void nx_arch_isb(void) {
}
