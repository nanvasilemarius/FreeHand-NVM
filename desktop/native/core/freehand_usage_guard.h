/**
 * @file desktop/native/core/freehand_usage_guard.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Pure ISO C99 protective validation barrier for usage telemetry and quota snapshots, enforcing
 *   numeric bounds and redacting accidental credential patterns before display or persistence.
 *
 * @role        native-core-usage-guard
 * @invariants  zero OS headers | zero heap allocation | zero banned libc calls | deterministic bounds
 * @connects    freehand_safe_memory.h -> this -> freehand_usage_guard.c
 * @depends
 *   - freehand_safe_memory.h: status codes and safe text primitives.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_USAGE_GUARD_H
#define FREEHAND_NATIVE_USAGE_GUARD_H

#include "freehand_safe_memory.h"

enum freehand_usage_guard_limits {
    FREEHAND_USAGE_MAX_PERCENT_TENTHS = 1000u,
    FREEHAND_USAGE_MAX_WINDOW_MINUTES = 525600u
};

typedef struct freehand_usage_sample {
    /* Total input tokens reported for a session. */
    uint64_t input_tokens;
    /* Total output tokens reported for a session. */
    uint64_t output_tokens;
    /* Estimated cost in microdollars (1 USD = 1,000,000 microdollars). */
    uint64_t cost_microdollars;
    /* Quota utilization in tenths of a percent (0..1000). */
    uint32_t window_used_tenths;
    /* Quota rolling window duration in minutes (0..525600). */
    uint32_t window_minutes;
} freehand_usage_sample_t;

freehand_status_t freehand_validate_usage_sample(
    const freehand_usage_sample_t *raw_sample,
    freehand_usage_sample_t *clean_out
);

bool freehand_contains_secret_pattern(
    const char *text,
    size_t max_bytes
);

freehand_status_t freehand_sanitize_usage_note(
    const char *raw_note,
    char *clean_out,
    size_t clean_capacity
);

#endif /* FREEHAND_NATIVE_USAGE_GUARD_H */
