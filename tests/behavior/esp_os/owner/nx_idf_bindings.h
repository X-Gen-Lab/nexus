/**
 * \file            nx_idf_bindings.h
 * \brief           Generated binding boundary for the reference owner
 * \author          Nexus Team
 */
#pragma once
#include "nexus/core/status.h"
#ifdef __cplusplus
extern "C" {
#endif
void app_main(void);
nx_result_t nx_idf_attach(void);
nx_result_t nx_idf_detach(void);
#ifdef __cplusplus
}
#endif
