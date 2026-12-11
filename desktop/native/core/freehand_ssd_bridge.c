/**
 * @file desktop/native/core/freehand_ssd_bridge.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements FreeHand's pure ISO C99 Content-Addressed Key-Value SSD Block Index (FHBI v1),
 *   FNV-64 payload checksums, bounded key lookups, and monotonic SSD-to-GPU Pre-Buffer Staging
 *   Planner for both Frontier Cloud and Local LLM backends.
 *
 * @role        native-core-ssd-bridge
 * @invariants  zero OS headers | zero heap allocation | zero banned libc | <= 55 NLOC per function
 * @connects    freehand_ssd_bridge.h -> this -> freehand_native_abi.c
 * @depends
 *   - freehand_ssd_bridge.h: public key record, index table, and prebuffer plan declarations.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_ssd_prebuffer_bridge.py
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_ssd_bridge.h"

static const uint64_t FREEHAND_SSD_FNV64_OFFSET = 14695981039346656037ULL;
static const uint64_t FREEHAND_SSD_FNV64_PRIME = 1099511628211ULL;
static const uint32_t FREEHAND_FHBI_MAGIC = 0x49424846u; /* 'F','H','B','I' little-endian */

static void freehand_ssd_write_u32_le(uint8_t *destination, uint32_t value)
{
    destination[0] = (uint8_t)(value & 0xFFu);
    destination[1] = (uint8_t)((value >> 8u) & 0xFFu);
    destination[2] = (uint8_t)((value >> 16u) & 0xFFu);
    destination[3] = (uint8_t)((value >> 24u) & 0xFFu);
}

static void freehand_ssd_write_u64_le(uint8_t *destination, uint64_t value)
{
    freehand_ssd_write_u32_le(destination, (uint32_t)(value & 0xFFFFFFFFULL));
    freehand_ssd_write_u32_le(destination + 4u, (uint32_t)((value >> 32u) & 0xFFFFFFFFULL));
}

static uint32_t freehand_ssd_read_u32_le(const uint8_t *source)
{
    return (uint32_t)source[0]
        | ((uint32_t)source[1] << 8u)
        | ((uint32_t)source[2] << 16u)
        | ((uint32_t)source[3] << 24u);
}

static uint64_t freehand_ssd_read_u64_le(const uint8_t *source)
{
    /* Low 32-bit half. */
    uint64_t low_word = (uint64_t)freehand_ssd_read_u32_le(source);
    /* High 32-bit half. */
    uint64_t high_word = (uint64_t)freehand_ssd_read_u32_le(source + 4u);

    return low_word | (high_word << 32u);
}

static uint32_t freehand_ssd_popcount_u64(uint64_t bitmask)
{
    /* Branchless O(1) SWAR 64-bit parallel popcount (zero loops, identical bit counts). */
    uint64_t x = bitmask;

    x = x - ((x >> 1u) & 0x5555555555555555ULL);
    x = (x & 0x3333333333333333ULL) + ((x >> 2u) & 0x3333333333333333ULL);
    x = (x + (x >> 4u)) & 0x0F0F0F0F0F0F0F0FULL;
    return (uint32_t)((x * 0x0101010101010101ULL) >> 56u);
}

uint64_t freehand_compute_payload_crc64(const uint8_t *payload_bytes, size_t payload_length)
{
    /* Running FNV-1a 64-bit checksum. */
    uint64_t checksum = FREEHAND_SSD_FNV64_OFFSET;
    /* Byte offset across payload_bytes. */
    size_t offset = 0u;

    if ((payload_bytes == NULL) || (payload_length == 0u)) {
        return FREEHAND_SSD_FNV64_OFFSET;
    }
    for (offset = 0u; offset < payload_length; offset++) {
        checksum ^= (uint64_t)payload_bytes[offset];
        checksum *= FREEHAND_SSD_FNV64_PRIME;
    }
    return checksum;
}

