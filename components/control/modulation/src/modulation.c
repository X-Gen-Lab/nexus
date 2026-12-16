/**
 * \file            modulation.c
 * \brief           Coherent integer-carrier modulation implementation
 * \author          Nexus Team
 * \version         1.0.0
 * \date            2026-11-24
 * \copyright       Copyright (c) 2026 Nexus Team
 */
#include "../../residual_private.h"
#include "../../storage_private.h"
#include "modulation_private.h"
#include <float.h>
#include <math.h>

#define NX_MODULATION_INV_SQRT3  0.57735026918962576451F
#define NX_MODULATION_SQRT3_HALF 0.86602540378443864676F

typedef struct {
    uint32_t tick;
    uint8_t mask;
} edge_t;

static unsigned bits(uint8_t mask) {
    return (unsigned)(mask & 1U) + (unsigned)((mask >> 1U) & 1U) +
           (unsigned)((mask >> 2U) & 1U);
}

nx_result_t nx_modulation_check(const nx_modulation_config_t* config) {
    if (!nx_control_span(config, sizeof(*config),
                         _Alignof(nx_modulation_config_t)) ||
        (uint32_t)config->alignment > (uint32_t)NX_MODULATION_CENTER_ALIGNED ||
        config->period_ticks < 8U || config->period_ticks > (1U << 24U) ||
        config->minimum_duty_ticks == 0U ||
        config->minimum_duty_ticks >= config->maximum_duty_ticks ||
        config->maximum_duty_ticks >= config->period_ticks ||
        config->aperture_ticks == 0U ||
        config->conversion_ticks < config->aperture_ticks ||
        config->compute_ticks == 0U ||
        config->commit_before_ticks > config->period_ticks ||
        (uint64_t)config->deadtime_ticks + config->settling_ticks +
                config->aperture_ticks >=
            config->period_ticks ||
        (uint64_t)config->conversion_ticks + config->irq_ticks +
                config->compute_ticks >=
            config->commit_before_ticks ||
        (uint64_t)config->conversion_ticks + config->irq_ticks +
                config->rearm_ticks >=
            config->period_ticks)
        return NX_ERROR_INVALID;
    uint32_t capture_end = config->capture_end_ticks != 0U
                               ? config->capture_end_ticks
                               : config->period_ticks;
    if (capture_end > config->period_ticks ||
        config->capture_begin_ticks >= capture_end ||
        (uint64_t)config->capture_begin_ticks + config->conversion_ticks +
                config->irq_ticks + config->rearm_ticks >
            capture_end)
        return NX_ERROR_INVALID;
    if (config->alignment == NX_MODULATION_CENTER_ALIGNED &&
        ((config->period_ticks | config->minimum_duty_ticks |
          config->maximum_duty_ticks) &
         1U) != 0U)
        return NX_ERROR_INVALID;
    switch (config->topology) {
        case NX_MODULATION_THREE_SHUNT:
            if (config->sensor_mask != 7U ||
                (config->samples_per_trigger != 2U &&
                 config->samples_per_trigger != 3U) ||
                config->single_shunt_shift_ticks != 0U)
                return NX_ERROR_INVALID;
            break;
        case NX_MODULATION_TWO_SHUNT:
            if (config->sensor_mask > 7U || bits(config->sensor_mask) != 2U ||
                config->samples_per_trigger != 2U ||
                config->single_shunt_shift_ticks != 0U)
                return NX_ERROR_INVALID;
            break;
        case NX_MODULATION_SINGLE_SHUNT:
            if (config->sensor_mask != 0U ||
                config->samples_per_trigger != 1U ||
                config->single_shunt_shift_ticks > config->period_ticks / 4U)
                return NX_ERROR_INVALID;
            break;
        default:
            return NX_ERROR_INVALID;
    }
    return NX_SUCCESS;
}

/* A one-bit rounding error at a centered threshold changes the full width
 * by two ticks. Keep each projection's low part through the last division. */
typedef struct {
    float value;
    float error;
} projection_t;

static projection_t add(float a, float b, float error) {
    const float sum = a + b;
    if (!isfinite(sum))
        return (projection_t){sum, 0.0F};
    return (projection_t){sum, nx_control_residual(a, b, sum) + error};
}

/* Evaluate a*x - b*y before dividing. An exact tie must stay zero even
 * when the voltage ratio has no finite binary representation. */
static float difference(projection_t a, float x, projection_t b, float y) {
    const float pivot = b.value * y;
    const float gap = fmaf(a.value, x, -pivot) - fmaf(b.value, y, -pivot);
    return gap + fmaf(-b.error, y, a.error * x);
}

