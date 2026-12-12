/**
 * \file tx.c
 * \brief F403 continuous stereo TX with two private DMA halves
 * \author Nexus Team
 * \version 1.0.0
 * \date 2026-12-01
 * \copyright Copyright (c) 2026 Nexus Team
 */
#include "dispatch_checks.h"
#include "hardware.h"
#define BLOCK_HALFWORDS NX_GD403_AUDIO_HALFWORDS
#define BLOCK_BYTES     (BLOCK_HALFWORDS * sizeof(uint16_t))
#define BLOCK_SLOTS     3U

static bool outside_stream(const nx_audio_blocks_request_t* request,
                           const void* data, size_t bytes) {
    const nx_stream_t* stream = request->tx;
    return !nx_io_dispatch_overlap(data, bytes, request, sizeof(*request)) &&
           !nx_io_dispatch_overlap(data, bytes, stream, sizeof(*stream)) &&
           !nx_io_dispatch_overlap(data, bytes, stream->slots,
                                   BLOCK_SLOTS * sizeof(*stream->slots));
}

/** \brief Check the exact stream storage and both FIFO heads before admit. */
static nx_result_t blocks_buffer(const nx_gd403_audio_t* state,
                                 const nx_audio_blocks_request_t* request) {
    if (!nx_gd403_audio_span(state, request, sizeof(*request),
                             _Alignof(nx_audio_blocks_request_t)) ||
        request->rx != NULL || request->block_bytes != BLOCK_BYTES ||
        !nx_gd403_audio_span(state, request->tx, sizeof(*request->tx),
                             _Alignof(nx_stream_t)))
        return NX_ERROR_INVALID;
    const nx_stream_t* stream = request->tx;
    const size_t bytes = BLOCK_SLOTS * sizeof(*stream->slots);
    if (stream->count != BLOCK_SLOTS || stream->consumer >= BLOCK_SLOTS ||
        stream->producer >= BLOCK_SLOTS || stream->outstanding > BLOCK_SLOTS ||
        !nx_gd403_audio_span(state, stream->slots, bytes,
                             _Alignof(nx_stream_slot_t)) ||
        nx_io_dispatch_overlap(stream, sizeof(*stream), request,
                               sizeof(*request)) ||
        nx_io_dispatch_overlap(stream->slots, bytes, request,
                               sizeof(*request)) ||
        nx_io_dispatch_overlap(stream->slots, bytes, stream, sizeof(*stream)))
        return NX_ERROR_INVALID;
    if (stream->stopping)
        return NX_ERROR_BUSY;
    const nx_gd403_audio_config_t* tx = state->config;
    for (size_t i = 0U; i < BLOCK_SLOTS; ++i) {
        const nx_stream_slot_t* slot = &stream->slots[i];
        if (slot->capacity < BLOCK_BYTES ||
            !nx_gd403_audio_span(state, slot->data, slot->capacity, 2U) ||
            !outside_stream(request, slot->data, slot->capacity) ||
            (slot->state == NX_STREAM_SLOT_READY &&
             slot->length != BLOCK_BYTES))
            return NX_ERROR_INVALID;
        if (slot->state == NX_STREAM_SLOT_BORROWED)
            return NX_ERROR_BUSY;
        const nx_result_t result =
            nx_dma_buffer_validate(tx->regions, tx->region_count, slot->data,
                                   BLOCK_BYTES, 2U, NX_DMA_TO_DEVICE);
        if (result != NX_SUCCESS)
            return result;
        for (size_t j = 0U; j < i; ++j)
            if (nx_io_dispatch_overlap(slot->data, slot->capacity,
                                       stream->slots[j].data,
                                       stream->slots[j].capacity))
                return NX_ERROR_INVALID;
    }
    const size_t next = (stream->consumer + 1U) % BLOCK_SLOTS;
    return stream->slots[stream->consumer].state == NX_STREAM_SLOT_READY &&
                   stream->slots[next].state == NX_STREAM_SLOT_READY
               ? NX_SUCCESS
               : NX_ERROR_EMPTY;
}

