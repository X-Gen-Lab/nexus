/**
 * \file            FreeRTOSConfig.h
 * \brief           Exact test clock facts for optional SoC timer bindings
 * \author          Nexus Team
 */
#ifndef NX_TIMEBASE_SOC_TEST_CONFIG_H
#define NX_TIMEBASE_SOC_TEST_CONFIG_H
#include "../../../integration/kernels/os_freertos_runtime/FreeRTOSConfig.h"
#if defined(NX_TEST_OS_CORE_HZ)
#undef configCPU_CLOCK_HZ
#define configCPU_CLOCK_HZ NX_TEST_OS_CORE_HZ
#endif
#define configUSE_TICKLESS_IDLE 2
#endif /* NX_TIMEBASE_SOC_TEST_CONFIG_H */
