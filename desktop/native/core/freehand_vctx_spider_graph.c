/**
 * @file desktop/native/core/freehand_vctx_spider_graph.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements deterministic Top-4 Spider Web edge construction and strict pre-traversal graph
 *   invariant validation across up to 4,096 Virtual Context pages in pure ISO C99.
 *
 * @role        native-core-vctx-spider-graph
 * @invariants  zero OS headers | zero heap | zero self-loops | bounded O(N*W) | <= 55 NLOC/fn
 * @connects    freehand_vctx_spider_graph.h -> this -> freehand_vctx_pager.c & ABI v3
 * @depends
 *   - freehand_vctx_spider_graph.h: graph declarations.
 *   - freehand_checked_math.h: saturating Q15 arithmetic.
 *   - freehand_vctx_bloom.h: Q15 Bloom overlap helper.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suites 9, 10)
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_vctx_spider_graph.h"

#include <stdbool.h>

#include "freehand_checked_math.h"
#include "freehand_vctx_bloom.h"

freehand_vctx_status_t freehand_vctx_validate_spider_graph(
    const freehand_vctx_page_t *pages,
    uint32_t page_count
) {
    /* Page table scan index. */
    uint32_t page_index = 0u;
    /* Outgoing edge slot index. */
    uint32_t edge_index = 0u;

    if (page_count > (uint32_t)FREEHAND_VCTX_MAX_PAGES) {
        return FREEHAND_VCTX_ERR_RANGE;
    }
    if ((page_count > 0u) && (pages == NULL)) {
        return FREEHAND_VCTX_ERR_NULL;
    }
    for (page_index = 0u; page_index < page_count; page_index += 1u) {
        const freehand_vctx_page_t *page = &pages[page_index];
        uint32_t expected_id = page_index + 1u;
        if (page->page_id != expected_id) {
            return FREEHAND_VCTX_ERR_BAD_GRAPH;
        }
        if (page->base_importance_q15 > (uint16_t)FREEHAND_Q15_ONE) {
            return FREEHAND_VCTX_ERR_RANGE;
        }
        for (edge_index = 0u; edge_index < (uint32_t)FREEHAND_VCTX_SPIDER_DEGREE; edge_index += 1u) {
            uint32_t target_id = page->spider_target_id[edge_index];
            uint16_t weight_q15 = page->spider_weight_q15[edge_index];
            if (weight_q15 > (uint16_t)FREEHAND_Q15_ONE) {
                return FREEHAND_VCTX_ERR_BAD_GRAPH;
            }
            if ((target_id != 0u) && ((target_id == expected_id) || (target_id > page_count))) {
                return FREEHAND_VCTX_ERR_BAD_GRAPH;
            }
        }
    }
    return FREEHAND_VCTX_OK;
}

static uint16_t freehand_vctx_compute_edge_weight(
    const freehand_vctx_page_t *source_page,
    const freehand_vctx_page_t *target_page,
    uint32_t index_distance,
    uint16_t temperature_q15,
    uint16_t symbol_weight_q15
) {
    /* Zero-intersection short-circuit skips popcount + 64-bit Q15 division on disjoint pairs. */
    uint16_t symbol_q15 = ((source_page->symbol_bloom_u64 & target_page->symbol_bloom_u64) != 0u)
        ? freehand_vctx_bloom_overlap_q15(source_page->symbol_bloom_u64, target_page->symbol_bloom_u64)
        : 0u;
    uint16_t keyword_q15 = ((source_page->keyword_bloom_u64 & target_page->keyword_bloom_u64) != 0u)
        ? freehand_vctx_bloom_overlap_q15(source_page->keyword_bloom_u64, target_page->keyword_bloom_u64)
        : 0u;
    /* Combined semantic overlap in Q15. */
    uint16_t semantic_q15 = 0u;
    /* Small causal proximity bonus when semantically related or immediately adjacent. */
    uint32_t boosted_q15 = 0u;
    /* Squared sharpened edge weight for low-temperature strict mode. */
    uint16_t sharpened_q15 = 0u;
    /* Sharpness blend weight derived from inverse temperature. */
    uint16_t sharpness_q15 = 0u;

    if ((source_page->symbol_bloom_u64 != 0u) && (target_page->symbol_bloom_u64 != 0u)) {
        semantic_q15 = freehand_q15_blend_u16(symbol_q15, keyword_q15, symbol_weight_q15);
    } else {
        semantic_q15 = keyword_q15;
    }
    boosted_q15 = (uint32_t)semantic_q15;
    if (index_distance == 1u) {
        boosted_q15 += 4915u;
    } else if ((index_distance <= 4u) && (semantic_q15 > 0u)) {
        boosted_q15 += 2458u;
    }
    semantic_q15 = freehand_q15_clamp_u16(boosted_q15);
    if (semantic_q15 == 0u) {
        return 0u;
    }
    sharpened_q15 = freehand_q15_mul_u16(semantic_q15, semantic_q15);
    sharpness_q15 = (uint16_t)((uint32_t)FREEHAND_Q15_ONE
        - (uint32_t)freehand_q15_clamp_u16((uint32_t)temperature_q15));
    return freehand_q15_blend_u16(sharpened_q15, semantic_q15, sharpness_q15);
}

