/**
 * \file            flash.c
 * \brief           GD32F403 FMC main-array read and data-area program/erase
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "drivers/flash/flash.h"
#include "gd32f403_fmc.h"
#include "gd32f403_timer.h"
#include "nexus/arch/arch.h"
#include "system.h"

#define CODE_BYTES UINT32_C(262144)
#define BANK_BYTES UINT32_C(524288)
#define FLAGS      (FMC_STAT0_ENDF | FMC_STAT0_WPERR | FMC_STAT0_PGERR)
#define MODE       (FMC_CTL0_PG | FMC_CTL0_PER)
_Static_assert(FMC_CTL0_LK == FMC_CTL1_LK && FMC_CTL0_PG == FMC_CTL1_PG &&
                   FMC_CTL0_PER == FMC_CTL1_PER &&
                   FMC_CTL0_START == FMC_CTL1_START &&
                   FMC_STAT0_BUSY == FMC_STAT1_BUSY &&
                   FMC_STAT0_ENDF == FMC_STAT1_ENDF &&
                   FMC_STAT0_PGERR == FMC_STAT1_PGERR &&
                   FMC_STAT0_WPERR == FMC_STAT1_WPERR,
               "F403 FMC per-bank control/status bits do not match");

#ifndef NX_GD403_FLASH_MEMORY
#define NX_GD403_FLASH_MEMORY  ((volatile uint8_t*)(uintptr_t)FLASH_BASE)
#define NX_GD403_FLASH_DENSITY FMC_SIZE
extern uint8_t __nx_flash_image_load_end[], __nx_primary_region_start[],
    __nx_primary_region_end[];
#define NX_GD403_FLASH_IMAGE_END ((uintptr_t)__nx_flash_image_load_end)
#define NX_GD403_FLASH_SRAM_BUFFER(p, n)                                       \
    inside(p, n, (uintptr_t)__nx_primary_region_start,                         \
           (uintptr_t)__nx_primary_region_end)
#define NX_GD403_FLASH_UNLOCK(b) ((b) ? fmc_bank1_unlock() : fmc_bank0_unlock())
#define NX_GD403_FLASH_LOCK(b)   ((b) ? fmc_bank1_lock() : fmc_bank0_lock())
#define NX_GD403_FLASH_CLEAR(b, v)                                             \
    do {                                                                       \
        if (b)                                                                 \
            FMC_STAT1 = (uint32_t)(v);                                         \
        else                                                                   \
            FMC_STAT0 = (uint32_t)(v);                                         \
    } while (0)
#define NX_GD403_FLASH_TICK() ((void)0)
#define NX_GD403_FLASH_PARK()                                                  \
    do {                                                                       \
        for (;;)                                                               \
            __NOP();                                                           \
    } while (0)
#define NX_GD403_FLASH_BARRIER() __DSB()
#define PULSE_CODE                                                             \
    __attribute__((noinline, noclone, optimize("Os"), no_stack_protector,      \
                   section("gd403_fmc_kernel"), aligned(4)))
#else
#define NX_GD403_FLASH_BARRIER() ((void)0)
#define PULSE_CODE
#endif

typedef uint32_t (*pulse_fn)(nx_gd403_flash_state_t*, uint32_t, uint32_t, bool);
#ifndef NX_GD403_FLASH_QUIET
extern const uint8_t __start_gd403_fmc_kernel[], __stop_gd403_fmc_kernel[];
/* Exactly one FMC exists. Its private receipt and IRQ admission serialize this
 * immutable code copy. Read-only assemblies link neither the image nor SRAM. */
static _Alignas(4) uint8_t pulse_image[256];
static pulse_fn entry(void) {
    return (pulse_fn)((uintptr_t)pulse_image | 1U);
}
#endif

static bool inside(const void* pointer, size_t n, uintptr_t start,
                   uintptr_t end) {
    const uintptr_t p = (uintptr_t)pointer;
    return p >= start && p <= end && n <= end - p;
}

static bool overlaps(const void* left, size_t a, const void* right, size_t b) {
    const uintptr_t l = (uintptr_t)left, r = (uintptr_t)right;
    return a > UINTPTR_MAX - l || b > UINTPTR_MAX - r ||
           (l < r + b && r < l + a);
}

static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

static uint32_t status(bool bank1) {
    return bank1 ? FMC_STAT1 : FMC_STAT0;
}
static uint32_t control(bool bank1) {
    return bank1 ? FMC_CTL1 : FMC_CTL0;
}
static void mode(bool bank1, uint32_t value) {
    if (bank1)
        FMC_CTL1 = value;
    else
        FMC_CTL0 = value;
}

