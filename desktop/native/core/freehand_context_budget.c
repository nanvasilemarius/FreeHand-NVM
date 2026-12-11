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

static void freehand_apply_window_metrics(
    const freehand_context_budget_input_t *input,
    uint64_t running_total,
    uint32_t cap_percent,
    freehand_context_budget_report_t *report_out
)
{
    uint64_t near_ceiling = 0u;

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
    near_ceiling = report_out->usable_window_tokens;
    if ((report_out->effective_window_tokens > 0u)
            && ((near_ceiling == 0u) || (report_out->effective_window_tokens < near_ceiling))) {
        near_ceiling = report_out->effective_window_tokens;
    }
    report_out->is_near_limit = (near_ceiling > 0u) && (running_total >= near_ceiling);
    report_out->is_overflowing = (running_total > input->window_tokens);
}

freehand_status_t freehand_compute_context_budget(
    const freehand_context_budget_input_t *input,
    freehand_context_budget_report_t *report_out
)
{
    uint64_t running_total = 0u;
    uint64_t noise_tokens = 0u;
    uint32_t cap_percent = 100u;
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
        freehand_apply_window_metrics(input, running_total, cap_percent, report_out);
    }
    report_out->rot_risk_level = freehand_classify_rot_risk(
        running_total,
        report_out->effective_used_percent_tenths,
        report_out->noise_ratio_tenths
    );
    return FREEHAND_STATUS_OK;
}

static uint64_t freehand_clamp_u64(uint64_t val, uint64_t lo, uint64_t hi)
{
    if (val < lo) {
        return lo;
    }
    return (val > hi) ? hi : val;
}

static uint64_t freehand_resolve_hw_safe_window(
    uint64_t ram_bytes,
    uint64_t vram_bytes,
    uint64_t fallback_window
)
{
    static const uint64_t GIB = 1073741824ULL;
    uint64_t ram_cap = fallback_window;
    uint64_t vram_cap = fallback_window;

    if ((ram_bytes == 0u) && (vram_bytes == 0u)) {
        return fallback_window;
    }
    if (ram_bytes > 0u) {
        if (ram_bytes <= (8ULL * GIB)) {
            ram_cap = 16384ULL;
        } else if (ram_bytes <= (16ULL * GIB)) {
            ram_cap = 32768ULL;
        } else if (ram_bytes <= (32ULL * GIB)) {
            ram_cap = 65536ULL;
        } else if (ram_bytes <= (64ULL * GIB)) {
            ram_cap = 131072ULL;
        } else {
            ram_cap = 524288ULL;
        }
    }
    if (vram_bytes > 0u) {
        if (vram_bytes <= (6ULL * GIB)) {
            vram_cap = 16384ULL;
        } else if (vram_bytes <= (10ULL * GIB)) {
            vram_cap = 32768ULL;
        } else if (vram_bytes <= (16ULL * GIB)) {
            vram_cap = 65536ULL;
        } else if (vram_bytes <= (32ULL * GIB)) {
            vram_cap = 131072ULL;
        } else {
            vram_cap = 524288ULL;
        }
    }
    return (ram_cap < vram_cap) ? ram_cap : vram_cap;
}

static void freehand_calib_select_spider_tier(
    uint64_t eff_window,
    uint32_t is_compact,
    freehand_auto_calib_report_t *rep
)
{
    if ((is_compact != 0u) || (eff_window <= 36000ULL)) {
        rep->recommended_spider_preset_id = (uint32_t)FREEHAND_SPIDER_PRESET_STRICT;
        rep->recommended_min_rel_q15 = 14746u;
        rep->recommended_max_hops = 2u;
        rep->recommended_micro_offload_tokens = 1800u;
        rep->recommended_keep_recent_turns = 6u;
    } else if (eff_window >= 256000ULL) {
        rep->recommended_spider_preset_id = (uint32_t)FREEHAND_SPIDER_PRESET_BALANCED;
        rep->recommended_min_rel_q15 = 9830u;
        rep->recommended_max_hops = 3u;
        rep->recommended_micro_offload_tokens = 4000u;
        rep->recommended_keep_recent_turns = 16u;
    } else {
        rep->recommended_spider_preset_id = (uint32_t)FREEHAND_SPIDER_PRESET_BALANCED;
        rep->recommended_min_rel_q15 = 9830u;
        rep->recommended_max_hops = 3u;
        rep->recommended_micro_offload_tokens = 3500u;
        rep->recommended_keep_recent_turns = (eff_window >= 120000ULL) ? 14u : 10u;
    }
}

