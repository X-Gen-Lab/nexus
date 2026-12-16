/**
 * \file            smbus_internal.h
 * \brief           Private SMBus packet admission and framing
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_COMPONENTS_SMBUS_INTERNAL_H
#define NEXUS_COMPONENTS_SMBUS_INTERNAL_H
#include "nexus/components/smbus.h"

bool nx_smbus_span(const void* data, size_t bytes, size_t alignment);
bool nx_smbus_binding_valid(const void* owner, size_t owner_bytes,
                            const nx_smbus_binding_t* binding);
bool nx_smbus_outside_metadata(const nx_smbus_binding_t* binding,
                               const void* owner, size_t owner_bytes,
                               const void* data, size_t bytes);
bool nx_smbus_packet_valid(const nx_smbus_binding_t* binding, const void* owner,
                           size_t owner_bytes, const void* request,
                           size_t request_bytes, size_t align, nx_smbus_tx_t tx,
                           nx_smbus_rx_t rx);
size_t nx_smbus_wire_messages(uint8_t address, nx_smbus_tx_t tx,
                              nx_smbus_rx_t rx, nx_i2c_message_t messages[2]);
nx_result_t nx_smbus_verify_packet(uint8_t address, nx_smbus_tx_t tx,
                                   nx_smbus_rx_t rx, size_t actual,
                                   nx_result_t result,
                                   nx_smbus_pec_state_t* integrity);

#endif
