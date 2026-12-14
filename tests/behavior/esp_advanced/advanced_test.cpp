/**
 * \file            advanced_test.cpp
 * \brief           Fault injection for private ESP peripheral slots
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/esp/advanced.h"
#include <cstring>
#include <gtest/gtest.h>

static int scheduler = 2;
static bool isr;
static bool masked;
extern "C" bool xPortCanYield(void) {
    return !masked;
}
static bool disabled;
static bool queued_event;
static bool queue_full;
static unsigned deletes;
static unsigned sdk_calls;
static void (*fence)(void*, uint32_t);
static void* fence_arg;
static uint32_t fence_value;

extern "C" int xTaskGetSchedulerState(void) {
    return scheduler;
}
extern "C" int xPortInIsrContext(void) {
    return isr ? 1 : 0;
}
extern "C" int xTimerPendFunctionCall(void (*callback)(void*, uint32_t),
                                      void* context, uint32_t value,
                                      uint32_t wait) {
    EXPECT_TRUE(disabled);
    EXPECT_EQ(0U, wait);
    EXPECT_EQ(nullptr, fence);
    if (queue_full)
        return 0;
    fence = callback;
    fence_arg = context;
    fence_value = value;
    return 1;
}

static void run_daemon() {
    ASSERT_NE(nullptr, fence);
    queued_event = false;
    fence(fence_arg, fence_value);
    fence = nullptr;
}

static const char* fail_at;
static uint64_t pins;
extern "C" bool nx_esp_pins_claim(uint64_t mask) {
    if (pins & mask)
        return false;
    pins |= mask;
    return true;
}
extern "C" void nx_esp_pins_release(uint64_t mask) {
    pins &= ~mask;
}
extern "C" int driver_event(const char* name) {
    ++sdk_calls;
    if (std::strcmp(name, "twai_node_enable") == 0)
        disabled = false;
    if (std::strcmp(name, "twai_node_disable") == 0)
        disabled = true;
    if (std::strcmp(name, "twai_node_delete") == 0) {
        ++deletes;
        EXPECT_FALSE(queued_event);
    }
    if (std::strcmp(name, "twai_node_transmit") == 0 ||
        std::strcmp(name, "twai_node_recover") == 0)
        queued_event = true;
    if (fail_at && std::strcmp(fail_at, name) == 0) {
        fail_at = nullptr;
        return -7;
    }
    return 0;
}

TEST(EspAdvanced, AdcModesOwnershipAndStopRetry) {
    static nx_esp_adc_t adc{}, other{};
    int sample = -1;
    masked = true;
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_esp_adc_read(&adc, &sample));
    masked = false;
    ASSERT_EQ(NX_SUCCESS, nx_esp_adc_open(&adc, 1, 0U));
    EXPECT_EQ(NX_ERROR_BUSY, nx_esp_adc_open(&other, 2, 0U));
    EXPECT_EQ(NX_ERROR_STATE, nx_esp_adc_close(&other));
    EXPECT_EQ(NX_SUCCESS, nx_esp_adc_read(&adc, &sample));
    EXPECT_EQ(42, sample);
    EXPECT_EQ(NX_SUCCESS, nx_esp_adc_close(&adc));
    ASSERT_EQ(NX_SUCCESS, nx_esp_adc_open(&adc, 1, 20000U));
    EXPECT_EQ(NX_ERROR_STATE, nx_esp_adc_read(&adc, &sample));
    uint8_t data[64]{};
    size_t used{};
    EXPECT_EQ(NX_SUCCESS, nx_esp_adc_capture(&adc, data, sizeof(data), &used));
    EXPECT_EQ(64U, used);
    fail_at = "adc_continuous_stop";
    EXPECT_EQ(NX_ERROR_IO, nx_esp_adc_close(&adc));
    EXPECT_TRUE(adc.retained);
    EXPECT_EQ(-7, adc.raw);
    EXPECT_EQ(NX_SUCCESS, nx_esp_adc_close(&adc));
    EXPECT_EQ(0U, pins);
}

TEST(EspAdvanced, CountAndPwmExcludePinsAndRetainAfterSetupError) {
    static nx_esp_pcnt_t pcnt{};
    static nx_esp_mcpwm_t pwm{};
    ASSERT_EQ(NX_SUCCESS, nx_esp_pcnt_open(&pcnt, 3));
    EXPECT_EQ(NX_ERROR_BUSY, nx_esp_mcpwm_open(&pwm, 3, 100, 10));
    int count{};
    EXPECT_EQ(NX_SUCCESS, nx_esp_pcnt_read(&pcnt, &count));
    EXPECT_EQ(17, count);
    fail_at = "pcnt_del_channel";
    EXPECT_EQ(NX_ERROR_IO, nx_esp_pcnt_close(&pcnt));
    EXPECT_EQ(NX_ERROR_BUSY, nx_esp_mcpwm_open(&pwm, 3, 100, 10));
    ASSERT_EQ(NX_SUCCESS, nx_esp_pcnt_close(&pcnt));
    fail_at = "mcpwm_new_generator";
    EXPECT_EQ(NX_ERROR_IO, nx_esp_mcpwm_open(&pwm, 3, 100, 10));
    EXPECT_TRUE(pwm.retained);
    ASSERT_EQ(NX_SUCCESS, nx_esp_mcpwm_close(&pwm));
    ASSERT_EQ(NX_SUCCESS, nx_esp_mcpwm_open(&pwm, 3, 100, 10));
    EXPECT_EQ(NX_ERROR_INVALID, nx_esp_mcpwm_set(&pwm, 100));
    EXPECT_EQ(NX_SUCCESS, nx_esp_mcpwm_set(&pwm, 25));
    EXPECT_EQ(NX_SUCCESS, nx_esp_mcpwm_close(&pwm));
    EXPECT_EQ(0U, pins);
}

TEST(EspAdvanced, RmtRejectsOverwritesAndRetainsOnDrainFailure) {
    static nx_esp_rmt_t rmt{};
    ASSERT_EQ(NX_SUCCESS, nx_esp_rmt_open(&rmt, 4, true));
    EXPECT_EQ(NX_ERROR_INVALID, nx_esp_rmt_send(&rmt, 0U, 12U));
    EXPECT_EQ(NX_SUCCESS, nx_esp_rmt_send(&rmt, 4U, 12U));
    EXPECT_EQ(NX_ERROR_BUSY, nx_esp_rmt_send(&rmt, 8U, 8U));
    fail_at = "rmt_tx_wait_all_done";
    EXPECT_EQ(NX_ERROR_IO, nx_esp_rmt_close(&rmt));
    EXPECT_TRUE(rmt.retained);
    EXPECT_EQ(NX_SUCCESS, nx_esp_rmt_close(&rmt));
    EXPECT_EQ(0U, pins);
}

TEST(EspAdvanced, TwaiRetainsCopiedFrameAcrossFailedDrain) {
    static nx_esp_twai_t can{};
    ASSERT_EQ(NX_SUCCESS, nx_esp_twai_open(&can, 3, 4, 500000U));
    uint8_t payload[8]{};
    EXPECT_EQ(NX_ERROR_INVALID, nx_esp_twai_send(&can, 2048, payload, 8U));
    ASSERT_EQ(NX_SUCCESS, nx_esp_twai_send(&can, 42, payload, 8U));
    nx_esp_twai_message_t received{};
    uint32_t dropped{};
    EXPECT_EQ(NX_SUCCESS, nx_esp_twai_receive(&can, &received, &dropped));
    EXPECT_EQ(1U, dropped);
    EXPECT_EQ(123U, received.id);
    EXPECT_EQ(1U, received.size);
    EXPECT_EQ(7U, received.data[0]);
    EXPECT_EQ(NX_ERROR_EMPTY, nx_esp_twai_receive(&can, &received, &dropped));
    fail_at = "twai_node_transmit_wait_all_done";
    EXPECT_EQ(NX_ERROR_IO, nx_esp_twai_close(&can));
    EXPECT_TRUE(can.retained);
    const unsigned before = deletes;
    queue_full = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_esp_twai_close(&can));
    queue_full = false;
    EXPECT_EQ(NX_ERROR_BUSY, nx_esp_twai_close(&can));
    EXPECT_EQ(NX_ERROR_BUSY, nx_esp_twai_close(&can));
    EXPECT_EQ(before, deletes);
    EXPECT_TRUE(can.retained);
    run_daemon();
    ASSERT_EQ(NX_SUCCESS, nx_esp_twai_close(&can));
    EXPECT_EQ(before + 1U, deletes);
    ASSERT_EQ(NX_SUCCESS, nx_esp_twai_open(&can, 3, 4, 500000U));
    ASSERT_EQ(NX_SUCCESS, nx_esp_twai_recover(&can));
    EXPECT_EQ(NX_ERROR_BUSY, nx_esp_twai_close(&can));
    EXPECT_EQ(before + 1U, deletes);
    run_daemon();
    ASSERT_EQ(NX_SUCCESS, nx_esp_twai_close(&can));
    EXPECT_EQ(before + 2U, deletes);
    EXPECT_EQ(0U, pins);
}

TEST(EspAdvanced, ExplicitPartitionAuthorityBoundsAndFlashFaults) {
    static nx_esp_partition_t partition{};
    uint8_t data[32]{};
    ASSERT_EQ(NX_SUCCESS, nx_esp_partition_open(&partition, "log", false));
    EXPECT_EQ(NX_ERROR_PERMISSION,
              nx_esp_partition_write(&partition, 0, data, 32));
    EXPECT_EQ(NX_ERROR_PERMISSION, nx_esp_partition_erase(&partition, 0, 4096));
    EXPECT_EQ(NX_ERROR_INVALID,
              nx_esp_partition_read(&partition, SIZE_MAX, data, 32));
    EXPECT_EQ(NX_SUCCESS, nx_esp_partition_read(&partition, 0, data, 32));
    ASSERT_EQ(NX_SUCCESS, nx_esp_partition_close(&partition));
    ASSERT_EQ(NX_SUCCESS, nx_esp_partition_open(&partition, "log", true));
    EXPECT_EQ(NX_ERROR_INVALID, nx_esp_partition_erase(&partition, 1, 4096));
    EXPECT_EQ(NX_SUCCESS, nx_esp_partition_erase(&partition, 0, 4096));
    fail_at = "esp_partition_write";
    EXPECT_EQ(NX_ERROR_IO, nx_esp_partition_write(&partition, 0, data, 32));
    EXPECT_EQ(-7, partition.raw);
    EXPECT_EQ(NX_SUCCESS, nx_esp_partition_close(&partition));
}

TEST(EspAdvanced, RejectsIsrAndInactiveSchedulerBeforeAnyDriverOrClaim) {
    static nx_esp_adc_t adc{};
    static nx_esp_pcnt_t counter{};
    static nx_esp_mcpwm_t pwm{};
    static nx_esp_twai_t bus{};
    static nx_esp_rmt_t pulse{};
    static nx_esp_partition_t part{};
    const unsigned before = sdk_calls;
    scheduler = 0;
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_esp_adc_open(&adc, 1, 0));
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_esp_pcnt_open(&counter, 2));
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_esp_mcpwm_open(&pwm, 3, 50, 25));
    scheduler = 1;
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_esp_twai_open(&bus, 4, 5, 500000U));
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_esp_rmt_open(&pulse, 6, false));
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_esp_partition_open(&part, "log", true));
    scheduler = 2;
    isr = true;
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_esp_adc_open(&adc, 1, 0));
    isr = false;
    EXPECT_EQ(before, sdk_calls);
    EXPECT_EQ(0U, pins);
    ASSERT_EQ(NX_SUCCESS, nx_esp_adc_open(&adc, 1, 0));
    int sample = -1;
    masked = true;
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_esp_adc_read(&adc, &sample));
    masked = false;
    scheduler = 1;
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_esp_adc_read(&adc, &sample));
    EXPECT_EQ(NX_ERROR_CONTEXT, nx_esp_adc_close(&adc));
    EXPECT_EQ(-1, sample);
    EXPECT_TRUE(adc.retained);
    scheduler = 2;
    ASSERT_EQ(NX_SUCCESS, nx_esp_adc_close(&adc));
}
