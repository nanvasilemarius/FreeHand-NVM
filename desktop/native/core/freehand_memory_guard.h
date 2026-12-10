/**
 * @file desktop/native/core/freehand_memory_guard.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares runtime memory-integrity guards for FreeHand's zero-heap C99 engine: dual 64-bit
 *   BSS scratchpad canaries, checked slice bounds, disjoint caller-buffer overlap validation,
 *   and optimizer-proof volatile byte scrubbing.
 *
 * @role        native-core-memory-guard
 * @invariants  zero OS headers | zero heap | zero banned libc | CWE-119/121/226/476 defense
 * @connects    freehand_safe_memory.h, freehand_checked_math.h -> this -> reliable path & ABI v3
 * @depends
 *   - <stdbool.h>: explicit boolean return predicates.
 *   - <stddef.h>: portable size_t width.
 *   - <stdint.h>: fixed-width sentinel constants.
 *   - freehand_safe_memory.h: status contract.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 8)
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_CORE_MEMORY_GUARD_H
#define FREEHAND_NATIVE_CORE_MEMORY_GUARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freehand_safe_memory.h"

/**
 * Dual 64-bit canary pair placed before and after static BSS scratchpad arrays.
 */
typedef struct freehand_canary_pair {
    /* First 64-bit alternating-bit canary sentinel. */
    uint64_t primary_word;
    /* Second 64-bit inverted-pattern canary sentinel. */
    uint64_t secondary_word;
} freehand_canary_pair_t;

/**
 * Writes the canonical dual-64-bit sentinel values into a canary fence.
 */
freehand_status_t freehand_guard_canary_stamp(freehand_canary_pair_t *canary_out);

/**
 * Returns true strictly when both 64-bit words of the canary fence match their exact sentinels.
 */
bool freehand_guard_canary_verify(const freehand_canary_pair_t *canary_pair);

/**
 * Validates that [slice_offset, slice_offset + slice_length) lies inside total_capacity without overflow.
 */
bool freehand_guard_slice_valid(size_t slice_offset, size_t slice_length, size_t total_capacity);

/**
 * Returns true if two caller memory spans [first_ptr, +first_len) and [second_ptr, +second_len)
 * are valid and do not overlap in address space (zero-length spans never overlap).
 */
bool freehand_guard_ranges_disjoint(
    const void *first_ptr,
    size_t first_len,
    const void *second_ptr,
    size_t second_len
);

/**
 * Overwrites byte_count bytes of target_bytes with 0x00 via volatile byte writes that cannot be elided.
 */
freehand_status_t freehand_guard_zeroize_bytes(void *target_bytes, size_t byte_count);

#endif /* FREEHAND_NATIVE_CORE_MEMORY_GUARD_H */
