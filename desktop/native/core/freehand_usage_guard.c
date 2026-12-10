/**
 * @file desktop/native/core/freehand_usage_guard.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements strict bounds clamping and credential-leak redaction for usage telemetry notes.
 *
 * @role        native-core-usage-guard
 * @invariants  zero OS headers | zero heap allocation | zero banned libc calls | <= 50 NLOC per function
 * @connects    freehand_usage_guard.h -> this -> test_freehand_native_core.c
 * @depends
 *   - freehand_usage_guard.h: usage sample types and bounds constants.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_usage_guard.h"

static const uint64_t FREEHAND_USAGE_MAX_TOKENS = 1000000000ULL;
static const uint64_t FREEHAND_USAGE_MAX_COST_MICRODOLLARS = 100000000000ULL;

static bool freehand_matches_token_at(
    const char *text,
    size_t text_length,
    size_t offset,
    const char *pattern,
    size_t pattern_length
)
{
    /* Byte index within pattern. */
    size_t index = 0u;

    if ((offset > text_length) || (pattern_length > (text_length - offset))) {
        return false;
    }
    for (index = 0u; index < pattern_length; index++) {
        if (text[offset + index] != pattern[index]) {
            return false;
        }
    }
    return true;
}

freehand_status_t freehand_validate_usage_sample(
    const freehand_usage_sample_t *raw_sample,
    freehand_usage_sample_t *clean_out
)
{
    if ((raw_sample == NULL) || (clean_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    clean_out->input_tokens = raw_sample->input_tokens;
    clean_out->output_tokens = raw_sample->output_tokens;
    clean_out->cost_microdollars = raw_sample->cost_microdollars;
    clean_out->window_used_tenths = raw_sample->window_used_tenths;
    clean_out->window_minutes = raw_sample->window_minutes;
    if (clean_out->input_tokens > FREEHAND_USAGE_MAX_TOKENS) {
        clean_out->input_tokens = FREEHAND_USAGE_MAX_TOKENS;
    }
    if (clean_out->output_tokens > FREEHAND_USAGE_MAX_TOKENS) {
        clean_out->output_tokens = FREEHAND_USAGE_MAX_TOKENS;
    }
    if (clean_out->cost_microdollars > FREEHAND_USAGE_MAX_COST_MICRODOLLARS) {
        clean_out->cost_microdollars = FREEHAND_USAGE_MAX_COST_MICRODOLLARS;
    }
    if (clean_out->window_used_tenths > (uint32_t)FREEHAND_USAGE_MAX_PERCENT_TENTHS) {
        clean_out->window_used_tenths = (uint32_t)FREEHAND_USAGE_MAX_PERCENT_TENTHS;
    }
    if (clean_out->window_minutes > (uint32_t)FREEHAND_USAGE_MAX_WINDOW_MINUTES) {
        clean_out->window_minutes = (uint32_t)FREEHAND_USAGE_MAX_WINDOW_MINUTES;
    }
    return FREEHAND_STATUS_OK;
}

bool freehand_contains_secret_pattern(
    const char *text,
    size_t max_bytes
)
{
    /* Measured input length within max_bytes. */
    size_t length = 0u;
    /* Current scan offset inside text. */
    size_t offset = 0u;

    if ((text == NULL) || (max_bytes == 0u)) {
        return false;
    }
    if (freehand_measure_text_length(text, max_bytes, &length) != FREEHAND_STATUS_OK) {
        length = max_bytes;
    }
    for (offset = 0u; offset < length; offset++) {
        if (freehand_matches_token_at(text, length, offset, "sk-", 3u)
                || freehand_matches_token_at(text, length, offset, "ghp_", 4u)
                || freehand_matches_token_at(text, length, offset, "gho_", 4u)
                || freehand_matches_token_at(text, length, offset, "Bearer ", 7u)
                || freehand_matches_token_at(text, length, offset, "eyJ", 3u)) {
            return true;
        }
    }
    return false;
}

freehand_status_t freehand_sanitize_usage_note(
    const char *raw_note,
    char *clean_out,
    size_t clean_capacity
)
{
    /* Measured length of raw_note. */
    size_t raw_length = 0u;
    /* Read cursor in raw_note. */
    size_t read_index = 0u;
    /* Write cursor in clean_out. */
    size_t write_index = 0u;

    if ((raw_note == NULL) || (clean_out == NULL) || (clean_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    clean_out[0] = '\0';
    if (freehand_contains_secret_pattern(raw_note, clean_capacity)) {
        return freehand_copy_text(clean_out, clean_capacity, "[redacted]");
    }
    if (freehand_measure_text_length(raw_note, clean_capacity, &raw_length) != FREEHAND_STATUS_OK) {
        raw_length = clean_capacity - 1u;
    }
    for (read_index = 0u; (read_index < raw_length) && ((write_index + 1u) < clean_capacity); read_index++) {
        /* Unsigned byte for control-character filtering. */
        unsigned char byte_value = (unsigned char)raw_note[read_index];

        if ((byte_value >= 32u) && (byte_value != 127u)) {
            clean_out[write_index] = (char)byte_value;
            write_index++;
        }
    }
    clean_out[write_index] = '\0';
    return FREEHAND_STATUS_OK;
}
