/**
 * @file desktop/native/core/freehand_c99_trace.c
 * @created 2026-12-11
 * @modified 2026-12-11
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements FreeHand's zero-allocation C99 profiler and low-level fault trace ring buffer:
 *   branchless power-of-2 ring indexing, O(1) subsystem counters, and dual 64-bit BSS canaries.
 *
 * @role        native-core-c99-trace-profiler
 * @invariants  zero OS headers | zero heap | zero recursion | canary-fenced BSS | <= 55 NLOC/fn
 * @connects    freehand_c99_trace.h -> this -> freehand_native_abi.c
 * @depends
 *   - freehand_c99_trace.h: ABI v8 event, profile, and summary structs.
 *   - freehand_checked_math.h: saturating u32/u64 accounting.
 *   - freehand_memory_guard.h: dual 64-bit BSS canary fences.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_flash_io_and_l3_sync.py
 * @abi         ISO C99 freestanding-compatible core (ABI v8)
 */

#include "freehand_c99_trace.h"

#include "freehand_checked_math.h"
#include "freehand_memory_guard.h"

typedef struct freehand_trace_bss {
    freehand_canary_pair_t front_canary;
    freehand_c99_trace_event_t ring[FREEHAND_TRACE_RING_CAPACITY];
    freehand_c99_subsys_profile_t profiles[FREEHAND_SUBSYS_COUNT];
    uint32_t latest_seq_id;
    uint32_t total_faults;
    uint64_t total_calls;
    uint64_t total_bytes;
    freehand_canary_pair_t back_canary;
} freehand_trace_bss_t;

static freehand_trace_bss_t g_trace_bss;
static bool g_trace_bss_ready = false;

static void freehand_trace_init_profiles(void)
{
    uint32_t idx = 0u;

    for (idx = 0u; idx < (uint32_t)FREEHAND_SUBSYS_COUNT; idx += 1u) {
        g_trace_bss.profiles[idx].subsystem_id = idx;
        g_trace_bss.profiles[idx].last_op_id = 0u;
        g_trace_bss.profiles[idx].last_status_code = 0u;
        g_trace_bss.profiles[idx].error_count = 0u;
        g_trace_bss.profiles[idx].call_count = 0u;
        g_trace_bss.profiles[idx].items_total = 0u;
        g_trace_bss.profiles[idx].bytes_total = 0u;
    }
}

static bool freehand_trace_bss_prepare(void)
{
    if (!g_trace_bss_ready) {
        (void)freehand_zero_memory(&g_trace_bss, sizeof(g_trace_bss), sizeof(g_trace_bss));
        (void)freehand_guard_canary_stamp(&g_trace_bss.front_canary);
        (void)freehand_guard_canary_stamp(&g_trace_bss.back_canary);
        freehand_trace_init_profiles();
        g_trace_bss_ready = true;
    }
    return freehand_guard_canary_verify(&g_trace_bss.front_canary)
        && freehand_guard_canary_verify(&g_trace_bss.back_canary);
}

bool freehand_c99_trace_canaries_healthy(void)
{
    return freehand_trace_bss_prepare();
}

void freehand_c99_trace_reset(void)
{
    (void)freehand_zero_memory(&g_trace_bss, sizeof(g_trace_bss), sizeof(g_trace_bss));
    (void)freehand_guard_canary_stamp(&g_trace_bss.front_canary);
    (void)freehand_guard_canary_stamp(&g_trace_bss.back_canary);
    freehand_trace_init_profiles();
    g_trace_bss_ready = true;
}

static void freehand_trace_fill_summary(
    freehand_c99_trace_summary_t *summary_out,
    uint32_t after_seq_id,
    bool canaries_ok
)
{
    uint32_t latest = g_trace_bss.latest_seq_id;
    uint32_t oldest_kept = (latest > (uint32_t)FREEHAND_TRACE_RING_CAPACITY)
        ? (latest - (uint32_t)FREEHAND_TRACE_RING_CAPACITY + 1u)
        : 1u;
    uint32_t dropped = 0u;

    if ((latest > (uint32_t)FREEHAND_TRACE_RING_CAPACITY) && ((after_seq_id + 1u) < oldest_kept)) {
        dropped = oldest_kept - (after_seq_id + 1u);
    }
    summary_out->struct_size = (uint32_t)sizeof(freehand_c99_trace_summary_t);
    summary_out->ring_capacity = (uint32_t)FREEHAND_TRACE_RING_CAPACITY;
    summary_out->latest_seq_id = latest;
    summary_out->total_faults = g_trace_bss.total_faults;
    summary_out->dropped_events = dropped;
    summary_out->bss_canaries_ok = canaries_ok ? 1u : 0u;
    summary_out->total_calls = g_trace_bss.total_calls;
    summary_out->total_bytes = g_trace_bss.total_bytes;
}

