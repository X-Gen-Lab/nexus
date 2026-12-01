/**
 * \file            sdio_function.c
 * \brief           One-bit SD I/O card control through the F103ZE CPSM.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "drivers/sdio/instance.h"
#include "private/hardware.h"
#if defined(NX_STM32F1_SDIO_FUNCTION_PAYLOAD)
#include <string.h>
#endif

#define IO_R4_READY    UINT32_C(0x80000000)
#define IO_R4_MEMORY   UINT32_C(0x08000000)
#define IO_ADDRESS_MAX UINT32_C(0x0001ffff)
#define IO_WRITE       UINT32_C(0x80000000)
#define IO_READBACK    UINT32_C(0x08000000)

enum {
    IO_ENABLE = 2U,
    IO_READY = 3U,
    IO_IRQ_ENABLE = 4U,
    IO_IRQ_PENDING = 5U,
    IO_ABORT = 6U,
    IO_RESET = 8U,
    IO_CIS = 9U,
    IO_INIT_POLLS = 4096U,
    IO_READY_POLLS = 2048U,
    IO_CLOSE_US = 1000000U
};

static nx_result_t direct(nx_stm32f1_sdio_block_t* state, uint8_t function,
                          uint32_t address, uint32_t flags, uint8_t* value,
                          nx_time_us_t deadline) {
    uint32_t argument = ((uint32_t)function << 28U) | (address << 9U) | flags;
    if ((flags & IO_WRITE) != 0U)
        argument |= *value;
    nx_stm32f1_sdio_reply_t reply;
    nx_result_t result = nx_stm32f1_sdio_command(
        &state->host, 52U, argument, NX_STM32F1_SDIO_SHORT, &reply, deadline);
    if (result != NX_SUCCESS)
        return result;
    if ((reply.words[0] & NX_STM32F1_SDIO_R5_ERRORS) != 0U)
        return NX_ERROR_IO;
    if ((flags & IO_WRITE) == 0U || (flags & IO_READBACK) != 0U)
        *value = (uint8_t)reply.words[0];
    return NX_SUCCESS;
}

static nx_result_t write_control(nx_stm32f1_sdio_block_t* state,
                                 uint8_t address, uint8_t value,
                                 nx_time_us_t deadline) {
    uint8_t observed = value;
    const nx_result_t result =
        direct(state, 0U, address, IO_WRITE | IO_READBACK, &observed, deadline);
    if (result != NX_SUCCESS)
        return result;
    return observed == value ? NX_SUCCESS : NX_ERROR_IO;
}

static uint8_t function_mask(const nx_stm32f1_sdio_block_t* state) {
    return (uint8_t)((UINT32_C(1) << (state->functions + 1U)) - 2U);
}

static nx_result_t wait_ready(nx_stm32f1_sdio_block_t* state, uint8_t expected,
                              nx_time_us_t deadline) {
    for (unsigned i = 0U; i < IO_READY_POLLS; ++i) {
        uint8_t status;
        nx_result_t result = direct(state, 0U, IO_READY, 0U, &status, deadline);
        if (result != NX_SUCCESS)
            return result;
        if ((status & function_mask(state)) == expected)
            return NX_SUCCESS;
    }
    return NX_ERROR_TIMEOUT;
}

static nx_result_t negotiate(nx_stm32f1_sdio_block_t* state, uint8_t* count,
                             nx_time_us_t deadline) {
    for (unsigned i = 0U; i < IO_INIT_POLLS; ++i) {
        nx_stm32f1_sdio_reply_t reply;
        nx_result_t result =
            nx_stm32f1_sdio_command(&state->host, 5U, NX_STM32F1_SDIO_OCR_3V3,
                                    NX_STM32F1_SDIO_OCR, &reply, deadline);
        if (result != NX_SUCCESS)
            return result;
        const uint32_t ocr = reply.words[0];
        const uint8_t functions = (uint8_t)((ocr >> 28U) & 7U);
        if ((ocr & IO_R4_MEMORY) != 0U)
            return NX_ERROR_UNSUPPORTED;
        if ((ocr & IO_R4_READY) != 0U) {
            if (functions == 0U || (ocr & NX_STM32F1_SDIO_OCR_3V3) == 0U)
                return NX_ERROR_UNSUPPORTED;
            *count = functions;
            return NX_SUCCESS;
        }
    }
    return NX_ERROR_TIMEOUT;
}

static nx_result_t identify(nx_stm32f1_sdio_block_t* state,
                            nx_time_us_t deadline) {
    uint8_t before;
    nx_result_t result = negotiate(state, &before, deadline);
    if (result == NX_SUCCESS) {
        /* CMD0 does not reset the I/O portion of an SD I/O card. */
        uint8_t reset = IO_RESET;
        result = direct(state, 0U, IO_ABORT, IO_WRITE, &reset, deadline);
    }
    uint8_t after;
    if (result == NX_SUCCESS)
        result = negotiate(state, &after, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (before != after)
        return NX_ERROR_IO;

    nx_stm32f1_sdio_reply_t reply;
    result = nx_stm32f1_sdio_command(&state->host, 3U, 0U,
                                     NX_STM32F1_SDIO_SHORT, &reply, deadline);
    if (result != NX_SUCCESS)
        return result;
    if ((reply.words[0] & UINT32_C(0xe000)) != 0U ||
        (reply.words[0] >> 16U) == 0U)
        return NX_ERROR_IO;
    state->functions = after;
    state->rca = (uint16_t)(reply.words[0] >> 16U);
    result =
        nx_stm32f1_sdio_command(&state->host, 7U, (uint32_t)state->rca << 16U,
                                NX_STM32F1_SDIO_SHORT, &reply, deadline);
    if (result != NX_SUCCESS)
        return result;
    return (reply.words[0] & NX_STM32F1_SDIO_R1_ERRORS) == 0U ? NX_SUCCESS
                                                              : NX_ERROR_IO;
}

