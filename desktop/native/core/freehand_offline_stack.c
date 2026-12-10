/**
 * @file desktop/native/core/freehand_offline_stack.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements deterministic 64-bit keyword Bloom hashing, checksummed FHCS v1 SSD/HDD
 *   serialization/deserialization, and strictly order-preserving Smart Stack Selection.
 *
 * @role        native-core-offline-stack
 * @invariants  zero OS headers | zero heap allocation | zero banned libc | <= 55 NLOC per function
 * @connects    freehand_offline_stack.h -> this -> freehand_native_abi.c
 * @depends
 *   - freehand_offline_stack.h: entry, stack, and selection report structs.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_native_core_binding.py
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_offline_stack.h"

static const uint64_t FREEHAND_FNV64_OFFSET = 14695981039346656037ULL;
static const uint64_t FREEHAND_FNV64_PRIME = 1099511628211ULL;
static const uint32_t FREEHAND_FHCS_MAGIC = 0x53434846u; /* 'F','H','C','S' little-endian */

static void freehand_write_u32_le(uint8_t *dest, uint32_t value)
{
    dest[0] = (uint8_t)(value & 0xFFu);
    dest[1] = (uint8_t)((value >> 8u) & 0xFFu);
    dest[2] = (uint8_t)((value >> 16u) & 0xFFu);
    dest[3] = (uint8_t)((value >> 24u) & 0xFFu);
}

static void freehand_write_u64_le(uint8_t *dest, uint64_t value)
{
    freehand_write_u32_le(dest, (uint32_t)(value & 0xFFFFFFFFULL));
    freehand_write_u32_le(dest + 4u, (uint32_t)((value >> 32u) & 0xFFFFFFFFULL));
}

static uint32_t freehand_read_u32_le(const uint8_t *src)
{
    return (uint32_t)src[0]
        | ((uint32_t)src[1] << 8u)
        | ((uint32_t)src[2] << 16u)
        | ((uint32_t)src[3] << 24u);
}

static uint64_t freehand_read_u64_le(const uint8_t *src)
{
    /* Low 32 bits. */
    uint64_t low_part = (uint64_t)freehand_read_u32_le(src);
    /* High 32 bits. */
    uint64_t high_part = (uint64_t)freehand_read_u32_le(src + 4u);

    return low_part | (high_part << 32u);
}

static uint64_t freehand_fnv64_bytes(const uint8_t *data, size_t length)
{
    /* Running FNV-1a 64-bit checksum. */
    uint64_t hash_value = FREEHAND_FNV64_OFFSET;
    /* Byte index across data. */
    size_t index = 0u;

    for (index = 0u; index < length; index++) {
        hash_value ^= (uint64_t)data[index];
        hash_value *= FREEHAND_FNV64_PRIME;
    }
    return hash_value;
}

static uint32_t freehand_popcount_u64(uint64_t bits)
{
    /* Set-bit counter. */
    uint32_t total = 0u;
    /* Working copy shifted down to zero. */
    uint64_t remaining = bits;

    while (remaining != 0u) {
        remaining &= (remaining - 1u);
        total++;
    }
    return total;
}

static unsigned char freehand_to_ascii_lower(unsigned char ch)
{
    if ((ch >= (unsigned char)'A') && (ch <= (unsigned char)'Z')) {
        return (unsigned char)(ch + 32u);
    }
    return ch;
}

static bool freehand_is_word_byte(unsigned char ch)
{
    return ((ch >= (unsigned char)'a') && (ch <= (unsigned char)'z'))
        || ((ch >= (unsigned char)'0') && (ch <= (unsigned char)'9'))
        || (ch == (unsigned char)'_');
}

uint64_t freehand_compute_keyword_bloom_u64(const char *text_bytes, size_t text_length)
{
    /* Accumulated 64-bit keyword Bloom bitset. */
    uint64_t bloom_bits = 0u;
    /* Current FNV-1a hash of the active word token. */
    uint64_t word_hash = FREEHAND_FNV64_OFFSET;
    /* Character count of the active word token. */
    uint32_t word_length = 0u;
    /* Read offset across text_bytes. */
    size_t offset = 0u;

    if ((text_bytes == NULL) || (text_length == 0u)) {
        return 0u;
    }
    for (offset = 0u; offset <= text_length; offset++) {
        /* Normalized lowercase byte or sentinel delimiter at end of input. */
        unsigned char lowered = (offset < text_length)
            ? freehand_to_ascii_lower((unsigned char)text_bytes[offset])
            : (unsigned char)' ';

        if (freehand_is_word_byte(lowered)) {
            word_hash ^= (uint64_t)lowered;
            word_hash *= FREEHAND_FNV64_PRIME;
            word_length++;
        } else {
            if (word_length >= 3u) {
                /* Primary Bloom bit position (0..63). */
                uint32_t bit_one = (uint32_t)(word_hash & 63u);
                /* Secondary independent Bloom bit position (0..63). */
                uint32_t bit_two = (uint32_t)((word_hash >> 17u) & 63u);

                bloom_bits |= (1ULL << bit_one) | (1ULL << bit_two);
            }
            word_hash = FREEHAND_FNV64_OFFSET;
            word_length = 0u;
        }
    }
    return bloom_bits;
}

