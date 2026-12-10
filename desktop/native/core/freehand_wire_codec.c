/**
 * @file desktop/native/core/freehand_wire_codec.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements FreeHand's endian-neutral Little-Endian binary stream codec in pure ISO C99
 *   with subtraction-checked remaining-capacity guards, zero pointer casting, and zero libc calls.
 *
 * @role        native-core-wire-codec
 * @invariants  zero struct casts | zero unaligned access | subtraction bounds checks | <= 55 NLOC/fn
 * @connects    freehand_wire_codec.h -> this -> freehand_vctx_index_codec.c
 * @depends
 *   - freehand_wire_codec.h: writer and reader cursor contracts.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 8)
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_wire_codec.h"

static bool freehand_wire_writer_has_space(const freehand_wire_writer_t *writer, size_t need_bytes) {
    if ((writer == NULL) || (writer->buffer == NULL) || (writer->offset > writer->capacity)) {
        return false;
    }
    return (writer->capacity - writer->offset) >= need_bytes;
}

static bool freehand_wire_reader_has_bytes(const freehand_wire_reader_t *reader, size_t need_bytes) {
    if ((reader == NULL) || (reader->buffer == NULL) || (reader->offset > reader->length)) {
        return false;
    }
    return (reader->length - reader->offset) >= need_bytes;
}

freehand_status_t freehand_wire_writer_init(
    freehand_wire_writer_t *writer_out,
    uint8_t *buffer,
    size_t capacity
) {
    if ((writer_out == NULL) || (buffer == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    writer_out->buffer = buffer;
    writer_out->capacity = capacity;
    writer_out->offset = 0u;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_wire_reader_init(
    freehand_wire_reader_t *reader_out,
    const uint8_t *buffer,
    size_t length
) {
    if ((reader_out == NULL) || (buffer == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    reader_out->buffer = buffer;
    reader_out->length = length;
    reader_out->offset = 0u;
    return FREEHAND_STATUS_OK;
}

size_t freehand_wire_reader_remaining(const freehand_wire_reader_t *reader) {
    if ((reader == NULL) || (reader->offset > reader->length)) {
        return 0u;
    }
    return reader->length - reader->offset;
}

freehand_status_t freehand_wire_reader_expect_eof(const freehand_wire_reader_t *reader) {
    if ((reader == NULL) || (reader->buffer == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (reader->offset != reader->length) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_wire_put_u16_le(freehand_wire_writer_t *writer, uint16_t value) {
    if (!freehand_wire_writer_has_space(writer, 2u)) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    writer->buffer[writer->offset] = (uint8_t)(value & 0xFFu);
    writer->buffer[writer->offset + 1u] = (uint8_t)((value >> 8u) & 0xFFu);
    writer->offset += 2u;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_wire_put_u32_le(freehand_wire_writer_t *writer, uint32_t value) {
    /* Byte loop index for explicit shift emission. */
    size_t byte_index = 0u;

    if (!freehand_wire_writer_has_space(writer, 4u)) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    for (byte_index = 0u; byte_index < 4u; byte_index += 1u) {
        writer->buffer[writer->offset + byte_index] =
            (uint8_t)((value >> (uint32_t)(byte_index * 8u)) & 0xFFu);
    }
    writer->offset += 4u;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_wire_put_u64_le(freehand_wire_writer_t *writer, uint64_t value) {
    /* Byte loop index for explicit shift emission. */
    size_t byte_index = 0u;

    if (!freehand_wire_writer_has_space(writer, 8u)) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    for (byte_index = 0u; byte_index < 8u; byte_index += 1u) {
        writer->buffer[writer->offset + byte_index] =
            (uint8_t)((value >> (uint64_t)(byte_index * 8u)) & 0xFFu);
    }
    writer->offset += 8u;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_wire_put_bytes(
    freehand_wire_writer_t *writer,
    const uint8_t *source_bytes,
    size_t byte_count
) {
    /* Byte loop index. */
    size_t byte_index = 0u;

    if (byte_count == 0u) {
        return (writer != NULL) ? FREEHAND_STATUS_OK : FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (source_bytes == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (!freehand_wire_writer_has_space(writer, byte_count)) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    for (byte_index = 0u; byte_index < byte_count; byte_index += 1u) {
        writer->buffer[writer->offset + byte_index] = source_bytes[byte_index];
    }
    writer->offset += byte_count;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_wire_get_u16_le(freehand_wire_reader_t *reader, uint16_t *value_out) {
    /* Low byte extracted safely as uint16_t. */
    uint16_t low_byte = 0u;
    /* High byte extracted safely as uint16_t. */
    uint16_t high_byte = 0u;

    if (value_out == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (!freehand_wire_reader_has_bytes(reader, 2u)) {
        *value_out = 0u;
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    low_byte = (uint16_t)reader->buffer[reader->offset];
    high_byte = (uint16_t)reader->buffer[reader->offset + 1u];
    *value_out = (uint16_t)(low_byte | (uint16_t)(high_byte << 8u));
    reader->offset += 2u;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_wire_get_u32_le(freehand_wire_reader_t *reader, uint32_t *value_out) {
    /* Accumulated 32-bit Little-Endian integer. */
    uint32_t accumulated = 0u;
    /* Byte loop index. */
    size_t byte_index = 0u;

    if (value_out == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (!freehand_wire_reader_has_bytes(reader, 4u)) {
        *value_out = 0u;
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    for (byte_index = 0u; byte_index < 4u; byte_index += 1u) {
        accumulated |=
            ((uint32_t)reader->buffer[reader->offset + byte_index]) << (uint32_t)(byte_index * 8u);
    }
    *value_out = accumulated;
    reader->offset += 4u;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_wire_get_u64_le(freehand_wire_reader_t *reader, uint64_t *value_out) {
    /* Accumulated 64-bit Little-Endian integer. */
    uint64_t accumulated = 0u;
    /* Byte loop index. */
    size_t byte_index = 0u;

    if (value_out == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (!freehand_wire_reader_has_bytes(reader, 8u)) {
        *value_out = 0u;
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    for (byte_index = 0u; byte_index < 8u; byte_index += 1u) {
        accumulated |=
            ((uint64_t)reader->buffer[reader->offset + byte_index]) << (uint64_t)(byte_index * 8u);
    }
    *value_out = accumulated;
    reader->offset += 8u;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_wire_get_bytes(
    freehand_wire_reader_t *reader,
    uint8_t *destination_bytes,
    size_t byte_count
) {
    /* Byte loop index. */
    size_t byte_index = 0u;

    if (byte_count == 0u) {
        return (reader != NULL) ? FREEHAND_STATUS_OK : FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (destination_bytes == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (!freehand_wire_reader_has_bytes(reader, byte_count)) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    for (byte_index = 0u; byte_index < byte_count; byte_index += 1u) {
        destination_bytes[byte_index] = reader->buffer[reader->offset + byte_index];
    }
    reader->offset += byte_count;
    return FREEHAND_STATUS_OK;
}
