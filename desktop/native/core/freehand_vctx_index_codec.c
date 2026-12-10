/**
 * @file desktop/native/core/freehand_vctx_index_codec.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements endian-neutral Little-Endian FHVC v1 serialization and deserialization with
 *   independent header_crc64 and payload_crc64 verification, overflow-checked sizing, and
 *   untrusted-input invariant validation per MISRA C:2023 Directive 4.14.
 *
 * @role        native-core-vctx-index-codec
 * @invariants  zero struct casts | zero heap | dual CRC64 | exact EOF check | <= 55 NLOC/fn
 * @connects    freehand_vctx_index_codec.h -> this -> freehand_native_abi.c
 * @depends
 *   - freehand_vctx_index_codec.h: codec declarations.
 *   - freehand_checked_math.h: overflow-checked sizing and Q15 limits.
 *   - freehand_memory_guard.h: disjoint range validation.
 *   - freehand_vctx_bloom.h: canonical FNV-64a hashing.
 *   - freehand_wire_codec.h: byte-by-byte Little-Endian cursor.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 9)
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_vctx_index_codec.h"

#include "freehand_checked_math.h"
#include "freehand_memory_guard.h"
#include "freehand_vctx_bloom.h"
#include "freehand_wire_codec.h"

static const uint8_t FREEHAND_FHVC_MAGIC[4] = {
    (uint8_t)'F', (uint8_t)'H', (uint8_t)'V', (uint8_t)'C'
};

freehand_vctx_status_t freehand_vctx_index_wire_bytes(uint32_t page_count, size_t *bytes_out) {
    /* Checked payload byte span. */
    size_t payload_bytes = 0u;
    /* Checked total frame byte length. */
    size_t total_bytes = 0u;

    if (bytes_out == NULL) {
        return FREEHAND_VCTX_ERR_NULL;
    }
    if (page_count > (uint32_t)FREEHAND_VCTX_MAX_PAGES) {
        *bytes_out = 0u;
        return FREEHAND_VCTX_ERR_RANGE;
    }
    if (freehand_checked_mul_size((size_t)page_count, (size_t)FREEHAND_VCTX_RECORD_BYTES, &payload_bytes)
        != FREEHAND_STATUS_OK) {
        *bytes_out = 0u;
        return FREEHAND_VCTX_ERR_OVERFLOW;
    }
    if (freehand_checked_add_size((size_t)FREEHAND_VCTX_HEADER_BYTES, payload_bytes, &total_bytes)
        != FREEHAND_STATUS_OK) {
        *bytes_out = 0u;
        return FREEHAND_VCTX_ERR_OVERFLOW;
    }
    *bytes_out = total_bytes;
    return FREEHAND_VCTX_OK;
}

static freehand_vctx_status_t freehand_vctx_validate_page_fields(
    const freehand_vctx_page_t *page,
    uint32_t total_pages
) {
    /* Outgoing edge loop index. */
    uint32_t edge_index = 0u;

    if ((page->page_id == 0u) || (page->page_id > (uint32_t)FREEHAND_VCTX_MAX_PAGES)) {
        return FREEHAND_VCTX_ERR_RANGE;
    }
    if (page->tier > 2u) {
        return FREEHAND_VCTX_ERR_RANGE;
    }
    if (page->base_importance_q15 > (uint16_t)FREEHAND_Q15_ONE) {
        return FREEHAND_VCTX_ERR_RANGE;
    }
    if (page->reserved_pad_0 != 0u) {
        return FREEHAND_VCTX_ERR_RANGE;
    }
    for (edge_index = 0u; edge_index < (uint32_t)FREEHAND_VCTX_SPIDER_DEGREE; edge_index += 1u) {
        uint32_t target_id = page->spider_target_id[edge_index];
        uint16_t weight_q15 = page->spider_weight_q15[edge_index];
        if (weight_q15 > (uint16_t)FREEHAND_Q15_ONE) {
            return FREEHAND_VCTX_ERR_BAD_GRAPH;
        }
        if ((target_id != 0u) && ((target_id == page->page_id) || (target_id > total_pages))) {
            return FREEHAND_VCTX_ERR_BAD_GRAPH;
        }
    }
    return FREEHAND_VCTX_OK;
}

static freehand_status_t freehand_vctx_write_page_hashes(
    freehand_wire_writer_t *writer,
    const freehand_vctx_page_t *page
) {
    /* Accumulated status code. */
    freehand_status_t status = freehand_wire_put_u64_le(writer, page->content_hash_lo);
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_put_u64_le(writer, page->content_hash_hi); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_put_u64_le(writer, page->keyword_bloom_u64); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_put_u64_le(writer, page->symbol_bloom_u64); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_put_u64_le(writer, page->payload_offset_u64); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_put_u32_le(writer, page->payload_bytes_u32); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_put_u32_le(writer, page->last_access_turn); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_put_u64_le(writer, page->payload_crc64); }
    return status;
}

