/**
 * \file            connect_test.cpp
 * \brief           Packet, reconnect, callback and resource rejection paths.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "esp_wifi.h"
#include "host/ble_hs.h"
#include "nexus/esp/connect.h"
#include <atomic>
#include <cstring>
#include <gtest/gtest.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

esp_event_base_t WIFI_EVENT = "wifi";
esp_event_base_t IP_EVENT = "ip";

namespace {
esp_event_handler_t callback;
std::thread worker;
std::atomic<bool> stop{false};
void* argument;
esp_err_t install_error;
esp_err_t remove_error;
bool low_memory;
int send_error;
os_mbuf packet;
int sent;
} /* namespace */

extern "C" nx_time_us_t nx_time_now_us(void) {
    return 10;
}

extern "C" esp_err_t
esp_event_handler_instance_register(esp_event_base_t base, int32_t id,
                                    esp_event_handler_t fn, void* arg,
                                    esp_event_handler_instance_t* instance) {
    EXPECT_EQ(ESP_EVENT_ANY_BASE, base);
    EXPECT_EQ(ESP_EVENT_ANY_ID, id);
    if (!install_error) {
        callback = fn;
        argument = arg;
        *instance = &callback;
    }
    return install_error;
}

extern "C" esp_err_t
esp_event_handler_instance_unregister(esp_event_base_t base, int32_t id,
                                      esp_event_handler_instance_t instance) {
    EXPECT_EQ(ESP_EVENT_ANY_BASE, base);
    EXPECT_EQ(ESP_EVENT_ANY_ID, id);
    EXPECT_EQ(&callback, instance);
    if (!remove_error) {
        if (worker.joinable()) {
            stop.store(true);
            worker.join();
        }
        callback = nullptr;
    }
    return remove_error;
}

extern "C" os_mbuf* ble_hs_mbuf_from_flat(const void* data, uint16_t length) {
    if (low_memory) {
        return nullptr;
    }
    std::memcpy(packet.data, data, length);
    return &packet;
}

extern "C" int ble_gatts_notify_custom(uint16_t connection, uint16_t attribute,
                                       os_mbuf* buffer) {
    EXPECT_EQ(7, connection);
    EXPECT_EQ(10, attribute);
    EXPECT_EQ(&packet, buffer);
    ++sent;
    return send_error;
}

TEST(Station, FailedRegistrationAndRetainedHandler) {
    install_error = ESP_ERR_NO_MEM;
    EXPECT_EQ(NX_ERROR_EXHAUSTED, nx_esp_station_attach());
    install_error = ESP_OK;
    ASSERT_EQ(NX_SUCCESS, nx_esp_station_attach());
    EXPECT_EQ(NX_ERROR_BUSY, nx_esp_station_attach());
    ASSERT_NE(nullptr, callback);
    callback(argument, IP_EVENT, IP_EVENT_STA_GOT_IP, nullptr);
    EXPECT_NE(0U, nx_esp_station_session());
    remove_error = -1;
    EXPECT_EQ(NX_ERROR_IO, nx_esp_station_detach());
    callback(argument, IP_EVENT, IP_EVENT_STA_GOT_IP, nullptr);
    EXPECT_EQ(0U, nx_esp_station_session());
    EXPECT_EQ(NX_ERROR_BUSY, nx_esp_station_attach());
    remove_error = ESP_OK;
    EXPECT_EQ(NX_SUCCESS, nx_esp_station_detach());
    EXPECT_EQ(nullptr, callback);
    EXPECT_EQ(NX_SUCCESS, nx_esp_station_detach());
}

TEST(Station, DatagramBoundsAndReconnect) {
    ASSERT_EQ(NX_SUCCESS, nx_esp_station_attach());
    ASSERT_NE(nullptr, callback);
    int pair[2];
    ASSERT_EQ(0, socketpair(AF_UNIX, SOCK_DGRAM, 0, pair));
    uint8_t bytes[2] = {42, 0};
    size_t count = 9;
    callback(argument, IP_EVENT, IP_EVENT_STA_GOT_IP, nullptr);
    uint32_t first = nx_esp_station_session();
    ASSERT_NE(0U, first);
    EXPECT_EQ(NX_ERROR_TIMEOUT, nx_esp_udp_send(first, pair[0], bytes, 2, 10));
    EXPECT_EQ(NX_ERROR_BUSY,
              nx_esp_udp_receive(first, pair[1], bytes, 2, &count, 11));
    EXPECT_EQ(0U, count);
    EXPECT_EQ(NX_SUCCESS, nx_esp_udp_send(first, pair[0], bytes, 2, 11));
    EXPECT_EQ(NX_ERROR_OVERFLOW,
              nx_esp_udp_receive(first, pair[1], bytes, 1, &count, 11));
    EXPECT_EQ(0U, count);
    EXPECT_EQ(NX_SUCCESS, nx_esp_udp_send(first, pair[0], bytes, 2, 11));
    EXPECT_EQ(NX_SUCCESS,
              nx_esp_udp_receive(first, pair[1], bytes, 2, &count, 11));
    EXPECT_EQ(2U, count);
    EXPECT_EQ(42, bytes[0]);
    callback(argument, WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, nullptr);
    EXPECT_EQ(0U, nx_esp_station_session());
    callback(argument, IP_EVENT, IP_EVENT_STA_GOT_IP, nullptr);
    EXPECT_NE(first, nx_esp_station_session());
    EXPECT_EQ(NX_ERROR_STATE, nx_esp_udp_send(first, pair[0], bytes, 2, 11));
    EXPECT_EQ(0, close(pair[0]));
    EXPECT_EQ(0, close(pair[1]));
    EXPECT_EQ(NX_SUCCESS, nx_esp_station_detach());
}

