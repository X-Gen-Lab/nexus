/**
 * \file exti.c
 * \brief GD32F403 AFIO mux and GPIO input nibble and pull-latch ownership.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "exti.h"
#include "gd32f403_exti.h"
#include "gd32f403_gpio.h"
#include "gd32f403_rcu.h"
#include "gd_exti_registers.h"
#define NX_GD_EXTI_MUX       AFIO
#define NX_GD_EXTI_MUX_GATE  RCU_APB2EN_AFEN
#define NX_GD_EXTI_MUX_RESET RCU_APB2RST_AFRST
#define NX_GD_EXTI_LAST_BANK 6U
static uint32_t gpio_gate(const nx_gd_exti_config_t* c) {
    return RCU_APB2EN & ((uint32_t)RCU_APB2EN_PAEN << c->gpio_index);
}
static uint32_t gpio_reset(const nx_gd_exti_config_t* c) {
    return RCU_APB2RST & ((uint32_t)RCU_APB2RST_PARST << c->gpio_index);
}
static volatile uint32_t* controls(const nx_gd_exti_config_t* c) {
    return c->line < 8U ? &GPIO_CTL0(c->gpio) : &GPIO_CTL1(c->gpio);
}
static uint32_t pad_mask(const nx_gd_exti_config_t* c) {
    return UINT32_C(15) << ((c->line % 8U) * 4U);
}
static uint32_t target(const nx_gd_exti_config_t* c) {
    return (uint32_t)(c->pull ? (GPIO_MODE_IPU & 15U) : GPIO_MODE_IN_FLOATING)
           << ((c->line % 8U) * 4U);
}
static uint32_t latch(const nx_gd_exti_config_t* c) {
    return c->pull == 1U ? (1U << c->line) : 0U;
}
static bool available_pad(const nx_gd_exti_config_t* c) {
    /* An unclaimed AF/ordinary output must not drive its former circuit while
     * the pull selection changes the very same OCTL bit. */
    const uint32_t mode = (*controls(c) >> ((c->line % 8U) * 4U)) & 15U;
    return mode == GPIO_MODE_AIN || mode == GPIO_MODE_IN_FLOATING ||
           mode == (GPIO_MODE_IPU & 15U);
}
static bool pad_configured(const nx_gd_exti_config_t* c) {
    return (*controls(c) & pad_mask(c)) == target(c) &&
           (!c->pull || (GPIO_OCTL(c->gpio) & (1U << c->line)) == latch(c));
}
static bool prepare_pad(nx_gd_exti_state_t* state) {
    const nx_gd_exti_config_t* c = state->config;
    state->saved_mode = *controls(c) & pad_mask(c);
    state->saved_pull = GPIO_OCTL(c->gpio) & (1U << c->line);
    return (!c->pull ||
            update_bits(&GPIO_OCTL(c->gpio), 1U << c->line, latch(c))) &&
           update_bits(controls(c), pad_mask(c), target(c));
}
static bool pad_restorable(const nx_gd_exti_state_t* state) {
    const nx_gd_exti_config_t* c = state->config;
    return restorable(*controls(c) & pad_mask(c), target(c),
                      state->saved_mode) &&
           (!c->pull || restorable(GPIO_OCTL(c->gpio) & (1U << c->line),
                                   latch(c), state->saved_pull));
}
static bool restore_pad(const nx_gd_exti_state_t* state) {
    const nx_gd_exti_config_t* c = state->config;
    /* Floating input never owned the OCTL latch. */
    return (!c->pull || update_bits(&GPIO_OCTL(c->gpio), 1U << c->line,
                                    state->saved_pull)) &&
           update_bits(controls(c), pad_mask(c), state->saved_mode);
}
#include "gd_exti_impl.h"
