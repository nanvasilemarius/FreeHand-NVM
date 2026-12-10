/**
 * @file desktop/native/core/freehand_resource_guard.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements FreeHand's canary-fenced pure ISO C99 system resource pressure classifier
 *   (RAM + GPU VRAM) enforcing deterministic 85% WARN and 95% CRITICAL FORCE-STOP boundaries
 *   with zero heap allocation, zero OS headers, zero recursion, and overflow-safe ratios.
 *
 * @role        native-core-resource-guard
 * @invariants  zero OS headers | zero heap | zero recursion | dual BSS canaries | <= 55 NLOC/fn
 * @connects    freehand_resource_guard.h -> this -> freehand_native_abi.c
 * @depends
 *   - freehand_resource_guard.h: sample/report structs and verdict enums.
 *   - freehand_memory_guard.h: dual 128-bit BSS canary fences and volatile scrub.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 12)
 * @abi         ISO C99 freestanding-compatible core (ABI v5)
 */

#include "freehand_resource_guard.h"

#include "freehand_memory_guard.h"

typedef struct freehand_resource_guard_bss {
    /* Front 128-bit canary fence. */
    freehand_canary_pair_t front_canary;
    /* Total evaluated samples since reset. */
    uint64_t total_samples;
    /* Total warning or critical samples since reset. */
    uint64_t total_warnings;
    /* Consecutive critical ticks observed. */
    uint32_t consecutive_critical_ticks;
    /* Explicit alignment padding. */
    uint32_t reserved_pad;
    /* Back 128-bit canary fence. */
    freehand_canary_pair_t back_canary;
} freehand_resource_guard_bss_t;

static freehand_resource_guard_bss_t g_resource_guard_bss;
static bool g_resource_guard_ready = false;

static bool freehand_resource_guard_ensure_bss(void) {
    if (!g_resource_guard_ready) {
        (void)freehand_zero_memory(&g_resource_guard_bss, sizeof(g_resource_guard_bss), sizeof(g_resource_guard_bss));
        (void)freehand_guard_canary_stamp(&g_resource_guard_bss.front_canary);
        (void)freehand_guard_canary_stamp(&g_resource_guard_bss.back_canary);
        g_resource_guard_ready = true;
    }
    return freehand_guard_canary_verify(&g_resource_guard_bss.front_canary)
        && freehand_guard_canary_verify(&g_resource_guard_bss.back_canary);
}

void freehand_reset_resource_guard(void) {
    (void)freehand_guard_zeroize_bytes(&g_resource_guard_bss, sizeof(g_resource_guard_bss));
    (void)freehand_guard_canary_stamp(&g_resource_guard_bss.front_canary);
    (void)freehand_guard_canary_stamp(&g_resource_guard_bss.back_canary);
    g_resource_guard_ready = true;
}

bool freehand_resource_guard_canaries_healthy(void) {
    if (!g_resource_guard_ready) {
        return true;
    }
    return freehand_guard_canary_verify(&g_resource_guard_bss.front_canary)
        && freehand_guard_canary_verify(&g_resource_guard_bss.back_canary);
}

static uint32_t freehand_resource_percent_tenths(uint64_t used_bytes, uint64_t total_bytes) {
    /* Overflow-safe ratio scaled to tenths of a percent [0..1000]. */
    uint64_t scaled = 0u;

    if ((total_bytes == 0u) || (used_bytes == 0u)) {
        return 0u;
    }
    if (used_bytes >= total_bytes) {
        return 1000u;
    }
    if (used_bytes <= (UINT64_MAX / 1000u)) {
        scaled = (used_bytes * 1000u) / total_bytes;
    } else {
        scaled = used_bytes / (total_bytes / 1000u);
    }
    return (scaled > 1000u) ? 1000u : (uint32_t)scaled;
}

static void freehand_resource_normalize_bounds(
    uint32_t raw_warn_tenths,
    uint32_t raw_crit_tenths,
    uint32_t *warn_out,
    uint32_t *crit_out
) {
    /* Resolved warning boundary in tenths of a percent. */
    uint32_t warn_val = (raw_warn_tenths == 0u) ? (uint32_t)FREEHAND_RES_WARN_DEFAULT_TENTHS : raw_warn_tenths;
    /* Resolved critical force-stop boundary in tenths of a percent. */
    uint32_t crit_val = (raw_crit_tenths == 0u) ? (uint32_t)FREEHAND_RES_CRITICAL_DEFAULT_TENTHS : raw_crit_tenths;

    if (warn_val < (uint32_t)FREEHAND_RES_MIN_WARN_TENTHS) {
        warn_val = (uint32_t)FREEHAND_RES_MIN_WARN_TENTHS;
    } else if (warn_val > (uint32_t)FREEHAND_RES_MAX_WARN_TENTHS) {
        warn_val = (uint32_t)FREEHAND_RES_MAX_WARN_TENTHS;
    }
    if (crit_val < (warn_val + 10u)) {
        crit_val = warn_val + 10u;
    }
    if (crit_val > (uint32_t)FREEHAND_RES_MAX_CRITICAL_TENTHS) {
        crit_val = (uint32_t)FREEHAND_RES_MAX_CRITICAL_TENTHS;
    }
    *warn_out = warn_val;
    *crit_out = crit_val;
}

