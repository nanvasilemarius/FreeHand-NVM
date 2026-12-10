/**
 * @file desktop/native/core/freehand_terminal_cleaner.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements single-pass deterministic ANSI escape-sequence stripping and carriage-return
 *   progress-bar collapsing in pure ISO C99.
 *
 * @role        native-core-terminal-cleaner
 * @invariants  zero OS headers | zero heap allocation | zero banned libc | <= 55 NLOC per function
 * @connects    freehand_terminal_cleaner.h -> this -> freehand_native_abi.c
 * @depends
 *   - freehand_terminal_cleaner.h: public declaration and status codes.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_native_core_binding.py
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_terminal_cleaner.h"

typedef enum freehand_ansi_parser_state {
    FREEHAND_ANSI_STATE_TEXT = 0,
    FREEHAND_ANSI_STATE_ESC = 1,
    FREEHAND_ANSI_STATE_CSI = 2,
    FREEHAND_ANSI_STATE_OSC = 3,
    FREEHAND_ANSI_STATE_OSC_ESC = 4
} freehand_ansi_parser_state_t;

typedef struct freehand_cleaner_cursor {
    /* Current parser state across ANSI escape boundaries. */
    freehand_ansi_parser_state_t state;
    /* Start offset of the active line in clean_output for carriage-return collapsing. */
    size_t line_start_offset;
    /* Current write offset inside clean_output. */
    size_t write_offset;
    /* Consecutive newline count for limiting runs of empty lines to 3. */
    uint32_t consecutive_newlines;
    /* True when a carriage return was seen and the next non-CR byte restarts the line. */
    bool pending_carriage_reset;
} freehand_cleaner_cursor_t;

static freehand_status_t freehand_emit_clean_byte(
    freehand_cleaner_cursor_t *cursor,
    unsigned char byte_value,
    char *clean_output,
    size_t clean_output_capacity
)
{
    if (byte_value == (unsigned char)'\r') {
        cursor->pending_carriage_reset = true;
        return FREEHAND_STATUS_OK;
    }
    if (byte_value == (unsigned char)'\n') {
        cursor->pending_carriage_reset = false;
        cursor->consecutive_newlines++;
        if (cursor->consecutive_newlines > 3u) {
            return FREEHAND_STATUS_OK;
        }
        if ((cursor->write_offset + 1u) >= clean_output_capacity) {
            return FREEHAND_STATUS_BUFFER_TOO_SMALL;
        }
        clean_output[cursor->write_offset] = '\n';
        cursor->write_offset++;
        cursor->line_start_offset = cursor->write_offset;
        return FREEHAND_STATUS_OK;
    }
    if (cursor->pending_carriage_reset) {
        cursor->write_offset = cursor->line_start_offset;
        cursor->pending_carriage_reset = false;
    }
    cursor->consecutive_newlines = 0u;
    if ((cursor->write_offset + 1u) >= clean_output_capacity) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    clean_output[cursor->write_offset] = (char)byte_value;
    cursor->write_offset++;
    return FREEHAND_STATUS_OK;
}

static bool freehand_step_ansi_escape(freehand_cleaner_cursor_t *cursor, unsigned char byte_value)
{
    if (cursor->state == FREEHAND_ANSI_STATE_ESC) {
        if (byte_value == (unsigned char)'[') {
            cursor->state = FREEHAND_ANSI_STATE_CSI;
        } else if (byte_value == (unsigned char)']') {
            cursor->state = FREEHAND_ANSI_STATE_OSC;
        } else {
            cursor->state = FREEHAND_ANSI_STATE_TEXT;
        }
        return true;
    }
    if (cursor->state == FREEHAND_ANSI_STATE_CSI) {
        if ((byte_value >= 0x40u) && (byte_value <= 0x7Eu)) {
            cursor->state = FREEHAND_ANSI_STATE_TEXT;
        }
        return true;
    }
    if (cursor->state == FREEHAND_ANSI_STATE_OSC) {
        if (byte_value == 0x07u) {
            cursor->state = FREEHAND_ANSI_STATE_TEXT;
        } else if (byte_value == 0x1Bu) {
            cursor->state = FREEHAND_ANSI_STATE_OSC_ESC;
        }
        return true;
    }
    if (cursor->state == FREEHAND_ANSI_STATE_OSC_ESC) {
        cursor->state = (byte_value == (unsigned char)'\\') ? FREEHAND_ANSI_STATE_TEXT : FREEHAND_ANSI_STATE_OSC;
        return true;
    }
    return false;
}

freehand_status_t freehand_clean_terminal_output_utf8(
    const char *raw_input,
    size_t raw_input_length,
    char *clean_output,
    size_t clean_output_capacity,
    size_t *clean_output_length_out,
    size_t *stripped_bytes_out
)
{
    /* Single-pass finite-state-machine cursor. */
    freehand_cleaner_cursor_t cursor;
    /* Read offset across raw_input. */
    size_t read_offset = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_OK;

    if ((raw_input == NULL) || (clean_output == NULL) || (clean_output_capacity == 0u)
            || (clean_output_length_out == NULL) || (stripped_bytes_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_zero_memory(&cursor, sizeof(cursor), sizeof(cursor));
    clean_output[0] = '\0';
    for (read_offset = 0u; read_offset < raw_input_length; read_offset++) {
        /* Current raw input byte. */
        unsigned char byte_value = (unsigned char)raw_input[read_offset];

        if (cursor.state != FREEHAND_ANSI_STATE_TEXT) {
            (void)freehand_step_ansi_escape(&cursor, byte_value);
            continue;
        }
        if (byte_value == 0x1Bu) {
            cursor.state = FREEHAND_ANSI_STATE_ESC;
            continue;
        }
        status = freehand_emit_clean_byte(&cursor, byte_value, clean_output, clean_output_capacity);
        if (status != FREEHAND_STATUS_OK) {
            clean_output[cursor.write_offset] = '\0';
            return status;
        }
    }
    clean_output[cursor.write_offset] = '\0';
    *clean_output_length_out = cursor.write_offset;
    *stripped_bytes_out = (raw_input_length >= cursor.write_offset) ? (raw_input_length - cursor.write_offset) : 0u;
    return FREEHAND_STATUS_OK;
}
