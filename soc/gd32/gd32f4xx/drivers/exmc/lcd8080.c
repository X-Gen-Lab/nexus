/**
 * \file            lcd8080.c
 * \brief           Finite x16 command/data cycles with A16 on D/CX
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-02
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "lcd8080.h"
#include "dispatch_checks.h"
#include "nexus/arch/arch.h"
#define COMMAND UINT32_C(0x68000000)
#define DATA    (COMMAND + (UINT32_C(2) << 16))
#ifndef NX_GD_LCD_READ16
#define NX_GD_LCD_READ16(a)     (*(volatile const uint16_t*)(uintptr_t)(a))
#define NX_GD_LCD_WRITE16(a, v) (*(volatile uint16_t*)(uintptr_t)(a) = (v))

extern uint8_t __nx_primary_region_start[], __nx_primary_region_end[];
extern const uint8_t __nx_flash_start[], __nx_flash_end[];
#define NX_GD_LCD_RAM_START   ((uintptr_t)__nx_primary_region_start)
#define NX_GD_LCD_RAM_END     ((uintptr_t)__nx_primary_region_end)
#define NX_GD_LCD_FLASH_START ((uintptr_t)__nx_flash_start)
#define NX_GD_LCD_FLASH_END   ((uintptr_t)__nx_flash_end)
#endif
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}
nx_result_t nx_gd_lcd_prepare(nx_gd_exmc_t* s, const nx_gd_lcd_config_t* c) {
    if (!c || c->bank.address != COMMAND || c->data_address != DATA ||
        c->write.address_setup != 3 || c->write.address_hold != 1 ||
        c->write.data_setup != 3 || c->write.bus_turn != 3)
        return NX_ERROR_INVALID;
    return nx_gd_exmc_prepare(s, &c->bank);
}
static nx_result_t admit(nx_gd_exmc_t* s, nx_time_us_t end, bool first_word) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s || end == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    if (!nx_gd_lcd_live(s, first_word))
        return NX_ERROR_STATE;
    return nx_deadline_expired(end, nx_time_now_us()) ? NX_ERROR_TIMEOUT
                                                      : NX_SUCCESS;
}
static nx_result_t command(void* p, uint16_t word, nx_time_us_t end) {
    nx_result_t r = admit(p, end, true);
    if (r == NX_SUCCESS) {
        NX_GD_LCD_WRITE16(COMMAND, word);
        nx_arch_dsb();
    }
    return r;
}
static bool storage(const nx_gd_exmc_t* s, const void* p, size_t bytes,
                    size_t align, bool writable) {
    if (!nx_io_dispatch_span(p, bytes, align) || !s || !s->config ||
        nx_io_dispatch_overlap(p, bytes, s, sizeof(*s)) ||
        nx_io_dispatch_overlap(p, bytes, s->config,
                               sizeof(nx_gd_lcd_config_t)) ||
        nx_io_dispatch_overlap(p, bytes, s->config->pins,
                               s->config->pin_count * sizeof(*s->config->pins)))
        return false;
    const uintptr_t first = (uintptr_t)p;
    const uintptr_t last = first + bytes;
    /* The reviewed assembly owns primary RAM and its linked Flash only. */
    return (first >= NX_GD_LCD_RAM_START && last <= NX_GD_LCD_RAM_END) ||
           (!writable && first >= NX_GD_LCD_FLASH_START &&
            last <= NX_GD_LCD_FLASH_END);
}
static nx_result_t transfer(nx_gd_exmc_t* s, const uint16_t* src, uint16_t* dst,
                            size_t count, size_t* done, nx_time_us_t end) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!s)
        return NX_ERROR_INVALID;
    if (!s->live)
        return NX_ERROR_STATE;
    const uint16_t* words = dst ? dst : src;
    if (!count || count > 76800U ||
        !storage(s, words, count * sizeof(*words), _Alignof(uint16_t),
                 dst != NULL) ||
        !storage(s, done, sizeof(*done), _Alignof(size_t), true) ||
        nx_io_dispatch_overlap(words, count * sizeof(*words), done,
                               sizeof(*done)) ||
        end == NX_DEADLINE_NEVER)
        return NX_ERROR_INVALID;
    *done = 0;
    while (*done < count) {
        nx_result_t r = admit(s, end, *done == 0U);
        if (r != NX_SUCCESS)
            return r;
        if (dst)
            dst[*done] = NX_GD_LCD_READ16(DATA);
        else
            NX_GD_LCD_WRITE16(DATA, src[*done]);
        nx_arch_dsb();
        ++*done;
    }
    return NX_SUCCESS;
}
static nx_result_t write(void* s, const uint16_t* words, size_t n, size_t* done,
                         nx_time_us_t end) {
    return transfer(s, words, NULL, n, done, end);
}
static nx_result_t read(void* s, uint16_t* words, size_t n, size_t* done,
                        nx_time_us_t end) {
    return transfer(s, NULL, words, n, done, end);
}
const nx_parallel16_ops_t nx_gd_lcd_ops = {command, write, read};
