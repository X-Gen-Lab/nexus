/**
 * \file            flash.c
 * \brief           Main Flash reads and bank geometry
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "flash.h"
#include "dispatch_checks.h"
#include "gd32f4xx_fmc.h"
#include "nexus/arch/arch.h"

#define KIB 1024U
#ifndef NX_GD_FMC_MEMORY
#define NX_GD_FMC_OTP     ((const volatile uint8_t*)UINT32_C(0x1fff7800))
#define NX_GD_FMC_MEMORY  ((const volatile uint8_t*)FLASH_BASE)
#define NX_GD_FMC_DENSITY (*(const volatile uint32_t*)NX_GD32_DENSITY_ADDRESS)
extern uint8_t __nx_primary_region_start[], __nx_primary_region_end[];
static bool writable(const void* data, size_t bytes) {
    const uintptr_t address = (uintptr_t)data;
    const uintptr_t end = (uintptr_t)__nx_primary_region_end;
    return address >= (uintptr_t)__nx_primary_region_start && address < end &&
           bytes <= end - address;
}
#else
#define writable(p, n) nx_io_dispatch_span(p, n, 1U)
#endif

#if defined(GD32F450)
/* RM 2.4.6: only F450 and F470 define DBS. F470 reports 4 KiB pages.
 * A split F450 has a 512 KiB first bank. */
static const nx_flash_erase_span_t split_spans[] = {
    {0U, 16U * KIB, 4U},          {64U * KIB, 64U * KIB, 1U},
    {128U * KIB, 128U * KIB, 3U}, {512U * KIB, 16U * KIB, 4U},
    {576U * KIB, 64U * KIB, 1U},  {640U * KIB, 128U * KIB, 3U},
};
static const nx_flash_geometry_t split_geometry = {
    FLASH_BASE, 1024U * KIB, 4U, split_spans, 6U, 0U};

#endif

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr();
}

nx_result_t nx_gd_fmc_read_prepare(nx_gd_fmc_read_t* s,
                                   const nx_flash_geometry_t* g) {
    uint32_t count;
    if (!s || !g || g->base_address != FLASH_BASE || g->program_unit != 4U ||
        g->program_flags != 0U ||
        nx_flash_geometry_sector_count(g, &count) != NX_SUCCESS)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (s->geometry)
        return NX_ERROR_BUSY;
    if ((NX_GD_FMC_DENSITY >> 16U) * KIB != g->size)
        return NX_ERROR_IO;
    if (FMC_STAT & FMC_STAT_BUSY)
        return NX_ERROR_BUSY;
#if defined(GD32F450)
    s->geometry =
        g->size == split_geometry.size && (FMC_OBCTL0 & FMC_OBCTL0_DBS)
            ? &split_geometry
            : g;
#else
    s->geometry = g;
#endif
    return NX_SUCCESS;
}

nx_result_t nx_gd_fmc_read_close(nx_gd_fmc_read_t* s) {
    if (!s)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    s->geometry = NULL;
    return NX_SUCCESS;
}
static const nx_flash_geometry_t* geometry(const void* context) {
    const nx_gd_fmc_read_t* s = context;
    return s ? s->geometry : NULL;
}

