/**
 * @file desktop/native/core/freehand_resource_guard.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements FreeHand's canary-fenced pure ISO C99 hardware-adaptive system resource
 *   guard across all RAM tiers (<=8 GiB DDR3 up to 64-128 GiB+ DDR5) and GPU VRAM tiers
 *   (CPU-only, <=6 GiB, <=12 GiB, <=24 GiB, >24 GiB) with combined WDDM freeze detection
 *   and sustained multi-tick debounce.
 *
 * @role        native-core-resource-guard
 * @invariants  zero OS headers | zero heap | zero recursion | dual BSS canaries | <= 55 NLOC/fn
 * @connects    freehand_resource_guard.h -> this -> freehand_native_abi.c
 * @depends
 *   - freehand_resource_guard.h: sample/report structs and verdict enums.
 *   - freehand_memory_guard.h: dual 128-bit BSS canary fences and volatile scrub.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 12)
 * @abi         ISO C99 freestanding-compatible core (ABI v6)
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

typedef struct freehand_resource_profile {
    uint32_t ram_warn_tenths;
    uint32_t ram_crit_tenths;
    uint32_t commit_crit_tenths;
    uint32_t vram_warn_tenths;
    uint32_t vram_crit_tenths;
    uint32_t combined_vram_tenths;
    uint32_t debounce_ticks;
    uint32_t hardware_tier_id;
} freehand_resource_profile_t;

static freehand_resource_guard_bss_t g_resource_guard_bss;
static bool g_resource_guard_ready = false;

static const uint64_t FREEHAND_GIB = 1073741824ULL;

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

static uint32_t freehand_clamp_u32(uint32_t val, uint32_t lo, uint32_t hi) {
    if (val < lo) {
        return lo;
    }
    return (val > hi) ? hi : val;
}

static void freehand_resource_resolve_ram_tier(uint64_t ram_total, freehand_resource_profile_t *prof, uint32_t *tier) {
    if ((ram_total > 0u) && (ram_total <= (8ULL * FREEHAND_GIB))) {
        *tier = 0u;
        prof->ram_warn_tenths = 780u;
        prof->ram_crit_tenths = 900u;
        prof->commit_crit_tenths = 920u;
    } else if (ram_total <= (16ULL * FREEHAND_GIB)) {
        *tier = 1u;
        prof->ram_warn_tenths = 850u;
        prof->ram_crit_tenths = 950u;
        prof->commit_crit_tenths = 950u;
    } else if (ram_total <= (32ULL * FREEHAND_GIB)) {
        *tier = 2u;
        prof->ram_warn_tenths = 880u;
        prof->ram_crit_tenths = 960u;
        prof->commit_crit_tenths = 960u;
    } else {
        *tier = 3u;
        prof->ram_warn_tenths = 900u;
        prof->ram_crit_tenths = 970u;
        prof->commit_crit_tenths = 970u;
    }
}

static void freehand_resource_resolve_vram_tier(uint64_t vram_total, freehand_resource_profile_t *prof, uint32_t *tier) {
    if (vram_total == 0u) {
        *tier = 0u;
        prof->vram_warn_tenths = 0u;
        prof->vram_crit_tenths = 0u;
        prof->combined_vram_tenths = 0u;
        prof->debounce_ticks = 2u;
    } else if (vram_total <= (6ULL * FREEHAND_GIB)) {
        *tier = 1u;
        prof->vram_warn_tenths = 850u;
        prof->vram_crit_tenths = 970u;
        prof->combined_vram_tenths = 920u;
        prof->debounce_ticks = 2u;
    } else if (vram_total <= (12ULL * FREEHAND_GIB)) {
        *tier = 2u;
        prof->vram_warn_tenths = 900u;
        prof->vram_crit_tenths = 990u;
        prof->combined_vram_tenths = 950u;
        prof->debounce_ticks = 3u;
    } else if (vram_total <= (24ULL * FREEHAND_GIB)) {
        *tier = 3u;
        prof->vram_warn_tenths = 920u;
        prof->vram_crit_tenths = 990u;
        prof->combined_vram_tenths = 960u;
        prof->debounce_ticks = 3u;
    } else {
        *tier = 4u;
        prof->vram_warn_tenths = 940u;
        prof->vram_crit_tenths = 995u;
        prof->combined_vram_tenths = 970u;
        prof->debounce_ticks = 4u;
    }
}

static void freehand_resource_enforce_warn_below_crit(uint32_t *warn_t, uint32_t *crit_t) {
    if (*warn_t >= *crit_t) {
        if ((*warn_t + 10u) <= (uint32_t)FREEHAND_RES_MAX_CRITICAL_TENTHS) {
            *crit_t = *warn_t + 10u;
        } else {
            *crit_t = (uint32_t)FREEHAND_RES_MAX_CRITICAL_TENTHS;
            *warn_t = *crit_t - 10u;
        }
    }
}

static void freehand_resource_resolve_profile(
    const freehand_resource_sample_t *sample,
    freehand_resource_profile_t *prof
) {
    uint32_t ram_tier = 1u;
    uint32_t vram_tier = 0u;

    freehand_resource_resolve_ram_tier(sample->ram_total_bytes, prof, &ram_tier);
    freehand_resource_resolve_vram_tier(sample->vram_total_bytes, prof, &vram_tier);
    prof->hardware_tier_id = (ram_tier << 4u) | vram_tier;

    if (sample->ram_warn_tenths > 0u) {
        prof->ram_warn_tenths = freehand_clamp_u32(
            sample->ram_warn_tenths, FREEHAND_RES_MIN_WARN_TENTHS, FREEHAND_RES_MAX_WARN_TENTHS
        );
    }
    if (sample->ram_critical_tenths > 0u) {
        prof->ram_crit_tenths = freehand_clamp_u32(
            sample->ram_critical_tenths, prof->ram_warn_tenths + 10u, FREEHAND_RES_MAX_CRITICAL_TENTHS
        );
    }
    freehand_resource_enforce_warn_below_crit(&prof->ram_warn_tenths, &prof->ram_crit_tenths);
    if ((sample->vram_total_bytes > 0u) && (sample->vram_warn_tenths > 0u)) {
        prof->vram_warn_tenths = freehand_clamp_u32(
            sample->vram_warn_tenths, FREEHAND_RES_MIN_WARN_TENTHS, FREEHAND_RES_MAX_WARN_TENTHS
        );
    }
    if ((sample->vram_total_bytes > 0u) && (sample->vram_critical_tenths > 0u)) {
        prof->vram_crit_tenths = freehand_clamp_u32(
            sample->vram_critical_tenths, prof->vram_warn_tenths + 10u, FREEHAND_RES_MAX_CRITICAL_TENTHS
        );
    }
    if (sample->vram_total_bytes > 0u) {
        freehand_resource_enforce_warn_below_crit(&prof->vram_warn_tenths, &prof->vram_crit_tenths);
    }
    if (sample->debounce_ticks > 0u) {
        prof->debounce_ticks = freehand_clamp_u32(
            sample->debounce_ticks, FREEHAND_RES_MIN_DEBOUNCE_TICKS, FREEHAND_RES_MAX_DEBOUNCE_TICKS
        );
    }
}

static uint32_t freehand_resource_classify(
    const freehand_resource_profile_t *prof,
    uint32_t ram_t,
    uint32_t vram_t,
    uint32_t commit_t,
    bool has_vram,
    bool *raw_crit_out,
    bool *any_warn_out
) {
    uint32_t flags = (uint32_t)FREEHAND_RES_FLAG_NONE;
    bool crit = false;
    bool warn = false;

    if (ram_t >= prof->ram_crit_tenths) {
        flags |= (uint32_t)FREEHAND_RES_FLAG_RAM_CRITICAL;
        crit = true;
    } else if (ram_t >= prof->ram_warn_tenths) {
        flags |= (uint32_t)FREEHAND_RES_FLAG_RAM_WARN;
        warn = true;
    }
    if (has_vram) {
        if (vram_t >= prof->vram_crit_tenths) {
            flags |= (uint32_t)FREEHAND_RES_FLAG_VRAM_CRITICAL;
            crit = true;
        } else if (vram_t >= prof->vram_warn_tenths) {
            flags |= (uint32_t)FREEHAND_RES_FLAG_VRAM_WARN;
            warn = true;
        }
        if ((vram_t >= prof->combined_vram_tenths) && (ram_t >= prof->ram_warn_tenths)) {
            flags |= (uint32_t)FREEHAND_RES_FLAG_COMBINED_CRIT;
            crit = true;
        }
    }
    if ((commit_t >= prof->commit_crit_tenths) && (ram_t >= prof->ram_warn_tenths)) {
        flags |= (uint32_t)FREEHAND_RES_FLAG_COMMIT_CRIT;
        crit = true;
    }
    *raw_crit_out = crit;
    *any_warn_out = warn;
    return flags;
}

static void freehand_resource_fill_report(
    const freehand_resource_profile_t *prof,
    uint32_t verdict,
    uint32_t flags,
    uint32_t ram_t,
    uint32_t vram_t,
    uint32_t commit_t,
    bool raw_crit,
    freehand_resource_report_t *report_out
) {
    report_out->verdict = verdict;
    report_out->trigger_flags = flags;
    report_out->ram_used_tenths = ram_t;
    report_out->vram_used_tenths = vram_t;
    report_out->commit_used_tenths = commit_t;
    report_out->peak_pressure_tenths = (ram_t >= vram_t) ? ram_t : vram_t;
    report_out->bss_canaries_ok = freehand_resource_guard_canaries_healthy() ? 1u : 0u;
    report_out->consecutive_critical_ticks = g_resource_guard_bss.consecutive_critical_ticks;
    report_out->eff_ram_warn_tenths = prof->ram_warn_tenths;
    report_out->eff_ram_crit_tenths = prof->ram_crit_tenths;
    report_out->eff_vram_warn_tenths = prof->vram_warn_tenths;
    report_out->eff_vram_crit_tenths = prof->vram_crit_tenths;
    report_out->eff_debounce_ticks = prof->debounce_ticks;
    report_out->hardware_tier_id = prof->hardware_tier_id;
    report_out->raw_critical_active = raw_crit ? 1u : 0u;
    report_out->total_samples = g_resource_guard_bss.total_samples;
    report_out->total_warnings = g_resource_guard_bss.total_warnings;
}

freehand_status_t freehand_evaluate_resource_guard(
    const freehand_resource_sample_t *sample,
    freehand_resource_report_t *report_out
) {
    freehand_resource_profile_t prof;
    uint32_t ram_t = 0u;
    uint32_t vram_t = 0u;
    uint32_t commit_t = 0u;
    uint32_t flags = 0u;
    uint32_t verdict = (uint32_t)FREEHAND_RES_OK;
    bool raw_crit = false;
    bool any_warn = false;

    if ((sample == NULL) || (report_out == NULL)
            || (sample->struct_size != (uint32_t)sizeof(freehand_resource_sample_t))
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
    freehand_resource_resolve_profile(sample, &prof);
    ram_t = freehand_resource_percent_tenths(sample->ram_used_bytes, sample->ram_total_bytes);
    vram_t = freehand_resource_percent_tenths(sample->vram_used_bytes, sample->vram_total_bytes);
    commit_t = freehand_resource_percent_tenths(sample->commit_used_bytes, sample->commit_total_bytes);
    flags = freehand_resource_classify(
        &prof, ram_t, vram_t, commit_t, (sample->vram_total_bytes > 0u), &raw_crit, &any_warn
    );

    g_resource_guard_bss.total_samples += 1u;
    if (raw_crit) {
        g_resource_guard_bss.total_warnings += 1u;
        g_resource_guard_bss.consecutive_critical_ticks += 1u;
        verdict = (g_resource_guard_bss.consecutive_critical_ticks >= prof.debounce_ticks)
            ? (uint32_t)FREEHAND_RES_CRITICAL_STOP
            : (uint32_t)FREEHAND_RES_WARN;
        if (verdict == (uint32_t)FREEHAND_RES_WARN) {
            flags |= (uint32_t)FREEHAND_RES_FLAG_DEBOUNCING;
        }
    } else {
        g_resource_guard_bss.consecutive_critical_ticks = 0u;
        if (any_warn) {
            g_resource_guard_bss.total_warnings += 1u;
            verdict = (uint32_t)FREEHAND_RES_WARN;
        }
    }
    freehand_resource_fill_report(&prof, verdict, flags, ram_t, vram_t, commit_t, raw_crit, report_out);
    return FREEHAND_STATUS_OK;
}
