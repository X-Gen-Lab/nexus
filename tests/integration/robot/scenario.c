/**
 * \file            scenario.c
 * \brief           Observe the same product code using selected model faces
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/native/model.h"
#include "node.h"
#include <stdio.h>
#include <stdlib.h>

/** \brief Keep checks active even in a release build. */
#define REQUIRE(condition)                                                     \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "Scenario failed at line %d\n", __LINE__);         \
            return 1;                                                          \
        }                                                                      \
    } while (0)

/** \brief Inject one event, independently of the product admission policy. */
static nx_result_t send_event(robot_node_t* node, uint8_t value) {
    nx_result_t result = nx_native_uart_model_receive(node->console, value, 0U);
    return result == NX_SUCCESS ? robot_receive(node) : result;
}

/** \brief A normal reply requires two byte steps and the separate TC fact. */
static bool completed(robot_node_t* node) {
    return robot_service(node) == NX_ERROR_BUSY &&
           robot_service(node) == NX_ERROR_BUSY &&
           robot_service(node) == NX_SUCCESS && !node->pending &&
           nx_request_state(&node->request.base) == NX_REQUEST_SETTLED &&
           nx_native_gpio_model_output(node->status->port) ==
               node->status->mask;
}

/** \brief Check rejection, faults, retained ownership, recovery and close. */
int main(int argc, char** argv) {
    REQUIRE(argc == 3);
    const uint8_t accepted = (uint8_t)strtoul(argv[1], NULL, 10);
    const uint8_t rejected = (uint8_t)strtoul(argv[2], NULL, 10);
    static robot_node_t node;
    REQUIRE(nx_native_clock_configure(true, 100U) == NX_SUCCESS);
    REQUIRE(robot_open(&node) == NX_SUCCESS);
    REQUIRE(robot_receive(&node) == NX_ERROR_EMPTY);
    REQUIRE(robot_join(&node) == NX_ERROR_STATE);
    REQUIRE(robot_recover(&node) == NX_ERROR_STATE);
    REQUIRE(send_event(&node, rejected) == NX_ERROR_PERMISSION);
    REQUIRE(!node.pending &&
            nx_native_gpio_model_output(node.status->port) == 0U);
    REQUIRE(send_event(&node, accepted) == NX_SUCCESS);
    REQUIRE(robot_receive(&node) == NX_ERROR_BUSY);
    REQUIRE(nx_native_uart_model_receive(node.console, rejected, 0U) ==
            NX_SUCCESS);
    REQUIRE(robot_receive(&node) == NX_ERROR_BUSY);
    REQUIRE(node.reply[0] == accepted && completed(&node));
    REQUIRE(robot_receive(&node) == NX_ERROR_PERMISSION);
    REQUIRE(nx_native_gpio_model_output(node.status->port) == 0U);
    puts("rejected admitted serviced settled");
    nx_native_uart_model_fault(node.console, true, false);
    REQUIRE(send_event(&node, accepted) == NX_SUCCESS);
    REQUIRE(robot_service(&node) == NX_ERROR_IO && node.fault);
    REQUIRE(!node.pending &&
            nx_native_gpio_model_output(node.status->port) == 0U);
    REQUIRE(robot_receive(&node) == NX_ERROR_STATE);
    REQUIRE(robot_recover(&node) == NX_SUCCESS);
    puts("start-failure settled recovered");
    nx_native_uart_model_fault(node.console, false, true);
    REQUIRE(send_event(&node, accepted) == NX_SUCCESS);
    REQUIRE(robot_service(&node) == NX_ERROR_BUSY);
    REQUIRE(nx_native_clock_advance(20000U) == NX_SUCCESS);
    REQUIRE(robot_service(&node) == NX_ERROR_BUSY);
    REQUIRE(nx_request_state(&node.request.base) == NX_REQUEST_QUARANTINED);
    REQUIRE(node.pending && node.fault && node.reply[0] == accepted);
    nx_result_t untouched = NX_SUCCESS;
    size_t bytes = 10U;
    REQUIRE(nx_request_result(&node.request.base, &untouched, &bytes) ==
            NX_ERROR_BUSY);
    REQUIRE(untouched == NX_SUCCESS && bytes == 10U);
    REQUIRE(robot_recover(&node) == NX_ERROR_BUSY);
    REQUIRE(robot_receive(&node) == NX_ERROR_BUSY);
    REQUIRE(robot_service(&node) == NX_ERROR_BUSY);
    nx_native_uart_model_fault(node.console, false, false);
    REQUIRE(robot_service(&node) == NX_ERROR_TIMEOUT);
    REQUIRE(!node.pending && node.fault);
    REQUIRE(robot_recover(&node) == NX_SUCCESS);
    REQUIRE(send_event(&node, accepted) == NX_SUCCESS && completed(&node));
    puts("timeout drain quarantine recovered re-admitted");
    nx_native_uart_model_fault(node.console, false, true);
    REQUIRE(send_event(&node, accepted) == NX_SUCCESS);
    REQUIRE(robot_stop(&node) == NX_SUCCESS);
    REQUIRE(robot_receive(&node) == NX_ERROR_STATE);
    REQUIRE(robot_service(&node) == NX_ERROR_BUSY);
    REQUIRE(robot_join(&node) == NX_ERROR_BUSY && node.pending);
    nx_native_uart_model_fault(node.console, false, false);
    REQUIRE(robot_service(&node) == NX_ERROR_CANCELLED);
    REQUIRE(robot_join(&node) == NX_SUCCESS);
    REQUIRE(nx_native_clock_configure(false, 0U) == NX_SUCCESS);
    puts("stop closing cancelled joined");
    return 0;
}
