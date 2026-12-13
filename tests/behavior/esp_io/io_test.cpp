/**
 * \file            io_test.cpp
 * \brief           Fault injection at the IDF setup, wire and pin boundaries.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_rom_gpio.h"
#include "hal/uart_ll.h"
#include "nexus/arch/arch.h"
#include "nexus/espressif/io.h"
#include <cstring>
#include <gtest/gtest.h>

uart_dev_t g_uart;
namespace {
struct Model {
    nx_time_us_t now;
    bool isr;
    bool masked;
    bool installed;
    bool fail_set;
    bool fail_config;
    bool fail_reset;
    bool fail_route;
    bool fail_disconnect;
    int old_tx;
    uint32_t rx_route;
    int pin;
    uint32_t level;
    unsigned writes;
    unsigned configured;
};
Model s_model;
} /* namespace */

extern "C" {
bool nx_arch_in_isr(void) {
    return s_model.isr;
}
bool nx_arch_irq_is_masked(void) {
    return s_model.masked;
}
nx_time_us_t nx_time_now_us(void) {
    return s_model.now;
}
int gpio_config(const gpio_config_t* config) {
    EXPECT_NE(config->pin_bit_mask, 0U);
    if (s_model.fail_route)
        return ESP_FAIL;
    return s_model.fail_config;
}
int gpio_set_level(int pin, uint32_t level) {
    ++s_model.writes;
    if (s_model.fail_set) {
        return -1;
    }
    s_model.level = level;
    s_model.pin = pin;
    return ESP_OK;
}
int gpio_get_level(int pin) {
    EXPECT_EQ(pin, s_model.pin);
    return static_cast<int>(s_model.level);
}
int gpio_reset_pin(int) {
    return s_model.fail_reset || s_model.fail_disconnect;
}
bool uart_is_driver_installed(int port) {
    EXPECT_EQ(port, 1);
    return s_model.installed;
}
int uart_param_config(int port, const uart_config_t* config) {
    ++s_model.configured;
    EXPECT_EQ(port, 1);
    EXPECT_EQ(config->data_bits, UART_DATA_8_BITS);
    EXPECT_EQ(config->stop_bits, UART_STOP_BITS_1);
    EXPECT_EQ(config->baud_rate, 115200);
    return s_model.fail_config;
}
int uart_set_pin(int port, int tx, int rx, int rts, int cts) {
    EXPECT_EQ(port, 1);
    EXPECT_EQ(rts, -1);
    EXPECT_EQ(cts, -1);
    if (tx >= 0) {
        if (s_model.old_tx == s_model.pin)
            s_model.level = 0;
        s_model.old_tx = tx;
        s_model.rx_route = static_cast<uint32_t>(rx);
    }
    return tx == -1 ? s_model.fail_disconnect : s_model.fail_route;
}
void esp_rom_gpio_connect_in_signal(uint32_t pin, uint32_t, bool) {
    s_model.rx_route = pin;
}
void esp_rom_gpio_connect_out_signal(uint32_t, uint32_t, bool, bool) {
}
void uart_ll_disable_intr_mask(uart_dev_t*, uint32_t bits) {
    EXPECT_EQ(bits, UART_LL_INTR_MASK);
}
void uart_ll_clr_intsts_mask(uart_dev_t* hw, uint32_t bits) {
    hw->faults &= ~bits;
}
uint32_t uart_ll_get_intraw_mask(uart_dev_t* hw) {
    return hw->faults;
}
uint32_t uart_ll_get_txfifo_len(uart_dev_t* hw) {
    return hw->available;
}
uint32_t uart_ll_get_rxfifo_len(uart_dev_t* hw) {
    return hw->received;
}
bool uart_ll_is_tx_idle(uart_dev_t* hw) {
    return hw->idle;
}
void uart_ll_write_txfifo(uart_dev_t* hw, const uint8_t* bytes,
                          uint32_t length) {
    ASSERT_LE(length, hw->available);
    ASSERT_LE(hw->sent + length, sizeof(hw->data));
    std::memcpy(hw->data + hw->sent, bytes, length);
    hw->sent += length;
    hw->available -= length;
    hw->idle = false;
}
void uart_ll_read_rxfifo(uart_dev_t* hw, uint8_t* bytes, uint32_t length) {
    ASSERT_LE(length, hw->received);
    std::memset(bytes, 0x55, length);
    hw->received -= length;
}
}

