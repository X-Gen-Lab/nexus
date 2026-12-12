/**
 * \file            crc.c
 * \brief           Fixed 32-bit word CRC on the GD32 AHB calculator
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-12-01
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "gd_crc.h"
#include "include/nexus/soc/gd32_crc_blocks.h"
#include "nexus/arch/arch.h"
#if defined(GD32F403)
#include "gd32f403_crc.h"
#include "gd32f403_rcu.h"
#include "system.h"
#define NX_GD_CRC_GATE       RCU_AHBEN
#define NX_GD_CRC_GATE_MASK  RCU_AHBEN_CRCEN
#define NX_GD_CRC_CLOCK_LIVE nx_gd403_system_ready
#else
#include "gd32f4xx_crc.h"
#include "gd32f4xx_provider.h"
#include "gd32f4xx_rcu.h"
#define NX_GD_CRC_GATE       RCU_AHB1EN
#define NX_GD_CRC_GATE_MASK  RCU_AHB1EN_CRCEN
#define NX_GD_CRC_CLOCK_LIVE nx_gd32_system_ready
#endif

/** \brief Only an unmasked privileged task may drive the serialized unit. */
static bool task(void) {
    return nx_arch_is_privileged() && !nx_arch_in_isr() &&
           !nx_arch_irq_is_masked();
}

nx_result_t nx_gd_crc_prepare(nx_gd_crc_state_t* state) {
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (state->live || state->gate_owned || !NX_GD_CRC_CLOCK_LIVE())
        return NX_ERROR_STATE;
    const nx_arch_irq_state_t irq = nx_arch_irq_save();
    state->gate_owned = (NX_GD_CRC_GATE & NX_GD_CRC_GATE_MASK) == 0U;
    if (state->gate_owned) {
        rcu_periph_clock_enable(RCU_CRC);
        nx_arch_dsb();
    }
    state->live = (NX_GD_CRC_GATE & NX_GD_CRC_GATE_MASK) != 0U;
    nx_arch_irq_restore(irq);
    return state->live ? NX_SUCCESS : NX_ERROR_IO;
}

nx_result_t nx_gd_crc_close(nx_gd_crc_state_t* state) {
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    state->live = false;
    if (state->gate_owned) {
        const nx_arch_irq_state_t irq = nx_arch_irq_save();
        rcu_periph_clock_disable(RCU_CRC);
        nx_arch_dsb();
        state->gate_owned = (NX_GD_CRC_GATE & NX_GD_CRC_GATE_MASK) != 0U;
        nx_arch_irq_restore(irq);
    }
    return state->gate_owned ? NX_ERROR_IO : NX_SUCCESS;
}

/** \brief Reject aliases with the state, register block or clock control. */
static bool independent(const nx_gd_crc_state_t* state, const void* data,
                        size_t bytes) {
    return !nx_io_dispatch_overlap(data, bytes, state, sizeof(*state)) &&
           !nx_io_dispatch_overlap(data, bytes,
                                   (const void*)(uintptr_t)CRC_BASE, 12U) &&
           !nx_io_dispatch_overlap(data, bytes, (const void*)&NX_GD_CRC_GATE,
                                   sizeof(NX_GD_CRC_GATE));
}

/** \brief Check the live time domain and calculator before publishing data. */
static nx_result_t progress(nx_time_us_t deadline) {
    if (!NX_GD_CRC_CLOCK_LIVE())
        return NX_ERROR_STATE;
    if ((NX_GD_CRC_GATE & NX_GD_CRC_GATE_MASK) == 0U)
        return NX_ERROR_IO;
    return nx_deadline_expired(deadline, nx_time_now_us()) ? NX_ERROR_TIMEOUT
                                                           : NX_SUCCESS;
}

/** \brief Confirm the self-clearing reset bit and the documented initial word.
 */
static nx_result_t reset(nx_time_us_t deadline) {
    crc_data_register_reset();
    nx_arch_dsb();
    for (unsigned attempt = 0U; attempt < 8U; ++attempt) {
        nx_result_t result = progress(deadline);
        if (result != NX_SUCCESS)
            return result;
        if ((CRC_CTL & CRC_CTL_RST) == 0U &&
            crc_data_register_read() == UINT32_MAX)
            return NX_SUCCESS;
    }
    return NX_ERROR_IO;
}

static nx_result_t begin(nx_time_us_t deadline) {
    nx_result_t status = progress(deadline);
    return status == NX_SUCCESS ? reset(deadline) : status;
}

