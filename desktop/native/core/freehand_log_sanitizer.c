/**
 * @file desktop/native/core/freehand_log_sanitizer.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements FreeHand's O(N), zero-heap ISO C99 log sanitizer defending against CWE-117 log
 *   forging and accidental credential/token leakage in verbose multi-level logs.
 *
 * @role        native-core-log-sanitizer
 * @invariants  zero OS headers | zero heap | zero banned libc | UTF-8 boundary safe | <= 55 NLOC/fn
 * @connects    freehand_log_sanitizer.h -> this -> freehand_native_abi.c
 * @depends
 *   - freehand_log_sanitizer.h: sanitizer contract.
 *   - freehand_memory_guard.h: disjoint buffer validation.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 11)
 * @abi         ISO C99 freestanding-compatible core (ABI v4)
 */

#include "freehand_log_sanitizer.h"

#include <stdbool.h>

#include "freehand_memory_guard.h"

static const char FREEHAND_LOG_REDACTED[] = "[REDACTED]";
static const size_t FREEHAND_LOG_REDACTED_LEN = 10u;

static uint8_t freehand_log_lower_ascii(uint8_t byte_val) {
    if ((byte_val >= (uint8_t)'A') && (byte_val <= (uint8_t)'Z')) {
        return (uint8_t)(byte_val + 32u);
    }
    return byte_val;
}

static bool freehand_log_is_token_body_char(uint8_t byte_val) {
    bool is_alpha = ((byte_val >= (uint8_t)'a') && (byte_val <= (uint8_t)'z'))
        || ((byte_val >= (uint8_t)'A') && (byte_val <= (uint8_t)'Z'));
    bool is_digit = (byte_val >= (uint8_t)'0') && (byte_val <= (uint8_t)'9');
    return is_alpha || is_digit || (byte_val == (uint8_t)'_') || (byte_val == (uint8_t)'-')
        || (byte_val == (uint8_t)'.') || (byte_val == (uint8_t)'/') || (byte_val == (uint8_t)'+')
        || (byte_val == (uint8_t)'=');
}

static bool freehand_log_matches_prefix_ci(
    const uint8_t *bytes,
    size_t length,
    size_t pos,
    const char *prefix,
    size_t prefix_len
) {
    /* Comparison cursor. */
    size_t idx = 0u;

    if ((pos > length) || ((length - pos) < prefix_len)) {
        return false;
    }
    for (idx = 0u; idx < prefix_len; idx += 1u) {
        if (freehand_log_lower_ascii(bytes[pos + idx]) != freehand_log_lower_ascii((uint8_t)prefix[idx])) {
            return false;
        }
    }
    return true;
}

static size_t freehand_log_match_secret_span(const uint8_t *bytes, size_t length, size_t pos) {
    /* Secret prefixes (lowercase for case-insensitive matching). */
    static const char *const PREFIXES[10] = {
        "bearer ", "sk-", "aiza", "ghp_", "gho_", "github_pat_", "akia", "xoxb-", "api_key=", "token="
    };
    static const size_t PREFIX_LENS[10] = {7u, 3u, 4u, 4u, 4u, 11u, 4u, 5u, 8u, 6u};
    /* Prefix scan index. */
    uint32_t idx = 0u;
    /* End cursor for matched secret token. */
    size_t end_pos = pos;

    for (idx = 0u; idx < 10u; idx += 1u) {
        size_t plen = PREFIX_LENS[idx];
        if (!freehand_log_matches_prefix_ci(bytes, length, pos, PREFIXES[idx], plen)) {
            continue;
        }
        end_pos = pos + plen;
        while ((end_pos < length) && freehand_log_is_token_body_char(bytes[end_pos])) {
            end_pos += 1u;
        }
        if ((end_pos - (pos + plen)) >= 6u) {
            return end_pos - pos;
        }
    }
    return 0u;
}

