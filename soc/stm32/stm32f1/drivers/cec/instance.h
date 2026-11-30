/**
 * \file            instance.h
 * \brief           Exact STM32F100RB CEC link and its static frame storage.
 * \author          Nexus Team
 */
#ifndef NEXUS_STM32F1_CEC_INSTANCE_H
#define NEXUS_STM32F1_CEC_INSTANCE_H

#include "drivers/gpio/instance.h"
#include "nexus/core/time.h"
#include "nexus/io/cec.h"

#ifdef __cplusplus
extern "C" {
#endif

/** \brief One default PB8 CEC endpoint for a serialized Thread owner. */
typedef struct {
    nx_stm32f1_pads_t pad;
    uint8_t tx[NX_CEC_FRAME_BYTES - 1U];
    uint8_t rx[NX_CEC_FRAME_BYTES];
    nx_result_t tx_result;
    nx_result_t rx_result;
    uint8_t tx_size;
    uint8_t tx_next;
    uint8_t rx_size;
    uint8_t address;
    uint8_t saved_priority;
    bool tx_submitted;
    bool receiving;
    bool rx_ready;
    bool clock_owned;
    bool controls_owned;
    bool vector_owned;
    bool afio_added;
    bool live;
    bool stopping;
} nx_stm32f1_cec_t;

extern const nx_cec_ops_t nx_stm32f1_cec_ops;

/** \brief Validate the fixed endpoint and its vector without effects. */
nx_result_t nx_stm32f1_cec_admit(const nx_stm32f1_cec_t* state, uint8_t address,
                                 uint8_t priority);

/** \brief Claim a reset endpoint with one assigned logical address, 0..14.
 * \note Zero-initialize the state once. PB8 requires an external pull-up.
 *       After a partial failure use close to release acquired receipts.
 */
nx_result_t nx_stm32f1_cec_prepare(nx_stm32f1_cec_t* state, uint8_t address,
                                   uint8_t priority);

/** \brief Drain and disable the endpoint with a finite absolute deadline.
 * \note An accepted transmission may complete on the wire while draining.
 *       On timeout the peripheral, IRQ and pad receipts are retained for
 *       retry. Releasing a stuck CEC bus by forced reset is outside this API.
 */
nx_result_t nx_stm32f1_cec_close(nx_stm32f1_cec_t* state,
                                 nx_time_us_t deadline);

/** \brief Close the platform-owned endpoint with a bounded drain. */
nx_result_t nx_stm32f1_cec_stop(nx_stm32f1_cec_t* state);

/** \brief Service the statically attached CEC vector. */
void nx_stm32f1_cec_irq(nx_stm32f1_cec_t* state);

#ifdef __cplusplus
}
#endif
#endif
