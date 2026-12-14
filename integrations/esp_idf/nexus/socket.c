/**
 * \file            socket.c
 * \brief           Nonblocking adapter for the SDK-owned socket stack.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/esp/socket.h"
#include <errno.h>
#include <limits.h>
#include <sys/socket.h>

static nx_result_t transfer(void* context, uint8_t* input,
                            const uint8_t* output, size_t bytes, size_t* count,
                            nx_time_us_t deadline) {
    if (count == NULL) {
        return NX_ERROR_INVALID;
    }
    *count = 0;
    if (context == NULL || *(int*)context < 0 ||
        deadline == NX_DEADLINE_NEVER ||
        (bytes != 0 && input == NULL && output == NULL)) {
        return NX_ERROR_INVALID;
    }
    if (bytes == 0) {
        return NX_SUCCESS;
    }
    if (nx_deadline_expired(deadline, nx_time_now_us())) {
        return NX_ERROR_TIMEOUT;
    }
    int fd = *(int*)context;
    size_t length = bytes > INT_MAX ? INT_MAX : bytes;
    int flags = MSG_DONTWAIT;
#ifdef MSG_NOSIGNAL
    flags |= MSG_NOSIGNAL;
#endif
    ssize_t result = output != NULL ? send(fd, output, length, flags)
                                    : recv(fd, input, length, MSG_DONTWAIT);
    if (result < 0) {
        int error = errno;
        return error == EAGAIN || error == EWOULDBLOCK ? NX_ERROR_BUSY
                                                       : NX_ERROR_IO;
    }
    if (result == 0 && output != NULL) {
        return NX_ERROR_IO;
    }
    *count = (size_t)result;
    return NX_SUCCESS;
}

static nx_result_t socket_write(void* context, const uint8_t* data,
                                size_t bytes, size_t* count,
                                nx_time_us_t deadline) {
    return transfer(context, NULL, data, bytes, count, deadline);
}

static nx_result_t socket_read(void* context, uint8_t* data, size_t bytes,
                               size_t* count, nx_time_us_t deadline) {
    return transfer(context, data, NULL, bytes, count, deadline);
}

nx_byte_stream_t nx_esp_socket_stream(int* descriptor) {
    static const nx_byte_stream_ops_t ops = {socket_write, socket_read};
    return (nx_byte_stream_t){&ops, descriptor};
}