static void freehand_calib_reserve(
    const freehand_auto_calib_input_t *input,
    uint64_t eff_window,
    freehand_auto_calib_report_t *rep
)
{
    uint64_t min_res = (eff_window >= 8192ULL) ? 1024ULL : 512ULL;
    uint64_t max_res = eff_window / 3ULL;
    uint64_t auto_res = eff_window / 5ULL;

    if (max_res > 16384ULL) {
        max_res = 16384ULL;
    }
    if (max_res < min_res) {
        max_res = min_res;
    }
    auto_res = freehand_clamp_u64(auto_res, (max_res < 2048ULL) ? max_res : 2048ULL, max_res);
    rep->min_safe_reserve_tokens = min_res;

    if (input->requested_reserve == 0u) {
        rep->synced_reserve_tokens = auto_res;
        rep->safeguard_flags |= (uint32_t)FREEHAND_CALIB_FLAG_ZERO_HEADROOM_FIXED;
    } else if (input->requested_reserve < min_res) {
        rep->synced_reserve_tokens = min_res;
        rep->safeguard_flags |= (uint32_t)FREEHAND_CALIB_FLAG_ZERO_HEADROOM_FIXED;
    } else if (input->requested_reserve > max_res) {
        rep->synced_reserve_tokens = max_res;
        rep->safeguard_flags |= (uint32_t)FREEHAND_CALIB_FLAG_HEADROOM_EXCESSIVE_CLAMPED;
    } else {
        rep->synced_reserve_tokens = input->requested_reserve;
    }
}

static void freehand_calib_threshold(
    const freehand_auto_calib_input_t *input,
    uint64_t eff_window,
    freehand_auto_calib_report_t *rep
)
{
    uint64_t auto_thr = (eff_window > rep->synced_reserve_tokens)
        ? (eff_window - rep->synced_reserve_tokens)
        : ((eff_window > 1024ULL) ? (eff_window / 2ULL) : eff_window);
    uint64_t min_thr = eff_window / 4ULL;

    if (min_thr < 2048ULL) {
        min_thr = (auto_thr < 2048ULL) ? auto_thr : 2048ULL;
    }
    if (input->requested_threshold == 0u) {
        rep->synced_threshold_tokens = auto_thr;
    } else if ((input->requested_threshold < min_thr) && (min_thr < auto_thr)) {
        rep->synced_threshold_tokens = min_thr;
        rep->safeguard_flags |= (uint32_t)FREEHAND_CALIB_FLAG_THRESHOLD_LOW_CLAMPED;
    } else if (input->requested_threshold > auto_thr) {
        rep->synced_threshold_tokens = auto_thr;
        rep->safeguard_flags |= (uint32_t)FREEHAND_CALIB_FLAG_EFFECTIVE_CAP_APPLIED;
    } else {
        rep->synced_threshold_tokens = input->requested_threshold;
    }
}

static void freehand_calib_keep_recent(
    const freehand_auto_calib_input_t *input,
    freehand_auto_calib_report_t *rep
)
{
    uint64_t max_rec = (rep->synced_threshold_tokens * 40ULL) / 100ULL;
    uint64_t auto_rec = (rep->synced_threshold_tokens * 30ULL) / 100ULL;

    if (max_rec > 60000ULL) {
        max_rec = 60000ULL;
    }
    if (max_rec < 512ULL) {
        max_rec = 512ULL;
    }
    auto_rec = freehand_clamp_u64(auto_rec, 512ULL, (max_rec < 20000ULL) ? max_rec : 20000ULL);
    if (input->requested_keep_recent == 0u) {
        rep->synced_keep_recent_tokens = auto_rec;
        rep->safeguard_flags |= (uint32_t)FREEHAND_CALIB_FLAG_ZERO_KEEP_RECENT_FIXED;
    } else if (input->requested_keep_recent > max_rec) {
        rep->synced_keep_recent_tokens = max_rec;
        rep->safeguard_flags |= (uint32_t)FREEHAND_CALIB_FLAG_KEEP_RECENT_CLAMPED;
    } else if (input->requested_keep_recent < 512ULL) {
        rep->synced_keep_recent_tokens = 512ULL;
        rep->safeguard_flags |= (uint32_t)FREEHAND_CALIB_FLAG_ZERO_KEEP_RECENT_FIXED;
    } else {
        rep->synced_keep_recent_tokens = input->requested_keep_recent;
    }
}

