/**
 * \file            gd32_debug.h
 * \brief           Keep the debug register page at its offset from host SCS
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_GD32_DEBUG_H
#define NEXUS_TEST_GD32_DEBUG_H

#if defined(GD32F470)
#include "gd32f4xx.h"
#else
#include "gd32f403.h"
#endif
#ifndef NEXUS_TEST_GD32_SCS_H
#error "The debug model requires the GD32 host SCS mapping"
#endif
#undef DBG_BASE
#define DBG_BASE ((uint32_t)SCS_BASE + UINT32_C(0x34000))

#endif
