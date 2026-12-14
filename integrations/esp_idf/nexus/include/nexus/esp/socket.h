/**
 * \file            socket.h
 * \brief           Borrow an application-owned connected TCP socket.
 * \author          Nexus Team
 */
#ifndef NEXUS_ESP_SOCKET_H
#define NEXUS_ESP_SOCKET_H
#include "nexus/network/byte_stream.h"
#ifdef __cplusplus
extern "C" {
#endif

/** \brief Serialized task-only view. Owner keeps the descriptor open and
 *         stable until all stream users have stopped. Uses Core deadlines.
 */
nx_byte_stream_t nx_esp_socket_stream(int* descriptor);

#ifdef __cplusplus
}
#endif
#endif