static void freehand_pack_ssd_key_record(const freehand_ssd_block_key_t *entry, uint8_t *record_out)
{
    freehand_ssd_write_u32_le(record_out + 0u, entry->block_id);
    freehand_ssd_write_u32_le(record_out + 4u, entry->token_count);
    freehand_ssd_write_u32_le(record_out + 8u, entry->tier);
    freehand_ssd_write_u32_le(record_out + 12u, entry->flags);
    freehand_ssd_write_u64_le(record_out + 16u, entry->content_hash_lo);
    freehand_ssd_write_u64_le(record_out + 24u, entry->content_hash_hi);
    freehand_ssd_write_u64_le(record_out + 32u, entry->prefix_hash_lo);
    freehand_ssd_write_u64_le(record_out + 40u, entry->prefix_hash_hi);
    freehand_ssd_write_u64_le(record_out + 48u, entry->keyword_bloom_u64);
    freehand_ssd_write_u64_le(record_out + 56u, entry->payload_offset_u64);
    freehand_ssd_write_u32_le(record_out + 64u, entry->payload_bytes_u32);
    freehand_ssd_write_u32_le(record_out + 68u, entry->sync_generation_u32);
    freehand_ssd_write_u64_le(record_out + 72u, entry->payload_crc64);
}

static void freehand_unpack_ssd_key_record(const uint8_t *record_bytes, freehand_ssd_block_key_t *entry_out)
{
    entry_out->block_id = freehand_ssd_read_u32_le(record_bytes + 0u);
    entry_out->token_count = freehand_ssd_read_u32_le(record_bytes + 4u);
    entry_out->tier = freehand_ssd_read_u32_le(record_bytes + 8u);
    entry_out->flags = freehand_ssd_read_u32_le(record_bytes + 12u);
    entry_out->content_hash_lo = freehand_ssd_read_u64_le(record_bytes + 16u);
    entry_out->content_hash_hi = freehand_ssd_read_u64_le(record_bytes + 24u);
    entry_out->prefix_hash_lo = freehand_ssd_read_u64_le(record_bytes + 32u);
    entry_out->prefix_hash_hi = freehand_ssd_read_u64_le(record_bytes + 40u);
    entry_out->keyword_bloom_u64 = freehand_ssd_read_u64_le(record_bytes + 48u);
    entry_out->payload_offset_u64 = freehand_ssd_read_u64_le(record_bytes + 56u);
    entry_out->payload_bytes_u32 = freehand_ssd_read_u32_le(record_bytes + 64u);
    entry_out->sync_generation_u32 = freehand_ssd_read_u32_le(record_bytes + 68u);
    entry_out->payload_crc64 = freehand_ssd_read_u64_le(record_bytes + 72u);
}

