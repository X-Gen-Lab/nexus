/**
 * \file            gatt.c
 * \brief           One NimBLE host executor per peer, copied notifications.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "host/ble_hs.h"
#include "nexus/esp/connect.h"

nx_result_t nx_esp_gatt_open(nx_esp_gatt_t* peer, uint16_t connection,
                             uint16_t attribute) {
    if (peer == NULL || connection == BLE_HS_CONN_HANDLE_NONE ||
        attribute == 0U) {
        return NX_ERROR_INVALID;
    }
    if (peer->online) {
        return NX_ERROR_BUSY;
    }
    if (peer->epoch == UINT32_MAX) {
        return NX_ERROR_EXHAUSTED;
    }
    ++peer->epoch;
    peer->connection = connection;
    peer->attribute = attribute;
    peer->subscribed = false;
    peer->online = true;
    return NX_SUCCESS;
}

nx_result_t nx_esp_gatt_subscribe(nx_esp_gatt_t* peer, uint32_t epoch,
                                  bool enabled) {
    if (peer == NULL) {
        return NX_ERROR_INVALID;
    }
    if (!peer->online || peer->epoch != epoch) {
        return NX_ERROR_STATE;
    }
    peer->subscribed = enabled;
    return NX_SUCCESS;
}

nx_result_t nx_esp_gatt_notify(const nx_esp_gatt_t* peer, uint32_t epoch,
                               const uint8_t* data, size_t length) {
    if (peer == NULL || data == NULL || length == 0U || length > 20U) {
        return NX_ERROR_INVALID;
    }
    if (!peer->online || peer->epoch != epoch || !peer->subscribed) {
        return NX_ERROR_STATE;
    }
    struct os_mbuf* packet = ble_hs_mbuf_from_flat(data, (uint16_t)length);
    if (packet == NULL) {
        return NX_ERROR_BUSY;
    }
    /* NimBLE consumes the packet on every return, including failures. */
    int error =
        ble_gatts_notify_custom(peer->connection, peer->attribute, packet);
    if (error == BLE_HS_ENOMEM || error == BLE_HS_EAGAIN ||
        error == BLE_HS_EBUSY) {
        return NX_ERROR_BUSY;
    }
    if (error == BLE_HS_ENOTCONN) {
        return NX_ERROR_STATE;
    }
    return error == 0 ? NX_SUCCESS : NX_ERROR_IO;
}

nx_result_t nx_esp_gatt_close(nx_esp_gatt_t* peer, uint32_t epoch) {
    nx_result_t result = nx_esp_gatt_subscribe(peer, epoch, false);
    if (result == NX_SUCCESS) {
        peer->online = false;
    }
    return result;
}
