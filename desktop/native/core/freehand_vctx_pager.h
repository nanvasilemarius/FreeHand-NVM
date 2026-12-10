/**
 * @file desktop/native/core/freehand_vctx_pager.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares FreeHand's top-level 3-Layer Virtual Context Pager (L1 GPU <-> L2 C99 Spider Buffer
 *   <-> L3 NVMe/SSD) that validates the Spider graph, solves Maximum-Reliability Paths, packs
 *   pinned + hot + reliable causal chains into any hardware/provider L1 budget in strict ascending
 *   order, and reports overflow-safe token savings.
 *
 * @role        native-core-vctx-pager
 * @invariants  zero heap | zero recursion | ascending KV-prefix order | checked u64 token accounting
 * @connects    freehand_vctx_spider_graph.h, freehand_vctx_reliable_path.h -> this -> ABI v3
 * @depends
 *   - <stdint.h>: exact-width unsigned integer types.
 *   - freehand_vctx_types.h: page, config, report, and fault status definitions.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 10)
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_CORE_VCTX_PAGER_H
#define FREEHAND_NATIVE_CORE_VCTX_PAGER_H

#include <stdint.h>

#include "freehand_vctx_types.h"

/**
 * Selects the optimal ascending L1 working-set mask from pages[0..page_count-1] by combining
 * pinned base/user pages, recent tail turns, and Maximum-Reliability Spider Chain branches within
 * config->l1_budget_tokens, populating stage_mask_out, reliability_out_q15, and report_out.
 */
freehand_vctx_status_t freehand_vctx_select_spider_bridge(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    const freehand_vctx_spider_config_t *config,
    uint8_t *stage_mask_out,
    uint16_t *reliability_out_q15,
    freehand_vctx_spider_report_t *report_out
);

#endif /* FREEHAND_NATIVE_CORE_VCTX_PAGER_H */
