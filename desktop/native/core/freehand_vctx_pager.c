/**
 * @file desktop/native/core/freehand_vctx_pager.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements FreeHand's 3-Layer Virtual Context Pager in pure ISO C99: validates ABI struct
 *   sizes and disjoint buffers, solves Q15 Maximum-Reliability Spider Paths, stages pinned +
 *   recent + reliable causal chains within any L1 GPU/Cloud budget, and produces u64 telemetry.
 *
 * @role        native-core-vctx-pager
 * @invariants  zero heap | zero recursion | canary-fenced BSS parent table | <= 55 NLOC/fn
 * @connects    freehand_vctx_pager.h -> this -> freehand_native_abi.c
 * @depends
 *   - freehand_vctx_pager.h: pager entry declaration.
 *   - freehand_checked_math.h: overflow-safe u64 accounting and tenths-percent ratio.
 *   - freehand_memory_guard.h: disjoint buffer & BSS canary verification.
 *   - freehand_vctx_reliable_path.h: iterative Max-Reliability solver and parent tracer.
 *   - freehand_vctx_spider_graph.h: pre-traversal graph validator.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 10)
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_vctx_pager.h"

#include <stdbool.h>

#include "freehand_checked_math.h"
#include "freehand_memory_guard.h"
#include "freehand_vctx_reliable_path.h"
#include "freehand_vctx_spider_graph.h"

typedef struct freehand_vctx_pager_bss {
    /* Front canary sentinel. */
    freehand_canary_pair_t front_canary;
    /* 1-based causal parent table populated by the reliable path solver. */
    uint32_t parent_id[FREEHAND_VCTX_MAX_PAGES];
    /* Tracks pages already attempted for branch staging during greedy packing. */
    uint8_t evaluated[FREEHAND_VCTX_MAX_PAGES];
    /* Back canary sentinel. */
    freehand_canary_pair_t back_canary;
} freehand_vctx_pager_bss_t;

static freehand_vctx_pager_bss_t g_vctx_pager_bss;
static bool g_vctx_pager_bss_ready = false;

static bool freehand_vctx_pager_bss_prepare(uint32_t page_count) {
    /* Reset index. */
    uint32_t idx = 0u;

    if (!g_vctx_pager_bss_ready) {
        (void)freehand_guard_canary_stamp(&g_vctx_pager_bss.front_canary);
        (void)freehand_guard_canary_stamp(&g_vctx_pager_bss.back_canary);
        g_vctx_pager_bss_ready = true;
    }
    if (!freehand_guard_canary_verify(&g_vctx_pager_bss.front_canary)
        || !freehand_guard_canary_verify(&g_vctx_pager_bss.back_canary)) {
        return false;
    }
    for (idx = 0u; idx < page_count; idx += 1u) {
        g_vctx_pager_bss.parent_id[idx] = 0u;
        g_vctx_pager_bss.evaluated[idx] = 0u;
    }
    return true;
}

static uint64_t freehand_vctx_stage_pinned_and_recent(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    const freehand_vctx_spider_config_t *config,
    uint8_t *stage_mask_out
) {
    /* Running L1 staged token counter. */
    uint64_t used_tokens = 0u;
    /* Pin flag bitmask. */
    uint32_t pin_mask = (uint32_t)FREEHAND_VCTX_FLAG_PINNED_BASE
        | (uint32_t)FREEHAND_VCTX_FLAG_USER_PINNED;
    /* Budget ceiling as u64. */
    uint64_t budget = (uint64_t)config->l1_budget_tokens;
    /* Loop index. */
    uint32_t idx = 0u;
    /* Tail window start index. */
    uint32_t recent_start = 0u;

    for (idx = 0u; idx < page_count; idx += 1u) {
        stage_mask_out[idx] = 0u;
        if ((pages[idx].flags & pin_mask) != 0u) {
            stage_mask_out[idx] = 1u;
            used_tokens = freehand_saturating_add_u64(used_tokens, (uint64_t)pages[idx].token_count);
        }
    }
    if ((config->keep_recent_turns > 0u) && (page_count > 0u)) {
        recent_start = (page_count > config->keep_recent_turns)
            ? (page_count - config->keep_recent_turns)
            : 0u;
        for (idx = page_count; idx > recent_start; idx -= 1u) {
            uint32_t cur = idx - 1u;
            uint64_t next_total = 0u;
            if (stage_mask_out[cur] != 0u) {
                continue;
            }
            next_total = freehand_saturating_add_u64(used_tokens, (uint64_t)pages[cur].token_count);
            if ((budget == 0u) || (next_total <= budget)) {
                stage_mask_out[cur] = 1u;
                used_tokens = next_total;
            }
        }
    }
    return used_tokens;
}

