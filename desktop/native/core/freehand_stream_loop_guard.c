/**
 * @file desktop/native/core/freehand_stream_loop_guard.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements FreeHand's canary-fenced pure ISO C99 streaming repetition-loop and runaway-byte
 *   detector with zero heap allocation, zero recursion, zero banned libc calls, and strict
 *   non-whitespace entropy filtering to prevent false positives on normal indented code.
 *
 * @role        native-core-stream-loop-guard
 * @invariants  zero OS headers | zero heap | zero recursion | dual BSS canaries | <= 55 NLOC/fn
 * @connects    freehand_stream_loop_guard.h -> this -> freehand_native_abi.c
 * @depends
 *   - freehand_stream_loop_guard.h: report struct and verdict enum.
 *   - freehand_checked_math.h: overflow-safe tenths-percent calculation.
 *   - freehand_memory_guard.h: dual 64-bit BSS canary fences and volatile scrub.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 11)
 * @abi         ISO C99 freestanding-compatible core (ABI v4)
 */

#include "freehand_stream_loop_guard.h"

#include "freehand_checked_math.h"
#include "freehand_memory_guard.h"

typedef struct freehand_stream_guard_bss {
    /* Front 128-bit canary fence. */
    freehand_canary_pair_t front_canary;
    /* Local bounded copy of the latest stream tail bytes (4,096 bytes). */
    uint8_t window_bytes[FREEHAND_STREAM_GUARD_WINDOW_BYTES];
    /* Back 128-bit canary fence. */
    freehand_canary_pair_t back_canary;
} freehand_stream_guard_bss_t;

static freehand_stream_guard_bss_t g_stream_guard_bss;
static bool g_stream_guard_ready = false;

enum {
    FREEHAND_STREAM_PERIOD_MIN = 16u,
    FREEHAND_STREAM_PERIOD_MAX = 256u
};

static bool freehand_stream_guard_ensure_bss(void) {
    if (!g_stream_guard_ready) {
        (void)freehand_guard_canary_stamp(&g_stream_guard_bss.front_canary);
        (void)freehand_guard_canary_stamp(&g_stream_guard_bss.back_canary);
        g_stream_guard_ready = true;
    }
    return freehand_guard_canary_verify(&g_stream_guard_bss.front_canary)
        && freehand_guard_canary_verify(&g_stream_guard_bss.back_canary);
}

bool freehand_stream_guard_canaries_healthy(void) {
    if (!g_stream_guard_ready) {
        return true;
    }
    return freehand_guard_canary_verify(&g_stream_guard_bss.front_canary)
        && freehand_guard_canary_verify(&g_stream_guard_bss.back_canary);
}

static bool freehand_stream_period_has_entropy(const uint8_t *block_bytes, uint32_t period) {
    /* Distinct non-whitespace byte tracker (256-bit bitmap in 4x64 bits). */
    uint64_t seen_bitmap[4] = {0u, 0u, 0u, 0u};
    /* Count of distinct non-whitespace byte values. */
    uint32_t distinct_count = 0u;
    /* Scan index. */
    uint32_t idx = 0u;

    for (idx = 0u; idx < period; idx += 1u) {
        uint8_t ch = block_bytes[idx];
        uint32_t word_idx = (uint32_t)(ch >> 6u);
        uint64_t bit_mask = 1ULL << (uint32_t)(ch & 63u);
        if (ch <= 0x20u) {
            continue;
        }
        if ((seen_bitmap[word_idx] & bit_mask) == 0u) {
            seen_bitmap[word_idx] |= bit_mask;
            distinct_count += 1u;
            if (distinct_count >= 3u) {
                return true;
            }
        }
    }
    return false;
}

static uint32_t freehand_stream_count_tail_repeats(
    const uint8_t *window_bytes,
    size_t window_len,
    uint32_t period
) {
    /* Start offset of the reference final period block. */
    size_t tail_start = 0u;
    /* Count of consecutive matching periods including the final one. */
    uint32_t repeat_count = 1u;
    /* Walking backward offset for comparison. */
    size_t compare_start = 0u;
    /* Byte index within period. */
    uint32_t offset = 0u;

    if ((period == 0u) || (window_len < ((size_t)period * 2u))) {
        return 0u;
    }
    tail_start = window_len - (size_t)period;
    if (!freehand_stream_period_has_entropy(&window_bytes[tail_start], period)) {
        return 0u;
    }
    compare_start = tail_start;
    while (compare_start >= (size_t)period) {
        bool equal_block = true;
        compare_start -= (size_t)period;
        for (offset = 0u; offset < period; offset += 1u) {
            if (window_bytes[compare_start + (size_t)offset] != window_bytes[tail_start + (size_t)offset]) {
                equal_block = false;
                break;
            }
        }
        if (!equal_block) {
            break;
        }
        repeat_count += 1u;
    }
    return repeat_count;
}

