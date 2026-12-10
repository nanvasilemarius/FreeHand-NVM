/**
 * @file desktop/native/core/freehand_context_budget.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements overflow-safe, deterministic integer context window accounting, effective-window
 *   capping, and Context Rot risk scoring for FreeHand.
 *
 * @role        native-core-context
 * @invariants  zero OS headers | zero heap allocation | zero floating point | <= 50 NLOC per function
 * @connects    freehand_context_budget.h -> this -> freehand_native_abi.c
 * @depends
 *   - freehand_context_budget.h: public input and report types.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_native_core_binding.py
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_context_budget.h"

static const uint64_t FREEHAND_CONTEXT_ROT_ABSOLUTE_THRESHOLD = 120000ULL;

static freehand_status_t freehand_add_u64_checked(
    uint64_t left_value,
    uint64_t right_value,
    uint64_t *sum_out
)
{
    if (sum_out == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (right_value > (UINT64_MAX - left_value)) {
        *sum_out = UINT64_MAX;
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    *sum_out = left_value + right_value;
    return FREEHAND_STATUS_OK;
}

static uint32_t freehand_compute_percent_tenths(uint64_t numerator, uint64_t denominator)
{
    /* Scaled ratio before clamping to 1000 (100.0%). */
    uint64_t scaled = 0u;

    if (denominator == 0u) {
        return 0u;
    }
    if (numerator >= denominator) {
        return 1000u;
    }
    if (numerator <= (UINT64_MAX / 1000u)) {
        scaled = (numerator * 1000u) / denominator;
    } else {
        scaled = numerator / (denominator / 1000u);
    }
    return (scaled > 1000u) ? 1000u : (uint32_t)scaled;
}

static uint32_t freehand_classify_rot_risk(
    uint64_t total_used_tokens,
    uint32_t effective_used_tenths,
    uint32_t noise_ratio_tenths
)
{
    if ((effective_used_tenths >= 800u)
            || ((total_used_tokens >= FREEHAND_CONTEXT_ROT_ABSOLUTE_THRESHOLD) && (noise_ratio_tenths >= 500u))) {
        return (uint32_t)FREEHAND_CONTEXT_ROT_HIGH;
    }
    if ((effective_used_tenths >= 550u) || (noise_ratio_tenths >= 600u)) {
        return (uint32_t)FREEHAND_CONTEXT_ROT_WATCH;
    }
    return (uint32_t)FREEHAND_CONTEXT_ROT_CLEAN;
}

freehand_status_t freehand_compute_context_budget(
    const freehand_context_budget_input_t *input,
    freehand_context_budget_report_t *report_out
)
{
    /* Running total across all five token categories. */
    uint64_t running_total = 0u;
    /* Combined tool-output and reasoning tokens used for Context Rot noise ratio. */
    uint64_t noise_tokens = 0u;
    /* Normalized effective window cap percentage (25..100). */
    uint32_t cap_percent = 100u;
    /* Checked addition status code. */
    freehand_status_t status = FREEHAND_STATUS_OK;

    if ((input == NULL) || (report_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_zero_memory(report_out, sizeof(*report_out), sizeof(*report_out));
    status = freehand_add_u64_checked(input->system_tokens, input->messages_tokens, &running_total);
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_add_u64_checked(running_total, input->tool_calls_tokens, &running_total);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_add_u64_checked(running_total, input->tool_outputs_tokens, &running_total);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_add_u64_checked(running_total, input->reasoning_tokens, &running_total);
    }
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    (void)freehand_add_u64_checked(input->tool_calls_tokens, input->tool_outputs_tokens, &noise_tokens);
    (void)freehand_add_u64_checked(noise_tokens, input->reasoning_tokens, &noise_tokens);
    report_out->total_used_tokens = running_total;
    report_out->noise_ratio_tenths = freehand_compute_percent_tenths(noise_tokens, running_total);
    if ((input->effective_cap_percent >= 25u) && (input->effective_cap_percent <= 100u)) {
        cap_percent = input->effective_cap_percent;
    }
    if (input->window_tokens > 0u) {
        if (input->window_tokens > input->reserve_tokens) {
            report_out->usable_window_tokens = input->window_tokens - input->reserve_tokens;
        }
        if (input->window_tokens > running_total) {
            report_out->free_headroom_tokens = input->window_tokens - running_total;
        }
        report_out->effective_window_tokens = (input->window_tokens / 100u) * (uint64_t)cap_percent
            + ((input->window_tokens % 100u) * (uint64_t)cap_percent) / 100u;
        report_out->used_percent_tenths = freehand_compute_percent_tenths(running_total, input->window_tokens);
        report_out->effective_used_percent_tenths = freehand_compute_percent_tenths(
            running_total,
            report_out->effective_window_tokens
        );
        report_out->is_near_limit = (running_total >= report_out->usable_window_tokens);
        report_out->is_overflowing = (running_total > input->window_tokens);
    }
    report_out->rot_risk_level = freehand_classify_rot_risk(
        running_total,
        report_out->effective_used_percent_tenths,
        report_out->noise_ratio_tenths
    );
    return FREEHAND_STATUS_OK;
}
