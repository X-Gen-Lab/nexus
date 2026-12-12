/**
 * \file            main.c
 * \brief           Feed F403 I2S1 continuous stereo blocks through the public
 * port. \author          Nexus Team \version         1.0.0 \date 2026-12-01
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

static nx_result_t publish(void) {
    nx_stream_fill_t fill;
    const nx_result_t reserved = nx_stream_reserve(&stream, &fill);
    if (reserved != NX_SUCCESS)
        return reserved;
    for (size_t i = 0U; i < BLOCK_BYTES; ++i)
        fill.data[i] = (uint8_t)i;
    return nx_stream_publish(&stream, &fill, BLOCK_BYTES, 0U);
}

int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS)
        return 1;
#ifdef NX_ADC_REF_SENSOR
    nx_adc_info_t adc;
    if (nx_adc_port_info(nx_factory_adc_ref(NX_ADC_REF_SENSOR), &adc) !=
        NX_SUCCESS)
        return 10;
#endif
#if defined(NX_I2C_REF_BUS) && defined(NX_I2C_DEVICE_REF_EEPROM)
    if (!nx_i2c_endpoint_on_port(
            nx_factory_i2c_device_ref(NX_I2C_DEVICE_REF_EEPROM),
            nx_factory_i2c_ref(NX_I2C_REF_BUS)))
        return 11;
#endif
    const nx_audio_port_t* sound = nx_factory_audio_ref(NX_AUDIO_REF_SOUND);
    nx_audio_rate_t rate;
    nx_audio_layout_t layout;
    if (nx_audio_port_rate(sound, &rate) != NX_SUCCESS ||
        rate.numerator_hz != 15625U || rate.denominator != 1U ||
        nx_audio_port_layout(sound, &layout) != NX_SUCCESS ||
        layout.slots != 2U || layout.container_bits != 16U)
        return 2;
    for (size_t i = 0U; i < BLOCKS; ++i)
        slots[i] = (nx_stream_slot_t){.data = (uint8_t*)samples[i],
                                      .capacity = BLOCK_BYTES};
    if (nx_stream_initialize(&stream, slots, BLOCKS) != NX_SUCCESS)
        return 3;
    for (size_t i = 0U; i < BLOCKS; ++i)
        if (publish() != NX_SUCCESS)
            return 4;

    session.tx = &stream;
    session.block_bytes = BLOCK_BYTES;
    nx_request_initialize(&session.base);
    nx_time_us_t deadline;
    if (nx_deadline_finite_after(nx_time_now_us(), 10000U, &deadline) !=
            NX_SUCCESS ||
        nx_request_prepare(&session.base, deadline) != NX_SUCCESS ||
        nx_audio_port_start_blocks(sound, &session) != NX_SUCCESS)
        return 5;

    unsigned recycled = 0U;
    while (recycled < 2U &&
           nx_request_state(&session.base) == NX_REQUEST_ACTIVE) {
        (void)nx_audio_port_service(sound);
        if (nx_stream_can_reserve(&stream)) {
            if (publish() != NX_SUCCESS)
                return 6;
            ++recycled;
        }
    }
    nx_result_t stop;
    do {
        stop = nx_audio_port_stop(sound);
    } while (stop == NX_ERROR_BUSY &&
             !nx_deadline_expired(deadline, nx_time_now_us()));
    if (stop != NX_SUCCESS ||
        nx_request_state(&session.base) != NX_REQUEST_SETTLED)
        return 7;

    nx_result_t result;
    size_t transferred;
    if (nx_request_result(&session.base, &result, &transferred) != NX_SUCCESS)
        return 8;
    return nx_platform_stop() == NX_SUCCESS && recycled == 2U &&
                   result == NX_ERROR_CANCELLED &&
                   transferred >= 2U * BLOCK_BYTES
               ? 0
               : 9;
}
