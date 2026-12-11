/**
 * @file desktop/native/core/freehand_context_budget.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Pure ISO C99 deterministic context window budget calculator supporting Claude Code and Codex
 *   style token breakdowns, effective-window caps (e.g., 40%/50% on 1M models), and Chroma-aligned
 *   Context Rot risk classification.
 *
 * @role        native-core-context
 * @invariants  zero OS headers | zero heap allocation | overflow-checked u64 arithmetic | deterministic integer math
 * @connects    freehand_safe_memory.h -> this -> freehand_context_budget.c & freehand_native_abi.c
 * @depends
 *   - freehand_safe_memory.h: status codes and fixed-width types.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_native_core_binding.py
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_CONTEXT_BUDGET_H
#define FREEHAND_NATIVE_CONTEXT_BUDGET_H

#include "freehand_safe_memory.h"

typedef enum freehand_context_rot_level {
    FREEHAND_CONTEXT_ROT_CLEAN = 0,
    FREEHAND_CONTEXT_ROT_WATCH = 1,
    FREEHAND_CONTEXT_ROT_HIGH = 2
} freehand_context_rot_level_t;

typedef struct freehand_context_budget_input {
    /* Estimated tokens used by system prompt and permanent instructions. */
    uint64_t system_tokens;
    /* Estimated tokens used by user and assistant conversation turns. */
    uint64_t messages_tokens;
    /* Estimated tokens used by tool call arguments. */
    uint64_t tool_calls_tokens;
    /* Estimated tokens used by command and tool outputs. */
    uint64_t tool_outputs_tokens;
    /* Estimated tokens used by reasoning blocks. */
    uint64_t reasoning_tokens;
    /* Active model context window size in tokens (0 when unknown). */
    uint64_t window_tokens;
    /* Reserved output headroom in tokens. */
    uint64_t reserve_tokens;
    /* User-selected effective window cap percentage (25..100; 0 defaults to 100). */
    uint32_t effective_cap_percent;
} freehand_context_budget_input_t;

typedef struct freehand_context_budget_report {
    /* Sum of all active token categories, saturated on overflow. */
    uint64_t total_used_tokens;
    /* Usable token ceiling after subtracting reserve_tokens from window_tokens. */
    uint64_t usable_window_tokens;
    /* Remaining tokens before reaching window_tokens. */
    uint64_t free_headroom_tokens;
    /* Effective working window after applying effective_cap_percent. */
    uint64_t effective_window_tokens;
    /* Utilization of nominal window in tenths of a percent (0..1000). */
    uint32_t used_percent_tenths;
    /* Utilization of effective working window in tenths of a percent (0..1000). */
    uint32_t effective_used_percent_tenths;
    /* Share of used tokens held by tool outputs + reasoning in tenths of a percent (0..1000). */
    uint32_t noise_ratio_tenths;
    /* Context Rot health classification (0 = CLEAN, 1 = WATCH, 2 = HIGH). */
    uint32_t rot_risk_level;
    /* True when total_used_tokens has reached or passed usable_window_tokens. */
    bool is_near_limit;
    /* True when total_used_tokens exceeds window_tokens (when window_tokens > 0). */
    bool is_overflowing;
} freehand_context_budget_report_t;

typedef enum freehand_calib_flags {
    FREEHAND_CALIB_FLAG_NONE = 0u,
    FREEHAND_CALIB_FLAG_ZERO_HEADROOM_FIXED = 1u,
    FREEHAND_CALIB_FLAG_ZERO_KEEP_RECENT_FIXED = 2u,
    FREEHAND_CALIB_FLAG_KEEP_RECENT_CLAMPED = 4u,
    FREEHAND_CALIB_FLAG_THRESHOLD_LOW_CLAMPED = 8u,
    FREEHAND_CALIB_FLAG_L1_CLAMPED_TO_WINDOW = 16u,
    FREEHAND_CALIB_FLAG_VRAM_WINDOW_OVERSIZED = 32u,
    FREEHAND_CALIB_FLAG_EFFECTIVE_CAP_APPLIED = 64u,
    FREEHAND_CALIB_FLAG_HEADROOM_EXCESSIVE_CLAMPED = 128u
} freehand_calib_flags_t;