static bool bank_quiet(bool bank1) {
    return (status(bank1) & (FMC_STAT0_BUSY | FLAGS)) == 0U &&
           control(bank1) == FMC_CTL0_LK;
}

static bool available(const nx_gd403_flash_state_t* owner) {
    return bank_quiet(false) &&
           (owner->geometry->size <= BANK_BYTES || bank_quiet(true));
}

static bool clean_buffer(const nx_gd403_flash_state_t* owner, const void* p,
                         size_t n) {
    const nx_flash_geometry_t* g = owner->geometry;
#ifndef NX_GD403_FLASH_QUIET
    if (owner->protected_image != NULL &&
        overlaps(p, n, owner->protected_image, sizeof pulse_image))
        return false;
#endif
    return p != NULL && !overlaps(p, n, owner, sizeof(*owner)) &&
           !overlaps(p, n, g, sizeof(*g)) &&
           !overlaps(p, n, g->erase_spans,
                     g->erase_span_count * sizeof(*g->erase_spans));
}

static bool in_range(const nx_gd403_flash_state_t* owner, uint32_t offset,
                     size_t n) {
    return owner != NULL && owner->geometry != NULL &&
           offset <= owner->geometry->size &&
           n <= owner->geometry->size - offset;
}

static bool geometry_matches(const nx_flash_geometry_t* g) {
    uint32_t count;
    if (g == NULL || g->base_address != FLASH_BASE || g->program_unit != 4U ||
        g->program_flags != 0U ||
        nx_flash_geometry_sector_count(g, &count) != NX_SUCCESS ||
        g->size != (uint32_t)NX_GD403_FLASH_DENSITY * 1024U)
        return false;
    if (g->size != CODE_BYTES && g->size != BANK_BYTES &&
        g->size != 1024U * 1024U && g->size != 2048U * 1024U &&
        g->size != 3072U * 1024U)
        return false;
    const bool dual = g->size > BANK_BYTES;
    const uint32_t first = dual ? BANK_BYTES : g->size;
    return g->erase_span_count == (dual ? 2U : 1U) &&
           g->erase_spans[0].erase_bytes == 2048U &&
           g->erase_spans[0].count == first / 2048U &&
           (!dual || (g->erase_spans[1].offset == BANK_BYTES &&
                      g->erase_spans[1].erase_bytes == 4096U));
}

static nx_result_t bind(nx_gd403_flash_state_t* owner,
                        const nx_flash_geometry_t* g, bool writable) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (owner == NULL || g == NULL)
        return NX_ERROR_INVALID;
    if (owner->geometry != NULL)
        return NX_ERROR_BUSY;
    if (!geometry_matches(g))
        return NX_ERROR_INVALID;
    if (writable && g->size <= CODE_BYTES)
        return NX_ERROR_UNSUPPORTED;
    owner->protected_image = NULL;
    owner->geometry = g;
    owner->writable = writable;
    owner->phase = GD403_FLASH_IDLE;
    return NX_SUCCESS;
}
nx_result_t nx_gd403_flash_prepare(nx_gd403_flash_state_t* owner,
                                   const nx_flash_geometry_t* g, uint32_t mv) {
    if (mv < 2600U || mv > 3600U)
        return NX_ERROR_INVALID;
    nx_result_t result = bind(owner, g, true);
#ifndef NX_GD403_FLASH_QUIET
    if (result == NX_SUCCESS) {
        const uintptr_t begin = (uintptr_t)__start_gd403_fmc_kernel;
        const uintptr_t end = (uintptr_t)__stop_gd403_fmc_kernel;
        if (end <= begin || end - begin > sizeof(pulse_image) ||
            !NX_GD403_FLASH_SRAM_BUFFER(pulse_image, sizeof pulse_image) ||
            (MPU->CTRL & MPU_CTRL_ENABLE_Msk) != 0U) {
            owner->geometry = NULL;
            return NX_ERROR_UNSUPPORTED;
        }
        for (size_t i = 0; i < end - begin; ++i)
            pulse_image[i] = __start_gd403_fmc_kernel[i];
        nx_arch_dsb();
        nx_arch_isb();
        owner->protected_image = pulse_image;
        for (size_t i = 0; i < end - begin; ++i)
            if (((volatile uint8_t*)pulse_image)[i] !=
                __start_gd403_fmc_kernel[i]) {
                owner->geometry = NULL;
                return NX_ERROR_IO;
            }
    }
#endif
    return result;
}
nx_result_t nx_gd403_flash_read_only_prepare(nx_gd403_flash_state_t* owner,
                                             const nx_flash_geometry_t* g) {
    return bind(owner, g, false);
}
static const nx_flash_geometry_t* geometry(const void* ctx) {
    const nx_gd403_flash_state_t* o = ctx;
    return o == NULL ? NULL : o->geometry;
}
static nx_result_t read(const void* ctx, uint32_t off, void* out, size_t n) {
    const nx_gd403_flash_state_t* o = ctx;
    if (!in_range(o, off, n))
        return NX_ERROR_INVALID;
    if (n == 0U)
        return NX_SUCCESS;
    if (!clean_buffer(o, out, n) || !NX_GD403_FLASH_SRAM_BUFFER(out, n) ||
        overlaps(out, n, (const void*)NX_GD403_FLASH_MEMORY, o->geometry->size))
        return NX_ERROR_INVALID;
    if (o->phase != GD403_FLASH_IDLE ||
        (status(false) & FMC_STAT0_BUSY) != 0U ||
        (o->geometry->size > BANK_BYTES &&
         (status(true) & FMC_STAT1_BUSY) != 0U))
        return NX_ERROR_BUSY;
    for (size_t i = 0; i < n; ++i)
        ((uint8_t*)out)[i] = NX_GD403_FLASH_MEMORY[off + i];
    return NX_SUCCESS;
}