static void freehand_calib_l1_budget(
    const freehand_auto_calib_input_t *input,
    uint64_t window,
    uint64_t eff_window,
    freehand_auto_calib_report_t *rep
)
{
    uint64_t util_pct = (rep->recommended_spider_preset_id == (uint32_t)FREEHAND_SPIDER_PRESET_STRICT)
        ? 72ULL : 78ULL;
    uint64_t auto_l1 = (eff_window * util_pct) / 100ULL;

    if (auto_l1 < 2048ULL) {
        auto_l1 = (eff_window < 2048ULL) ? eff_window : 2048ULL;
    }
    if (input->explicit_l1_budget > 0u) {
        if (input->explicit_l1_budget > window) {
            rep->synced_l1_budget_tokens = window;
            rep->safeguard_flags |= (uint32_t)FREEHAND_CALIB_FLAG_L1_CLAMPED_TO_WINDOW;
        } else {
            rep->synced_l1_budget_tokens = freehand_clamp_u64(input->explicit_l1_budget, 512ULL, window);
        }
    } else {
        rep->synced_l1_budget_tokens = auto_l1;
    }
}

freehand_status_t freehand_calibrate_auto_profile(
    const freehand_auto_calib_input_t *input,
    freehand_auto_calib_report_t *report_out
)
{
    uint64_t window = 32768ULL;
    uint32_t rec_cap = 50u;
    uint32_t active_cap = 50u;
    uint64_t eff_window = 0u;
    uint64_t hw_safe = 0u;

    if ((input == NULL) || (report_out == NULL)
            || (input->struct_size != (uint32_t)sizeof(freehand_auto_calib_input_t))
            || (report_out->struct_size != (uint32_t)sizeof(freehand_auto_calib_report_t))) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_zero_memory(report_out, sizeof(*report_out), sizeof(*report_out));
    report_out->struct_size = (uint32_t)sizeof(freehand_auto_calib_report_t);
    if (input->window_tokens > 0u) {
        window = freehand_clamp_u64(input->window_tokens, 2048ULL, 2000000ULL);
    }
    rec_cap = (window >= 524288ULL) ? 40u : 50u;
    active_cap = ((input->effective_cap_percent >= 25u) && (input->effective_cap_percent <= 100u))
        ? input->effective_cap_percent
        : rec_cap;
    eff_window = (window / 100ULL) * (uint64_t)active_cap
        + ((window % 100ULL) * (uint64_t)active_cap) / 100ULL;
    if (eff_window < 2048ULL) {
        eff_window = (window < 2048ULL) ? window : 2048ULL;
    }
    hw_safe = freehand_resolve_hw_safe_window(input->ram_total_bytes, input->vram_total_bytes, window);
    if ((hw_safe > 0u) && (window > (hw_safe * 2ULL))) {
        report_out->safeguard_flags |= (uint32_t)FREEHAND_CALIB_FLAG_VRAM_WINDOW_OVERSIZED;
    }
    if (active_cap < 100u) {
        report_out->safeguard_flags |= (uint32_t)FREEHAND_CALIB_FLAG_EFFECTIVE_CAP_APPLIED;
    }
    report_out->recommended_effective_cap_pct = rec_cap;
    report_out->effective_window_tokens = eff_window;
    report_out->hardware_safe_window_tokens = hw_safe;
    freehand_calib_select_spider_tier(eff_window, input->is_compact_model, report_out);
    freehand_calib_l1_budget(input, window, eff_window, report_out);
    freehand_calib_reserve(input, eff_window, report_out);
    freehand_calib_threshold(input, eff_window, report_out);
    freehand_calib_keep_recent(input, report_out);
    return FREEHAND_STATUS_OK;
}
