/**
 * \file            node.h
 * \brief           Product-owned telemetry and command admission state
 * \author          Nexus Team
 */
#ifndef ROBOT_NODE_H
#define ROBOT_NODE_H

#include "nexus/io/gpio.h"
#include "nexus/io/uart.h"
#include "nexus/platform/lifecycle.h"

/** \brief CLOSING permits final GPIO access. RELEASING retries only stop. */
typedef enum {
    ROBOT_FRESH,
    ROBOT_ACTIVE,
    ROBOT_CLOSING,
    ROBOT_RELEASING,
    ROBOT_CLOSED
} robot_phase_t;

/** \brief Zero-initialized once, owned by one executor through join. */
typedef struct {
    const nx_gpio_signal_t* status;
    const nx_uart_port_t* console;
    nx_uart_tx_request_t request;
    nx_platform_start_result_t startup;
    uint8_t reply[2];
    bool pending;
    bool fault;
    robot_phase_t phase;
} robot_node_t;

/**
 * \brief Open once on fresh zeroed storage under the lifecycle owner.
 * \note Save the primary error and inspect startup for rollback details.
 *       On failure only ROBOT_RELEASING requires robot_join retries.
 */
nx_result_t robot_open(robot_node_t* node);

/** \brief Accept at most one in-range event with a finite reply deadline. */
nx_result_t robot_receive(robot_node_t* node);

/** \brief Poll once, retaining storage until the provider publishes settlement.
 */
nx_result_t robot_service(robot_node_t* node);

/** \brief Clear a latched fault only after drain has been proved. */
nx_result_t robot_recover(robot_node_t* node);

/** \brief Close admission and request cancellation without releasing storage.
 */
nx_result_t robot_stop(robot_node_t* node);

/** \brief Keep node and reply live until settlement and successful join.
 *  \note Retry incomplete withdrawal without touching a released port.
 */
nx_result_t robot_join(robot_node_t* node);

/** \brief Select this node's accepted telemetry or command range. */
bool robot_permits(uint8_t value);

#endif
