/**
 * @file desktop/native/core/freehand_vctx_reliable_path.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares FreeHand's iterative Q15 Maximum-Reliability Path (Viterbi / Widest-Path) Spider
 *   Chain solver with hard hallucination cutoff (< min_reliability_q15), dual-canary static BSS
 *   scratchpad isolation, and cycle-bounded parent-chain tracing.
 *
 * @role        native-core-vctx-reliable-path
 * @invariants  zero heap | zero recursion | dual 64-bit BSS canaries | max_hops <= 3 | pure Q15
 * @connects    freehand_vctx_types.h, freehand_memory_guard.h -> this -> freehand_vctx_pager.c
 * @depends
 *   - <stdint.h>: exact-width unsigned integers.
 *   - freehand_vctx_types.h: page descriptors, config, and fault status codes.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 10)
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_CORE_VCTX_RELIABLE_PATH_H
#define FREEHAND_NATIVE_CORE_VCTX_RELIABLE_PATH_H

#include <stdbool.h>
#include <stdint.h>

#include "freehand_vctx_types.h"

/**
 * Output summary produced by the iterative Maximum-Reliability Path solver.
 */
typedef struct freehand_vctx_path_stats {
    /* Number of weak Spider links pruned below config->min_reliability_q15. */
    uint32_t pruned_weak_edges;
    /* Actual relaxation hop rounds executed (0..FREEHAND_VCTX_MAX_HOPS). */
    uint32_t hops_executed;
    /* Highest cumulative Q15 reliability achieved across all pages. */
    uint32_t max_reliability_q15;
} freehand_vctx_path_stats_t;

/**
 * Runs bounded iterative Maximum-Reliability Path relaxation across pages[0..page_count-1].
 * Prioritizes highest cumulative path reliability over shorter weak hops and halts weak branches
 * strictly below config->min_reliability_q15. Writes per-page reliability and 1-based parent IDs.
 */
freehand_vctx_status_t freehand_vctx_solve_reliable_paths(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    const freehand_vctx_spider_config_t *config,
    uint16_t *reliability_out_q15,
    uint32_t *parent_id_out,
    freehand_vctx_path_stats_t *stats_out
);

/**
 * Traces the causal ancestor chain of start_index (0-based) into chain_indices_out (0-based),
 * strictly bounded to FREEHAND_VCTX_MAX_HOPS + 1u entries so cyclic parent tables cannot loop.
 */
uint32_t freehand_vctx_trace_parent_chain(
    const uint32_t *parent_id_table,
    uint32_t page_count,
    uint32_t start_index,
    uint32_t chain_indices_out[FREEHAND_VCTX_MAX_HOPS + 1u]
);

/**
 * Diagnostic hook verifying both front and back 64-bit BSS scratchpad canaries are intact.
 */
bool freehand_vctx_path_scratchpad_healthy(void);

#endif /* FREEHAND_NATIVE_CORE_VCTX_RELIABLE_PATH_H */
