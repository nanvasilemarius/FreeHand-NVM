/**
 * @file desktop/native/tests/test_freehand_native_core.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Standalone pure ISO C99 unit test suite verifying FreeHand's OS-independent native core
 *   (safe memory, constant-time equality, volatile zeroization, loopback origin guard, bridge
 *   JSON RPC protocol, bootstrap script) and Windows 11 PAL backend (WebView2 discovery, Job Object).
 *
 * @role        native-unit-tests
 * @invariants  zero heap allocation | zero banned libc calls | deterministic offline verification
 * @connects    core/freehand_safe_memory.h, core/freehand_bridge_protocol.h -> this
 * @depends
 *   - core/freehand_safe_memory.h & core/freehand_bridge_protocol.h.
 *   - platform/windows modules when compiled on Windows.
 * @verified_by desktop/native/build.ps1 -Test & desktop/native/tools/freehand_static_audit.py
 * @abi         ISO C99 console test binary
 */

#include "freehand_bridge_protocol.h"
#include "freehand_cache_stack.h"
#include "freehand_context_budget.h"
#include "freehand_native_abi.h"
#include "freehand_platform.h"
#include "freehand_safe_memory.h"
#include "freehand_usage_guard.h"

#if defined(_WIN32)
#include "freehand_windows_dialogs.h"
#include "freehand_windows_server.h"
#include "freehand_windows_webview.h"
#else
#include <unistd.h>
#endif

static void freehand_write_test_line(const char *message_text)
{
    /* Byte length of message_text. */
    size_t length = 0u;

    if (freehand_measure_text_length(message_text, (size_t)FREEHAND_SHORT_TEXT_CAPACITY, &length)
            != FREEHAND_STATUS_OK) {
        return;
    }
#if defined(_WIN32)
    {
        /* Win32 standard output handle. */
        HANDLE stdout_handle = GetStdHandle(STD_OUTPUT_HANDLE);
        /* Bytes written by WriteFile. */
        DWORD written = 0u;

        if (stdout_handle != INVALID_HANDLE_VALUE) {
            (void)WriteFile(stdout_handle, message_text, (DWORD)length, &written, NULL);
            (void)WriteFile(stdout_handle, "\r\n", 2u, &written, NULL);
        }
    }
#else
    {
        /* Bytes written to POSIX standard output. */
        ssize_t written_message = write(STDOUT_FILENO, message_text, length);
        /* Bytes written for trailing newline. */
        ssize_t written_newline = 0;

        if (written_message >= 0) {
            written_newline = write(STDOUT_FILENO, "\n", 1u);
        }
        (void)written_newline;
    }
#endif
}

static bool freehand_test_core_memory_and_crypto_hygiene(void)
{
    /* Secret buffer verified to wipe to all zeros via volatile write. */
    uint8_t secret_token[32];
    /* All-zero reference buffer for constant-time comparison. */
    uint8_t expected_zero[32];
    /* Bounded text scratch buffer. */
    char text_buffer[64];
    /* Parsed 64-bit integer result. */
    uint64_t parsed_value = 0u;
    /* Loop counter initializing secret_token. */
    size_t index = 0u;

    for (index = 0u; index < sizeof(secret_token); index++) {
        secret_token[index] = (uint8_t)(0xA5u ^ (uint8_t)index);
        expected_zero[index] = 0u;
    }
    if (freehand_is_memory_equal_constant_time(secret_token, expected_zero, sizeof(secret_token))) {
        return false;
    }
    if (freehand_zero_memory(secret_token, sizeof(secret_token), sizeof(secret_token)) != FREEHAND_STATUS_OK) {
        return false;
    }
    if (!freehand_is_memory_equal_constant_time(secret_token, expected_zero, sizeof(secret_token))) {
        return false;
    }
    if (freehand_format_unsigned_integer(987654321u, text_buffer, sizeof(text_buffer)) != FREEHAND_STATUS_OK) {
        return false;
    }
    if (!freehand_is_text_equal(text_buffer, "987654321", sizeof(text_buffer))) {
        return false;
    }
    if (freehand_parse_unsigned_integer("987654321", sizeof(text_buffer), &parsed_value) != FREEHAND_STATUS_OK) {
        return false;
    }
    if (parsed_value != 987654321u) {
        return false;
    }
    return freehand_parse_unsigned_integer("999999999999999999999999", 32u, &parsed_value) == FREEHAND_STATUS_OVERFLOW;
}