/* The bus write that admits a pulse, the status loop and the terminal park
 * all execute from SRAM. The image check verifies that this
 * position-independent kernel has no outgoing relocations or branches to Flash.
 * Caller holds PRIMASK until it commits every acknowledged 16-bit timer wrap.
 */
static PULSE_CODE __attribute__((used)) uint32_t
run_pulse(nx_gd403_flash_state_t* o, uint32_t offset, uint32_t value,
          bool erase) {
    const bool b = o->bank1;
    const uint32_t bound = erase ? UINT32_C(600000) : UINT32_C(1000);
    uint32_t previous = TIMER_CNT(TIMER1) & UINT16_MAX, elapsed = 0U,
             wraps = 0U;
    /* Independent instruction-count backstop if the timer also fails. */
    uint32_t spins = erase ? UINT32_C(8000000) : UINT32_C(32768);
#ifdef NX_GD403_FLASH_LAUNCH
    NX_GD403_FLASH_LAUNCH(erase, offset, value);
#else
    if (erase) {
        if (b)
            FMC_CTL1 = FMC_CTL1_PER | FMC_CTL1_START;
        else
            FMC_CTL0 = FMC_CTL0_PER | FMC_CTL0_START;
    } else {
        *(volatile uint32_t*)(uintptr_t)(FLASH_BASE + offset) = value;
    }
#endif
    NX_GD403_FLASH_BARRIER();
    for (;;) {
        NX_GD403_FLASH_TICK();
        const uint32_t sr = b ? FMC_STAT1 : FMC_STAT0;
        if (o->phase != GD403_FLASH_HARD_FAULT &&
            (TIMER_INTF(TIMER1) & TIMER_INTF_UPIF) != 0U) {
            TIMER_INTF(TIMER1) = ~(uint32_t)TIMER_INTF_UPIF;
            NX_GD403_FLASH_BARRIER();
            /* Keep draining in SRAM. The observer may execute from Flash. */
            if ((TIMER_INTF(TIMER1) & TIMER_INTF_UPIF) != 0U)
                o->phase = GD403_FLASH_HARD_FAULT;
            else
                ++wraps;
        }
        if ((sr & FMC_STAT0_BUSY) == 0U && (sr & FLAGS) != 0U)
            break;
        const uint32_t count = TIMER_CNT(TIMER1) & UINT16_MAX;
        elapsed += (count - previous) & UINT16_MAX;
        previous = count;
        if (elapsed > bound || --spins == 0U) {
            if ((sr & FMC_STAT0_BUSY) == 0U)
                break;
            o->phase = GD403_FLASH_HARD_FAULT;
            NX_GD403_FLASH_BARRIER();
            NX_GD403_FLASH_PARK();
        }
    }
    return wraps;
}

#ifndef NX_GD403_FLASH_QUIET
static bool maintenance_context(void) {
    if ((MPU->CTRL & MPU_CTRL_ENABLE_Msk) != 0U || SysTick->LOAD != 0U ||
        (SCB->ICSR & (SCB_ICSR_PENDSTSET_Msk | SCB_ICSR_PENDSVSET_Msk)) != 0U ||
        !NX_GD403_FLASH_SRAM_BUFFER(pulse_image, sizeof pulse_image))
        return false;
    /* Only TIMER1 may publish while we temporarily service its wraps in RAM. */
    for (uint32_t i = 0; i < 3U; ++i) {
        const uint32_t allowed =
            i == 0U ? UINT32_C(1) << (uint32_t)TIMER1_IRQn : 0U;
        if (((NVIC->ISER[i] | NVIC->ISPR[i]) & ~allowed) != 0U)
            return false;
    }
    return true;
}
#define NX_GD403_FLASH_QUIET() maintenance_context()
#endif