static void stage_block(nx_gd403_audio_t* state, size_t half) {
    const uint8_t* samples = state->held[half].data;
    volatile uint16_t* target = state->staging + half * BLOCK_HALFWORDS;
    for (size_t i = 0U; i < BLOCK_HALFWORDS; ++i) {
        const uint16_t sample =
            (uint16_t)samples[0] | (uint16_t)((uint16_t)samples[1] << 8U);
        target[i] = sample;
        samples += 2;
    }
    nx_arch_dmb();
}

static nx_result_t acquire_block(nx_gd403_audio_t* state, size_t half) {
    const nx_result_t result =
        nx_stream_acquire(state->active->tx, &state->held[half]);
    if (result != NX_SUCCESS)
        return result;
    return state->held[half].length == BLOCK_BYTES ? NX_SUCCESS
                                                   : NX_ERROR_INVALID;
}

static nx_result_t release_block(nx_gd403_audio_t* state, size_t half) {
    const nx_result_t result =
        nx_stream_release(state->active->tx, &state->held[half]);
    if (result == NX_SUCCESS)
        state->held[half] = (nx_stream_block_t){0};
    return result;
}

static void drain(nx_gd403_audio_t* s, nx_result_t result, nx_time_us_t now) {
    if (s->draining)
        return;
    s->draining = true;
    s->terminal = result;
    if (nx_deadline_finite_after(now, 1000U, &s->drain_deadline) != NX_SUCCESS)
        s->drain_deadline = 0U;
    (void)nx_request_transition(&s->active->base, NX_REQUEST_DRAINING);
    if (s->armed)
        nx_gd403_audio_withdraw();
}
static nx_result_t start_blocks(void* context,
                                nx_audio_blocks_request_t* request) {
    nx_gd403_audio_t* s = context;
    if (!nx_gd403_audio_task())
        return NX_ERROR_CONTEXT;
    if (!s->ready || !nx_gd403_audio_route(s))
        return NX_ERROR_STATE;
    if (s->active)
        return NX_ERROR_BUSY;
    nx_arch_irq_state_t guard = nx_arch_irq_save();
    nx_time_us_t now = nx_time_now_us();
    nx_result_t result = blocks_buffer(s, request);
    if ((result == NX_SUCCESS || result == NX_ERROR_EMPTY) &&
        nx_deadline_expired(request->base.deadline, now))
        result = NX_ERROR_TIMEOUT;
    if (result == NX_SUCCESS && !nx_gd403_audio_idle(s))
        result = NX_ERROR_BUSY;
    if (result == NX_SUCCESS)
        result = nx_request_admit(&request->base, NX_REQUEST_ACTIVE);
    if (result == NX_SUCCESS) {
        s->active = request;
        s->transferred = 0;
        s->draining = false;
        s->next_event = NX_AUDIO_HT;
        nx_result_t started = acquire_block(s, 0U);
        if (started == NX_SUCCESS)
            started = acquire_block(s, 1U);
        if (started == NX_SUCCESS) {
            stage_block(s, 0);
            stage_block(s, 1);
            now = nx_time_now_us();
            s->observed_at = now;
            s->boundary_at = now;
            if (nx_deadline_expired(request->base.deadline, now))
                started = NX_ERROR_TIMEOUT;
            else if (!nx_gd403_audio_arm(s))
                started = NX_ERROR_IO;
        }
        if (started != NX_SUCCESS)
            drain(s, started, now);
    }
    nx_arch_irq_restore(guard);
    return result;
}
static nx_result_t health(const nx_gd403_audio_t* s, nx_time_us_t since,
                          nx_time_us_t now) {
    if (!nx_gd403_audio_running(s) || (nx_gd403_audio_events() & NX_AUDIO_ERR))
        return NX_ERROR_IO;
    if (nx_deadline_expired(s->active->base.deadline, now))
        return NX_ERROR_TIMEOUT;
    return now >= since && now - since <= s->config->max_service_gap_us
               ? NX_SUCCESS
               : NX_ERROR_OVERFLOW;
}
static nx_result_t phase(uint32_t event) {
    const uint32_t remaining = DMA_CHCNT(DMA0, DMA_CH4);
    const uint32_t flags = nx_gd403_audio_events();
    if (flags & NX_AUDIO_ERR)
        return NX_ERROR_IO;
    const bool opposite =
        event == NX_AUDIO_HT
            ? remaining > 0 && remaining <= BLOCK_HALFWORDS
            : remaining > BLOCK_HALFWORDS && remaining <= 2U * BLOCK_HALFWORDS;
    return flags == event && opposite ? NX_SUCCESS : NX_ERROR_OVERFLOW;
}
static nx_result_t refill(nx_gd403_audio_t* s, uint32_t event,
                          nx_time_us_t now) {
    nx_result_t result = phase(event);
    if (result != NX_SUCCESS)
        return result;
    if (s->transferred > SIZE_MAX - BLOCK_BYTES)
        return NX_ERROR_OVERFLOW;
    size_t half = event == NX_AUDIO_HT ? 0U : 1U;
    result = release_block(s, half);
    if (result != NX_SUCCESS)
        return result;
    s->transferred += BLOCK_BYTES;
    result = acquire_block(s, half);
    if (result != NX_SUCCESS)
        return result == NX_ERROR_EMPTY ? NX_ERROR_OVERFLOW : result;
    result = phase(event);
    if (result != NX_SUCCESS)
        return result;
    stage_block(s, half);
    result = health(s, now, nx_time_now_us());
    if (result == NX_SUCCESS)
        result = phase(event);
    if (result != NX_SUCCESS)
        return result;
    nx_gd403_audio_ack(event);
    const uint32_t other = nx_gd403_audio_events();
    if (other)
        return other & NX_AUDIO_ERR ? NX_ERROR_IO : NX_ERROR_OVERFLOW;
    s->next_event = event == NX_AUDIO_HT ? NX_AUDIO_TC : NX_AUDIO_HT;
    s->boundary_at = now;
    return NX_SUCCESS;
}
static void observe(nx_gd403_audio_t* s, nx_time_us_t now) {
    if (s->draining)
        return;
    nx_result_t result = health(s, s->observed_at, now);
    if (result == NX_SUCCESS) {
        uint32_t event = nx_gd403_audio_events();
        if (event & NX_AUDIO_ERR)
            result = NX_ERROR_IO;
        else if (event)
            result = (event == s->next_event && now > s->boundary_at)
                         ? refill(s, event, now)
                         : NX_ERROR_OVERFLOW;
    }
    if (result != NX_SUCCESS)
        drain(s, result, now);
    else
        s->observed_at = now;
}
void nx_gd403_audio_irq(nx_gd403_audio_t* s) {
    if (!s || !s->active)
        return;
    nx_arch_irq_state_t g = nx_arch_irq_save();
    observe(s, nx_time_now_us());
    nx_arch_irq_restore(g);
}
static nx_result_t finish(nx_gd403_audio_t* s) {
    if (!nx_gd403_audio_retire(s))
        return NX_ERROR_BUSY;
    for (size_t h = 0; h < 2; ++h)
        if (s->held[h].data && release_block(s, h) != NX_SUCCESS)
            return NX_ERROR_BUSY;
    nx_audio_blocks_request_t* r = s->active;
    s->active = NULL;
    s->draining = false;
    nx_request_settle(&r->base, s->terminal, s->transferred);
    return s->terminal;
}
static nx_result_t service(void* context) {
    nx_gd403_audio_t* s = context;
    if (!nx_gd403_audio_task())
        return NX_ERROR_CONTEXT;
    if (!s->ready)
        return NX_ERROR_STATE;
    if (!s->active)
        return NX_SUCCESS;
    nx_arch_irq_state_t g = nx_arch_irq_save();
    nx_time_us_t now = nx_time_now_us();
    observe(s, now);
    nx_result_t r = s->draining ? finish(s) : NX_ERROR_BUSY;
    if (s->active && s->draining &&
        nx_deadline_expired(s->drain_deadline, now) &&
        nx_request_state(&s->active->base) != NX_REQUEST_QUARANTINED)
        (void)nx_request_transition(&s->active->base, NX_REQUEST_QUARANTINED);
    nx_arch_irq_restore(g);
    return r;
}
static nx_result_t stop(void* context) {
    nx_gd403_audio_t* s = context;
    if (!nx_gd403_audio_task())
        return NX_ERROR_CONTEXT;
    if (!s->ready)
        return NX_ERROR_STATE;
    if (!s->active)
        return NX_SUCCESS;
    nx_arch_irq_state_t g = nx_arch_irq_save();
    if (!s->draining) {
        nx_time_us_t now = nx_time_now_us();
        nx_result_t r = health(s, s->observed_at, now);
        drain(s, r == NX_SUCCESS ? NX_ERROR_CANCELLED : r, now);
    }
    nx_arch_irq_restore(g);
    (void)service(s);
    return s->active ? NX_ERROR_BUSY : NX_SUCCESS;
}
static bool output_allowed(const nx_gd403_audio_t* s, const void* output,
                           size_t bytes, size_t alignment) {
    if (!nx_gd403_audio_span(s, output, bytes, alignment))
        return false;
    if (!s->active)
        return true;
    if (!outside_stream(s->active, output, bytes))
        return false;
    for (size_t i = 0; i < BLOCK_SLOTS; ++i) {
        const nx_stream_slot_t* slot = &s->active->tx->slots[i];
        if (nx_io_dispatch_overlap(output, bytes, slot->data, slot->capacity))
            return false;
    }
    return true;
}
static nx_result_t rate(void* context, nx_audio_rate_t* output) {
    nx_gd403_audio_t* s = context;
    if (!nx_gd403_audio_task())
        return NX_ERROR_CONTEXT;
    if (!s->ready || !nx_gd403_audio_route(s))
        return NX_ERROR_STATE;
    if (!output_allowed(s, output, sizeof(*output), _Alignof(nx_audio_rate_t)))
        return NX_ERROR_INVALID;
    *output = s->config->rate;
    return NX_SUCCESS;
}
static nx_result_t layout(void* context, nx_audio_layout_t* output) {
    nx_gd403_audio_t* s = context;
    if (!nx_gd403_audio_task())
        return NX_ERROR_CONTEXT;
    if (!s->ready)
        return NX_ERROR_STATE;
    if (!output_allowed(s, output, sizeof(*output),
                        _Alignof(nx_audio_layout_t)))
        return NX_ERROR_INVALID;
    *output = (nx_audio_layout_t){
        NX_AUDIO_STORAGE_LITTLE_ENDIAN, NX_FRAME_SAMPLE_LSB, 3U, 16U, 16U, 2U};
    return NX_SUCCESS;
}
nx_result_t nx_gd403_audio_close(nx_gd403_audio_t* s) {
    if (!s)
        return NX_ERROR_INVALID;
    if (!nx_gd403_audio_task())
        return NX_ERROR_CONTEXT;
    if (!s->config)
        return NX_SUCCESS;
    if (s->active) {
        nx_result_t r = stop(s);
        if (r != NX_SUCCESS)
            return r;
    }
    return nx_gd403_audio_release(s);
}
const nx_audio_ops_t nx_gd403_audio_ops = {.start_blocks = start_blocks,
                                           .service = service,
                                           .stop = stop,
                                           .rate = rate,
                                           .layout = layout};
