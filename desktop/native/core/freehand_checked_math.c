/**
 * @file desktop/native/core/freehand_checked_math.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements overflow-checked unsigned arithmetic and deterministic saturating Q15 fixed-point
 *   operations in pure ISO C99 with zero floating-point instructions, zero undefined behavior,
 *   and zero banned libc calls.
 *
 * @role        native-core-checked-math
 * @invariants  zero OS headers | zero heap | zero float | pre-checked overflow | <= 55 NLOC/fn
 * @connects    freehand_checked_math.h -> this -> vctx and wire codec modules
 * @depends
 *   - freehand_checked_math.h: checked arithmetic and Q15 prototypes.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 8)
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_checked_math.h"

freehand_status_t freehand_checked_add_u32(
    uint32_t left_value,
    uint32_t right_value,
    uint32_t *result_out
) {
    if (result_out == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (left_value > (UINT32_MAX - right_value)) {
        *result_out = 0u;
        return FREEHAND_STATUS_OVERFLOW;
    }
    *result_out = left_value + right_value;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_checked_add_u64(
    uint64_t left_value,
    uint64_t right_value,
    uint64_t *result_out
) {
    if (result_out == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (left_value > (UINT64_MAX - right_value)) {
        *result_out = 0u;
        return FREEHAND_STATUS_OVERFLOW;
    }
    *result_out = left_value + right_value;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_checked_add_size(
    size_t left_value,
    size_t right_value,
    size_t *result_out
) {
    if (result_out == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (left_value > (SIZE_MAX - right_value)) {
        *result_out = 0u;
        return FREEHAND_STATUS_OVERFLOW;
    }
    *result_out = left_value + right_value;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_checked_sub_size(
    size_t left_value,
    size_t right_value,
    size_t *result_out
) {
    if (result_out == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (left_value < right_value) {
        *result_out = 0u;
        return FREEHAND_STATUS_OVERFLOW;
    }
    *result_out = left_value - right_value;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_checked_mul_u32(
    uint32_t left_value,
    uint32_t right_value,
    uint32_t *result_out
) {
    if (result_out == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if ((left_value != 0u) && (right_value > (UINT32_MAX / left_value))) {
        *result_out = 0u;
        return FREEHAND_STATUS_OVERFLOW;
    }
    *result_out = left_value * right_value;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_checked_mul_size(
    size_t left_value,
    size_t right_value,
    size_t *result_out
) {
    if (result_out == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if ((left_value != 0u) && (right_value > (SIZE_MAX / left_value))) {
        *result_out = 0u;
        return FREEHAND_STATUS_OVERFLOW;
    }
    *result_out = left_value * right_value;
    return FREEHAND_STATUS_OK;
}

uint32_t freehand_saturating_add_u32(uint32_t left_value, uint32_t right_value) {
    if (left_value > (UINT32_MAX - right_value)) {
        return UINT32_MAX;
    }
    return left_value + right_value;
}

uint64_t freehand_saturating_add_u64(uint64_t left_value, uint64_t right_value) {
    if (left_value > (UINT64_MAX - right_value)) {
        return UINT64_MAX;
    }
    return left_value + right_value;
}

uint16_t freehand_q15_clamp_u16(uint32_t raw_value) {
    if (raw_value >= (uint32_t)FREEHAND_Q15_ONE) {
        return (uint16_t)FREEHAND_Q15_ONE;
    }
    return (uint16_t)raw_value;
}

uint16_t freehand_q15_mul_u16(uint16_t left_q15, uint16_t right_q15) {
    /* Clamped left factor in [0, 32768]. */
    uint32_t clamped_left = (uint32_t)freehand_q15_clamp_u16((uint32_t)left_q15);
    /* Clamped right factor in [0, 32768]. */
    uint32_t clamped_right = (uint32_t)freehand_q15_clamp_u16((uint32_t)right_q15);
    /* Exact 32-bit product (at most 32768 * 32768 + 16384 = 1,073,758,208 < UINT32_MAX). */
    uint32_t scaled_product = (clamped_left * clamped_right) + (uint32_t)FREEHAND_Q15_HALF;
    return freehand_q15_clamp_u16(scaled_product >> (uint32_t)FREEHAND_Q15_SHIFT);
}

