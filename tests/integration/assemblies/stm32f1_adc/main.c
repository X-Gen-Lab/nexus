/**
 * \file            main.c
 * \brief           Exercise one reviewed F1 ADC scan via public factory
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-28
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "nexus_bindings.h"
#include "nexus_factory_strong.h"

#if defined(NX_ADC_REF_CONTINUOUS)
/** \brief Supply CPU-only consumer blocks and explicitly join DMA and loans. */
static bool consume_stream(const nx_adc_port_t* analog) {
    _Alignas(uint16_t) static uint8_t data[2][32];
    static nx_stream_slot_t slots[] = {
        {.data = data[0], .capacity = sizeof(data[0])},
        {.data = data[1], .capacity = sizeof(data[1])}};
    static nx_stream_t stream;
    nx_time_us_t deadline;
    if (nx_stream_initialize(&stream, slots, 2U) != NX_SUCCESS ||
        nx_deadline_finite_after(nx_time_now_us(), 30000U, &deadline) !=
            NX_SUCCESS ||
        nx_adc_port_stream_start(analog, &stream, 1000U) != NX_SUCCESS) {
        return false;
    }

    nx_stream_block_t block;
    bool valid = false;
    while (!nx_deadline_expired(deadline, nx_time_now_us()) &&
           nx_adc_port_stream_service(analog) == NX_SUCCESS) {
        const nx_result_t acquired = nx_stream_acquire(&stream, &block);
        if (acquired == NX_ERROR_EMPTY)
            continue;
        if (acquired == NX_SUCCESS) {
            valid = block.length == sizeof(data[0]) &&
                    (block.flags & NX_STREAM_BOUNDARY_TRIGGER) != 0U;
            valid = nx_stream_release(&stream, &block) == NX_SUCCESS && valid;
        }
        break;
    }
    nx_result_t stopped = nx_adc_port_stream_stop(analog);
    while (stopped == NX_ERROR_BUSY &&
           nx_stream_acquire(&stream, &block) == NX_SUCCESS) {
        if (nx_stream_release(&stream, &block) != NX_SUCCESS)
            return false;
        stopped = nx_adc_port_stream_stop(analog);
    }
    return stopped == NX_SUCCESS && valid;
}
#endif

/** \brief Acquire one complete scan and verify its declared format before stop.
 */
int main(void) {
    const nx_platform_start_result_t started = nx_platform_start();
    if (started.primary != NX_SUCCESS || started.cleanup != NX_SUCCESS) {
        return 1;
    }

#if defined(NX_ADC_REF_CONTINUOUS)
    const nx_adc_port_t* analog = nx_factory_adc_ref(NX_ADC_REF_CONTINUOUS);
    enum { CHANNELS = 2U, SCAN_TICKS = 109U };
#elif defined(NX_ADC_REF_PAIR)
    const nx_adc_port_t* analog = nx_factory_adc_ref(NX_ADC_REF_PAIR);
    enum { CHANNELS = 2U, SCAN_TICKS = 41U };
#elif defined(NX_ADC_REF_SCAN)
    const nx_adc_port_t* analog = nx_factory_adc_ref(NX_ADC_REF_SCAN);
    enum { CHANNELS = 2U, SCAN_TICKS = 109U };
#elif defined(NX_ADC_REF_INJECTED)
    const nx_adc_port_t* analog = nx_factory_adc_ref(NX_ADC_REF_INJECTED);
    enum { CHANNELS = 2U, SCAN_TICKS = 109U };
#elif defined(NX_ADC_REF_INTERNAL)
    const nx_adc_port_t* analog = nx_factory_adc_ref(NX_ADC_REF_INTERNAL);
    enum { CHANNELS = 2U, SCAN_TICKS = 168U };
#else
    const nx_adc_port_t* analog = nx_factory_adc_ref(NX_ADC_REF_ANALOG);
    enum { CHANNELS = 1U, SCAN_TICKS = 68U };
#endif
    nx_adc_info_t info;
    nx_adc_sequence_info_t timing;
    bool valid = nx_adc_port_info(analog, &info) == NX_SUCCESS &&
                 info.resolution_bits == 12U && info.reference_mv == 3300U &&
                 info.channel_count == CHANNELS &&
                 nx_adc_port_sequence_info(analog, &timing) == NX_SUCCESS &&
                 timing.channel_count == CHANNELS &&
                 timing.scan_ticks == SCAN_TICKS &&
                 timing.ticks_per_second == 4000000U;
#if defined(NX_ADC_REF_CONTINUOUS)
    valid = valid && consume_stream(analog);
#else
    nx_time_us_t deadline;
    uint16_t raw[CHANNELS];
    size_t count;
    valid = valid &&
            nx_deadline_finite_after(nx_time_now_us(), 1000U, &deadline) ==
                NX_SUCCESS &&
            nx_adc_port_sample(analog, raw, CHANNELS, deadline, &count) ==
                NX_SUCCESS &&
            count == CHANNELS;
    for (size_t i = 0U; valid && i < CHANNELS; ++i) {
        valid = raw[i] <= 0x0fffU;
    }
#endif
    const nx_result_t stopped = nx_platform_stop();
    return valid && stopped == NX_SUCCESS ? 0 : 2;
}
