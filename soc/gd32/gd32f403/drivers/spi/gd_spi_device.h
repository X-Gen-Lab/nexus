/**
 * \file gd_spi_device.h
 * \brief Selected vendor registers for synchronous SPI0 and SPI1.
 * \author Nexus Team
 */
#ifndef NX_GD_SPI_DEVICE_H
#define NX_GD_SPI_DEVICE_H
#include "gd32f403_gpio.h"
#include "gd32f403_rcu.h"
#include "gd32f403_spi.h"
#include <stdbool.h>
#define GD_SPI_CLOCK_HZ 8000000U
static inline bool gd_spi_normal_lines(uint32_t spi) {
    return spi != SPI0 || SPI_QCTL(SPI0) == 0U;
}
#endif