static nx_result_t withdraw(nx_gd403_flash_state_t* o) {
    const bool b = o->bank1;
    if ((status(b) & FMC_STAT0_BUSY) != 0U)
        return NX_ERROR_BUSY;
    uint32_t ctl = control(b);
    if ((ctl & ~(uint32_t)(MODE | FMC_CTL0_LK)) != 0U)
        return NX_ERROR_IO;
    if ((ctl & FMC_CTL0_LK) == 0U) {
        mode(b, 0U);
        NX_GD403_FLASH_CLEAR(b, FLAGS);
        NX_GD403_FLASH_LOCK(b);
        nx_arch_dsb();
    }
    if (control(b) != FMC_CTL0_LK ||
        (status(b) & (FLAGS | FMC_STAT0_BUSY)) != 0U)
        return NX_ERROR_IO;
    o->phase = GD403_FLASH_IDLE;
    return NX_SUCCESS;
}

static nx_result_t recover(void* ctx) {
    nx_gd403_flash_state_t* o = ctx;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (o == NULL || o->geometry == NULL)
        return NX_ERROR_STATE;
    if (o->phase == GD403_FLASH_HARD_FAULT)
        return NX_ERROR_STATE;
    if (o->phase == GD403_FLASH_OWNED)
        return withdraw(o);
    return available(o) ? NX_SUCCESS : NX_ERROR_BUSY;
}

nx_result_t nx_gd403_flash_close(nx_gd403_flash_state_t* o) {
    if (o == NULL)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (o->geometry == NULL)
        return NX_SUCCESS;
    const nx_result_t r = recover(o);
    if (r == NX_SUCCESS)
        o->geometry = NULL;
    return r;
}
nx_result_t nx_gd403_flash_read_only_close(nx_gd403_flash_state_t* o) {
    if (o == NULL)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (o->phase != GD403_FLASH_IDLE)
        return NX_ERROR_BUSY;
    o->geometry = NULL;
    return NX_SUCCESS;
}

static nx_result_t admit(nx_gd403_flash_state_t* o, uint32_t offset, size_t n,
                         nx_time_us_t deadline, bool erase) {
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!in_range(o, offset, n) || n == 0U || !o->writable)
        return NX_ERROR_INVALID;
    const size_t unit = erase ? (offset >= BANK_BYTES ? 4096U : 2048U) : 4U;
    if (offset % unit != 0U || n % unit != 0U)
        return NX_ERROR_INVALID;
    if (offset < CODE_BYTES || FLASH_BASE + offset < NX_GD403_FLASH_IMAGE_END)
        return NX_ERROR_PERMISSION;
    if (offset < BANK_BYTES && n > BANK_BYTES - offset)
        return NX_ERROR_UNSUPPORTED;
    if (deadline == NX_DEADLINE_NEVER)
        return NX_ERROR_UNSUPPORTED;
    if (!nx_gd403_system_ready() || o->phase == GD403_FLASH_HARD_FAULT)
        return NX_ERROR_STATE;
    if (nx_deadline_expired(deadline, nx_time_now_us()))
        return NX_ERROR_TIMEOUT;
    if ((FMC_OBSTAT & (FMC_OBSTAT_SPC | FMC_OBSTAT_OBERR)) != 0U ||
        FMC_WP != UINT32_MAX || (FMC_WSEN & FMC_WSEN_BPEN) != 0U)
        return NX_ERROR_PERMISSION;
    if (o->phase != GD403_FLASH_IDLE || !available(o) ||
        !NX_GD403_FLASH_QUIET())
        return NX_ERROR_BUSY;
    return NX_SUCCESS;
}

