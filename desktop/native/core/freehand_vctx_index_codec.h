/**
 * @file desktop/native/core/freehand_vctx_index_codec.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares the torn-write-resistant, endian-neutral FHVC v1 binary serializer and deserializer
 *   for FreeHand's 4,096-page Virtual Context table. Protects header and payload independently
 *   with dual FNV-64a CRCs and validates every decoded field against MISRA Directive 4.14.
 *
 * @role        native-core-vctx-index-codec
 * @invariants  zero struct casts | dual FNV-64a CRCs | Little-Endian wire order | strict field audit
 * @connects    freehand_vctx_types.h, freehand_wire_codec.h -> this -> ABI v3 & L3 store
 * @depends
 *   - <stddef.h>: portable size_t length.
 *   - <stdint.h>: exact-width unsigned integer types.
 *   - freehand_vctx_types.h: page descriptor and fault status codes.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 9)
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_CORE_VCTX_INDEX_CODEC_H
#define FREEHAND_NATIVE_CORE_VCTX_INDEX_CODEC_H

#include <stddef.h>
#include <stdint.h>

#include "freehand_vctx_types.h"

/**
 * Computes exact FHVC v1 serialized byte size for page_count entries with overflow checking.
 */
freehand_vctx_status_t freehand_vctx_index_wire_bytes(uint32_t page_count, size_t *bytes_out);

/**
 * Serializes pages[0..page_count-1] into canonical Little-Endian FHVC v1 format with a 32-byte
 * dual-CRC64 header (header_crc64 + payload_crc64 + sync_epoch_u32).
 */
freehand_vctx_status_t freehand_vctx_serialize_index(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    uint32_t sync_epoch_u32,
    uint8_t *buffer_out,
    size_t buffer_capacity,
    size_t *bytes_written_out
);

/**
 * Deserializes and rigorously validates an FHVC v1 byte stream into pages_out[0..max_pages-1],
 * rejecting corrupted headers/payloads, truncated or trailing bytes, and invalid page invariants.
 */
freehand_vctx_status_t freehand_vctx_deserialize_index(
    const uint8_t *buffer_in,
    size_t buffer_length,
    freehand_vctx_page_t *pages_out,
    uint32_t max_pages,
    uint32_t *page_count_out,
    uint32_t *sync_epoch_out
);

#endif /* FREEHAND_NATIVE_CORE_VCTX_INDEX_CODEC_H */
