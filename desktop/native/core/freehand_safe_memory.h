/**
 * @file desktop/native/core/freehand_safe_memory.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   OS-independent pure ISO C99 bounds-checked memory, constant-time comparison, volatile secret
 *   zeroization, UTF-8 text, UTF-16 code-unit, integer, and JSON string helpers shared across
 *   Windows, Linux, macOS, and Android backends with zero heap allocation and zero banned libc APIs.
 *
 * @role        native-core-foundation
 * @invariants  zero OS headers | zero heap allocation | constant-time secret compare | zero macros
 * @connects    <stdint.h>, <stdbool.h>, <stddef.h> -> this -> desktop/native core and platform modules
 * @depends
 *   - <stdint.h>: fixed-width integer types.
 *   - <stdbool.h>: explicit boolean predicate return type.
 *   - <stddef.h>: portable size_t definition.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_CORE_SAFE_MEMORY_H
#define FREEHAND_NATIVE_CORE_SAFE_MEMORY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * Fixed static buffer capacities shared across every platform backend (zero heap allocation).
 */
enum freehand_buffer_capacities {
    FREEHAND_PATH_CAPACITY = 1024u,
    FREEHAND_URL_CAPACITY = 2048u,
    FREEHAND_SHORT_TEXT_CAPACITY = 256u,
    FREEHAND_MESSAGE_CAPACITY = 16384u,
    FREEHAND_COMMAND_LINE_CAPACITY = 4096u,
    FREEHAND_MAX_SCAN_LIMIT = 65536u
};

/**
 * Explicit status codes returned by every fallible FreeHand native function.
 */
typedef enum freehand_status_code {
    FREEHAND_STATUS_OK = 0,
    FREEHAND_STATUS_INVALID_ARGUMENT = 1,
    FREEHAND_STATUS_BUFFER_TOO_SMALL = 2,
    FREEHAND_STATUS_NOT_FOUND = 3,
    FREEHAND_STATUS_OVERFLOW = 4,
    FREEHAND_STATUS_SYSTEM_ERROR = 5,
    FREEHAND_STATUS_ORIGIN_REJECTED = 6
} freehand_status_t;

typedef char freehand_static_check_uint16_size[(sizeof(uint16_t) == 2u) ? 1 : -1];

/**
 * Copies byte_count bytes from source_bytes to destination_bytes after checking capacity bounds.
 */
freehand_status_t freehand_copy_memory(
    void *destination_bytes,
    size_t destination_capacity,
    const void *source_bytes,
    size_t byte_count
);

/**
 * Overwrites byte_count bytes of destination_bytes with zero via volatile writes (cannot be elided).
 */
freehand_status_t freehand_zero_memory(
    void *destination_bytes,
    size_t destination_capacity,
    size_t byte_count
);

/**
 * Constant-time equality comparison across byte_count bytes (zero secret-dependent branches).
 */
bool freehand_is_memory_equal_constant_time(
    const void *left_bytes,
    const void *right_bytes,
    size_t byte_count
);

/**
 * Computes bounded length of a NUL-terminated UTF-8 string up to maximum_length bytes.
 */
freehand_status_t freehand_measure_text_length(
    const char *text_buffer,
    size_t maximum_length,
    size_t *measured_length_out
);

/**
 * Returns true when two NUL-terminated UTF-8 strings match in constant time for equal lengths.
 */
bool freehand_is_text_equal(
    const char *left_text,
    const char *right_text,
    size_t maximum_length
);

/**
 * Returns true when text_buffer begins with every byte of prefix_text.
 */
bool freehand_has_text_prefix(
    const char *text_buffer,
    const char *prefix_text,
    size_t maximum_length
);

/**
 * Copies a bounded NUL-terminated UTF-8 string into destination_text with guaranteed NUL termination.
 */
freehand_status_t freehand_copy_text(
    char *destination_text,
    size_t destination_capacity,
    const char *source_text
);

/**
 * Appends a bounded NUL-terminated UTF-8 string onto destination_text with guaranteed NUL termination.
 */
freehand_status_t freehand_append_text(
    char *destination_text,
    size_t destination_capacity,
    const char *suffix_text
);

/**
 * Finds the first byte index of needle_text inside haystack_text within maximum_length bytes.
 */
freehand_status_t freehand_find_text_substring(
    const char *haystack_text,
    const char *needle_text,
    size_t maximum_length,
    size_t *found_index_out
);

/**
 * Formats an unsigned 64-bit integer as base-10 ASCII text without stdio formatting (R-LIB-6).
 */
freehand_status_t freehand_format_unsigned_integer(
    uint64_t integer_value,
    char *destination_text,
    size_t destination_capacity
);

/**
 * Parses a base-10 unsigned 64-bit integer with overflow checking without atoi/strtoul (R-LIB-3).
 */
freehand_status_t freehand_parse_unsigned_integer(
    const char *source_text,
    size_t maximum_length,
    uint64_t *parsed_value_out
);

/**
 * Appends source_text escaped for safe inclusion inside a JSON double-quoted string literal.
 */
freehand_status_t freehand_append_json_escaped_text(
    char *destination_text,
    size_t destination_capacity,
    const char *source_text
);

/**
 * Extracts a JSON string value for key_name from a flat JSON object into value_out.
 */
freehand_status_t freehand_extract_json_string_field(
    const char *json_text,
    const char *key_name,
    char *value_out,
    size_t value_capacity
);

#endif /* FREEHAND_NATIVE_CORE_SAFE_MEMORY_H */
