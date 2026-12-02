/**
 * \file            gd_uart.h
 * \brief           Private GD32 USART0 IRQ byte and event transport
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_UART_H
#define NX_GD_UART_H
#ifdef GD32F403
#include "gd32f403_usart.h"
#else
#include "gd32f4xx_usart.h"
#endif
#include "nexus/io/uart.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t registers;
    uint32_t baud;
    nx_uart_rx_event_t* rx_storage;
    size_t rx_capacity;
    uint8_t priority;
    uint8_t lin_break_bits; /**< Zero for ordinary UART, otherwise 10 or 11. */
} nx_gd32_uart_config_t;

typedef struct {
    const nx_gd32_uart_config_t* config;
    nx_uart_tx_request_t* volatile active;
    volatile size_t transferred;
    volatile size_t head;
    size_t tail;
    volatile size_t queued;
    nx_result_t terminal_result;
    volatile bool terminal;
    volatile bool draining;
    volatile bool lost;
    bool closing;
    uint8_t saved_irq_priority;
} nx_gd32_uart_state_t;

extern const nx_uart_ops_t nx_gd32_uart_ops;

/** \brief Validate UART metadata and idle NVIC before Platform effects.
 * \param[in,out] state: Zero initialized, sole controller storage.
 * \param[in] config: Immutable controller, baud, RX storage and priority.
 * \return SUCCESS or rejection without writes or retained references.
 * \note Privileged unmasked task; prepare rechecks live hardware after gates.
 */
nx_result_t nx_gd32_uart_admit(nx_gd32_uart_state_t* state,
                               const nx_gd32_uart_config_t* config);

/**
 * \brief Start one USART0 8N1 RX-events and IRQ-TX software reference.
 * \param[in,out] state: Zero initialized sole controller owner.
 * \param[in] config: Static registers, baud and caller-provided event storage.
 * \return SUCCESS or rejection without a request/buffer borrow.
 * \note Platform already owns its GPIO/USART clocks, AF route and live clock.
 *       No scheduler is started. State/config/storage outlive all IRQ users.
 */
nx_result_t nx_gd32_uart_prepare(nx_gd32_uart_state_t* state,
                                 const nx_gd32_uart_config_t* config);
/**
 * \brief Close admission, drain TX, then withdraw RX and UART IRQ.
 * \param[in,out] state: Sole unmasked task owner, users joined before close.
 * \return SUCCESS, BUSY for an outstanding borrow, or INVALID/IO.
 * \note BUSY retains hardware and storage; cancel/deadline do not revoke loans.
 */
nx_result_t nx_gd32_uart_close(nx_gd32_uart_state_t* state);
/**
 * \brief Validate one transport's exact READY/QUEUED request without effects.
 * \param[in,out] context: Exact static UART state used by its interface.
 * \param[in] request: Live descriptor and unchanged payload, never retained.
 * \return Same rejection checks as direct or adapter-admitted transport start.
 * \note One unmasked task executor; no lock, hardware write or admission.
 */
nx_result_t nx_gd32_uart_validate(void* context,
                                  const nx_uart_tx_request_t* request);
/**
 * \brief Progress one bounded USART0 hardware fact, never settle a request.
 * \param[in,out] state: Same controller storage, live through IRQ withdrawal.
 * \note USART0 vector only. Task service handles deadlines and final
 * settlement.
 */
void nx_gd32_uart_irq(nx_gd32_uart_state_t* state);

#ifdef __cplusplus
}
#endif
#endif /* NX_GD_UART_H */