static int32_t pulse_units(uint32_t twice_origin, projection_t delta,
                           projection_t range, float units) {
    const float ratio = delta.value / range.value;
    /* Keep the integer common mode separate. Rounding around the nearest
     * half-unit avoids losing the residual at a large absolute width. */
    const bool odd = (twice_origin & 1U) != 0U;
    const float half = ratio < 0.0F ? -0.5F : 0.5F;
    const int32_t whole = (int32_t)(ratio * units + (odd ? half : 0.0F));
    const float threshold = (float)whole + (odd ? 0.0F : half);
    const float distance =
        difference(delta, units, range, threshold) / range.value;
    return (int32_t)(twice_origin / 2U) + whole +
           (odd || ratio >= 0.0F ? 1 : 0) + (int32_t)floorf(distance);
}

static nx_result_t pulses(const nx_modulation_config_t* config,
                          nx_motor_ab_t requested, float bus,
                          nx_modulation_output_t* output) {
    const uint32_t quantum =
        config->alignment == NX_MODULATION_CENTER_ALIGNED ? 2U : 1U;
    const uint32_t low = config->minimum_duty_ticks / quantum;
    const uint32_t high = config->maximum_duty_ticks / quantum;
    /* The center-aligned contract requires even carrier and duty ticks. */
    const uint32_t period_units = config->period_ticks / quantum;
    const float period = (float)period_units;
    const float available = (float)(high - low);
    if (bus < FLT_MIN && (available / period) * bus == 0.0F)
        return NX_ERROR_EXHAUSTED;
    /* Bring tiny inputs into the normal range before projecting them. */
    const float physical_bus = bus;
    if (bus < 0x1p-64F && fabsf(requested.alpha) < 0x1p-64F &&
        fabsf(requested.beta) < 0x1p-64F) {
        bus *= 0x1p96F;
        requested.alpha *= 0x1p96F;
        requested.beta *= 0x1p96F;
    }
    const float h = NX_MODULATION_SQRT3_HALF * requested.beta;
    /* Second term of sqrt(3)/2 after subtracting its float32 value. */
    const float h_error = fmaf(NX_MODULATION_SQRT3_HALF, requested.beta, -h) +
                          1.55436245e-8F * requested.beta;
    const float base = -0.5F * requested.alpha;
    const projection_t phase[3] = {{requested.alpha, 0.0F},
                                   add(base, h, h_error),
                                   add(base, -h, -h_error)};
    const unsigned positive = requested.beta < 0.0F ? 2U : 1U;
    const unsigned negative = 3U - positive;
    const unsigned upper =
        requested.alpha - phase[positive].value > phase[positive].error
            ? 0U
            : positive;
    const unsigned lower =
        upper != 0U &&
                requested.alpha - phase[negative].value < phase[negative].error
            ? 0U
            : negative;
    const projection_t span = add(phase[upper].value, -phase[lower].value,
                                  phase[upper].error - phase[lower].error);
    if (!isfinite(span.value))
        return NX_ERROR_EXHAUSTED;
    /* Leave room for products with the largest legal tick count. */
    const float maximum = FLT_MAX * 0x1p-24F;
    const float scale = bus > maximum || span.value > maximum ? 0x1p-24F : 1.0F;
    const projection_t capacity = {bus * scale, 0.0F};
    const projection_t extent = {span.value * scale, span.error * scale};
    output->limited = difference(extent, period, capacity, available) > 0.0F;
    const projection_t range = output->limited ? extent : capacity;
    const float units = output->limited ? available : period;
    /* The three phases sum to zero, so subtracting the midpoint of the
     * extreme pair is equivalent to adding half the median phase. */
    const projection_t median = phase[3U - upper - lower];
    for (size_t phase_index = 0U; phase_index < 3U; ++phase_index) {
        projection_t delta =
            add(phase[phase_index].value, 0.5F * median.value,
                phase[phase_index].error + 0.5F * median.error);
        delta.value *= scale;
        delta.error *= scale;
        const int32_t width = pulse_units(low + high, delta, range, units);
        const uint32_t count =
            quantum * (width < (int32_t)low    ? low
                       : width > (int32_t)high ? high
                                               : (uint32_t)width);
        output->duty_ticks[phase_index] = count;
        output->start_ticks[phase_index] =
            config->alignment == NX_MODULATION_CENTER_ALIGNED
                ? config->period_ticks - count / 2U
                : 0U;
    }
    /* Subtract the common mode exactly before normalizing the pulse widths.
     * With P <= 2^24 the signed numerators fit and |Vab| components < bus. */
    const int32_t a = (int32_t)output->duty_ticks[0];
    const int32_t b = (int32_t)output->duty_ticks[1];
    const int32_t c = (int32_t)output->duty_ticks[2];
    const float ticks = (float)config->period_ticks;
    output->voltage.alpha =
        physical_bus * ((float)(2 * a - b - c) / ticks / 3.0F);
    output->voltage.beta =
        physical_bus * ((float)(b - c) / ticks * NX_MODULATION_INV_SQRT3);
    return NX_SUCCESS;
}

