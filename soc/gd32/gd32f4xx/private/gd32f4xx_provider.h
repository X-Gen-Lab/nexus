/**
 * \file            gd32f4xx_provider.h
 * \brief           Private GD32F4xx GPIO and USART controller owners
 * \author          Nexus Team
 */
#ifndef NX_GD32F4XX_PROVIDER_H
#define NX_GD32F4XX_PROVIDER_H

#include "../../common/uart/gd_uart.h"
#include "gd32f4xx_gpio.h"
#include "gd32f4xx_rcu.h"
#include "gd32f4xx_usart.h"
#include "nexus/core/platform_lifecycle.h"
#include "nexus/io/gpio.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t registers;
    uint32_t mask;
    uint32_t initial;
    uint8_t output_type;
} nx_gd32_gpio_config_t;

typedef struct {
    const nx_gd32_gpio_config_t* config;
    uint32_t saved_mode;
    uint32_t saved_speed;
    uint32_t saved_pull;
    uint16_t saved_type;
    uint16_t saved_output;
    bool ready;
} nx_gd32_gpio_state_t;

typedef struct {
    uint32_t registers;
    uint32_t mask;
    uint32_t pull;
} nx_gd32_gpio_input_config_t;

typedef struct {
    const nx_gd32_gpio_input_config_t* config;
    uint32_t saved_mode;
    uint32_t saved_pull;
} nx_gd32_gpio_input_t;

/** \brief Read-only port operations for a statically authorized input view. */
extern const nx_gpio_ops_t nx_gd32_gpio_input_ops;
nx_result_t nx_gd32_gpio_input_admit(nx_gd32_gpio_input_t* state,
                                     const nx_gd32_gpio_input_config_t* config);
nx_result_t
nx_gd32_gpio_input_prepare(nx_gd32_gpio_input_t* state,
                           const nx_gd32_gpio_input_config_t* config);
nx_result_t nx_gd32_gpio_input_close(nx_gd32_gpio_input_t* state);

extern const nx_gpio_ops_t nx_gd32_gpio_ops;

/** \brief Validate immutable GPIO metadata before Platform effects.
 * \param[in,out] state: Zero initialized, unowned static storage.
 * \param[in] config: Immutable bank, authorization mask and initial level.
 * \return SUCCESS or rejection without writes or retained references.
 * \note Privileged unmasked task; prepare rechecks shared clock availability.
 */
nx_result_t nx_gd32_gpio_admit(nx_gd32_gpio_state_t* state,
                               const nx_gd32_gpio_config_t* config);
/**
 * \brief Admit a static GPIO output view after shared bank clocks are live.
 * \param[in,out] state: Zero initialized unowned storage, retained until close.
 * \param[in] config: Immutable authorized bank, mask and initial output.
 * \return SUCCESS or INVALID/STATE/BUSY before any change; IO retains the
 *         captured receipt for verified close after a hardware write failure.
 * \note Single privileged unmasked task owns prepare/close and serialized I/O.
 *       Shared bank clocks belong to the platform resource owner.
 */
nx_result_t nx_gd32_gpio_prepare(nx_gd32_gpio_state_t* state,
                                 const nx_gd32_gpio_config_t* config);
/**
 * \brief Restore only the GPIO fields captured by this static view.
 * \param[in,out] state: Same storage, callers and IRQ users already joined.
 * \return SUCCESS after restoration; BUSY/IO keeps the I/O face closed
 *         and retains the receipt for retry.
 * \note Single privileged unmasked task; no hidden owner or allocation.
 */
nx_result_t nx_gd32_gpio_close(nx_gd32_gpio_state_t* state);
/** \brief Query the explicitly owned monotonic timer domain. */
bool nx_gd32_system_ready(void);
/** \brief Start reset-only IRC16M/TIMER1 after all static admissions. */
nx_platform_start_result_t nx_gd32_system_start(void);
/** \brief Acquire only shared GPIO and UART route resources. */
nx_result_t nx_gd32_resources_acquire(void);
/** \brief Restore the selected route after its controllers have stopped. */
nx_result_t nx_gd32_resources_release(void);
/** \brief End the time domain after all old clock users have joined. */
nx_result_t nx_gd32_system_release(bool started);
/** \brief Fixed timebase vector; no other owner may acquire TIMER1. */
void TIMER1_IRQHandler(void);

#ifdef __cplusplus
}
#endif
#endif /* NX_GD32F4XX_PROVIDER_H */
