/**
 * \file spi_multiline.h
 * \brief Byte phases with explicit data-lane widths and one chip select.
 * \author Nexus Team
 */
#ifndef NEXUS_IO_SPI_MULTILINE_H
#define NEXUS_IO_SPI_MULTILINE_H
#include "nexus/io/spi_transaction.h"
#ifdef __cplusplus
extern "C" {
#endif
/** \brief Bounded transfer and recovery for one statically selected peer. */
typedef struct {
    nx_result_t (*transfer)(void* context, const nx_spi_segment_t* phases,
                            const uint8_t* lanes, size_t count,
                            nx_time_us_t deadline, size_t* complete);
    nx_result_t (*recover)(void* context);
} nx_spi_multiline_ops_t;
/** \brief Immutable port bound to a single software executor. */
typedef struct {
    const nx_spi_multiline_ops_t* ops;
    void* context;
} nx_spi_multiline_port_t;

/** \brief Execute byte phases with a single statically selected chip select.
 * \param[in] port Selected peer, clock mode and maximum serial clock.
 * \param[in] phases Immutable byte segments. Single-lane phases use ordinary
 * SPI. For multiple lanes, TX drives all lanes and RX releases them. Both
 * spans absent generates input clocks with the lanes released. Simultaneous
 * TX and RX on several lanes is invalid.
 * \param[in] lanes One width per segment, expressed in data pins (1, 2 or 4).
 * Unsupported widths are rejected before asserting chip select.
 * \param[in] count Positive phase count, at most NX_SPI_MAX_SEGMENTS.
 * \param[in] deadline Finite absolute deadline including direction and tail.
 * \param[out] complete Bytes whose completed frames the controller observed.
 * Unchanged on admission rejection. Caller spans are released on return. A
 * failed wire drain can retain static CS until explicit recovery succeeds.
 */
nx_result_t nx_spi_multiline_transfer(const nx_spi_multiline_port_t* port,
                                      const nx_spi_segment_t* phases,
                                      const uint8_t* lanes, size_t count,
                                      nx_time_us_t deadline, size_t* complete);
/** \brief Re-establish idle and inactive CS after a failed operation. */
nx_result_t nx_spi_multiline_recover(const nx_spi_multiline_port_t* port);
#ifdef __cplusplus
}
#endif
#endif