static void freehand_stream_scan_all_periods(
    const uint8_t *window_bytes,
    size_t window_len,
    uint32_t *best_period_out,
    uint32_t *best_repeats_out
) {
    /* Candidate repetition period in bytes (16..256). */
    uint32_t period = 0u;
    /* Peak consecutive repeats found across all periods. */
    uint32_t peak_repeats = 0u;
    /* Period achieving peak_repeats. */
    uint32_t peak_period = 0u;

    for (period = FREEHAND_STREAM_PERIOD_MIN; period <= FREEHAND_STREAM_PERIOD_MAX; period += 1u) {
        uint32_t reps = 0u;
        if (window_len < ((size_t)period * 2u)) {
            break;
        }
        if ((window_bytes[window_len - 1u] != window_bytes[window_len - 1u - (size_t)period])
            || (window_bytes[window_len - 2u] != window_bytes[window_len - 2u - (size_t)period])) {
            continue;
        }
        reps = freehand_stream_count_tail_repeats(window_bytes, window_len, period);
        if (reps > peak_repeats) {
            peak_repeats = reps;
            peak_period = period;
        }
    }
    *best_period_out = peak_period;
    *best_repeats_out = peak_repeats;
}

freehand_status_t freehand_check_stream_loop(
    const uint8_t *tail_bytes,
    size_t tail_length,
    uint64_t total_streamed_bytes,
    uint64_t max_bytes_limit,
    freehand_stream_loop_report_t *report_out
) {
    /* Bounded copy length into static BSS window. */
    size_t copy_len = 0u;
    /* Starting offset inside tail_bytes when tail_length exceeds window. */
    size_t src_start = 0u;
    /* Copy loop index. */
    size_t copy_idx = 0u;
    /* Detected repetition metrics. */
    uint32_t best_period = 0u;
    uint32_t best_repeats = 0u;
    /* Usage tenths of percent. */
    uint32_t usage_tenths = 0u;
    /* Final verdict classification. */
    uint32_t verdict = (uint32_t)FREEHAND_STREAM_OK;

    if ((report_out == NULL) || ((tail_length > 0u) && (tail_bytes == NULL))) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (report_out->struct_size != (uint32_t)sizeof(freehand_stream_loop_report_t)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (!freehand_stream_guard_ensure_bss()) {
        (void)freehand_guard_zeroize_bytes(&g_stream_guard_bss, sizeof(g_stream_guard_bss));
        g_stream_guard_ready = false;
        report_out->bss_canaries_ok = 0u;
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    if (tail_length > (size_t)FREEHAND_STREAM_GUARD_WINDOW_BYTES) {
        copy_len = (size_t)FREEHAND_STREAM_GUARD_WINDOW_BYTES;
        src_start = tail_length - copy_len;
    } else {
        copy_len = tail_length;
        src_start = 0u;
    }
    for (copy_idx = 0u; copy_idx < copy_len; copy_idx += 1u) {
        g_stream_guard_bss.window_bytes[copy_idx] = tail_bytes[src_start + copy_idx];
    }
    freehand_stream_scan_all_periods(g_stream_guard_bss.window_bytes, copy_len, &best_period, &best_repeats);
    if (max_bytes_limit > 0u) {
        usage_tenths = freehand_ratio_tenths_percent_u32(total_streamed_bytes, max_bytes_limit);
    }
    if ((max_bytes_limit > 0u) && (total_streamed_bytes > max_bytes_limit)) {
        verdict = (uint32_t)FREEHAND_STREAM_ABORT_RUNAWAY;
    } else if (best_repeats >= (uint32_t)FREEHAND_STREAM_ABORT_REPEATS) {
        verdict = (uint32_t)FREEHAND_STREAM_ABORT_LOOP;
    } else if ((best_repeats >= (uint32_t)FREEHAND_STREAM_WARN_REPEATS)
        || ((max_bytes_limit > 0u) && (usage_tenths >= (uint32_t)FREEHAND_STREAM_WARN_USAGE_TENTHS))) {
        verdict = (uint32_t)FREEHAND_STREAM_WARN_REPEAT;
    }
    report_out->verdict = verdict;
    report_out->detected_period_bytes = best_period;
    report_out->consecutive_repeats = best_repeats;
    report_out->bss_canaries_ok = freehand_stream_guard_canaries_healthy() ? 1u : 0u;
    report_out->usage_percent_tenths = usage_tenths;
    report_out->total_streamed_bytes = total_streamed_bytes;
    return (report_out->bss_canaries_ok != 0u) ? FREEHAND_STATUS_OK : FREEHAND_STATUS_SYSTEM_ERROR;
}
