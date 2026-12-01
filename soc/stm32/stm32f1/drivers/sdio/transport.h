/**
 * \file            transport.h
 * \brief           Private STM32F103ZE single-sector SDIO transport
 * \author          Nexus Team
 */
#ifndef NEXUS_STM32F1_SDIO_TRANSPORT_H
#define NEXUS_STM32F1_SDIO_TRANSPORT_H

#include "nexus/core/time.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NX_STM32F1_SDIO_R1_ERRORS UINT32_C(0xffffe008)
#define NX_STM32F1_SDIO_R5_ERRORS UINT32_C(0x0000cb00)
#define NX_STM32F1_SDIO_OCR_3V3   UINT32_C(0x00300000)

typedef enum {
    NX_STM32F1_SDIO_NONE,
    NX_STM32F1_SDIO_SHORT,
    NX_STM32F1_SDIO_OCR,
    NX_STM32F1_SDIO_LONG
} nx_stm32f1_sdio_response_t;

typedef struct {
    uint32_t words[4];
} nx_stm32f1_sdio_reply_t;

#if defined(NX_STM32F1_SDIO_RX_DMA) || defined(NX_STM32F1_SDIO_TX_DMA) ||      \
    defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA)
#define NX_STM32F1_SDIO_DMA 1
typedef enum {
    NX_STM32F1_SDIO_DMA_OFF,
    NX_STM32F1_SDIO_DMA_READ,
    NX_STM32F1_SDIO_DMA_WRITE
} nx_stm32f1_sdio_dma_mode_t;
#endif
#if defined(NX_STM32F1_SDIO_RX_DMA_IRQ) ||                                     \
    defined(NX_STM32F1_SDIO_TX_DMA_IRQ) ||                                     \
    defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA_IRQ)
#define NX_STM32F1_SDIO_DATA_IRQ 1
#endif

typedef struct {
    uint8_t phase;
#if defined(NX_STM32F1_SDIO_DMA)
    uint8_t dma_mode;
    bool dma_gate_owned;
    bool dma_armed;
#endif
#if defined(NX_STM32F1_SDIO_DATA_IRQ)
    uint8_t previous_priority;
    bool irq_owned;
    volatile bool data_irq_seen;
#endif
} nx_stm32f1_sdio_t;

/** \brief Acquire a reset host and start its 1-bit identification clock.
 * \note Zero-initialize once. One privileged Thread owner serializes calls and
 *       arranges safe pads, card supply and card power-on timing. After any
 *       failure, close can be used to withdraw a retained host receipt.
 */
nx_result_t nx_stm32f1_sdio_open(nx_stm32f1_sdio_t* host,
                                 nx_time_us_t deadline);

/** \brief Wait for the selected identification clock to settle. */
nx_result_t nx_stm32f1_sdio_startup_clocks(nx_time_us_t deadline);

/** \brief Send one CPSM command and publish raw response words on success.
 * \note The caller owns card protocol, errors in R1 and command sequencing.
 */
nx_result_t nx_stm32f1_sdio_command(nx_stm32f1_sdio_t* host, uint8_t index,
                                    uint32_t argument,
                                    nx_stm32f1_sdio_response_t response,
                                    nx_stm32f1_sdio_reply_t* reply,
                                    nx_time_us_t deadline);

/** \brief Receive one 512-byte CMD17 transfer from a selected SD card.
 * \note The caller supplies the already translated SDSC/SDHC command address.
 *       In DMA mode the supplied buffer must be owned provider storage and
 *       stay live until withdrawal. In PIO mode the input is unretained.
 *       A failed started operation requires host close before another command.
 */
nx_result_t nx_stm32f1_sdio_read_sector(nx_stm32f1_sdio_t* host,
                                        uint32_t argument, void* data,
                                        size_t word_count,
                                        nx_time_us_t deadline);

#if defined(NX_STM32F1_SDIO_MMC)
/** \brief Read the selected eMMC's fixed 512-byte EXT_CSD with CMD8. */
nx_result_t nx_stm32f1_sdio_read_ext_csd(nx_stm32f1_sdio_t* host, void* data,
                                         nx_time_us_t deadline);
#endif

#if defined(NX_STM32F1_SDIO_FUNCTION_PAYLOAD)
/** \brief Confirm the one-bit controller has no live command or data. */
bool nx_stm32f1_sdio_function_idle(const nx_stm32f1_sdio_t* host);
#endif
#if defined(NX_STM32F1_SDIO_FUNCTION_READ)
/** \brief Arm finite receive blocks, then issue one CMD53 and validate R5.
 * \note The selected DMA path uses one private 512-byte buffer through drain.
 */
