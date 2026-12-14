/**
 * \file            dma_teardown_test.cpp
 * \brief           Process-isolated destructive teardown failure
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/esp/advanced.h"
#include <cstring>
#include <gtest/gtest.h>

extern "C" int xTaskGetSchedulerState(void) {
    return 2;
}
extern "C" bool xPortCanYield(void) {
    return true;
}
extern "C" int xPortInIsrContext(void) {
    return 0;
}

static int deletes;
static uint64_t pins;
extern "C" bool nx_esp_pins_claim(uint64_t mask) {
    pins = mask;
    return true;
}
extern "C" void nx_esp_pins_release(uint64_t mask) {
    pins &= ~mask;
}
extern "C" int driver_event(const char* name) {
    if (std::strcmp(name, "rmt_del_channel") == 0) {
        ++deletes;
        return -7;
    }
    return 0;
}

TEST(EspDma, PartialChannelDestructionPermanentlyQuarantinesDriverSlot) {
    static nx_esp_rmt_t rmt{};
    ASSERT_EQ(NX_SUCCESS, nx_esp_rmt_open(&rmt, 4, true));
    ASSERT_EQ(NX_SUCCESS, nx_esp_rmt_send(&rmt, 1, 2));
    EXPECT_EQ(NX_ERROR_IO, nx_esp_rmt_close(&rmt));
    EXPECT_EQ(NX_ERROR_STATE, nx_esp_rmt_close(&rmt));
    EXPECT_TRUE(rmt.retained);
    EXPECT_EQ(1, deletes);
    EXPECT_NE(0U, pins);
}
