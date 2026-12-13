/**
 * \file            power.c
 * \brief           Check the reported supply level
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-13
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "node.h"

/** \brief The product owns the meaning and limits of this one-byte sample. */
bool robot_permits(uint8_t value) {
    return value >= 11U && value <= 15U;
}
