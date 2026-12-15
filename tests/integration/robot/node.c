/**
 * \file            node.c
 * \brief           One executor owns admission, reply storage and shutdown
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "node.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

/** \brief Latch transport or indicator failures until explicit recovery. */
static nx_result_t fault(robot_node_t* node, nx_result_t reason) {
    node->fault = true;
    nx_result_t dark = nx_gpio_signal_write(node->status, false);
    return dark == NX_SUCCESS ? reason : dark;
}

/** \brief Establish an inactive indicator before opening admission. */
nx_result_t robot_open(robot_node_t* node) {
    if (node->phase != ROBOT_FRESH) {
        return NX_ERROR_STATE;
    }
    node->phase = ROBOT_CLOSED;
    node->status = nx_factory_gpio_signal_ref(NX_GPIO_REF_STATUS);
    node->console = nx_factory_uart_ref(NX_UART_REF_CONSOLE);
    if (node->status == NULL || node->console == NULL) {
        return NX_ERROR_INVALID;
    }
    nx_platform_diagnostic_t diagnostic = {0};
    node->startup = nx_platform_start_diagnosed(&diagnostic);
    if (node->startup.primary != NX_SUCCESS) {
        /* A refused restart can report another owner's live effects. */
        if (diagnostic.phase != NX_PLATFORM_PHASE_NONE &&
            diagnostic.phase != NX_PLATFORM_PHASE_CONTEXT &&
            (node->startup.cleanup != NX_SUCCESS ||
             node->startup.remaining_effects != 0U)) {
            node->phase = ROBOT_RELEASING;
        }
        return node->startup.primary;
    }
    nx_request_initialize(&node->request.base);
    nx_result_t result = nx_gpio_signal_write(node->status, false);
    node->phase = result == NX_SUCCESS ? ROBOT_ACTIVE : ROBOT_RELEASING;
    return result;
}

/** \brief Read one command only when the reply slot is available. */
nx_result_t robot_receive(robot_node_t* node) {
    if (node->phase != ROBOT_ACTIVE) {
        return NX_ERROR_STATE;
    }
    if (node->pending) {
        return NX_ERROR_BUSY;
    }
    if (node->fault) {
        return NX_ERROR_STATE;
    }
    nx_uart_rx_event_t event;
    size_t count = 0;
    nx_result_t result =
        nx_uart_port_read_events(node->console, &event, 1U, &count);
    if (result == NX_ERROR_EMPTY) {
        return result;
    }
    if (result != NX_SUCCESS || count != 1U || event.flags != 0U) {
        return fault(node, result == NX_SUCCESS ? NX_ERROR_IO : result);
    }
    result = nx_gpio_signal_write(node->status, false);
    if (result != NX_SUCCESS) {
        return fault(node, result);
    }
    if (!robot_permits(event.byte)) {
        return NX_ERROR_PERMISSION;
    }
    nx_time_us_t deadline;
    result = nx_deadline_finite_after(nx_time_now_us(), 20000U, &deadline);
    if (result != NX_SUCCESS) {
        return fault(node, result);
    }
    node->reply[0] = event.byte;
    node->reply[1] = '\n';
    result = nx_uart_tx_prepare(&node->request, node->reply,
                                sizeof(node->reply), deadline);
    if (result == NX_SUCCESS) {
        result = nx_uart_port_submit(node->console, &node->request);
    }
    node->pending = result == NX_SUCCESS;
    return node->pending ? NX_SUCCESS : fault(node, result);
}

/** \brief A deadline or failed drain never transfers ownership to this node. */
nx_result_t robot_service(robot_node_t* node) {
    if (!node->pending) {
        return NX_ERROR_EMPTY;
    }
    nx_result_t dispatched = nx_uart_port_service(node->console);
    nx_result_t terminal;
    size_t bytes;
    nx_result_t result =
        nx_request_result(&node->request.base, &terminal, &bytes);
    if (dispatched != NX_SUCCESS) {
        node->pending = result != NX_SUCCESS;
        return fault(node, dispatched);
    }
    if (result != NX_SUCCESS) {
        if (nx_request_state(&node->request.base) == NX_REQUEST_QUARANTINED) {
            node->fault = true;
        }
        return result;
    }
    node->pending = false;
    if (terminal != NX_SUCCESS || bytes != sizeof(node->reply)) {
        return fault(node, terminal == NX_SUCCESS ? NX_ERROR_IO : terminal);
    }
    result = nx_gpio_signal_write(node->status,
                                  node->phase == ROBOT_ACTIVE && !node->fault);
    return result == NX_SUCCESS ? result : fault(node, result);
}

/** \brief Recovery only clears the application latch after proven release. */
nx_result_t robot_recover(robot_node_t* node) {
    if (node->pending) {
        return NX_ERROR_BUSY;
    }
    if (!node->fault || node->phase != ROBOT_ACTIVE) {
        return NX_ERROR_STATE;
    }
    nx_result_t result = nx_gpio_signal_write(node->status, false);
    node->fault = result != NX_SUCCESS;
    return result;
}

/** \brief A successful cancel still retains the reply through service. */
nx_result_t robot_stop(robot_node_t* node) {
    if (node->phase != ROBOT_ACTIVE && node->phase != ROBOT_CLOSING) {
        return NX_ERROR_STATE;
    }
    node->phase = ROBOT_CLOSING;
    return node->pending ? nx_uart_port_cancel(node->console, &node->request)
                         : NX_SUCCESS;
}

/** \brief Stop the platform only after all application borrows have ended. */
nx_result_t robot_join(robot_node_t* node) {
    if (node->phase != ROBOT_CLOSING && node->phase != ROBOT_RELEASING) {
        return NX_ERROR_STATE;
    }
    if (node->pending) {
        return NX_ERROR_BUSY;
    }
    if (node->phase == ROBOT_CLOSING) {
        nx_result_t dark = nx_gpio_signal_write(node->status, false);
        if (dark != NX_SUCCESS) {
            return dark;
        }
        node->phase = ROBOT_RELEASING;
    }
    nx_result_t result = nx_platform_stop();
    if (result == NX_SUCCESS) {
        node->phase = ROBOT_CLOSED;
    }
    return result;
}