static nx_result_t feed(const uint32_t* words, size_t count,
                        nx_time_us_t deadline, uint32_t* value) {
    nx_result_t status = NX_SUCCESS;
    for (size_t i = 0U; i < count && status == NX_SUCCESS; ++i) {
        /* The unit takes four AHB clocks per word and buffers its input. The
         * SPL word write already reads DATA once. Three more ordered peripheral
         * reads cover the remaining clocks before sampling or feeding again. */
        (void)crc_single_data_calculate(words[i]);
        (void)crc_data_register_read();
        (void)crc_data_register_read();
        *value = crc_data_register_read();
        status = progress(deadline);
    }
    return status;
}

static nx_result_t publish(nx_time_us_t deadline, uint32_t value,
                           uint32_t* output) {
    nx_result_t status = progress(deadline);
    if (status == NX_SUCCESS)
        *output = value;
    return status;
}

/** \brief The public dispatcher has checked each caller extent and its size. */
static nx_result_t compute(void* context, const uint32_t* words, size_t count,
                           nx_time_us_t deadline, uint32_t* output) {
    const nx_gd_crc_state_t* state = context;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!state->live)
        return NX_ERROR_STATE;
    if (!independent(state, output, sizeof(*output)) ||
        !independent(state, words, count * sizeof(*words)))
        return NX_ERROR_INVALID;
    nx_result_t status = begin(deadline);
    uint32_t value = UINT32_MAX;
    if (status == NX_SUCCESS)
        status = feed(words, count, deadline, &value);
    return status == NX_SUCCESS ? publish(deadline, value, output) : status;
}

nx_result_t nx_gd_crc_compute_blocks(const nx_crc_port_t* port,
                                     const nx_gd_crc_block_t* blocks,
                                     size_t count, nx_time_us_t deadline,
                                     uint32_t* output) {
    if (!nx_io_dispatch_span(port, sizeof(*port), _Alignof(nx_crc_port_t)) ||
        !port->ops || !port->context || count > SIZE_MAX / sizeof(*blocks) ||
        !nx_io_dispatch_span(output, sizeof(*output), _Alignof(uint32_t)))
        return NX_ERROR_INVALID;
    if (port->ops != &nx_gd_crc_ops)
        return NX_ERROR_UNSUPPORTED;
    const nx_gd_crc_state_t* state = port->context;
    if (!nx_io_dispatch_span(state, sizeof(*state),
                             _Alignof(nx_gd_crc_state_t)))
        return NX_ERROR_INVALID;
    if (!task())
        return NX_ERROR_CONTEXT;
    if (!state->live)
        return NX_ERROR_STATE;
    const size_t metadata = count * sizeof(*blocks);
    if (!independent(state, output, sizeof(*output)) ||
        nx_io_dispatch_overlap(output, sizeof(*output), port, sizeof(*port)) ||
        nx_io_dispatch_overlap(output, sizeof(*output), port->ops,
                               sizeof(*port->ops)) ||
        (count &&
         (!nx_io_dispatch_span(blocks, metadata, _Alignof(nx_gd_crc_block_t)) ||
          !independent(state, blocks, metadata) ||
          nx_io_dispatch_overlap(blocks, metadata, output, sizeof(*output)))))
        return NX_ERROR_INVALID;
    for (size_t i = 0; i < count; ++i) {
        const nx_gd_crc_block_t block = blocks[i];
        if (block.bytes && (block.bytes % sizeof(uint32_t) ||
                            !nx_io_dispatch_span(block.words, block.bytes,
                                                 _Alignof(uint32_t)) ||
                            !independent(state, block.words, block.bytes) ||
                            nx_io_dispatch_overlap(block.words, block.bytes,
                                                   output, sizeof(*output))))
            return NX_ERROR_INVALID;
        if (nx_deadline_expired(deadline, nx_time_now_us()))
            return NX_ERROR_TIMEOUT;
    }
    nx_result_t status = begin(deadline);
    uint32_t value = UINT32_MAX;
    for (size_t i = 0; i < count && status == NX_SUCCESS; ++i)
        status = feed(blocks[i].words, blocks[i].bytes / sizeof(uint32_t),
                      deadline, &value);
    return status == NX_SUCCESS ? publish(deadline, value, output) : status;
}

const nx_crc_ops_t nx_gd_crc_ops = {.compute = compute};
