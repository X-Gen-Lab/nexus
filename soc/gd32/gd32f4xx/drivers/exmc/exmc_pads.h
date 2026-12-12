/**
 * \file            exmc_pads.h
 * \brief           Shared AF12 pad capture and masked restoration
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifndef NX_GD_EXMC_PADS_H
#define NX_GD_EXMC_PADS_H
#include "exmc.h"
static uint32_t fields(uint16_t pins, unsigned width, unsigned part) {
    uint32_t result = 0;
    const unsigned count = 32U / width;
    for (unsigned i = 0; i < count && i + part * count < 16U; ++i)
        if ((pins & (1U << (i + part * count))) != 0U)
            result |= ((1U << width) - 1U) << (i * width);
    return result;
}
static bool exmc_pad_group_live(uint32_t port, uint16_t pins, uint32_t speed,
                                uint32_t af) {
    const uint32_t modes = fields(pins, 2, 0);
    const uint32_t repeated = UINT32_C(0x11111111) * af;
    return (GPIO_CTL(port) & modes) == (UINT32_C(0xaaaaaaaa) & modes) &&
           !(GPIO_OMODE(port) & pins) && !(GPIO_PUD(port) & modes) &&
           (GPIO_OSPD(port) & modes) ==
               ((UINT32_C(0x55555555) * speed) & modes) &&
           !((GPIO_AFSEL0(port) ^ repeated) & fields(pins, 4, 0)) &&
           !((GPIO_AFSEL1(port) ^ repeated) & fields(pins, 4, 1));
}
/* A restored clock and deasserted reset do not prove that the bus still
 * reaches its pins. Recheck the selected AF12 groups before new access. */
static inline bool exmc_pads_live(const uint32_t* ports, const uint16_t* masks,
                                  size_t count, uint32_t speed) {
    for (size_t g = 0; g < count; ++g)
        if (!exmc_pad_group_live(ports[g], masks[g], speed, GPIO_AF_12))
            return false;
    return true;
}
static bool exmc_claim_pads(nx_gd_exmc_pad_snapshot_t* saved, bool* claimed,
                            const uint32_t* ports, const uint16_t* masks,
                            size_t count, uint32_t speed,
                            const uint8_t* alternates) {
    for (unsigned g = 0; g < count; ++g) {
        uint32_t p = ports[g];
        nx_gd_exmc_pad_snapshot_t* old = &saved[g];
        *old = (nx_gd_exmc_pad_snapshot_t){GPIO_CTL(p),
                                           GPIO_OMODE(p),
                                           GPIO_OSPD(p),
                                           GPIO_PUD(p),
                                           {GPIO_AFSEL0(p), GPIO_AFSEL1(p)}};
        if ((old->mode & fields(masks[g], 2, 0)) != 0U ||
            ((GPIO_LOCK(p) & GPIO_LOCK_LKK) && (GPIO_LOCK(p) & masks[g])))
            return false;
    }
    *claimed = true;
    for (unsigned g = 0; g < count; ++g) {
        uint32_t p = ports[g];
        uint16_t pins = masks[g];
        uint32_t af = alternates ? alternates[g] : GPIO_AF_12;
        gpio_af_set(p, af, pins);
        gpio_output_options_set(p, GPIO_OTYPE_PP, speed, pins);
        gpio_mode_set(p, GPIO_MODE_AF, GPIO_PUPD_NONE, pins);
        if (!exmc_pad_group_live(p, pins, speed, af))
            return false;
    }
    return true;
}
static bool restore(volatile uint32_t* reg, uint32_t mask, uint32_t value) {
    *reg = (*reg & ~mask) | (value & mask);
    return ((*reg ^ value) & mask) == 0U;
}
static bool exmc_restore_pads(const nx_gd_exmc_pad_snapshot_t* saved,
                              const uint32_t* ports, const uint16_t* masks,
                              size_t count) {
    for (unsigned g = 0; g < count; ++g) {
        uint32_t p = ports[g], modes = fields(masks[g], 2, 0);
        const nx_gd_exmc_pad_snapshot_t* old = &saved[g];
        if (!restore(&GPIO_CTL(p), modes, old->mode) ||
            !restore(&GPIO_AFSEL0(p), fields(masks[g], 4, 0), old->af[0]) ||
            !restore(&GPIO_AFSEL1(p), fields(masks[g], 4, 1), old->af[1]) ||
            !restore(&GPIO_PUD(p), modes, old->pull) ||
            !restore(&GPIO_OSPD(p), modes, old->speed) ||
            !restore(&GPIO_OMODE(p), masks[g], old->type))
            return false;
    }
    return true;
}
#endif