static bool freehand_vctx_pick_best_candidate(
    uint32_t page_count,
    uint16_t min_rel_q15,
    const uint8_t *stage_mask,
    const uint16_t *reliability_q15,
    uint32_t *best_index_out
) {
    /* Best candidate reliability found in this pass. */
    uint16_t best_rel = 0u;
    /* Best candidate 0-based index. */
    uint32_t best_idx = 0u;
    /* Found flag. */
    bool found = false;
    /* Scan index. */
    uint32_t idx = 0u;

    for (idx = 0u; idx < page_count; idx += 1u) {
        if ((stage_mask[idx] != 0u) || (g_vctx_pager_bss.evaluated[idx] != 0u)) {
            continue;
        }
        if (reliability_q15[idx] < min_rel_q15) {
            continue;
        }
        if (!found || (reliability_q15[idx] > best_rel)) {
            best_rel = reliability_q15[idx];
            best_idx = idx;
            found = true;
        }
    }
    if (found) {
        *best_index_out = best_idx;
    }
    return found;
}

static uint64_t freehand_vctx_pack_reliable_chains(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    const freehand_vctx_spider_config_t *config,
    uint64_t initial_tokens,
    uint8_t *stage_mask_out,
    const uint16_t *reliability_q15
) {
    /* Running L1 token consumption. */
    uint64_t used_tokens = initial_tokens;
    /* Effective L1 token budget. */
    uint64_t budget = (uint64_t)config->l1_budget_tokens;
    /* Hard cutoff in Q15. */
    uint16_t min_rel = freehand_q15_clamp_u16((uint32_t)config->min_reliability_q15);
    /* Outer bounded greedy pass counter. */
    uint32_t pass = 0u;

    for (pass = 0u; pass < page_count; pass += 1u) {
        uint32_t best_idx = 0u;
        uint32_t chain[FREEHAND_VCTX_MAX_HOPS + 1u] = {0u, 0u, 0u, 0u};
        uint32_t chain_len = 0u;
        uint32_t chain_pos = 0u;
        uint64_t chain_cost = 0u;
        if (!freehand_vctx_pick_best_candidate(page_count, min_rel, stage_mask_out, reliability_q15, &best_idx)) {
            break;
        }
        g_vctx_pager_bss.evaluated[best_idx] = 1u;
        chain_len = freehand_vctx_trace_parent_chain(
            g_vctx_pager_bss.parent_id, page_count, best_idx, chain
        );
        for (chain_pos = 0u; chain_pos < chain_len; chain_pos += 1u) {
            uint32_t node_idx = chain[chain_pos];
            if (stage_mask_out[node_idx] == 0u) {
                chain_cost = freehand_saturating_add_u64(chain_cost, (uint64_t)pages[node_idx].token_count);
            }
        }
        if ((budget == 0u) || (freehand_saturating_add_u64(used_tokens, chain_cost) <= budget)) {
            for (chain_pos = 0u; chain_pos < chain_len; chain_pos += 1u) {
                uint32_t node_idx = chain[chain_pos];
                if (stage_mask_out[node_idx] == 0u) {
                    stage_mask_out[node_idx] = 1u;
                    used_tokens = freehand_saturating_add_u64(used_tokens, (uint64_t)pages[node_idx].token_count);
                }
            }
        }
    }
    return used_tokens;
}