nx_result_t
nx_stm32f1_sdio_function_begin_read(nx_stm32f1_sdio_t* host, uint32_t argument,
                                    uint16_t unit_bytes, uint32_t bytes,
                                    uint32_t* dma_buffer, bool* abort_pending,
                                    nx_time_us_t deadline);
/** \brief Poll DMA completion or consume at most eight PIO FIFO words.
 * \note BUSY retains the active data path and buffer ownership.
 */
nx_result_t nx_stm32f1_sdio_function_read_step(nx_stm32f1_sdio_t* host,
                                               uint8_t* buffer, uint32_t bytes,
                                               uint32_t* copied,
                                               nx_time_us_t deadline);
#endif

#if defined(NX_STM32F1_SDIO_FUNCTION_WRITE)
enum { NX_STM32F1_SDIO_FUNCTION_WRITE_MAX = 32U };

/** \brief Verify R5 before queueing a complete one-bit FIFO-sized write. */
nx_result_t
nx_stm32f1_sdio_function_begin_write(nx_stm32f1_sdio_t* host, uint32_t argument,
                                     const uint8_t* data, uint16_t unit_bytes,
                                     uint32_t bytes, bool* abort_pending,
                                     nx_time_us_t deadline);
/** \brief Wait for card CRC and end of busy, then withdraw the data path. */
nx_result_t nx_stm32f1_sdio_function_write_step(nx_stm32f1_sdio_t* host,
                                                nx_time_us_t deadline);
/** \brief Observe the owned socket DAT0 pin after write or abort. */
bool nx_stm32f1_sdio_function_data_idle(void);
/** \brief Check that stopping the DPSM will leave no active write block. */
bool nx_stm32f1_sdio_function_write_withdrawable(void);
#endif

/** \brief Send one 512-byte CMD24 transfer with a positive card CRC token.
 * \note The caller owns write admission and subsequent card ready polling.
 *       In DMA mode the input must be owned provider storage and stay live
 *       until withdrawal. In PIO mode the input is unretained. A failed
 *       started operation retains the host, and the sector may have changed.
 */
nx_result_t nx_stm32f1_sdio_write_sector(nx_stm32f1_sdio_t* host,
                                         uint32_t argument, const void* data,
                                         size_t word_count,
                                         nx_time_us_t deadline);

/** \brief Withdraw CPSM/DPSM and discard RX FIFO without stopping the clock. */
nx_result_t nx_stm32f1_sdio_quiesce(nx_stm32f1_sdio_t* host,
                                    nx_time_us_t deadline);

/** \brief Withdraw the host with a finite bound and release its gate.
 * \note Failure retains ownership for retry. The caller still owns card state
 *       and physical power, so host close does not authorize another card.
 */
nx_result_t nx_stm32f1_sdio_close(nx_stm32f1_sdio_t* host,
                                  nx_time_us_t deadline);

#if defined(NX_STM32F1_SDIO_DMA)
/** \brief Own and retire only the dedicated normal-transfer channel. */
nx_result_t nx_stm32f1_sdio_dma_prepare(nx_stm32f1_sdio_t* host,
                                        nx_stm32f1_sdio_dma_mode_t mode);
nx_result_t nx_stm32f1_sdio_dma_release(nx_stm32f1_sdio_t* host);
#endif

#if defined(NX_STM32F1_SDIO_DATA_IRQ)
/** \brief Lease only the SDIO data vector with no source enabled. */
nx_result_t nx_stm32f1_sdio_data_irq_prepare(nx_stm32f1_sdio_t* host,
                                             uint8_t priority);
/** \brief Return the vector priority after source and pending withdrawal. */
nx_result_t nx_stm32f1_sdio_data_irq_release(nx_stm32f1_sdio_t* host);
/** \brief Latch a data event without clearing the final completion facts. */
void nx_stm32f1_sdio_data_irq(nx_stm32f1_sdio_t* host);
#endif

#if defined(NX_STM32F1_SDIO_4BIT)
/** \brief Confirm the selected clock and four-lane controller mode. */
bool nx_stm32f1_sdio_four_bit_ready(void);
/** \brief Change the host bus width only while both state machines are idle. */
nx_result_t nx_stm32f1_sdio_set_width(nx_stm32f1_sdio_t* host, bool wide,
                                      nx_time_us_t deadline);
#endif

#ifdef __cplusplus
}
#endif
#endif
