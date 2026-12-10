/**
 * @file desktop/native/core/freehand_checked_math.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares pure ISO C99 overflow-checked unsigned arithmetic (u32, u64, size_t) and
 *   deterministic saturating Q15 fixed-point helpers (0..32768) preventing CWE-190, CWE-191,
 *   CWE-197, and CWE-369 across FreeHand's Virtual Context MMU and binary wire codecs.
 *
 * @role        native-core-checked-math
 * @invariants  zero OS headers | zero heap | zero float | pre-checked overflow | SEI CERT INT30-C/INT33-C
 * @connects    freehand_safe_memory.h -> this -> wire codec, Bloom, index codec, spider graph, pager
 * @depends
 *   - <stdbool.h>: explicit boolean return predicates.
 *   - <stddef.h>: portable size_t width.
 *   - <stdint.h>: exact-width unsigned integer types.
 *   - freehand_safe_memory.h: freehand_status_t status contract.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 8)
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_CORE_CHECKED_MATH_H
#define FREEHAND_NATIVE_CORE_CHECKED_MATH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freehand_safe_memory.h"

/**
 * Q15 fixed-point integer constants representing [0.0, 1.0] in pure unsigned arithmetic.
 */
enum freehand_q15_constants {
    FREEHAND_Q15_SHIFT = 15u,
    FREEHAND_Q15_HALF = 16384u,
    FREEHAND_Q15_ONE = 32768u
};

/**
 * Adds two uint32_t values; returns FREEHAND_STATUS_OVERFLOW without wrapping if sum exceeds UINT32_MAX.
 */
freehand_status_t freehand_checked_add_u32(
    uint32_t left_value,
    uint32_t right_value,
    uint32_t *result_out
);

/**
 * Adds two uint64_t values; returns FREEHAND_STATUS_OVERFLOW without wrapping if sum exceeds UINT64_MAX.
 */
freehand_status_t freehand_checked_add_u64(
    uint64_t left_value,
    uint64_t right_value,
    uint64_t *result_out
);

/**
 * Adds two size_t values; returns FREEHAND_STATUS_OVERFLOW without wrapping if sum exceeds SIZE_MAX.
 */
freehand_status_t freehand_checked_add_size(
    size_t left_value,
    size_t right_value,
    size_t *result_out
);

/**
 * Subtracts right_value from left_value; returns FREEHAND_STATUS_OVERFLOW on underflow.
 */
freehand_status_t freehand_checked_sub_size(
    size_t left_value,
    size_t right_value,
    size_t *result_out
);

/**
 * Multiplies two uint32_t values with pre-check against UINT32_MAX (SEI CERT INT30-C).
 */
freehand_status_t freehand_checked_mul_u32(
    uint32_t left_value,
    uint32_t right_value,
    uint32_t *result_out
);

/**
 * Multiplies two size_t values with pre-check against SIZE_MAX before any buffer sizing.
 */
freehand_status_t freehand_checked_mul_size(
    size_t left_value,
    size_t right_value,
    size_t *result_out
);

/**
 * Saturating uint32_t addition: clamps at UINT32_MAX instead of wrapping around.
 */
uint32_t freehand_saturating_add_u32(uint32_t left_value, uint32_t right_value);

/**
 * Saturating uint64_t addition: clamps at UINT64_MAX instead of wrapping around.
 */
uint64_t freehand_saturating_add_u64(uint64_t left_value, uint64_t right_value);

/**
 * Clamps any uint32_t value into the legal Q15 range [0u, FREEHAND_Q15_ONE].
 */
uint16_t freehand_q15_clamp_u16(uint32_t raw_value);

/**
 * Multiplies two Q15 values with half-up rounding and saturation to [0u, 32768u].
 */
uint16_t freehand_q15_mul_u16(uint16_t left_q15, uint16_t right_q15);

/**
 * Computes round((numerator * 32768) / denominator) clamped to [0u, 32768u]; returns 0u if denominator == 0u.
 */
uint16_t freehand_q15_ratio_u16(uint64_t numerator_value, uint64_t denominator_value);

/**
 * Linearly blends two Q15 values: (weight_q15 * primary_q15 + (1 - weight_q15) * secondary_q15).
 */
uint16_t freehand_q15_blend_u16(
    uint16_t primary_q15,
    uint16_t secondary_q15,
    uint16_t weight_q15
);

/**
 * Computes integer tenths of a percent: round((numerator * 1000) / denominator), clamped to [0u, 1000u].
 */
uint32_t freehand_ratio_tenths_percent_u32(uint64_t numerator_value, uint64_t denominator_value);

#endif /* FREEHAND_NATIVE_CORE_CHECKED_MATH_H */
