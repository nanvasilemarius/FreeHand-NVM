/**
 * @file desktop/native/core/freehand_offline_stack.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Pure ISO C99 offline SSD/HDD flat-stack binary format (FHCS v1) with FNV-64 integrity
 *   checksumming, 64-bit keyword Bloom signatures, and strictly monotonic Smart Stack Selection
 *   for low-cost COLD-resume reloading without out-of-order context poisoning.
 *
 * @role        native-core-offline-stack
 * @invariants  zero OS headers | zero heap allocation | zero banned libc | deterministic little-endian
 * @connects    freehand_cache_stack.h -> this -> freehand_offline_stack.c & freehand_native_abi.c
 * @depends
 *   - freehand_cache_stack.h: flat stack capacity and stability tier enum.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_native_core_binding.py
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_OFFLINE_STACK_H
#define FREEHAND_NATIVE_OFFLINE_STACK_H

#include "freehand_cache_stack.h"

enum freehand_offline_stack_constants {
    FREEHAND_OFFLINE_STACK_VERSION = 1u,
    FREEHAND_OFFLINE_HEADER_BYTES = 24u,
    FREEHAND_OFFLINE_ENTRY_BYTES = 40u
};

typedef struct freehand_offline_stack_entry {
    /* Zero-based original frame index in the conversation transcript stack. */
    uint32_t frame_index;
    /* Estimated token count for this frame. */
    uint32_t token_count;
    /* Stability tier (0 = PINNED, 1 = HISTORY, 2 = VOLATILE). */
    uint32_t tier;
    /* Non-zero when raw tool output is already masked/archived on SSD. */
    uint32_t is_masked;
    /* Low 64 bits of cumulative prefix hash H[i]. */
    uint64_t prefix_hash_lo;
    /* High 64 bits of cumulative prefix hash H[i]. */
    uint64_t prefix_hash_hi;
    /* 64-bit keyword Bloom filter signature over terms in this frame. */
    uint64_t keyword_bloom_u64;
} freehand_offline_stack_entry_t;

typedef struct freehand_offline_stack {
    /* Ordered flat array of persisted offline stack entries. */
    freehand_offline_stack_entry_t entries[FREEHAND_CACHE_STACK_CAPACITY];
    /* Active entry count (0..FREEHAND_CACHE_STACK_CAPACITY). */
    uint32_t count;
} freehand_offline_stack_t;

typedef struct freehand_smart_select_report {
    /* Number of frames selected to remain full in active GPU context. */
    uint32_t selected_count;
    /* Number of middle history frames offloaded to 1-line SSD pointers. */
    uint32_t offloaded_count;
    /* Total tokens retained in active context after selection. */
    uint64_t selected_tokens;
    /* Total tokens saved by keeping unselected frames offline on SSD. */
    uint64_t offloaded_tokens;
} freehand_smart_select_report_t;

uint64_t freehand_compute_keyword_bloom_u64(
    const char *text_bytes,
    size_t text_length
);

freehand_status_t freehand_serialize_offline_stack(
    const freehand_offline_stack_t *stack,
    uint8_t *buffer_out,
    size_t buffer_capacity,
    size_t *bytes_written_out
);

freehand_status_t freehand_deserialize_offline_stack(
    const uint8_t *buffer_bytes,
    size_t buffer_length,
    freehand_offline_stack_t *stack_out
);

freehand_status_t freehand_smart_select_stack_frames(
    const freehand_offline_stack_t *stack,
    uint64_t query_bloom_u64,
    uint64_t token_budget,
    uint32_t keep_recent_frames,
    bool is_cache_hot,
    uint8_t *keep_mask_out,
    uint32_t keep_mask_capacity,
    freehand_smart_select_report_t *report_out
);

#endif /* FREEHAND_NATIVE_OFFLINE_STACK_H */
