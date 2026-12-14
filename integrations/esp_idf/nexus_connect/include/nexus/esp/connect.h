/**
 * \file            connect.h
 * \brief           Wi-Fi session admission and single-peer GATT packets.
 * \author          Nexus Team
 */
#ifndef NEXUS_ESP_CONNECT_H
#define NEXUS_ESP_CONNECT_H
#include "nexus/core/time.h"
#ifdef __cplusplus
extern "C" {
#endif

/**
 * \brief Subscribe before starting the single application station.
 * \note One task owns attachment, all descriptor use and detachment. The
 *       default loop and network stack outlive the subscription. Drain old
 *       Wi-Fi events before attaching. No networking task is created.
 */
nx_result_t nx_esp_station_attach(void);
/** \brief Stop admission and revoke the handler. Retry failures in place. */
nx_result_t nx_esp_station_detach(void);
/** \brief Zero when offline. Capture before connecting, discard on change. */
uint32_t nx_esp_station_session(void);
/**
 * \brief Send one connected IPv4 datagram without retaining data.
 * \note Application owns the connected UDP descriptor and closes on session
 *       change. BUSY accepts nothing. Deadline uses Core monotonic time.
 */
nx_result_t nx_esp_udp_send(uint32_t session, int fd, const uint8_t* data,
                            size_t length, nx_time_us_t deadline);
/**
 * \brief Read one datagram. OVERFLOW consumes it and invalidates the prefix.
 * \note Count is disjoint from the buffer. No buffer survives a call.
 */
nx_result_t nx_esp_udp_receive(uint32_t session, int fd, uint8_t* data,
                               size_t capacity, size_t* count,
                               nx_time_us_t deadline);

/** \brief Single host-task peer. Start zeroed. Do not copy while active. */
typedef struct {
    uint32_t epoch;
    uint16_t connection;
    uint16_t attribute;
    bool online;
    bool subscribed;
} nx_esp_gatt_t;

/** \brief Bind a characteristic after successful GAP connection. */
nx_result_t nx_esp_gatt_open(nx_esp_gatt_t* peer, uint16_t connection,
                             uint16_t attribute);
/** \brief Accept the CCCD state for this connection epoch only. */
nx_result_t nx_esp_gatt_subscribe(nx_esp_gatt_t* peer, uint32_t epoch,
                                  bool enabled);
/**
 * \brief Copy 1..20 bytes to a NimBLE notification on the host task.
 * \note Caller supplies the epoch observed at admission. No delivery
 *       guarantee. On BUSY only the caller can decide to retry.
 */
nx_result_t nx_esp_gatt_notify(const nx_esp_gatt_t* peer, uint32_t epoch,
                               const uint8_t* data, size_t length);
/** \brief Revoke a session on GAP disconnect or host reset. */
nx_result_t nx_esp_gatt_close(nx_esp_gatt_t* peer, uint32_t epoch);

#ifdef __cplusplus
}
#endif
#endif
