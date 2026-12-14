/**
 * \file gd_spi.h
 * \brief Shared cold ownership and software chip-select SPI word endpoints.
 * \author Nexus Team
 */
#ifndef NX_GD_SPI_WORD_OWNER_H
#define NX_GD_SPI_WORD_OWNER_H
#include "nexus/io/spi.h"
#include "nexus/io/spi_transaction.h"
typedef struct {
    uint32_t registers, gpio, clock_hz;
    unsigned sck, miso, mosi, cs;
} nx_gd32_spi_config_t;
typedef struct {
    const nx_gd32_spi_config_t* config;
    uint32_t mode;
#if !defined(GD32F403)
    uint32_t type, speed, pull, af;
#endif
    uint32_t output;
    bool ready, active, fault, pins_owned, gate, resetting;
} nx_gd32_spi_t;
typedef struct {
    nx_gd32_spi_t* port;
    uint32_t cs_gpio, max_hz;
    unsigned cs_pin, mode;
    bool lsb_first;
} nx_gd32_spi_endpoint_t;
#ifdef __cplusplus
extern "C" {
#endif
extern const nx_spi_ops_t nx_gd32_spi_ops;
extern const nx_spi_endpoint_ops_t nx_gd32_spi_endpoint_ops;
extern const nx_spi_transaction_ops_t nx_gd32_spi_transaction_ops;
nx_result_t nx_gd32_spi_admit(nx_gd32_spi_t* port,
                              const nx_gd32_spi_config_t* config);
nx_result_t nx_gd32_spi_prepare(nx_gd32_spi_t* port,
                                const nx_gd32_spi_config_t* config);
nx_result_t nx_gd32_spi_close(nx_gd32_spi_t* port);
bool nx_gd_spi_bank(const nx_gd32_spi_config_t* c);
bool nx_gd_spi_pads_available(const nx_gd32_spi_config_t* c);
bool nx_gd_spi_pads_install(nx_gd32_spi_t* p);
bool nx_gd_spi_pads_current(const nx_gd32_spi_t* p);
bool nx_gd_spi_pads_restore(nx_gd32_spi_t* p);
bool nx_gd_spi_cs(const nx_gd32_spi_config_t* c, bool high);
#ifdef __cplusplus
}
#endif
#endif
