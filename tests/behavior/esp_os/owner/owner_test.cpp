/**
 * \file            owner_test.cpp
 * \brief           Reference owner retries the outstanding release only
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-14
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "freertos/task.h"
#include "nexus/arch/critical.h"
#include "nexus/esp/advanced.h"
#include "nexus/esp/memory.h"
#include "nexus/esp/socket.h"
#include "nexus/os/esp_idf.h"
#include "nx_idf_bindings.h"
#include <gtest/gtest.h>

namespace {
struct Model {
    unsigned joins, attaches, detaches, opens, reads, closes;
    nx_time_us_t now;
    bool reject_attach, reject_open;
};
Model model;
} /* namespace */

extern "C" {
void nx_arch_critical_enter(void) {
}
void nx_arch_critical_exit(void) {
}
nx_time_us_t nx_time_now_us(void) {
    return model.now;
}
nx_time_us_t nx_os_now_us(void) {
    return model.now;
}
void vTaskDelay(TickType_t ticks) {
    model.now += ticks * 10000U;
}
bool nx_esp_memory_supports(const void*, size_t, uint32_t) {
    return true;
}
nx_byte_stream_t nx_esp_socket_stream(int* fd) {
    static const nx_byte_stream_ops_t ops = {
        nullptr, [](void*, uint8_t*, size_t, size_t* count, nx_time_us_t) {
            *count = 0;
            return NX_ERROR_INVALID;
        }};
    return {&ops, fd};
}
nx_result_t nx_idf_task_start_pinned(nx_task_t*, const char*, void*, size_t,
                                     uint32_t, void (*entry)(void*),
                                     void* context, uint32_t) {
    entry(context);
    return NX_SUCCESS;
}
nx_result_t nx_task_join_until(nx_task_t*, nx_time_us_t deadline) {
    EXPECT_GT(deadline, model.now);
    if (++model.joins == 1 && !model.reject_attach && !model.reject_open) {
        model.now = deadline;
        return NX_ERROR_TIMEOUT;
    }
    return NX_SUCCESS;
}
nx_result_t nx_idf_attach(void) {
    ++model.attaches;
    return model.reject_attach ? NX_ERROR_IO : NX_SUCCESS;
}
nx_result_t nx_idf_detach(void) {
    return ++model.detaches == 1 && !model.reject_open ? NX_ERROR_BUSY
                                                       : NX_SUCCESS;
}
nx_result_t nx_esp_adc_open(nx_esp_adc_t* adc, int, uint32_t) {
    EXPECT_EQ(model.reject_open ? 1U : 2U, model.detaches);
    EXPECT_FALSE(adc->retained);
    ++model.opens;
    adc->retained = true;
    return model.reject_open ? NX_ERROR_IO : NX_SUCCESS;
}
nx_result_t nx_esp_adc_read(nx_esp_adc_t*, int*) {
    ++model.reads;
    return NX_SUCCESS;
}
nx_result_t nx_esp_adc_close(nx_esp_adc_t* adc) {
    EXPECT_TRUE(adc->retained);
    if (++model.closes == 1)
        return NX_ERROR_IO;
    adc->retained = false;
    return NX_SUCCESS;
}
}

TEST(HostedOwner, ReclaimsPeerAndRetriesDetachAndCloseBeforeReturning) {
    model = {};
    app_main();
    EXPECT_EQ(2U, model.joins);
    EXPECT_EQ(1U, model.attaches);
    EXPECT_EQ(2U, model.detaches);
    EXPECT_EQ(1U, model.opens);
    EXPECT_EQ(1U, model.reads);
    EXPECT_EQ(2U, model.closes);
}

TEST(HostedOwner, FailedAcquisitionStillDrainsAndStopsTheSequence) {
    model = {};
    model.reject_attach = true;
    app_main();
    EXPECT_EQ(2U, model.detaches);
    EXPECT_EQ(0U, model.opens);

    model = {};
    model.reject_open = true;
    app_main();
    EXPECT_EQ(1U, model.opens);
    EXPECT_EQ(0U, model.reads);
    EXPECT_EQ(2U, model.closes);
}
