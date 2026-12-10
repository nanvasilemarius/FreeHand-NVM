/**
 * @file desktop/native/core/freehand_log_sanitizer.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares FreeHand's pure ISO C99 multi-level log sanitizer (ABI v4) that strips ANSI escape
 *   sequences and CR/LF/NUL control bytes (CWE-117 log injection defense), redacts API keys and
 *   bearer tokens into [REDACTED], and preserves valid UTF-8 boundaries with zero heap allocation.
 *
 * @role        native-core-log-sanitizer
 * @invariants  zero OS headers | zero heap | zero printf | CWE-117 safe | UTF-8 safe truncation
 * @connects    freehand_safe_memory.h -> this -> freehand_native_abi.h & event_log.py
 * @depends
 *   - <stddef.h>: portable size_t length.
 *   - <stdint.h>: exact-width unsigned integers.
 *   - freehand_safe_memory.h: freehand_status_t status contract.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 11)
 * @abi         ISO C99 freestanding-compatible core (ABI v4)
 */

#ifndef FREEHAND_NATIVE_CORE_LOG_SANITIZER_H
#define FREEHAND_NATIVE_CORE_LOG_SANITIZER_H

#include <stddef.h>
#include <stdint.h>

#include "freehand_safe_memory.h"

/**
 * Sanitizes raw_input[0..raw_length-1] into clean_out[0..clean_capacity-1] as a NUL-terminated
 * single-line UTF-8 string free of ANSI escapes, CR/LF log injection, and known credential tokens.
 * Reports exact written byte length and number of secret spans redacted.
 */
freehand_status_t freehand_sanitize_log_message(
    const char *raw_input,
    size_t raw_length,
    char *clean_out,
    size_t clean_capacity,
    size_t *clean_length_out,
    uint32_t *redactions_out
);

#endif /* FREEHAND_NATIVE_CORE_LOG_SANITIZER_H */
