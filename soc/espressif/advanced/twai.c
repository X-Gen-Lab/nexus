/**
 * \file            twai.c
 * \brief           Single pending TWAI transmission with explicit completion
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "esp_attr.h"
#include "esp_twai.h"
#include "esp_twai_onchip.h"
#include "lifecycle.h"

#include "freertos/timers.h"
#include <string.h>

static esp_slot_t bus;
static twai_node_handle_t node;
static bool enabled;
static bool pending;
static uint8_t payload[8];
static twai_frame_t frame;
static uint32_t completion;
static nx_esp_twai_message_t inbox;
static uint32_t full;
static uint32_t lost;
static int rx_error;
static bool fence_queued;
static uint32_t fence_passed;

/** \brief Called by the timer daemon after all earlier event-group writes. */
static void daemon_fence(void* context, uint32_t value) {
    (void)context;
    (void)value;
    __atomic_store_n(&fence_passed, 1U, __ATOMIC_RELEASE);
}

/** \brief IDF defers TX idle and bus recovery notifications to the daemon.
 *          Disable the interrupt first on its owning CPU. Keep the node alive
 *          until a marker passes through the same FIFO, even without a TX.
 */
static bool daemon_drained(void) {
    if (!fence_queued) {
        __atomic_store_n(&fence_passed, 0U, __ATOMIC_RELEASE);
        if (xTimerPendFunctionCall(daemon_fence, NULL, 0U, 0U) != pdPASS) {
            return false;
        }
        fence_queued = true;
    }
    return __atomic_load_n(&fence_passed, __ATOMIC_ACQUIRE) != 0U;
}

/** \brief Single ISR producer. Never overwrite a message held by the reader. */
static bool IRAM_ATTR receive(twai_node_handle_t handle,
                              const twai_rx_done_event_data_t* event,
                              void* ctx) {
    (void)event;
    (void)ctx;
    if (__atomic_load_n(&full, __ATOMIC_ACQUIRE) == 0U) {
        twai_frame_t rx = {.buffer = inbox.data,
                           .buffer_len = sizeof(inbox.data)};
        rx_error = twai_node_receive_from_isr(handle, &rx);
        if (rx_error != ESP_OK) {
            __atomic_store_n(&full, 2U, __ATOMIC_RELEASE);
            return false;
        }
        if (!rx.header.ide && !rx.header.rtr && !rx.header.fdf &&
            rx.header.dlc <= 8U) {
            inbox.id = (uint16_t)rx.header.id;
            inbox.size = (uint8_t)rx.header.dlc;
            __atomic_store_n(&full, 1U, __ATOMIC_RELEASE);
            return false;
        }
    }
    uint32_t count = __atomic_load_n(&lost, __ATOMIC_RELAXED);
    if (count != UINT32_MAX)
        __atomic_store_n(&lost, count + 1U, __ATOMIC_RELEASE);
    return false;
}

nx_result_t nx_esp_twai_receive(nx_esp_twai_t* owner,
                                nx_esp_twai_message_t* message,
                                uint32_t* dropped) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!active(&bus, owner))
        return NX_ERROR_STATE;
    if (!message || !dropped)
        return NX_ERROR_INVALID;
    uint32_t state = __atomic_load_n(&full, __ATOMIC_ACQUIRE);
    *dropped = __atomic_load_n(&lost, __ATOMIC_ACQUIRE);
    if (state == 0U)
        return NX_ERROR_EMPTY;
    nx_result_t result = NX_SUCCESS;
    if (state == 1U) {
        *message = (nx_esp_twai_message_t){.id = inbox.id, .size = inbox.size};
        memcpy(message->data, inbox.data, inbox.size);
    } else {
        result = sdk_result(&owner->raw, rx_error);
    }
    __atomic_store_n(&full, 0U, __ATOMIC_RELEASE);
    return result;
}

static bool IRAM_ATTR done(twai_node_handle_t handle,
                           const twai_tx_done_event_data_t* event, void* ctx) {
    (void)handle;
    (void)ctx;
    if (event->done_tx_frame == &frame) {
        __atomic_store_n(&completion, event->is_tx_success ? 1U : 2U,
                         __ATOMIC_RELEASE);
    }
    return false;
}