freehand_status_t freehand_serialize_offline_stack(
    const freehand_offline_stack_t *stack,
    uint8_t *buffer_out,
    size_t buffer_capacity,
    size_t *bytes_written_out
)
{
    /* Total serialized byte count. */
    size_t total_bytes = 0u;
    /* Entry loop index. */
    uint32_t index = 0u;
    /* Integrity checksum over payload entries. */
    uint64_t checksum = 0u;

    if ((stack == NULL) || (buffer_out == NULL) || (bytes_written_out == NULL)
            || (stack->count > (uint32_t)FREEHAND_CACHE_STACK_CAPACITY)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    total_bytes = (size_t)FREEHAND_OFFLINE_HEADER_BYTES
        + ((size_t)stack->count * (size_t)FREEHAND_OFFLINE_ENTRY_BYTES);
    if (total_bytes > buffer_capacity) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    for (index = 0u; index < stack->count; index++) {
        /* Pointer to destination 40-byte entry record. */
        uint8_t *record = buffer_out + (size_t)FREEHAND_OFFLINE_HEADER_BYTES
            + ((size_t)index * (size_t)FREEHAND_OFFLINE_ENTRY_BYTES);
        /* Source entry pointer. */
        const freehand_offline_stack_entry_t *entry = &stack->entries[index];

        freehand_write_u32_le(record + 0u, entry->frame_index);
        freehand_write_u32_le(record + 4u, entry->token_count);
        freehand_write_u32_le(record + 8u, entry->tier);
        freehand_write_u32_le(record + 12u, entry->is_masked);
        freehand_write_u64_le(record + 16u, entry->prefix_hash_lo);
        freehand_write_u64_le(record + 24u, entry->prefix_hash_hi);
        freehand_write_u64_le(record + 32u, entry->keyword_bloom_u64);
    }
    checksum = freehand_fnv64_bytes(
        buffer_out + (size_t)FREEHAND_OFFLINE_HEADER_BYTES,
        total_bytes - (size_t)FREEHAND_OFFLINE_HEADER_BYTES
    );
    freehand_write_u32_le(buffer_out + 0u, FREEHAND_FHCS_MAGIC);
    freehand_write_u32_le(buffer_out + 4u, (uint32_t)FREEHAND_OFFLINE_STACK_VERSION);
    freehand_write_u32_le(buffer_out + 8u, stack->count);
    freehand_write_u32_le(buffer_out + 12u, 0u);
    freehand_write_u64_le(buffer_out + 16u, checksum);
    *bytes_written_out = total_bytes;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_deserialize_offline_stack(
    const uint8_t *buffer_bytes,
    size_t buffer_length,
    freehand_offline_stack_t *stack_out
)
{
    /* Parsed frame count from FHCS header. */
    uint32_t frame_count = 0u;
    /* Expected exact file length in bytes. */
    size_t expected_bytes = 0u;
    /* Stored FNV-64 checksum from FHCS header. */
    uint64_t stored_checksum = 0u;
    /* Recomputed FNV-64 checksum over payload bytes. */
    uint64_t computed_checksum = 0u;
    /* Entry loop index. */
    uint32_t index = 0u;

    if ((buffer_bytes == NULL) || (stack_out == NULL) || (buffer_length < (size_t)FREEHAND_OFFLINE_HEADER_BYTES)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_zero_memory(stack_out, sizeof(*stack_out), sizeof(*stack_out));
    if ((freehand_read_u32_le(buffer_bytes + 0u) != FREEHAND_FHCS_MAGIC)
            || (freehand_read_u32_le(buffer_bytes + 4u) != (uint32_t)FREEHAND_OFFLINE_STACK_VERSION)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    frame_count = freehand_read_u32_le(buffer_bytes + 8u);
    if (frame_count > (uint32_t)FREEHAND_CACHE_STACK_CAPACITY) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    expected_bytes = (size_t)FREEHAND_OFFLINE_HEADER_BYTES
        + ((size_t)frame_count * (size_t)FREEHAND_OFFLINE_ENTRY_BYTES);
    if (buffer_length != expected_bytes) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    stored_checksum = freehand_read_u64_le(buffer_bytes + 16u);
    computed_checksum = freehand_fnv64_bytes(
        buffer_bytes + (size_t)FREEHAND_OFFLINE_HEADER_BYTES,
        expected_bytes - (size_t)FREEHAND_OFFLINE_HEADER_BYTES
    );
    if (stored_checksum != computed_checksum) {
        return FREEHAND_STATUS_ORIGIN_REJECTED;
    }
    stack_out->count = frame_count;
    for (index = 0u; index < frame_count; index++) {
        /* Pointer to source 40-byte record. */
        const uint8_t *record = buffer_bytes + (size_t)FREEHAND_OFFLINE_HEADER_BYTES
            + ((size_t)index * (size_t)FREEHAND_OFFLINE_ENTRY_BYTES);
        /* Destination entry pointer. */
        freehand_offline_stack_entry_t *entry = &stack_out->entries[index];

        entry->frame_index = freehand_read_u32_le(record + 0u);
        entry->token_count = freehand_read_u32_le(record + 4u);
        entry->tier = freehand_read_u32_le(record + 8u);
        entry->is_masked = freehand_read_u32_le(record + 12u);
        entry->prefix_hash_lo = freehand_read_u64_le(record + 16u);
        entry->prefix_hash_hi = freehand_read_u64_le(record + 24u);
        entry->keyword_bloom_u64 = freehand_read_u64_le(record + 32u);
    }
    return FREEHAND_STATUS_OK;
}

static uint32_t freehand_score_history_frame(
    const freehand_offline_stack_entry_t *entry,
    uint32_t index,
    uint64_t query_bloom_u64
)
{
    /* Overlapping keyword Bloom bits between user query and this historical frame. */
    uint32_t overlap_bits = freehand_popcount_u64(entry->keyword_bloom_u64 & query_bloom_u64);
    /* Relevance score prioritizing keyword match, unmasked concise frames, and recency. */
    uint32_t score = (overlap_bits * 16u) + (index + 1u);

    if (entry->is_masked == 0u) {
        score += 4u;
    }
    return score;
}

static void freehand_select_history_within_budget(
    const freehand_offline_stack_t *stack,
    uint64_t query_bloom_u64,
    uint64_t token_budget,
    uint64_t *used_tokens_io,
    uint8_t *keep_mask_io
)
{
    /* Outer selection pass bounded by stack->count (zero recursion, zero dynamic sort). */
    uint32_t pass = 0u;

    for (pass = 0u; pass < stack->count; pass++) {
        /* Best candidate index for this greedy selection step. */
        uint32_t best_index = stack->count;
        /* Highest score discovered in this pass. */
        uint32_t best_score = 0u;
        /* Inner scan cursor. */
        uint32_t cursor = 0u;

        for (cursor = 0u; cursor < stack->count; cursor++) {
            /* Candidate entry. */
            const freehand_offline_stack_entry_t *entry = &stack->entries[cursor];
            /* Computed relevance score for candidate. */
            uint32_t candidate_score = 0u;

            if (keep_mask_io[cursor] != 0u) {
                continue;
            }
            if ((uint64_t)entry->token_count > (token_budget - *used_tokens_io)) {
                continue;
            }
            candidate_score = freehand_score_history_frame(entry, cursor, query_bloom_u64);
            if (candidate_score > best_score) {
                best_score = candidate_score;
                best_index = cursor;
            }
        }
        if (best_index >= stack->count) {
            break;
        }
        keep_mask_io[best_index] = 1u;
        *used_tokens_io += (uint64_t)stack->entries[best_index].token_count;
    }
}

freehand_status_t freehand_smart_select_stack_frames(
    const freehand_offline_stack_t *stack,
    uint64_t query_bloom_u64,
    uint64_t token_budget,
    uint32_t keep_recent_frames,
    bool is_cache_hot,
    uint8_t *keep_mask_out,
    uint32_t keep_mask_capacity,
    freehand_smart_select_report_t *report_out
)
{
    /* Index of the first recent volatile frame unconditionally retained. */
    uint32_t recent_start = 0u;
    /* Running token total already committed to active context. */
    uint64_t used_tokens = 0u;
    /* Frame loop index. */
    uint32_t index = 0u;

    if ((stack == NULL) || (keep_mask_out == NULL) || (report_out == NULL)
            || (stack->count > (uint32_t)FREEHAND_CACHE_STACK_CAPACITY) || (keep_mask_capacity < stack->count)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_zero_memory(report_out, sizeof(*report_out), sizeof(*report_out));
    if (stack->count == 0u) {
        return FREEHAND_STATUS_OK;
    }
    recent_start = (stack->count > keep_recent_frames) ? (stack->count - keep_recent_frames) : 0u;
    for (index = 0u; index < stack->count; index++) {
        /* True when frame must remain in active context unconditionally. */
        bool must_keep = is_cache_hot
            || (stack->entries[index].tier == (uint32_t)FREEHAND_CACHE_TIER_PINNED)
            || (index >= recent_start);

        keep_mask_out[index] = must_keep ? 1u : 0u;
        if (must_keep) {
            used_tokens += (uint64_t)stack->entries[index].token_count;
        }
    }
    if ((!is_cache_hot) && (token_budget > used_tokens)) {
        freehand_select_history_within_budget(stack, query_bloom_u64, token_budget, &used_tokens, keep_mask_out);
    }
    for (index = 0u; index < stack->count; index++) {
        if (keep_mask_out[index] != 0u) {
            report_out->selected_count++;
            report_out->selected_tokens += (uint64_t)stack->entries[index].token_count;
        } else {
            report_out->offloaded_count++;
            report_out->offloaded_tokens += (uint64_t)stack->entries[index].token_count;
        }
    }
    return FREEHAND_STATUS_OK;
}