size_t nx_modulation_windows(const nx_modulation_config_t* config,
                             const nx_modulation_output_t* plan,
                             nx_modulation_window_t out[7]) {
    edge_t edges[6];
    size_t count = 0U;
    uint8_t vector = 0U;
    for (size_t phase = 0U; phase < 3U; ++phase) {
        uint32_t start = plan->start_ticks[phase];
        uint32_t end = (start + plan->duty_ticks[phase]) % config->period_ticks;
        uint8_t bit = (uint8_t)(1U << (2U - phase));
        if ((config->period_ticks - start) % config->period_ticks <
            plan->duty_ticks[phase])
            vector |= bit;
        if (start != 0U)
            edges[count++] = (edge_t){start, bit};
        if (end != 0U)
            edges[count++] = (edge_t){end, bit};
    }
    for (size_t i = 1U; i < count; ++i) {
        edge_t edge = edges[i];
        size_t at = i;
        while (at > 0U && edges[at - 1U].tick > edge.tick) {
            edges[at] = edges[at - 1U];
            --at;
        }
        edges[at] = edge;
    }
    size_t written = 0U;
    size_t at = 0U;
    uint32_t began = 0U;
    while (at < count) {
        uint32_t tick = edges[at].tick;
        if (tick > began)
            out[written++] = (nx_modulation_window_t){began, tick, vector};
        do {
            vector ^= edges[at].mask;
            ++at;
        } while (at < count && edges[at].tick == tick);
        began = tick;
    }
    if (began < config->period_ticks)
        out[written++] =
            (nx_modulation_window_t){began, config->period_ticks, vector};
    return written;
}

bool nx_modulation_aperture(const nx_modulation_config_t* config,
                            const nx_modulation_window_t* window,
                            uint32_t not_before, bool midpoint,
                            nx_modulation_sample_t* out) {
    uint64_t begin = (uint64_t)window->begin + config->deadtime_ticks +
                     config->settling_ticks;
    begin = begin > config->capture_begin_ticks ? begin
                                                : config->capture_begin_ticks;
    const uint32_t capture_end = config->capture_end_ticks != 0U
                                     ? config->capture_end_ticks
                                     : config->period_ticks;
    const uint32_t window_end =
        window->end < capture_end ? window->end : capture_end;
    const uint64_t tail = (uint64_t)config->conversion_ticks +
                          config->irq_ticks + config->compute_ticks;
    if (begin + config->aperture_ticks > window_end ||
        tail >= config->commit_before_ticks)
        return false;
    uint32_t last = window_end - config->aperture_ticks;
    uint32_t resource_last = capture_end - config->conversion_ticks -
                             config->irq_ticks - config->rearm_ticks;
    last = last < resource_last ? last : resource_last;
    uint32_t deadline_last = config->commit_before_ticks - (uint32_t)tail - 1U;
    last = last < deadline_last ? last : deadline_last;
    uint32_t first = (uint32_t)begin;
    first = first > not_before ? first : not_before;
    if (first > last)
        return false;
    uint32_t tick = midpoint ? first + (last - first) / 2U : first;
    *out = (nx_modulation_sample_t){tick, (uint32_t)begin, window_end, 0U,
                                    window->vector};
    return true;
}

nx_result_t nx_modulation_begin(const nx_modulation_config_t* config,
                                bool dc_link, nx_motor_ab_t requested_voltage,
                                float bus_voltage_v,
                                const nx_modulation_output_t* destination,
                                nx_modulation_output_t* next) {
    if (nx_modulation_check(config) != NX_SUCCESS ||
        (config->topology == NX_MODULATION_SINGLE_SHUNT) != dc_link ||
        !nx_control_span(destination, sizeof(*destination),
                         _Alignof(nx_modulation_output_t)) ||
        nx_control_overlap(destination, sizeof(*destination), config,
                           sizeof(*config)) ||
        !isfinite(requested_voltage.alpha) ||
        !isfinite(requested_voltage.beta) || !isfinite(bus_voltage_v) ||
        bus_voltage_v <= 0.0F)
        return NX_ERROR_INVALID;
    *next = (nx_modulation_output_t){0};
    return pulses(config, requested_voltage, bus_voltage_v, next);
}