nx_result_t nx_esp_twai_open(nx_esp_twai_t* owner, int tx, int rx,
                             uint32_t bitrate) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!owner || tx == rx || !nx_esp_pin_valid(tx, true) ||
        !nx_esp_pin_valid(rx, false) ||
        (bitrate != 125000U && bitrate != 250000U && bitrate != 500000U &&
         bitrate != 1000000U))
        return NX_ERROR_INVALID;
    uint64_t pins = nx_esp_pin_bit(tx) | nx_esp_pin_bit(rx);
    if (claim(&bus, owner, pins, &owner->retained) != NX_SUCCESS)
        return NX_ERROR_BUSY;
    twai_onchip_node_config_t cfg = {.io_cfg = {.tx = tx,
                                                .rx = rx,
                                                .quanta_clk_out = -1,
                                                .bus_off_indicator = -1},
                                     .bit_timing.bitrate = bitrate,
                                     .tx_queue_depth = 1,
                                     .fail_retry_cnt = 0};
    twai_event_callbacks_t callbacks = {.on_tx_done = done,
                                        .on_rx_done = receive};
    __atomic_store_n(&full, 0U, __ATOMIC_RELEASE);
    __atomic_store_n(&lost, 0U, __ATOMIC_RELEASE);
    NX_ESP_TRY(owner, twai_new_node_onchip(&cfg, &node));
    NX_ESP_TRY(owner,
               twai_node_register_event_callbacks(node, &callbacks, NULL));
    NX_ESP_TRY(owner, twai_node_enable(node));
    enabled = true;
    bus.ready = true;
    return NX_SUCCESS;
}

nx_result_t nx_esp_twai_send(nx_esp_twai_t* owner, uint16_t id,
                             const uint8_t* data, size_t bytes) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!active(&bus, owner))
        return NX_ERROR_STATE;
    if (pending)
        return NX_ERROR_BUSY;
    if (!data || !bytes || bytes > sizeof(payload) || id > 0x7FFU)
        return NX_ERROR_INVALID;
    memcpy(payload, data, bytes);
    frame = (twai_frame_t){.header.id = id,
                           .header.dlc = (uint16_t)bytes,
                           .buffer = payload,
                           .buffer_len = bytes};
    __atomic_store_n(&completion, 0U, __ATOMIC_RELEASE);
    NX_ESP_TRY(owner, twai_node_transmit(node, &frame, 0));
    pending = true;
    return NX_SUCCESS;
}

nx_result_t nx_esp_twai_drain(nx_esp_twai_t* owner) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!owner || bus.key != owner)
        return NX_ERROR_STATE;
    if (!pending)
        return NX_SUCCESS;
    NX_ESP_TRY(owner, twai_node_transmit_wait_all_done(node, 0));
    uint32_t state = __atomic_load_n(&completion, __ATOMIC_ACQUIRE);
    if (!state)
        return NX_ERROR_BUSY;
    pending = false;
    return state == 1U ? NX_SUCCESS : NX_ERROR_IO;
}

nx_result_t nx_esp_twai_recover(nx_esp_twai_t* owner) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!owner || bus.key != owner || !enabled)
        return NX_ERROR_STATE;
    return sdk_result(&owner->raw, twai_node_recover(node));
}

nx_result_t nx_esp_twai_close(nx_esp_twai_t* owner) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    NX_ESP_STOP(bus, owner);
    nx_result_t result = nx_esp_twai_drain(owner);
    if (result != NX_SUCCESS)
        return result;
    if (enabled) {
        NX_ESP_TRY(owner, twai_node_disable(node));
        enabled = false;
    }
    if (node) {
        if (!daemon_drained()) {
            return NX_ERROR_BUSY;
        }
        NX_ESP_TRY(owner, twai_node_delete(node));
        node = NULL;
        fence_queued = false;
    }
    return release(&bus, &owner->retained, &owner->raw);
}
