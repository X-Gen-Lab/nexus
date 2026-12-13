/**
 * \file            station.c
 * \brief           One event-loop publisher and one application task owner.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "esp_event.h"
#include "esp_wifi.h"
#include "nexus/esp/connect.h"
#include <errno.h>
#include <sys/socket.h>

static esp_event_handler_instance_t subscription;
static bool closing;
static uint32_t generation;

/* Only the default loop writes while registered. A fresh address invalidates
 * earlier sockets even if the link never emitted a disconnect notification.
 * Odd generations admit packets. Retire before wrapping into an old token.
 */
static void observe(void* context, esp_event_base_t base, int32_t id,
                    void* event) {
    (void)context;
    (void)event;
    uint32_t current = __atomic_load_n(&generation, __ATOMIC_RELAXED);
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        current =
            current >= UINT32_MAX - 2U ? UINT32_MAX - 1U : (current + 1U) | 1U;
    } else if ((base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) ||
               (base == WIFI_EVENT && (id == WIFI_EVENT_STA_STOP ||
                                       id == WIFI_EVENT_STA_DISCONNECTED))) {
        current += current & 1U;
    } else {
        return;
    }
    __atomic_store_n(&generation, current, __ATOMIC_RELEASE);
}

nx_result_t nx_esp_station_attach(void) {
    if (subscription != NULL) {
        return NX_ERROR_BUSY;
    }
    if (__atomic_load_n(&generation, __ATOMIC_RELAXED) == UINT32_MAX - 1U) {
        return NX_ERROR_EXHAUSTED;
    }
    esp_event_handler_instance_t instance = NULL;
    esp_err_t error = esp_event_handler_instance_register(
        ESP_EVENT_ANY_BASE, ESP_EVENT_ANY_ID, observe, NULL, &instance);
    if (error != ESP_OK) {
        return error == ESP_ERR_NO_MEM ? NX_ERROR_EXHAUSTED : NX_ERROR_IO;
    }
    subscription = instance;
    closing = false;
    return NX_SUCCESS;
}

nx_result_t nx_esp_station_detach(void) {
    if (subscription == NULL) {
        return NX_SUCCESS;
    }
    closing = true;
    if (esp_event_handler_instance_unregister(
            ESP_EVENT_ANY_BASE, ESP_EVENT_ANY_ID, subscription) != ESP_OK) {
        return NX_ERROR_IO;
    }
    /* Unregister runs under the loop mutex, outside the callback task.
     * All old publications are finished before invalidating the session.
     */
    subscription = NULL;
    uint32_t current = __atomic_load_n(&generation, __ATOMIC_RELAXED);
    __atomic_store_n(&generation, current + (current & 1U), __ATOMIC_RELEASE);
    return NX_SUCCESS;
}

uint32_t nx_esp_station_session(void) {
    uint32_t current = __atomic_load_n(&generation, __ATOMIC_ACQUIRE);
    return subscription != NULL && !closing && (current & 1U) != 0 ? current
                                                                   : 0U;
}

static nx_result_t admit(uint32_t session, int fd, const uint8_t* data,
                         size_t size, nx_time_us_t deadline) {
    if (fd < 0 || data == NULL || size == 0U || size > 65507U ||
        deadline == NX_DEADLINE_NEVER) {
        return NX_ERROR_INVALID;
    }
    if (session == 0U || nx_esp_station_session() != session) {
        return NX_ERROR_STATE;
    }
    return nx_deadline_expired(deadline, nx_time_now_us()) ? NX_ERROR_TIMEOUT
                                                           : NX_SUCCESS;
}

static nx_result_t socket_error(int code) {
    return code == EAGAIN || code == EWOULDBLOCK || code == ENOBUFS ||
                   code == ENOMEM
               ? NX_ERROR_BUSY
               : NX_ERROR_IO;
}

nx_result_t nx_esp_udp_send(uint32_t session, int fd, const uint8_t* data,
                            size_t length, nx_time_us_t deadline) {
    nx_result_t result = admit(session, fd, data, length, deadline);
    if (result != NX_SUCCESS) {
        return result;
    }
    ssize_t bytes = send(fd, data, length, MSG_DONTWAIT);
    if (bytes < 0) {
        return socket_error(errno);
    }
    return (size_t)bytes == length ? NX_SUCCESS : NX_ERROR_IO;
}

nx_result_t nx_esp_udp_receive(uint32_t session, int fd, uint8_t* data,
                               size_t capacity, size_t* count,
                               nx_time_us_t deadline) {
    if (count == NULL) {
        return NX_ERROR_INVALID;
    }
    *count = 0;
    nx_result_t result = admit(session, fd, data, capacity, deadline);
    if (result != NX_SUCCESS) {
        return result;
    }
    struct iovec iov = {.iov_base = data, .iov_len = capacity};
    struct msghdr message = {.msg_iov = &iov, .msg_iovlen = 1};
    ssize_t bytes = recvmsg(fd, &message, MSG_DONTWAIT);
    if (bytes < 0) {
        return socket_error(errno);
    }
    if ((message.msg_flags & MSG_TRUNC) != 0 || (size_t)bytes > capacity) {
        return NX_ERROR_OVERFLOW;
    }
    *count = (size_t)bytes;
    return NX_SUCCESS;
}
