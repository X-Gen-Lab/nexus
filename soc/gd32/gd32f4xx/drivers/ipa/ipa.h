/**
 * \file            ipa.h
 * \brief           Single-owner polling GD32F470 IPA
 * \author          Nexus Team
 */
#ifndef NX_GD32_IPA_H
#define NX_GD32_IPA_H
#include "nexus/io/image.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    nx_request_t* active;
    nx_result_t result;
    nx_time_us_t drain_us;
    nx_time_us_t stop_deadline;
    size_t output_bytes;
    bool palette_owned;
    bool gate;
    bool open;
} nx_gd_ipa_state_t;
extern const nx_image_ops_t nx_gd_ipa_ops;
nx_result_t nx_gd_ipa_admit(const nx_gd_ipa_state_t* state);
nx_result_t nx_gd_ipa_prepare(nx_gd_ipa_state_t* state, nx_time_us_t drain_us);
nx_result_t nx_gd_ipa_close(nx_gd_ipa_state_t* state);
#ifdef __cplusplus
}
#endif
#endif