static bool freehand_test_core_protocol_and_origin_guard(void)
{
    /* Extracted loopback origin buffer. */
    char origin_utf8[FREEHAND_URL_CAPACITY];
    /* Built JSON RPC reply buffer. */
    char reply_json[FREEHAND_URL_CAPACITY];
    /* Extracted replyId field buffer. */
    char reply_id[64];
    /* Generated JS bridge bootstrap buffer. */
    char bootstrap_script[FREEHAND_MESSAGE_CAPACITY];
    /* Substring index for script verification. */
    size_t found_index = 0u;

    if (freehand_extract_loopback_origin_utf8(
            "http://127.0.0.1:54321/?token=0123456789abcdef",
            origin_utf8,
            sizeof(origin_utf8)) != FREEHAND_STATUS_OK) {
        return false;
    }
    if (!freehand_is_text_equal(origin_utf8, "http://127.0.0.1:54321", sizeof(origin_utf8))) {
        return false;
    }
    if (!freehand_is_allowed_loopback_url_utf8("http://127.0.0.1:54321/?token=abc", origin_utf8)) {
        return false;
    }
    if (freehand_is_allowed_loopback_url_utf8("http://127.0.0.1:543210/evil", origin_utf8)) {
        return false;
    }
    if (freehand_is_allowed_loopback_url_utf8("https://evil.example/", origin_utf8)) {
        return false;
    }
    if (freehand_build_bridge_reply_json("77", "C:\\Users\\Test", false, reply_json, sizeof(reply_json))
            != FREEHAND_STATUS_OK) {
        return false;
    }
    if (freehand_extract_json_string_field(reply_json, "replyId", reply_id, sizeof(reply_id)) != FREEHAND_STATUS_OK) {
        return false;
    }
    if (!freehand_is_text_equal(reply_id, "77", sizeof(reply_id))) {
        return false;
    }
    if (freehand_build_bridge_bootstrap_script(
            "win32",
            "window.chrome.webview.postMessage(obj)",
            "",
            bootstrap_script,
            sizeof(bootstrap_script)) != FREEHAND_STATUS_OK) {
        return false;
    }
    return freehand_find_text_substring(
        bootstrap_script,
        "window.freehandDesktop",
        sizeof(bootstrap_script),
        &found_index
    ) == FREEHAND_STATUS_OK;
}

static bool freehand_test_context_budget_and_usage_guard(void)
{
    /* Context budget test input. */
    freehand_context_budget_input_t budget_in;
    /* Context budget computed report. */
    freehand_context_budget_report_t budget_out;
    /* Unclamped raw usage sample. */
    freehand_usage_sample_t raw_sample;
    /* Clamped safe usage sample. */
    freehand_usage_sample_t clean_sample;
    /* Sanitized usage note output buffer. */
    char clean_note[128];

    (void)freehand_zero_memory(&budget_in, sizeof(budget_in), sizeof(budget_in));
    budget_in.system_tokens = 2000u;
    budget_in.messages_tokens = 30000u;
    budget_in.tool_calls_tokens = 8000u;
    budget_in.tool_outputs_tokens = 45000u;
    budget_in.reasoning_tokens = 5000u;
    budget_in.window_tokens = 100000u;
    budget_in.reserve_tokens = 15000u;
    if (freehand_compute_context_budget(&budget_in, &budget_out) != FREEHAND_STATUS_OK) {
        return false;
    }
    if ((budget_out.total_used_tokens != 90000u) || (budget_out.usable_window_tokens != 85000u)
            || (budget_out.free_headroom_tokens != 10000u) || (budget_out.used_percent_tenths != 900u)
            || (!budget_out.is_near_limit) || budget_out.is_overflowing) {
        return false;
    }
    raw_sample.input_tokens = 999999999999ULL;
    raw_sample.output_tokens = 500u;
    raw_sample.cost_microdollars = 999999999999999ULL;
    raw_sample.window_used_tenths = 2500u;
    raw_sample.window_minutes = 999999u;
    if (freehand_validate_usage_sample(&raw_sample, &clean_sample) != FREEHAND_STATUS_OK) {
        return false;
    }
    if ((clean_sample.window_used_tenths != 1000u) || (clean_sample.window_minutes != 525600u)) {
        return false;
    }
    if (!freehand_contains_secret_pattern("error: Bearer abc123456789", 64u)) {
        return false;
    }
    if (freehand_sanitize_usage_note("leaked sk-1234567890abcdef", clean_note, sizeof(clean_note)) != FREEHAND_STATUS_OK) {
        return false;
    }
    return freehand_is_text_equal(clean_note, "[redacted]", sizeof(clean_note));
}

