/**
 * \file            gd32_ipa_l8.h
 * \brief           GD32F470 foreground palette conversion for internal SRAM
 * \author          Nexus Team
 */
#ifndef NEXUS_GD32_IPA_L8_H
#define NEXUS_GD32_IPA_L8_H
#include "nexus/io/image.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief Unpacked eight-bit palette indices, one per pixel in each row. */
typedef struct {
    const uint8_t* indices;
    size_t index_capacity;
    size_t index_stride_bytes;
    const uint32_t* palette;
    size_t palette_entries;
    nx_image_destination_t destination;
    size_t width;
    size_t height;
} nx_gd32_ipa_l8_t;
/**
 * \brief Submit a full 256-entry ARGB8888 palette and an L8 image.
 * \param[in] port The selected polled-indexed-l8 image factory port.
 * \param[in,out] completion Initialized core request, independent of all spans.
 * \param[in] job A distinct descriptor; its value is consumed synchronously.
 * \param[in] deadline Finite absolute deadline through the indexed transfer.
 * The palette is copied directly to the idle peripheral LUT and verified
 * synchronously. Supply it in SRAM0 or on-chip Flash and keep it stable until
 * submit returns. The index and destination buffers occupy disjoint SRAM0
 * spans and stay borrowed through SETTLED. Service with nx_image_port_service.
 * SUCCESS accepts the request. Read the actual result and valid byte count
 * with nx_request_result. The foreground LUT is scratch storage owned by this
 * route. Each submission replaces all entries; stopping clears and verifies
 * them.
 */
nx_result_t nx_gd32_ipa_l8_submit(const nx_image_port_t* port,
                                  nx_request_t* completion,
                                  const nx_gd32_ipa_l8_t* job,
                                  nx_time_us_t deadline);
/** \brief Cancel the named active receipt; service until settled. */
nx_result_t nx_gd32_ipa_l8_cancel(const nx_image_port_t* port,
                                  nx_request_t* completion);
#ifdef __cplusplus
}
#endif
#endif