static size_t freehand_log_skip_ansi_escape(const uint8_t *bytes, size_t length, size_t pos) {
    /* Escape scan cursor. */
    size_t cursor = pos + 1u;

    if (cursor >= length) {
        return 1u;
    }
    if (bytes[cursor] == (uint8_t)'[') {
        cursor += 1u;
        while ((cursor < length) && ((bytes[cursor] < 0x40u) || (bytes[cursor] > 0x7Eu))) {
            cursor += 1u;
        }
        if (cursor < length) {
            cursor += 1u;
        }
        return cursor - pos;
    }
    if (bytes[cursor] == (uint8_t)']') {
        cursor += 1u;
        while ((cursor < length) && (bytes[cursor] != 0x07u)) {
            if ((bytes[cursor] == 0x1Bu) && ((cursor + 1u) < length) && (bytes[cursor + 1u] == (uint8_t)'\\')) {
                cursor += 2u;
                return cursor - pos;
            }
            cursor += 1u;
        }
        if (cursor < length) {
            cursor += 1u;
        }
        return cursor - pos;
    }
    return 2u;
}

static size_t freehand_log_trim_utf8_tail(const uint8_t *out_bytes, size_t written_len) {
    /* Backtrack cursor to avoid splitting a multi-byte UTF-8 sequence. */
    size_t trimmed = written_len;
    /* Continuation byte count. */
    size_t cont = 0u;

    while ((trimmed > 0u) && ((out_bytes[trimmed - 1u] & 0xC0u) == 0x80u) && (cont < 3u)) {
        trimmed -= 1u;
        cont += 1u;
    }
    if ((trimmed > 0u) && ((out_bytes[trimmed - 1u] & 0xC0u) == 0xC0u)) {
        uint8_t lead = out_bytes[trimmed - 1u];
        size_t expected = ((lead & 0xF8u) == 0xF0u) ? 4u : (((lead & 0xF0u) == 0xE0u) ? 3u : 2u);
        if ((cont + 1u) < expected) {
            trimmed -= 1u;
        }
    }
    return trimmed;
}

static size_t freehand_log_append_redacted(char *clean_out, size_t max_write, size_t out_pos) {
    /* Copy cursor. */
    size_t idx = 0u;
    /* Updated write offset. */
    size_t next_pos = out_pos;

    for (idx = 0u; (idx < FREEHAND_LOG_REDACTED_LEN) && (next_pos < max_write); idx += 1u) {
        clean_out[next_pos] = FREEHAND_LOG_REDACTED[idx];
        next_pos += 1u;
    }
    return next_pos;
}

freehand_status_t freehand_sanitize_log_message(
    const char *raw_input,
    size_t raw_length,
    char *clean_out,
    size_t clean_capacity,
    size_t *clean_length_out,
    uint32_t *redactions_out
) {
    /* Input byte view. */
    const uint8_t *in_bytes = (const uint8_t *)raw_input;
    /* Maximum writable bytes excluding trailing NUL. */
    size_t max_write = 0u;
    /* Input and output cursors. */
    size_t in_pos = 0u;
    size_t out_pos = 0u;
    /* Redaction counter. */
    uint32_t redactions = 0u;

    if ((clean_out == NULL) || (clean_length_out == NULL) || (redactions_out == NULL) || (clean_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if ((raw_length > 0u) && (raw_input == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if ((raw_length > 0u) && !freehand_guard_ranges_disjoint(raw_input, raw_length, clean_out, clean_capacity)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    max_write = clean_capacity - 1u;
    while ((in_pos < raw_length) && (out_pos < max_write)) {
        uint8_t byte_val = in_bytes[in_pos];
        size_t secret_span = 0u;
        if (byte_val == 0x1Bu) {
            in_pos += freehand_log_skip_ansi_escape(in_bytes, raw_length, in_pos);
            continue;
        }
        secret_span = freehand_log_match_secret_span(in_bytes, raw_length, in_pos);
        if (secret_span > 0u) {
            out_pos = freehand_log_append_redacted(clean_out, max_write, out_pos);
            in_pos += secret_span;
            redactions += 1u;
            continue;
        }
        if ((byte_val == (uint8_t)'\r') || (byte_val == (uint8_t)'\n') || (byte_val == (uint8_t)'\t')) {
            clean_out[out_pos] = ' ';
            out_pos += 1u;
        } else if ((byte_val >= 0x20u) && (byte_val != 0x7Fu)) {
            clean_out[out_pos] = (char)byte_val;
            out_pos += 1u;
        }
        in_pos += 1u;
    }
    out_pos = freehand_log_trim_utf8_tail((const uint8_t *)clean_out, out_pos);
    clean_out[out_pos] = '\0';
    *clean_length_out = out_pos;
    *redactions_out = redactions;
    return FREEHAND_STATUS_OK;
}