static freehand_status_t freehand_vctx_write_page_record(
    freehand_wire_writer_t *writer,
    const freehand_vctx_page_t *page
) {
    /* Outgoing edge loop index. */
    uint32_t edge_index = 0u;
    /* Accumulated write status. */
    freehand_status_t status = freehand_wire_put_u32_le(writer, page->page_id);

    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_put_u32_le(writer, page->token_count); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_put_u32_le(writer, page->tier); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_put_u32_le(writer, page->flags); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_vctx_write_page_hashes(writer, page); }
    for (edge_index = 0u; (edge_index < (uint32_t)FREEHAND_VCTX_SPIDER_DEGREE) && (status == FREEHAND_STATUS_OK); edge_index += 1u) {
        status = freehand_wire_put_u32_le(writer, page->spider_target_id[edge_index]);
    }
    for (edge_index = 0u; (edge_index < (uint32_t)FREEHAND_VCTX_SPIDER_DEGREE) && (status == FREEHAND_STATUS_OK); edge_index += 1u) {
        status = freehand_wire_put_u16_le(writer, page->spider_weight_q15[edge_index]);
    }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_put_u16_le(writer, page->base_importance_q15); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_put_u16_le(writer, 0u); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_put_u32_le(writer, page->sync_generation_u32); }
    return status;
}

static freehand_status_t freehand_vctx_read_page_hashes(
    freehand_wire_reader_t *reader,
    freehand_vctx_page_t *page_out
) {
    /* Accumulated status code. */
    freehand_status_t status = freehand_wire_get_u64_le(reader, &page_out->content_hash_lo);
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_get_u64_le(reader, &page_out->content_hash_hi); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_get_u64_le(reader, &page_out->keyword_bloom_u64); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_get_u64_le(reader, &page_out->symbol_bloom_u64); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_get_u64_le(reader, &page_out->payload_offset_u64); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_get_u32_le(reader, &page_out->payload_bytes_u32); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_get_u32_le(reader, &page_out->last_access_turn); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_get_u64_le(reader, &page_out->payload_crc64); }
    return status;
}

static freehand_status_t freehand_vctx_read_page_record(
    freehand_wire_reader_t *reader,
    freehand_vctx_page_t *page_out
) {
    /* Outgoing edge loop index. */
    uint32_t edge_index = 0u;
    /* Accumulated read status. */
    freehand_status_t status = freehand_wire_get_u32_le(reader, &page_out->page_id);

    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_get_u32_le(reader, &page_out->token_count); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_get_u32_le(reader, &page_out->tier); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_get_u32_le(reader, &page_out->flags); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_vctx_read_page_hashes(reader, page_out); }
    for (edge_index = 0u; (edge_index < (uint32_t)FREEHAND_VCTX_SPIDER_DEGREE) && (status == FREEHAND_STATUS_OK); edge_index += 1u) {
        status = freehand_wire_get_u32_le(reader, &page_out->spider_target_id[edge_index]);
    }
    for (edge_index = 0u; (edge_index < (uint32_t)FREEHAND_VCTX_SPIDER_DEGREE) && (status == FREEHAND_STATUS_OK); edge_index += 1u) {
        status = freehand_wire_get_u16_le(reader, &page_out->spider_weight_q15[edge_index]);
    }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_get_u16_le(reader, &page_out->base_importance_q15); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_get_u16_le(reader, &page_out->reserved_pad_0); }
    if (status == FREEHAND_STATUS_OK) { status = freehand_wire_get_u32_le(reader, &page_out->sync_generation_u32); }
    return status;
}

static void freehand_vctx_emit_header(
    uint8_t *buffer_out,
    uint32_t page_count,
    uint32_t sync_epoch_u32,
    uint64_t payload_crc
) {
    /* Header wire writer. */
    freehand_wire_writer_t header_writer;
    /* FNV-64a over first 24 bytes of header. */
    uint64_t header_crc = 0u;

    (void)freehand_wire_writer_init(&header_writer, buffer_out, (size_t)FREEHAND_VCTX_HEADER_BYTES);
    (void)freehand_wire_put_bytes(&header_writer, FREEHAND_FHVC_MAGIC, 4u);
    (void)freehand_wire_put_u16_le(&header_writer, (uint16_t)FREEHAND_VCTX_FORMAT_VERSION);
    (void)freehand_wire_put_u16_le(&header_writer, (uint16_t)FREEHAND_VCTX_RECORD_BYTES);
    (void)freehand_wire_put_u32_le(&header_writer, page_count);
    (void)freehand_wire_put_u32_le(&header_writer, sync_epoch_u32);
    (void)freehand_wire_put_u64_le(&header_writer, payload_crc);
    header_crc = freehand_vctx_fnv64a_bytes(buffer_out, 24u);
    (void)freehand_wire_put_u64_le(&header_writer, header_crc);
}

