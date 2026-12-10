/**
 * @file desktop/native/core/freehand_ssd_bridge.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares FreeHand's content-addressed Key-Value SSD Block Index (FHBI v1), FNV-64 payload
 *   integrity verifier, O(1)/bounded key lookups, and monotonic SSD-to-GPU Pre-Buffer Staging
 *   Planner in pure ISO C99.
 *
 * @role        native-core-ssd-bridge
 * @invariants  zero OS headers | zero heap allocation | zero banned libc | padding-free 80-byte keys
 * @connects    freehand_safe_memory.h, freehand_cache_stack.h -> this -> freehand_native_abi.h
 * @depends
 *   - freehand_safe_memory.h: status codes and zero-memory primitive.
 *   - freehand_cache_stack.h: stack capacity constants.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_ssd_prebuffer_bridge.py
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_SSD_BRIDGE_H
#define FREEHAND_SSD_BRIDGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freehand_cache_stack.h"
#include "freehand_safe_memory.h"

enum freehand_ssd_bridge_constants {
    FREEHAND_SSD_INDEX_VERSION = 1u,
    FREEHAND_SSD_HEADER_BYTES = 24u,
    FREEHAND_SSD_KEY_RECORD_BYTES = 80u
};

enum freehand_ssd_block_flags {
    FREEHAND_SSD_FLAG_NONE = 0u,
    FREEHAND_SSD_FLAG_PINNED_BASE = 1u,
    FREEHAND_SSD_FLAG_USER_PINNED = 2u,
    FREEHAND_SSD_FLAG_HOT_CLONED = 4u,
    FREEHAND_SSD_FLAG_BRIDGED_TO_GPU = 8u,
    FREEHAND_SSD_FLAG_ARCHIVED_ON_SSD = 16u
};

typedef struct freehand_ssd_block_key {
    /* 1-based monotonic block identifier (1..FREEHAND_CACHE_STACK_CAPACITY). */
    uint32_t block_id;
    /* Estimated token count for this block. */
    uint32_t token_count;
    /* Stability tier (0 = pinned, 1 = history, 2 = volatile). */
    uint32_t tier;
    /* Bitmask of freehand_ssd_block_flags. */
    uint32_t flags;
    /* Low 64 bits of 128-bit content hash for deduplication and exact sync. */
    uint64_t content_hash_lo;
    /* High 64 bits of 128-bit content hash for deduplication and exact sync. */
    uint64_t content_hash_hi;
    /* Low 64 bits of 128-bit cumulative prefix hash for GPU KV-slot matching. */
    uint64_t prefix_hash_lo;
    /* High 64 bits of 128-bit cumulative prefix hash for GPU KV-slot matching. */
    uint64_t prefix_hash_hi;
    /* 64-bit keyword Bloom filter signature for fast O(1) bitwise relevance scoring. */
    uint64_t keyword_bloom_u64;
    /* Byte offset inside append-only ssd_blocks.dat for O(1) seek+read retrieval. */
    uint64_t payload_offset_u64;
    /* Exact byte length of payload inside ssd_blocks.dat. */
    uint32_t payload_bytes_u32;
    /* Monotonic sync epoch when this block was cloned or verified. */
    uint32_t sync_generation_u32;
    /* FNV-64 integrity checksum of the payload bytes at payload_offset_u64. */
    uint64_t payload_crc64;
} freehand_ssd_block_key_t;

typedef char freehand_ssd_block_key_size_assert[
    (sizeof(freehand_ssd_block_key_t) == (size_t)FREEHAND_SSD_KEY_RECORD_BYTES) ? 1 : -1
];

typedef struct freehand_ssd_block_index {
    /* Number of valid key records in entries[0..count-1]. */
    uint32_t count;
    /* Monotonic index sync generation counter. */
    uint32_t sync_generation;
    /* Fixed-capacity ordered key table (zero dynamic allocation). */
    freehand_ssd_block_key_t entries[FREEHAND_CACHE_STACK_CAPACITY];
} freehand_ssd_block_index_t;

typedef struct freehand_prebuffer_plan_report {
    /* Number of blocks staged into the Pre-Buffer Bridge for GPU prefill. */
    uint32_t staged_count;
    /* Number of blocks left archived on SSD as 1-line pointers. */
    uint32_t archived_count;
    /* Estimated total tokens staged into GPU memory. */
    uint64_t staged_tokens;
    /* Estimated total tokens kept off GPU on SSD. */
    uint64_t archived_tokens;
    /* Cold-resume token savings percentage in tenths (0..1000). */
    uint32_t saved_percent_tenths;
    /* Explicit alignment padding reserved as zero. */
    uint32_t reserved_pad;
} freehand_prebuffer_plan_report_t;

uint64_t freehand_compute_payload_crc64(const uint8_t *payload_bytes, size_t payload_length);

freehand_status_t freehand_serialize_ssd_index(
    const freehand_ssd_block_index_t *index_table,
    uint8_t *buffer_out,
    size_t buffer_capacity,
    size_t *bytes_written_out
);

freehand_status_t freehand_deserialize_ssd_index(
    const uint8_t *buffer_bytes,
    size_t buffer_length,
    freehand_ssd_block_index_t *index_out
);

bool freehand_ssd_find_block_by_id(
    const freehand_ssd_block_index_t *index_table,
    uint32_t target_block_id,
    uint32_t *position_out
);

bool freehand_ssd_find_block_by_content_hash(
    const freehand_ssd_block_index_t *index_table,
    uint64_t content_hash_lo,
    uint64_t content_hash_hi,
    uint32_t *position_out
);

freehand_status_t freehand_plan_prebuffer_bridge(
    const freehand_ssd_block_index_t *index_table,
    uint64_t query_bloom_u64,
    uint64_t prebuffer_token_budget,
    uint32_t keep_recent_blocks,
    bool is_cache_hot,
    uint8_t *stage_mask_out,
    uint32_t stage_mask_capacity,
    freehand_prebuffer_plan_report_t *report_out
);

#endif /* FREEHAND_SSD_BRIDGE_H */
