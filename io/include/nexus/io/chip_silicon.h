/**
 * \file            chip_silicon.h
 * \brief           Cold physical identity for software admission
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NEXUS_IO_CHIP_SILICON_H
#define NEXUS_IO_CHIP_SILICON_H

#include "nexus/core/silicon.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * \brief           Read the selected device group's ID and physical Flash size.
 * \note            Pass this immutable source to nx_silicon_preflight from a
 *                  privileged Thread. The source leaves caller output intact
 *                  on error. GD32 publishes the complete DBG_ID word and
 *                  sets revision_known to false. Exact package and board
 *                  identity come from the assembly.
 */
extern const nx_silicon_source_t nx_chip_silicon_source;

#ifdef __cplusplus
}
#endif
#endif /* NEXUS_IO_CHIP_SILICON_H */
