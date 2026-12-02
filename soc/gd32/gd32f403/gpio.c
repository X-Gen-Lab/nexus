/**
 * \file            gpio.c
 * \brief           Bonded GD32F403 GPIO inputs and outputs
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "gpio.h"
#include "gd32f403_rcu.h"
#if defined(NX_GD403_GPIO_PORT_MASK) && (NX_GD403_GPIO_PORT_MASK & 1U)
#include "gd32f403_exti.h"
#endif
#include "nexus/arch/arch.h"

typedef struct {
    uint32_t claims;
    bool gate_owned;
} gpio_bank_t;
static gpio_bank_t banks[7];
static const rcu_periph_enum gates[] = {RCU_GPIOA, RCU_GPIOB, RCU_GPIOC,
                                        RCU_GPIOD, RCU_GPIOE, RCU_GPIOF,
                                        RCU_GPIOG};
static bool lifecycle_context(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
static nx_result_t admit(const nx_gd403_gpio_state_t* s, uint32_t port,
                         uint32_t mask) {
    if (!s || port < GPIOA || port > GPIOG ||
        (port - GPIOA) % (GPIOB - GPIOA) || !mask || mask > UINT16_MAX ||
        (mask & (mask - 1U)))
        return NX_ERROR_INVALID;
    if (!lifecycle_context())
        return NX_ERROR_CONTEXT;
    return s->config ? NX_ERROR_BUSY : NX_SUCCESS;
}
nx_result_t nx_gd403_gpio_admit(nx_gd403_gpio_state_t* s,
                                const nx_gd403_gpio_config_t* c) {
    if (!c || (c->initial & ~c->mask) ||
        (c->output_type != GPIO_MODE_OUT_PP &&
         c->output_type != GPIO_MODE_OUT_OD))
        return NX_ERROR_INVALID;
    return admit(s, c->registers, c->mask);
}
nx_result_t nx_gd403_gpio_input_admit(nx_gd403_gpio_state_t* s,
                                      const nx_gd403_gpio_input_config_t* c) {
    if (!c || (c->pull != GPIO_MODE_IN_FLOATING && c->pull != GPIO_MODE_IPU &&
               c->pull != GPIO_MODE_IPD))
        return NX_ERROR_INVALID;
    return admit(s, c->registers, c->mask);
}
static volatile uint32_t* mode_reg(const nx_gd403_gpio_state_t* s) {
    return s->mask <= GPIO_PIN_7 ? &GPIO_CTL0(s->registers)
                                 : &GPIO_CTL1(s->registers);
}
static uint32_t mode(const nx_gd403_gpio_state_t* s) {
    return (*mode_reg(s) >> s->shift) & 15U;
}
static bool locked(const nx_gd403_gpio_state_t* s) {
    const uint32_t value = GPIO_LOCK(s->registers);
    return (value & GPIO_LOCK_LKK) && (value & s->mask);
}
static uint32_t gate_bit(const nx_gd403_gpio_state_t* s) {
    return (uint32_t)RCU_APB2EN_PAEN << s->bank;
}
/* The last pin returns the shared APB2 gate. A failed readback retains
 * the pin claim so a second caller cannot take ownership before cleanup. */
