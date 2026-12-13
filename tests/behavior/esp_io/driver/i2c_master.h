/**
 * \file            i2c_master.h
 * \brief           IDF host boundary for peripheral fault injection.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_DRIVER_I2C_MASTER_H
#define NEXUS_TEST_DRIVER_I2C_MASTER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "esp_err.h"
#define I2C_CLK_SRC_DEFAULT 1
#define I2C_ADDR_BIT_LEN_7  0
typedef struct {
    int i2c_port, sda_io_num, scl_io_num, clk_source, glitch_ignore_cnt;
} i2c_master_bus_config_t;
typedef struct {
    int dev_addr_length;
    uint16_t device_address;
    uint32_t scl_speed_hz;
} i2c_device_config_t;
typedef void* i2c_master_bus_handle_t;
typedef void* i2c_master_dev_handle_t;
int i2c_new_master_bus(const i2c_master_bus_config_t*, void**);
int i2c_master_bus_add_device(void*, const i2c_device_config_t*, void**);
int i2c_master_bus_rm_device(void*);
int i2c_del_master_bus(void*);
int i2c_master_transmit_receive(void*, const uint8_t*, size_t, uint8_t*, size_t,
                                int);
int i2c_master_transmit(void*, const uint8_t*, size_t, int);
int i2c_master_receive(void*, uint8_t*, size_t, int);
#ifdef __cplusplus
}
#endif
#endif
