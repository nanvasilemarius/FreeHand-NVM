/**
 * @file desktop/native/core/freehand_stream_loop_guard.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares FreeHand's zero-heap, dual-canary pure ISO C99 streaming degenerate repetition-loop
 *   and runaway-byte detector (ABI v4). Distinguishes normal multi-hundred-line code generation
 *   from pathological repeating loops on compact local models with zero false positives.
 *
 * @role        native-core-stream-loop-guard
 * @invariants  zero OS headers | zero heap | zero recursion | dual 64-bit BSS canaries | 32B report
 * @connects    freehand_checked_math.h, freehand_memory_guard.h -> this -> freehand_native_abi.h
 * @depends
 *   - <stddef.h>: portable size_t length.
 *   - <stdint.h>: exact-width unsigned integer types.
 *   - freehand_safe_memory.h: freehand_status_t contract.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 11)
 * @abi         ISO C99 freestanding-compatible core (ABI v4)
 */

#ifndef FREEHAND_NATIVE_CORE_STREAM_LOOP_GUARD_H
#define FREEHAND_NATIVE_CORE_STREAM_LOOP_GUARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freehand_safe_memory.h"

/**
 * Compile-time bounds and thresholds for the streaming repetition-loop classifier.
 */
enum freehand_stream_guard_limits {
    FREEHAND_STREAM_GUARD_WINDOW_BYTES = 4096u,
    FREEHAND_STREAM_GUARD_REPORT_BYTES = 32u,
    FREEHAND_STREAM_WARN_REPEATS = 6u,
    FREEHAND_STREAM_ABORT_REPEATS = 12u,
    FREEHAND_STREAM_WARN_USAGE_TENTHS = 700u
};

/**
 * Two-stage severity verdicts produced by freehand_check_stream_loop().
 */
enum freehand_stream_verdict {
    FREEHAND_STREAM_OK = 0u,
    FREEHAND_STREAM_WARN_REPEAT = 1u,
    FREEHAND_STREAM_ABORT_LOOP = 2u,
    FREEHAND_STREAM_ABORT_RUNAWAY = 3u
};

/**
 * Padding-free 32-byte report returned by the C99 streaming loop guard.
 */
typedef struct freehand_stream_loop_report {
    /* Must equal sizeof(freehand_stream_loop_report_t) == 32u. */
    uint32_t struct_size;
    /* Verdict code from enum freehand_stream_verdict. */
    uint32_t verdict;
    /* Detected repeating period in bytes (0 when no repetition pattern matched). */
    uint32_t detected_period_bytes;
    /* Maximum consecutive identical window count observed at the tail. */
    uint32_t consecutive_repeats;
    /* 1u when both 64-bit BSS canary fences are intact, else 0u. */
    uint32_t bss_canaries_ok;
    /* Streamed byte usage in tenths of a percent of max_bytes_limit (0..1000). */
    uint32_t usage_percent_tenths;
    /* Total bytes streamed so far (copied from caller after validation). */
    uint64_t total_streamed_bytes;
} freehand_stream_loop_report_t;

typedef char freehand_stream_loop_report_size_assert[
    (sizeof(freehand_stream_loop_report_t) == (size_t)FREEHAND_STREAM_GUARD_REPORT_BYTES) ? 1 : -1
];

/**
 * Inspects the trailing stream bytes in tail_bytes[0..tail_length-1] alongside cumulative
 * total_streamed_bytes and max_bytes_limit (0 = unlimited), writing a 32-byte verdict report.
 */
freehand_status_t freehand_check_stream_loop(
    const uint8_t *tail_bytes,
    size_t tail_length,
    uint64_t total_streamed_bytes,
    uint64_t max_bytes_limit,
    freehand_stream_loop_report_t *report_out
);

/**
 * Returns true when both front and back 64-bit BSS canary fences of the stream guard are intact.
 */
bool freehand_stream_guard_canaries_healthy(void);

#endif /* FREEHAND_NATIVE_CORE_STREAM_LOOP_GUARD_H */
