/**
 * \file            i2c_validation.h
 * \brief           Shared synchronous and finite I2C message admission
 * \author          Nexus Team
 */
#ifndef NEXUS_PRIVATE_I2C_VALIDATION_H
#define NEXUS_PRIVATE_I2C_VALIDATION_H
#include "nexus/io/i2c.h"

/** \brief Check aliasing against the eventual request before writing it. */
nx_result_t nx_i2c_validate_fields(const nx_i2c_request_t* request,
                                   const nx_i2c_message_t* messages,
                                   size_t count, const nx_i2c_limits_t* limits);
#endif
