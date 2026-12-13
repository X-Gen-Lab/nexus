/**
 * \file            spi_master.h
 * \brief           IDF host boundary for peripheral fault injection.
 * \author          Nexus Team
 */
#ifndef NEXUS_TEST_DRIVER_SPI_MASTER_H
#define NEXUS_TEST_DRIVER_SPI_MASTER_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#include "esp_err.h"
#define SPI2_HOST        1
#define SPI_DMA_DISABLED 0
#define portMAX_DELAY    UINT32_MAX
typedef struct {
    int sclk_io_num, mosi_io_num, miso_io_num, quadwp_io_num, quadhd_io_num,
        max_transfer_sz;
} spi_bus_config_t;
typedef struct {
    int clock_speed_hz, mode, spics_io_num, queue_size;
} spi_device_interface_config_t;
typedef struct {
    size_t length, rxlength;
    const void* tx_buffer;
    void* rx_buffer;
} spi_transaction_t;
typedef void* spi_device_handle_t;
int spi_bus_initialize(int, const spi_bus_config_t*, int);
int spi_bus_add_device(int, const spi_device_interface_config_t*, void**);
int spi_device_acquire_bus(void*, uint32_t);
void spi_device_release_bus(void*);
int spi_bus_remove_device(void*);
int spi_bus_free(int);
int spi_device_polling_start(void*, spi_transaction_t*, uint32_t);
int spi_device_polling_end(void*, uint32_t);
#ifdef __cplusplus
}
#endif
#endif
