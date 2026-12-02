/**
 * \file dci.h
 * \brief GD32F470 externally synchronized parallel camera snapshot owner
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_DCI_H
#define NX_GD_DCI_H
#include "gd32f4xx_provider.h"
#include "nexus/io/capture.h"
#include "nexus/io/dma.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const nx_dma_memory_region_t* regions;
    size_t region_count;
    uint32_t poll_limit, pixel_clock_hz;
    bool pclk_falling, hsync_high, vsync_high;
    uint8_t priority;
    bool jpeg, continuous;
    uint32_t max_gap_us;
    uint8_t frame_divisor;
} nx_gd_dci_config_t;
typedef struct {
    uint32_t mode, pull, af[2];
    bool owned;
} nx_gd_dci_pads_t;
typedef struct {
    const nx_gd_dci_config_t* config;
    nx_capture_request_t* active;
    nx_stream_producer_t posted;
    nx_stream_fill_t fill;
    nx_gd_dci_pads_t pads[3];
    uint32_t format, frame_events, dma_events;
    size_t produced;
    uint8_t priorities[2], dma_phase;
    nx_result_t result;
    bool gate, initialized, vectors, format_owned, armed, draining, closing;
} nx_gd_dci_t;
typedef struct {
    nx_gd_dci_t base;
    nx_capture_request_t one;
    nx_capture_frames_request_t* session;
    size_t complete;
    bool stopping;
} nx_gd_dci_frames_t;
typedef struct {
    nx_gd_dci_t base;
    nx_stream_t* stream;
    nx_stream_fill_t targets[2], replacement;
    nx_time_us_t observed;
    size_t bytes;
    uint32_t flags, camera_flags, completions;
    uint8_t oldest, count, phase;
    nx_result_t result;
    bool replacement_live, draining, loss;
} nx_gd_dci_blocks_t;
extern const nx_capture_ops_t nx_gd_dci_blocks_ops;
nx_result_t nx_gd_dci_blocks_prepare(nx_gd_dci_blocks_t*,
                                     const nx_gd_dci_config_t*);
nx_result_t nx_gd_dci_blocks_close(nx_gd_dci_blocks_t*);
void nx_gd_dci_blocks_irq(nx_gd_dci_blocks_t*);
extern const nx_capture_ops_t nx_gd_dci_ops;
extern const nx_capture_ops_t nx_gd_dci_frames_ops;
nx_result_t nx_gd_dci_frames_prepare(nx_gd_dci_frames_t*,
                                     const nx_gd_dci_config_t*);
nx_result_t nx_gd_dci_frames_close(nx_gd_dci_frames_t*);
nx_result_t nx_gd_dci_prepare(nx_gd_dci_t*, const nx_gd_dci_config_t*);
nx_result_t nx_gd_dci_close(nx_gd_dci_t*);
void nx_gd_dci_irq(nx_gd_dci_t*);
void nx_gd_dci_dma_irq(nx_gd_dci_t*);
#ifdef __cplusplus
}
#endif
#endif