static void freehand_vctx_insert_top_edge(
    uint32_t top_ids[FREEHAND_VCTX_SPIDER_DEGREE],
    uint16_t top_weights[FREEHAND_VCTX_SPIDER_DEGREE],
    uint32_t candidate_id,
    uint16_t candidate_weight
) {
    /* Slot cursor for deterministic sorted insertion. */
    uint32_t slot = 0u;
    /* Shift cursor for moving weaker links down. */
    uint32_t shift_pos = 0u;

    if (candidate_weight == 0u) {
        return;
    }
    for (slot = 0u; slot < (uint32_t)FREEHAND_VCTX_SPIDER_DEGREE; slot += 1u) {
        bool stronger = candidate_weight > top_weights[slot];
        bool tie_smaller = (candidate_weight == top_weights[slot])
            && ((top_ids[slot] == 0u) || (candidate_id < top_ids[slot]));
        if (stronger || tie_smaller) {
            for (shift_pos = (uint32_t)FREEHAND_VCTX_SPIDER_DEGREE - 1u; shift_pos > slot; shift_pos -= 1u) {
                top_ids[shift_pos] = top_ids[shift_pos - 1u];
                top_weights[shift_pos] = top_weights[shift_pos - 1u];
            }
            top_ids[slot] = candidate_id;
            top_weights[slot] = candidate_weight;
            return;
        }
    }
}

static bool freehand_vctx_is_candidate_peer(
    uint32_t source_index,
    uint32_t peer_index,
    const freehand_vctx_page_t *peer_page
) {
    /* Symmetric distance between page positions. */
    uint32_t distance = (source_index > peer_index)
        ? (source_index - peer_index)
        : (peer_index - source_index);
    /* High-importance or pinned hub check. */
    uint32_t pin_mask = (uint32_t)FREEHAND_VCTX_FLAG_PINNED_BASE
        | (uint32_t)FREEHAND_VCTX_FLAG_USER_PINNED;

    if (distance == 0u) {
        return false;
    }
    if (distance <= (uint32_t)FREEHAND_VCTX_GRAPH_WINDOW) {
        return true;
    }
    if ((peer_page->flags & pin_mask) != 0u) {
        return true;
    }
    if (peer_page->base_importance_q15 >= 24576u) {
        return true;
    }
    return (peer_index % (uint32_t)FREEHAND_VCTX_HUB_STRIDE) == 0u;
}

static void freehand_vctx_wire_single_page(
    freehand_vctx_page_t *pages,
    uint32_t page_count,
    uint32_t source_index,
    uint16_t temperature_q15,
    uint16_t symbol_weight_q15
) {
    /* Temporary sorted Top-4 target IDs. */
    uint32_t top_ids[FREEHAND_VCTX_SPIDER_DEGREE] = {0u, 0u, 0u, 0u};
    /* Temporary sorted Top-4 Q15 edge weights. */
    uint16_t top_weights[FREEHAND_VCTX_SPIDER_DEGREE] = {0u, 0u, 0u, 0u};
    /* Peer scan index. */
    uint32_t peer_index = 0u;
    /* Slot copy index. */
    uint32_t slot = 0u;

    for (peer_index = 0u; peer_index < page_count; peer_index += 1u) {
        uint32_t distance = 0u;
        uint16_t weight_q15 = 0u;
        if (!freehand_vctx_is_candidate_peer(source_index, peer_index, &pages[peer_index])) {
            continue;
        }
        distance = (source_index > peer_index)
            ? (source_index - peer_index)
            : (peer_index - source_index);
        weight_q15 = freehand_vctx_compute_edge_weight(
            &pages[source_index],
            &pages[peer_index],
            distance,
            temperature_q15,
            symbol_weight_q15
        );
        freehand_vctx_insert_top_edge(top_ids, top_weights, pages[peer_index].page_id, weight_q15);
    }
    for (slot = 0u; slot < (uint32_t)FREEHAND_VCTX_SPIDER_DEGREE; slot += 1u) {
        pages[source_index].spider_target_id[slot] = top_ids[slot];
        pages[source_index].spider_weight_q15[slot] = top_weights[slot];
    }
}

freehand_vctx_status_t freehand_vctx_wire_spider_web(
    freehand_vctx_page_t *pages,
    uint32_t page_count,
    uint16_t temperature_q15,
    uint16_t symbol_weight_q15
) {
    /* Source page scan index. */
    uint32_t source_index = 0u;
    /* Effective clamped symbol weight. */
    uint16_t clamped_symbol_weight = freehand_q15_clamp_u16((uint32_t)symbol_weight_q15);

    if (page_count > (uint32_t)FREEHAND_VCTX_MAX_PAGES) {
        return FREEHAND_VCTX_ERR_RANGE;
    }
    if ((page_count > 0u) && (pages == NULL)) {
        return FREEHAND_VCTX_ERR_NULL;
    }
    for (source_index = 0u; source_index < page_count; source_index += 1u) {
        if (pages[source_index].page_id != (source_index + 1u)) {
            return FREEHAND_VCTX_ERR_BAD_GRAPH;
        }
    }
    for (source_index = 0u; source_index < page_count; source_index += 1u) {
        freehand_vctx_wire_single_page(
            pages, page_count, source_index, temperature_q15, clamped_symbol_weight
        );
    }
    return FREEHAND_VCTX_OK;
}