void freehand_c99_trace_record(
    uint32_t subsystem_id,
    uint32_t op_id,
    uint32_t status_code,
    uint32_t items_processed,
    uint32_t detail_u32,
    uint64_t bytes_processed_u64
)
{
    uint32_t safe_sub = (subsystem_id < (uint32_t)FREEHAND_SUBSYS_COUNT)
        ? subsystem_id
        : (uint32_t)FREEHAND_SUBSYS_UNKNOWN;
    uint32_t next_seq = 0u;
    uint32_t slot = 0u;
    freehand_c99_subsys_profile_t *prof = NULL;

    if (!freehand_trace_bss_prepare()) {
        return;
    }
    /* Power-of-2 ring mask avoids integer division on hot ABI paths. */
    next_seq = freehand_saturating_add_u32(g_trace_bss.latest_seq_id, 1u);
    slot = (next_seq - 1u) & (uint32_t)FREEHAND_TRACE_RING_MASK;
    g_trace_bss.latest_seq_id = next_seq;

    g_trace_bss.ring[slot].seq_id = next_seq;
    g_trace_bss.ring[slot].subsystem_id = safe_sub;
    g_trace_bss.ring[slot].op_id = op_id;
    g_trace_bss.ring[slot].status_code = status_code;
    g_trace_bss.ring[slot].items_processed = items_processed;
    g_trace_bss.ring[slot].detail_u32 = detail_u32;
    g_trace_bss.ring[slot].bytes_processed_u64 = bytes_processed_u64;

    prof = &g_trace_bss.profiles[safe_sub];
    prof->last_op_id = op_id;
    prof->last_status_code = status_code;
    prof->call_count = freehand_saturating_add_u64(prof->call_count, 1u);
    prof->items_total = freehand_saturating_add_u64(prof->items_total, (uint64_t)items_processed);
    prof->bytes_total = freehand_saturating_add_u64(prof->bytes_total, bytes_processed_u64);
    g_trace_bss.total_calls = freehand_saturating_add_u64(g_trace_bss.total_calls, 1u);
    g_trace_bss.total_bytes = freehand_saturating_add_u64(g_trace_bss.total_bytes, bytes_processed_u64);
    if (status_code != 0u) {
        prof->error_count = freehand_saturating_add_u32(prof->error_count, 1u);
        g_trace_bss.total_faults = freehand_saturating_add_u32(g_trace_bss.total_faults, 1u);
    }
}

freehand_status_t freehand_c99_trace_drain(
    uint32_t after_seq_id,
    freehand_c99_trace_event_t *events_out,
    uint32_t max_events,
    uint32_t *event_count_out,
    freehand_c99_trace_summary_t *summary_out
)
{
    bool canaries_ok = freehand_trace_bss_prepare();
    uint32_t latest = g_trace_bss.latest_seq_id;
    uint32_t oldest_kept = 1u;
    uint32_t start_seq = 0u;
    uint32_t emitted = 0u;
    uint32_t cur_seq = 0u;

    if ((event_count_out == NULL) || (summary_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if ((max_events > 0u) && (events_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    *event_count_out = 0u;
    freehand_trace_fill_summary(summary_out, after_seq_id, canaries_ok);
    if (!canaries_ok) {
        return FREEHAND_STATUS_ORIGIN_REJECTED;
    }
    if ((latest == 0u) || (after_seq_id >= latest) || (max_events == 0u)) {
        return FREEHAND_STATUS_OK;
    }
    if (latest > (uint32_t)FREEHAND_TRACE_RING_CAPACITY) {
        oldest_kept = latest - (uint32_t)FREEHAND_TRACE_RING_CAPACITY + 1u;
    }
    start_seq = ((after_seq_id + 1u) > oldest_kept) ? (after_seq_id + 1u) : oldest_kept;
    for (cur_seq = start_seq; (cur_seq <= latest) && (emitted < max_events); cur_seq += 1u) {
        uint32_t slot = (cur_seq - 1u) & (uint32_t)FREEHAND_TRACE_RING_MASK;
        events_out[emitted] = g_trace_bss.ring[slot];
        emitted += 1u;
        if (cur_seq == 0xFFFFFFFFu) {
            break;
        }
    }
    *event_count_out = emitted;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_c99_trace_snapshot_profiles(
    freehand_c99_subsys_profile_t *profiles_out,
    uint32_t profiles_capacity,
    uint32_t *profile_count_out,
    freehand_c99_trace_summary_t *summary_out
)
{
    bool canaries_ok = freehand_trace_bss_prepare();
    uint32_t expected = (uint32_t)FREEHAND_SUBSYS_COUNT - 1u;
    uint32_t idx = 0u;

    if ((profiles_out == NULL) || (profile_count_out == NULL) || (summary_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (profiles_capacity < expected) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    freehand_trace_fill_summary(summary_out, g_trace_bss.latest_seq_id, canaries_ok);
    if (!canaries_ok) {
        *profile_count_out = 0u;
        return FREEHAND_STATUS_ORIGIN_REJECTED;
    }
    for (idx = 0u; idx < expected; idx += 1u) {
        profiles_out[idx] = g_trace_bss.profiles[idx + 1u];
    }
    *profile_count_out = expected;
    return FREEHAND_STATUS_OK;
}