uint16_t freehand_q15_ratio_u16(uint64_t numerator_value, uint64_t denominator_value) {
    /* Bounded numerator adjusted to avoid u64 multiplication overflow. */
    uint64_t bounded_numerator = numerator_value;
    /* Bounded denominator shifted identically to numerator. */
    uint64_t bounded_denominator = denominator_value;
    /* Scaled numerator before division. */
    uint64_t scaled_numerator = 0u;
    /* Rounded integer quotient. */
    uint64_t rounded_quotient = 0u;
    /* Half denominator for round-half-up. */
    uint64_t half_denominator = 0u;

    if ((bounded_denominator == 0u) || (bounded_numerator == 0u)) {
        return 0u;
    }
    if (bounded_numerator >= bounded_denominator) {
        return (uint16_t)FREEHAND_Q15_ONE;
    }
    while (bounded_numerator > (UINT64_MAX / (uint64_t)FREEHAND_Q15_ONE)) {
        bounded_numerator >>= 16u;
        bounded_denominator >>= 16u;
        if (bounded_denominator == 0u) {
            return (uint16_t)FREEHAND_Q15_ONE;
        }
    }
    scaled_numerator = bounded_numerator * (uint64_t)FREEHAND_Q15_ONE;
    half_denominator = bounded_denominator / 2u;
    if (scaled_numerator <= (UINT64_MAX - half_denominator)) {
        rounded_quotient = (scaled_numerator + half_denominator) / bounded_denominator;
    } else {
        rounded_quotient = scaled_numerator / bounded_denominator;
    }
    if (rounded_quotient >= (uint64_t)FREEHAND_Q15_ONE) {
        return (uint16_t)FREEHAND_Q15_ONE;
    }
    return (uint16_t)rounded_quotient;
}

uint16_t freehand_q15_blend_u16(
    uint16_t primary_q15,
    uint16_t secondary_q15,
    uint16_t weight_q15
) {
    /* Clamped blend weight in [0, 32768]. */
    uint16_t clamped_weight = freehand_q15_clamp_u16((uint32_t)weight_q15);
    /* Complementary weight (1 - weight). */
    uint16_t inverse_weight = (uint16_t)((uint32_t)FREEHAND_Q15_ONE - (uint32_t)clamped_weight);
    /* Weighted primary contribution. */
    uint32_t primary_part = (uint32_t)freehand_q15_mul_u16(primary_q15, clamped_weight);
    /* Weighted secondary contribution. */
    uint32_t secondary_part = (uint32_t)freehand_q15_mul_u16(secondary_q15, inverse_weight);
    return freehand_q15_clamp_u16(primary_part + secondary_part);
}

uint32_t freehand_ratio_tenths_percent_u32(uint64_t numerator_value, uint64_t denominator_value) {
    /* Clamped numerator bounded to denominator. */
    uint64_t bounded_numerator = numerator_value;
    /* Downshifted denominator when operands are huge. */
    uint64_t scaled_denominator = denominator_value;
    /* Rounded tenths-of-percent result in [0, 1000]. */
    uint64_t tenths_result = 0u;

    if ((scaled_denominator == 0u) || (bounded_numerator == 0u)) {
        return 0u;
    }
    if (bounded_numerator >= scaled_denominator) {
        return 1000u;
    }
    while (bounded_numerator > (UINT64_MAX / 1000u)) {
        bounded_numerator >>= 10u;
        scaled_denominator >>= 10u;
        if (scaled_denominator == 0u) {
            return 1000u;
        }
    }
    tenths_result = ((bounded_numerator * 1000u) + (scaled_denominator / 2u)) / scaled_denominator;
    if (tenths_result > 1000u) {
        return 1000u;
    }
    return (uint32_t)tenths_result;
}
