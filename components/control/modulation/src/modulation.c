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
#include <string.h>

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

/* Reserve 32 epsilon^2 for low-part operations on the projections and
 * products. In pulse units allow another eight epsilon for the division
 * and bias of the short residual. Neither guard changes the threshold. */
#define NX_MODULATION_GAP_GUARD    (32.0F * FLT_EPSILON * FLT_EPSILON)
#define NX_MODULATION_SIGN_UNKNOWN 2

/* Read the binary32 sign, biased exponent and trailing significand using
 * the same byte order as uint32_t. A subnormal has no implicit bit. */
_Static_assert(sizeof(float) == sizeof(uint32_t) && FLT_RADIX == 2 &&
                   FLT_MANT_DIG == 24 && FLT_MIN_EXP == -125 &&
                   FLT_MAX_EXP == 128,
               "carrier thresholds require IEEE binary32");

static int64_t scaled_mantissa(float x, int32_t k, int* exponent) {
    uint32_t word;
    memcpy(&word, &x, sizeof(word));
    int32_t m = (int32_t)(word & 0x7fffffU);
    const int field = (int)((word >> 23U) & 255U);
    if (field != 0)
        m += 1 << 23;
    *exponent = field != 0 ? field : 1;
    return (int64_t)((word >> 31U) != 0U ? -m : m) * k;
}

/* Return zero if a nonzero term cannot be aligned within 59 bits. */
static int64_t align_mantissa(int64_t term, int shift) {
    if (shift >= 59 ||
        (term < 0 ? -term : term) >= (INT64_C(1) << (59 - shift)))
        return 0;
    return term * (INT64_C(1) << shift);
}

/* Both carry numerators lie strictly between -2^62 and 2^62. */
static int64_t carry30(int64_t n) {
    return ((n + (INT64_C(1) << 62)) >> 30) - (INT64_C(1) << 32);
}

/* Resolve A*alpha + C*bus + B*beta*sqrt(3) at a rounding or clipping
 * boundary. Only opposite nonzero terms require comparing squares. */
static int projection_sign(nx_motor_ab_t v, float bus, int32_t a, int32_t b,
                           int32_t c) {
    int ea, eb, ec;
    int64_t x = scaled_mantissa(v.alpha, a, &ea);
    int64_t z = scaled_mantissa(bus, c, &ec);
    if (z != 0 && x == 0) {
        x = z;
        ea = ec;
    } else if (z != 0) {
        /* When both rational terms matter, span >= 1.5*|alpha| and
         * the threshold is in the unsaturated range or at its edge.
         * Refuse any violation of the alignment bounds before shifting. */
        if (ea > ec)
            return NX_MODULATION_SIGN_UNKNOWN;
        z = align_mantissa(z, ec - ea);
        if (z == 0)
            return NX_MODULATION_SIGN_UNKNOWN;
        x += z;
    }
    int64_t y = scaled_mantissa(v.beta, b, &eb);
    if (x == 0 || y == 0 || (x < 0) == (y < 0))
        return (x + y > 0) - (x + y < 0);
    /* The unshifted beta term has fewer than 52 bits. Even after
     * addition, |x| < 2^59 + 2^52 < sqrt(3)*2^59. A shift reaching
     * bit 59 therefore already decides which opposite sign dominates. */
    if (ea > eb)
        x = align_mantissa(x, ea - eb);
    else if (eb > ea)
        y = align_mantissa(y, eb - ea);
    if (x == 0 || y == 0)
        return (x + y) < 0 ? 1 : -1;
    /* Sign of x^2 - 3*y^2 using two base-2^30 digits per magnitude. */
    const int sign = x < 0 ? -1 : 1;
    if (x < 0)
        x = -x;
    if (y < 0)
        y = -y;
    int32_t xl = (int32_t)(x & 0x3fffffff), yl = (int32_t)(y & 0x3fffffff);
    int32_t xh = (int32_t)(x >> 30), yh = (int32_t)(y >> 30);
    int64_t carry = carry30((int64_t)xl * xl - 3 * (int64_t)yl * yl);
    carry = carry30(carry + 2 * ((int64_t)xl * xh - 3 * (int64_t)yl * yh));
    return carry + (int64_t)xh * xh - 3 * (int64_t)yh * yh < 0 ? -sign : sign;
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

    /* Twice each phase in the basis alpha, sqrt(3)*beta. */
    static const int8_t x[3] = {2, -1, -1};
    static const int8_t y[3] = {0, 1, -1};
    const int32_t dx = x[upper] - x[lower];
    const int32_t dy = y[upper] - y[lower];
    const float excess = difference(extent, period, capacity, available);
    output->limited = excess > 0.0F;
    if (fabsf(excess) <= NX_MODULATION_GAP_GUARD * capacity.value * available) {
        const int sign = projection_sign(
            requested, bus, dx * (int32_t)period_units,
            dy * (int32_t)period_units, -2 * (int32_t)(high - low));
        if (sign == NX_MODULATION_SIGN_UNKNOWN)
            return NX_ERROR_EXHAUSTED;
        output->limited = sign > 0;
    }
    const projection_t range = output->limited ? extent : capacity;
    const float units = output->limited ? available : period;
    /* The three phases sum to zero, so subtracting the midpoint of the
     * extreme pair is equivalent to adding half the median phase. */
    const unsigned mid = 3U - upper - lower;
    const projection_t median = phase[mid];
    for (size_t phase_index = 0U; phase_index < 3U; ++phase_index) {
        const projection_t delta =
            add(phase[phase_index].value, 0.5F * median.value,
                phase[phase_index].error + 0.5F * median.error);

        /* Keep the common mode integral. A large rounded quotient can
         * skip the adjacent boundary, so locate the nearest integer in
         * the residual before deciding whether to round up. */
        const float ratio = delta.value * scale / range.value;
        const bool odd = ((low + high) & 1U) != 0U;
        const int32_t whole = (int32_t)(ratio * units);
        const projection_t offset = {delta.value * scale, delta.error * scale};
        const float gap = difference(offset, units, range, (float)whole);
        const float distance = gap / range.value + (odd ? 0.0F : 0.5F);
        const int32_t nearest =
            (int32_t)(distance + (distance < 0 ? -0.5F : 0.5F));
        bool below = distance < (float)nearest;
        if (fabsf(distance - (float)nearest) <=
            NX_MODULATION_GAP_GUARD * units + 8 * FLT_EPSILON) {
            /* t is twice the signed threshold, including its half bit.
             * In saturation the denominator uses the extreme pair. */
            const int32_t u = (int32_t)units;
            const int32_t t = 2 * (whole + nearest) - (odd ? 0 : 1);
            const int32_t cut = output->limited ? t : 0;
            const int sign = projection_sign(
                requested, bus, (2 * x[phase_index] + x[mid]) * u - dx * cut,
                (2 * y[phase_index] + y[mid]) * u - dy * cut,
                output->limited ? 0 : -2 * t);
            if (sign == NX_MODULATION_SIGN_UNKNOWN)
                return NX_ERROR_EXHAUSTED;
            below = sign < 0;
        }
        const int32_t width = (int32_t)((low + high) / 2U) + whole +
                              (odd ? 1 : 0) + nearest - (below ? 1 : 0);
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
