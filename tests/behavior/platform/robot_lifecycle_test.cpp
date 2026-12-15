/**
 * \file            robot_lifecycle_test.cpp
 * \brief           Robot ownership across startup and withdrawal faults.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-15
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "provider.h"
#include <gtest/gtest.h>
extern "C" {
#include "node.h"
int nx_robot_run(void);
int nx_robot_uart_only(void);
}

namespace {
bool reject_uart;
bool framing_error;
unsigned busy_releases;
unsigned release_calls;

/** \brief Restore the real generated assembly after every injection. */
class RobotLifecycle : public testing::Test {
  protected:
    nx_uart_ops_t unavailable_ops{};
    nx_uart_port_t unavailable{};
    robot_node_t node{};

    void SetUp() override {
        release_calls = 0U;
    }

    void TearDown() override {
        reject_uart = false;
        framing_error = false;
        busy_releases = 0U;
        EXPECT_EQ(nx_platform_stop(), NX_SUCCESS);
    }
};

TEST_F(RobotLifecycle, FailedStartupRetainsOnlyTheUnfinishedWithdrawal) {
    reject_uart = true;
    busy_releases = 2U;
    EXPECT_EQ(robot_open(&node), NX_ERROR_IO);
    EXPECT_EQ(node.startup.primary, NX_ERROR_IO);
    EXPECT_EQ(node.startup.cleanup, NX_ERROR_BUSY);
    EXPECT_NE(node.startup.remaining_effects, 0U);
    EXPECT_FALSE(nx_platform_ready());
    EXPECT_EQ(release_calls, 1U);
    EXPECT_EQ(robot_receive(&node), NX_ERROR_STATE);
    EXPECT_EQ(robot_join(&node), NX_ERROR_BUSY);
    EXPECT_EQ(release_calls, 2U);
    robot_node_t rejected{};
    EXPECT_EQ(robot_open(&rejected), NX_ERROR_STATE);
    EXPECT_NE(rejected.startup.remaining_effects, 0U);
    EXPECT_EQ(robot_join(&rejected), NX_ERROR_STATE);
    EXPECT_EQ(robot_join(&node), NX_SUCCESS);
    EXPECT_EQ(release_calls, 3U);
    EXPECT_EQ(node.startup.primary, NX_ERROR_IO);
    EXPECT_EQ(node.startup.cleanup, NX_ERROR_BUSY);
    EXPECT_EQ(robot_join(&node), NX_ERROR_STATE);
}

TEST_F(RobotLifecycle, CompletedRollbackLeavesNoStopObligation) {
    reject_uart = true;
    EXPECT_EQ(robot_open(&node), NX_ERROR_IO);
    EXPECT_EQ(node.startup.cleanup, NX_SUCCESS);
    EXPECT_EQ(node.startup.remaining_effects, 0U);
    EXPECT_EQ(robot_join(&node), NX_ERROR_STATE);
    EXPECT_EQ(release_calls, 1U);
}

TEST_F(RobotLifecycle, JoinRetrySkipsTheWithdrawnIndicator) {
    ASSERT_EQ(robot_open(&node), NX_SUCCESS);
    ASSERT_EQ(robot_stop(&node), NX_SUCCESS);
    busy_releases = 1U;
    ASSERT_EQ(robot_join(&node), NX_ERROR_BUSY);
    EXPECT_EQ(release_calls, 1U);
    EXPECT_EQ(robot_join(&node), NX_SUCCESS);
    EXPECT_EQ(release_calls, 2U);
}

TEST_F(RobotLifecycle, RejectedSecondNodeCannotStopTheOriginalOwner) {
    ASSERT_EQ(robot_open(&node), NX_SUCCESS);
    EXPECT_EQ(robot_open(&node), NX_ERROR_STATE);
    EXPECT_EQ(node.startup.primary, NX_SUCCESS);
    robot_node_t rejected{};
    EXPECT_EQ(robot_open(&rejected), NX_ERROR_STATE);
    EXPECT_NE(rejected.startup.remaining_effects, 0U);
    EXPECT_EQ(robot_receive(&rejected), NX_ERROR_STATE);
    EXPECT_EQ(robot_stop(&rejected), NX_ERROR_STATE);
    EXPECT_EQ(robot_join(&rejected), NX_ERROR_STATE);
    EXPECT_TRUE(nx_platform_ready());
    EXPECT_EQ(release_calls, 0U);
    EXPECT_EQ(robot_stop(&node), NX_SUCCESS);
    EXPECT_EQ(robot_join(&node), NX_SUCCESS);
}

