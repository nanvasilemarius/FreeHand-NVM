/**
 * @file desktop/native/core/freehand_resource_guard.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Pure ISO C99 freestanding hardware-adaptive system resource guard (RAM, GPU VRAM,
 *   and OS Pagefile/Commit Charge) auto-calibrating across all hardware tiers (from
 *   8 GB DDR3 / 4 GB VRAM / CPU-only up to 64-128 GB+ DDR5 / Multi-GPU / Spark) with
 *   combined WDDM paging freeze detection, sustained multi-tick debounce, and dual
 *   128-bit BSS canary fences.
 *
 * @role        native-core-resource-guard
 * @invariants  zero OS headers | zero heap | zero recursion | dual BSS canaries | <= 55 NLOC/fn
 * @connects    freehand_native_abi.h -> this -> freehand_resource_guard.c
 * @depends
 *   - stdbool.h, stddef.h, stdint.h
 *   - freehand_safe_memory.h: freehand_status_t
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 12)
 * @abi         ISO C99 freestanding-compatible core (ABI v6)
 */

#ifndef FREEHAND_RESOURCE_GUARD_H
#define FREEHAND_RESOURCE_GUARD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freehand_safe_memory.h"

enum {
    FREEHAND_RES_MIN_WARN_TENTHS = 500u,
    FREEHAND_RES_MAX_WARN_TENTHS = 960u,
    FREEHAND_RES_MAX_CRITICAL_TENTHS = 995u,
    FREEHAND_RES_MIN_DEBOUNCE_TICKS = 1u,
    FREEHAND_RES_MAX_DEBOUNCE_TICKS = 15u
};

typedef enum freehand_resource_verdict {
    FREEHAND_RES_OK = 0u,
    FREEHAND_RES_WARN = 1u,
    FREEHAND_RES_CRITICAL_STOP = 2u
} freehand_resource_verdict_t;

typedef enum freehand_resource_flags {
    FREEHAND_RES_FLAG_NONE = 0u,
    FREEHAND_RES_FLAG_RAM_WARN = 1u,
    FREEHAND_RES_FLAG_RAM_CRITICAL = 2u,
    FREEHAND_RES_FLAG_VRAM_WARN = 4u,
    FREEHAND_RES_FLAG_VRAM_CRITICAL = 8u,
    FREEHAND_RES_FLAG_CANARY_FAULT = 16u,
    FREEHAND_RES_FLAG_COMBINED_CRIT = 32u,
    FREEHAND_RES_FLAG_COMMIT_CRIT = 64u,
    FREEHAND_RES_FLAG_DEBOUNCING = 128u
} freehand_resource_flags_t;

typedef struct freehand_resource_sample {
    uint32_t struct_size;
    uint32_t ram_warn_tenths;
    uint32_t ram_critical_tenths;
    uint32_t vram_warn_tenths;
    uint32_t vram_critical_tenths;
    uint32_t debounce_ticks;
    uint32_t cpu_percent_tenths;
    uint32_t reserved_pad;
    uint64_t ram_used_bytes;
    uint64_t ram_total_bytes;
    uint64_t vram_used_bytes;
    uint64_t vram_total_bytes;
    uint64_t commit_used_bytes;
    uint64_t commit_total_bytes;
} freehand_resource_sample_t;

typedef struct freehand_resource_report {
    uint32_t struct_size;
    uint32_t verdict;
    uint32_t trigger_flags;
    uint32_t ram_used_tenths;
    uint32_t vram_used_tenths;
    uint32_t commit_used_tenths;
    uint32_t peak_pressure_tenths;
    uint32_t bss_canaries_ok;
    uint32_t consecutive_critical_ticks;
    uint32_t eff_ram_warn_tenths;
    uint32_t eff_ram_crit_tenths;
    uint32_t eff_vram_warn_tenths;
    uint32_t eff_vram_crit_tenths;
    uint32_t eff_debounce_ticks;
    uint32_t hardware_tier_id;
    uint32_t raw_critical_active;
    uint64_t total_samples;
    uint64_t total_warnings;
} freehand_resource_report_t;

typedef char freehand_resource_sample_size_check[
    (sizeof(freehand_resource_sample_t) == 80u) ? 1 : -1
];
typedef char freehand_resource_report_size_check[
    (sizeof(freehand_resource_report_t) == 80u) ? 1 : -1
];

freehand_status_t freehand_evaluate_resource_guard(
    const freehand_resource_sample_t *sample,
    freehand_resource_report_t *report_out
);

void freehand_reset_resource_guard(void);

bool freehand_resource_guard_canaries_healthy(void);

#endif /* FREEHAND_RESOURCE_GUARD_H */
