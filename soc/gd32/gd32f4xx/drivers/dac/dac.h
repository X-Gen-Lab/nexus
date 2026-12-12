/**
 * \file            dac.h
 * \brief           Private direct GD32F4xx DAC authority and bounded lifecycle
 * \author          Nexus Team
 * \note            One serialized privileged task owns the whole DAC0 block.
 *                  Config and zero-initialized state outlive full close.
 *                  Failed acquisition/close retains its explicit effects until
 *                  close succeeds. Public channels 1/2 map to GD OUT0/OUT1.
 */
#ifndef NEXUS_GD32F4XX_DAC_H
#define NEXUS_GD32F4XX_DAC_H
#include "nexus/io/dac.h"
#ifdef __cplusplus
extern "C" {
#endif
#define NX_GD32_DAC_CHANNEL(channel)                                           \
    ((channel) == 1 ? 1U : (channel) == 2 ? 2U : 0U)
#define NX_GD32_DAC_MASK(first, second)                                        \
    ((uint8_t)(NX_GD32_DAC_CHANNEL(first) | NX_GD32_DAC_CHANNEL(second)))
#define NX_GD32_DAC_IDLE(channel, first, second, first_idle, second_idle)      \
    ((uint16_t)((channel) == (first)    ? (first_idle)                         \
                : (channel) == (second) ? (second_idle)                        \
                                        : 0U))
typedef struct {
    nx_dac_format_t format;
    uint16_t idle_codes[2];
    uint8_t channels;
    bool output_buffer;
} nx_gd32_dac_config_t;
typedef struct {
    const nx_gd32_dac_config_t* config;
    uint32_t saved_mode;
    uint32_t saved_pull;
    uint8_t effects;
    bool running;
    bool faulted;
} nx_gd32_dac_t;
/** \brief Acquire only selected pads and a cold DAC; never enable outputs. */
nx_result_t nx_gd32_dac_prepare(nx_gd32_dac_t* state,
                                const nx_gd32_dac_config_t* config);
/** \brief Observe disable and restore selected original fields before release.
 */
nx_result_t nx_gd32_dac_close(nx_gd32_dac_t* state);
extern const nx_dac_ops_t nx_gd32_dac_ops;
#ifdef __cplusplus
}
#endif
#endif
