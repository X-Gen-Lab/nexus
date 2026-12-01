/**
 * \file            spi_frames.h
 * \brief           Private F103RB SPI2 frame binding and retained ownership
 * \author          Nexus Team
 */
#ifndef NEXUS_STM32F1_SPI_FRAMES_H
#define NEXUS_STM32F1_SPI_FRAMES_H

#include "drivers/gpio/instance.h"
#include "nexus/io/spi_frames.h"

#ifdef __cplusplus
extern "C" {
#endif

/** \brief Immutable SPI2 wire tuple retained through close. */
typedef struct {
    SPI_TypeDef* registers;
    GPIO_TypeDef* gpio;
    uint32_t clock_hz;
    uint32_t maximum_hz;
    uint8_t priority;
    nx_spi_frames_config_t wire;
} nx_stm32f1_spi_frames_config_t;

/** \brief Static controller, one payload loan and its exact cold receipts. */
typedef struct {
    nx_stm32f1_pads_t pads;
    const nx_stm32f1_spi_frames_config_t* config;
    nx_spi_frames_request_t* active;
    uint64_t generation;
    nx_time_us_t drain_deadline;
    uint16_t sent;
    uint16_t received;
    nx_result_t terminal;
    uint16_t control;
    uint8_t previous_priority;
    bool gate_owned;
    bool peripheral_owned;
    bool vector_owned;
    bool ready;
    bool closing;
    bool faulted;
    bool crc_received;
} nx_stm32f1_spi_frames_t;

/** \brief Task-only validation of the selected route before hardware writes. */
nx_result_t
nx_stm32f1_spi_frames_admit(const nx_stm32f1_spi_frames_t* state,
                            const nx_stm32f1_spi_frames_config_t* config);
/** \brief Task-only cold acquire, with receipts retained on failure. */
nx_result_t
nx_stm32f1_spi_frames_prepare(nx_stm32f1_spi_frames_t* state,
                              const nx_stm32f1_spi_frames_config_t* config);
/** \brief Task-only close after NSS, register and vector withdrawal. */
nx_result_t nx_stm32f1_spi_frames_close(nx_stm32f1_spi_frames_t* state);
/** \brief The selected SPI2 vector advances at most one RX and one TX word. */
void nx_stm32f1_spi_frames_irq(nx_stm32f1_spi_frames_t* state);
extern const nx_spi_frames_ops_t nx_stm32f1_spi_frames_ops;

#ifdef __cplusplus
}
#endif
#endif
