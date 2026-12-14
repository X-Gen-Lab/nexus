/**
 * \file            socket_test.cpp
 * \brief           Exercise nonblocking transport with a real socket pair.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/esp/socket.h"
#include <gtest/gtest.h>
#include <sys/socket.h>
#include <unistd.h>

extern "C" nx_time_us_t nx_time_now_us(void) {
    return 10;
}

TEST(HostedSocket, BusyDeadlinePartialReadAndOrderlyClose) {
    int pair[2];
    ASSERT_EQ(0, socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    auto stream = nx_esp_socket_stream(&pair[0]);
    uint8_t data[2] = {42, 0};
    size_t count = 99;
    EXPECT_EQ(NX_ERROR_BUSY,
              stream.ops->read(stream.context, data, 2, &count, 11));
    EXPECT_EQ(0U, count);
    EXPECT_EQ(NX_ERROR_TIMEOUT,
              stream.ops->write(stream.context, data, 2, &count, 10));
    EXPECT_EQ(NX_ERROR_INVALID, stream.ops->read(stream.context, data, 1,
                                                 &count, NX_DEADLINE_NEVER));
    EXPECT_EQ(NX_SUCCESS,
              stream.ops->write(stream.context, data, 1, &count, 11));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(1, recv(pair[1], data, 2, MSG_DONTWAIT));
    EXPECT_EQ(1, send(pair[1], data, 1, 0));
    EXPECT_EQ(NX_SUCCESS,
              stream.ops->read(stream.context, data, 2, &count, 11));
    EXPECT_EQ(1U, count);
    EXPECT_EQ(42, data[0]);
    EXPECT_EQ(0, close(pair[1]));
    EXPECT_EQ(NX_SUCCESS,
              stream.ops->read(stream.context, data, 2, &count, 11));
    EXPECT_EQ(0U, count);
    EXPECT_EQ(0, close(pair[0]));
    EXPECT_EQ(NX_ERROR_IO,
              stream.ops->read(stream.context, data, 1, &count, 11));
    EXPECT_EQ(NX_SUCCESS,
              stream.ops->read(stream.context, nullptr, 0, &count, 11));
}
