/**
 * @file desktop/native/core/freehand_safe_memory.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements OS-independent, zero-allocation, bounds-checked memory, constant-time equality,
 *   volatile zeroization, UTF-8 text, integer, and JSON utilities for FreeHand's native desktop shell.
 *
 * @role        native-core-foundation
 * @invariants  zero OS headers | zero malloc/free | zero banned libc calls | <= 50 NLOC per function
 * @connects    freehand_safe_memory.h -> this -> freehand_bridge_protocol.c & platform backends
 * @depends
 *   - freehand_safe_memory.h: public types, status codes, capacities, and declarations.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_safe_memory.h"

freehand_status_t freehand_copy_memory(
    void *destination_bytes,
    size_t destination_capacity,
    const void *source_bytes,
    size_t byte_count
)
{
    /* Typed destination pointer for bounded byte copy. */
    uint8_t *destination_cursor = NULL;
    /* Typed source pointer for bounded byte copy. */
    const uint8_t *source_cursor = NULL;
    /* Loop counter bounded by byte_count and FREEHAND_MAX_SCAN_LIMIT. */
    size_t byte_index = 0u;

    if ((destination_bytes == NULL) || (source_bytes == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (byte_count > destination_capacity) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    if (byte_count > (size_t)FREEHAND_MAX_SCAN_LIMIT) {
        return FREEHAND_STATUS_OVERFLOW;
    }
    destination_cursor = (uint8_t *)destination_bytes;
    source_cursor = (const uint8_t *)source_bytes;
    for (byte_index = 0u; byte_index < byte_count; byte_index++) {
        destination_cursor[byte_index] = source_cursor[byte_index];
    }
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_zero_memory(
    void *destination_bytes,
    size_t destination_capacity,
    size_t byte_count
)
{
    /* Volatile destination cursor preventing dead-store elimination on secret buffers. */
    volatile uint8_t *destination_cursor = NULL;
    /* Loop counter bounded by byte_count and FREEHAND_MAX_SCAN_LIMIT. */
    size_t byte_index = 0u;

    if (destination_bytes == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (byte_count > destination_capacity) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    if (byte_count > (size_t)FREEHAND_MAX_SCAN_LIMIT) {
        return FREEHAND_STATUS_OVERFLOW;
    }
    destination_cursor = (volatile uint8_t *)destination_bytes;
    for (byte_index = 0u; byte_index < byte_count; byte_index++) {
        destination_cursor[byte_index] = 0u;
    }
    return FREEHAND_STATUS_OK;
}

bool freehand_is_memory_equal_constant_time(
    const void *left_bytes,
    const void *right_bytes,
    size_t byte_count
)
{
    /* Left byte view for constant-time XOR accumulation. */
    const uint8_t *left_cursor = NULL;
    /* Right byte view for constant-time XOR accumulation. */
    const uint8_t *right_cursor = NULL;
    /* Accumulated bitwise difference across all compared bytes. */
    uint8_t difference_mask = 0u;
    /* Loop counter traversing every byte without early exit. */
    size_t byte_index = 0u;

    if ((left_bytes == NULL) || (right_bytes == NULL)) {
        return false;
    }
    if (byte_count > (size_t)FREEHAND_MAX_SCAN_LIMIT) {
        return false;
    }
    left_cursor = (const uint8_t *)left_bytes;
    right_cursor = (const uint8_t *)right_bytes;
    for (byte_index = 0u; byte_index < byte_count; byte_index++) {
        difference_mask = (uint8_t)(difference_mask | (uint8_t)(left_cursor[byte_index] ^ right_cursor[byte_index]));
    }
    return difference_mask == 0u;
}

freehand_status_t freehand_measure_text_length(
    const char *text_buffer,
    size_t maximum_length,
    size_t *measured_length_out
)
{
    /* Clamped scan bound guaranteeing termination. */
    size_t scan_limit = 0u;
    /* Current byte position in text_buffer. */
    size_t character_index = 0u;

    if ((text_buffer == NULL) || (measured_length_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    scan_limit = maximum_length;
    if (scan_limit > (size_t)FREEHAND_MAX_SCAN_LIMIT) {
        scan_limit = (size_t)FREEHAND_MAX_SCAN_LIMIT;
    }
    for (character_index = 0u; character_index < scan_limit; character_index++) {
        if (text_buffer[character_index] == '\0') {
            *measured_length_out = character_index;
            return FREEHAND_STATUS_OK;
        }
    }
    *measured_length_out = scan_limit;
    return FREEHAND_STATUS_BUFFER_TOO_SMALL;
}

bool freehand_is_text_equal(
    const char *left_text,
    const char *right_text,
    size_t maximum_length
)
{
    /* Measured length of left_text. */
    size_t left_length = 0u;
    /* Measured length of right_text. */
    size_t right_length = 0u;
    /* Status of measuring left_text. */
    freehand_status_t left_status = FREEHAND_STATUS_INVALID_ARGUMENT;
    /* Status of measuring right_text. */
    freehand_status_t right_status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((left_text == NULL) || (right_text == NULL)) {
        return false;
    }
    left_status = freehand_measure_text_length(left_text, maximum_length, &left_length);
    right_status = freehand_measure_text_length(right_text, maximum_length, &right_length);
    if ((left_status != FREEHAND_STATUS_OK) || (right_status != FREEHAND_STATUS_OK)) {
        return false;
    }
    if (left_length != right_length) {
        return false;
    }
    return freehand_is_memory_equal_constant_time(left_text, right_text, left_length);
}

bool freehand_has_text_prefix(
    const char *text_buffer,
    const char *prefix_text,
    size_t maximum_length
)
{
    /* Measured length of text_buffer. */
    size_t text_length = 0u;
    /* Measured length of prefix_text. */
    size_t prefix_length = 0u;
    /* Status of measuring text_buffer. */
    freehand_status_t text_status = FREEHAND_STATUS_INVALID_ARGUMENT;
    /* Status of measuring prefix_text. */
    freehand_status_t prefix_status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((text_buffer == NULL) || (prefix_text == NULL)) {
        return false;
    }
    text_status = freehand_measure_text_length(text_buffer, maximum_length, &text_length);
    prefix_status = freehand_measure_text_length(prefix_text, maximum_length, &prefix_length);
    if ((text_status != FREEHAND_STATUS_OK) || (prefix_status != FREEHAND_STATUS_OK)) {
        return false;
    }
    if (prefix_length > text_length) {
        return false;
    }
    return freehand_is_memory_equal_constant_time(text_buffer, prefix_text, prefix_length);
}

freehand_status_t freehand_copy_text(
    char *destination_text,
    size_t destination_capacity,
    const char *source_text
)
{
    /* Measured length of source_text excluding NUL terminator. */
    size_t source_length = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((destination_text == NULL) || (source_text == NULL) || (destination_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_measure_text_length(source_text, destination_capacity, &source_length);
    if ((status != FREEHAND_STATUS_OK) || ((source_length + 1u) > destination_capacity)) {
        destination_text[0] = '\0';
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    status = freehand_copy_memory(destination_text, destination_capacity, source_text, source_length);
    if (status != FREEHAND_STATUS_OK) {
        destination_text[0] = '\0';
        return status;
    }
    destination_text[source_length] = '\0';
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_append_text(
    char *destination_text,
    size_t destination_capacity,
    const char *suffix_text
)
{
    /* Existing length of destination_text before append. */
    size_t existing_length = 0u;
    /* Length of suffix_text to append. */
    size_t suffix_length = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((destination_text == NULL) || (suffix_text == NULL) || (destination_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_measure_text_length(destination_text, destination_capacity, &existing_length);
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    status = freehand_measure_text_length(suffix_text, destination_capacity, &suffix_length);
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    if ((existing_length + suffix_length + 1u) > destination_capacity) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    status = freehand_copy_memory(
        destination_text + existing_length,
        destination_capacity - existing_length,
        suffix_text,
        suffix_length
    );
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    destination_text[existing_length + suffix_length] = '\0';
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_find_text_substring(
    const char *haystack_text,
    const char *needle_text,
    size_t maximum_length,
    size_t *found_index_out
)
{
    /* Measured length of haystack_text. */
    size_t haystack_length = 0u;
    /* Measured length of needle_text. */
    size_t needle_length = 0u;
    /* Candidate match offset inside haystack_text. */
    size_t start_index = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((haystack_text == NULL) || (needle_text == NULL) || (found_index_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_measure_text_length(haystack_text, maximum_length, &haystack_length);
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    status = freehand_measure_text_length(needle_text, maximum_length, &needle_length);
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    if ((needle_length == 0u) || (needle_length > haystack_length)) {
        return FREEHAND_STATUS_NOT_FOUND;
    }
    for (start_index = 0u; start_index <= (haystack_length - needle_length); start_index++) {
        if (freehand_is_memory_equal_constant_time(haystack_text + start_index, needle_text, needle_length)) {
            *found_index_out = start_index;
            return FREEHAND_STATUS_OK;
        }
    }
    return FREEHAND_STATUS_NOT_FOUND;
}

freehand_status_t freehand_format_unsigned_integer(
    uint64_t integer_value,
    char *destination_text,
    size_t destination_capacity
)
{
    /* Temporary buffer collecting base-10 digits in reverse order. */
    char reversed_digits[32];
    /* Count of decimal digits produced (at most 20 for uint64_t). */
    size_t digit_count = 0u;
    /* Output index while reversing digits into destination_text. */
    size_t write_index = 0u;
    /* Remaining quotient during decimal division. */
    uint64_t remaining_value = integer_value;

    if ((destination_text == NULL) || (destination_capacity < 2u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (remaining_value == 0u) {
        destination_text[0] = '0';
        destination_text[1] = '\0';
        return FREEHAND_STATUS_OK;
    }
    while ((remaining_value > 0u) && (digit_count < 24u)) {
        /* Next least-significant decimal digit. */
        uint64_t next_digit = remaining_value % 10u;

        reversed_digits[digit_count] = (char)('0' + (char)next_digit);
        digit_count++;
        remaining_value = remaining_value / 10u;
    }
    if ((digit_count + 1u) > destination_capacity) {
        destination_text[0] = '\0';
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    for (write_index = 0u; write_index < digit_count; write_index++) {
        destination_text[write_index] = reversed_digits[(digit_count - 1u) - write_index];
    }
    destination_text[digit_count] = '\0';
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_parse_unsigned_integer(
    const char *source_text,
    size_t maximum_length,
    uint64_t *parsed_value_out
)
{
    /* Length of source_text to parse. */
    size_t text_length = 0u;
    /* Current character position. */
    size_t character_index = 0u;
    /* Running parsed integer accumulator. */
    uint64_t accumulator = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((source_text == NULL) || (parsed_value_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_measure_text_length(source_text, maximum_length, &text_length);
    if ((status != FREEHAND_STATUS_OK) || (text_length == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    for (character_index = 0u; character_index < text_length; character_index++) {
        /* Current ASCII character under inspection. */
        char current_character = source_text[character_index];
        /* Numeric digit value 0..9. */
        uint64_t digit_value = 0u;

        if ((current_character < '0') || (current_character > '9')) {
            return FREEHAND_STATUS_INVALID_ARGUMENT;
        }
        digit_value = (uint64_t)(uint8_t)(current_character - '0');
        if (accumulator > ((UINT64_MAX - digit_value) / 10u)) {
            return FREEHAND_STATUS_OVERFLOW;
        }
        accumulator = (accumulator * 10u) + digit_value;
    }
    *parsed_value_out = accumulator;
    return FREEHAND_STATUS_OK;
}

static freehand_status_t freehand_append_single_escaped_json_byte(
    char *destination_text,
    size_t destination_capacity,
    char byte_value
)
{
    /* Single-byte NUL-terminated buffer for unescaped ASCII/UTF-8 bytes. */
    char literal_pair[2];

    if (byte_value == '"') {
        return freehand_append_text(destination_text, destination_capacity, "\\\"");
    }
    if (byte_value == '\\') {
        return freehand_append_text(destination_text, destination_capacity, "\\\\");
    }
    if (byte_value == '\n') {
        return freehand_append_text(destination_text, destination_capacity, "\\n");
    }
    if (byte_value == '\r') {
        return freehand_append_text(destination_text, destination_capacity, "\\r");
    }
    if (byte_value == '\t') {
        return freehand_append_text(destination_text, destination_capacity, "\\t");
    }
    if ((uint8_t)byte_value < 0x20u) {
        return freehand_append_text(destination_text, destination_capacity, " ");
    }
    literal_pair[0] = byte_value;
    literal_pair[1] = '\0';
    return freehand_append_text(destination_text, destination_capacity, literal_pair);
}

freehand_status_t freehand_append_json_escaped_text(
    char *destination_text,
    size_t destination_capacity,
    const char *source_text
)
{
    /* Measured length of source_text. */
    size_t source_length = 0u;
    /* Current byte position inside source_text. */
    size_t character_index = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((destination_text == NULL) || (source_text == NULL) || (destination_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_measure_text_length(source_text, (size_t)FREEHAND_MESSAGE_CAPACITY, &source_length);
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    for (character_index = 0u; character_index < source_length; character_index++) {
        status = freehand_append_single_escaped_json_byte(
            destination_text,
            destination_capacity,
            source_text[character_index]
        );
        if (status != FREEHAND_STATUS_OK) {
            return status;
        }
    }
    return FREEHAND_STATUS_OK;
}

static char freehand_decode_json_escape_character(char escape_code)
{
    if (escape_code == 'n') {
        return '\n';
    }
    if (escape_code == 'r') {
        return '\r';
    }
    if (escape_code == 't') {
        return '\t';
    }
    return escape_code;
}

static freehand_status_t freehand_decode_json_string_literal(
    const char *json_text,
    size_t json_length,
    size_t opening_quote_index,
    char *value_out,
    size_t value_capacity
)
{
    /* Current read offset inside json_text. */
    size_t cursor_index = opening_quote_index + 1u;
    /* Current write offset inside value_out. */
    size_t output_index = 0u;
    /* True when the preceding character was a JSON escape backslash. */
    bool is_escaped = false;

    while ((cursor_index < json_length) && (cursor_index < (size_t)FREEHAND_MESSAGE_CAPACITY)) {
        /* Byte read from json_text at cursor_index. */
        char current_character = json_text[cursor_index];

        if (is_escaped) {
            if ((output_index + 1u) >= value_capacity) {
                value_out[0] = '\0';
                return FREEHAND_STATUS_BUFFER_TOO_SMALL;
            }
            value_out[output_index] = freehand_decode_json_escape_character(current_character);
            output_index++;
            is_escaped = false;
        } else if (current_character == '\\') {
            is_escaped = true;
        } else if (current_character == '"') {
            value_out[output_index] = '\0';
            return FREEHAND_STATUS_OK;
        } else {
            if ((output_index + 1u) >= value_capacity) {
                value_out[0] = '\0';
                return FREEHAND_STATUS_BUFFER_TOO_SMALL;
            }
            value_out[output_index] = current_character;
            output_index++;
        }
        cursor_index++;
    }
    value_out[0] = '\0';
    return FREEHAND_STATUS_NOT_FOUND;
}

static size_t freehand_skip_json_spaces(const char *json_text, size_t json_length, size_t start_index)
{
    /* Cursor advancing across ASCII spaces and tabs. */
    size_t cursor_index = start_index;

    while ((cursor_index < json_length) && ((json_text[cursor_index] == ' ') || (json_text[cursor_index] == '\t'))) {
        cursor_index++;
    }
    return cursor_index;
}

freehand_status_t freehand_extract_json_string_field(
    const char *json_text,
    const char *key_name,
    char *value_out,
    size_t value_capacity
)
{
    /* Quoted key pattern built as "<key_name>". */
    char key_pattern[FREEHAND_SHORT_TEXT_CAPACITY];
    /* Measured byte length of json_text. */
    size_t json_length = 0u;
    /* Measured byte length of key_pattern. */
    size_t pattern_length = 0u;
    /* Offset where key_pattern begins in json_text. */
    size_t found_index = 0u;
    /* Offset advanced past whitespace and colon to opening quote. */
    size_t cursor_index = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((json_text == NULL) || (key_name == NULL) || (value_out == NULL) || (value_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    value_out[0] = '\0';
    status = freehand_measure_text_length(json_text, (size_t)FREEHAND_MESSAGE_CAPACITY, &json_length);
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_copy_text(key_pattern, sizeof(key_pattern), "\"");
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(key_pattern, sizeof(key_pattern), key_name);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(key_pattern, sizeof(key_pattern), "\"");
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_measure_text_length(key_pattern, sizeof(key_pattern), &pattern_length);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_find_text_substring(json_text, key_pattern, json_length + 1u, &found_index);
    }
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    cursor_index = freehand_skip_json_spaces(json_text, json_length, found_index + pattern_length);
    if ((cursor_index >= json_length) || (json_text[cursor_index] != ':')) {
        return FREEHAND_STATUS_NOT_FOUND;
    }
    cursor_index = freehand_skip_json_spaces(json_text, json_length, cursor_index + 1u);
    if ((cursor_index >= json_length) || (json_text[cursor_index] != '"')) {
        return FREEHAND_STATUS_NOT_FOUND;
    }
    return freehand_decode_json_string_literal(json_text, json_length, cursor_index, value_out, value_capacity);
}
