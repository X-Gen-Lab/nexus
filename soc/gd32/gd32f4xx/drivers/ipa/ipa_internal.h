/**
 * \file            ipa_internal.h
 * \brief           Shared admission and withdrawal for the one physical IPA
 * \author          Nexus Team
 */
#ifndef NX_GD_IPA_INTERNAL_H
#define NX_GD_IPA_INTERNAL_H
#include "ipa.h"
nx_result_t nx_gd_ipa_accepting(const nx_gd_ipa_state_t* state);
bool nx_gd_ipa_bank(const void* data, size_t capacity, size_t stride,
                    size_t width, size_t pixel, const nx_gd_ipa_state_t* state,
                    uint32_t* row_skip);
void nx_gd_ipa_kick(nx_gd_ipa_state_t* state, nx_time_us_t deadline,
                    nx_result_t configuration);
nx_result_t nx_gd_ipa_cancel_receipt(nx_gd_ipa_state_t* state,
                                     nx_request_t* request);
nx_result_t nx_gd_ipa_table_state(void);
nx_result_t nx_gd_ipa_scrub_palette(nx_gd_ipa_state_t* state);
#endif