freehand_vctx_status_t freehand_vctx_serialize_index(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    uint32_t sync_epoch_u32,
    uint8_t *buffer_out,
    size_t buffer_capacity,
    size_t *bytes_written_out
) {
    /* Exact byte size required for header + payload. */
    size_t required_bytes = 0u;
    /* Wire writer for payload bytes. */
    freehand_wire_writer_t payload_writer;
    /* Computed payload FNV-64a digest. */
    uint64_t payload_crc = 0u;
    /* Page iteration index. */
    uint32_t page_index = 0u;
    /* Validation status. */
    freehand_vctx_status_t vctx_status = FREEHAND_VCTX_OK;

    if ((buffer_out == NULL) || (bytes_written_out == NULL) || ((page_count > 0u) && (pages == NULL))) {
        return FREEHAND_VCTX_ERR_NULL;
    }
    vctx_status = freehand_vctx_index_wire_bytes(page_count, &required_bytes);
    if (vctx_status != FREEHAND_VCTX_OK) {
        return vctx_status;
    }
    if (buffer_capacity < required_bytes) {
        *bytes_written_out = 0u;
        return FREEHAND_VCTX_ERR_BUFFER_SMALL;
    }
    if ((page_count > 0u) && !freehand_guard_ranges_disjoint(
            pages, (size_t)page_count * sizeof(freehand_vctx_page_t), buffer_out, required_bytes)) {
        return FREEHAND_VCTX_ERR_OVERLAP;
    }
    (void)freehand_wire_writer_init(
        &payload_writer,
        buffer_out + (size_t)FREEHAND_VCTX_HEADER_BYTES,
        required_bytes - (size_t)FREEHAND_VCTX_HEADER_BYTES
    );
    for (page_index = 0u; page_index < page_count; page_index += 1u) {
        vctx_status = freehand_vctx_validate_page_fields(&pages[page_index], page_count);
        if (vctx_status != FREEHAND_VCTX_OK) {
            return vctx_status;
        }
        if (freehand_vctx_write_page_record(&payload_writer, &pages[page_index]) != FREEHAND_STATUS_OK) {
            return FREEHAND_VCTX_ERR_BUFFER_SMALL;
        }
    }
    payload_crc = freehand_vctx_fnv64a_bytes(
        buffer_out + (size_t)FREEHAND_VCTX_HEADER_BYTES, payload_writer.offset
    );
    freehand_vctx_emit_header(buffer_out, page_count, sync_epoch_u32, payload_crc);
    *bytes_written_out = required_bytes;
    return FREEHAND_VCTX_OK;
}

static freehand_vctx_status_t freehand_vctx_parse_and_verify_header(
    freehand_wire_reader_t *reader,
    const uint8_t *buffer_in,
    size_t buffer_length,
    uint32_t *page_count_out,
    uint32_t *sync_epoch_out,
    uint64_t *payload_crc_out
) {
    /* Decoded magic bytes. */
    uint8_t magic_bytes[4] = {0u, 0u, 0u, 0u};
    /* Decoded format version and record byte size. */
    uint16_t format_ver = 0u;
    uint16_t record_bytes = 0u;
    /* Decoded and recomputed header FNV-64a digest. */
    uint64_t stored_hdr_crc = 0u;
    uint64_t expected_hdr_crc = 0u;

    if (buffer_length < (size_t)FREEHAND_VCTX_HEADER_BYTES) {
        return FREEHAND_VCTX_ERR_TRUNCATED;
    }
    (void)freehand_wire_get_bytes(reader, magic_bytes, 4u);
    (void)freehand_wire_get_u16_le(reader, &format_ver);
    (void)freehand_wire_get_u16_le(reader, &record_bytes);
    (void)freehand_wire_get_u32_le(reader, page_count_out);
    (void)freehand_wire_get_u32_le(reader, sync_epoch_out);
    (void)freehand_wire_get_u64_le(reader, payload_crc_out);
    (void)freehand_wire_get_u64_le(reader, &stored_hdr_crc);
    expected_hdr_crc = freehand_vctx_fnv64a_bytes(buffer_in, 24u);
    if (stored_hdr_crc != expected_hdr_crc) {
        return FREEHAND_VCTX_ERR_CORRUPT_CRC;
    }
    if ((magic_bytes[0] != FREEHAND_FHVC_MAGIC[0]) || (magic_bytes[1] != FREEHAND_FHVC_MAGIC[1])
        || (magic_bytes[2] != FREEHAND_FHVC_MAGIC[2]) || (magic_bytes[3] != FREEHAND_FHVC_MAGIC[3])) {
        return FREEHAND_VCTX_ERR_CORRUPT_CRC;
    }
    if ((format_ver != (uint16_t)FREEHAND_VCTX_FORMAT_VERSION)
        || (record_bytes != (uint16_t)FREEHAND_VCTX_RECORD_BYTES)) {
        return FREEHAND_VCTX_ERR_RANGE;
    }
    return FREEHAND_VCTX_OK;
}

