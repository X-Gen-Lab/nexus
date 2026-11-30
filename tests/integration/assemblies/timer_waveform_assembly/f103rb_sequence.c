/**
 * \file            f103rb_sequence.c
 * \brief           Typed F103RB client for finite two-row TIM1 update DMA.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus/io/timer_sequence.h"
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static uint16_t rows[2][6];
static nx_stream_slot_t slot;
static nx_stream_t stream;
static nx_frame_stream_t frames;
static nx_frame_dma_loan_t loan;
static nx_timer_sequence_request_t request;

static nx_result_t prepare(const nx_timer_sequence_port_t* plan) {
    slot.data = (uint8_t*)rows;
    slot.capacity = sizeof(rows);
    nx_result_t result = nx_stream_initialize(&stream, &slot, 1U);
    const nx_frame_plane_t plane = {0U, sizeof(rows[0]), sizeof(rows[0]), 2U};
    nx_frame_layout_t layout;
    if (result == NX_SUCCESS)
        result = nx_frame_layout_planar(&plane, 1U, &layout);
    if (result == NX_SUCCESS)
        result = nx_frame_stream_initialize(&frames, &stream, &layout);
    nx_stream_fill_t fill;
    if (result == NX_SUCCESS)
        result = nx_stream_reserve(&stream, &fill);
    const uint32_t first[] = {250U}, second[] = {500U};
    const nx_timer_sequence_step_t steps[] = {{1000U, first, 1U},
                                              {1200U, second, 1U}};
    size_t bytes = 0U;
    if (result == NX_SUCCESS)
        result = nx_timer_sequence_port_encode(plan, steps, 2U, fill.data,
                                               fill.capacity, &bytes);
    if (result != NX_SUCCESS || bytes != sizeof(rows))
        return result == NX_SUCCESS ? NX_ERROR_IO : result;
    result = nx_frame_stream_publish(&frames, &fill, 0U);
    if (result == NX_SUCCESS)
        result = nx_frame_stream_acquire(&frames, &loan);
    if (result != NX_SUCCESS)
        return result;
    request.source = &loan;
    nx_request_initialize(&request.base);
    nx_time_us_t deadline;
    result = nx_deadline_finite_after(nx_time_now_us(), 100000U, &deadline);
    return result == NX_SUCCESS ? nx_request_prepare(&request.base, deadline)
                                : result;
}

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_timer_sequence_port_t* plan =
        nx_factory_timer_sequence_ref(NX_TIMER_SEQUENCE_REF_DRIVE);
    nx_timer_sequence_state_t state;
    nx_result_t result = nx_timer_sequence_port_state(plan, &state);
    if (result == NX_SUCCESS &&
        (state.layout != NX_TIMER_SEQUENCE_ARR_RCR_CCR1_CCR4 ||
         state.native_bits != 16U || state.channel_mask != 1U ||
         state.items_per_frame != 6U))
        result = NX_ERROR_STATE;
    if (result == NX_SUCCESS)
        result = prepare(plan);
    if (result == NX_SUCCESS)
        result = nx_timer_sequence_port_submit(plan, &request);
    if (result != NX_SUCCESS)
        return nx_platform_stop() == NX_SUCCESS ? 2 : 3;
    nx_request_state_t phase;
    do {
        (void)nx_timer_sequence_port_service(plan);
        phase = nx_request_state(&request.base);
    } while (phase != NX_REQUEST_SETTLED && phase != NX_REQUEST_QUARANTINED);
    size_t bytes = 0U;
    const nx_result_t readback =
        nx_request_result(&request.base, &result, &bytes);
    if (nx_platform_stop() != NX_SUCCESS)
        return 3;
    return readback == NX_SUCCESS && result == NX_SUCCESS &&
                   bytes == sizeof(rows)
               ? 0
               : 2;
}