namespace {
class EspIo : public testing::Test {
  protected:
    nx_esp_gpio_t pin{};
    nx_esp_uart_t uart{};
    nx_uart_tx_request_t req{};
    const uint8_t bytes[3] = {11, 22, 33};

    void SetUp() override {
        s_model = {};
        g_uart = {};
        g_uart.idle = true;
        nx_request_initialize(&req.base);
        ASSERT_EQ(nx_uart_tx_prepare(&req, bytes, sizeof(bytes), 100),
                  NX_SUCCESS);
    }
    void TearDown() override {
        s_model = {};
        g_uart.idle = true;
        if (uart.owned) {
            (void)nx_uart_port_stop(&uart.port);
            nx_uart_port_service(&uart.port);
            EXPECT_EQ(nx_uart_port_stop(&uart.port), NX_SUCCESS);
        }
        if (pin.owned) {
            EXPECT_EQ(nx_esp_gpio_stop(&pin), NX_SUCCESS);
        }
    }
    nx_result_t start() {
        return nx_esp_uart_init(&uart, 1, 4, 5, 115200);
    }
};

TEST_F(EspIo, MaskedSetupAndStopCannotCallSdkOrReleaseResources) {
    s_model.masked = true;
    EXPECT_EQ(nx_esp_gpio_init(&pin, 3, true, true), NX_ERROR_CONTEXT);
    EXPECT_EQ(start(), NX_ERROR_CONTEXT);
    EXPECT_EQ(s_model.configured, 0U);
    s_model.masked = false;
    ASSERT_EQ(start(), NX_SUCCESS);
    s_model.masked = true;
    EXPECT_EQ(nx_uart_port_submit(&uart.port, &req), NX_ERROR_CONTEXT);
    EXPECT_EQ(nx_uart_port_stop(&uart.port), NX_ERROR_CONTEXT);
    EXPECT_TRUE(uart.owned);
}

TEST_F(EspIo, CancelAfterSettlementDoesNotOverwriteResult) {
    ASSERT_EQ(start(), NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&uart.port, &req), NX_SUCCESS);
    g_uart.available = 3;
    nx_uart_port_service(&uart.port);
    g_uart.idle = true;
    nx_uart_port_service(&uart.port);
    ASSERT_EQ(nx_request_state(&req.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(nx_uart_port_cancel(&uart.port, &req), NX_SUCCESS);
    EXPECT_EQ(req.base.result, NX_SUCCESS);
}

TEST_F(EspIo, NoFifoProgressRetainsUntilWireIdleEvenWithInfiniteDeadline) {
    ASSERT_EQ(start(), NX_SUCCESS);
    ASSERT_EQ(nx_uart_tx_prepare(&req, bytes, sizeof(bytes), NX_DEADLINE_NEVER),
              NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&uart.port, &req), NX_SUCCESS);
    g_uart.idle = false;
    nx_uart_port_service(&uart.port);
    s_model.now = 250000;
    nx_uart_port_service(&uart.port);
    EXPECT_EQ(nx_request_state(&req.base), NX_REQUEST_QUARANTINED);
    g_uart.idle = true;
    nx_uart_port_service(&uart.port);
    EXPECT_EQ(nx_request_state(&req.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(req.base.result, NX_ERROR_IO);
    EXPECT_EQ(req.base.transferred, 0U);
}

TEST_F(EspIo, NewUartRouteMustNotReclaimFormerTxPin) {
    ASSERT_EQ(start(), NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_stop(&uart.port), NX_SUCCESS);
    EXPECT_EQ(s_model.rx_route, GPIO_MATRIX_CONST_ONE_INPUT);
    ASSERT_EQ(nx_esp_gpio_init(&pin, 4, true, true), NX_SUCCESS);
    ASSERT_EQ(nx_esp_uart_init(&uart, 1, 6, 7, 115200), NX_SUCCESS);
    EXPECT_EQ(s_model.level, 1U);
}

TEST_F(EspIo, OneBitMasksAndFailedTogglePreserveLatch) {
    EXPECT_EQ(nx_esp_gpio_init(&pin, 64, true, false), NX_ERROR_INVALID);
    EXPECT_EQ(nx_esp_gpio_init(&pin, 36, true, false), NX_ERROR_INVALID);
    ASSERT_EQ(nx_esp_gpio_init(&pin, 33, true, true), NX_SUCCESS);
    EXPECT_EQ(s_model.level, 1U);
    EXPECT_EQ(nx_gpio_port_write(&pin.port, 1, 1), NX_ERROR_INVALID);
    EXPECT_EQ(nx_gpio_port_write(&pin.port, 2, 0), NX_ERROR_PERMISSION);
    EXPECT_EQ(s_model.writes, 1U);
    s_model.fail_set = true;
    EXPECT_EQ(nx_gpio_port_toggle(&pin.port, 1), NX_ERROR_IO);
    s_model.fail_set = false;
    EXPECT_EQ(nx_gpio_port_toggle(&pin.port, 1), NX_SUCCESS);
    uint32_t value = 9;
    EXPECT_EQ(nx_gpio_port_read(&pin.port, &value), NX_SUCCESS);
    EXPECT_EQ(value, 0U);
    EXPECT_EQ(nx_esp_gpio_stop(&pin), NX_SUCCESS);
    EXPECT_EQ(nx_gpio_port_write(&pin.port, 1, 0), NX_ERROR_STATE);
    ASSERT_EQ(nx_esp_gpio_init(&pin, 36, false, false), NX_SUCCESS);
    EXPECT_EQ(nx_gpio_port_toggle(&pin.port, 1), NX_ERROR_PERMISSION);
}

TEST_F(EspIo, FailedRollbackRetainsClaimsUntilVerifiedStop) {
    s_model.fail_config = s_model.fail_reset = true;
    EXPECT_EQ(nx_esp_gpio_init(&pin, 4, true, false), NX_ERROR_IO);
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    s_model.fail_config = s_model.fail_reset = false;
    EXPECT_EQ(nx_esp_gpio_stop(&pin), NX_SUCCESS);
    s_model.fail_route = s_model.fail_disconnect = true;
    EXPECT_EQ(start(), NX_ERROR_IO);
    EXPECT_EQ(nx_esp_gpio_init(&pin, 4, true, false), NX_ERROR_BUSY);
    EXPECT_EQ(nx_uart_port_submit(&uart.port, &req), NX_ERROR_STATE);
    s_model.fail_route = s_model.fail_disconnect = false;
    EXPECT_EQ(nx_uart_port_stop(&uart.port), NX_SUCCESS);
    EXPECT_EQ(start(), NX_SUCCESS);
}

TEST_F(EspIo, RejectsInvalidOrConflictingResourcesBeforeSetup) {
    EXPECT_EQ(nx_esp_uart_init(&uart, 0, 4, 5, 115200), NX_ERROR_INVALID);
    EXPECT_EQ(nx_esp_uart_init(&uart, 1, 4, 4, 115200), NX_ERROR_INVALID);
    EXPECT_EQ(nx_esp_uart_init(&uart, 1, 4, 5, 0), NX_ERROR_INVALID);
    s_model.isr = true;
    EXPECT_EQ(start(), NX_ERROR_CONTEXT);
    s_model.isr = false;
    s_model.installed = true;
    EXPECT_EQ(start(), NX_ERROR_BUSY);
    EXPECT_EQ(s_model.configured, 0U);
    s_model.installed = false;
    ASSERT_EQ(start(), NX_SUCCESS);
    nx_esp_uart_t second{};
    EXPECT_EQ(nx_esp_uart_init(&second, 1, 6, 7, 115200), NX_ERROR_BUSY);
    EXPECT_EQ(nx_esp_gpio_init(&pin, 5, false, false), NX_ERROR_BUSY);
    EXPECT_EQ(s_model.configured, 1U);
}

TEST_F(EspIo, PartialFifoDoesNotPublishBeforeWireIdle) {
    ASSERT_EQ(start(), NX_SUCCESS);
    s_model.isr = true;
    EXPECT_EQ(nx_uart_port_submit(&uart.port, &req), NX_ERROR_CONTEXT);
    s_model.isr = false;
    ASSERT_EQ(nx_uart_port_submit(&uart.port, &req), NX_SUCCESS);
    g_uart.available = 2;
    nx_uart_port_service(&uart.port);
    EXPECT_EQ(g_uart.sent, 2U);
    EXPECT_EQ(nx_request_state(&req.base), NX_REQUEST_ACTIVE);
    g_uart.available = 3;
    nx_uart_port_service(&uart.port);
    EXPECT_EQ(g_uart.sent, 3U);
    EXPECT_NE(nx_request_state(&req.base), NX_REQUEST_SETTLED);
    g_uart.idle = true;
    nx_uart_port_service(&uart.port);
    ASSERT_EQ(nx_request_state(&req.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(req.base.result, NX_SUCCESS);
    EXPECT_EQ(req.base.transferred, 3U);
    EXPECT_EQ(std::memcmp(bytes, g_uart.data, sizeof(bytes)), 0);
}

TEST_F(EspIo, DeadlineDuringTransmissionLatchesAndQuarantinesStuckWire) {
    ASSERT_EQ(start(), NX_SUCCESS);
    s_model.now = 100;
    EXPECT_EQ(nx_uart_port_submit(&uart.port, &req), NX_ERROR_TIMEOUT);
    EXPECT_EQ(nx_request_state(&req.base), NX_REQUEST_READY);
    s_model.now = 99;
    ASSERT_EQ(nx_request_admit(&req.base, NX_REQUEST_QUEUED), NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_start_admitted(&uart.port, &req), NX_SUCCESS);
    g_uart.available = 1;
    nx_uart_port_service(&uart.port);
    s_model.now = 100;
    nx_uart_port_service(&uart.port);
    EXPECT_EQ(nx_request_state(&req.base), NX_REQUEST_DRAINING);
    EXPECT_EQ(nx_uart_port_stop(&uart.port), NX_ERROR_BUSY);
    s_model.now = 1000000;
    nx_uart_port_service(&uart.port);
    EXPECT_EQ(nx_request_state(&req.base), NX_REQUEST_QUARANTINED);
    g_uart.idle = true;
    nx_uart_port_service(&uart.port);
    ASSERT_EQ(nx_request_state(&req.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(req.base.result, NX_ERROR_TIMEOUT);
    EXPECT_EQ(req.base.transferred, 1U);
    EXPECT_EQ(nx_uart_port_stop(&uart.port), NX_SUCCESS);
}

TEST_F(EspIo, CancelAndStopCloseAdmissionUntilDrain) {
    ASSERT_EQ(start(), NX_SUCCESS);
    ASSERT_EQ(nx_uart_port_submit(&uart.port, &req), NX_SUCCESS);
    g_uart.available = 1;
    nx_uart_port_service(&uart.port);
    EXPECT_EQ(nx_uart_port_cancel(&uart.port, &req), NX_SUCCESS);
    EXPECT_EQ(nx_uart_port_stop(&uart.port), NX_ERROR_BUSY);
    g_uart.available = 5;
    g_uart.idle = true;
    nx_uart_port_service(&uart.port);
    ASSERT_EQ(nx_request_state(&req.base), NX_REQUEST_SETTLED);
    EXPECT_EQ(req.base.result, NX_ERROR_CANCELLED);
    EXPECT_EQ(g_uart.sent, 1U);
    EXPECT_EQ(nx_uart_port_submit(&uart.port, &req), NX_ERROR_STATE);
    EXPECT_EQ(nx_uart_port_stop(&uart.port), NX_SUCCESS);
}

TEST_F(EspIo, AggregateRxFaultKeepsCopiedBytesAndClearsOnlyObservedFlags) {
    ASSERT_EQ(start(), NX_SUCCESS);
    size_t count = 8;
    uint8_t data[2]{};
    g_uart.received = 3;
    g_uart.faults = UART_INTR_RXFIFO_OVF | 1U;
    EXPECT_EQ(nx_uart_port_read_bytes(&uart.port, data, 2, &count),
              NX_ERROR_OVERFLOW);
    EXPECT_EQ(g_uart.faults, 1U);
    EXPECT_EQ(count, 2U);
    EXPECT_EQ(data[1], 0x55);
    EXPECT_EQ(nx_uart_port_read_bytes(&uart.port, data, 2, &count), NX_SUCCESS);
    EXPECT_EQ(count, 1U);
    EXPECT_EQ(nx_uart_port_read_bytes(&uart.port, data, 2, &count),
              NX_ERROR_EMPTY);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(nx_uart_port_read_events(&uart.port, nullptr, 0, nullptr),
              NX_ERROR_UNSUPPORTED);
}
} /* namespace */
