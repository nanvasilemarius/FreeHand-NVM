/**
 * @file desktop/native/core/freehand_vctx_types.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares the ABI-stable, padding-free C99 data structures, static bounds, status codes,
 *   and compile-time layout assertions for FreeHand's 3-Layer Virtual Context MMU (4,096 pages,
 *   ~2M-4M virtual tokens) and Maximum-Reliability Q15 Spider Chain Bridge.
 *
 * @role        native-core-vctx-contract
 * @invariants  zero OS headers | zero heap | padding-free 104B page record | compile-time asserts
 * @connects    <stdint.h>, freehand_checked_math.h -> this -> all freehand_vctx_* modules & ABI v3
 * @depends
 *   - <stddef.h>: portable size_t.
 *   - <stdint.h>: exact-width unsigned integer types.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suites 8, 9, 10)
 * @abi         ISO C99 freestanding-compatible core (ABI v3)
 */

#ifndef FREEHAND_NATIVE_CORE_VCTX_TYPES_H
#define FREEHAND_NATIVE_CORE_VCTX_TYPES_H

#include <stddef.h>
#include <stdint.h>

/**
 * Hard compile-time bounds for FreeHand's 3-Layer Virtual Context MMU.
 */
enum freehand_vctx_limits {
    FREEHAND_VCTX_MAX_PAGES = 4096u,
    FREEHAND_VCTX_SPIDER_DEGREE = 4u,
    FREEHAND_VCTX_MAX_HOPS = 3u,
    FREEHAND_VCTX_FORMAT_VERSION = 1u,
    FREEHAND_VCTX_HEADER_BYTES = 32u,
    FREEHAND_VCTX_RECORD_BYTES = 104u,
    FREEHAND_VCTX_CONFIG_BYTES = 40u,
    FREEHAND_VCTX_REPORT_BYTES = 56u,
    FREEHAND_VCTX_MAX_SCAN_BYTES = 262144u,
    FREEHAND_VCTX_GRAPH_WINDOW = 64u,
    FREEHAND_VCTX_HUB_STRIDE = 16u
};

/**
 * Explicit Virtual Context page flags indicating tier residence and pin protection.
 */
enum freehand_vctx_page_flags {
    FREEHAND_VCTX_FLAG_NONE = 0u,
    FREEHAND_VCTX_FLAG_PINNED_BASE = 1u,
    FREEHAND_VCTX_FLAG_USER_PINNED = 2u,
    FREEHAND_VCTX_FLAG_L1_GPU = 4u,
    FREEHAND_VCTX_FLAG_L2_RAM = 8u,
    FREEHAND_VCTX_FLAG_L3_SSD = 16u,
    FREEHAND_VCTX_FLAG_PAGED_OUT = 32u,
    FREEHAND_VCTX_FLAG_MICRO_OFFLOADED = 64u
};

/**
 * Granular fault status codes returned by Virtual Context MMU and Spider Chain operations.
 */
typedef enum freehand_vctx_status {
    FREEHAND_VCTX_OK = 0,
    FREEHAND_VCTX_ERR_NULL = 1,
    FREEHAND_VCTX_ERR_RANGE = 2,
    FREEHAND_VCTX_ERR_OVERFLOW = 3,
    FREEHAND_VCTX_ERR_BUFFER_SMALL = 4,
    FREEHAND_VCTX_ERR_CORRUPT_CRC = 5,
    FREEHAND_VCTX_ERR_CORRUPT_CANARY = 6,
    FREEHAND_VCTX_ERR_BAD_GRAPH = 7,
    FREEHAND_VCTX_ERR_TRUNCATED = 8,
    FREEHAND_VCTX_ERR_TRAILING_BYTES = 9,
    FREEHAND_VCTX_ERR_OVERLAP = 10
} freehand_vctx_status_t;

/**
 * Padding-free 104-byte Virtual Page descriptor indexed in L2 RAM and serialized to FHVC v1 on L3 SSD.
 */
