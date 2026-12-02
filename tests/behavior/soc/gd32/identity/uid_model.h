/**
 * \file            uid_model.h
 * \brief           Host storage for three factory-programmed signature words
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_TEST_GD32_UID_MODEL_H
#define NEXUS_TEST_GD32_UID_MODEL_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
extern uint32_t gd32_test_uid[3];
extern uint32_t gd32_test_dbg_id, gd32_test_density;
#ifdef __cplusplus
}
#endif
#define NX_GD32_DBG_ADDRESS     ((uintptr_t)&gd32_test_dbg_id)
#define NX_GD32_DENSITY_ADDRESS ((uintptr_t)&gd32_test_density)
#define NX_GD32_UID_ADDRESS     ((uintptr_t)gd32_test_uid)
#endif
