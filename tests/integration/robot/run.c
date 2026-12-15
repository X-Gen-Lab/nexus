/**
 * \file            run.c
 * \brief           Bare-metal owner with one bounded operation per turn
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "node.h"

/* The host fault test gives this entry a separate C symbol. */
int main(void);

/** \brief Retry a busy withdrawal once, preserving the node on failure. */
static int finish(robot_node_t* node, int failure) {
    nx_result_t joined = robot_join(node);
    if (joined == NX_ERROR_BUSY && !node->pending) {
        joined = robot_join(node);
    }
    return joined == NX_SUCCESS ? failure : 3;
}

/** \brief Poll one command at a time and close admission on a transport fault.
 */
int main(void) {
    static robot_node_t node;
    if (robot_open(&node) != NX_SUCCESS) {
        return node.phase == ROBOT_RELEASING ? finish(&node, 1) : 1;
    }
    for (;;) {
        nx_result_t result =
            node.pending ? robot_service(&node) : robot_receive(&node);
        if (node.pending && result != NX_SUCCESS && result != NX_ERROR_BUSY) {
            break;
        }
        if (node.fault && !node.pending) {
            if (result != NX_ERROR_TIMEOUT ||
                robot_recover(&node) != NX_SUCCESS) {
                break;
            }
        }
    }
    if (robot_stop(&node) != NX_SUCCESS) {
        return 3;
    }
    if (node.pending) {
        (void)robot_service(&node);
    }
    return finish(&node, 2);
}
