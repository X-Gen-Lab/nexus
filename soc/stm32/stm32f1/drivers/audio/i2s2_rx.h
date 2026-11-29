/**
 * \file            i2s2_rx.h
 * \brief           Private F103ZE finite I2S2 master receiver
 * \author          Nexus Team
 */
#ifndef NEXUS_STM32F1_I2S2_RX_H
#define NEXUS_STM32F1_I2S2_RX_H
#include "drivers/gpio/instance.h"
#include "nexus/io/audio.h"
#include "nexus/io/dma.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const nx_dma_memory_region_t* regions;
    size_t region_count;
    uint8_t priority;
} nx_stm32f1_i2s2_rx_config_t;

typedef struct {
    const nx_stm32f1_i2s2_rx_config_t* config;
    nx_stm32f1_pads_t pads;
    nx_audio_request_t* active;
    nx_stream_fill_t fill;
    nx_time_us_t drain_deadline;
    nx_time_us_t wire_stopped_at;
    nx_result_t terminal;
    uint16_t tail;
    uint8_t previous_priority;
    bool gate_added;
    bool spi_gate_added;
    bool spi_owned;
    bool lane_owned;
    bool irq_owned;
    bool ready;
    bool closing;
    bool draining;
} nx_stm32f1_i2s2_rx_t;

nx_result_t nx_stm32f1_i2s2_rx_admit(const nx_stm32f1_i2s2_rx_t* state,
                                     const nx_stm32f1_i2s2_rx_config_t* config);
nx_result_t
nx_stm32f1_i2s2_rx_prepare(nx_stm32f1_i2s2_rx_t* state,
                           const nx_stm32f1_i2s2_rx_config_t* config);
nx_result_t nx_stm32f1_i2s2_rx_close(nx_stm32f1_i2s2_rx_t* state);
void nx_stm32f1_i2s2_rx_irq(nx_stm32f1_i2s2_rx_t* state);
extern const nx_audio_ops_t nx_stm32f1_i2s2_rx_ops;
#ifdef __cplusplus
}
#endif
#endif
