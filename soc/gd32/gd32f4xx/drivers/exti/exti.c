/**
 * \file exti.c
 * \brief GD32F4xx SYSCFG mux and GPIO_CTL/GPIO_PUD input ownership.
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "exti.h"
#include "gd32f4xx_exti.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_syscfg.h"
#include "gd_exti_registers.h"
#define NX_GD_EXTI_MUX       SYSCFG
#define NX_GD_EXTI_MUX_GATE  RCU_APB2EN_SYSCFGEN
#define NX_GD_EXTI_MUX_RESET RCU_APB2RST_SYSCFGRST
#define NX_GD_EXTI_LAST_BANK 8U
static uint32_t gpio_gate(const nx_gd_exti_config_t* c) {
    return RCU_AHB1EN & (1U << c->gpio_index);
}
static uint32_t gpio_reset(const nx_gd_exti_config_t* c) {
    return RCU_AHB1RST & (1U << c->gpio_index);
}
static bool available_pad(const nx_gd_exti_config_t* c) {
    (void)c;
    return true;
}
static uint32_t pad_mask(const nx_gd_exti_config_t* c) {
    return 3U << (c->line * 2U);
}
static uint32_t pull(const nx_gd_exti_config_t* c) {
    return (uint32_t)c->pull << (c->line * 2U);
}
static bool pad_configured(const nx_gd_exti_config_t* c) {
    return !(GPIO_CTL(c->gpio) & pad_mask(c)) &&
           (GPIO_PUD(c->gpio) & pad_mask(c)) == pull(c);
}
static bool prepare_pad(nx_gd_exti_state_t* state) {
    const nx_gd_exti_config_t* c = state->config;
    state->saved_mode = GPIO_CTL(c->gpio) & pad_mask(c);
    state->saved_pull = GPIO_PUD(c->gpio) & pad_mask(c);
    return update_bits(&GPIO_CTL(c->gpio), pad_mask(c), 0U) &&
           update_bits(&GPIO_PUD(c->gpio), pad_mask(c), pull(c));
}
static bool pad_restorable(const nx_gd_exti_state_t* state) {
    const nx_gd_exti_config_t* c = state->config;
    return restorable(GPIO_CTL(c->gpio) & pad_mask(c), 0U, state->saved_mode) &&
           restorable(GPIO_PUD(c->gpio) & pad_mask(c), pull(c),
                      state->saved_pull);
}
static bool restore_pad(const nx_gd_exti_state_t* state) {
    const nx_gd_exti_config_t* c = state->config;
    return update_bits(&GPIO_PUD(c->gpio), pad_mask(c), state->saved_pull) &&
           update_bits(&GPIO_CTL(c->gpio), pad_mask(c), state->saved_mode);
}
#include "gd_exti_impl.h"
