/**
 * \file            gd32f4xx_entropy.h
 * \brief           GD32F470 TRNG single executor and shared CK48M clock receipt
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32F4XX_ENTROPY_H
#define NX_GD32F4XX_ENTROPY_H
#include "nexus/io/entropy.h"

typedef struct {
    uint32_t previous;
    bool primed;
    uint8_t faulted;
    bool running;
    bool generator;
    bool gate;
    bool mux;
    bool oscillator;
    bool clear_ready_event;
} nx_gd32_entropy_state_t;
#ifdef __cplusplus
extern "C" {
#endif
void nx_gd32_trng_ack(uint32_t flags);
extern const nx_entropy_ops_t nx_gd32_entropy_ops;
/**
 * \brief Check the shared selector and existing TRNG owner without clock
 * writes. \param[in] state Zero-initialized static instance, accessed by its
 * sole task. \return SUCCESS or INVALID, CONTEXT or BUSY before any hardware
 * change.
 */
nx_result_t nx_gd32_entropy_admit(const nx_gd32_entropy_state_t* state);
/**
 * \brief Select stable IRC48M for CK48M and enable the polled TRNG.
 * \param[in,out] state The admitted instance, kept until successful close.
 * \return SUCCESS, or the acquisition failure including TIMEOUT on unstable
 * IRC48M. \note A failed partial acquisition retains ownership for close to
 * unwind.
 */
nx_result_t nx_gd32_entropy_prepare(nx_gd32_entropy_state_t* state);
/**
 * \brief Release the owned generator and clocks after confirming each
 * withdrawal. \param[in,out] state The stopped or partially acquired instance
 * on its task. \return SUCCESS, BUSY for a shared consumer, or IO if hardware
 * cannot confirm release. \note Pending ownership remains in the instance for a
 * subsequent retry.
 */
nx_result_t nx_gd32_entropy_close(nx_gd32_entropy_state_t* state);
#ifdef __cplusplus
}
#endif
#endif