TEST_F(RobotLifecycle, FailedDispatchCannotReleaseThePendingReply) {
    ASSERT_EQ(robot_open(&node), NX_SUCCESS);
    const auto* console = node.console;
    ASSERT_EQ(nx_native_uart_model_receive(console, 1U, 0U), NX_SUCCESS);
    ASSERT_EQ(robot_receive(&node), NX_SUCCESS);
    unavailable_ops = *console->ops;
    unavailable_ops.service = nullptr;
    unavailable = {&unavailable_ops, console->context};
    node.console = &unavailable;
    EXPECT_EQ(robot_service(&node), NX_ERROR_UNSUPPORTED);
    EXPECT_TRUE(node.fault);
    EXPECT_TRUE(node.pending);
    EXPECT_EQ(robot_recover(&node), NX_ERROR_BUSY);
    node.console = console;
    EXPECT_EQ(robot_stop(&node), NX_SUCCESS);
    EXPECT_EQ(robot_join(&node), NX_ERROR_BUSY);
    EXPECT_EQ(robot_service(&node), NX_ERROR_CANCELLED);
    EXPECT_FALSE(node.pending);
    EXPECT_EQ(robot_join(&node), NX_SUCCESS);
}

TEST_F(RobotLifecycle, EntryBoundsStopRetryAndReportsUnfinishedWork) {
    reject_uart = true;
    busy_releases = 3U;
    EXPECT_EQ(nx_robot_uart_only(), 3);
    EXPECT_EQ(release_calls, 3U);
}

TEST_F(RobotLifecycle, SuccessfulCleanupPreservesAnUnrecoveredEventFault) {
    framing_error = true;
    busy_releases = 1U;
    EXPECT_EQ(nx_robot_run(), 2);
    EXPECT_EQ(release_calls, 2U);
    EXPECT_FALSE(nx_platform_ready());
}

TEST_F(RobotLifecycle, MinimalReceiverAlsoRetriesItsOwnWithdrawal) {
    reject_uart = true;
    busy_releases = 2U;
    EXPECT_EQ(nx_robot_uart_only(), 1);
    EXPECT_EQ(release_calls, 3U);
    reject_uart = false;
    ASSERT_EQ(robot_open(&node), NX_SUCCESS);
    EXPECT_EQ(nx_robot_uart_only(), 1);
    EXPECT_TRUE(nx_platform_ready());
    EXPECT_EQ(robot_stop(&node), NX_SUCCESS);
    EXPECT_EQ(robot_join(&node), NX_SUCCESS);
}
} /* namespace */

/** \brief Simulate a late release acknowledgement after revoking GPIO. */
extern "C" nx_result_t nx_robot_gpio_stop(nx_native_gpio_state_t* state,
                                          uint32_t inactive) {
    ++release_calls;
    nx_result_t result = nx_native_gpio_stop_instance(state, inactive);
    if (busy_releases != 0U && result == NX_SUCCESS) {
        --busy_releases;
        return NX_ERROR_BUSY;
    }
    return result;
}

/** \brief A failed UART acquisition requires rollback of the first owner. */
extern "C" nx_result_t
nx_robot_uart_configure(nx_native_uart_state_t* state,
                        const nx_native_uart_config_t* config) {
    if (reject_uart) {
        return NX_ERROR_IO;
    }
    nx_result_t result = nx_native_uart_configure_instance(state, config);
    if (framing_error && result == NX_SUCCESS) {
        return nx_native_uart_receive_instance(state, 1U,
                                               NX_UART_EVENT_FRAMING);
    }
    return result;
}
