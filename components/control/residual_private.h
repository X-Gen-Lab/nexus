/**
 * \file            residual_private.h
 * \brief           Exact addition residual for the numerical control kernels
 * \author          Nexus Team
 */
#ifndef NEXUS_CONTROL_RESIDUAL_PRIVATE_H
#define NEXUS_CONTROL_RESIDUAL_PRIVATE_H

#include <math.h>
#include <stdbool.h>

/**
 * \brief Recover the rounding residual of a binary32 addition (FastTwoSum).
 * \param[in] a: Finite first operand.
 * \param[in] b: Finite second operand.
 * \param[in] sum: Finite rounded result of a + b.
 * \return Signed difference between the exact sum and the rounded result.
 * \note Requires round-to-nearest, gradual underflow and no reassociation.
 */
static inline float nx_control_residual(float a, float b, float sum) {
    /* Subtract the larger magnitude first. Subtracting the smaller one
     * can overflow near FLT_MAX even when the rounded sum is finite. */
    return fabsf(a) >= fabsf(b) ? b - (sum - a) : a - (sum - b);
}

/**
 * \brief Check the exact sum of three binary32 readings against a limit.
 * \param[in] phase: Three finite phase readings, checked by the caller.
 * \param[in] limit: Finite nonnegative tolerance, checked by the caller.
 * \return True if the absolute sum is at most the tolerance.
 * \note Requires the same arithmetic as nx_control_residual.
 */
static inline bool nx_control_sum_within(const float phase[3], float limit) {
    /* Pair opposite signs when possible to avoid intermediate overflow.
     * Compare a+b to both bounds of [-limit-c, limit-c]. Only equal rounded
     * values need the residuals, including both bounds when limit is zero. */
    const float a = phase[0];
    const bool swap = (a < 0.0F) == (phase[1] < 0.0F);
    const float b = phase[swap ? 2 : 1];
    const float c = phase[swap ? 1 : 2];
    const float pair = a + b;
    const float low = -limit - c;
    const float high = limit - c;
    if (!isfinite(pair) || pair < low || pair > high) {
        return false;
    }
    if (pair == high && nx_control_residual(a, b, pair) >
                            nx_control_residual(limit, -c, high)) {
        return false;
    }
    return pair != low || nx_control_residual(a, b, pair) >=
                              nx_control_residual(-limit, -c, low);
}

#endif /* NEXUS_CONTROL_RESIDUAL_PRIVATE_H */
