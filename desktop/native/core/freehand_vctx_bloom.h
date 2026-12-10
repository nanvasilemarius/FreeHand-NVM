/**
 * @file desktop/native/core/freehand_vctx_bloom.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares bounded, unsigned-byte dual 64-bit Bloom filters (Keyword Bloom + Code Symbol Bloom),
 *   FNV-64a hashing, branchless SWAR 64-bit popcount, and Q15 Dice/Jaccard overlap scoring for
 *   FreeHand's 3-Layer Virtual Context MMU.
 *
 * @role        native-core-vctx-bloom
 * @invariants  zero OS headers | zero heap | uint8_t-only char ops (STR37-C) | bounded scan cap
 * @connects    freehand_vctx_types.h, freehand_checked_math.h -> this -> spider graph & ABI v3
 * @depends
 *   - <stddef.h>: portable size_t length.
 *   - <stdint.h>: exact-width unsigned integer types.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suites 8, 9, 10)
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_CORE_VCTX_BLOOM_H
#define FREEHAND_NATIVE_CORE_VCTX_BLOOM_H

#include <stddef.h>
#include <stdint.h>

/**
 * Computes canonical 64-bit FNV-1a digest over raw bytes (returns 0 on NULL or zero length).
 */
uint64_t freehand_vctx_fnv64a_bytes(const uint8_t *data_bytes, size_t byte_length);

/**
 * Computes a 64-bit natural-language keyword Bloom filter (bounded to FREEHAND_VCTX_MAX_SCAN_BYTES).
 */
uint64_t freehand_vctx_keyword_bloom_u64(const char *text_bytes, size_t byte_length);

/**
 * Computes a 64-bit code-symbol and file-path Bloom filter capturing snake_case, camelCase,
 * dotted attributes, and path segments separately from prose tokens.
 */
uint64_t freehand_vctx_symbol_bloom_u64(const char *text_bytes, size_t byte_length);

/**
 * Branchless SWAR 64-bit population count (returns 0..64).
 */
uint32_t freehand_vctx_popcount_u64(uint64_t bitmask_value);

/**
 * Computes deterministic Q15 overlap score (0..32768) between two 64-bit Bloom signatures
 * using Dice-Sorensen similarity: (2 * popcount(a & b)) / (popcount(a) + popcount(b)).
 */
uint16_t freehand_vctx_bloom_overlap_q15(uint64_t left_bloom_u64, uint64_t right_bloom_u64);

/**
 * Computes deterministic Q15 query-containment score: popcount(query & page) / popcount(query).
 */
uint16_t freehand_vctx_bloom_containment_q15(uint64_t query_bloom_u64, uint64_t page_bloom_u64);

#endif /* FREEHAND_NATIVE_CORE_VCTX_BLOOM_H */
