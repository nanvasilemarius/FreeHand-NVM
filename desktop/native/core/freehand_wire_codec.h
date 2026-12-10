/**
 * @file desktop/native/core/freehand_wire_codec.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares FreeHand's endian-safe, alignment-safe, strict-aliasing-safe Little-Endian binary
 *   stream reader and writer in pure ISO C99. Every field is encoded/decoded byte-by-byte through
 *   subtraction-checked bounds with zero struct casts and zero banned libc calls.
 *
 * @role        native-core-wire-codec
 * @invariants  zero struct casts | zero strict-aliasing UB | Little-Endian wire order | MISRA 11.3
 * @connects    freehand_safe_memory.h -> this -> freehand_vctx_index_codec.{h,c}
 * @depends
 *   - <stdbool.h>: explicit predicate return type.
 *   - <stddef.h>: portable size_t length type.
 *   - <stdint.h>: exact-width unsigned integers.
 *   - freehand_safe_memory.h: freehand_status_t contract.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 8)
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_CORE_WIRE_CODEC_H
#define FREEHAND_NATIVE_CORE_WIRE_CODEC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freehand_safe_memory.h"

/**
 * Bounded mutable byte-stream writer cursor for Little-Endian binary serialization.
 */
typedef struct freehand_wire_writer {
    /* Caller-owned destination byte buffer. */
    uint8_t *buffer;
    /* Total byte capacity of buffer. */
    size_t capacity;
    /* Current byte write offset in [0, capacity]. */
    size_t offset;
} freehand_wire_writer_t;

/**
 * Bounded read-only byte-stream reader cursor for Little-Endian binary deserialization.
 */
typedef struct freehand_wire_reader {
    /* Caller-owned read-only source byte buffer. */
    const uint8_t *buffer;
    /* Total readable byte length of buffer. */
    size_t length;
    /* Current byte read offset in [0, length]. */
    size_t offset;
} freehand_wire_reader_t;

/**
 * Initializes a wire writer cursor after checking buffer and capacity validity.
 */
freehand_status_t freehand_wire_writer_init(
    freehand_wire_writer_t *writer_out,
    uint8_t *buffer,
    size_t capacity
);

/**
 * Initializes a wire reader cursor after checking buffer validity.
 */
freehand_status_t freehand_wire_reader_init(
    freehand_wire_reader_t *reader_out,
    const uint8_t *buffer,
    size_t length
);

/**
 * Returns remaining readable bytes in reader without overflow.
 */
size_t freehand_wire_reader_remaining(const freehand_wire_reader_t *reader);

/**
 * Verifies that reader has consumed every single byte (rejects trailing garbage).
 */
freehand_status_t freehand_wire_reader_expect_eof(const freehand_wire_reader_t *reader);

/**
 * Appends a uint16_t in canonical Little-Endian byte order.
 */
freehand_status_t freehand_wire_put_u16_le(freehand_wire_writer_t *writer, uint16_t value);

/**
 * Appends a uint32_t in canonical Little-Endian byte order.
 */
freehand_status_t freehand_wire_put_u32_le(freehand_wire_writer_t *writer, uint32_t value);

/**
 * Appends a uint64_t in canonical Little-Endian byte order.
 */
freehand_status_t freehand_wire_put_u64_le(freehand_wire_writer_t *writer, uint64_t value);

/**
 * Appends an exact raw byte slice with subtraction-checked remaining capacity.
 */
freehand_status_t freehand_wire_put_bytes(
    freehand_wire_writer_t *writer,
    const uint8_t *source_bytes,
    size_t byte_count
);

/**
 * Reads a canonical Little-Endian uint16_t byte-by-byte (zero unaligned access).
 */
freehand_status_t freehand_wire_get_u16_le(freehand_wire_reader_t *reader, uint16_t *value_out);

/**
 * Reads a canonical Little-Endian uint32_t byte-by-byte (zero unaligned access).
 */
freehand_status_t freehand_wire_get_u32_le(freehand_wire_reader_t *reader, uint32_t *value_out);

/**
 * Reads a canonical Little-Endian uint64_t byte-by-byte (zero unaligned access).
 */
freehand_status_t freehand_wire_get_u64_le(freehand_wire_reader_t *reader, uint64_t *value_out);

/**
 * Reads an exact raw byte slice into destination_bytes with bounds validation.
 */
freehand_status_t freehand_wire_get_bytes(
    freehand_wire_reader_t *reader,
    uint8_t *destination_bytes,
    size_t byte_count
);

#endif /* FREEHAND_NATIVE_CORE_WIRE_CODEC_H */
