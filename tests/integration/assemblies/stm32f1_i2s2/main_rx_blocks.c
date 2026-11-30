/**
 * \file            main_rx_blocks.c
 * \brief           Consume F103ZE staged I2S2 receive blocks through typed I/O.
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-30
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

#define BLOCK_BYTES 64U
#define BLOCKS      3U

static uint16_t samples[BLOCKS][BLOCK_BYTES / sizeof(uint16_t)];
static nx_stream_slot_t slots[BLOCKS];
static nx_stream_t stream;
static nx_audio_blocks_request_t session;

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
    const nx_audio_port_t* sound = nx_factory_audio_ref(NX_AUDIO_REF_SOUND);
    nx_audio_rate_t rate;
    nx_audio_layout_t layout;
    if (nx_audio_port_rate(sound, &rate) != NX_SUCCESS ||
        rate.numerator_hz != 15625U || rate.denominator != 2U ||
        nx_audio_port_layout(sound, &layout) != NX_SUCCESS ||
        layout.slots != 2U || layout.container_bits != 16U)
        return 2;

    for (size_t i = 0U; i < BLOCKS; ++i)
        slots[i] = (nx_stream_slot_t){.data = (uint8_t*)samples[i],
                                      .capacity = BLOCK_BYTES};
    session.rx = &stream;
    session.block_bytes = BLOCK_BYTES;
    nx_request_initialize(&session.base);
    nx_time_us_t deadline;
    if (nx_stream_initialize(&stream, slots, BLOCKS) != NX_SUCCESS ||
        nx_deadline_finite_after(nx_time_now_us(), 10000U, &deadline) !=
            NX_SUCCESS ||
        nx_request_prepare(&session.base, deadline) != NX_SUCCESS ||
        nx_audio_port_start_blocks(sound, &session) != NX_SUCCESS)
        return 3;

    nx_stream_block_t block;
    bool received = false;
    for (;;) {
        (void)nx_audio_port_service(sound);
        if (nx_stream_acquire(&stream, &block) == NX_SUCCESS) {
            received = block.length == BLOCK_BYTES;
            if (nx_stream_release(&stream, &block) != NX_SUCCESS)
                return 4;
            break;
        }
        if (nx_request_state(&session.base) != NX_REQUEST_ACTIVE)
            break;
    }
    if (nx_audio_port_stop(sound) != NX_SUCCESS ||
        nx_request_state(&session.base) != NX_REQUEST_SETTLED)
        return 5;
    while (nx_stream_acquire(&stream, &block) == NX_SUCCESS)
        if (nx_stream_release(&stream, &block) != NX_SUCCESS)
            return 6;

    nx_result_t result;
    size_t transferred;
    if (nx_request_result(&session.base, &result, &transferred) != NX_SUCCESS)
        return 7;
    return nx_platform_stop() == NX_SUCCESS && received &&
                   result == NX_ERROR_CANCELLED && transferred >= BLOCK_BYTES
               ? 0
               : 8;
}
