/**
 * @file desktop/native/core/freehand_vctx_bloom.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements bounded dual 64-bit Bloom filters (Keyword Bloom + Code Symbol Bloom), canonical
 *   FNV-64a hashing, branchless SWAR popcount, and deterministic Q15 Bloom similarity scoring.
 *
 * @role        native-core-vctx-bloom
 * @invariants  zero OS headers | zero heap | uint8_t-only char classification | <= 55 NLOC/fn
 * @connects    freehand_vctx_bloom.h -> this -> spider graph, reliable path, index codec, ABI v3
 * @depends
 *   - freehand_vctx_bloom.h: Bloom and FNV-64a declarations.
 *   - freehand_vctx_types.h: FREEHAND_VCTX_MAX_SCAN_BYTES ceiling.
 *   - freehand_checked_math.h: overflow-safe Q15 ratio helper.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suites 8, 9, 10)
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_vctx_bloom.h"

#include <stdbool.h>

#include "freehand_checked_math.h"
#include "freehand_vctx_types.h"

static const uint64_t FREEHAND_VCTX_FNV64_OFFSET = 14695981039346656037ULL;
static const uint64_t FREEHAND_VCTX_FNV64_PRIME = 1099511628211ULL;

static uint8_t freehand_vctx_ascii_lower(uint8_t byte_value) {
    if ((byte_value >= (uint8_t)'A') && (byte_value <= (uint8_t)'Z')) {
        return (uint8_t)(byte_value + 32u);
    }
    return byte_value;
}

static bool freehand_vctx_is_keyword_char(uint8_t byte_value) {
    bool is_lower = (byte_value >= (uint8_t)'a') && (byte_value <= (uint8_t)'z');
    bool is_upper = (byte_value >= (uint8_t)'A') && (byte_value <= (uint8_t)'Z');
    bool is_digit = (byte_value >= (uint8_t)'0') && (byte_value <= (uint8_t)'9');
    return is_lower || is_upper || is_digit || (byte_value == (uint8_t)'_');
}

static bool freehand_vctx_is_symbol_char(uint8_t byte_value) {
    if (freehand_vctx_is_keyword_char(byte_value)) {
        return true;
    }
    return (byte_value == (uint8_t)'.')
        || (byte_value == (uint8_t)'/')
        || (byte_value == (uint8_t)'-')
        || (byte_value == (uint8_t)':');
}

static uint64_t freehand_vctx_bloom_stamp_hash(uint64_t token_hash) {
    /* Primary bit position derived from low 6 bits. */
    uint32_t first_bit = (uint32_t)(token_hash & 63u);
    /* Secondary bit position derived from shifted high bits for double hashing. */
    uint32_t second_bit = (uint32_t)((token_hash >> 17u) & 63u);
    return (1ULL << first_bit) | (1ULL << second_bit);
}

uint64_t freehand_vctx_fnv64a_bytes(const uint8_t *data_bytes, size_t byte_length) {
    /* Running FNV-1a 64-bit hash state. */
    uint64_t hash_state = FREEHAND_VCTX_FNV64_OFFSET;
    /* Byte iteration index. */
    size_t byte_index = 0u;

    if ((data_bytes == NULL) || (byte_length == 0u)) {
        return 0u;
    }
    for (byte_index = 0u; byte_index < byte_length; byte_index += 1u) {
        hash_state ^= (uint64_t)data_bytes[byte_index];
        hash_state *= FREEHAND_VCTX_FNV64_PRIME;
    }
    return hash_state;
}

uint64_t freehand_vctx_keyword_bloom_u64(const char *text_bytes, size_t byte_length) {
    /* Accumulated 64-bit Bloom signature. */
    uint64_t bloom_bits = 0u;
    /* Bounded scan limit preventing DoS on huge inputs. */
    size_t scan_limit = byte_length;
    /* Current scan index. */
    size_t scan_index = 0u;
    /* Running hash for the current word token. */
    uint64_t token_hash = FREEHAND_VCTX_FNV64_OFFSET;
    /* Length of the current word token. */
    size_t token_len = 0u;

    if ((text_bytes == NULL) || (byte_length == 0u)) {
        return 0u;
    }
    if (scan_limit > (size_t)FREEHAND_VCTX_MAX_SCAN_BYTES) {
        scan_limit = (size_t)FREEHAND_VCTX_MAX_SCAN_BYTES;
    }
    for (scan_index = 0u; scan_index <= scan_limit; scan_index += 1u) {
        uint8_t current_byte = (scan_index < scan_limit) ? (uint8_t)text_bytes[scan_index] : 0u;
        if ((scan_index < scan_limit) && freehand_vctx_is_keyword_char(current_byte)) {
            if (token_len < 64u) {
                token_hash ^= (uint64_t)freehand_vctx_ascii_lower(current_byte);
                token_hash *= FREEHAND_VCTX_FNV64_PRIME;
                token_len += 1u;
            }
        } else {
            if (token_len >= 3u) {
                bloom_bits |= freehand_vctx_bloom_stamp_hash(token_hash);
            }
            token_hash = FREEHAND_VCTX_FNV64_OFFSET;
            token_len = 0u;
        }
    }
    return bloom_bits;
}

