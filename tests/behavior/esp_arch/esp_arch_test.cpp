/**
 * \file            esp_arch_test.cpp
 * \brief           Interrupt threshold, context and cross-core ownership.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "freertos/FreeRTOS.h"
#include "nexus/arch/arch.h"
#include "nexus/arch/atomic.h"
#include "nexus/arch/critical.h"
#include <gtest/gtest.h>
#include <mutex>
#include <thread>

namespace {
thread_local uint32_t threshold = 1;
thread_local unsigned saves;
thread_local bool isr;
thread_local unsigned depth;
thread_local uint32_t incoming;
std::recursive_mutex mux;
portMUX_TYPE* observed;
} /* namespace */

extern "C" uint32_t portSET_INTERRUPT_MASK_FROM_ISR(void) {
    ++saves;
    uint32_t value = threshold;
    threshold = 7;
    return value;
}
extern "C" void portCLEAR_INTERRUPT_MASK_FROM_ISR(uint32_t previous) {
    threshold = previous;
}
extern "C" bool xPortCanYield(void) {
    return threshold <= 1;
}
extern "C" bool xPortInIsrContext(void) {
    return isr;
}
extern "C" void portENTER_CRITICAL_SAFE(portMUX_TYPE* lock) {
    mux.lock();
    if (!observed) {
        observed = lock;
    }
    EXPECT_EQ(lock, observed);
    EXPECT_EQ(*lock, portMUX_INITIALIZER_UNLOCKED);
    if (depth++ == 0) {
        incoming = portSET_INTERRUPT_MASK_FROM_ISR();
    }
}
extern "C" void portEXIT_CRITICAL_SAFE(portMUX_TYPE* lock) {
    EXPECT_EQ(lock, observed);
    if (--depth == 0) {
        portCLEAR_INTERRUPT_MASK_FROM_ISR(incoming);
    }
    mux.unlock();
}

namespace {
TEST(EspArch, RestoresOpaqueThresholdWithNoCrossCoreLock) {
    threshold = 4;
    EXPECT_TRUE(nx_arch_irq_is_masked());
    const auto outer = nx_arch_irq_save();
    const auto inner = nx_arch_irq_save();
    EXPECT_EQ(outer.value, 4U);
    EXPECT_EQ(inner.value, 7U);
    EXPECT_EQ(depth, 0U);
    EXPECT_EQ(nx_arch_irq_masks().primask, 1U);
    nx_arch_irq_restore(inner);
    EXPECT_EQ(threshold, 7U);
    nx_arch_irq_restore(outer);
    EXPECT_EQ(threshold, 4U);
    threshold = 1;
    EXPECT_FALSE(nx_arch_irq_is_masked());
}

TEST(EspArch, ReportsIsrWithUnknownVectorAndUnavailableCounter) {
    EXPECT_EQ(nx_arch_exception_number(), 0U);
    isr = true;
    EXPECT_TRUE(nx_arch_in_isr());
    EXPECT_EQ(nx_arch_exception_number(), UINT32_MAX);
    isr = false;
    uint32_t cycles = 17;
    EXPECT_FALSE(nx_arch_cycle_snapshot(&cycles));
    EXPECT_EQ(cycles, 17U);
}

TEST(EspArch, SingleCoreRmwRestoresInitialMaskEvenOnCompareFailure) {
    threshold = 3;
    saves = 0;
    uint32_t word = UINT32_MAX;
    uint32_t expected = 0;
    EXPECT_FALSE(nx_atomic_u32_compare_exchange_acq_rel(&word, &expected, 9));
    EXPECT_EQ(expected, UINT32_MAX);
    EXPECT_EQ(nx_atomic_u32_fetch_add_release(&word, 1), UINT32_MAX);
    EXPECT_EQ(nx_atomic_u32_load_acquire(&word), 0U);
    EXPECT_EQ(saves, 2U);
    EXPECT_EQ(threshold, 3U);
    threshold = 1;
}
} /* namespace */

TEST(EspArch, SharesOneRecursiveMuxAcrossTaskAndIsr) {
    unsigned total = 0;
    auto run = [&](bool interrupt) {
        isr = interrupt;
        for (unsigned i = 0; i < 500; ++i) {
            nx_arch_critical_enter();
            nx_arch_critical_enter();
            EXPECT_EQ(depth, 2U);
            EXPECT_TRUE(nx_arch_irq_is_masked());
            ++total;
            nx_arch_critical_exit();
            EXPECT_TRUE(nx_arch_irq_is_masked());
            nx_arch_critical_exit();
            EXPECT_FALSE(nx_arch_irq_is_masked());
        }
    };
    std::thread other(run, true);
    run(false);
    other.join();
    EXPECT_EQ(total, 1000U);
}
