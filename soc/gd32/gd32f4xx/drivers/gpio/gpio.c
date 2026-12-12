/**
 * \file            gpio.c
 * \brief           GD32 GPIO authorization using the official SPL operations
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-14
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gd32f4xx_provider.h"
#include "nexus/arch/arch.h"

/** \brief Expand the selected pins to their independent two-bit fields. */
static uint32_t mode_mask(uint32_t mask) {
    uint32_t fields = 0U;
    for (unsigned pin = 0U; pin < 16U; ++pin) {
        if ((mask & (UINT32_C(1) << pin)) != 0U)
            fields |= UINT32_C(3) << (2U * pin);
    }
    return fields;
}

/** \brief Admit cold state only; GPIO I/O itself remains task/IRQ bounded. */
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

static bool gate_live(uint32_t port) {
    const uint32_t bank = UINT32_C(1) << ((port - GPIOA) / 0x400U);
    return (RCU_AHB1EN & bank) != 0U && (RCU_AHB1RST & bank) == 0U;
}

/** \brief Observe removal of the previous driver before changing its latch. */
static bool float_pads(uint32_t port, uint32_t mask, uint32_t fields) {
    gpio_mode_set(port, GPIO_MODE_INPUT, GPIO_PUPD_NONE, mask);
    nx_arch_dsb();
    return (GPIO_CTL(port) & fields) == 0U && (GPIO_PUD(port) & fields) == 0U;
}

nx_result_t nx_gd32_gpio_admit(nx_gd32_gpio_state_t* state,
                               const nx_gd32_gpio_config_t* config) {
    if (state == NULL || config == NULL || config->mask == 0U ||
        (config->mask & ~UINT32_C(0xffff)) != 0U ||
        (config->initial & ~config->mask) != 0U ||
        (config->output_type != GPIO_OTYPE_PP &&
         config->output_type != GPIO_OTYPE_OD) ||
        config->registers < GPIOA || config->registers > GPIOI ||
        (config->registers - GPIOA) % 0x400U != 0U)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (state->config != NULL)
        return NX_ERROR_BUSY;
    return NX_SUCCESS;
}

nx_result_t nx_gd32_gpio_prepare(nx_gd32_gpio_state_t* state,
                                 const nx_gd32_gpio_config_t* config) {
    nx_result_t result = nx_gd32_gpio_admit(state, config);
    if (result != NX_SUCCESS)
        return result;
    uint32_t port = config->registers;
    if (!gate_live(port))
        return NX_ERROR_STATE;
    if ((GPIO_LOCK(port) & GPIO_LOCK_LKK) != 0U &&
        (GPIO_LOCK(port) & config->mask) != 0U)
        return NX_ERROR_BUSY;
    uint32_t fields = mode_mask(config->mask);
    state->saved_mode = GPIO_CTL(port) & fields;
    state->saved_type = (uint16_t)(GPIO_OMODE(port) & config->mask);
    state->saved_speed = GPIO_OSPD(port) & fields;
    state->saved_pull = GPIO_PUD(port) & fields;
    state->saved_output = (uint16_t)(GPIO_OCTL(port) & config->mask);
    state->config = config;
    state->ready = false;
    const bool open_drain = config->output_type == GPIO_OTYPE_OD;
    if (open_drain && !float_pads(port, config->mask, fields))
        return NX_ERROR_IO;
    const uint32_t expected_type = open_drain ? config->mask : 0U;
    /* SPL has separate set/reset writes. This single BOP store preserves the
     * public atomic mixed-mask contract and precedes enabling output mode. */
    GPIO_BOP(port) =
        config->initial | ((config->mask & ~config->initial) << 16U);
    gpio_output_options_set(port, config->output_type, GPIO_OSPEED_2MHZ,
                            config->mask);
    /* The public default preserves slew. SPL combines type and speed, so put
     * the captured selected speed fields back before enabling output mode. */
    GPIO_OSPD(port) = (GPIO_OSPD(port) & ~fields) | state->saved_speed;
    if (open_drain) {
        /* Release must never be enabled with the previous push-pull type. */
        nx_arch_dsb();
        if ((GPIO_OMODE(port) & config->mask) != expected_type ||
            (GPIO_OCTL(port) & config->mask) != config->initial)
            return NX_ERROR_IO;
    }
    gpio_mode_set(port, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, config->mask);
    nx_arch_dsb();
    if ((GPIO_CTL(port) & fields) != (fields & UINT32_C(0x55555555)) ||
        (GPIO_OMODE(port) & config->mask) != expected_type ||
        (GPIO_OSPD(port) & fields) != state->saved_speed ||
        (GPIO_PUD(port) & fields) != 0U ||
        (GPIO_OCTL(port) & config->mask) != config->initial)
        return NX_ERROR_IO;
    state->ready = true;
    return NX_SUCCESS;
}

