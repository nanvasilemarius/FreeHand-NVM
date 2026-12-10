/**
 * @file desktop/native/core/freehand_vctx_reliable_path.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements iterative Q15 Maximum-Reliability Path relaxation across up to 4,096 Virtual
 *   Context pages using a dual-canary static BSS scratchpad (< 2 KB C stack, zero heap, zero
 *   recursion), hard hallucination cutoff pruning, and cycle-bounded parent-chain reconstruction.
 *
 * @role        native-core-vctx-reliable-path
 * @invariants  zero heap | zero recursion | dual 64-bit BSS canaries | pure Q15 | <= 55 NLOC/fn
 * @connects    freehand_vctx_reliable_path.h -> this -> freehand_vctx_pager.c
 * @depends
 *   - freehand_vctx_reliable_path.h: solver declarations.
 *   - freehand_checked_math.h: saturating Q15 arithmetic.
 *   - freehand_memory_guard.h: dual BSS canary & volatile zeroize guards.
 *   - freehand_vctx_bloom.h: Q15 query containment scoring.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 10)
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_vctx_reliable_path.h"

#include <stdbool.h>

#include "freehand_checked_math.h"
#include "freehand_memory_guard.h"
#include "freehand_vctx_bloom.h"

typedef struct freehand_vctx_path_scratchpad {
    /* Front 128-bit canary fence guarding against underflow writes. */
    freehand_canary_pair_t front_canary;
    /* Current best cumulative reliability per page in Q15 (0..32768). */
    uint16_t best_rel_q15[FREEHAND_VCTX_MAX_PAGES];
    /* Next-hop double buffer ensuring deterministic synchronous relaxation. */
    uint16_t next_rel_q15[FREEHAND_VCTX_MAX_PAGES];
    /* Current 1-based causal parent page ID (0 = root/seed). */
    uint32_t best_parent_id[FREEHAND_VCTX_MAX_PAGES];
    /* Next-hop 1-based causal parent page ID. */
    uint32_t next_parent_id[FREEHAND_VCTX_MAX_PAGES];
    /* Back 128-bit canary fence guarding against overflow writes. */
    freehand_canary_pair_t back_canary;
} freehand_vctx_path_scratchpad_t;

static freehand_vctx_path_scratchpad_t g_vctx_path_scratchpad;
static bool g_vctx_scratchpad_initialized = false;

static void freehand_vctx_scratchpad_prepare(uint32_t page_count) {
    /* Reset cursor. */
    uint32_t index = 0u;

    if (!g_vctx_scratchpad_initialized) {
        (void)freehand_guard_canary_stamp(&g_vctx_path_scratchpad.front_canary);
        (void)freehand_guard_canary_stamp(&g_vctx_path_scratchpad.back_canary);
        g_vctx_scratchpad_initialized = true;
    }
    for (index = 0u; index < page_count; index += 1u) {
        g_vctx_path_scratchpad.best_rel_q15[index] = 0u;
        g_vctx_path_scratchpad.next_rel_q15[index] = 0u;
        g_vctx_path_scratchpad.best_parent_id[index] = 0u;
        g_vctx_path_scratchpad.next_parent_id[index] = 0u;
    }
}

bool freehand_vctx_path_scratchpad_healthy(void) {
    if (!g_vctx_scratchpad_initialized) {
        return true;
    }
    return freehand_guard_canary_verify(&g_vctx_path_scratchpad.front_canary)
        && freehand_guard_canary_verify(&g_vctx_path_scratchpad.back_canary);
}

static uint16_t freehand_vctx_compute_seed_reliability(
    const freehand_vctx_page_t *page,
    const freehand_vctx_spider_config_t *config
) {
    /* Query has code-symbol signature. */
    bool has_sym_query = config->query_symbol_bloom_u64 != 0u;
    /* Query has prose-keyword signature. */
    bool has_kw_query = config->query_keyword_bloom_u64 != 0u;
    /* Symbol containment score in Q15. */
    uint16_t sym_q15 = 0u;
    /* Keyword containment score in Q15. */
    uint16_t kw_q15 = 0u;

    if (!has_sym_query && !has_kw_query) {
        return freehand_q15_clamp_u16((uint32_t)page->base_importance_q15);
    }
    if (has_sym_query) {
        sym_q15 = freehand_vctx_bloom_containment_q15(
            config->query_symbol_bloom_u64, page->symbol_bloom_u64
        );
    }
    if (has_kw_query) {
        kw_q15 = freehand_vctx_bloom_containment_q15(
            config->query_keyword_bloom_u64, page->keyword_bloom_u64
        );
    }
    if (has_sym_query && has_kw_query) {
        return freehand_q15_blend_u16(sym_q15, kw_q15, config->symbol_weight_q15);
    }
    return has_sym_query ? sym_q15 : kw_q15;
}