typedef struct freehand_vctx_page {
    /* 1-based monotonic virtual page identifier (1..FREEHAND_VCTX_MAX_PAGES). */
    uint32_t page_id;
    /* Estimated token count stored in this virtual page. */
    uint32_t token_count;
    /* Stability tier (0 = pinned, 1 = history, 2 = volatile). */
    uint32_t tier;
    /* Bitmask of freehand_vctx_page_flags. */
    uint32_t flags;
    /* Low 64 bits of 128-bit content hash for exact L3 deduplication. */
    uint64_t content_hash_lo;
    /* High 64 bits of 128-bit content hash for exact L3 deduplication. */
    uint64_t content_hash_hi;
    /* 64-bit natural-language keyword Bloom signature. */
    uint64_t keyword_bloom_u64;
    /* 64-bit code-symbol and file-path Bloom signature. */
    uint64_t symbol_bloom_u64;
    /* Byte offset inside append-only L3 vctx_pages.dat for O(1) seek+read. */
    uint64_t payload_offset_u64;
    /* Exact byte length of payload inside L3 vctx_pages.dat. */
    uint32_t payload_bytes_u32;
    /* Monotonic LRU turn counter recording last L1/L2 access. */
    uint32_t last_access_turn;
    /* FNV-64 integrity checksum of the verbatim L3 payload bytes. */
    uint64_t payload_crc64;
    /* Fixed 4-link outgoing Spider Web adjacency target page IDs (0 = unused). */
    uint32_t spider_target_id[FREEHAND_VCTX_SPIDER_DEGREE];
    /* Q15 reliability weights (0..32768) paired with spider_target_id[0..3]. */
    uint16_t spider_weight_q15[FREEHAND_VCTX_SPIDER_DEGREE];
    /* Intrinsic page importance in Q15 (0..32768). */
    uint16_t base_importance_q15;
    /* Explicit zeroed alignment padding (must be 0 on wire). */
    uint16_t reserved_pad_0;
    /* Monotonic sync epoch counter guarding against stale/torn updates. */
    uint32_t sync_generation_u32;
} freehand_vctx_page_t;

/**
 * Padding-free 40-byte configuration structure for Maximum-Reliability Spider Bridge selection.
 */
typedef struct freehand_vctx_spider_config {
    /* Must equal sizeof(freehand_vctx_spider_config_t) == 40u. */
    uint32_t struct_size;
    /* Hardware/provider-adapted L1 physical token budget (e.g., 28k on 8GB GPU or 128k-1M on Spark/Cloud). */
    uint32_t l1_budget_tokens;
    /* Number of most-recent tail pages kept hot in L1 whenever budget permits. */
    uint32_t keep_recent_turns;
    /* Maximum Spider Chain hop depth clamped to [0u, FREEHAND_VCTX_MAX_HOPS]. */
    uint32_t max_hops;
    /* Hard hallucination cutoff in Q15 (0..32768); weaker branches stop propagating immediately. */
    uint16_t min_reliability_q15;
    /* Per-hop reliability decay factor in Q15 (0..32768), e.g., 27853u (~0.85). */
    uint16_t hop_decay_q15;
    /* Inverse-sharpness temperature parameter in Q15 (0..32768); lower = stricter selection. */
    uint16_t temperature_q15;
    /* Relative weight of Symbol Bloom vs Keyword Bloom in Q15 (0..32768), e.g., 21299u (0.65). */
    uint16_t symbol_weight_q15;
    /* Query natural-language keyword Bloom filter signature. */
    uint64_t query_keyword_bloom_u64;
    /* Query code-symbol / file-path Bloom filter signature. */
    uint64_t query_symbol_bloom_u64;
} freehand_vctx_spider_config_t;

/**
 * Padding-free 56-byte diagnostic report produced by the 3-Layer Virtual Context Pager.
 */
typedef struct freehand_vctx_spider_report {
    /* Must equal sizeof(freehand_vctx_spider_report_t) == 56u. */
    uint32_t struct_size;
    /* Total virtual pages evaluated across L1 + L2 + L3. */
    uint32_t total_pages;
    /* Number of pages staged into L1 physical GPU window. */
    uint32_t staged_pages;
    /* Number of pages remaining paged-out on L3 NVMe/SSD. */
    uint32_t paged_out_pages;
    /* Total weak Spider edges cut off below min_reliability_q15. */
    uint32_t pruned_weak_edges;
    /* Actual relaxation hops performed (0..FREEHAND_VCTX_MAX_HOPS). */
    uint32_t spider_hops_executed;
    /* Integer tenths of a percent of virtual tokens saved from L1 (0..1000 = 0.0%..100.0%). */
    uint32_t saved_percent_tenths;
    /* Peak cumulative branch reliability achieved in Q15 (0..32768). */
    uint32_t max_branch_reliability_q15;
    /* Sum of all virtual page tokens across the full session (checked u64). */
    uint64_t virtual_total_tokens;
    /* Sum of tokens staged into L1 physical window (checked u64). */
    uint64_t staged_tokens;
    /* Sum of tokens remaining paged out on L3 NVMe/SSD (checked u64). */
    uint64_t paged_out_tokens;
} freehand_vctx_spider_report_t;

/* Compile-time ABI layout guards preventing struct-padding drift across compilers/architectures. */
typedef char freehand_vctx_page_size_assert[
    (sizeof(freehand_vctx_page_t) == (size_t)FREEHAND_VCTX_RECORD_BYTES) ? 1 : -1
];
typedef char freehand_vctx_config_size_assert[
    (sizeof(freehand_vctx_spider_config_t) == (size_t)FREEHAND_VCTX_CONFIG_BYTES) ? 1 : -1
];
typedef char freehand_vctx_report_size_assert[
    (sizeof(freehand_vctx_spider_report_t) == (size_t)FREEHAND_VCTX_REPORT_BYTES) ? 1 : -1
];

#endif /* FREEHAND_NATIVE_CORE_VCTX_TYPES_H */
