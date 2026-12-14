/**
 * \file            memory_region_test.cpp
 * \brief           Static buffer admission, drain failure and stale control
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */

#include "nexus/esp/memory.h"
#include <gtest/gtest.h>

constexpr uint32_t dma = NX_MEMORY_BYTE | NX_MEMORY_DMA | NX_MEMORY_INTERNAL;

static nx_memory_region_t buffer() {
    return {reinterpret_cast<void*>(0x1700U), 256U, nx_esp_memory_supports, 0U,
            false};
}

TEST(MemoryRegion, RejectsInvalidAndCrossWindowRangesBeforeBorrow) {
    auto region = buffer();
    nx_memory_lease_t lease{nullptr, 7U};
    EXPECT_EQ(NX_ERROR_INVALID, nx_memory_borrow(nullptr, 1U, dma, &lease));
    EXPECT_EQ(NX_ERROR_INVALID, nx_memory_borrow(&region, 1U, dma, nullptr));
    for (size_t alignment : {0U, 3U, 512U}) {
        EXPECT_EQ(NX_ERROR_INVALID,
                  nx_memory_borrow(&region, alignment, dma, &lease));
    }
    for (uint32_t flags : {0U, UINT32_MAX}) {
        EXPECT_EQ(NX_ERROR_INVALID,
                  nx_memory_borrow(&region, 1U, flags, &lease));
        EXPECT_FALSE(nx_esp_memory_supports(region.base, region.bytes, flags));
    }
    region.bytes++;
    EXPECT_EQ(NX_ERROR_UNSUPPORTED, nx_memory_borrow(&region, 4U, dma, &lease));
    EXPECT_TRUE(
        nx_esp_memory_supports(region.base, region.bytes, NX_MEMORY_BYTE));
    EXPECT_FALSE(nx_esp_memory_supports(region.base, 0x901U, NX_MEMORY_BYTE));
    region.bytes = SIZE_MAX;
    EXPECT_EQ(NX_ERROR_INVALID, nx_memory_borrow(&region, 4U, dma, &lease));
    EXPECT_FALSE(nx_esp_memory_supports(region.base, region.bytes, dma));
    region.bytes = 0U;
    EXPECT_EQ(NX_ERROR_INVALID, nx_memory_borrow(&region, 4U, dma, &lease));
    EXPECT_FALSE(nx_esp_memory_supports(region.base, 0U, dma));
    region = buffer();
    region.probe = nullptr;
    EXPECT_EQ(NX_ERROR_INVALID, nx_memory_borrow(&region, 4U, dma, &lease));
    EXPECT_FALSE(region.borrowed);
    EXPECT_EQ(0U, region.epoch);
    EXPECT_EQ(7U, lease.epoch);
    EXPECT_EQ(nullptr, lease.region);
}

TEST(MemoryRegion, ProtectsControlAndOutputFromAliasing) {
    auto region = buffer();
    nx_memory_lease_t lease{};
    region.base = &lease;
    region.bytes = sizeof(lease);
    EXPECT_EQ(NX_ERROR_INVALID, nx_memory_borrow(&region, 1U, dma, &lease));
    region.base = &region;
    region.bytes = sizeof(region);
    EXPECT_EQ(NX_ERROR_INVALID, nx_memory_borrow(&region, 1U, dma, &lease));
    region = buffer();
    auto* alias = reinterpret_cast<nx_memory_lease_t*>(&region);
    EXPECT_EQ(NX_ERROR_INVALID, nx_memory_borrow(&region, 1U, dma, alias));
    EXPECT_FALSE(region.borrowed);
}

TEST(MemoryRegion, RetainsOnFailedDrainAndRejectsStaleOrForeignReturn) {
    auto region = buffer();
    auto other = buffer();
    other.base = reinterpret_cast<void*>(0x1000U);
    nx_memory_lease_t first{}, second{}, foreign{};
    ASSERT_EQ(NX_SUCCESS, nx_memory_borrow(&region, 4U, dma, &first));
    ASSERT_EQ(NX_SUCCESS, nx_memory_borrow(&other, 4U, dma, &foreign));
    EXPECT_EQ(NX_ERROR_STATE, nx_memory_return(&region, foreign, NX_SUCCESS));
    EXPECT_EQ(NX_ERROR_TIMEOUT,
              nx_memory_return(&region, first, NX_ERROR_TIMEOUT));
    EXPECT_EQ(NX_ERROR_BUSY, nx_memory_borrow(&region, 4U, dma, &second));
    EXPECT_EQ(NX_SUCCESS, nx_memory_return(&region, first, NX_SUCCESS));
    EXPECT_EQ(NX_ERROR_STATE, nx_memory_return(&region, first, NX_SUCCESS));
    ASSERT_EQ(NX_SUCCESS, nx_memory_borrow(&region, 4U, dma, &second));
    EXPECT_EQ(NX_ERROR_STATE, nx_memory_return(&region, first, NX_SUCCESS));
    EXPECT_TRUE(region.borrowed);
    EXPECT_EQ(NX_SUCCESS, nx_memory_return(&region, second, NX_SUCCESS));
    EXPECT_EQ(NX_SUCCESS, nx_memory_return(&other, foreign, NX_SUCCESS));
}

