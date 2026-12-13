/**
 * \file            esp_memory_utils.h
 * \brief           Fault injection for the target DRAM predicate
 * \author          Nexus Team
 */
#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
bool esp_ptr_in_dram(const void* addr);
#ifdef __cplusplus
}
#endif