static nx_result_t mutate(nx_gd403_flash_state_t* o, uint32_t offset,
                          const uint8_t* bytes, size_t n, nx_time_us_t deadline,
                          bool erase) {
    nx_result_t result = admit(o, offset, n, deadline, erase);
    if (result != NX_SUCCESS)
        return result;
    if (!erase &&
        (!clean_buffer(o, bytes, n) ||
         (!NX_GD403_FLASH_SRAM_BUFFER(bytes, n) &&
          !inside(bytes, n, (uintptr_t)NX_GD403_FLASH_MEMORY,
                  (uintptr_t)NX_GD403_FLASH_MEMORY + o->geometry->size)) ||
         overlaps(bytes, n, (const void*)(NX_GD403_FLASH_MEMORY + offset), n)))
        return NX_ERROR_INVALID;
    const bool b = offset >= BANK_BYTES;
    const uint32_t step = erase ? (b ? 4096U : 2048U) : 4U;
    o->phase = GD403_FLASH_OWNED;
    o->bank1 = b;
    NX_GD403_FLASH_UNLOCK(b);
    nx_arch_dsb();
    if (control(b) != 0U)
        result = NX_ERROR_IO;
    for (size_t i = 0; result == NX_SUCCESS && i < n; i += step) {
        if (nx_deadline_expired(deadline, nx_time_now_us())) {
            result = NX_ERROR_TIMEOUT;
            break;
        }
        const uint32_t address = offset + (uint32_t)i;
        uint32_t value = 0U;
        if (!erase) {
            value = (uint32_t)bytes[i] | (uint32_t)bytes[i + 1U] << 8U |
                    (uint32_t)bytes[i + 2U] << 16U |
                    (uint32_t)bytes[i + 3U] << 24U;
            const uint32_t current =
                *(const volatile uint32_t*)(NX_GD403_FLASH_MEMORY + address);
            if (value == current)
                continue;
            /* RM 2.3: only an all-zero program may target a non-erased word. */
            if (current != UINT32_MAX && value != 0U) {
                result = NX_ERROR_IO;
                break;
            }
        }
        NX_GD403_FLASH_CLEAR(b, FLAGS);
        const uint32_t operation = erase ? FMC_CTL0_PER : FMC_CTL0_PG;
        mode(b, operation);
        if (erase) {
            if (b)
                FMC_ADDR1 = FLASH_BASE + address;
            else
                FMC_ADDR0 = FLASH_BASE + address;
        }
        nx_arch_dsb();
        if (control(b) != operation ||
            (status(b) & (FLAGS | FMC_STAT0_BUSY)) != 0U) {
            result = NX_ERROR_IO;
            break;
        }
        const nx_arch_irq_state_t irq = nx_arch_irq_save();
        if (!NX_GD403_FLASH_QUIET() || !nx_gd403_system_ready()) {
            nx_arch_irq_restore(irq);
            result = NX_ERROR_BUSY;
            break;
        }
        if (nx_deadline_expired(deadline, nx_time_now_us())) {
            nx_arch_irq_restore(irq);
            result = NX_ERROR_TIMEOUT;
            break;
        }
#ifdef NX_GD403_FLASH_LAUNCH
        uint32_t wraps = run_pulse(o, address, value, erase);
#else
        uint32_t wraps = entry()(o, address, value, erase);
#endif
        if (o->phase == GD403_FLASH_HARD_FAULT)
            nx_gd403_flash_time_lost();
        nx_gd403_flash_account_wraps(wraps);
        nx_arch_irq_restore(irq);
        if ((status(b) & (FMC_STAT0_BUSY | FLAGS)) != FMC_STAT0_ENDF) {
            result = NX_ERROR_IO;
            break;
        }
        if (erase) {
            for (uint32_t j = 0U; j < step; j += 4U) {
                if (*(const volatile uint32_t*)(NX_GD403_FLASH_MEMORY +
                                                address + j) != UINT32_MAX) {
                    result = NX_ERROR_IO;
                    break;
                }
            }
        } else if (*(const volatile uint32_t*)(NX_GD403_FLASH_MEMORY +
                                               address) != value)
            result = NX_ERROR_IO;
    }
    nx_result_t cleanup = withdraw(o);
    if (cleanup != NX_SUCCESS)
        return cleanup;
    return result == NX_SUCCESS &&
                   nx_deadline_expired(deadline, nx_time_now_us())
               ? NX_ERROR_TIMEOUT
               : result;
}
static nx_result_t program(void* owner, uint32_t offset, const void* data,
                           size_t n, nx_time_us_t deadline) {
    return mutate(owner, offset, data, n, deadline, false);
}
static nx_result_t erase(void* owner, uint32_t offset, size_t n,
                         nx_time_us_t deadline) {
    return mutate(owner, offset, NULL, n, deadline, true);
}
const nx_flash_ops_t nx_gd403_flash_ops = {geometry, read, program, erase,
                                           recover};
const nx_flash_ops_t nx_gd403_flash_read_only_ops = {.geometry = geometry,
                                                     .read = read};
