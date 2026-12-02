/**
 * \file tx.h
 * \brief GD32F403 I2S1 staged stereo transmitter
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD403_AUDIO_TX_H
#define NX_GD403_AUDIO_TX_H
#include "nexus/io/audio.h"
#include "nexus/io/dma.h"
#ifdef __cplusplus
extern "C" {
#endif
#define NX_GD403_AUDIO_HALFWORDS 32U
typedef struct {
    const nx_dma_memory_region_t* regions;
    size_t region_count;
    nx_audio_rate_t rate;
    uint8_t divider;
    bool odd;
    uint8_t priority;
    uint32_t max_sample_rate_hz, max_service_gap_us;
} nx_gd403_audio_config_t;
typedef struct {
    const nx_gd403_audio_config_t* config;
    nx_audio_blocks_request_t* active;
    nx_stream_block_t held[2];
    volatile uint16_t staging[2U * NX_GD403_AUDIO_HALFWORDS];
    nx_time_us_t observed_at, boundary_at, drain_deadline;
    size_t transferred;
    uint32_t next_event, previous_pins, previous_priority;
    nx_result_t terminal;
    bool gpio_gate, dma_gate, spi_gate, owns_spi, pins_owned, irq_owned;
    bool ready, armed, draining;
} nx_gd403_audio_t;

nx_result_t nx_gd403_audio_admit(const nx_gd403_audio_t*,
                                 const nx_gd403_audio_config_t*);
nx_result_t nx_gd403_audio_prepare(nx_gd403_audio_t*,
                                   const nx_gd403_audio_config_t*);
nx_result_t nx_gd403_audio_close(nx_gd403_audio_t*);
void nx_gd403_audio_irq(nx_gd403_audio_t*);
extern const nx_audio_ops_t nx_gd403_audio_ops;
#ifdef __cplusplus
}
#endif
#endif