static bool freehand_test_cache_stack_and_economics(void)
{
    /* Previous turn flat cache stack. */
    freehand_cache_stack_t prev_stack;
    /* Current turn flat cache stack with diverged frame 2. */
    freehand_cache_stack_t curr_stack;
    /* Matched frame count. */
    uint32_t matched_frames = 0u;
    /* Matched token count. */
    uint64_t matched_tokens = 0u;
    /* Economics test input. */
    freehand_cache_economics_input_t econ_in;
    /* Economics report for hot cache. */
    freehand_cache_economics_report_t hot_out;
    /* Economics report for cold cache (1-2 days later). */
    freehand_cache_economics_report_t cold_out;

    if ((freehand_cache_stack_reset(&prev_stack) != FREEHAND_STATUS_OK)
            || (freehand_cache_stack_reset(&curr_stack) != FREEHAND_STATUS_OK)) {
        return false;
    }
    (void)freehand_cache_stack_push(&prev_stack, 11u, 22u, 2000u, FREEHAND_CACHE_TIER_PINNED, false);
    (void)freehand_cache_stack_push(&prev_stack, 33u, 44u, 8000u, FREEHAND_CACHE_TIER_HISTORY, false);
    (void)freehand_cache_stack_push(&prev_stack, 55u, 66u, 5000u, FREEHAND_CACHE_TIER_VOLATILE, false);
    (void)freehand_cache_stack_push(&curr_stack, 11u, 22u, 2000u, FREEHAND_CACHE_TIER_PINNED, false);
    (void)freehand_cache_stack_push(&curr_stack, 33u, 44u, 8000u, FREEHAND_CACHE_TIER_HISTORY, false);
    (void)freehand_cache_stack_push(&curr_stack, 99u, 88u, 4000u, FREEHAND_CACHE_TIER_VOLATILE, true);
    if (freehand_cache_stack_longest_prefix_match(&prev_stack, &curr_stack, &matched_frames, &matched_tokens)
            != FREEHAND_STATUS_OK) {
        return false;
    }
    if ((matched_frames != 2u) || (matched_tokens != 10000u)) {
        return false;
    }
    (void)freehand_zero_memory(&econ_in, sizeof(econ_in), sizeof(econ_in));
    econ_in.input_tokens = 100000u;
    econ_in.cached_read_tokens = 85000u;
    econ_in.remaining_after_prune_tokens = 60000u;
    econ_in.pruned_tokens = 40000u;
    econ_in.input_rate_microdollars_per_million = 5000000u;
    econ_in.cached_rate_microdollars_per_million = 500000u;
    econ_in.write_rate_microdollars_per_million = 6250000u;
    econ_in.elapsed_seconds = 60u;
    econ_in.ttl_seconds = 300u;
    econ_in.matched_prefix_frames = matched_frames;
    if (freehand_compute_cache_economics(&econ_in, &hot_out) != FREEHAND_STATUS_OK) {
        return false;
    }
    if ((!hot_out.is_cache_hot) || (hot_out.cache_hit_tenths != 850u) || (hot_out.prune_breakeven_turns < 10u)
            || hot_out.is_prune_economical) {
        return false;
    }
    econ_in.elapsed_seconds = 86400u;
    if (freehand_compute_cache_economics(&econ_in, &cold_out) != FREEHAND_STATUS_OK) {
        return false;
    }
    return (!cold_out.is_cache_hot) && (cold_out.prune_bust_microdollars == 0u)
        && (cold_out.prune_breakeven_turns == 0u) && cold_out.is_prune_economical;
}