static freehand_vctx_status_t freehand_vctx_decode_records(
    freehand_wire_reader_t *reader,
    freehand_vctx_page_t *pages_out,
    uint32_t decoded_count
) {
    /* Page decode index. */
    uint32_t page_index = 0u;

    for (page_index = 0u; page_index < decoded_count; page_index += 1u) {
        freehand_vctx_status_t field_status = FREEHAND_VCTX_OK;
        if (freehand_vctx_read_page_record(reader, &pages_out[page_index]) != FREEHAND_STATUS_OK) {
            return FREEHAND_VCTX_ERR_TRUNCATED;
        }
        field_status = freehand_vctx_validate_page_fields(&pages_out[page_index], decoded_count);
        if (field_status != FREEHAND_VCTX_OK) {
            return field_status;
        }
    }
    return (freehand_wire_reader_expect_eof(reader) == FREEHAND_STATUS_OK)
        ? FREEHAND_VCTX_OK
        : FREEHAND_VCTX_ERR_TRAILING_BYTES;
}

freehand_vctx_status_t freehand_vctx_deserialize_index(
    const uint8_t *buffer_in,
    size_t buffer_length,
    freehand_vctx_page_t *pages_out,
    uint32_t max_pages,
    uint32_t *page_count_out,
    uint32_t *sync_epoch_out
) {
    /* Bounded wire reader cursor. */
    freehand_wire_reader_t reader;
    /* Decoded header values. */
    uint32_t decoded_count = 0u;
    uint32_t decoded_epoch = 0u;
    uint64_t expected_payload_crc = 0u;
    uint64_t actual_payload_crc = 0u;
    /* Expected exact file byte size. */
    size_t expected_total = 0u;
    /* Intermediate status. */
    freehand_vctx_status_t status = FREEHAND_VCTX_OK;

    if ((buffer_in == NULL) || (page_count_out == NULL) || (sync_epoch_out == NULL)) {
        return FREEHAND_VCTX_ERR_NULL;
    }
    *page_count_out = 0u;
    *sync_epoch_out = 0u;
    (void)freehand_wire_reader_init(&reader, buffer_in, buffer_length);
    status = freehand_vctx_parse_and_verify_header(
        &reader, buffer_in, buffer_length, &decoded_count, &decoded_epoch, &expected_payload_crc
    );
    if (status == FREEHAND_VCTX_OK) {
        status = freehand_vctx_index_wire_bytes(decoded_count, &expected_total);
    }
    if (status != FREEHAND_VCTX_OK) {
        return status;
    }
    if (buffer_length != expected_total) {
        return (buffer_length < expected_total) ? FREEHAND_VCTX_ERR_TRUNCATED : FREEHAND_VCTX_ERR_TRAILING_BYTES;
    }
    if ((decoded_count > max_pages) || ((decoded_count > 0u) && (pages_out == NULL))) {
        return (decoded_count > max_pages) ? FREEHAND_VCTX_ERR_BUFFER_SMALL : FREEHAND_VCTX_ERR_NULL;
    }
    actual_payload_crc = freehand_vctx_fnv64a_bytes(
        buffer_in + (size_t)FREEHAND_VCTX_HEADER_BYTES,
        expected_total - (size_t)FREEHAND_VCTX_HEADER_BYTES
    );
    if (actual_payload_crc != expected_payload_crc) {
        return FREEHAND_VCTX_ERR_CORRUPT_CRC;
    }
    status = freehand_vctx_decode_records(&reader, pages_out, decoded_count);
    if (status != FREEHAND_VCTX_OK) {
        return status;
    }
    *page_count_out = decoded_count;
    *sync_epoch_out = decoded_epoch;
    return FREEHAND_VCTX_OK;
}
