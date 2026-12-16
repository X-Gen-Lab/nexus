/**
 * \file            master.h
 * \brief           GD32 I2C master-message state and family pin lifecycle
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD32_I2C_MASTER_H
#define NX_GD32_I2C_MASTER_H
#include "nexus/io/i2c.h"
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t pclk_hz;
    uint32_t mode;
    struct {
#if defined(GD32F403)
        struct {
            uint32_t apb2_clocks;
            bool controller;
        } f403;
#else
        struct {
            uint32_t type, speed, pull, af;
        } f470;
#endif
    } route;
    bool pins_owned, ready, active, fault;
} nx_gd32_i2c_t;
typedef struct {
    nx_gd32_i2c_t* port;
    uint32_t address, address_bits;
} nx_gd32_i2c_endpoint_t;

extern const nx_i2c_ops_t nx_gd32_i2c_ops;
extern const nx_i2c_endpoint_ops_t nx_gd32_i2c_endpoint_ops;

/** \brief Configure standard mode from the selected APB1 clock. */
bool nx_gd32_i2c_configure(uint32_t pclk_hz);
/** \brief Reset the local state machine without generating a GPIO recovery
 * sequence. */
bool nx_gd32_i2c_reset(void);
/** \brief Check the selected register gate and AF open-drain pin ownership. */
bool nx_gd32_i2c_route_ready(void);
/** \brief Observe both external lines high while the controller is idle. */
bool nx_gd32_i2c_lines_high(void);
#if defined(NX_GD32_SMBUS_HOST)
/** \brief Sample the selected family's physical PB5 input while clocks are
 * live. */
bool nx_gd32_smbus_alert_low(void);
#endif
/** \brief Reject payload aliases with family-specific GPIO and clock registers.
 */
bool nx_gd32_i2c_outside_mmio(const void* data, size_t bytes);
#ifdef __cplusplus
}
#endif
#endif