#if defined(GD32F450) || defined(GD32F470)
/* Each bank has twelve WP bits. WP1[11] covers sectors 23 through 27. */
static unsigned protection_bit(uint32_t bank_offset) {
    if (bank_offset < 64U * KIB)
        return bank_offset / (16U * KIB);
    if (bank_offset < 128U * KIB)
        return 4U;
    unsigned bit = 5U + (bank_offset - 128U * KIB) / (128U * KIB);
    return bit < 11U ? bit : 11U;
}
static bool protected_range(const nx_flash_geometry_t* g, uint32_t start,
                            uint32_t last) {
    const uint32_t ob0 = FMC_OBCTL0;
    if (!(ob0 & FMC_OBCTL0_DRP))
        return false;
    const uint32_t boundary = g->size == 1024U * KIB && (ob0 & FMC_OBCTL0_DBS)
                                  ? 512U * KIB
                                  : 1024U * KIB;
    for (unsigned bank = 0; bank < 2; ++bank) {
        const uint32_t base = bank ? boundary : 0U;
        if (last < base || (!bank && start >= boundary))
            continue;
        const unsigned first = protection_bit(start > base ? start - base : 0U);
        const unsigned final = protection_bit(
            !bank && last >= boundary ? boundary - 1U : last - base);
        const uint32_t mask = (UINT32_C(2) << final) - (UINT32_C(1) << first);
        if (((bank ? FMC_OBCTL1 : ob0) >> 16U) & mask)
            return true;
    }
    return false;
}
#endif

static bool output(const nx_gd_fmc_read_t* s, const void* data, size_t bytes) {
    const nx_flash_geometry_t* g = s->geometry;
    return writable(data, bytes) &&
           !nx_io_dispatch_overlap(data, bytes, s, sizeof(*s)) &&
           !nx_io_dispatch_overlap(data, bytes, g, sizeof(*g)) &&
           !nx_io_dispatch_overlap(data, bytes, g->erase_spans,
                                   g->erase_span_count *
                                       sizeof(*g->erase_spans)) &&
           !nx_io_dispatch_overlap(data, bytes, (const void*)NX_GD_FMC_MEMORY,
                                   g->size);
}

static nx_result_t read(const void* context, uint32_t offset, void* data,
                        size_t bytes) {
    const nx_gd_fmc_read_t* s = context;
    const nx_flash_geometry_t* g = geometry(s);
    if (!g)
        return NX_ERROR_STATE;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (offset > g->size || bytes > g->size - offset)
        return NX_ERROR_INVALID;
    if (!bytes)
        return NX_SUCCESS;
    if (!output(s, data, bytes))
        return NX_ERROR_INVALID;
    if (FMC_STAT & FMC_STAT_BUSY)
        return NX_ERROR_BUSY;
#if defined(GD32F450) || defined(GD32F470)
    if (protected_range(g, offset, offset + (uint32_t)bytes - 1U))
        return NX_ERROR_PERMISSION;
#endif
    uint8_t* out = data;
    for (size_t i = 0; i < bytes; ++i)
        out[i] = NX_GD_FMC_MEMORY[offset + i];
    return NX_SUCCESS;
}
const nx_flash_ops_t nx_gd_fmc_read_ops = {.geometry = geometry, .read = read};

/* RM 2.3.8: the 16 lock bytes are adjacent to, but outside, OTP data. */
enum {
    otp_blocks = 16,
    otp_block_bytes = 32,
    otp_bytes = otp_blocks * otp_block_bytes
};

static nx_result_t inspect(const nx_gd_fmc_read_t* s) {
    if (!geometry(s))
        return NX_ERROR_STATE;
    if (!task() || nx_arch_irq_is_masked())
        return NX_ERROR_CONTEXT;
    return (FMC_STAT & FMC_STAT_BUSY) ? NX_ERROR_BUSY : NX_SUCCESS;
}

static bool inspection_output(const nx_gd_fmc_read_t* s, const void* p,
                              size_t bytes) {
    return output(s, p, bytes) &&
           !nx_io_dispatch_overlap(p, bytes, (const void*)NX_GD_FMC_OTP,
                                   otp_bytes + otp_blocks);
}

static nx_result_t otp_read(void* ctx, uint32_t offset, void* data,
                            size_t length) {
    nx_result_t r = inspect(ctx);
    if (r != NX_SUCCESS)
        return r;
    if (offset > otp_bytes || length > otp_bytes - offset)
        return NX_ERROR_INVALID;
    if (!length)
        return NX_SUCCESS;
    if (!inspection_output(ctx, data, length))
        return NX_ERROR_INVALID;
    uint8_t* out = data;
    for (size_t i = 0; i < length; ++i)
        out[i] = NX_GD_FMC_OTP[offset + i];
    return NX_SUCCESS;
}