nx_result_t nx_gd32_gpio_close(nx_gd32_gpio_state_t* state) {
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    const nx_gd32_gpio_config_t* config = state->config;
    if (config == NULL)
        return NX_SUCCESS;
    state->ready = false;
    uint32_t port = config->registers;
    if (!gate_live(port))
        return NX_ERROR_IO;
    if ((GPIO_LOCK(port) & GPIO_LOCK_LKK) != 0U &&
        (GPIO_LOCK(port) & config->mask) != 0U)
        return NX_ERROR_BUSY;
    uint32_t fields = mode_mask(config->mask);
    if (!float_pads(port, config->mask, fields))
        return NX_ERROR_IO;
    GPIO_BOP(port) =
        state->saved_output | ((config->mask & ~state->saved_output) << 16U);
    GPIO_OMODE(port) = (GPIO_OMODE(port) & ~config->mask) | state->saved_type;
    GPIO_OSPD(port) = (GPIO_OSPD(port) & ~fields) | state->saved_speed;
    GPIO_PUD(port) = (GPIO_PUD(port) & ~fields) | state->saved_pull;
    nx_arch_dsb();
    if ((GPIO_OMODE(port) & config->mask) != state->saved_type ||
        (GPIO_OCTL(port) & config->mask) != state->saved_output ||
        (GPIO_OSPD(port) & fields) != state->saved_speed ||
        (GPIO_PUD(port) & fields) != state->saved_pull)
        return NX_ERROR_IO;
    GPIO_CTL(port) = (GPIO_CTL(port) & ~fields) | state->saved_mode;
    nx_arch_dsb();
    if ((GPIO_CTL(port) & fields) != state->saved_mode ||
        (GPIO_OMODE(port) & config->mask) != state->saved_type ||
        (GPIO_OSPD(port) & fields) != state->saved_speed ||
        (GPIO_PUD(port) & fields) != state->saved_pull ||
        (GPIO_OCTL(port) & config->mask) != state->saved_output)
        return NX_ERROR_IO;
    state->config = NULL;
    return NX_SUCCESS;
}

/** \brief One atomic write constrained to the live immutable view. */
static nx_result_t write(void* context, uint32_t set, uint32_t reset) {
    nx_gd32_gpio_state_t* state = context;
    if (state == NULL || !state->ready)
        return NX_ERROR_STATE;
    if ((set & reset) != 0U)
        return NX_ERROR_INVALID;
    if (((set | reset) & ~state->config->mask) != 0U)
        return NX_ERROR_PERMISSION;
    GPIO_BOP(state->config->registers) = set | (reset << 16U);
    return NX_SUCCESS;
}

/** \brief Copy only authorized input bits, preserving output on failure. */
static nx_result_t read(const void* context, uint32_t* value) {
    const nx_gd32_gpio_state_t* state = context;
    if (value == NULL)
        return NX_ERROR_INVALID;
    if (state == NULL || !state->ready)
        return NX_ERROR_STATE;
    *value =
        gpio_input_port_get(state->config->registers) & state->config->mask;
    return NX_SUCCESS;
}

/** \brief Reuse GD32's dedicated toggle register under the writer contract. */
static nx_result_t toggle(void* context, uint32_t mask) {
    nx_gd32_gpio_state_t* state = context;
    if (state == NULL || !state->ready)
        return NX_ERROR_STATE;
    if ((mask & ~state->config->mask) != 0U)
        return NX_ERROR_PERMISSION;
    gpio_bit_toggle(state->config->registers, mask);
    return NX_SUCCESS;
}

