/**
 * \file            sdio_transport.h
 * \brief           One physical GD32 SDIO owner shared by explicit protocols
 * \author          Nexus Team
 * \note            Private transport functions require the same serialized
 *                  owner and live infrastructure; they never discover cards.
 */
#ifndef NEXUS_GD32_SDIO_TRANSPORT_H
#define NEXUS_GD32_SDIO_TRANSPORT_H
#include "sdio.h"
#ifdef __cplusplus
extern "C" {
#endif
bool nx_gd32_sdio_task_context(void);
bool nx_gd32_sdio_external(const void* data, size_t bytes);
bool nx_gd32_sdio_domain_live(nx_gd32_sdio_t* host);
bool nx_gd32_sdio_transport_live(nx_gd32_sdio_t* host);
nx_result_t nx_gd32_sdio_delay(nx_time_us_t deadline, uint32_t microseconds);
nx_result_t nx_gd32_sdio_command(nx_gd32_sdio_t* host, uint8_t index,
                                 uint32_t argument, uint32_t response,
                                 bool without_crc, uint32_t words[4],
                                 nx_time_us_t deadline);
nx_result_t nx_gd32_sdio_finish_data(nx_gd32_sdio_t* host,
                                     nx_time_us_t deadline);
nx_result_t nx_gd32_sdio_quiesce(nx_gd32_sdio_t* host, nx_time_us_t deadline);
#ifdef __cplusplus
}
#endif
#endif