static bool freehand_vctx_token_looks_symbolic(
    bool has_punctuation,
    bool has_upper_after_lower,
    bool has_digit,
    size_t token_len
) {
    if (token_len < 3u) {
        return false;
    }
    return has_punctuation || has_upper_after_lower || (has_digit && (token_len >= 4u));
}

typedef struct freehand_symbol_token_state {
    uint64_t token_hash;
    size_t token_len;
    bool has_punct;
    bool has_camel;
    bool has_digit;
    bool prev_lower;
} freehand_symbol_token_state_t;

static void freehand_vctx_symbol_feed_byte(freehand_symbol_token_state_t *state, uint8_t byte_val) {
    bool is_upper = (byte_val >= (uint8_t)'A') && (byte_val <= (uint8_t)'Z');
    bool is_lower = (byte_val >= (uint8_t)'a') && (byte_val <= (uint8_t)'z');
    if ((byte_val == (uint8_t)'_') || (byte_val == (uint8_t)'.') || (byte_val == (uint8_t)'/')) {
        state->has_punct = true;
    }
    if (state->prev_lower && is_upper) {
        state->has_camel = true;
    }
    if ((byte_val >= (uint8_t)'0') && (byte_val <= (uint8_t)'9')) {
        state->has_digit = true;
    }
    if (state->token_len < 96u) {
        state->token_hash ^= (uint64_t)freehand_vctx_ascii_lower(byte_val);
        state->token_hash *= FREEHAND_VCTX_FNV64_PRIME;
        state->token_len += 1u;
    }
    state->prev_lower = is_lower;
}

uint64_t freehand_vctx_symbol_bloom_u64(const char *text_bytes, size_t byte_length) {
    /* Accumulated 64-bit code-symbol Bloom signature. */
    uint64_t bloom_bits = 0u;
    /* Bounded scan limit. */
    size_t scan_limit = byte_length;
    /* Current scan index. */
    size_t scan_index = 0u;
    /* Per-token classification state. */
    freehand_symbol_token_state_t state = {
        FREEHAND_VCTX_FNV64_OFFSET, 0u, false, false, false, false
    };

    if ((text_bytes == NULL) || (byte_length == 0u)) {
        return 0u;
    }
    if (scan_limit > (size_t)FREEHAND_VCTX_MAX_SCAN_BYTES) {
        scan_limit = (size_t)FREEHAND_VCTX_MAX_SCAN_BYTES;
    }
    for (scan_index = 0u; scan_index <= scan_limit; scan_index += 1u) {
        uint8_t byte_val = (scan_index < scan_limit) ? (uint8_t)text_bytes[scan_index] : 0u;
        if ((scan_index < scan_limit) && freehand_vctx_is_symbol_char(byte_val)) {
            freehand_vctx_symbol_feed_byte(&state, byte_val);
        } else {
            if (freehand_vctx_token_looks_symbolic(
                    state.has_punct, state.has_camel, state.has_digit, state.token_len)) {
                bloom_bits |= freehand_vctx_bloom_stamp_hash(state.token_hash);
            }
            state.token_hash = FREEHAND_VCTX_FNV64_OFFSET;
            state.token_len = 0u;
            state.has_punct = false;
            state.has_camel = false;
            state.has_digit = false;
            state.prev_lower = false;
        }
    }
    return bloom_bits;
}

uint32_t freehand_vctx_popcount_u64(uint64_t bitmask_value) {
    /* Working bit accumulator for branchless SWAR reduction. */
    uint64_t working = bitmask_value;
    working = working - ((working >> 1u) & 0x5555555555555555ULL);
    working = (working & 0x3333333333333333ULL) + ((working >> 2u) & 0x3333333333333333ULL);
    working = (working + (working >> 4u)) & 0x0F0F0F0F0F0F0F0FULL;
    return (uint32_t)((working * 0x0101010101010101ULL) >> 56u);
}

uint16_t freehand_vctx_bloom_overlap_q15(uint64_t left_bloom_u64, uint64_t right_bloom_u64) {
    /* Shared bit count. */
    uint32_t shared_bits = freehand_vctx_popcount_u64(left_bloom_u64 & right_bloom_u64);
    /* Combined set-bit count across both signatures. */
    uint32_t total_bits = 0u;

    if (shared_bits == 0u) {
        return 0u;
    }
    total_bits = freehand_vctx_popcount_u64(left_bloom_u64)
        + freehand_vctx_popcount_u64(right_bloom_u64);
    return freehand_q15_ratio_u16((uint64_t)shared_bits * 2u, (uint64_t)total_bits);
}

uint16_t freehand_vctx_bloom_containment_q15(uint64_t query_bloom_u64, uint64_t page_bloom_u64) {
    /* Query bits present in page. */
    uint32_t matched_bits = 0u;
    /* Total query bits. */
    uint32_t query_bits = freehand_vctx_popcount_u64(query_bloom_u64);

    if (query_bits == 0u) {
        return 0u;
    }
    matched_bits = freehand_vctx_popcount_u64(query_bloom_u64 & page_bloom_u64);
    return freehand_q15_ratio_u16((uint64_t)matched_bits, (uint64_t)query_bits);
}
