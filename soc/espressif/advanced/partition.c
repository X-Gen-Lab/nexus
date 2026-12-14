/**
 * \file            partition.c
 * \brief           Explicit data partition authority and bounded flash access
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "esp_partition.h"
#include "lifecycle.h"

static esp_slot_t flash;
static const esp_partition_t* part;
static bool allow_write;

nx_result_t nx_esp_partition_open(nx_esp_partition_t* owner, const char* label,
                                  bool writable) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!owner || !label || !*label)
        return NX_ERROR_INVALID;
    if (flash.key || owner->retained)
        return NX_ERROR_BUSY;
    const esp_partition_t* found = NULL;
    NX_ESP_TRY(owner, esp_partition_find_first_err(
                          ESP_PARTITION_TYPE_DATA,
                          ESP_PARTITION_SUBTYPE_DATA_UNDEFINED, label, &found));
    if (!found)
        return NX_ERROR_EMPTY;
    if (writable && found->readonly)
        return NX_ERROR_PERMISSION;
    if (claim(&flash, owner, 0, &owner->retained) != NX_SUCCESS)
        return NX_ERROR_BUSY;
    part = found;
    allow_write = writable;
    flash.ready = true;
    return NX_SUCCESS;
}

static bool bounded(size_t offset, size_t size) {
    return size && offset < part->size && size <= part->size - offset;
}

nx_result_t nx_esp_partition_read(nx_esp_partition_t* owner, size_t offset,
                                  void* data, size_t bytes) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!active(&flash, owner))
        return NX_ERROR_STATE;
    if (!data || !bounded(offset, bytes))
        return NX_ERROR_INVALID;
    return sdk_result(&owner->raw,
                      esp_partition_read(part, offset, data, bytes));
}

nx_result_t nx_esp_partition_write(nx_esp_partition_t* owner, size_t offset,
                                   const void* data, size_t bytes) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!active(&flash, owner))
        return NX_ERROR_STATE;
    if (!allow_write)
        return NX_ERROR_PERMISSION;
    if (!data || !bounded(offset, bytes) ||
        (part->encrypted && ((offset | bytes) & 15U)))
        return NX_ERROR_INVALID;
    return sdk_result(&owner->raw,
                      esp_partition_write(part, offset, data, bytes));
}

nx_result_t nx_esp_partition_erase(nx_esp_partition_t* owner, size_t offset,
                                   size_t bytes) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    if (!active(&flash, owner))
        return NX_ERROR_STATE;
    if (!allow_write)
        return NX_ERROR_PERMISSION;
    if (!bounded(offset, bytes) || !part->erase_size ||
        offset % part->erase_size || bytes % part->erase_size)
        return NX_ERROR_INVALID;
    return sdk_result(&owner->raw,
                      esp_partition_erase_range(part, offset, bytes));
}

nx_result_t nx_esp_partition_close(nx_esp_partition_t* owner) {
    if (!esp_task_ready()) {
        return NX_ERROR_CONTEXT;
    }
    NX_ESP_STOP(flash, owner);
    part = NULL;
    allow_write = false;
    return release(&flash, &owner->retained, &owner->raw);
}