static bool freehand_test_terminal_cleaner_and_offline_stack(void)
{
    /* Sample ANSI + CR progress-bar output. */
    const char *raw_log = "\x1b[32mPASS\x1b[0m\nLoad 10%\rLoad 100%\n\n\n\n\nEnd";
    /* Cleaned UTF-8 output buffer. */
    char clean_log[128];
    /* Cleaned byte length. */
    size_t clean_len = 0u;
    /* Stripped byte count. */
    size_t stripped = 0u;
    /* Offline stack entries to serialize and select from. */
    freehand_offline_stack_entry_t entries[4];
    /* Deserialized entries read back from FHCS binary buffer. */
    freehand_offline_stack_entry_t loaded[4];
    /* Binary FHCS buffer. */
    uint8_t binary_buf[512];
    /* Bytes written by FHCS serializer. */
    size_t binary_len = 0u;
    /* Deserialized entry count. */
    uint32_t loaded_count = 0u;
    /* Selection mask returned by Smart Stack Selector. */
    uint8_t keep_mask[4];
    /* Smart selection report. */
    freehand_abi_smart_select_report_t select_report;
    /* Query keyword Bloom signature. */
    uint64_t query_bloom = 0u;
    /* Measured length of raw_log. */
    size_t raw_len = 0u;

    if (freehand_abi_version() != (uint32_t)FREEHAND_NATIVE_ABI_VERSION) {
        return false;
    }
    if (freehand_measure_text_length(raw_log, 128u, &raw_len) != FREEHAND_STATUS_OK) {
        return false;
    }
    if (freehand_abi_clean_terminal_output(
            raw_log,
            raw_len,
            clean_log,
            sizeof(clean_log),
            &clean_len,
            &stripped) != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    if ((stripped == 0u) || (!freehand_is_text_equal(clean_log, "PASS\nLoad 100%\n\n\nEnd", sizeof(clean_log)))) {
        return false;
    }
    (void)freehand_zero_memory(entries, sizeof(entries), sizeof(entries));
    entries[0].frame_index = 0u;
    entries[0].token_count = 500u;
    entries[0].tier = (uint32_t)FREEHAND_CACHE_TIER_PINNED;
    entries[1].frame_index = 1u;
    entries[1].token_count = 3000u;
    entries[1].tier = (uint32_t)FREEHAND_CACHE_TIER_HISTORY;
    entries[1].keyword_bloom_u64 = freehand_abi_compute_keyword_bloom("database postgres migration index", 33u);
    entries[2].frame_index = 2u;
    entries[2].token_count = 3000u;
    entries[2].tier = (uint32_t)FREEHAND_CACHE_TIER_HISTORY;
    entries[2].keyword_bloom_u64 = freehand_abi_compute_keyword_bloom("unrelated css button animation", 30u);
    entries[3].frame_index = 3u;
    entries[3].token_count = 500u;
    entries[3].tier = (uint32_t)FREEHAND_CACHE_TIER_VOLATILE;
    if (freehand_abi_serialize_offline_stack(entries, 4u, sizeof(entries[0]), binary_buf, sizeof(binary_buf), &binary_len)
            != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    if (freehand_abi_deserialize_offline_stack(binary_buf, binary_len, loaded, 4u, sizeof(loaded[0]), &loaded_count)
            != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    if (loaded_count != 4u) {
        return false;
    }
    query_bloom = freehand_abi_compute_keyword_bloom("fix postgres migration", 22u);
    if (freehand_abi_smart_select_stack(loaded, 4u, sizeof(loaded[0]), query_bloom, 4500u, 1u, 0u,
            keep_mask, 4u, &select_report, sizeof(select_report)) != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    return (keep_mask[0] == 1u) && (keep_mask[1] == 1u) && (keep_mask[2] == 0u) && (keep_mask[3] == 1u)
        && (select_report.selected_count == 3u) && (select_report.offloaded_count == 1u);
}

static bool freehand_test_ssd_kv_index_and_prebuffer_bridge(void)
{
    /* Simulated 9-block SSD key index mirroring user diagram [1..9] -> Bridge [1, 9] -> GPU. */
    freehand_ssd_block_key_t blocks[9];
    /* Deserialized key records read back from FHBI binary buffer. */
    freehand_ssd_block_key_t loaded[9];
    /* Binary FHBI buffer (24 + 9 * 80 = 744 bytes). */
    uint8_t index_buf[1024];
    /* Serialized byte count. */
    size_t index_bytes = 0u;
    /* Deserialized block count and sync generation. */
    uint32_t loaded_count = 0u;
    uint32_t loaded_gen = 0u;
    /* Pre-Buffer stage mask and report. */
    uint8_t stage_mask[9];
    freehand_prebuffer_plan_report_t plan_report;
    /* Block loop index. */
    uint32_t idx = 0u;
    /* Sample payload checksum check. */
    const uint8_t sample_payload[4] = { 0x46u, 0x48u, 0x42u, 0x49u };
    uint64_t sample_crc = freehand_abi_compute_payload_crc64(sample_payload, sizeof(sample_payload));

    if (sample_crc == 0u) {
        return false;
    }
    (void)freehand_zero_memory(blocks, sizeof(blocks), sizeof(blocks));
    for (idx = 0u; idx < 9u; idx++) {
        blocks[idx].block_id = idx + 1u;
        blocks[idx].token_count = (idx == 0u || idx == 8u) ? 500u : 2000u;
        blocks[idx].tier = (idx == 0u) ? (uint32_t)FREEHAND_CACHE_TIER_PINNED
            : ((idx == 8u) ? (uint32_t)FREEHAND_CACHE_TIER_VOLATILE : (uint32_t)FREEHAND_CACHE_TIER_HISTORY);
        blocks[idx].flags = (idx == 0u)
            ? ((uint32_t)FREEHAND_SSD_FLAG_PINNED_BASE | (uint32_t)FREEHAND_SSD_FLAG_HOT_CLONED)
            : (uint32_t)FREEHAND_SSD_FLAG_HOT_CLONED;
        blocks[idx].content_hash_lo = (uint64_t)(idx + 100u);
        blocks[idx].payload_offset_u64 = (uint64_t)(idx * 256u);
        blocks[idx].payload_bytes_u32 = 128u;
        blocks[idx].sync_generation_u32 = 7u;
        blocks[idx].payload_crc64 = sample_crc;
    }
    if (freehand_abi_serialize_ssd_index(
            blocks, 9u, 7u, sizeof(blocks[0]), index_buf, sizeof(index_buf), &index_bytes)
            != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    if (freehand_abi_deserialize_ssd_index(
            index_buf, index_bytes, loaded, 9u, sizeof(loaded[0]), &loaded_count, &loaded_gen)
            != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    if ((loaded_count != 9u) || (loaded_gen != 7u)) {
        return false;
    }
    /* On COLD with tight 1500-token bridge budget: stage ONLY Block #1 and Block #9! */
    if (freehand_abi_plan_prebuffer_bridge(
            loaded, 9u, sizeof(loaded[0]), 0u, 1500u, 1u, 0u,
            stage_mask, 9u, &plan_report, sizeof(plan_report)) != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    return (stage_mask[0] == 1u) && (stage_mask[8] == 1u) && (stage_mask[1] == 0u) && (stage_mask[4] == 0u)
        && (plan_report.staged_count == 2u) && (plan_report.archived_count == 7u)
        && (plan_report.staged_tokens == 1000u) && (plan_report.saved_percent_tenths > 900u);
}

#if defined(_WIN32)
static bool freehand_test_windows_pal_backend(void)
{
    /* Discovered Evergreen WebView2 runtime folder. */
    wchar_t runtime_dir[FREEHAND_PATH_CAPACITY];
    /* Discovered EmbeddedBrowserWebView.dll path. */
    wchar_t dll_path[FREEHAND_PATH_CAPACITY];
    /* Resolved server command line. */
    wchar_t command_line[FREEHAND_COMMAND_LINE_CAPACITY];
    /* Discovered repository source folder. */
    wchar_t repo_source[FREEHAND_PATH_CAPACITY];
    /* Server Job Object state. */
    freehand_windows_server_t server_state;
    /* Bridge RPC state. */
    freehand_windows_bridge_t bridge_state;
    /* Bridge JSON reply buffer. */
    char reply_json[FREEHAND_MESSAGE_CAPACITY];
    /* True when RPC produced a reply. */
    bool has_reply = false;

    if (freehand_platform_kind() != FREEHAND_PLATFORM_WINDOWS_WEBVIEW2) {
        return false;
    }
    if (freehand_windows_discover_webview2(
            runtime_dir,
            (size_t)FREEHAND_PATH_CAPACITY,
            dll_path,
            (size_t)FREEHAND_PATH_CAPACITY) != FREEHAND_STATUS_OK) {
        return false;
    }
    if (freehand_windows_resolve_server_command(
            command_line,
            (size_t)FREEHAND_COMMAND_LINE_CAPACITY,
            repo_source,
            (size_t)FREEHAND_PATH_CAPACITY) != FREEHAND_STATUS_OK) {
        return false;
    }
    if (freehand_windows_initialize_server(&server_state, NULL) != FREEHAND_STATUS_OK) {
        return false;
    }
    if (freehand_windows_initialize_bridge(&bridge_state, NULL, &server_state) != FREEHAND_STATUS_OK) {
        freehand_windows_shutdown_server(&server_state);
        return false;
    }
    if (freehand_windows_dispatch_bridge_json(
            &bridge_state,
            "{\"action\":\"lastFolder\",\"id\":\"99\"}",
            reply_json,
            sizeof(reply_json),
            &has_reply) != FREEHAND_STATUS_OK) {
        freehand_windows_shutdown_bridge(&bridge_state);
        freehand_windows_shutdown_server(&server_state);
        return false;
    }
    if (freehand_windows_dispatch_bridge_json(
            &bridge_state,
            "{\"action\":\"listFonts\",\"id\":\"100\"}",
            reply_json,
            sizeof(reply_json),
            &has_reply) != FREEHAND_STATUS_OK) {
        freehand_windows_shutdown_bridge(&bridge_state);
        freehand_windows_shutdown_server(&server_state);
        return false;
    }
    freehand_windows_shutdown_bridge(&bridge_state);
    freehand_windows_shutdown_server(&server_state);
    return has_reply && (runtime_dir[0] != L'\0') && (dll_path[0] != L'\0');
}
#endif

int main(void)
{
    if (!freehand_test_core_memory_and_crypto_hygiene()) {
        freehand_write_test_line("FAIL: freehand_test_core_memory_and_crypto_hygiene");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_core_memory_and_crypto_hygiene");

    if (!freehand_test_core_protocol_and_origin_guard()) {
        freehand_write_test_line("FAIL: freehand_test_core_protocol_and_origin_guard");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_core_protocol_and_origin_guard");

    if (!freehand_test_context_budget_and_usage_guard()) {
        freehand_write_test_line("FAIL: freehand_test_context_budget_and_usage_guard");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_context_budget_and_usage_guard");

    if (!freehand_test_cache_stack_and_economics()) {
        freehand_write_test_line("FAIL: freehand_test_cache_stack_and_economics");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_cache_stack_and_economics");

    if (!freehand_test_terminal_cleaner_and_offline_stack()) {
        freehand_write_test_line("FAIL: freehand_test_terminal_cleaner_and_offline_stack");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_terminal_cleaner_and_offline_stack");

    if (!freehand_test_ssd_kv_index_and_prebuffer_bridge()) {
        freehand_write_test_line("FAIL: freehand_test_ssd_kv_index_and_prebuffer_bridge");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_ssd_kv_index_and_prebuffer_bridge");

#if defined(_WIN32)
    if (!freehand_test_windows_pal_backend()) {
        freehand_write_test_line("FAIL: freehand_test_windows_pal_backend");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_windows_pal_backend");
#endif

    freehand_write_test_line("ALL FREEHAND NATIVE CORE TESTS PASSED");
    return 0;
}
