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

freehand_status_t freehand_compute_context_budget(
    const freehand_context_budget_input_t *input,
    freehand_context_budget_report_t *report_out
);

#endif /* FREEHAND_NATIVE_CONTEXT_BUDGET_H */
