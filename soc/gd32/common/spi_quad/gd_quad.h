/**
 * \file gd_quad.h
 * \brief Cold owner and shared methods of the selected GD32 Quad-SPI route.
 * \author Nexus Team
 */
#ifndef NX_GD_QUAD_H
#define NX_GD_QUAD_H
#include "nexus/io/spi_multiline.h"
typedef struct {
    uint32_t registers, gpio, clock_hz, max_hz;
} nx_gd_quad_config_t;
typedef struct {
    const nx_gd_quad_config_t* config;
    uint32_t mode, output;
    struct {
#if defined(GD32F403)
        uint32_t installed;
#else
        struct {
            uint32_t type, speed, pull, af;
        } saved;
#endif
    } gpio;
    bool gate, pads, ready, active, fault, resetting;
} nx_gd_quad_t;
#ifdef __cplusplus
extern "C" {
#endif
nx_result_t nx_gd_quad_transfer(void* context, const nx_spi_segment_t* phases,
                                const uint8_t* lanes, size_t count,
                                nx_time_us_t deadline, size_t* complete);
nx_result_t nx_gd_quad_recover(void* context);
extern const nx_spi_multiline_ops_t nx_gd_quad_ops;
nx_result_t nx_gd_quad_prepare(nx_gd_quad_t* owner,
                               const nx_gd_quad_config_t* config);
nx_result_t nx_gd_quad_close(nx_gd_quad_t* owner);
#ifdef __cplusplus
}
#endif
#endif
