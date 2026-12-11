/**
 * @file desktop/native/core/freehand_c99_trace.h
 * @created 2026-12-11
 * @modified 2026-12-11
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares FreeHand's zero-allocation, data-oriented ISO C99 low-level profiler and fault
 *   trace ring buffer (ABI v8): power-of-2 branchless ring buffer (256 x 32-byte events),
 *   per-subsystem call/error/items/bytes counters, and dual 64-bit BSS canary fences.
 *
 * @role        native-core-c99-trace-profiler
 * @invariants  zero OS headers | zero heap | power-of-2 mask wrap | padding-free ABI v8 structs
 * @connects    freehand_safe_memory.h, freehand_memory_guard.h -> this -> freehand_native_abi.c
 * @depends
 *   - <stdbool.h>, <stddef.h>, <stdint.h>: freestanding fixed-width types.
 *   - freehand_safe_memory.h: freehand_status_t error contract.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_flash_io_and_l3_sync.py
 * @abi         ISO C99 freestanding-compatible core (ABI v8)
 */

#ifndef FREEHAND_NATIVE_CORE_C99_TRACE_H
#define FREEHAND_NATIVE_CORE_C99_TRACE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freehand_safe_memory.h"

enum freehand_c99_trace_limits {
    FREEHAND_TRACE_RING_CAPACITY = 256u,
    FREEHAND_TRACE_RING_MASK = 255u,
    FREEHAND_TRACE_EVENT_BYTES = 32u,
    FREEHAND_TRACE_PROFILE_BYTES = 40u,
    FREEHAND_TRACE_SUMMARY_BYTES = 40u
};

enum freehand_c99_subsystem_id {
    FREEHAND_SUBSYS_UNKNOWN = 0u,
    FREEHAND_SUBSYS_NATIVE_ABI = 1u,
    FREEHAND_SUBSYS_CONTEXT_BUDGET = 2u,
    FREEHAND_SUBSYS_CACHE_STACK = 3u,
    FREEHAND_SUBSYS_SSD_BRIDGE = 4u,
    FREEHAND_SUBSYS_VCTX_CODEC = 5u,
    FREEHAND_SUBSYS_VCTX_SPIDER = 6u,
    FREEHAND_SUBSYS_VCTX_PAGER = 7u,
    FREEHAND_SUBSYS_STREAM_LOOP = 8u,
    FREEHAND_SUBSYS_RESOURCE_GUARD = 9u,
    FREEHAND_SUBSYS_TOKEN_EST = 10u,
    FREEHAND_SUBSYS_FLASH_IO = 11u,
    FREEHAND_SUBSYS_COUNT = 12u
};

typedef struct freehand_c99_trace_event {
    /* Monotonic 1-based sequence ID for lock-free/incremental drain. */
    uint32_t seq_id;
    /* Originating C99 subsystem (enum freehand_c99_subsystem_id). */
    uint32_t subsystem_id;
    /* Subsystem-specific operation ID. */
    uint32_t op_id;
    /* C99 status code (0 = OK; non-zero = fault/rejection code). */
    uint32_t status_code;
    /* Bounded count of items/pages/blocks/requests processed. */
    uint32_t items_processed;
    /* Subsystem diagnostic word (e.g., rejected count, verdict, or wave count). */
    uint32_t detail_u32;
    /* Byte volume processed during this C99 invocation. */
    uint64_t bytes_processed_u64;
} freehand_c99_trace_event_t;

typedef struct freehand_c99_subsys_profile {
    /* C99 subsystem identifier (1..FREEHAND_SUBSYS_COUNT-1). */
    uint32_t subsystem_id;
    /* Most recent operation ID executed in this subsystem. */
    uint32_t last_op_id;
    /* Most recent status code returned by this subsystem. */
    uint32_t last_status_code;
    /* Cumulative non-zero status / fault count in this subsystem. */
    uint32_t error_count;
    /* Total invocations recorded in this subsystem. */
    uint64_t call_count;
    /* Cumulative items processed across all invocations. */
    uint64_t items_total;
    /* Cumulative bytes processed across all invocations. */
    uint64_t bytes_total;
} freehand_c99_subsys_profile_t;

typedef struct freehand_c99_trace_summary {
    /* Must equal sizeof(freehand_c99_trace_summary_t) == 40u. */
    uint32_t struct_size;
    /* Fixed power-of-2 ring capacity (256u). */
    uint32_t ring_capacity;
    /* Latest recorded sequence ID (0 when empty). */
    uint32_t latest_seq_id;
    /* Total fault events (status_code != 0) observed since reset. */
    uint32_t total_faults;
    /* Events overwritten in the ring buffer before drain. */
    uint32_t dropped_events;
    /* Non-zero when dual 64-bit BSS canaries verified intact. */
    uint32_t bss_canaries_ok;
    /* Cumulative C99 calls profiled across all subsystems. */
    uint64_t total_calls;
    /* Cumulative bytes profiled across all subsystems. */
    uint64_t total_bytes;
} freehand_c99_trace_summary_t;

typedef char freehand_trace_event_size_assert[
    (sizeof(freehand_c99_trace_event_t) == (size_t)FREEHAND_TRACE_EVENT_BYTES) ? 1 : -1
];
typedef char freehand_trace_prof_size_assert[
    (sizeof(freehand_c99_subsys_profile_t) == (size_t)FREEHAND_TRACE_PROFILE_BYTES) ? 1 : -1
];
typedef char freehand_trace_sum_size_assert[
    (sizeof(freehand_c99_trace_summary_t) == (size_t)FREEHAND_TRACE_SUMMARY_BYTES) ? 1 : -1
];

void freehand_c99_trace_record(
    uint32_t subsystem_id,
    uint32_t op_id,
    uint32_t status_code,
    uint32_t items_processed,
    uint32_t detail_u32,
    uint64_t bytes_processed_u64
);

freehand_status_t freehand_c99_trace_drain(
    uint32_t after_seq_id,
    freehand_c99_trace_event_t *events_out,
    uint32_t max_events,
    uint32_t *event_count_out,
    freehand_c99_trace_summary_t *summary_out
);

freehand_status_t freehand_c99_trace_snapshot_profiles(
    freehand_c99_subsys_profile_t *profiles_out,
    uint32_t profiles_capacity,
    uint32_t *profile_count_out,
    freehand_c99_trace_summary_t *summary_out
);

void freehand_c99_trace_reset(void);

bool freehand_c99_trace_canaries_healthy(void);

#endif /* FREEHAND_NATIVE_CORE_C99_TRACE_H */