TEST(MemoryRegion, RetiresExhaustedEpochWithoutWrap) {
    auto region = buffer();
    region.epoch = UINT64_MAX - 1U;
    nx_memory_lease_t lease{};
    ASSERT_EQ(NX_SUCCESS, nx_memory_borrow(&region, 4U, dma, &lease));
    EXPECT_EQ(UINT64_MAX, lease.epoch);
    ASSERT_EQ(NX_SUCCESS, nx_memory_return(&region, lease, NX_SUCCESS));
    EXPECT_EQ(NX_ERROR_EXHAUSTED, nx_memory_borrow(&region, 4U, dma, &lease));
    EXPECT_EQ(UINT64_MAX, region.epoch);
    EXPECT_FALSE(region.borrowed);
}

TEST(MemoryRegion, SeparatesInternalCacheOffDataFromCodeAndRtc) {
    auto* data = reinterpret_cast<void*>(0x1100U);
    auto* code = reinterpret_cast<void*>(0x4000U);
    auto* rtc = reinterpret_cast<void*>(0x5000U);
    EXPECT_TRUE(nx_esp_memory_supports(data, 4U,
                                       NX_MEMORY_READ | NX_MEMORY_WRITE |
                                           NX_MEMORY_CACHE_OFF_SAFE |
                                           NX_MEMORY_DMA));
    EXPECT_FALSE(nx_esp_memory_supports(data, 4U, NX_MEMORY_EXECUTE));
    EXPECT_FALSE(nx_esp_memory_supports(data, 4U, NX_MEMORY_RETAINED));
    EXPECT_FALSE(nx_esp_memory_supports(data, 4U, NX_MEMORY_CACHE_DEPENDENT));
    EXPECT_TRUE(nx_esp_memory_supports(code, 4U,
                                       NX_MEMORY_EXECUTE | NX_MEMORY_INTERNAL));
    EXPECT_FALSE(
        nx_esp_memory_supports(code, 4U, NX_MEMORY_EXECUTE | NX_MEMORY_WRITE));
    EXPECT_TRUE(
        nx_esp_memory_supports(rtc, 4U, NX_MEMORY_RETAINED | NX_MEMORY_READ));
    EXPECT_FALSE(
        nx_esp_memory_supports(rtc, 4U, NX_MEMORY_RETAINED | NX_MEMORY_DMA));
}

TEST(MemoryRegion, AdmitsOnlyExecutableIramAcrossTheWholeSpan) {
    auto* tail = reinterpret_cast<void*>(0x40FCU);
    EXPECT_TRUE(nx_esp_memory_supports(tail, 4U, NX_MEMORY_EXECUTE));
    EXPECT_TRUE(nx_esp_memory_supports(tail, 4U,
                                       NX_MEMORY_EXECUTE | NX_MEMORY_INTERNAL |
                                           NX_MEMORY_CACHE_OFF_SAFE));
    EXPECT_FALSE(nx_esp_memory_supports(tail, 5U, NX_MEMORY_EXECUTE));
    for (auto flag : {NX_MEMORY_BYTE, NX_MEMORY_READ, NX_MEMORY_DMA,
                      NX_MEMORY_CACHE_DEPENDENT, NX_MEMORY_RETAINED}) {
        EXPECT_FALSE(
            nx_esp_memory_supports(tail, 4U, NX_MEMORY_EXECUTE | flag));
    }
}

TEST(MemoryRegion, ExternalPsramRequiresExplicitOptInAndCache) {
    auto* ram = reinterpret_cast<void*>(0x3000U);
    const uint32_t caps = NX_MEMORY_EXTERNAL | NX_MEMORY_CACHE_DEPENDENT |
                          NX_MEMORY_READ | NX_MEMORY_WRITE | NX_MEMORY_BYTE;
    EXPECT_TRUE(nx_esp_memory_supports(ram, 128U, caps));
    EXPECT_FALSE(nx_esp_memory_supports(ram, 128U, NX_MEMORY_READ));
    EXPECT_FALSE(nx_esp_memory_supports(ram, 257U, caps));
    for (auto flag : {NX_MEMORY_INTERNAL, NX_MEMORY_DMA, NX_MEMORY_RETAINED,
                      NX_MEMORY_EXECUTE, NX_MEMORY_CACHE_OFF_SAFE}) {
        EXPECT_FALSE(nx_esp_memory_supports(ram, 4U, caps | flag));
    }
}
