/**
 * \file            run.c
 * \brief           Bare-metal owner with one bounded operation per turn
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "node.h"

/** \brief Poll one command at a time and close admission on a transport fault.
 */
int main(void) {
    static robot_node_t node;
    if (robot_open(&node) != NX_SUCCESS) {
        return 1;
    }
    for (;;) {
        nx_result_t result =
            node.pending ? robot_service(&node) : robot_receive(&node);
        if (node.fault && !node.pending) {
            if (result != NX_ERROR_TIMEOUT ||
                robot_recover(&node) != NX_SUCCESS) {
                break;
            }
        }
    }
    nx_result_t stopped = robot_stop(&node);
    nx_result_t joined = robot_join(&node);
    return stopped == NX_SUCCESS && joined == NX_SUCCESS ? 0 : 2;
}
