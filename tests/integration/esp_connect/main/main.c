/**
 * \file            main.c
 * \brief           Provisioned station and optional NimBLE reference session.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nexus/esp/connect.h"
#include "nexus/esp/socket.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <errno.h>
#include <fcntl.h>

void run_ble_reference(void);

static const char* const tag = "nx_connect";

static nx_result_t wait_connection(int fd, uint32_t session,
                                   nx_time_us_t deadline) {
    while (session == nx_esp_station_session() &&
           !nx_deadline_expired(deadline, nx_time_now_us())) {
        struct timeval wait = {.tv_usec = 10000};
        fd_set writable;
        FD_ZERO(&writable);
        FD_SET(fd, &writable);
        int ready = select(fd + 1, NULL, &writable, NULL, &wait);
        if (ready < 0) {
            return NX_ERROR_IO;
        }
        if (ready > 0) {
            int error = 0;
            socklen_t length = sizeof(error);
            return getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) == 0 &&
                           error == 0
                       ? NX_SUCCESS
                       : NX_ERROR_IO;
        }
    }
    return session == nx_esp_station_session() ? NX_ERROR_TIMEOUT
                                               : NX_ERROR_STATE;
}

static nx_result_t echo(int fd, uint32_t session, bool udp,
                        const struct sockaddr_in* address) {
    nx_time_us_t deadline = nx_deadline_after(nx_time_now_us(), 3000000U);
    if (fcntl(fd, F_SETFL, O_NONBLOCK) < 0) {
        return NX_ERROR_IO;
    }
    if (connect(fd, (const struct sockaddr*)address, sizeof(*address)) != 0) {
        if (errno != EINPROGRESS) {
            return NX_ERROR_IO;
        }
        nx_result_t result = wait_connection(fd, session, deadline);
        if (result != NX_SUCCESS) {
            return result;
        }
    }
    const uint8_t probe = 0xa5;
    uint8_t reply = 0;
    bool sent = false;
    nx_byte_stream_t stream = nx_esp_socket_stream(&fd);
    while (session == nx_esp_station_session()) {
        nx_result_t result;
        size_t count = 0;
        if (!sent) {
            result = udp ? nx_esp_udp_send(session, fd, &probe, 1, deadline)
                         : stream.ops->write(stream.context, &probe, 1, &count,
                                             deadline);
            sent = result == NX_SUCCESS;
        } else {
            result = udp ? nx_esp_udp_receive(session, fd, &reply, 1, &count,
                                              deadline)
                         : stream.ops->read(stream.context, &reply, 1, &count,
                                            deadline);
            if (result == NX_SUCCESS) {
                return count == 1 && reply == probe ? NX_SUCCESS : NX_ERROR_IO;
            }
        }
        if (result == NX_ERROR_BUSY) {
            vTaskDelay(1);
        } else if (result != NX_SUCCESS) {
            return result;
        }
    }
    return NX_ERROR_STATE;
}

static void exchange(const struct sockaddr_in* address) {
    nx_time_us_t deadline = nx_deadline_after(nx_time_now_us(), 15000000U);
    while (nx_esp_station_session() == 0U) {
        if (nx_deadline_expired(deadline, nx_time_now_us())) {
            ESP_LOGE(tag, "station timeout");
            return;
        }
        vTaskDelay(1);
    }
    uint32_t session = nx_esp_station_session();
    for (int i = 0;
         i < 2 && session != 0U && nx_esp_station_session() == session; ++i) {
        int fd = socket(AF_INET, i == 0 ? SOCK_DGRAM : SOCK_STREAM, 0);
        if (fd < 0) {
            ESP_LOGE(tag, "socket errno=%d", errno);
            return;
        }
        nx_result_t result = echo(fd, session, i == 0, address);
        ESP_LOGI(tag, "%s echo result=%d", i == 0 ? "UDP" : "TCP", (int)result);
        if (close(fd) != 0) {
            ESP_LOGE(tag, "close errno=%d", errno);
            return;
        }
    }
}

/* The reference app owns the IDF station, loop and sockets. It consumes
 * an existing station profile without accepting or logging credentials.
 */
static void run_station(const struct sockaddr_in* address) {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_t* station = esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(station != NULL ? ESP_OK : ESP_ERR_NO_MEM);
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&config));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    if (nx_esp_station_attach() == NX_SUCCESS) {
        esp_err_t status = esp_wifi_start();
        if (status == ESP_OK) {
            status = esp_wifi_connect();
            if (status == ESP_OK) {
                exchange(address);
            }
            ESP_ERROR_CHECK(esp_wifi_stop());
        }
        ESP_LOGI(tag, "station request=%d", (int)status);
        ESP_ERROR_CHECK(nx_esp_station_detach() == NX_SUCCESS ? ESP_OK
                                                              : ESP_FAIL);
    } else {
        ESP_LOGE(tag, "subscription failed");
    }
    ESP_ERROR_CHECK(esp_wifi_deinit());
    esp_netif_destroy_default_wifi(station);
    ESP_ERROR_CHECK(esp_event_loop_delete_default());
}

void app_main(void) {
    ESP_ERROR_CHECK(nvs_flash_init());
    nvs_handle_t settings;
    if (nvs_open("nx_demo", NVS_READONLY, &settings) != ESP_OK) {
        ESP_LOGI(tag, "reference disabled");
        return;
    }
    uint8_t ble = 0;
    uint16_t port = 0;
    char peer[16];
    size_t length = sizeof(peer);
    struct sockaddr_in address = {.sin_family = AF_INET};
    bool wifi = nvs_get_str(settings, "peer", peer, &length) == ESP_OK &&
                nvs_get_u16(settings, "port", &port) == ESP_OK && port > 0 &&
                inet_pton(AF_INET, peer, &address.sin_addr) == 1;
    bool enabled = nvs_get_u8(settings, "ble", &ble) == ESP_OK && ble == 1;
    nvs_close(settings);
    if (wifi) {
        address.sin_port = htons(port);
        run_station(&address);
    }
    if (enabled) {
        run_ble_reference();
    }
}
