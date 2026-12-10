/**
 * @file desktop/native/platform/windows/freehand_windows_encoding.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Bounds-checked UTF-16 wide text helpers and UTF-8 <-> UTF-16 conversions using Win32 APIs,
 *   plus the Windows implementation of freehand_platform.h.
 *
 * @role        windows-pal-encoding
 * @invariants  zero heap allocation | zero banned libc calls | explicit upper bounds on every loop
 * @connects    core/freehand_safe_memory.h & core/freehand_platform.h -> this -> platform/windows modules
 * @depends
 *   - <windows.h>: MultiByteToWideChar, WideCharToMultiByte, ShellExecuteW.
 *   - freehand_safe_memory.h & freehand_platform.h: core status codes and PAL contract.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 Win64 UCRT
 */

#ifndef FREEHAND_NATIVE_WINDOWS_ENCODING_H
#define FREEHAND_NATIVE_WINDOWS_ENCODING_H

#if !defined(WIN32_LEAN_AND_MEAN)
#define WIN32_LEAN_AND_MEAN (1)
#endif
#include <windows.h>

#include "freehand_platform.h"
#include "freehand_safe_memory.h"

freehand_status_t freehand_measure_wide_text_length(
    const wchar_t *wide_text,
    size_t maximum_length,
    size_t *measured_length_out
);

bool freehand_has_wide_prefix(
    const wchar_t *wide_text,
    const wchar_t *prefix_text,
    size_t maximum_length
);

freehand_status_t freehand_copy_wide_text(
    wchar_t *destination_text,
    size_t destination_capacity,
    const wchar_t *source_text
);

freehand_status_t freehand_append_wide_text(
    wchar_t *destination_text,
    size_t destination_capacity,
    const wchar_t *suffix_text
);

freehand_status_t freehand_convert_utf8_to_wide(
    const char *utf8_text,
    wchar_t *wide_out,
    size_t wide_capacity
);

freehand_status_t freehand_convert_wide_to_utf8(
    const wchar_t *wide_text,
    char *utf8_out,
    size_t utf8_capacity
);

bool freehand_is_windows_file_present(const wchar_t *file_path);
bool freehand_is_windows_directory_present(const wchar_t *directory_path);

#endif /* FREEHAND_NATIVE_WINDOWS_ENCODING_H */
