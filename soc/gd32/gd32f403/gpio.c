/**
 * \file            gpio.c
 * \brief           GD32F403 PF0 output with verified pin and clock restoration
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gpio.h"
#include "gd32f403_rcu.h"
#include "nexus/arch/arch.h"

#define PF0_MODE_FIELDS (GPIO_CTL0_MD0 | GPIO_CTL0_CTL0)

/** \brief Restrict lifecycle transitions to a privileged unmasked task. */
static bool lifecycle_context(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

/** \brief Read both the lock key and PF0 selection in one port snapshot. */
static bool pin_locked(void) {
    const uint32_t bits = GPIO_LOCK_LKK | GPIO_PIN_0;
    return (GPIO_LOCK(GPIOF) & bits) == bits;
}

nx_result_t nx_gd403_gpio_admit(nx_gd403_gpio_state_t* state,
                                const nx_gd403_gpio_config_t* config) {
    if (state == NULL || config == NULL || config->registers != GPIOF ||
        config->mask != GPIO_PIN_0 || (config->initial & ~config->mask) != 0U)
        return NX_ERROR_INVALID;
    if (!lifecycle_context())
        return NX_ERROR_CONTEXT;
    return state->config == NULL ? NX_SUCCESS : NX_ERROR_BUSY;
}

/** \brief Drop only the clock acquired by this owner, keeping a failed receipt.
 */
static nx_result_t release_gate(nx_gd403_gpio_state_t* state) {
    if (state->gate_owned) {
        rcu_periph_clock_disable(RCU_GPIOF);
        nx_arch_dsb();
        if ((RCU_APB2EN & RCU_APB2EN_PFEN) != 0U)
            return NX_ERROR_IO;
    }
    state->gate_owned = false;
    state->config = NULL;
    return NX_SUCCESS;
}

nx_result_t nx_gd403_gpio_prepare(nx_gd403_gpio_state_t* state,
                                  const nx_gd403_gpio_config_t* config) {
    nx_result_t result = nx_gd403_gpio_admit(state, config);
    if (result != NX_SUCCESS)
        return result;

    const nx_arch_irq_state_t irq = nx_arch_irq_save();
    state->gate_owned = (RCU_APB2EN & RCU_APB2EN_PFEN) == 0U;
    state->config = config;
    if (state->gate_owned) {
        rcu_periph_clock_enable(RCU_GPIOF);
        nx_arch_dsb();
    }
    if ((RCU_APB2EN & RCU_APB2EN_PFEN) == 0U) {
        result = NX_ERROR_IO;
    } else if (pin_locked()) {
        result = release_gate(state);
        if (result == NX_SUCCESS)
            result = NX_ERROR_BUSY;
    } else {
        state->saved_mode = GPIO_CTL0(GPIOF) & PF0_MODE_FIELDS;
        state->saved_output = GPIO_OCTL(GPIOF) & config->mask;
        state->pins_saved = true;
        /* Output speed lives in MD0. An input has no output speed to retain.
         * The SPL leaves the separate very-high-speed SPD bit unchanged. */
        uint32_t speed = state->saved_mode & GPIO_CTL0_MD0;
        if (speed == 0U)
            speed = GPIO_OSPEED_2MHZ;
        GPIO_BOP(GPIOF) =
            config->initial | ((config->mask & ~config->initial) << 16U);
        gpio_init(GPIOF, GPIO_MODE_OUT_PP, speed, config->mask);
        nx_arch_dsb();
        if ((GPIO_CTL0(GPIOF) & PF0_MODE_FIELDS) != speed ||
            (GPIO_OCTL(GPIOF) & config->mask) != config->initial)
            result = NX_ERROR_IO;
        else
            state->ready = true;
    }
    nx_arch_irq_restore(irq);
    return result;
}

nx_result_t nx_gd403_gpio_close(nx_gd403_gpio_state_t* state) {
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (!lifecycle_context())
        return NX_ERROR_CONTEXT;
    if (state->config == NULL)
        return NX_SUCCESS;

    const nx_arch_irq_state_t irq = nx_arch_irq_save();
    state->ready = false;
    nx_result_t result = NX_SUCCESS;
    if (state->pins_saved) {
        if ((RCU_APB2EN & RCU_APB2EN_PFEN) == 0U) {
            result = NX_ERROR_IO;
        } else if (pin_locked()) {
            result = NX_ERROR_BUSY;
        } else {
            /* Float before restoring the incoming output latch and mode. */
            gpio_init(GPIOF, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_2MHZ,
                      GPIO_PIN_0);
            GPIO_BOP(GPIOF) = state->saved_output |
                              ((GPIO_PIN_0 & ~state->saved_output) << 16U);
            GPIO_CTL0(GPIOF) = (GPIO_CTL0(GPIOF) & ~(uint32_t)PF0_MODE_FIELDS) |
                               state->saved_mode;
            nx_arch_dsb();
            if ((GPIO_CTL0(GPIOF) & PF0_MODE_FIELDS) != state->saved_mode ||
                (GPIO_OCTL(GPIOF) & GPIO_PIN_0) != state->saved_output)
                result = NX_ERROR_IO;
            else
                state->pins_saved = false;
        }
    }
    if (result == NX_SUCCESS)
        result = release_gate(state);
    nx_arch_irq_restore(irq);
    return result;
}

/** \brief Write one atomic bit operation after checking the static view. */
static nx_result_t write(void* context, uint32_t set, uint32_t reset) {
    const nx_gd403_gpio_state_t* state = context;
    if (state == NULL || !state->ready)
        return NX_ERROR_STATE;
    if ((set & reset) != 0U)
        return NX_ERROR_INVALID;
    if (((set | reset) & ~state->config->mask) != 0U)
        return NX_ERROR_PERMISSION;
    GPIO_BOP(GPIOF) = set | (reset << 16U);
    return NX_SUCCESS;
}

/** \brief Sample the pad and expose only the authorized PF0 bit. */
static nx_result_t read(const void* context, uint32_t* value) {
    const nx_gd403_gpio_state_t* state = context;
    if (value == NULL)
        return NX_ERROR_INVALID;
    if (state == NULL || !state->ready)
        return NX_ERROR_STATE;
    *value = gpio_input_port_get(GPIOF) & state->config->mask;
    return NX_SUCCESS;
}

/** \brief Toggle through BOP under the caller's serialized-writer contract. */
static nx_result_t toggle(void* context, uint32_t mask) {
    const nx_gd403_gpio_state_t* state = context;
    if (state == NULL || !state->ready)
        return NX_ERROR_STATE;
    if ((mask & ~state->config->mask) != 0U)
        return NX_ERROR_PERMISSION;
    const uint32_t high = gpio_output_port_get(GPIOF) & mask;
    GPIO_BOP(GPIOF) = (mask & ~high) | (high << 16U);
    return NX_SUCCESS;
}

const nx_gpio_ops_t nx_gd403_gpio_ops = {
    .write = write, .read = read, .toggle = toggle};
