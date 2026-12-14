/**
 * \file            esp_atomic_test.cpp
 * \brief           Hosted Xtensa DRAM-only publication and RMW.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "esp_memory_utils.h"
#include "nexus/arch/atomic.h"
#include "nexus/core/request.h"
#include <gtest/gtest.h>
#include <thread>

namespace {
const void* external;
} /* namespace */

extern "C" bool esp_ptr_in_dram(const void* address) {
    return address != external;
}

namespace {
TEST(EspAtomic, RejectsMalformedSpansBeforeClassification) {
    uint32_t word = 0;
    EXPECT_FALSE(nx_arch_atomic_storage(nullptr, sizeof(word)));
    EXPECT_FALSE(nx_arch_atomic_storage(&word, 0));
    EXPECT_FALSE(nx_arch_atomic_storage(&word, SIZE_MAX));
    EXPECT_FALSE(nx_arch_atomic_storage(reinterpret_cast<char*>(&word) + 1, 1));
}

TEST(EspAtomic, RejectsRequestStraddlingDramBeforePublication) {
    static nx_request_t request{};
    request.state = NX_REQUEST_ACTIVE;
    external = reinterpret_cast<const char*>(&request) + sizeof(request) - 1U;
    nx_request_initialize(&request);
    EXPECT_EQ(request.state, NX_REQUEST_ACTIVE);
    EXPECT_EQ(nx_request_state(&request), NX_REQUEST_QUARANTINED);
    EXPECT_EQ(nx_request_prepare(&request, 0), NX_ERROR_INVALID);
    nx_request_settle(&request, NX_SUCCESS, 7);
    EXPECT_EQ(request.state, NX_REQUEST_ACTIVE);
    nx_request_slot_t slot{};
    uint64_t epoch = 0;
    EXPECT_EQ(nx_request_slot_bind(&slot, &request, &epoch), NX_ERROR_INVALID);
    EXPECT_EQ(epoch, 0U);
    external = nullptr;
    nx_request_initialize(&request);
    EXPECT_EQ(nx_request_admit(&request, NX_REQUEST_ACTIVE), NX_SUCCESS);
    nx_request_settle(&request, NX_SUCCESS, 7);
    EXPECT_EQ(nx_request_state(&request), NX_REQUEST_SETTLED);
}

TEST(EspAtomic, RejectsExternalWordBeforeEveryAtomicAccess) {
    static uint32_t word = 1;
    uint32_t expected = 1;
    external = &word;
    EXPECT_DEATH(nx_atomic_u32_load_relaxed(&word), "");
    EXPECT_DEATH(nx_atomic_u32_store_relaxed(&word, 2), "");
    EXPECT_DEATH(nx_atomic_u32_fetch_add_acq_rel(&word, 3), "");
    EXPECT_DEATH(nx_atomic_u32_fetch_sub_acq_rel(&word, 3), "");
    EXPECT_DEATH(nx_atomic_u32_fetch_sub_release(&word, 3), "");
    EXPECT_DEATH(nx_atomic_u32_load_acquire(&word), "");
    EXPECT_DEATH(nx_atomic_u32_store_release(&word, 2), "");
    EXPECT_DEATH(nx_atomic_u32_fetch_add_release(&word, 3), "");
    EXPECT_DEATH(nx_atomic_u32_compare_exchange_acq_rel(&word, &expected, 2),
                 "");
    external = nullptr;
}

TEST(EspAtomic, InternalWordUpdatesUseOneSmpAtomicDomain) {
    uint32_t word = 0;
    auto add = [&] {
        for (unsigned i = 0; i < 10000; ++i) {
            nx_atomic_u32_fetch_add_acq_rel(&word, 1);
        }
    };
    std::thread other(add);
    add();
    other.join();
    uint32_t expected = 1;
    EXPECT_FALSE(nx_atomic_u32_compare_exchange_acq_rel(&word, &expected, 0));
    EXPECT_EQ(expected, 20000U);
}
} /* namespace */