freehand_status_t freehand_serialize_ssd_index(
    const freehand_ssd_block_index_t *index_table,
    uint8_t *buffer_out,
    size_t buffer_capacity,
    size_t *bytes_written_out
)
{
    /* Exact byte size of header + records. */
    size_t total_bytes = 0u;
    /* Record loop counter. */
    uint32_t position = 0u;
    /* Integrity checksum over all packed key records. */
    uint64_t table_checksum = 0u;

    if ((index_table == NULL) || (buffer_out == NULL) || (bytes_written_out == NULL)
            || (index_table->count > (uint32_t)FREEHAND_CACHE_STACK_CAPACITY)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    total_bytes = (size_t)FREEHAND_SSD_HEADER_BYTES
        + ((size_t)index_table->count * (size_t)FREEHAND_SSD_KEY_RECORD_BYTES);
    if (total_bytes > buffer_capacity) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    for (position = 0u; position < index_table->count; position++) {
        /* Destination pointer to 80-byte serialized key record. */
        uint8_t *record_ptr = buffer_out + (size_t)FREEHAND_SSD_HEADER_BYTES
            + ((size_t)position * (size_t)FREEHAND_SSD_KEY_RECORD_BYTES);

        freehand_pack_ssd_key_record(&index_table->entries[position], record_ptr);
    }
    table_checksum = freehand_compute_payload_crc64(
        buffer_out + (size_t)FREEHAND_SSD_HEADER_BYTES,
        total_bytes - (size_t)FREEHAND_SSD_HEADER_BYTES
    );
    freehand_ssd_write_u32_le(buffer_out + 0u, FREEHAND_FHBI_MAGIC);
    freehand_ssd_write_u32_le(buffer_out + 4u, (uint32_t)FREEHAND_SSD_INDEX_VERSION);
    freehand_ssd_write_u32_le(buffer_out + 8u, index_table->count);
    freehand_ssd_write_u32_le(buffer_out + 12u, index_table->sync_generation);
    freehand_ssd_write_u64_le(buffer_out + 16u, table_checksum);
    *bytes_written_out = total_bytes;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_deserialize_ssd_index(
    const uint8_t *buffer_bytes,
    size_t buffer_length,
    freehand_ssd_block_index_t *index_out
)
{
    /* Parsed entry count. */
    uint32_t record_count = 0u;
    /* Expected exact byte count. */
    size_t expected_bytes = 0u;
    /* Stored header checksum. */
    uint64_t stored_checksum = 0u;
    /* Recomputed checksum over record bytes. */
    uint64_t computed_checksum = 0u;
    /* Record loop counter. */
    uint32_t position = 0u;

    if ((buffer_bytes == NULL) || (index_out == NULL) || (buffer_length < (size_t)FREEHAND_SSD_HEADER_BYTES)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_zero_memory(index_out, sizeof(*index_out), sizeof(*index_out));
    if ((freehand_ssd_read_u32_le(buffer_bytes + 0u) != FREEHAND_FHBI_MAGIC)
            || (freehand_ssd_read_u32_le(buffer_bytes + 4u) != (uint32_t)FREEHAND_SSD_INDEX_VERSION)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    record_count = freehand_ssd_read_u32_le(buffer_bytes + 8u);
    if (record_count > (uint32_t)FREEHAND_CACHE_STACK_CAPACITY) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    expected_bytes = (size_t)FREEHAND_SSD_HEADER_BYTES
        + ((size_t)record_count * (size_t)FREEHAND_SSD_KEY_RECORD_BYTES);
    if (buffer_length != expected_bytes) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    stored_checksum = freehand_ssd_read_u64_le(buffer_bytes + 16u);
    computed_checksum = freehand_compute_payload_crc64(
        buffer_bytes + (size_t)FREEHAND_SSD_HEADER_BYTES,
        expected_bytes - (size_t)FREEHAND_SSD_HEADER_BYTES
    );
    if (stored_checksum != computed_checksum) {
        return FREEHAND_STATUS_ORIGIN_REJECTED;
    }
    index_out->count = record_count;
    index_out->sync_generation = freehand_ssd_read_u32_le(buffer_bytes + 12u);
    for (position = 0u; position < record_count; position++) {
        /* Source pointer to 80-byte serialized key record. */
        const uint8_t *record_ptr = buffer_bytes + (size_t)FREEHAND_SSD_HEADER_BYTES
            + ((size_t)position * (size_t)FREEHAND_SSD_KEY_RECORD_BYTES);

        freehand_unpack_ssd_key_record(record_ptr, &index_out->entries[position]);
    }
    return FREEHAND_STATUS_OK;
}

bool freehand_ssd_find_block_by_id(
    const freehand_ssd_block_index_t *index_table,
    uint32_t target_block_id,
    uint32_t *position_out
)
{
    /* Scan cursor bounded by index_table->count. */
    uint32_t position = 0u;

    if ((index_table == NULL) || (position_out == NULL)
            || (index_table->count > (uint32_t)FREEHAND_CACHE_STACK_CAPACITY)) {
        return false;
    }
    for (position = 0u; position < index_table->count; position++) {
        if (index_table->entries[position].block_id == target_block_id) {
            *position_out = position;
            return true;
        }
    }
    return false;
}

bool freehand_ssd_find_block_by_content_hash(
    const freehand_ssd_block_index_t *index_table,
    uint64_t content_hash_lo,
    uint64_t content_hash_hi,
    uint32_t *position_out
)
{
    /* Scan cursor bounded by index_table->count. */
    uint32_t position = 0u;

    if ((index_table == NULL) || (position_out == NULL)
            || (index_table->count > (uint32_t)FREEHAND_CACHE_STACK_CAPACITY)) {
        return false;
    }
    for (position = 0u; position < index_table->count; position++) {
        if ((index_table->entries[position].content_hash_lo == content_hash_lo)
                && (index_table->entries[position].content_hash_hi == content_hash_hi)) {
            *position_out = position;
            return true;
        }
    }
    return false;
}

static void freehand_fill_prebuffer_history_blocks(
    const freehand_ssd_block_index_t *index_table,
    uint64_t query_bloom_u64,
    uint64_t prebuffer_token_budget,
    uint64_t *used_tokens_io,
    uint8_t *stage_mask_io
)
{
    /* Outer bounded greedy pass (zero recursion, zero dynamic sort). */
    uint32_t pass = 0u;

    for (pass = 0u; pass < index_table->count; pass++) {
        /* Highest-scoring candidate index. */
        uint32_t best_position = index_table->count;
        /* Highest relevance score discovered. */
        uint32_t best_score = 0u;
        /* Inner scan cursor. */
        uint32_t cursor = 0u;

        for (cursor = 0u; cursor < index_table->count; cursor++) {
            /* Candidate key record. */
            const freehand_ssd_block_key_t *entry = &index_table->entries[cursor];
            /* Overlapping keyword Bloom bits between query and candidate. */
            uint32_t overlap_bits = 0u;
            /* Computed relevance score prioritizing keyword matches and recency. */
            uint32_t score = 0u;

            if (stage_mask_io[cursor] != 0u) {
                continue;
            }
            if ((uint64_t)entry->token_count > (prebuffer_token_budget - *used_tokens_io)) {
                continue;
            }
            overlap_bits = freehand_ssd_popcount_u64(entry->keyword_bloom_u64 & query_bloom_u64);
            score = (overlap_bits * 20u) + (cursor + 1u);
            if ((entry->flags & (uint32_t)FREEHAND_SSD_FLAG_ARCHIVED_ON_SSD) == 0u) {
                score += 4u;
            }
            if (score > best_score) {
                best_score = score;
                best_position = cursor;
            }
        }
        if (best_position >= index_table->count) {
            break;
        }
        stage_mask_io[best_position] = 1u;
        *used_tokens_io += (uint64_t)index_table->entries[best_position].token_count;
    }
}

static void freehand_tally_prebuffer_report(
    const freehand_ssd_block_index_t *index_table,
    const uint8_t *stage_mask,
    freehand_prebuffer_plan_report_t *report_out
)
{
    /* Combined token total across all blocks for savings percentage calculation. */
    uint64_t total_tokens = 0u;
    /* Loop cursor. */
    uint32_t position = 0u;

    for (position = 0u; position < index_table->count; position++) {
        total_tokens += (uint64_t)index_table->entries[position].token_count;
        if (stage_mask[position] != 0u) {
            report_out->staged_count++;
            report_out->staged_tokens += (uint64_t)index_table->entries[position].token_count;
        } else {
            report_out->archived_count++;
            report_out->archived_tokens += (uint64_t)index_table->entries[position].token_count;
        }
    }
    if (total_tokens > 0u) {
        report_out->saved_percent_tenths = (uint32_t)((report_out->archived_tokens * 1000ULL) / total_tokens);
    }
}

freehand_status_t freehand_plan_prebuffer_bridge(
    const freehand_ssd_block_index_t *index_table,
    uint64_t query_bloom_u64,
    uint64_t prebuffer_token_budget,
    uint32_t keep_recent_blocks,
    bool is_cache_hot,
    uint8_t *stage_mask_out,
    uint32_t stage_mask_capacity,
    freehand_prebuffer_plan_report_t *report_out
)
{
    /* First index of the active volatile tail unconditionally staged. */
    uint32_t recent_start = 0u;
    /* Running token total committed to the Pre-Buffer Bridge. */
    uint64_t committed_tokens = 0u;
    /* Loop cursor. */
    uint32_t position = 0u;

    if ((index_table == NULL) || (stage_mask_out == NULL) || (report_out == NULL)
            || (index_table->count > (uint32_t)FREEHAND_CACHE_STACK_CAPACITY)
            || (stage_mask_capacity < index_table->count)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_zero_memory(report_out, sizeof(*report_out), sizeof(*report_out));
    if (index_table->count == 0u) {
        return FREEHAND_STATUS_OK;
    }
    recent_start = (index_table->count > keep_recent_blocks) ? (index_table->count - keep_recent_blocks) : 0u;
    for (position = 0u; position < index_table->count; position++) {
        /* Active block key entry. */
        const freehand_ssd_block_key_t *entry = &index_table->entries[position];
        /* True when this block must always enter the Pre-Buffer Bridge. */
        bool must_stage = is_cache_hot
            || (entry->tier == (uint32_t)FREEHAND_CACHE_TIER_PINNED)
            || ((entry->flags & (uint32_t)FREEHAND_SSD_FLAG_PINNED_BASE) != 0u)
            || ((entry->flags & (uint32_t)FREEHAND_SSD_FLAG_USER_PINNED) != 0u)
            || (position >= recent_start);

        stage_mask_out[position] = must_stage ? 1u : 0u;
        if (must_stage) {
            committed_tokens += (uint64_t)entry->token_count;
        }
    }
    if ((!is_cache_hot) && (prebuffer_token_budget > committed_tokens)) {
        freehand_fill_prebuffer_history_blocks(
            index_table, query_bloom_u64, prebuffer_token_budget, &committed_tokens, stage_mask_out
        );
    }
    freehand_tally_prebuffer_report(index_table, stage_mask_out, report_out);
    return FREEHAND_STATUS_OK;
}