static void freehand_vctx_fill_pager_report(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    const uint8_t *stage_mask,
    const freehand_vctx_path_stats_t *path_stats,
    freehand_vctx_spider_report_t *report_out
) {
    /* Scan index. */
    uint32_t idx = 0u;
    /* Aggregated counters. */
    uint64_t total_tokens = 0u;
    uint64_t staged_tokens = 0u;
    uint32_t staged_pages = 0u;

    for (idx = 0u; idx < page_count; idx += 1u) {
        uint64_t page_tok = (uint64_t)pages[idx].token_count;
        total_tokens = freehand_saturating_add_u64(total_tokens, page_tok);
        if (stage_mask[idx] != 0u) {
            staged_tokens = freehand_saturating_add_u64(staged_tokens, page_tok);
            staged_pages += 1u;
        }
    }
    report_out->struct_size = (uint32_t)sizeof(freehand_vctx_spider_report_t);
    report_out->total_pages = page_count;
    report_out->staged_pages = staged_pages;
    report_out->paged_out_pages = page_count - staged_pages;
    report_out->pruned_weak_edges = path_stats->pruned_weak_edges;
    report_out->spider_hops_executed = path_stats->hops_executed;
    report_out->max_branch_reliability_q15 = path_stats->max_reliability_q15;
    report_out->virtual_total_tokens = total_tokens;
    report_out->staged_tokens = staged_tokens;
    report_out->paged_out_tokens = (total_tokens >= staged_tokens) ? (total_tokens - staged_tokens) : 0u;
    report_out->saved_percent_tenths = freehand_ratio_tenths_percent_u32(
        report_out->paged_out_tokens, total_tokens
    );
}

freehand_vctx_status_t freehand_vctx_select_spider_bridge(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    const freehand_vctx_spider_config_t *config,
    uint8_t *stage_mask_out,
    uint16_t *reliability_out_q15,
    freehand_vctx_spider_report_t *report_out
) {
    /* Solver diagnostics. */
    freehand_vctx_path_stats_t path_stats = {0u, 0u, 0u};
    /* Intermediate status. */
    freehand_vctx_status_t status = FREEHAND_VCTX_OK;
    /* Tokens consumed after pinned+recent pass. */
    uint64_t used_tokens = 0u;

    if ((config == NULL) || (report_out == NULL)) {
        return FREEHAND_VCTX_ERR_NULL;
    }
    if ((config->struct_size != (uint32_t)sizeof(freehand_vctx_spider_config_t))
        || (report_out->struct_size != (uint32_t)sizeof(freehand_vctx_spider_report_t))) {
        return FREEHAND_VCTX_ERR_RANGE;
    }
    status = freehand_vctx_validate_spider_graph(pages, page_count);
    if (status != FREEHAND_VCTX_OK) {
        return status;
    }
    if ((page_count > 0u) && ((stage_mask_out == NULL) || (reliability_out_q15 == NULL))) {
        return FREEHAND_VCTX_ERR_NULL;
    }
    if ((page_count > 0u) && !freehand_guard_ranges_disjoint(
            stage_mask_out, (size_t)page_count, reliability_out_q15, (size_t)page_count * sizeof(uint16_t))) {
        return FREEHAND_VCTX_ERR_OVERLAP;
    }
    if (!freehand_vctx_pager_bss_prepare(page_count)) {
        (void)freehand_guard_zeroize_bytes(&g_vctx_pager_bss, sizeof(g_vctx_pager_bss));
        g_vctx_pager_bss_ready = false;
        return FREEHAND_VCTX_ERR_CORRUPT_CANARY;
    }
    status = freehand_vctx_solve_reliable_paths(
        pages, page_count, config, reliability_out_q15, g_vctx_pager_bss.parent_id, &path_stats
    );
    if (status != FREEHAND_VCTX_OK) {
        return status;
    }
    used_tokens = freehand_vctx_stage_pinned_and_recent(pages, page_count, config, stage_mask_out);
    (void)freehand_vctx_pack_reliable_chains(
        pages, page_count, config, used_tokens, stage_mask_out, reliability_out_q15
    );
    if (!freehand_guard_canary_verify(&g_vctx_pager_bss.front_canary)
        || !freehand_guard_canary_verify(&g_vctx_pager_bss.back_canary)) {
        return FREEHAND_VCTX_ERR_CORRUPT_CANARY;
    }
    freehand_vctx_fill_pager_report(pages, page_count, stage_mask_out, &path_stats, report_out);
    return FREEHAND_VCTX_OK;
}