TEST(GattTransport, DisconnectRejectsStaleEpochAndReusedHandle) {
    nx_esp_gatt_t peer{};
    uint8_t byte = 9;
    ASSERT_EQ(NX_SUCCESS, nx_esp_gatt_open(&peer, 7, 10));
    uint32_t epoch = peer.epoch;
    EXPECT_EQ(NX_ERROR_BUSY, nx_esp_gatt_open(&peer, 7, 10));
    EXPECT_EQ(NX_ERROR_STATE, nx_esp_gatt_notify(&peer, epoch, &byte, 1));
    EXPECT_EQ(NX_SUCCESS, nx_esp_gatt_subscribe(&peer, epoch, true));
    EXPECT_EQ(NX_SUCCESS, nx_esp_gatt_close(&peer, epoch));
    EXPECT_EQ(NX_SUCCESS, nx_esp_gatt_open(&peer, 7, 10));
    EXPECT_EQ(NX_ERROR_STATE, nx_esp_gatt_subscribe(&peer, epoch, true));
    EXPECT_EQ(NX_ERROR_STATE, nx_esp_gatt_close(&peer, epoch));
    EXPECT_EQ(NX_ERROR_STATE, nx_esp_gatt_notify(&peer, epoch, &byte, 1));
    EXPECT_TRUE(peer.online);
    EXPECT_FALSE(peer.subscribed);
    ASSERT_EQ(NX_SUCCESS, nx_esp_gatt_close(&peer, peer.epoch));
    peer.epoch = UINT32_MAX;
    EXPECT_EQ(NX_ERROR_EXHAUSTED, nx_esp_gatt_open(&peer, 7, 10));
}

TEST(GattTransport, RejectsOversizeAndMapsNimbleBackpressure) {
    nx_esp_gatt_t peer{};
    uint8_t byte = 9;
    sent = 0;
    ASSERT_EQ(NX_SUCCESS, nx_esp_gatt_open(&peer, 7, 10));
    ASSERT_EQ(NX_SUCCESS, nx_esp_gatt_subscribe(&peer, peer.epoch, true));
    EXPECT_EQ(NX_ERROR_INVALID,
              nx_esp_gatt_notify(&peer, peer.epoch, &byte, 21));
    low_memory = true;
    EXPECT_EQ(NX_ERROR_BUSY, nx_esp_gatt_notify(&peer, peer.epoch, &byte, 1));
    low_memory = false;
    EXPECT_EQ(0, sent);
    send_error = BLE_HS_ENOMEM;
    EXPECT_EQ(NX_ERROR_BUSY, nx_esp_gatt_notify(&peer, peer.epoch, &byte, 1));
    send_error = BLE_HS_ENOTCONN;
    EXPECT_EQ(NX_ERROR_STATE, nx_esp_gatt_notify(&peer, peer.epoch, &byte, 1));
    send_error = 0;
    EXPECT_EQ(NX_SUCCESS, nx_esp_gatt_notify(&peer, peer.epoch, &byte, 1));
    byte = 0;
    EXPECT_EQ(9, packet.data[0]);
    EXPECT_EQ(3, sent);
}

TEST(Station, LoopPublishesDuringObservationAndStopsBeforeReuse) {
    ASSERT_EQ(NX_SUCCESS, nx_esp_station_attach());
    ASSERT_NE(nullptr, callback);
    stop.store(false);
    std::atomic<bool> published{false};
    worker = std::thread([&published] {
        while (!stop.load()) {
            callback(argument, IP_EVENT, IP_EVENT_STA_GOT_IP, nullptr);
            published.store(true);
            callback(argument, IP_EVENT, IP_EVENT_STA_LOST_IP, nullptr);
        }
    });
    while (!published.load()) {
        std::this_thread::yield();
    }
    for (unsigned i = 0; i < 10000; ++i) {
        uint32_t sample = nx_esp_station_session();
        EXPECT_TRUE(sample == 0U || (sample & 1U) == 1U);
    }
    EXPECT_EQ(NX_SUCCESS, nx_esp_station_detach());
    if (worker.joinable()) {
        stop.store(true);
        worker.join();
        FAIL() << "event handler not revoked";
    }
    EXPECT_EQ(0U, nx_esp_station_session());
    ASSERT_EQ(NX_SUCCESS, nx_esp_station_attach());
    EXPECT_EQ(0U, nx_esp_station_session());
    EXPECT_EQ(NX_SUCCESS, nx_esp_station_detach());
}
