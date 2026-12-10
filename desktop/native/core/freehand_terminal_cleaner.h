/**
 * @file desktop/native/core/freehand_terminal_cleaner.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Pure ISO C99 O(N) finite-state-machine cleaner that strips ANSI CSI/OSC escape sequences,
 *   collapses carriage-return progress-bar redraws, and limits runs of blank lines without
 *   heap allocation or regular-expression overhead.
 *
 * @role        native-core-terminal-cleaner
 * @invariants  zero OS headers | zero heap allocation | zero banned libc calls | O(N) single pass
 * @connects    freehand_safe_memory.h -> this -> freehand_terminal_cleaner.c & freehand_native_abi.c
 * @depends
 *   - freehand_safe_memory.h: status codes and fixed-width types.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_native_core_binding.py
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_TERMINAL_CLEANER_H
#define FREEHAND_NATIVE_TERMINAL_CLEANER_H

#include "freehand_safe_memory.h"

freehand_status_t freehand_clean_terminal_output_utf8(
    const char *raw_input,
    size_t raw_input_length,
    char *clean_output,
    size_t clean_output_capacity,
    size_t *clean_output_length_out,
    size_t *stripped_bytes_out
);

#endif /* FREEHAND_NATIVE_TERMINAL_CLEANER_H */