static bool freehand_vctx_relax_one_hop(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    uint16_t min_reliability_q15,
    uint16_t hop_decay_q15,
    uint32_t *pruned_edges_io
) {
    /* Source page scan index. */
    uint32_t src_idx = 0u;
    /* Outgoing link index. */
    uint32_t link_idx = 0u;
    /* Tracks whether any destination page improved its cumulative reliability. */
    bool improved_any = false;

    for (src_idx = 0u; src_idx < page_count; src_idx += 1u) {
        g_vctx_path_scratchpad.next_rel_q15[src_idx] = g_vctx_path_scratchpad.best_rel_q15[src_idx];
        g_vctx_path_scratchpad.next_parent_id[src_idx] = g_vctx_path_scratchpad.best_parent_id[src_idx];
    }
    for (src_idx = 0u; src_idx < page_count; src_idx += 1u) {
        uint16_t src_rel = g_vctx_path_scratchpad.best_rel_q15[src_idx];
        if ((src_rel == 0u) || (src_rel < min_reliability_q15)) {
            continue;
        }
        for (link_idx = 0u; link_idx < (uint32_t)FREEHAND_VCTX_SPIDER_DEGREE; link_idx += 1u) {
            uint32_t target_id = pages[src_idx].spider_target_id[link_idx];
            uint16_t edge_q15 = pages[src_idx].spider_weight_q15[link_idx];
            uint16_t step_q15 = 0u;
            uint16_t cand_rel = 0u;
            uint32_t dst_idx = 0u;
            if ((target_id == 0u) || (target_id > page_count) || (edge_q15 == 0u)) {
                continue;
            }
            dst_idx = target_id - 1u;
            step_q15 = freehand_q15_mul_u16(edge_q15, hop_decay_q15);
            cand_rel = freehand_q15_mul_u16(src_rel, step_q15);
            if (cand_rel < min_reliability_q15) {
                *pruned_edges_io = freehand_saturating_add_u32(*pruned_edges_io, 1u);
                continue;
            }
            if (cand_rel > g_vctx_path_scratchpad.next_rel_q15[dst_idx]) {
                g_vctx_path_scratchpad.next_rel_q15[dst_idx] = cand_rel;
                g_vctx_path_scratchpad.next_parent_id[dst_idx] = pages[src_idx].page_id;
                improved_any = true;
            }
        }
    }
    for (src_idx = 0u; src_idx < page_count; src_idx += 1u) {
        g_vctx_path_scratchpad.best_rel_q15[src_idx] = g_vctx_path_scratchpad.next_rel_q15[src_idx];
        g_vctx_path_scratchpad.best_parent_id[src_idx] = g_vctx_path_scratchpad.next_parent_id[src_idx];
    }
    return improved_any;
}

static void freehand_vctx_seed_and_export(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    const freehand_vctx_spider_config_t *config,
    uint16_t min_rel_q15,
    uint16_t decay_q15,
    uint32_t max_hops,
    uint16_t *reliability_out_q15,
    uint32_t *parent_id_out,
    freehand_vctx_path_stats_t *stats_out
) {
    /* Loop indices. */
    uint32_t page_index = 0u;
    uint32_t hop_index = 0u;

    for (page_index = 0u; page_index < page_count; page_index += 1u) {
        uint16_t seed_q15 = freehand_vctx_compute_seed_reliability(&pages[page_index], config);
        if (seed_q15 >= min_rel_q15) {
            g_vctx_path_scratchpad.best_rel_q15[page_index] = seed_q15;
        }
    }
    for (hop_index = 1u; hop_index <= max_hops; hop_index += 1u) {
        bool improved = freehand_vctx_relax_one_hop(
            pages, page_count, min_rel_q15, decay_q15, &stats_out->pruned_weak_edges
        );
        stats_out->hops_executed = hop_index;
        if (!improved) {
            break;
        }
    }
    for (page_index = 0u; page_index < page_count; page_index += 1u) {
        uint16_t final_rel = g_vctx_path_scratchpad.best_rel_q15[page_index];
        reliability_out_q15[page_index] = final_rel;
        parent_id_out[page_index] = g_vctx_path_scratchpad.best_parent_id[page_index];
        if ((uint32_t)final_rel > stats_out->max_reliability_q15) {
            stats_out->max_reliability_q15 = (uint32_t)final_rel;
        }
    }
}

