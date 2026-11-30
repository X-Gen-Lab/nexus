/**
 * \file            main_rx.c
 * \brief           Consume the F103ZE I2S2 finite receiver through typed I/O.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-29
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

static uint16_t samples[16];
static nx_stream_slot_t slot = {.data = (uint8_t*)samples,
                                .capacity = sizeof(samples)};
static nx_stream_t stream;
static nx_frame_stream_t frames;
static nx_audio_request_t request;

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;

    const nx_audio_port_t* sound = nx_factory_audio_ref(NX_AUDIO_REF_SOUND);
    nx_audio_rate_t rate;
    nx_audio_layout_t storage;
    if (nx_audio_port_rate(sound, &rate) != NX_SUCCESS ||
        rate.numerator_hz != 25000U || rate.denominator != 3U ||
        nx_audio_port_layout(sound, &storage) != NX_SUCCESS ||
        storage.slots != 2U || storage.container_bits != 16U)
        return 2;

    const nx_frame_audio_format_t format = {
        .kind = NX_FRAME_AUDIO_I2S,
        .sample = NX_FRAME_PCM_SIGNED,
        .alignment = storage.sample_alignment,
        .frames = 8U,
        .active_slots = storage.active_slots,
        .slots = storage.slots,
        .sample_bits = storage.sample_bits,
        .slot_bits = storage.container_bits,
    };
    nx_frame_layout_t layout;
    request.rx = &frames;
    nx_time_us_t deadline;
    nx_request_initialize(&request.base);
    if (nx_stream_initialize(&stream, &slot, 1U) != NX_SUCCESS ||
        nx_frame_layout_audio(&format, &layout) != NX_SUCCESS ||
        nx_frame_stream_initialize(&frames, &stream, &layout) != NX_SUCCESS ||
        nx_deadline_finite_after(nx_time_now_us(), 10000U, &deadline) !=
            NX_SUCCESS ||
        nx_request_prepare(&request.base, deadline) != NX_SUCCESS ||
        nx_audio_port_submit(sound, &request) != NX_SUCCESS)
        return 3;

    while (nx_request_state(&request.base) != NX_REQUEST_SETTLED) {
        (void)nx_audio_port_service(sound);
        if (nx_request_state(&request.base) == NX_REQUEST_QUARANTINED)
            return 4;
    }
    nx_result_t result;
    size_t transferred;
    if (nx_request_result(&request.base, &result, &transferred) != NX_SUCCESS)
        return 5;
    if (result == NX_SUCCESS) {
        nx_frame_dma_loan_t block = {0};
        const nx_dma_drain_facts_t idle = {0U, 0U, true, true, true};
        if (transferred != sizeof(samples) ||
            nx_frame_stream_acquire(&frames, &block) != NX_SUCCESS ||
            nx_frame_dma_release(&frames, &block, &idle) != NX_SUCCESS)
            return 6;
    }
    return nx_audio_port_stop(sound) == NX_SUCCESS &&
                   nx_platform_stop() == NX_SUCCESS && result == NX_SUCCESS
               ? 0
               : 7;
}
