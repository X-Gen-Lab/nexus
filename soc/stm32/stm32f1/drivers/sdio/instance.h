/**
 * \file            instance.h
 * \brief           Private STM32F103ZE SD memory block binding.
 * \author          Nexus Team
 */
#ifndef NEXUS_STM32F1_SDIO_INSTANCE_H
#define NEXUS_STM32F1_SDIO_INSTANCE_H

#include "drivers/gpio/instance.h"
#include "drivers/sdio/transport.h"
#include "nexus/io/block.h"
#if defined(NX_STM32F1_SDIO_FUNCTION)
#include "nexus/io/sdio_io.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** \brief One exact socket with owned pad and host receipts. */
typedef struct {
    nx_stm32f1_pads_t port_c;
    nx_stm32f1_pads_t port_d;
    nx_block_geometry_t geometry;
    nx_stm32f1_sdio_t host;
    nx_block_state_t state;
    uint16_t rca;
    bool removed;
    bool allow_write;
#if defined(NX_STM32F1_SDIO_FUNCTION)
    uint8_t functions;
    uint8_t enabled_functions;
#endif
#if defined(NX_STM32F1_SDIO_FUNCTION_PAYLOAD)
    nx_sdio_io_request_t* request;
    uint16_t function_block_bytes[7];
    uint16_t max_function_blocks;
#if defined(NX_STM32F1_SDIO_FUNCTION_READ)
    uint32_t copied;
#endif
    nx_result_t terminal;
    bool abort_pending;
#endif
#if defined(NX_STM32F1_SDIO_DMA)
    uint32_t dma_sector[128];
#endif
#if defined(NX_STM32F1_SDIO_4BIT)
    bool wide_requested;
    bool wide_receipt;
#endif
} nx_stm32f1_sdio_block_t;

/** \brief Acquire the exact 1-bit socket pads without probing its card. */
nx_result_t nx_stm32f1_sdio_block_prepare(nx_stm32f1_sdio_block_t* state);
/** \brief Withdraw the card and host before restoring socket pads. */
nx_result_t nx_stm32f1_sdio_block_close(nx_stm32f1_sdio_block_t* state);

/** \brief Check Thread ownership, socket clocks and the finite deadline. */
nx_result_t nx_stm32f1_sdio_socket_check(const nx_stm32f1_sdio_block_t* state,
                                         nx_time_us_t deadline);
/** \brief Observe the carrier's debounced active-low media presence. */
bool nx_stm32f1_sdio_socket_present(void);
/** \brief Observe the shared host lifecycle without issuing protocol work. */
nx_block_state_t nx_stm32f1_sdio_socket_state(const void* context);
/** \brief Return the stopped socket's channel and pad receipts. */
nx_result_t nx_stm32f1_sdio_socket_release(nx_stm32f1_sdio_block_t* state);

/** \brief Acquire a socket explicitly allowed to request CMD24 writes. */
nx_result_t nx_stm32f1_sdio_block_prepare_write(nx_stm32f1_sdio_block_t* state);

#if defined(NX_STM32F1_SDIO_4BIT)
/** \brief Acquire all four data pads for a read-only SDHC session. */
nx_result_t
nx_stm32f1_sdio_block_prepare_four_bit(nx_stm32f1_sdio_block_t* state);
/** \brief Acquire the four-lane socket with explicit CMD24 admission. */
nx_result_t
nx_stm32f1_sdio_block_prepare_four_bit_write(nx_stm32f1_sdio_block_t* state);
#endif

#if defined(NX_STM32F1_SDIO_RX_DMA)
nx_result_t
nx_stm32f1_sdio_block_prepare_four_bit_dma(nx_stm32f1_sdio_block_t* state);
#endif
#if defined(NX_STM32F1_SDIO_RX_DMA_IRQ)
/** \brief Acquire the SDHC receive lane and exclusive SDIO data vector. */
nx_result_t
nx_stm32f1_sdio_block_prepare_four_bit_dma_irq(nx_stm32f1_sdio_block_t* state,
                                               uint8_t priority);
#endif

#if defined(NX_STM32F1_SDIO_TX_DMA)
/** \brief Acquire a four-line socket with finite CMD24 DMA admission. */
nx_result_t nx_stm32f1_sdio_block_prepare_four_bit_dma_write(
    nx_stm32f1_sdio_block_t* state);
#endif
#if defined(NX_STM32F1_SDIO_TX_DMA_IRQ)
/** \brief Acquire the CMD24 transmit lane and exclusive SDIO data vector. */
nx_result_t nx_stm32f1_sdio_block_prepare_four_bit_dma_irq_write(
    nx_stm32f1_sdio_block_t* state, uint8_t priority);
#endif

extern const nx_block_ops_t nx_stm32f1_sdio_block_ops;
extern const nx_block_ops_t nx_stm32f1_sdio_block_write_ops;

#if defined(NX_STM32F1_SDIO_FUNCTION)
/** \brief Withdraw SD I/O functions and host, then restore socket pins. */
nx_result_t nx_stm32f1_sdio_function_close(nx_stm32f1_sdio_block_t* state);
extern const nx_block_ops_t nx_stm32f1_sdio_function_block_ops;
extern const nx_sdio_io_ops_t nx_stm32f1_sdio_function_ops;
#endif
#if defined(NX_STM32F1_SDIO_FUNCTION_READ)
extern const nx_sdio_io_ops_t nx_stm32f1_sdio_function_read_ops;
#endif
#if defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA)
/** \brief Take the one-bit function socket and its finite receive lane. */
nx_result_t
nx_stm32f1_sdio_function_read_dma_prepare(nx_stm32f1_sdio_block_t* state);
#endif
#if defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA_IRQ)
/** \brief Select the same finite DMA lane with the SDIO data IRQ source. */
nx_result_t
nx_stm32f1_sdio_function_read_dma_irq_prepare(nx_stm32f1_sdio_block_t* state,
                                              uint8_t priority);
#endif
#if defined(NX_STM32F1_SDIO_DATA_IRQ)
/** \brief Bound SDIO vector entry for the selected socket owner. */
void nx_stm32f1_sdio_irq(nx_stm32f1_sdio_block_t* state);
#endif
#if defined(NX_STM32F1_SDIO_FUNCTION_WRITE)
extern const nx_sdio_io_ops_t nx_stm32f1_sdio_function_write_ops;
#endif
#if defined(NX_STM32F1_SDIO_FUNCTION_PAYLOAD)
/** \brief Take the function socket under its selected CMD53 block bound. */
nx_result_t
nx_stm32f1_sdio_function_payload_prepare(nx_stm32f1_sdio_block_t* state,
                                         uint16_t max_blocks);
#endif

#if defined(NX_STM32F1_SDIO_MMC)
/** \brief Read-only eMMC with its own activation sequence. */
extern const nx_block_ops_t nx_stm32f1_sdio_mmc_ops;
#endif

#ifdef __cplusplus
}
#endif
#endif