const nx_gpio_ops_t nx_gd32_gpio_ops = {
    .write = write, .read = read, .toggle = toggle};

/** \brief Validate a read-only view before changing the pad mux. */
nx_result_t
nx_gd32_gpio_input_admit(nx_gd32_gpio_input_t* state,
                         const nx_gd32_gpio_input_config_t* config) {
    if (state == NULL || config == NULL || config->mask == 0U ||
        (config->mask & ~UINT32_C(0xffff)) != 0U ||
        config->pull > GPIO_PUPD_PULLDOWN || config->registers < GPIOA ||
        config->registers > GPIOI || (config->registers - GPIOA) % 0x400U != 0U)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    return state->config == NULL ? NX_SUCCESS : NX_ERROR_BUSY;
}

/** \brief Serialize updates to the shared port mode and bias fields. */
nx_result_t
nx_gd32_gpio_input_prepare(nx_gd32_gpio_input_t* state,
                           const nx_gd32_gpio_input_config_t* config) {
    nx_result_t result = nx_gd32_gpio_input_admit(state, config);
    if (result != NX_SUCCESS)
        return result;
    uint32_t port = config->registers;
    uint32_t bank = (port - GPIOA) / 0x400U;
    uint32_t fields = mode_mask(config->mask);
    nx_arch_irq_state_t irq = nx_arch_irq_save();
    if ((RCU_AHB1EN & (UINT32_C(1) << bank)) == 0U) {
        result = NX_ERROR_STATE;
    } else if ((GPIO_LOCK(port) & GPIO_LOCK_LKK) != 0U &&
               (GPIO_LOCK(port) & config->mask) != 0U) {
        result = NX_ERROR_BUSY;
    } else {
        state->saved_mode = GPIO_CTL(port) & fields;
        state->saved_pull = GPIO_PUD(port) & fields;
        state->config = config;
        gpio_mode_set(port, GPIO_MODE_INPUT, config->pull, config->mask);
        nx_arch_dsb();
        uint32_t bias = (fields & UINT32_C(0x55555555)) * config->pull;
        if ((GPIO_CTL(port) & fields) != 0U ||
            (GPIO_PUD(port) & fields) != bias)
            result = NX_ERROR_IO;
    }
    nx_arch_irq_restore(irq);
    return result;
}

/** \brief Restore the two fields actually borrowed and retain ownership on
 * failure. */
nx_result_t nx_gd32_gpio_input_close(nx_gd32_gpio_input_t* state) {
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    const nx_gd32_gpio_input_config_t* config = state->config;
    if (config == NULL)
        return NX_SUCCESS;
    uint32_t port = config->registers;
    uint32_t fields = mode_mask(config->mask);
    nx_arch_irq_state_t irq = nx_arch_irq_save();
    nx_result_t result = NX_SUCCESS;
    if ((GPIO_LOCK(port) & GPIO_LOCK_LKK) != 0U &&
        (GPIO_LOCK(port) & config->mask) != 0U) {
        result = NX_ERROR_BUSY;
    } else {
        GPIO_PUD(port) = (GPIO_PUD(port) & ~fields) | state->saved_pull;
        GPIO_CTL(port) = (GPIO_CTL(port) & ~fields) | state->saved_mode;
        nx_arch_dsb();
        if ((GPIO_PUD(port) & fields) == state->saved_pull &&
            (GPIO_CTL(port) & fields) == state->saved_mode)
            state->config = NULL;
        else
            result = NX_ERROR_IO;
    }
    nx_arch_irq_restore(irq);
    return result;
}

/** \brief Publish only the physical levels belonging to the selected view. */
static nx_result_t input_read(const void* context, uint32_t* value) {
    const nx_gd32_gpio_input_t* state = context;
    if (value == NULL)
        return NX_ERROR_INVALID;
    if (state == NULL || state->config == NULL)
        return NX_ERROR_STATE;
    *value =
        gpio_input_port_get(state->config->registers) & state->config->mask;
    return NX_SUCCESS;
}

const nx_gpio_ops_t nx_gd32_gpio_input_ops = {.read = input_read};
