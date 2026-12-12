/**
 * \file            current_ref.h
 * \brief           Signed nominal current-reference settings in microamperes
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_CURRENT_REF_H
#define NEXUS_CURRENT_REF_H
#include "nexus/core/status.h"
#include "nexus/io/fwd.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief Digital output setting and limits of the selected range. */
typedef struct {
    int32_t setpoint_ua;
    uint32_t step_ua;
    uint32_t max_magnitude_ua;
} nx_current_ref_setting_t;

/** \brief Static methods of one prepared current-reference output. */
typedef struct {
    nx_result_t (*set)(void* context, int32_t microamps);
    nx_result_t (*setting)(const void* context,
                           nx_current_ref_setting_t* setting);
} nx_current_ref_ops_t;
struct nx_current_ref_port {
    const nx_current_ref_ops_t* ops;
    void* context;
};
/**
 * \brief Program positive source current, negative sink current, or disable
 * with zero. \param[in] port: Prepared current reference. One task serializes
 * calls and stop. \param[in] microamps: Signed nominal uA. Magnitude must be an
 * exact step. \return SUCCESS after digital readback, INVALID for an
 * unrepresentable request, CONTEXT, STATE or IO. On IO the owner can require
 * stop before reuse.
 */
nx_result_t nx_current_ref_port_set(const nx_current_ref_port_t* port,
                                    int32_t microamps);
/**
 * \brief Copy the digital setting and the selected range in nominal
 * microamperes. \param[in] port: Prepared reference owned by the calling task.
 * \param[out] setting: Updated only after successful readback. Zero indicates
 * disabled. \note Voltage compliance, external load, accuracy and actual
 * current require measurement. \return SUCCESS or INVALID, CONTEXT, STATE,
 * UNSUPPORTED or IO.
 */
nx_result_t nx_current_ref_port_setting(const nx_current_ref_port_t* port,
                                        nx_current_ref_setting_t* setting);
#ifdef __cplusplus
}
#endif
#endif
