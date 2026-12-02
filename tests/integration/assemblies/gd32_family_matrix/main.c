/**
 * \file            main.c
 * \brief           Minimal public GD32 platform and optional GPIO consumer
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#ifdef NX_GD32_MATRIX_DEBUG_HOLD
#include "nexus/soc/gd32/debug_hold.h"
#endif
#include "nexus/core/memory.h"
#include "nexus_bindings.h"
#if defined(NX_GD32_MATRIX_GPIO)
#include "nexus/io/gpio.h"
#include "nexus_factory_strong.h"
#endif

#if NEXUS_MEMORY_TCM || NEXUS_MEMORY_ADDSRAM
static volatile bool s_reset_ram_ready;
#if NEXUS_MEMORY_TCM
NX_MEMORY_TCM_DATA static volatile uint32_t s_tcm_initial =
    UINT32_C(0x1f3d829e);
NX_MEMORY_TCM_BSS static volatile uint32_t s_tcm_zero;
NX_MEMORY_TCM_NOINIT static volatile uint32_t s_tcm_saved;
#endif
#if NEXUS_MEMORY_ADDSRAM
NX_MEMORY_ADDSRAM_DATA static volatile uint32_t s_extra_initial =
    UINT32_C(0x8e2d47b1);
NX_MEMORY_ADDSRAM_BSS static volatile uint32_t s_extra_zero;
NX_MEMORY_ADDSRAM_NOINIT static volatile uint32_t s_extra_saved;
#endif

/** \brief Check each selected bank before application code starts. */
__attribute__((constructor)) static void observe_reset_ram(void) {
    bool ready = true;
#if NEXUS_MEMORY_TCM
    ready = s_tcm_initial == UINT32_C(0x1f3d829e) && s_tcm_zero == 0U;
#endif
#if NEXUS_MEMORY_ADDSRAM
    ready =
        ready && s_extra_initial == UINT32_C(0x8e2d47b1) && s_extra_zero == 0U;
#endif
    s_reset_ram_ready = ready;
}
#endif

#if defined(NX_GD32_MATRIX_BSS_BYTES)
static volatile uint8_t s_matrix_ram[NX_GD32_MATRIX_BSS_BYTES];
#endif
#if defined(NX_GD32_MATRIX_ROM_BYTES)
static const uint8_t s_matrix_rom[NX_GD32_MATRIX_ROM_BYTES] = {1U};
static volatile uint8_t s_matrix_sink;
#endif

/** \brief Retain actual startup, lifecycle and the selected public GPIO face.
 */
static int exercise_platform(void) {
    nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
#if defined(NX_GD32_MATRIX_BSS_BYTES)
    s_matrix_ram[0] = 1U;
    s_matrix_ram[NX_GD32_MATRIX_BSS_BYTES - 1U] = 2U;
#endif
#if defined(NX_GD32_MATRIX_ROM_BYTES)
    const volatile uint8_t* bytes = s_matrix_rom;
    s_matrix_sink = bytes[0];
    s_matrix_sink = bytes[NX_GD32_MATRIX_ROM_BYTES - 1U];
#endif
#if defined(NX_GD32_MATRIX_GPIO)
    const nx_gpio_port_t* gpio = nx_factory_gpio_ref(NX_GPIO_REF_STATUS);
    if (gpio == NULL)
        return 2;
    nx_result_t written = nx_gpio_port_write(gpio, 16U, 0U);
    uint32_t value = 0U;
    nx_result_t observed = nx_gpio_port_read(gpio, &value);
    if (written != NX_SUCCESS || observed != NX_SUCCESS)
        return 3;
#endif
    return nx_platform_stop() == NX_SUCCESS ? 0 : 4;
}

int main(void) {
#if NEXUS_MEMORY_TCM || NEXUS_MEMORY_ADDSRAM
    if (!s_reset_ram_ready)
        return 7;
#if NEXUS_MEMORY_TCM
    s_tcm_saved = UINT32_C(0x72657374);
#endif
#if NEXUS_MEMORY_ADDSRAM
    s_extra_saved = UINT32_C(0x72657374);
#endif
#endif
#ifdef NX_GD32_MATRIX_DEBUG_HOLD
    nx_result_t opened = nx_gd32_debug_hold_begin(NX_GD32_DEBUG_TIMEBASE);
    if (opened != NX_SUCCESS) {
        if (opened == NX_ERROR_IO)
            (void)nx_gd32_debug_hold_end();
        return 5;
    }
#endif
    int result = exercise_platform();
#ifdef NX_GD32_MATRIX_DEBUG_HOLD
    if (nx_gd32_debug_hold_end() != NX_SUCCESS)
        return 6;
#endif
    return result;
}