static nx_result_t control_result(nx_stm32f1_sdio_block_t* state,
                                  nx_result_t result) {
    if (result != NX_SUCCESS)
        state->state = NX_BLOCK_UNCERTAIN;
    return result;
}

/** \brief Retire the original card on observation of removal. */
static bool original_card_present(nx_stm32f1_sdio_block_t* state) {
    if (!nx_stm32f1_sdio_socket_present())
        state->removed = true;
    return !state->removed;
}

#if defined(NX_STM32F1_SDIO_FUNCTION_PAYLOAD)
/** \brief Confirm the one-bit bus and disconnect the card's DAT3 pull-up. */
static nx_result_t configure_payload_bus(nx_stm32f1_sdio_block_t* state,
                                         nx_time_us_t deadline) {
    enum { BUS_INTERFACE = 7U, WIDTH_MASK = 3U, CD_DISABLE = 0x80U };
    /* SDIO 3.00 Table 6-2 requires CD Disable before issuing CMD53. */
    uint8_t bus = CD_DISABLE;
    const nx_result_t result = direct(state, 0U, BUS_INTERFACE,
                                      IO_WRITE | IO_READBACK, &bus, deadline);
    const bool present = original_card_present(state);
    if (result != NX_SUCCESS)
        return result;
    return present && (bus & (WIDTH_MASK | CD_DISABLE)) == CD_DISABLE
               ? NX_SUCCESS
               : NX_ERROR_IO;
}
#endif