typedef enum freehand_spider_preset_id {
    FREEHAND_SPIDER_PRESET_AUTO = 0u,
    FREEHAND_SPIDER_PRESET_STRICT = 1u,
    FREEHAND_SPIDER_PRESET_BALANCED = 2u,
    FREEHAND_SPIDER_PRESET_DEEP = 3u
} freehand_spider_preset_id_t;

typedef struct freehand_auto_calib_input {
    /* Must equal sizeof(freehand_auto_calib_input_t) == 72u. */
    uint32_t struct_size;
    /* Effective window cap percentage (0 = auto, else 25..100). */
    uint32_t effective_cap_percent;
    /* Non-zero when model is compact (<=8B) or constrained edge tier. */
    uint32_t is_compact_model;
    /* Reserved alignment padding (must be 0). */
    uint32_t reserved_pad;
    /* Active server/model physical context window in tokens (0 -> 32768). */
    uint64_t window_tokens;
    /* Explicit user L1/Pre-Buffer budget in tokens (0 = auto). */
    uint64_t explicit_l1_budget;
    /* User compaction threshold in tokens (0 = auto). */
    uint64_t requested_threshold;
    /* User compaction headroom/reserve in tokens (0 = auto/safeguard). */
    uint64_t requested_reserve;
    /* User keep-recent tokens (0 = auto/safeguard). */
    uint64_t requested_keep_recent;
    /* Total host physical RAM in bytes (0 = unknown/cloud). */
    uint64_t ram_total_bytes;
    /* Total GPU VRAM in bytes (0 = CPU-only/unknown). */
    uint64_t vram_total_bytes;
} freehand_auto_calib_input_t;

typedef struct freehand_auto_calib_report {
    /* Must equal sizeof(freehand_auto_calib_report_t) == 88u. */
    uint32_t struct_size;
    /* Bitmask of enum freehand_calib_flags indicating applied safeguards. */
    uint32_t safeguard_flags;
    /* Recommended effective window cap percentage (40, 50, or 100). */
    uint32_t recommended_effective_cap_pct;
    /* Recommended Spider preset ID (1=strict, 2=balanced, 3=deep). */
    uint32_t recommended_spider_preset_id;
    /* Recommended Q15 Spider reliability cutoff (6554..19661). */
    uint32_t recommended_min_rel_q15;
    /* Recommended Spider relaxation hops (1..3). */
    uint32_t recommended_max_hops;
    /* Recommended tool output micro-offload threshold in tokens. */
    uint32_t recommended_micro_offload_tokens;
    /* Recommended recent-turns tail preserved verbatim in L1. */
    uint32_t recommended_keep_recent_turns;
    /* Active effective window tokens after applying cap percentage. */
    uint64_t effective_window_tokens;
    /* Hardware-safe local server window ceiling based on RAM/VRAM tier. */
    uint64_t hardware_safe_window_tokens;
    /* Synchronized L1 / SSD Bridge / Spider Bridge budget in tokens. */
    uint64_t synced_l1_budget_tokens;
    /* Safeguard-clamped output headroom in tokens (never zero). */
    uint64_t synced_reserve_tokens;
    /* Safeguard-clamped compaction start threshold in tokens. */
    uint64_t synced_threshold_tokens;
    /* Safeguard-clamped keep-recent token budget (strictly < threshold). */
    uint64_t synced_keep_recent_tokens;
    /* Minimum safe output headroom for this effective window. */
    uint64_t min_safe_reserve_tokens;
} freehand_auto_calib_report_t;

typedef char freehand_auto_calib_in_size_check[
    (sizeof(freehand_auto_calib_input_t) == 72u) ? 1 : -1
];
typedef char freehand_auto_calib_out_size_check[
    (sizeof(freehand_auto_calib_report_t) == 88u) ? 1 : -1
];

freehand_status_t freehand_compute_context_budget(
    const freehand_context_budget_input_t *input,
    freehand_context_budget_report_t *report_out
);

freehand_status_t freehand_calibrate_auto_profile(
    const freehand_auto_calib_input_t *input,
    freehand_auto_calib_report_t *report_out
);

#endif /* FREEHAND_NATIVE_CONTEXT_BUDGET_H */