static uint32_t freehand_resource_classify_flags(
    uint32_t ram_tenths,
    uint32_t vram_tenths,
    uint32_t warn_tenths,
    uint32_t crit_tenths,
    uint32_t *verdict_out
) {
    /* Bitmask of triggered resource domains. */
    uint32_t flags = (uint32_t)FREEHAND_RES_FLAG_NONE;
    /* Peak pressure across RAM and VRAM. */
    uint32_t peak = (ram_tenths >= vram_tenths) ? ram_tenths : vram_tenths;

    if (ram_tenths >= crit_tenths) {
        flags |= (uint32_t)FREEHAND_RES_FLAG_RAM_CRITICAL;
    } else if (ram_tenths >= warn_tenths) {
        flags |= (uint32_t)FREEHAND_RES_FLAG_RAM_WARN;
    }
    if (vram_tenths >= crit_tenths) {
        flags |= (uint32_t)FREEHAND_RES_FLAG_VRAM_CRITICAL;
    } else if (vram_tenths >= warn_tenths) {
        flags |= (uint32_t)FREEHAND_RES_FLAG_VRAM_WARN;
    }
    if (peak >= crit_tenths) {
        *verdict_out = (uint32_t)FREEHAND_RES_CRITICAL_STOP;
    } else if (peak >= warn_tenths) {
        *verdict_out = (uint32_t)FREEHAND_RES_WARN;
    } else {
        *verdict_out = (uint32_t)FREEHAND_RES_OK;
    }
    return flags;
}

freehand_status_t freehand_evaluate_resource_guard(
    const freehand_resource_sample_t *sample,
    freehand_resource_report_t *report_out
) {
    /* Normalized thresholds. */
    uint32_t warn_tenths = 0u;
    uint32_t crit_tenths = 0u;
    /* Computed percentages in tenths. */
    uint32_t ram_tenths = 0u;
    uint32_t vram_tenths = 0u;
    uint32_t peak_tenths = 0u;
    /* Classification verdict and flags. */
    uint32_t verdict = (uint32_t)FREEHAND_RES_OK;
    uint32_t flags = (uint32_t)FREEHAND_RES_FLAG_NONE;

    if ((sample == NULL) || (report_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if ((sample->struct_size != (uint32_t)sizeof(freehand_resource_sample_t))
            || (report_out->struct_size != (uint32_t)sizeof(freehand_resource_report_t))) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (!freehand_resource_guard_ensure_bss()) {
        (void)freehand_guard_zeroize_bytes(&g_resource_guard_bss, sizeof(g_resource_guard_bss));
        report_out->verdict = (uint32_t)FREEHAND_RES_CRITICAL_STOP;
        report_out->trigger_flags = (uint32_t)FREEHAND_RES_FLAG_CANARY_FAULT;
        report_out->bss_canaries_ok = 0u;
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    freehand_resource_normalize_bounds(
        sample->warn_threshold_tenths, sample->critical_threshold_tenths, &warn_tenths, &crit_tenths
    );
    ram_tenths = freehand_resource_percent_tenths(sample->ram_used_bytes, sample->ram_total_bytes);
    vram_tenths = freehand_resource_percent_tenths(sample->vram_used_bytes, sample->vram_total_bytes);
    peak_tenths = (ram_tenths >= vram_tenths) ? ram_tenths : vram_tenths;
    flags = freehand_resource_classify_flags(ram_tenths, vram_tenths, warn_tenths, crit_tenths, &verdict);

    g_resource_guard_bss.total_samples += 1u;
    if (verdict == (uint32_t)FREEHAND_RES_CRITICAL_STOP) {
        g_resource_guard_bss.total_warnings += 1u;
        g_resource_guard_bss.consecutive_critical_ticks += 1u;
    } else if (verdict == (uint32_t)FREEHAND_RES_WARN) {
        g_resource_guard_bss.total_warnings += 1u;
        g_resource_guard_bss.consecutive_critical_ticks = 0u;
    } else {
        g_resource_guard_bss.consecutive_critical_ticks = 0u;
    }

    report_out->verdict = verdict;
    report_out->trigger_flags = flags;
    report_out->ram_used_tenths = ram_tenths;
    report_out->vram_used_tenths = vram_tenths;
    report_out->peak_pressure_tenths = peak_tenths;
    report_out->bss_canaries_ok = freehand_resource_guard_canaries_healthy() ? 1u : 0u;
    report_out->consecutive_critical_ticks = g_resource_guard_bss.consecutive_critical_ticks;
    report_out->total_samples = g_resource_guard_bss.total_samples;
    report_out->total_warnings = g_resource_guard_bss.total_warnings;
    return FREEHAND_STATUS_OK;
}
