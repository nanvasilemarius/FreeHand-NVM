/**
 * @file desktop/native/core/freehand_vctx_spider_graph.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares FreeHand's deterministic 4-link Spider Web graph builder and pre-traversal graph
 *   invariant validator over up to 4,096 Virtual Context pages in pure ISO C99.
 *
 * @role        native-core-vctx-spider-graph
 * @invariants  zero OS headers | zero heap | zero self-loops | deterministic tie-break | O(N*W)
 * @connects    freehand_vctx_types.h, freehand_vctx_bloom.h -> this -> reliable path & ABI v3
 * @depends
 *   - <stdint.h>: exact-width unsigned integers.
 *   - freehand_vctx_types.h: page descriptor and fault status contract.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suites 9, 10)
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_CORE_VCTX_SPIDER_GRAPH_H
#define FREEHAND_NATIVE_CORE_VCTX_SPIDER_GRAPH_H

#include <stdint.h>

#include "freehand_vctx_types.h"

/**
 * Audits pages[0..page_count-1] for dense 1-based IDs, zero self-loops, valid targets, and
 * in-range Q15 weights (<= 32768) before any Spider traversal runs.
 */
freehand_vctx_status_t freehand_vctx_validate_spider_graph(
    const freehand_vctx_page_t *pages,
    uint32_t page_count
);

/**
 * Deterministically wires each page's top-4 outgoing Spider links (spider_target_id[4],
 * spider_weight_q15[4]) from Symbol Bloom overlap, Keyword Bloom overlap, and causal proximity,
 * sharpened by inverse Q15 temperature. Bounded O(N * window) prevents O(N^2) DoS at 4,096 pages.
 */
freehand_vctx_status_t freehand_vctx_wire_spider_web(
    freehand_vctx_page_t *pages,
    uint32_t page_count,
    uint16_t temperature_q15,
    uint16_t symbol_weight_q15
);

#endif /* FREEHAND_NATIVE_CORE_VCTX_SPIDER_GRAPH_H */
