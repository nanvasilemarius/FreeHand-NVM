/**
 * @file desktop/native/core/freehand_memory_guard.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements dual 64-bit static BSS canary stamping/verification, overflow-checked slice bounds,
 *   disjoint caller-buffer range checks, and volatile byte zeroization in pure ISO C99.
 *
 * @role        native-core-memory-guard
 * @invariants  zero OS headers | zero heap | zero banned libc | <= 55 NLOC/fn
 * @connects    freehand_memory_guard.h -> this -> reliable path solver & ABI boundary
 * @depends
 *   - freehand_memory_guard.h: guard declarations.
 *   - freehand_checked_math.h: checked size_t arithmetic.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 8)
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_memory_guard.h"

#include "freehand_checked_math.h"

static const uint64_t FREEHAND_CANARY_PRIMARY_SENTINEL = 0x4648564347554152ULL;
static const uint64_t FREEHAND_CANARY_SECONDARY_SENTINEL = 0xA55AF00F9669C33CULL;

freehand_status_t freehand_guard_canary_stamp(freehand_canary_pair_t *canary_out) {
    if (canary_out == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    canary_out->primary_word = FREEHAND_CANARY_PRIMARY_SENTINEL;
    canary_out->secondary_word = FREEHAND_CANARY_SECONDARY_SENTINEL;
    return FREEHAND_STATUS_OK;
}

bool freehand_guard_canary_verify(const freehand_canary_pair_t *canary_pair) {
    /* Accumulator XOR difference so both words are checked without short-circuit timing bias. */
    uint64_t diff_bits = 0u;

    if (canary_pair == NULL) {
        return false;
    }
    diff_bits = (canary_pair->primary_word ^ FREEHAND_CANARY_PRIMARY_SENTINEL)
        | (canary_pair->secondary_word ^ FREEHAND_CANARY_SECONDARY_SENTINEL);
    return diff_bits == 0u;
}

bool freehand_guard_slice_valid(size_t slice_offset, size_t slice_length, size_t total_capacity) {
    /* Checked slice end offset. */
    size_t slice_end = 0u;

    if (freehand_checked_add_size(slice_offset, slice_length, &slice_end) != FREEHAND_STATUS_OK) {
        return false;
    }
    return slice_end <= total_capacity;
}

bool freehand_guard_ranges_disjoint(
    const void *first_ptr,
    size_t first_len,
    const void *second_ptr,
    size_t second_len
) {
    /* First span start integer address. */
    uintptr_t first_start = 0u;
    /* Second span start integer address. */
    uintptr_t second_start = 0u;
    /* First span exclusive end address. */
    uintptr_t first_end = 0u;
    /* Second span exclusive end address. */
    uintptr_t second_end = 0u;

    if ((first_len == 0u) || (second_len == 0u)) {
        return true;
    }
    if ((first_ptr == NULL) || (second_ptr == NULL)) {
        return false;
    }
    first_start = (uintptr_t)first_ptr;
    second_start = (uintptr_t)second_ptr;
    if ((first_len > (UINTPTR_MAX - first_start)) || (second_len > (UINTPTR_MAX - second_start))) {
        return false;
    }
    first_end = first_start + (uintptr_t)first_len;
    second_end = second_start + (uintptr_t)second_len;
    return (first_end <= second_start) || (second_end <= first_start);
}

freehand_status_t freehand_guard_zeroize_bytes(void *target_bytes, size_t byte_count) {
    /* Volatile destination byte cursor preventing dead-store elimination. */
    volatile uint8_t *volatile_cursor = NULL;
    /* Byte iteration index. */
    size_t byte_index = 0u;

    if (byte_count == 0u) {
        return FREEHAND_STATUS_OK;
    }
    if (target_bytes == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    volatile_cursor = (volatile uint8_t *)target_bytes;
    for (byte_index = 0u; byte_index < byte_count; byte_index += 1u) {
        volatile_cursor[byte_index] = 0u;
    }
    return FREEHAND_STATUS_OK;
}
