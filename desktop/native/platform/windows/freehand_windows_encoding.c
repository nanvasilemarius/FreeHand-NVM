/**
 * @file desktop/native/platform/windows/freehand_windows_encoding.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements bounded UTF-16 text utilities, UTF-8 <-> UTF-16 conversion, Windows filesystem
 *   probes, and the Windows Platform Abstraction Layer identity/browser-launch functions.
 *
 * @role        windows-pal-encoding
 * @invariants  zero heap allocation | zero banned libc calls | <= 45 NLOC per function
 * @connects    freehand_windows_encoding.h -> this -> all platform/windows modules
 * @depends
 *   - freehand_windows_encoding.h: declarations and core types.
 *   - <shellapi.h>: ShellExecuteW for opening external http(s) URLs in default Windows browser.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 Win64 UCRT
 */

#include "freehand_windows_encoding.h"

#include <shellapi.h>

const char *freehand_platform_identifier(void)
{
    return "win32";
}

freehand_platform_kind_t freehand_platform_kind(void)
{
    return FREEHAND_PLATFORM_WINDOWS_WEBVIEW2;
}

freehand_status_t freehand_platform_open_external_url(const char *external_url_utf8)
{
    /* UTF-16 buffer for ShellExecuteW URL launch. */
    wchar_t wide_url[FREEHAND_URL_CAPACITY];
    /* Conversion status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if (external_url_utf8 == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (!freehand_has_text_prefix(external_url_utf8, "http://", (size_t)FREEHAND_URL_CAPACITY)
            && !freehand_has_text_prefix(external_url_utf8, "https://", (size_t)FREEHAND_URL_CAPACITY)) {
        return FREEHAND_STATUS_ORIGIN_REJECTED;
    }
    status = freehand_convert_utf8_to_wide(external_url_utf8, wide_url, (size_t)FREEHAND_URL_CAPACITY);
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    (void)ShellExecuteW(NULL, L"open", wide_url, NULL, NULL, SW_SHOWNORMAL);
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_measure_wide_text_length(
    const wchar_t *wide_text,
    size_t maximum_length,
    size_t *measured_length_out
)
{
    /* Upper scan ceiling. */
    size_t scan_limit = 0u;
    /* Current UTF-16 code-unit index. */
    size_t unit_index = 0u;

    if ((wide_text == NULL) || (measured_length_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    scan_limit = maximum_length;
    if (scan_limit > (size_t)FREEHAND_MAX_SCAN_LIMIT) {
        scan_limit = (size_t)FREEHAND_MAX_SCAN_LIMIT;
    }
    for (unit_index = 0u; unit_index < scan_limit; unit_index++) {
        if (wide_text[unit_index] == L'\0') {
            *measured_length_out = unit_index;
            return FREEHAND_STATUS_OK;
        }
    }
    *measured_length_out = scan_limit;
    return FREEHAND_STATUS_BUFFER_TOO_SMALL;
}

bool freehand_has_wide_prefix(
    const wchar_t *wide_text,
    const wchar_t *prefix_text,
    size_t maximum_length
)
{
    /* Measured length of wide_text. */
    size_t text_length = 0u;
    /* Measured length of prefix_text. */
    size_t prefix_length = 0u;
    /* Status for wide_text measurement. */
    freehand_status_t text_status = FREEHAND_STATUS_INVALID_ARGUMENT;
    /* Status for prefix_text measurement. */
    freehand_status_t prefix_status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((wide_text == NULL) || (prefix_text == NULL)) {
        return false;
    }
    text_status = freehand_measure_wide_text_length(wide_text, maximum_length, &text_length);
    prefix_status = freehand_measure_wide_text_length(prefix_text, maximum_length, &prefix_length);
    if ((text_status != FREEHAND_STATUS_OK) || (prefix_status != FREEHAND_STATUS_OK)) {
        return false;
    }
    if (prefix_length > text_length) {
        return false;
    }
    return freehand_is_memory_equal_constant_time(wide_text, prefix_text, prefix_length * sizeof(wchar_t));
}

freehand_status_t freehand_copy_wide_text(
    wchar_t *destination_text,
    size_t destination_capacity,
    const wchar_t *source_text
)
{
    /* Measured UTF-16 length of source_text. */
    size_t source_length = 0u;
    /* Loop index across UTF-16 code units. */
    size_t unit_index = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((destination_text == NULL) || (source_text == NULL) || (destination_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_measure_wide_text_length(source_text, destination_capacity, &source_length);
    if ((status != FREEHAND_STATUS_OK) || ((source_length + 1u) > destination_capacity)) {
        destination_text[0] = L'\0';
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    for (unit_index = 0u; unit_index < source_length; unit_index++) {
        destination_text[unit_index] = source_text[unit_index];
    }
    destination_text[source_length] = L'\0';
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_append_wide_text(
    wchar_t *destination_text,
    size_t destination_capacity,
    const wchar_t *suffix_text
)
{
    /* Existing UTF-16 length of destination_text. */
    size_t existing_length = 0u;
    /* UTF-16 length of suffix_text. */
    size_t suffix_length = 0u;
    /* Loop index across appended code units. */
    size_t unit_index = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((destination_text == NULL) || (suffix_text == NULL) || (destination_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_measure_wide_text_length(destination_text, destination_capacity, &existing_length);
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_measure_wide_text_length(suffix_text, destination_capacity, &suffix_length);
    }
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    if ((existing_length + suffix_length + 1u) > destination_capacity) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    for (unit_index = 0u; unit_index < suffix_length; unit_index++) {
        destination_text[existing_length + unit_index] = suffix_text[unit_index];
    }
    destination_text[existing_length + suffix_length] = L'\0';
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_convert_utf8_to_wide(
    const char *utf8_text,
    wchar_t *wide_out,
    size_t wide_capacity
)
{
    /* Byte length of input UTF-8 string. */
    size_t utf8_length = 0u;
    /* Count of wide code units produced by MultiByteToWideChar. */
    int converted_units = 0;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((utf8_text == NULL) || (wide_out == NULL) || (wide_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    wide_out[0] = L'\0';
    status = freehand_measure_text_length(utf8_text, (size_t)FREEHAND_MESSAGE_CAPACITY, &utf8_length);
    if ((status != FREEHAND_STATUS_OK) || (utf8_length == 0u)) {
        return status;
    }
    if (wide_capacity > (size_t)FREEHAND_MAX_SCAN_LIMIT) {
        return FREEHAND_STATUS_OVERFLOW;
    }
    converted_units = MultiByteToWideChar(
        CP_UTF8,
        0u,
        utf8_text,
        (int)(utf8_length + 1u),
        wide_out,
        (int)wide_capacity
    );
    if (converted_units <= 0) {
        wide_out[0] = L'\0';
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_convert_wide_to_utf8(
    const wchar_t *wide_text,
    char *utf8_out,
    size_t utf8_capacity
)
{
    /* Code-unit length of input UTF-16 string. */
    size_t wide_length = 0u;
    /* Byte count produced by WideCharToMultiByte. */
    int converted_bytes = 0;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((wide_text == NULL) || (utf8_out == NULL) || (utf8_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    utf8_out[0] = '\0';
    status = freehand_measure_wide_text_length(wide_text, (size_t)FREEHAND_MESSAGE_CAPACITY, &wide_length);
    if ((status != FREEHAND_STATUS_OK) || (wide_length == 0u)) {
        return status;
    }
    if (utf8_capacity > (size_t)FREEHAND_MAX_SCAN_LIMIT) {
        return FREEHAND_STATUS_OVERFLOW;
    }
    converted_bytes = WideCharToMultiByte(
        CP_UTF8,
        0u,
        wide_text,
        (int)(wide_length + 1u),
        utf8_out,
        (int)utf8_capacity,
        NULL,
        NULL
    );
    if (converted_bytes <= 0) {
        utf8_out[0] = '\0';
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    return FREEHAND_STATUS_OK;
}

bool freehand_is_windows_file_present(const wchar_t *file_path)
{
    /* Win32 file attributes returned for file_path. */
    DWORD attributes = INVALID_FILE_ATTRIBUTES;

    if (file_path == NULL) {
        return false;
    }
    attributes = GetFileAttributesW(file_path);
    return (attributes != INVALID_FILE_ATTRIBUTES) && ((attributes & FILE_ATTRIBUTE_DIRECTORY) == 0u);
}

bool freehand_is_windows_directory_present(const wchar_t *directory_path)
{
    /* Win32 file attributes returned for directory_path. */
    DWORD attributes = INVALID_FILE_ATTRIBUTES;

    if (directory_path == NULL) {
        return false;
    }
    attributes = GetFileAttributesW(directory_path);
    return (attributes != INVALID_FILE_ATTRIBUTES) && ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0u);
}