freehand_vctx_status_t freehand_vctx_solve_reliable_paths(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    const freehand_vctx_spider_config_t *config,
    uint16_t *reliability_out_q15,
    uint32_t *parent_id_out,
    freehand_vctx_path_stats_t *stats_out
) {
    /* Effective hop cap clamped to FREEHAND_VCTX_MAX_HOPS (3). */
    uint32_t max_hops = 0u;
    /* Clamped minimum reliability cutoff in Q15. */
    uint16_t min_rel_q15 = 0u;
    /* Clamped per-hop decay factor in Q15. */
    uint16_t decay_q15 = 0u;

    if ((config == NULL) || (stats_out == NULL)) {
        return FREEHAND_VCTX_ERR_NULL;
    }
    if (page_count > (uint32_t)FREEHAND_VCTX_MAX_PAGES) {
        return FREEHAND_VCTX_ERR_RANGE;
    }
    stats_out->pruned_weak_edges = 0u;
    stats_out->hops_executed = 0u;
    stats_out->max_reliability_q15 = 0u;
    if (page_count == 0u) {
        return FREEHAND_VCTX_OK;
    }
    if ((pages == NULL) || (reliability_out_q15 == NULL) || (parent_id_out == NULL)) {
        return FREEHAND_VCTX_ERR_NULL;
    }
    freehand_vctx_scratchpad_prepare(page_count);
    if (!freehand_vctx_path_scratchpad_healthy()) {
        (void)freehand_guard_zeroize_bytes(&g_vctx_path_scratchpad, sizeof(g_vctx_path_scratchpad));
        g_vctx_scratchpad_initialized = false;
        return FREEHAND_VCTX_ERR_CORRUPT_CANARY;
    }
    max_hops = (config->max_hops > (uint32_t)FREEHAND_VCTX_MAX_HOPS)
        ? (uint32_t)FREEHAND_VCTX_MAX_HOPS
        : config->max_hops;
    min_rel_q15 = freehand_q15_clamp_u16((uint32_t)config->min_reliability_q15);
    decay_q15 = (config->hop_decay_q15 == 0u)
        ? (uint16_t)27853u
        : freehand_q15_clamp_u16((uint32_t)config->hop_decay_q15);
    freehand_vctx_seed_and_export(
        pages, page_count, config, min_rel_q15, decay_q15, max_hops,
        reliability_out_q15, parent_id_out, stats_out
    );
    if (!freehand_vctx_path_scratchpad_healthy()) {
        (void)freehand_guard_zeroize_bytes(&g_vctx_path_scratchpad, sizeof(g_vctx_path_scratchpad));
        g_vctx_scratchpad_initialized = false;
        return FREEHAND_VCTX_ERR_CORRUPT_CANARY;
    }
    return FREEHAND_VCTX_OK;
}

uint32_t freehand_vctx_trace_parent_chain(
    const uint32_t *parent_id_table,
    uint32_t page_count,
    uint32_t start_index,
    uint32_t chain_indices_out[FREEHAND_VCTX_MAX_HOPS + 1u]
) {
    /* Number of unique page indices emitted into chain_indices_out. */
    uint32_t chain_len = 0u;
    /* Current 0-based page index while walking ancestors. */
    uint32_t cursor = start_index;
    /* Hard step bound preventing infinite loop on any cyclic table. */
    uint32_t step = 0u;

    if ((parent_id_table == NULL) || (chain_indices_out == NULL) || (start_index >= page_count)) {
        return 0u;
    }
    for (step = 0u; step <= (uint32_t)FREEHAND_VCTX_MAX_HOPS; step += 1u) {
        uint32_t parent_id = 0u;
        uint32_t check_idx = 0u;
        bool already_seen = false;
        for (check_idx = 0u; check_idx < chain_len; check_idx += 1u) {
            if (chain_indices_out[check_idx] == cursor) {
                already_seen = true;
                break;
            }
        }
        if (already_seen) {
            break;
        }
        chain_indices_out[chain_len] = cursor;
        chain_len += 1u;
        parent_id = parent_id_table[cursor];
        if ((parent_id == 0u) || (parent_id > page_count)) {
            break;
        }
        cursor = parent_id - 1u;
    }
    return chain_len;
}