/* WP is indexed by hardware protection sectors, including on page-erase
 * variants. Bank 1 WP[11] covers the last five sectors of 3 MiB parts. */
static uint32_t protection_sectors(uint32_t size, uint32_t ob0,
                                   uint32_t* count) {
    bool split = false, inverted = true;
#if defined(GD32F450) || defined(GD32F470)
    split = size == 1024U * KIB && (ob0 & FMC_OBCTL0_DBS);
    inverted = !(ob0 & FMC_OBCTL0_DRP);
#endif
    const unsigned first = (size == 512U * KIB || split) ? 8U : 12U;
    unsigned second = split ? 8U : 0U;
    if (size > 1024U * KIB)
        second = size == 2048U * KIB ? 12U : 16U;
    uint32_t bank0 = ob0 >> 16U;
    uint32_t bank1 = second ? FMC_OBCTL1 >> 16U : 0U;
    if (inverted) {
        bank0 = ~bank0;
        bank1 = ~bank1;
    }
    if (second > 12U) {
        bank1 &= 0xfffU;
        if (bank1 & (1U << 11U))
            bank1 |= 0xf000U;
    }
    *count = first + second;
    return (bank0 & ((1U << first) - 1U)) |
           ((bank1 & ((1U << second) - 1U)) << first);
}

static nx_result_t snapshot(void* ctx, nx_flash_maintenance_snapshot_t* out) {
    const nx_gd_fmc_read_t* s = ctx;
    nx_result_t r = inspect(s);
    if (r != NX_SUCCESS)
        return r;
    if ((uintptr_t)out % _Alignof(nx_flash_maintenance_snapshot_t) ||
        !inspection_output(s, out, sizeof(*out)))
        return NX_ERROR_INVALID;
    uint32_t locked = 0U;
    for (unsigned i = 0; i < otp_blocks; ++i) {
        uint8_t value = NX_GD_FMC_OTP[otp_bytes + i];
        if (value == 0U)
            locked |= 1U << i;
        else if (value != 0xffU)
            return NX_ERROR_IO;
    }
    static const nx_flash_brownout_t bor[] = {
        NX_FLASH_BROWNOUT_SUPPLY_2V8, NX_FLASH_BROWNOUT_SUPPLY_2V5,
        NX_FLASH_BROWNOUT_SUPPLY_2V2, NX_FLASH_BROWNOUT_DISABLED};
    const uint32_t ob0 = FMC_OBCTL0;
    const uint32_t spc = (ob0 & FMC_OBCTL0_SPC) >> 8U;
    uint32_t count;
    const uint32_t wp = protection_sectors(s->geometry->size, ob0, &count);
    *out = (nx_flash_maintenance_snapshot_t){
        .options = {.read_protection = spc == 0xaaU   ? NX_FLASH_READ_OPEN
                                       : spc == 0xccU ? NX_FLASH_READ_PERMANENT
                                                      : NX_FLASH_READ_PROTECTED,
                    .write_protected_sectors = wp,
                    .brownout = bor[(ob0 & FMC_OBCTL0_BOR_TH) >> 2U],
                    .hardware_watchdog = !(ob0 & FMC_OBCTL0_NWDG_HW),
                    .reset_on_stop = !(ob0 & FMC_OBCTL0_NRST_DPSLP),
                    .reset_on_standby = !(ob0 & FMC_OBCTL0_NRST_STDBY)},
        .sector_count = count,
        .otp_bytes = otp_bytes,
        .otp_block_bytes = otp_block_bytes,
        .otp_locked_blocks = locked};
    return NX_SUCCESS;
}
const nx_flash_maintenance_ops_t nx_gd_fmc_inspect_ops = {.snapshot = snapshot,
                                                          .otp_read = otp_read};
