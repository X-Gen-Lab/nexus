/**
 * \file            ble.c
 * \brief           Single-host write and notify loopback for an isolated lab.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nexus/esp/connect.h"
#include "nexus/os/esp_idf.h"
#include "nexus/os/storage.h"
#include "nimble/nimble_port.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

void run_ble_reference(void);

static nx_esp_gatt_t peer;
static uint16_t value;
static const ble_uuid128_t service_id =
    BLE_UUID128_INIT(0x00, 0x9d, 0x8a, 0xb2, 0x6c, 0x1c, 0x8a, 0x89, 0x22, 0x4b,
                     0x1a, 0x6c, 0xd2, 0x23, 0x05, 0x59);
static const ble_uuid128_t packet_id =
    BLE_UUID128_INIT(0x01, 0x9d, 0x8a, 0xb2, 0x6c, 0x1c, 0x8a, 0x89, 0x22, 0x4b,
                     0x1a, 0x6c, 0xd2, 0x23, 0x05, 0x59);

static int on_write(uint16_t connection, uint16_t attribute,
                    struct ble_gatt_access_ctxt* request, void* argument) {
    (void)argument;
    if (!peer.online || connection != peer.connection || attribute != value ||
        request->op != BLE_GATT_ACCESS_OP_WRITE_CHR || !peer.subscribed) {
        return BLE_ATT_ERR_WRITE_NOT_PERMITTED;
    }
    uint8_t data[20];
    uint16_t copied = 0;
    if (OS_MBUF_PKTLEN(request->om) > sizeof(data) ||
        ble_hs_mbuf_to_flat(request->om, data, sizeof(data), &copied) != 0 ||
        copied == 0) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    nx_result_t result = nx_esp_gatt_notify(&peer, peer.epoch, data, copied);
    if (result == NX_ERROR_BUSY) {
        return BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    return result == NX_SUCCESS ? 0 : BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_chr_def characteristics[] = {
    {.uuid = &packet_id.u,
     .access_cb = on_write,
     .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_NOTIFY,
     .val_handle = &value},
    {0}};

static const struct ble_gatt_svc_def services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = &service_id.u,
     .characteristics = characteristics},
    {0}};

static void reset_peer(int reason) {
    (void)reason;
    if (peer.online) {
        (void)nx_esp_gatt_close(&peer, peer.epoch);
    }
}

static int gap_event(struct ble_gap_event* event, void* argument) {
    (void)argument;
    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0 &&
                nx_esp_gatt_open(&peer, event->connect.conn_handle, value) !=
                    NX_SUCCESS) {
                (void)ble_gap_terminate(event->connect.conn_handle,
                                        BLE_ERR_REM_USER_CONN_TERM);
            }
            break;
        case BLE_GAP_EVENT_SUBSCRIBE:
            if (peer.online &&
                event->subscribe.conn_handle == peer.connection &&
                event->subscribe.attr_handle == value) {
                (void)nx_esp_gatt_subscribe(&peer, peer.epoch,
                                            event->subscribe.cur_notify);
            }
            break;
        case BLE_GAP_EVENT_DISCONNECT:
            if (peer.online &&
                event->disconnect.conn.conn_handle == peer.connection) {
                reset_peer(event->disconnect.reason);
            }
            break;
        default:
            break;
    }
    return 0;
}

static void advertise(void) {
    uint8_t type;
    struct ble_hs_adv_fields fields = {.flags = BLE_HS_ADV_F_DISC_GEN |
                                                BLE_HS_ADV_F_BREDR_UNSUP};
    struct ble_gap_adv_params params = {.conn_mode = BLE_GAP_CONN_MODE_UND,
                                        .disc_mode = BLE_GAP_DISC_MODE_GEN};
    if (ble_hs_util_ensure_addr(0) != 0 ||
        ble_hs_id_infer_auto(0, &type) != 0 ||
        ble_gap_adv_set_fields(&fields) != 0 ||
        ble_gap_adv_start(type, NULL, 50000, &params, gap_event, NULL) != 0) {
        ESP_LOGE("nx_connect", "advertising failed");
    }
}

static void host(void* argument) {
    (void)argument;
    nimble_port_run();
    reset_peer(0);
}

void run_ble_reference(void) {
    static nx_task_t task;
    NX_OS_STACK_DEFINE(stack, CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE);
    ESP_ERROR_CHECK(nimble_port_init());
    ble_hs_cfg.reset_cb = reset_peer;
    ble_hs_cfg.sync_cb = advertise;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ESP_ERROR_CHECK(ble_gatts_count_cfg(services));
    ESP_ERROR_CHECK(ble_gatts_add_svcs(services));
    nx_result_t result = nx_idf_task_start_pinned(
        &task, "nx_nimble", stack, sizeof(stack), configMAX_PRIORITIES - 4,
        host, NULL, CONFIG_BT_NIMBLE_PINNED_TO_CORE);
    ESP_ERROR_CHECK(result == NX_SUCCESS ? ESP_OK : ESP_FAIL);
    vTaskDelay(pdMS_TO_TICKS(60000));
    ESP_ERROR_CHECK(nimble_port_stop());
    result = nx_task_join_until(&task,
                                nx_deadline_after(nx_time_now_us(), 5000000U));
    ESP_ERROR_CHECK(result == NX_SUCCESS ? ESP_OK : ESP_FAIL);
    ESP_ERROR_CHECK(nimble_port_deinit());
}