static nx_result_t drop(nx_gd403_gpio_state_t* s) {
    gpio_bank_t* bank = &banks[s->bank];
    if (bank->claims == s->mask && bank->gate_owned) {
        rcu_periph_clock_disable(gates[s->bank]);
        nx_arch_dsb();
        if (RCU_APB2EN & gate_bit(s))
            return NX_ERROR_IO;
        bank->gate_owned = false;
    }
    bank->claims &= ~s->mask;
    s->config = NULL;
    return NX_SUCCESS;
}
static nx_result_t prepare(nx_gd403_gpio_state_t* s, const void* c,
                           uint32_t port, uint32_t mask, uint32_t init_mode,
                           uint32_t initial, bool input) {
    const uint8_t index = (uint8_t)((port - GPIOA) / (GPIOB - GPIOA));
    const uint32_t bit = (uint32_t)RCU_APB2EN_PAEN << index;
    const nx_arch_irq_state_t irq = nx_arch_irq_save();
    gpio_bank_t* bank = &banks[index];
    nx_result_t r = NX_SUCCESS;
    if ((bank->claims & mask) || (RCU_APB2RST & bit)) {
        r = NX_ERROR_BUSY;
    } else if (bank->claims && !(RCU_APB2EN & bit)) {
        r = NX_ERROR_STATE;
    } else {
        if (!bank->claims)
            bank->gate_owned = !(RCU_APB2EN & bit);
        bank->claims |= mask;
        s->config = c;
        s->registers = port;
        s->mask = mask;
        s->bank = index;
        s->input = input;
        uint32_t pin = 0U;
        while ((mask >> pin) != 1U)
            ++pin;
        s->shift = (pin % 8U) * 4U;
        if (bank->gate_owned && !(RCU_APB2EN & bit))
            rcu_periph_clock_enable(gates[index]);
        nx_arch_dsb();
        if (!(RCU_APB2EN & bit))
            r = NX_ERROR_IO;
        else if (locked(s)) {
            r = drop(s);
            if (r == NX_SUCCESS)
                r = NX_ERROR_BUSY;
        } else {
            s->saved_mode = mode(s);
            s->saved_output = GPIO_OCTL(port) & mask;
            s->pins_saved = true;
            uint32_t speed = s->saved_mode & 3U;
            if (input || !speed)
                speed = GPIO_OSPEED_2MHZ;
            const bool open_drain = init_mode == GPIO_MODE_OUT_OD;
            if ((input || open_drain) && (s->saved_mode & 3U)) {
                gpio_init(port, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_2MHZ, mask);
                nx_arch_dsb();
                if (mode(s) != GPIO_MODE_IN_FLOATING) {
                    nx_arch_irq_restore(irq);
                    return NX_ERROR_IO;
                }
            }
            if (!input) {
                GPIO_BOP(port) = initial | ((mask & ~initial) << 16U);
                if (open_drain) {
                    nx_arch_dsb();
                    if ((GPIO_OCTL(port) & mask) != initial) {
                        nx_arch_irq_restore(irq);
                        return NX_ERROR_IO;
                    }
                }
            }
            gpio_init(port, init_mode, speed, mask);
            nx_arch_dsb();
            const uint32_t desired = (init_mode & 15U) | (input ? 0U : speed);
            const uint32_t latch =
                input ? (init_mode == GPIO_MODE_IPU ? mask : 0U) : initial;
            if (mode(s) != desired ||
                ((!input || init_mode != GPIO_MODE_IN_FLOATING) &&
                 (GPIO_OCTL(port) & mask) != latch))
                r = NX_ERROR_IO;
            else
                s->ready = true;
        }
    }
    nx_arch_irq_restore(irq);
    return r;
}
nx_result_t nx_gd403_gpio_prepare(nx_gd403_gpio_state_t* s,
                                  const nx_gd403_gpio_config_t* c) {
    nx_result_t result = nx_gd403_gpio_admit(s, c);
    return result == NX_SUCCESS ? prepare(s, c, c->registers, c->mask,
                                          c->output_type, c->initial, false)
                                : result;
}
nx_result_t nx_gd403_gpio_input_prepare(nx_gd403_gpio_state_t* s,
                                        const nx_gd403_gpio_input_config_t* c) {
    nx_result_t result = nx_gd403_gpio_input_admit(s, c);
    return result == NX_SUCCESS
               ? prepare(s, c, c->registers, c->mask, c->pull, 0U, true)
               : result;
}
nx_result_t nx_gd403_gpio_close(nx_gd403_gpio_state_t* s) {
    if (!s)
        return NX_ERROR_INVALID;
    if (!lifecycle_context())
        return NX_ERROR_CONTEXT;
    if (!s->config)
        return NX_SUCCESS;
    const nx_arch_irq_state_t irq = nx_arch_irq_save();
    s->ready = false;
    nx_result_t r = NX_SUCCESS;
    if (s->pins_saved) {
        if (!(RCU_APB2EN & gate_bit(s)))
            r = NX_ERROR_IO;
        else if (locked(s))
            r = NX_ERROR_BUSY;
        else {
            /* Disconnect the driver before restoring its previous latch. */
            gpio_init(s->registers, GPIO_MODE_IN_FLOATING, GPIO_OSPEED_2MHZ,
                      s->mask);
            if (mode(s) != GPIO_MODE_IN_FLOATING) {
                nx_arch_irq_restore(irq);
                return NX_ERROR_IO;
            }
            GPIO_BOP(s->registers) =
                s->saved_output | ((s->mask & ~s->saved_output) << 16U);
            nx_arch_dsb();
            if ((GPIO_OCTL(s->registers) & s->mask) != s->saved_output) {
                nx_arch_irq_restore(irq);
                return NX_ERROR_IO;
            }
            volatile uint32_t* reg = mode_reg(s);
            *reg = (*reg & ~(UINT32_C(15) << s->shift)) |
                   (s->saved_mode << s->shift);
            nx_arch_dsb();
            if (mode(s) != s->saved_mode ||
                (GPIO_OCTL(s->registers) & s->mask) != s->saved_output)
                r = NX_ERROR_IO;
            else
                s->pins_saved = false;
        }
    }
    if (r == NX_SUCCESS)
        r = drop(s);
    nx_arch_irq_restore(irq);
    return r;
}
static nx_result_t write(void* context, uint32_t set, uint32_t reset) {
    const nx_gd403_gpio_state_t* s = context;
    if (!s || !s->ready)
        return NX_ERROR_STATE;
    if (set & reset)
        return NX_ERROR_INVALID;
    if (s->input || ((set | reset) & ~s->mask))
        return NX_ERROR_PERMISSION;
    GPIO_BOP(s->registers) = set | (reset << 16U);
    return NX_SUCCESS;
}
static nx_result_t read(const void* context, uint32_t* value) {
    const nx_gd403_gpio_state_t* s = context;
    if (!value)
        return NX_ERROR_INVALID;
    if (!s || !s->ready)
        return NX_ERROR_STATE;
    *value = gpio_input_port_get(s->registers) & s->mask;
    return NX_SUCCESS;
}
static nx_result_t toggle(void* context, uint32_t mask) {
    const nx_gd403_gpio_state_t* s = context;
    if (!s || !s->ready)
        return NX_ERROR_STATE;
    if (s->input || (mask & ~s->mask))
        return NX_ERROR_PERMISSION;
    const uint32_t high = gpio_output_port_get(s->registers) & mask;
    GPIO_BOP(s->registers) = (mask & ~high) | (high << 16U);
    return NX_SUCCESS;
}
const nx_gpio_ops_t nx_gd403_gpio_ops = {
    .write = write, .read = read, .toggle = toggle};
