/**
 * \file probe.h
 * \brief Fixed-host device descriptor probe through the public API
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef GD_HOST_DESCRIPTOR_PROBE_H
#define GD_HOST_DESCRIPTOR_PROBE_H
#include "nexus/io/usb_host.h"
#ifdef __cplusplus
extern "C" {
#endif
nx_result_t gd_host_read_descriptor(const nx_usb_host_port_t* host);
#ifdef __cplusplus
}
#endif
#endif