static nx_result_t activate(void* context, nx_time_us_t deadline) {
    nx_stm32f1_sdio_block_t* state = context;
    nx_result_t result = nx_stm32f1_sdio_socket_check(state, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (state->state != NX_BLOCK_STOPPED || !nx_stm32f1_sdio_socket_present())
        return NX_ERROR_STATE;
    state->removed = false;
    state->state = NX_BLOCK_ACTIVE;
    result = nx_stm32f1_sdio_open(&state->host, deadline);
    if (result == NX_SUCCESS)
        result = nx_stm32f1_sdio_startup_clocks(deadline);
    if (result == NX_SUCCESS)
        result = identify(state, deadline);
    if (result == NX_SUCCESS && !original_card_present(state))
        result = NX_ERROR_IO;
#if defined(NX_STM32F1_SDIO_FUNCTION_PAYLOAD)
    if (result == NX_SUCCESS && state->max_function_blocks != 0U)
        result = configure_payload_bus(state, deadline);
#endif
    if (result == NX_SUCCESS)
        state->state = NX_BLOCK_READY;
    return control_result(state, result);
}

static nx_result_t ready(nx_stm32f1_sdio_block_t* state,
                         nx_time_us_t deadline) {
    const nx_result_t result = nx_stm32f1_sdio_socket_check(state, deadline);
    if (result != NX_SUCCESS)
        return result;
    return state->state == NX_BLOCK_READY && original_card_present(state)
               ? NX_SUCCESS
               : NX_ERROR_STATE;
}

static bool valid_output(const nx_stm32f1_sdio_block_t* state, const void* data,
                         size_t bytes, size_t alignment) {
    const uint32_t sram_bytes = UINT32_C(65536);
    if (bytes > sram_bytes || !nx_io_dispatch_span(data, bytes, alignment) ||
        nx_io_dispatch_overlap(data, bytes, state, sizeof(*state)))
        return false;
#if !defined(NEXUS_CMSIS_HOST_MODEL)
    return (uintptr_t)data >= SRAM_BASE &&
           (uintptr_t)data <= SRAM_BASE + sram_bytes - bytes;
#else
    return !nx_io_dispatch_overlap(data, bytes, (const void*)PERIPH_BASE,
                                   UINT32_C(0x20000000)) &&
           !nx_io_dispatch_overlap(data, bytes, (const void*)SCS_BASE,
                                   UINT32_C(0x100000));
#endif
}

static nx_result_t enable(void* context, uint8_t function, bool enabled,
                          nx_time_us_t deadline) {
    nx_stm32f1_sdio_block_t* state = context;
    nx_result_t result = ready(state, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (function == 0U || function > state->functions)
        return NX_ERROR_INVALID;

    uint8_t mask;
    result = direct(state, 0U, IO_ENABLE, 0U, &mask, deadline);
    if (result != NX_SUCCESS)
        return control_result(state, result);
    const uint8_t bit = (uint8_t)(1U << function);
    const uint8_t desired =
        (uint8_t)(enabled ? mask | bit : mask & ~bit) & function_mask(state);
    result = write_control(state, IO_ENABLE, desired, deadline);
    if (result == NX_SUCCESS)
        result = wait_ready(state, desired, deadline);
    if (result == NX_SUCCESS)
        state->enabled_functions = desired;
    return control_result(state, result);
}

static nx_result_t read_byte(void* context, uint8_t function, uint32_t address,
                             uint8_t* value, nx_time_us_t deadline) {
    nx_stm32f1_sdio_block_t* state = context;
    nx_result_t result = ready(state, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (function > state->functions || address > IO_ADDRESS_MAX ||
        !valid_output(state, value, sizeof(*value), 1U))
        return NX_ERROR_INVALID;
    if (function != 0U && (state->enabled_functions & (1U << function)) == 0U)
        return NX_ERROR_STATE;
    uint8_t byte;
    result = direct(state, function, address, 0U, &byte, deadline);
    if (result == NX_SUCCESS)
        *value = byte;
    return control_result(state, result);
}

static nx_result_t write_byte(void* context, uint8_t function, uint32_t address,
                              uint8_t value, nx_time_us_t deadline) {
    nx_stm32f1_sdio_block_t* state = context;
    const nx_result_t result = ready(state, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (function == 0U || function > state->functions ||
        address > IO_ADDRESS_MAX)
        return NX_ERROR_INVALID;
    if ((state->enabled_functions & (1U << function)) == 0U)
        return NX_ERROR_STATE;
    return control_result(
        state, direct(state, function, address, IO_WRITE, &value, deadline));
}

static nx_result_t cis_pointer(nx_stm32f1_sdio_block_t* state, uint32_t address,
                               uint32_t* pointer, nx_time_us_t deadline) {
    uint32_t result = 0U;
    for (unsigned i = 0U; i < 3U; ++i) {
        uint8_t byte;
        const nx_result_t read =
            direct(state, 0U, address + i, 0U, &byte, deadline);
        if (read != NX_SUCCESS)
            return read;
        result |= (uint32_t)byte << (8U * i);
    }
    if (result > IO_ADDRESS_MAX)
        return NX_ERROR_IO;
    *pointer = result;
    return NX_SUCCESS;
}

static nx_result_t inspect_function(nx_stm32f1_sdio_block_t* state,
                                    uint8_t index,
                                    nx_sdio_function_info_t* info,
                                    nx_time_us_t deadline) {
    const uint32_t base = ((uint32_t)index + 1U) << 8U;
    uint8_t code;
    nx_result_t result = direct(state, 0U, base, 0U, &code, deadline);
    if (result != NX_SUCCESS)
        return result;
    code &= 15U;
    if (code == 15U)
        result = direct(state, 0U, base + 1U, 0U, &code, deadline);
    if (result != NX_SUCCESS)
        return result;
    info->interface_code = code;
    return cis_pointer(state, base + IO_CIS, &info->cis_address, deadline);
}

static nx_result_t inspect(void* context, nx_sdio_io_info_t* info,
                           nx_time_us_t deadline) {
    nx_stm32f1_sdio_block_t* state = context;
    nx_result_t result = ready(state, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (!valid_output(state, info, sizeof(*info), _Alignof(nx_sdio_io_info_t)))
        return NX_ERROR_INVALID;

    nx_sdio_io_info_t snapshot = {.function_count = state->functions};
    result =
        direct(state, 0U, IO_ENABLE, 0U, &snapshot.enabled_functions, deadline);
    if (result == NX_SUCCESS)
        result = direct(state, 0U, IO_IRQ_ENABLE, 0U,
                        &snapshot.interrupt_functions, deadline);
    if (result == NX_SUCCESS)
        result =
            cis_pointer(state, IO_CIS, &snapshot.common_cis_address, deadline);
    for (uint8_t i = 0U; result == NX_SUCCESS && i < state->functions; ++i) {
        result = inspect_function(state, i, &snapshot.functions[i], deadline);
#if defined(NX_STM32F1_SDIO_FUNCTION_PAYLOAD)
        snapshot.functions[i].block_bytes = state->function_block_bytes[i];
#endif
    }
    if (result == NX_SUCCESS) {
        snapshot.enabled_functions &= function_mask(state);
        snapshot.interrupt_functions &= function_mask(state);
        *info = snapshot;
    }
    return control_result(state, result);
}

static nx_result_t pending(void* context, uint8_t* flags,
                           nx_time_us_t deadline) {
    nx_stm32f1_sdio_block_t* state = context;
    nx_result_t result = ready(state, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (!valid_output(state, flags, sizeof(*flags), 1U))
        return NX_ERROR_INVALID;
    uint8_t pending_flags;
    result = direct(state, 0U, IO_IRQ_PENDING, 0U, &pending_flags, deadline);
    if (result == NX_SUCCESS)
        *flags = pending_flags & function_mask(state);
    return control_result(state, result);
}

static nx_result_t stop(void* context, nx_time_us_t deadline) {
    nx_stm32f1_sdio_block_t* state = context;
    nx_result_t result = nx_stm32f1_sdio_socket_check(state, deadline);
    if (result != NX_SUCCESS || state->state == NX_BLOCK_STOPPED)
        return result;

    state->state = NX_BLOCK_ACTIVE;
    if (state->rca != 0U && original_card_present(state))
        result = nx_stm32f1_sdio_quiesce(&state->host, deadline);
    if (result == NX_SUCCESS && state->rca != 0U &&
        original_card_present(state)) {
        result = write_control(state, IO_IRQ_ENABLE, 0U, deadline);
        if (result == NX_SUCCESS)
            result = write_control(state, IO_ENABLE, 0U, deadline);
        if (result == NX_SUCCESS)
            result = wait_ready(state, 0U, deadline);
        if (result == NX_SUCCESS)
            result = nx_stm32f1_sdio_command(
                &state->host, 7U, 0U, NX_STM32F1_SDIO_NONE, NULL, deadline);
        if (result == NX_SUCCESS)
            state->rca = 0U;
    }
    if (result == NX_SUCCESS)
        result = nx_stm32f1_sdio_close(&state->host, deadline);
    if (result == NX_SUCCESS) {
        state->rca = 0U;
        state->functions = 0U;
        state->enabled_functions = 0U;
#if defined(NX_STM32F1_SDIO_FUNCTION_PAYLOAD)
        memset(state->function_block_bytes, 0,
               sizeof(state->function_block_bytes));
#endif
        state->state = NX_BLOCK_STOPPED;
    }
    return control_result(state, result);
}

nx_result_t nx_stm32f1_sdio_function_close(nx_stm32f1_sdio_block_t* state) {
    if (state == NULL)
        return NX_ERROR_INVALID;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state->state != NX_BLOCK_UNAVAILABLE &&
        state->state != NX_BLOCK_STOPPED) {
        nx_time_us_t deadline;
        nx_result_t result =
            nx_deadline_finite_after(nx_time_now_us(), IO_CLOSE_US, &deadline);
        if (result == NX_SUCCESS)
            result = stop(state, deadline);
        if (result != NX_SUCCESS)
            return result;
    }
#if defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA_IRQ)
    const nx_result_t irq = nx_stm32f1_sdio_data_irq_release(&state->host);
    if (irq != NX_SUCCESS)
        return irq;
#endif
    return nx_stm32f1_sdio_socket_release(state);
}

const nx_block_ops_t nx_stm32f1_sdio_function_block_ops = {
    .state = nx_stm32f1_sdio_socket_state};

const nx_sdio_io_ops_t nx_stm32f1_sdio_function_ops = {.inspect = inspect,
                                                       .enable = enable,
                                                       .read_byte = read_byte,
                                                       .write_byte = write_byte,
                                                       .pending = pending,
                                                       .activate = activate,
                                                       .stop = stop};

#if defined(NX_STM32F1_SDIO_FUNCTION_PAYLOAD)
enum {
    IO_FBR_BLOCK_SIZE = 16U,
    IO_CAPABILITIES = 8U,
    IO_MULTIBLOCK_SUPPORT = 2U,
    IO_CMD53_MAX_BLOCKS = 511U,
    IO_MAX_READ_BYTES = 512U,
    IO_DRAIN_PROBE_US = 1500U
};

nx_result_t
nx_stm32f1_sdio_function_payload_prepare(nx_stm32f1_sdio_block_t* state,
                                         uint16_t max_blocks) {
#if defined(NX_STM32F1_SDIO_FUNCTION_READ)
    const uint16_t maximum = IO_CMD53_MAX_BLOCKS;
#else
    const uint16_t maximum =
        NX_STM32F1_SDIO_FUNCTION_WRITE_MAX / sizeof(uint32_t);
#endif
    if (max_blocks == 0U || max_blocks > maximum)
        return NX_ERROR_INVALID;
    const nx_result_t result = nx_stm32f1_sdio_block_prepare(state);
    if (result == NX_SUCCESS)
        state->max_function_blocks = max_blocks;
    return result;
}

#if defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA)
nx_result_t
nx_stm32f1_sdio_function_read_dma_prepare(nx_stm32f1_sdio_block_t* state) {
    const nx_result_t result =
        nx_stm32f1_sdio_function_payload_prepare(state, 1U);
    return result == NX_SUCCESS ? nx_stm32f1_sdio_dma_prepare(
                                      &state->host, NX_STM32F1_SDIO_DMA_READ)
                                : result;
}
#endif

#if defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA_IRQ)
nx_result_t
nx_stm32f1_sdio_function_read_dma_irq_prepare(nx_stm32f1_sdio_block_t* state,
                                              uint8_t priority) {
    const nx_result_t result = nx_stm32f1_sdio_function_read_dma_prepare(state);
    return result == NX_SUCCESS
               ? nx_stm32f1_sdio_data_irq_prepare(&state->host, priority)
               : result;
}

void nx_stm32f1_sdio_irq(nx_stm32f1_sdio_block_t* state) {
    nx_stm32f1_sdio_data_irq(&state->host);
}
#endif

static bool read_uses_dma(const nx_stm32f1_sdio_block_t* state) {
#if defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA)
    return state->host.dma_mode == NX_STM32F1_SDIO_DMA_READ;
#else
    (void)state;
    return false;
#endif
}

static uint16_t unit_bytes_multiple(const nx_stm32f1_sdio_block_t* state) {
    return read_uses_dma(state) ? IO_MAX_READ_BYTES : sizeof(uint32_t);
}

static bool valid_packet_size(uint16_t bytes, uint16_t max, uint16_t minimum) {
    return bytes >= minimum && bytes <= max && (bytes & (bytes - 1U)) == 0U;
}

static nx_result_t set_block_size(void* context, uint8_t function,
                                  uint16_t bytes, uint16_t max,
                                  nx_time_us_t deadline) {
    nx_stm32f1_sdio_block_t* state = context;
    nx_result_t result = ready(state, deadline);
    if (result != NX_SUCCESS)
        return result;
    if (function == 0U || function > state->functions ||
        !valid_packet_size(bytes, max, unit_bytes_multiple(state)))
        return NX_ERROR_INVALID;

    uint8_t capabilities;
    result = direct(state, 0U, IO_CAPABILITIES, 0U, &capabilities, deadline);
    if (result != NX_SUCCESS)
        return control_result(state, result);
    if ((capabilities & IO_MULTIBLOCK_SUPPORT) == 0U)
        return NX_ERROR_UNSUPPORTED;

    const uint32_t address = ((uint32_t)function << 8U) + IO_FBR_BLOCK_SIZE;
    uint8_t low = (uint8_t)bytes;
    uint8_t high = (uint8_t)(bytes >> 8U);
    result = direct(state, 0U, address, IO_WRITE | IO_READBACK, &low, deadline);
    if (result == NX_SUCCESS)
        result = direct(state, 0U, address + 1U, IO_WRITE | IO_READBACK, &high,
                        deadline);
    if (result == NX_SUCCESS &&
        ((uint32_t)low | ((uint32_t)high << 8U)) != bytes)
        result = NX_ERROR_IO;
    if (result == NX_SUCCESS)
        state->function_block_bytes[function - 1U] = bytes;
    return control_result(state, result);
}

static nx_result_t selected_limits(const void* context,
                                   nx_sdio_io_limits_t* output, uint16_t max) {
    const nx_stm32f1_sdio_block_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state->state == NX_BLOCK_UNAVAILABLE ||
        state->max_function_blocks == 0U)
        return NX_ERROR_STATE;
    if (state->request != NULL)
        return NX_ERROR_BUSY;
    if (!valid_output(state, output, sizeof(*output),
                      _Alignof(nx_sdio_io_limits_t)))
        return NX_ERROR_INVALID;
    *output =
        (nx_sdio_io_limits_t){.max_blocks = state->max_function_blocks,
                              .max_block_bytes = max,
                              .buffer_alignment = 4U,
                              .unit_bytes_multiple = unit_bytes_multiple(state),
                              .power_of_two_block_bytes = true};
    return NX_SUCCESS;
}

static void begin_drain(nx_stm32f1_sdio_block_t* state, nx_result_t result) {
    if (nx_request_state(&state->request->base) == NX_REQUEST_ACTIVE) {
        state->terminal = result;
        (void)nx_request_transition(&state->request->base, NX_REQUEST_DRAINING);
    }
}

static uint32_t payload_bytes(const nx_sdio_io_request_t* request) {
    return request->blocks * request->unit_bytes;
}

static nx_result_t submit_payload(void* context, nx_sdio_io_request_t* request,
                                  bool write, uint16_t max) {
    nx_stm32f1_sdio_block_t* state = context;
    if (!valid_output(state, request, sizeof(*request),
                      _Alignof(nx_sdio_io_request_t)))
        return NX_ERROR_INVALID;
    const nx_time_us_t deadline = request->base.deadline;
    nx_result_t result = ready(state, deadline);
    if (result != NX_SUCCESS)
        return result;
    const bool dma = read_uses_dma(state);
    if (request->write != write ||
        (dma && (write || !request->block_mode || request->blocks != 1U)))
        return NX_ERROR_UNSUPPORTED;

    const uint16_t unit_bytes = request->unit_bytes;
    if (request->function == 0U || request->function > state->functions ||
        request->blocks == 0U || request->blocks > state->max_function_blocks ||
        (!request->block_mode && request->blocks != 1U) ||
        !valid_packet_size(unit_bytes, max, unit_bytes_multiple(state)) ||
        request->address > IO_ADDRESS_MAX)
        return NX_ERROR_INVALID;
    const uint32_t bytes = payload_bytes(request);
    if ((write && bytes > max) ||
        (request->increment &&
         bytes > IO_ADDRESS_MAX + 1U - request->address) ||
        request->data_bytes < bytes ||
        !valid_output(state, request->data, bytes, 4U) ||
        nx_io_dispatch_overlap(request->data, bytes, request, sizeof(*request)))
        return NX_ERROR_INVALID;
    if ((state->enabled_functions & (1U << request->function)) == 0U ||
        (request->block_mode &&
         state->function_block_bytes[request->function - 1U] != unit_bytes))
        return NX_ERROR_STATE;
    if (!nx_stm32f1_sdio_function_idle(&state->host))
        return NX_ERROR_BUSY;
#if defined(NX_STM32F1_SDIO_FUNCTION_WRITE)
    if (write && !nx_stm32f1_sdio_function_data_idle())
        return NX_ERROR_BUSY;
#endif
    result = nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result != NX_SUCCESS)
        return result;

    state->request = request;
    state->state = NX_BLOCK_ACTIVE;
#if defined(NX_STM32F1_SDIO_FUNCTION_READ)
    state->copied = 0U;
#endif
    state->abort_pending = false;
    /* SDIO 3.00 §5.3.1: zero means 512 in byte mode and indefinite
     * transfer in block mode. The block count here is always finite. */
    const uint32_t transfer = request->block_mode
                                  ? (UINT32_C(1) << 27U) | request->blocks
                                  : bytes & UINT32_C(0x1ff);
    const uint32_t argument = ((uint32_t)request->function << 28U) |
                              (write ? UINT32_C(1) << 31U : 0U) |
                              (request->increment ? UINT32_C(1) << 26U : 0U) |
                              (request->address << 9U) | transfer;
#if defined(NX_STM32F1_SDIO_FUNCTION_WRITE)
    if (write)
        result = nx_stm32f1_sdio_function_begin_write(
            &state->host, argument, request->data, unit_bytes, bytes,
            &state->abort_pending, deadline);
#endif
#if defined(NX_STM32F1_SDIO_FUNCTION_READ)
    if (!write) {
        uint32_t* dma_buffer = NULL;
#if defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA)
        if (dma)
            dma_buffer = state->dma_sector;
#endif
        result = nx_stm32f1_sdio_function_begin_read(
            &state->host, argument, unit_bytes, bytes, dma_buffer,
            &state->abort_pending, deadline);
    }
#endif
    if (result != NX_SUCCESS)
        begin_drain(state, result);
    return NX_SUCCESS;
}

static nx_result_t cancel(void* context, nx_sdio_io_request_t* request) {
    nx_stm32f1_sdio_block_t* state = context;
    if (!nx_stm32f1_cold_context())
        return NX_ERROR_CONTEXT;
    if (state->request != request)
        return NX_ERROR_STATE;
    begin_drain(state, NX_ERROR_CANCELLED);
    return NX_SUCCESS;
}

static void settle(nx_stm32f1_sdio_block_t* state, nx_result_t result,
                   size_t bytes, bool present) {
    nx_request_t* request = &state->request->base;
    state->request = NULL;
    state->abort_pending = false;
    state->state = present ? NX_BLOCK_READY : NX_BLOCK_UNCERTAIN;
    nx_request_settle(request, result, bytes);
}

static void withdraw_payload(nx_stm32f1_sdio_block_t* state) {
#if defined(NX_STM32F1_SDIO_FUNCTION_WRITE)
    /* SDIO 3.00 §4.9.2 requires the active write block to finish before abort.
     * The initial FIFO batch holds the entire payload of a started write. */
    if (state->request->write && original_card_present(state) &&
        !nx_stm32f1_sdio_function_write_withdrawable()) {
        (void)nx_request_transition(&state->request->base,
                                    NX_REQUEST_QUARANTINED);
        return;
    }
#endif
    nx_time_us_t deadline;
    nx_result_t result = nx_deadline_finite_after(nx_time_now_us(),
                                                  IO_DRAIN_PROBE_US, &deadline);
    if (result == NX_SUCCESS)
        result = nx_stm32f1_sdio_quiesce(&state->host, deadline);
    if (result == NX_SUCCESS && original_card_present(state) &&
        state->abort_pending) {
        uint8_t abort = state->request->function;
        result = direct(state, 0U, IO_ABORT, IO_WRITE, &abort, deadline);
        if (result == NX_SUCCESS)
            state->abort_pending = false;
    }
    if (result == NX_SUCCESS && original_card_present(state))
        result = wait_ready(state, state->enabled_functions, deadline);
#if defined(NX_STM32F1_SDIO_FUNCTION_WRITE)
    if (result == NX_SUCCESS && original_card_present(state) &&
        state->request->write && !nx_stm32f1_sdio_function_data_idle())
        result = NX_ERROR_BUSY;
#endif
    if (result == NX_SUCCESS)
        settle(state, state->terminal, 0U, original_card_present(state));
    else
        (void)nx_request_transition(&state->request->base,
                                    NX_REQUEST_QUARANTINED);
}

static nx_result_t advance_payload(nx_stm32f1_sdio_block_t* state,
                                   nx_sdio_io_request_t* request) {
#if defined(NX_STM32F1_SDIO_FUNCTION_WRITE)
    if (request->write)
        return nx_stm32f1_sdio_function_write_step(&state->host,
                                                   request->base.deadline);
#endif
#if defined(NX_STM32F1_SDIO_FUNCTION_READ)
    return nx_stm32f1_sdio_function_read_step(
        &state->host, request->data, payload_bytes(request), &state->copied,
        request->base.deadline);
#else
    return NX_ERROR_STATE;
#endif
}

static void service(void* context) {
    nx_stm32f1_sdio_block_t* state = context;
    nx_sdio_io_request_t* request = state->request;
    if (!nx_stm32f1_cold_context() || request == NULL)
        return;

    const bool present = original_card_present(state);
    if (nx_request_state(&request->base) == NX_REQUEST_ACTIVE) {
        nx_result_t result;
        if (!present)
            result = NX_ERROR_IO;
        else if (nx_deadline_expired(request->base.deadline, nx_time_now_us()))
            result = NX_ERROR_TIMEOUT;
        else
            result = advance_payload(state, request);
        if (result == NX_ERROR_BUSY)
            return;
        if (result == NX_SUCCESS) {
            if (!original_card_present(state)) {
                settle(state, NX_ERROR_IO, 0U, false);
                return;
            }
#if defined(NX_STM32F1_SDIO_FUNCTION_RX_DMA)
            /* Withdrawal and presence both precede the single publication. */
            if (read_uses_dma(state))
                memcpy(request->data, state->dma_sector,
                       sizeof(state->dma_sector));
#endif
            settle(state, NX_SUCCESS, payload_bytes(request), true);
            return;
        }
        begin_drain(state, result);
    }
    withdraw_payload(state);
}

#if defined(NX_STM32F1_SDIO_FUNCTION_READ)
static nx_result_t read_block_size(void* context, uint8_t function,
                                   uint16_t bytes, nx_time_us_t deadline) {
    return set_block_size(context, function, bytes, IO_MAX_READ_BYTES,
                          deadline);
}

static nx_result_t read_limits(const void* context,
                               nx_sdio_io_limits_t* output) {
    return selected_limits(context, output, IO_MAX_READ_BYTES);
}

static nx_result_t submit_read(void* context, nx_sdio_io_request_t* request) {
    return submit_payload(context, request, false, IO_MAX_READ_BYTES);
}

const nx_sdio_io_ops_t nx_stm32f1_sdio_function_read_ops = {
    .inspect = inspect,
    .enable = enable,
    .block_size = read_block_size,
    .read_byte = read_byte,
    .write_byte = write_byte,
    .pending = pending,
    .submit = submit_read,
    .cancel = cancel,
    .service = service,
    .limits = read_limits,
    .activate = activate,
    .stop = stop};
#endif

#if defined(NX_STM32F1_SDIO_FUNCTION_WRITE)
static nx_result_t write_block_size(void* context, uint8_t function,
                                    uint16_t bytes, nx_time_us_t deadline) {
    return set_block_size(context, function, bytes,
                          NX_STM32F1_SDIO_FUNCTION_WRITE_MAX, deadline);
}

static nx_result_t write_limits(const void* context,
                                nx_sdio_io_limits_t* output) {
    return selected_limits(context, output, NX_STM32F1_SDIO_FUNCTION_WRITE_MAX);
}

static nx_result_t submit_write(void* context, nx_sdio_io_request_t* request) {
    return submit_payload(context, request, true,
                          NX_STM32F1_SDIO_FUNCTION_WRITE_MAX);
}

const nx_sdio_io_ops_t nx_stm32f1_sdio_function_write_ops = {
    .inspect = inspect,
    .enable = enable,
    .block_size = write_block_size,
    .read_byte = read_byte,
    .write_byte = write_byte,
    .pending = pending,
    .submit = submit_write,
    .cancel = cancel,
    .service = service,
    .limits = write_limits,
    .activate = activate,
    .stop = stop};
#endif
#endif
