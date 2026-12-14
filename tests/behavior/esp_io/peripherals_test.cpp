/**
 * \file            peripherals_test.cpp
 * \brief           IDF ownership, transfer and fault contracts.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "driver/gpio.h"
#include "driver/gptimer.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_task_wdt.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nexus/arch/critical.h"
#include "nexus/espressif/io.h"
#include "nexus/espressif/peripherals.h"
#include <cstring>
#include <gtest/gtest.h>

namespace {
struct Peripheral {
    int fault;
    bool suspended;
    bool channel;
    int cpu;
    void (*handler)(void*);
    void* arg;
    int lock;
    int combined;
    int buses;
    int delete_bus;
    TickType_t ticks;
    TickType_t delay;
    spi_transaction_t* pending;
    uint32_t duty;
    int deleted;
    int disabled;
};
Peripheral s;
} /* namespace */
extern "C" {
TickType_t xTaskGetTickCount(void) {
    return s.ticks;
}
int xTaskGetSchedulerState(void) {
    return s.suspended ? 0 : taskSCHEDULER_RUNNING;
}
int xPortGetCoreID(void) {
    return s.cpu;
}
void nx_arch_critical_enter(void) {
    ++s.lock;
}
void nx_arch_critical_exit(void) {
    --s.lock;
}
int gpio_install_isr_service(int) {
    return s.fault;
}
int gpio_uninstall_isr_service(void) {
    return s.fault;
}
int gpio_isr_handler_add(int, void (*handler)(void*), void* arg) {
    s.handler = handler;
    s.arg = arg;
    return ESP_OK;
}
int gpio_isr_handler_remove(int) {
    if (!s.fault) {
        s.handler = nullptr;
        s.arg = nullptr;
    }
    return s.fault;
}
int gpio_set_intr_type(int, int) {
    return s.fault;
}
int gpio_intr_disable(int) {
    return s.fault;
}
int i2c_new_master_bus(const i2c_master_bus_config_t* config, void** out) {
    ++s.buses;
    EXPECT_EQ(config->i2c_port, 0);
    *out = &s;
    return ESP_OK;
}
int i2c_master_bus_add_device(void*, const i2c_device_config_t* config,
                              void** out) {
    EXPECT_EQ(config->device_address, 0x41);
    if (!s.fault)
        *out = &s;
    return s.fault;
}
int i2c_master_bus_rm_device(void*) {
    return s.fault;
}
int i2c_del_master_bus(void*) {
    return s.delete_bus ? s.delete_bus : s.fault;
}
int i2c_master_transmit_receive(void*, const uint8_t* tx, size_t tx_size,
                                uint8_t* rx, size_t rx_size, int timeout) {
    EXPECT_EQ(tx_size, 1U);
    EXPECT_EQ(*tx, 0xaa);
    EXPECT_EQ(rx_size, 2U);
    EXPECT_GT(timeout, 0);
    ++s.combined;
    s.ticks += s.delay;
    std::memset(rx, 0x5a, rx_size);
    return s.fault;
}
int i2c_master_transmit(void*, const uint8_t*, size_t, int) {
    return s.fault;
}
int i2c_master_receive(void*, uint8_t*, size_t, int) {
    return s.fault;
}
int spi_bus_initialize(int host, const spi_bus_config_t*, int dma) {
    EXPECT_EQ(host, SPI2_HOST);
    EXPECT_EQ(dma, SPI_DMA_DISABLED);
    return ESP_OK;
}
int spi_bus_add_device(int, const spi_device_interface_config_t*, void** out) {
    *out = &s;
    return ESP_OK;
}
int spi_device_acquire_bus(void*, uint32_t) {
    return ESP_OK;
}
void spi_device_release_bus(void*) {
    EXPECT_EQ(s.pending, nullptr);
}
int spi_bus_remove_device(void*) {
    return s.fault;
}
int spi_bus_free(int) {
    return s.fault;
}
int spi_device_polling_start(void*, spi_transaction_t* trans, uint32_t) {
    EXPECT_EQ(s.pending, nullptr);
    s.pending = trans;
    return ESP_OK;
}
int spi_device_polling_end(void*, uint32_t wait) {
    EXPECT_NE(wait, portMAX_DELAY);
    if (s.fault)
        return s.fault;
    std::memcpy(s.pending->rx_buffer, s.pending->tx_buffer,
                s.pending->length / 8);
    s.pending = nullptr;
    return ESP_OK;
}
int ledc_timer_config(const ledc_timer_config_t*) {
    return s.fault;
}
int ledc_timer_pause(int, int) {
    return s.fault;
}
int ledc_channel_config(const ledc_channel_config_t* config) {
    if (!s.fault) {
        s.channel = !config->deconfigure;
    }
    return s.fault;
}
int ledc_stop(int, int, uint32_t idle) {
    EXPECT_EQ(idle, 0U);
    return s.fault;
}
int ledc_set_duty(int, int, uint32_t duty) {
    s.duty = duty;
    return ESP_OK;
}
int ledc_update_duty(int, int) {
    return s.fault;
}
int gptimer_new_timer(const gptimer_config_t* config, void** out) {
    EXPECT_EQ(config->resolution_hz, 1000000);
    *out = &s;
    return ESP_OK;
}
int gptimer_enable(void*) {
    return ESP_OK;
}
int gptimer_start(void*) {
    return ESP_OK;
}
int gptimer_stop(void*) {
    return ESP_OK;
}
int gptimer_disable(void*) {
    ++s.disabled;
    return ESP_OK;
}
int gptimer_del_timer(void*) {
    ++s.deleted;
    return s.fault;
}
int gptimer_get_raw_count(void*, uint64_t* ticks) {
    *ticks = 42;
    return s.fault;
}
int esp_task_wdt_add_user(const char*, void** out) {
    if (!s.fault)
        *out = &s;
    return s.fault;
}
int esp_task_wdt_reset_user(void*) {
    return s.fault;
}
int esp_task_wdt_delete_user(void*) {
    ++s.deleted;
    return s.fault;
}
}
namespace {
class EspPeripheral : public testing::Test {
  protected:
    void SetUp() override {
        s = {};
    }
};
TEST_F(EspPeripheral, SuspendedSchedulerRejectsBlockingSetup) {
    nx_esp_i2c_t bus{};
    nx_esp_spi_t spi{};
    s.suspended = true;
    EXPECT_EQ(nx_esp_i2c_init(&bus, 1, 2, 0x41), NX_ERROR_CONTEXT);
    EXPECT_EQ(nx_esp_spi_init(&spi, 3, 4, 5, 6), NX_ERROR_CONTEXT);
    s.suspended = false;
    EXPECT_EQ(nx_esp_i2c_stop(&bus), NX_SUCCESS);
    EXPECT_EQ(nx_esp_spi_stop(&spi), NX_SUCCESS);
}
TEST_F(EspPeripheral, I2cExcludesOtherPinsUntilBothHandlesAreReleased) {
    nx_esp_i2c_t bus{}, other{};
    ASSERT_EQ(nx_esp_i2c_init(&bus, 4, 5, 0x41), NX_SUCCESS);
    EXPECT_EQ(nx_esp_i2c_init(&other, 6, 7, 0x41), NX_ERROR_BUSY);
    EXPECT_EQ(s.buses, 1);
    EXPECT_FALSE(other.owned);
    EXPECT_TRUE(bus.ready);
    s.fault = ESP_FAIL;
    EXPECT_EQ(nx_esp_i2c_stop(&bus), NX_ERROR_IO);
    EXPECT_EQ(nx_esp_i2c_init(&other, 6, 7, 0x41), NX_ERROR_BUSY);
    s.fault = ESP_OK;
    s.delete_bus = ESP_FAIL;
    EXPECT_EQ(nx_esp_i2c_stop(&bus), NX_ERROR_IO);
    EXPECT_EQ(bus.device, nullptr);
    EXPECT_EQ(nx_esp_i2c_init(&other, 6, 7, 0x41), NX_ERROR_BUSY);
    EXPECT_EQ(s.buses, 1);
    s.delete_bus = ESP_OK;
    EXPECT_EQ(nx_esp_i2c_stop(&bus), NX_SUCCESS);
    EXPECT_EQ(nx_esp_i2c_init(&other, 6, 7, 0x41), NX_SUCCESS);
    EXPECT_EQ(nx_esp_i2c_stop(&other), NX_SUCCESS);
}
TEST_F(EspPeripheral, I2cDistinguishesWaitExhaustionFromNack) {
    nx_esp_i2c_t bus{};
    ASSERT_EQ(nx_esp_i2c_init(&bus, 4, 5, 0x41), NX_SUCCESS);
    uint8_t reg = 0xaa;
    uint8_t data[2] = {};
    nx_i2c_message_t msgs[] = {nx_i2c_message_write(&reg, 1),
                               nx_i2c_message_read(data, 2)};
    size_t count = 99;
    auto transfer = [&](nx_time_us_t budget) {
        return nx_i2c_endpoint_transaction(&bus.endpoint, msgs, 2,
                                           nx_time_now_us() + budget, &count);
    };
    s.fault = ESP_ERR_INVALID_RESPONSE;
    EXPECT_EQ(transfer(5000), NX_ERROR_TIMEOUT);
    EXPECT_EQ(transfer(9999), NX_ERROR_TIMEOUT);
    EXPECT_EQ(s.combined, 0);
    EXPECT_EQ(transfer(10000), NX_ERROR_NACK);
    s.ticks = UINT32_MAX;
    s.delay = 2;
    EXPECT_EQ(transfer(25000), NX_ERROR_TIMEOUT);
    s.delay = 100;
    EXPECT_EQ(transfer(2000000), NX_ERROR_TIMEOUT);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(data[0], 0);
    s.fault = ESP_OK;
    s.delay = 0;
    EXPECT_EQ(transfer(20000), NX_SUCCESS);
    EXPECT_EQ(count, 3U);
    EXPECT_EQ(data[0], 0x5a);
    EXPECT_EQ(nx_esp_i2c_stop(&bus), NX_SUCCESS);
}
TEST_F(EspPeripheral, I2cCombinedPreservesOutputOnNackAndRejectsAliasing) {
    nx_esp_i2c_t bus{};
    EXPECT_EQ(nx_esp_i2c_init(&bus, 1, 2, 127), NX_ERROR_INVALID);
    ASSERT_EQ(nx_esp_i2c_init(&bus, 1, 2, 0x41), NX_SUCCESS);
    uint8_t reg = 0xaa;
    uint8_t data[2] = {};
    nx_i2c_message_t msgs[] = {nx_i2c_message_write(&reg, 1),
                               nx_i2c_message_read(data, 2)};
    size_t count = 99;
    EXPECT_EQ(nx_i2c_endpoint_transaction(&bus.endpoint, msgs, 2, 100000,
                                          &msgs[0].length),
              NX_ERROR_INVALID);
    EXPECT_EQ(nx_i2c_endpoint_transaction(&bus.endpoint, msgs, 2, 0, &count),
              NX_ERROR_TIMEOUT);
    EXPECT_EQ(s.combined, 0);
    s.fault = ESP_ERR_INVALID_RESPONSE;
    EXPECT_EQ(
        nx_i2c_endpoint_transaction(&bus.endpoint, msgs, 2, 100000, &count),
        NX_ERROR_NACK);
    EXPECT_EQ(count, 0U);
    EXPECT_EQ(data[0], 0);
    s.fault = 0;
    EXPECT_EQ(
        nx_i2c_endpoint_transaction(&bus.endpoint, msgs, 2, 100000, &count),
        NX_SUCCESS);
    EXPECT_EQ(count, 3U);
    EXPECT_EQ(data[1], 0x5a);
    EXPECT_EQ(s.combined, 2);
    EXPECT_TRUE(nx_i2c_endpoint_on_port(&bus.endpoint, &bus.port));
    EXPECT_EQ(nx_i2c_port_stop(&bus.port), NX_SUCCESS);
}
TEST_F(EspPeripheral, I2cSetupUnwindRetainsOnFailedDelete) {
    nx_esp_i2c_t bus{};
    s.fault = ESP_FAIL;
    EXPECT_EQ(nx_esp_i2c_init(&bus, 1, 2, 0x41), NX_ERROR_IO);
    EXPECT_TRUE(bus.owned);
    s.fault = 0;
    EXPECT_EQ(nx_esp_i2c_stop(&bus), NX_SUCCESS);
    EXPECT_FALSE(bus.owned);
}
TEST_F(EspPeripheral, SpiLateCompletionRetainsOnlyPrivateBuffers) {
    nx_esp_spi_t bus{};
    ASSERT_EQ(nx_esp_spi_init(&bus, 1, 2, 3, 4), NX_SUCCESS);
    uint8_t bytes[] = {1, 2, 3};
    size_t count = 55;
    EXPECT_EQ(nx_spi_endpoint_transfer(&bus.endpoint, bytes, bytes + 1, 2,
                                       100000, &count),
              NX_ERROR_INVALID);
    EXPECT_EQ(count, 55U);
    EXPECT_EQ(nx_spi_endpoint_transfer(&bus.endpoint, bytes, bytes, 3, 100000,
                                       &count),
              NX_SUCCESS);
    EXPECT_EQ(count, 3U);
    s.fault = ESP_ERR_TIMEOUT;
    EXPECT_EQ(nx_spi_endpoint_transfer(&bus.endpoint, bytes, bytes, 3, 100000,
                                       &count),
              NX_ERROR_TIMEOUT);
    ASSERT_NE(s.pending, nullptr);
    EXPECT_NE(s.pending->tx_buffer, bytes);
    EXPECT_NE(s.pending->rx_buffer, bytes);
    bytes[0] = 88;
    EXPECT_EQ(nx_spi_port_stop(&bus.port), NX_ERROR_BUSY);
    EXPECT_TRUE(bus.owned);
    s.fault = 0;
    EXPECT_EQ(nx_esp_spi_stop(&bus), NX_SUCCESS);
    EXPECT_EQ(bytes[0], 88);
    EXPECT_FALSE(bus.owned);
}
TEST_F(EspPeripheral, PwmRejectsSharedBaseChangesAndFailsClosed) {
    nx_esp_pwm_t pwm{};
    ASSERT_EQ(nx_esp_pwm_init(&pwm, 9), NX_SUCCESS);
    EXPECT_EQ(nx_pwm_port_set(&pwm.port, 256, 100), NX_ERROR_INVALID);
    EXPECT_EQ(nx_pwm_port_set(&pwm.port, 1024, 1024), NX_SUCCESS);
    EXPECT_EQ(nx_pwm_port_start(&pwm.port), NX_SUCCESS);
    EXPECT_EQ(s.duty, 1024U);
    nx_pwm_state_t value{};
    EXPECT_EQ(nx_pwm_port_state(&pwm.port, &value), NX_SUCCESS);
    EXPECT_TRUE(value.running);
    s.fault = ESP_FAIL;
    EXPECT_EQ(nx_pwm_port_set(&pwm.port, 1024, 0), NX_ERROR_IO);
    EXPECT_EQ(nx_pwm_port_state(&pwm.port, &value), NX_ERROR_STATE);
    EXPECT_EQ(nx_esp_pwm_stop(&pwm), NX_ERROR_IO);
    EXPECT_TRUE(pwm.owned);
    s.fault = 0;
    EXPECT_EQ(nx_esp_pwm_stop(&pwm), NX_SUCCESS);
    EXPECT_FALSE(s.channel);
}
TEST_F(EspPeripheral, TimerFailedDeletionDoesNotRepeatDisable) {
    nx_esp_timer_t timer{};
    uint64_t ticks = 0;
    ASSERT_EQ(nx_esp_timer_init(&timer), NX_SUCCESS);
    EXPECT_EQ(nx_esp_timer_read(&timer, &ticks), NX_SUCCESS);
    EXPECT_EQ(ticks, 42U);
    ticks = 77;
    s.fault = ESP_FAIL;
    EXPECT_EQ(nx_esp_timer_read(&timer, &ticks), NX_ERROR_IO);
    EXPECT_EQ(ticks, 77U);
    EXPECT_EQ(nx_esp_timer_stop(&timer), NX_ERROR_IO);
    EXPECT_TRUE(timer.owned);
    s.fault = 0;
    EXPECT_EQ(nx_esp_timer_stop(&timer), NX_SUCCESS);
    EXPECT_EQ(s.disabled, 1);
    EXPECT_EQ(s.deleted, 2);
}
TEST_F(EspPeripheral, WatchdogOnlyFeedsItsSubscription) {
    nx_esp_watchdog_t wdt{};
    ASSERT_EQ(nx_esp_watchdog_init(&wdt), NX_SUCCESS);
    nx_watchdog_state_t value{};
    EXPECT_EQ(nx_watchdog_port_enable(&wdt.port, 1000, false, &value),
              NX_ERROR_UNSUPPORTED);
    EXPECT_EQ(nx_watchdog_port_feed(&wdt.port), NX_SUCCESS);
    s.fault = ESP_FAIL;
    EXPECT_EQ(nx_esp_watchdog_stop(&wdt), NX_ERROR_IO);
    EXPECT_TRUE(wdt.owned);
    s.fault = 0;
    EXPECT_EQ(nx_esp_watchdog_stop(&wdt), NX_SUCCESS);
    EXPECT_EQ(nx_watchdog_port_feed(&wdt.port), NX_ERROR_STATE);
    EXPECT_EQ(s.deleted, 2);
}
TEST_F(EspPeripheral, ExtiReportsLossAfterOlderEdgesAndBeforeNewOnes) {
    static nx_esp_exti_t input{};
    ASSERT_EQ(nx_esp_exti_init(&input, 4), NX_SUCCESS);
    ASSERT_NE(s.handler, nullptr);
    gpio_set_level(4, 1);
    for (int i = 0; i < 10; ++i)
        s.handler(s.arg);
    nx_exti_event_t events[9]{};
    size_t count = 0;
    EXPECT_EQ(nx_exti_port_read(&input.port, events, 8, &count), NX_SUCCESS);
    EXPECT_EQ(count, 8U);
    EXPECT_EQ(events[7].edge, NX_EXTI_RISING);
    EXPECT_EQ(events[7].flags, NX_EXTI_EVENT_COALESCED);
    EXPECT_EQ(nx_exti_port_read(&input.port, events, 1, &count), NX_SUCCESS);
    EXPECT_EQ(events[0].flags, NX_EXTI_EVENT_LOSS);
    s.cpu = 1;
    EXPECT_EQ(nx_exti_port_stop(&input.port), NX_ERROR_CONTEXT);
    EXPECT_TRUE(input.owned);
    s.cpu = 0;
    s.fault = ESP_FAIL;
    EXPECT_EQ(nx_exti_port_stop(&input.port), NX_ERROR_IO);
    EXPECT_TRUE(input.owned);
    EXPECT_EQ(s.arg, &input);
    s.fault = 0;
    EXPECT_EQ(nx_exti_port_stop(&input.port), NX_SUCCESS);
    EXPECT_EQ(s.handler, nullptr);
    EXPECT_EQ(s.arg, nullptr);
    EXPECT_EQ(s.lock, 0);
}
} /* namespace */
