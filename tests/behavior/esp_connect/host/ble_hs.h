/**
 * \file            ble_hs.h
 * \brief           NimBLE packet boundary.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_BLE_HS_H
#define NEXUS_TEST_BLE_HS_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
enum {
    BLE_HS_ENOTCONN = 7,
    BLE_HS_ENOMEM = 6,
    BLE_HS_EAGAIN = 1,
    BLE_HS_EBUSY = 15
};
#define BLE_HS_CONN_HANDLE_NONE UINT16_MAX
struct os_mbuf {
    uint8_t data[20];
};
struct os_mbuf* ble_hs_mbuf_from_flat(const void* data, uint16_t bytes);
int ble_gatts_notify_custom(uint16_t connection, uint16_t attribute,
                            struct os_mbuf* packet);
#ifdef __cplusplus
}
#endif
#endif