const nx_gpio_ops_t nx_gd403_gpio_input_ops = {.read = read};

#if defined(NX_GD403_GPIO_PORT_MASK)
static uint32_t platform_gates;
static bool platform_held;
#if NX_GD403_GPIO_PORT_MASK & 1U
static uint32_t original_sources;
static uint32_t original_pcf0, original_pcf1;
#endif

bool nx_gd403_gpio_banks_held(void) {
    return platform_held;
}
nx_result_t nx_gd403_gpio_banks_acquire(void) {
    if (!lifecycle_context())
        return NX_ERROR_CONTEXT;
    const nx_arch_irq_state_t irq = nx_arch_irq_save();
    nx_result_t result = NX_SUCCESS;
    if (platform_held || (RCU_APB2RST & NX_GD403_GPIO_PORT_MASK))
        result = NX_ERROR_BUSY;
    else {
        platform_held = true;
        platform_gates = NX_GD403_GPIO_PORT_MASK & ~RCU_APB2EN;
#if NX_GD403_GPIO_PORT_MASK & 1U
        if (platform_gates & RCU_APB2EN_AFEN) {
            rcu_periph_clock_enable(RCU_AF);
            nx_arch_dsb();
            if (RCU_APB2EN & RCU_APB2EN_AFEN) {
                original_sources = (EXTI_INTEN | EXTI_EVEN) & UINT16_MAX;
                original_pcf0 = AFIO_PCF0 & ~(uint32_t)AFIO_PCF0_SWJ_CFG;
                original_pcf1 = AFIO_PCF1;
            }
        }
#endif
        for (unsigned i = 0; i < 7U; ++i) {
            if (platform_gates & ((uint32_t)RCU_APB2EN_PAEN << i))
                rcu_periph_clock_enable(gates[i]);
        }
        nx_arch_dsb();
        if ((RCU_APB2EN & NX_GD403_GPIO_PORT_MASK) != NX_GD403_GPIO_PORT_MASK)
            result = NX_ERROR_IO;
    }
    nx_arch_irq_restore(irq);
    return result;
}
nx_result_t nx_gd403_gpio_banks_release(void) {
    if (!lifecycle_context())
        return NX_ERROR_CONTEXT;
    if (!platform_held)
        return NX_SUCCESS;
    const nx_arch_irq_state_t irq = nx_arch_irq_save();
    for (unsigned i = 0; i < 7U; ++i) {
        if ((NX_GD403_GPIO_PORT_MASK & ((uint32_t)RCU_APB2EN_PAEN << i)) &&
            banks[i].claims) {
            nx_arch_irq_restore(irq);
            return NX_ERROR_BUSY;
        }
    }
#if NX_GD403_GPIO_PORT_MASK & 1U
    if ((platform_gates & RCU_APB2EN_AFEN) && (RCU_APB2EN & RCU_APB2EN_AFEN)) {
        if ((((EXTI_INTEN | EXTI_EVEN) & UINT16_MAX) & ~original_sources) ||
            (AFIO_PCF0 & ~(uint32_t)AFIO_PCF0_SWJ_CFG) != original_pcf0 ||
            AFIO_PCF1 != original_pcf1) {
            nx_arch_irq_restore(irq);
            return NX_ERROR_BUSY;
        }
        rcu_periph_clock_disable(RCU_AF);
    }
#endif
    for (unsigned i = 0; i < 7U; ++i) {
        if (platform_gates & ((uint32_t)RCU_APB2EN_PAEN << i))
            rcu_periph_clock_disable(gates[i]);
    }
    nx_arch_dsb();
    platform_gates &= RCU_APB2EN;
    platform_held = platform_gates != 0U;
    nx_arch_irq_restore(irq);
    return platform_held ? NX_ERROR_IO : NX_SUCCESS;
}
#endif
