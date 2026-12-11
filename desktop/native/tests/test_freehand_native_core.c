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

static freehand_vctx_page_t g_test_vctx_pages[2048];
static uint8_t g_test_vctx_wire_buf[FREEHAND_VCTX_HEADER_BYTES + (8u * FREEHAND_VCTX_RECORD_BYTES) + 4u];
static uint8_t g_test_vctx_stage_mask[2048];
static uint16_t g_test_vctx_rel_q15[2048];

static bool freehand_test_memory_safety_guards(void)
{
    uint32_t out_u32 = 0u;
    size_t out_sz = 0u;
    uint8_t wire_buf[16];
    freehand_wire_writer_t writer;
    freehand_wire_reader_t reader;
    uint16_t dec_u16 = 0u;
    uint32_t dec_u32 = 0u;
    uint64_t dec_u64 = 0u;
    freehand_canary_pair_t canary;

    if (freehand_checked_add_u32(UINT32_MAX, 1u, &out_u32) != FREEHAND_STATUS_OVERFLOW) {
        return false;
    }
    if (freehand_checked_sub_size(4u, 9u, &out_sz) != FREEHAND_STATUS_OVERFLOW) {
        return false;
    }
    if (freehand_checked_mul_size(SIZE_MAX, 2u, &out_sz) != FREEHAND_STATUS_OVERFLOW) {
        return false;
    }
    if ((freehand_q15_ratio_u16(10u, 0u) != 0u) || (freehand_q15_mul_u16(32768u, 16384u) != 16384u)) {
        return false;
    }
    if (freehand_wire_writer_init(&writer, wire_buf, 14u) != FREEHAND_STATUS_OK) {
        return false;
    }
    if ((freehand_wire_put_u16_le(&writer, 0x1234u) != FREEHAND_STATUS_OK)
        || (freehand_wire_put_u32_le(&writer, 0x89ABCDEFu) != FREEHAND_STATUS_OK)
        || (freehand_wire_put_u64_le(&writer, 0x0123456789ABCDEFULL) != FREEHAND_STATUS_OK)
        || (freehand_wire_put_u16_le(&writer, 1u) != FREEHAND_STATUS_BUFFER_TOO_SMALL)) {
        return false;
    }
    if ((wire_buf[0] != 0x34u) || (wire_buf[1] != 0x12u) || (wire_buf[2] != 0xEFu)) {
        return false;
    }
    (void)freehand_wire_reader_init(&reader, wire_buf, 14u);
    if ((freehand_wire_get_u16_le(&reader, &dec_u16) != FREEHAND_STATUS_OK)
        || (freehand_wire_get_u32_le(&reader, &dec_u32) != FREEHAND_STATUS_OK)
        || (freehand_wire_get_u64_le(&reader, &dec_u64) != FREEHAND_STATUS_OK)
        || (freehand_wire_reader_expect_eof(&reader) != FREEHAND_STATUS_OK)) {
        return false;
    }
    if ((dec_u16 != 0x1234u) || (dec_u32 != 0x89ABCDEFu) || (dec_u64 != 0x0123456789ABCDEFULL)) {
        return false;
    }
    if (freehand_guard_ranges_disjoint(&wire_buf[0], 8u, &wire_buf[4], 8u)) {
        return false;
    }
    if (!freehand_guard_ranges_disjoint(&wire_buf[0], 8u, &wire_buf[8], 8u)) {
        return false;
    }
    (void)freehand_guard_canary_stamp(&canary);
    if (!freehand_guard_canary_verify(&canary)) {
        return false;
    }
    canary.secondary_word ^= 1ULL;
    return !freehand_guard_canary_verify(&canary);
}

static bool freehand_test_vctx_fhvc_codec_and_graph(void)
{
    freehand_vctx_page_t src_pages[3];
    freehand_vctx_page_t dst_pages[3];
    size_t written = 0u;
    uint32_t decoded_count = 0u;
    uint32_t decoded_epoch = 0u;
    uint32_t idx = 0u;
    const char *sym_a = "def round_threshold_v2(): return src/freehand/vctx_spider.py";
    const char *sym_b = "call round_threshold_v2 in src/freehand/vctx_spider.py";
    const char *sym_c = "unrelated weather forecast note";

    (void)freehand_zero_memory(src_pages, sizeof(src_pages), sizeof(src_pages));
    (void)freehand_zero_memory(dst_pages, sizeof(dst_pages), sizeof(dst_pages));
    for (idx = 0u; idx < 3u; idx += 1u) {
        src_pages[idx].page_id = idx + 1u;
        src_pages[idx].token_count = 400u;
        src_pages[idx].tier = (idx == 0u) ? 0u : 1u;
        src_pages[idx].flags = (idx == 0u) ? (uint32_t)FREEHAND_VCTX_FLAG_PINNED_BASE : (uint32_t)FREEHAND_VCTX_FLAG_L3_SSD;
        src_pages[idx].base_importance_q15 = 16384u;
    }
    src_pages[0].symbol_bloom_u64 = freehand_abi_compute_symbol_bloom(sym_a, 58u);
    src_pages[1].symbol_bloom_u64 = freehand_abi_compute_symbol_bloom(sym_b, 54u);
    src_pages[2].symbol_bloom_u64 = freehand_abi_compute_symbol_bloom(sym_c, 31u);
    src_pages[0].keyword_bloom_u64 = freehand_vctx_keyword_bloom_u64(sym_a, 58u);
    src_pages[1].keyword_bloom_u64 = freehand_vctx_keyword_bloom_u64(sym_b, 54u);
    src_pages[2].keyword_bloom_u64 = freehand_vctx_keyword_bloom_u64(sym_c, 31u);
    if (freehand_abi_vctx_wire_spider_web(src_pages, 3u, sizeof(freehand_vctx_page_t), 9830u, 22938u)
        != (uint32_t)FREEHAND_VCTX_OK) {
        return false;
    }
    if ((src_pages[0].spider_target_id[0] != 2u) || (src_pages[0].spider_weight_q15[0] == 0u)) {
        return false;
    }
    if (freehand_abi_vctx_serialize_index(
            src_pages, 3u, 7u, sizeof(freehand_vctx_page_t), g_test_vctx_wire_buf, sizeof(g_test_vctx_wire_buf), &written)
        != (uint32_t)FREEHAND_VCTX_OK) {
        return false;
    }
    if (freehand_abi_vctx_deserialize_index(
            g_test_vctx_wire_buf, written, dst_pages, 3u, sizeof(freehand_vctx_page_t), &decoded_count, &decoded_epoch)
        != (uint32_t)FREEHAND_VCTX_OK) {
        return false;
    }
    if ((decoded_count != 3u) || (decoded_epoch != 7u) || (dst_pages[0].spider_target_id[0] != 2u)) {
        return false;
    }
    /* Flip one payload bit: must fail CRC verification. */
    g_test_vctx_wire_buf[written - 1u] ^= 0x01u;
    if (freehand_abi_vctx_deserialize_index(
            g_test_vctx_wire_buf, written, dst_pages, 3u, sizeof(freehand_vctx_page_t), &decoded_count, &decoded_epoch)
        != (uint32_t)FREEHAND_VCTX_ERR_CORRUPT_CRC) {
        return false;
    }
    g_test_vctx_wire_buf[written - 1u] ^= 0x01u;
    /* Trailing byte must be rejected. */
    if (freehand_abi_vctx_deserialize_index(
            g_test_vctx_wire_buf, written + 1u, dst_pages, 3u, sizeof(freehand_vctx_page_t), &decoded_count, &decoded_epoch)
        != (uint32_t)FREEHAND_VCTX_ERR_TRAILING_BYTES) {
        return false;
    }
    /* Self-loop must fail graph validation. */
    src_pages[1].spider_target_id[0] = 2u;
    return freehand_vctx_validate_spider_graph(src_pages, 3u) == FREEHAND_VCTX_ERR_BAD_GRAPH;
}

static bool freehand_test_vctx_spider_reliable_path(void)
{
    freehand_vctx_page_t chain_pages[5];
    uint8_t chain_mask[5];
    uint16_t chain_rel[5];
    freehand_vctx_spider_config_t cfg;
    freehand_vctx_spider_report_t rep;
    uint32_t idx = 0u;
    const char *q_sym = "round_threshold_v2";
    uint64_t q_bloom = freehand_abi_compute_symbol_bloom(q_sym, 18u);

    if (freehand_abi_version() < 3u) {
        return false;
    }
    (void)freehand_zero_memory(chain_pages, sizeof(chain_pages), sizeof(chain_pages));
    for (idx = 0u; idx < 5u; idx += 1u) {
        chain_pages[idx].page_id = idx + 1u;
        chain_pages[idx].token_count = 300u;
        chain_pages[idx].tier = 1u;
        chain_pages[idx].flags = (uint32_t)FREEHAND_VCTX_FLAG_L3_SSD;
    }
    /* Page 1 matches query. Direct shortcut 1->4 is weak (0.40) and pruned; 1->2->3->4 is 0.95/hop and wins! */
    chain_pages[0].symbol_bloom_u64 = q_bloom;
    chain_pages[0].spider_target_id[0] = 2u;
    chain_pages[0].spider_weight_q15[0] = 31130u;
    chain_pages[0].spider_target_id[1] = 4u;
    chain_pages[0].spider_weight_q15[1] = 13107u;
    chain_pages[0].spider_target_id[2] = 5u;
    chain_pages[0].spider_weight_q15[2] = 6554u;
    chain_pages[1].spider_target_id[0] = 3u;
    chain_pages[1].spider_weight_q15[0] = 31130u;
    chain_pages[2].spider_target_id[0] = 4u;
    chain_pages[2].spider_weight_q15[0] = 31130u;

    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.l1_budget_tokens = 1500u;
    cfg.keep_recent_turns = 0u;
    cfg.max_hops = 3u;
    cfg.min_reliability_q15 = 14746u;
    cfg.hop_decay_q15 = 31130u;
    cfg.temperature_q15 = 9830u;
    cfg.symbol_weight_q15 = 32768u;
    cfg.query_keyword_bloom_u64 = 0u;
    cfg.query_symbol_bloom_u64 = q_bloom;
    rep.struct_size = (uint32_t)sizeof(rep);

    if (freehand_abi_vctx_select_spider_bridge(
            chain_pages, 5u, sizeof(freehand_vctx_page_t), &cfg, sizeof(cfg),
            chain_mask, chain_rel, 5u, &rep, sizeof(rep)) != (uint32_t)FREEHAND_VCTX_OK) {
        return false;
    }
    if ((chain_mask[0] != 1u) || (chain_mask[1] != 1u) || (chain_mask[2] != 1u)
        || (chain_mask[3] != 1u) || (chain_mask[4] != 0u)) {
        return false;
    }
    if ((chain_rel[3] <= 14746u) || (rep.pruned_weak_edges < 2u) || !freehand_vctx_path_scratchpad_healthy()) {
        return false;
    }

    /* Scale test: 2,048 virtual pages (~1.23M virtual tokens) packed cleanly into a 32K L1 GPU window. */
    (void)freehand_zero_memory(g_test_vctx_pages, sizeof(g_test_vctx_pages), sizeof(g_test_vctx_pages));
    for (idx = 0u; idx < 2048u; idx += 1u) {
        g_test_vctx_pages[idx].page_id = idx + 1u;
        g_test_vctx_pages[idx].token_count = 600u;
        g_test_vctx_pages[idx].tier = (idx == 0u) ? 0u : 1u;
        g_test_vctx_pages[idx].flags = (idx == 0u)
            ? (uint32_t)FREEHAND_VCTX_FLAG_PINNED_BASE
            : (uint32_t)FREEHAND_VCTX_FLAG_L3_SSD;
        g_test_vctx_pages[idx].base_importance_q15 = 8192u;
    }
    g_test_vctx_pages[1200].symbol_bloom_u64 = q_bloom;
    cfg.l1_budget_tokens = 32000u;
    cfg.keep_recent_turns = 8u;
    rep.struct_size = (uint32_t)sizeof(rep);
    if (freehand_abi_vctx_select_spider_bridge(
            g_test_vctx_pages, 2048u, sizeof(freehand_vctx_page_t), &cfg, sizeof(cfg),
            g_test_vctx_stage_mask, g_test_vctx_rel_q15, 2048u, &rep, sizeof(rep)) != (uint32_t)FREEHAND_VCTX_OK) {
        return false;
    }
    if ((rep.virtual_total_tokens != 1228800ULL)
        || (g_test_vctx_stage_mask[0] != 1u)
        || (g_test_vctx_stage_mask[1200] != 1u)
        || (g_test_vctx_stage_mask[2047] != 1u)
        || (rep.saved_percent_tenths < 950u)
        || !freehand_vctx_path_scratchpad_healthy()) {
        return false;
    }
    {
        uint32_t max_p = 0u;
        uint32_t rec_b = 0u;
        uint32_t can_ok = 0u;
        uint32_t max_h = 0u;
        if (freehand_abi_vctx_health_status(&max_p, &rec_b, &can_ok, &max_h) != (uint32_t)FREEHAND_VCTX_OK) {
            return false;
        }
        return (max_p == (uint32_t)FREEHAND_VCTX_MAX_PAGES)
            && (rec_b == (uint32_t)FREEHAND_VCTX_RECORD_BYTES)
            && (can_ok == 1u)
            && (max_h == (uint32_t)FREEHAND_VCTX_MAX_HOPS);
    }
}

static uint8_t g_test_stream_buf[4096];

static bool freehand_test_stream_loop_guard_and_log_sanitizer(void)
{
    freehand_stream_loop_report_t report;
    const char *phrase = "print('matrix_row_average_loop_test_value_42')\n\n";
    size_t plen = 48u;
    size_t idx = 0u;
    size_t rep_idx = 0u;
    const char *dirty_log = "\x1b[31mERR\x1b[0m line1\r\nforged Bearer sk-testsecretvalue123456 and ghp_abc123456789xyz ok";
    char clean_log[256];
    size_t clean_len = 0u;
    uint32_t redactions = 0u;

    if (freehand_abi_version() < 4u) {
        return false;
    }
    /* Non-repeating synthetic code buffer (LCG, non-periodic over 1024 bytes) must return OK. */
    {
        uint32_t lcg = 0x12345678u;
        for (idx = 0u; idx < 1024u; idx += 1u) {
            lcg = (lcg * 1103515245u) + 12345u;
            g_test_stream_buf[idx] = (uint8_t)('a' + ((lcg >> 16u) % 26u));
        }
    }
    report.struct_size = (uint32_t)sizeof(report);
    if ((freehand_abi_check_stream_loop(g_test_stream_buf, 1024u, 12000u, 262144u, &report, sizeof(report))
            != (uint32_t)FREEHAND_STATUS_OK)
        || (report.verdict != (uint32_t)FREEHAND_STREAM_OK)
        || (report.bss_canaries_ok != 1u)) {
        return false;
    }
    /* 7 consecutive 48-byte repeats -> WARN_REPEAT. */
    for (rep_idx = 0u; rep_idx < 7u; rep_idx += 1u) {
        for (idx = 0u; idx < plen; idx += 1u) {
            g_test_stream_buf[(rep_idx * plen) + idx] = (uint8_t)phrase[idx];
        }
    }
    report.struct_size = (uint32_t)sizeof(report);
    if ((freehand_abi_check_stream_loop(g_test_stream_buf, 7u * plen, 7u * plen, 262144u, &report, sizeof(report))
            != (uint32_t)FREEHAND_STATUS_OK)
        || (report.verdict != (uint32_t)FREEHAND_STREAM_WARN_REPEAT)
        || (report.detected_period_bytes != 48u)) {
        return false;
    }
    /* 14 consecutive 48-byte repeats -> ABORT_LOOP. */
    for (rep_idx = 7u; rep_idx < 14u; rep_idx += 1u) {
        for (idx = 0u; idx < plen; idx += 1u) {
            g_test_stream_buf[(rep_idx * plen) + idx] = (uint8_t)phrase[idx];
        }
    }
    report.struct_size = (uint32_t)sizeof(report);
    if ((freehand_abi_check_stream_loop(g_test_stream_buf, 14u * plen, 14u * plen, 262144u, &report, sizeof(report))
            != (uint32_t)FREEHAND_STATUS_OK)
        || (report.verdict != (uint32_t)FREEHAND_STREAM_ABORT_LOOP)
        || (report.consecutive_repeats < 12u)) {
        return false;
    }
    /* Exceeding max_bytes_limit -> ABORT_RUNAWAY. */
    report.struct_size = (uint32_t)sizeof(report);
    if ((freehand_abi_check_stream_loop(g_test_stream_buf, 64u, 300000u, 262144u, &report, sizeof(report))
            != (uint32_t)FREEHAND_STATUS_OK)
        || (report.verdict != (uint32_t)FREEHAND_STREAM_ABORT_RUNAWAY)) {
        return false;
    }
    /* Log sanitizer: strip ANSI + CRLF log injection and redact both credentials. */
    if (freehand_abi_sanitize_log_message(
            dirty_log, 92u, clean_log, sizeof(clean_log), &clean_len, &redactions)
        != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    if ((redactions < 2u) || (clean_len == 0u)) {
        return false;
    }
    for (idx = 0u; idx < clean_len; idx += 1u) {
        if ((clean_log[idx] == '\r') || (clean_log[idx] == '\n') || (clean_log[idx] == '\x1b')) {
            return false;
        }
    }
    return true;
}

static bool freehand_test_resource_guard_boundaries(void)
{
    freehand_resource_sample_t sample;
    freehand_resource_report_t report;
    const uint64_t gib = 1073741824ULL;

    if (freehand_abi_version() < 6u) {
        return false;
    }
    freehand_abi_reset_resource_guard();

    /* 1) Compact 8 GB DDR3 + 4 GB VRAM auto-calibration: RAM warn=78%, crit=90%, VRAM warn=85%, debounce=2. */
    (void)freehand_zero_memory(&sample, sizeof(sample), sizeof(sample));
    sample.struct_size = (uint32_t)sizeof(sample);
    sample.ram_total_bytes = 8ULL * gib;
    sample.ram_used_bytes = (8ULL * gib * 80u) / 100u;
    sample.vram_total_bytes = 4ULL * gib;
    sample.vram_used_bytes = (4ULL * gib * 50u) / 100u;
    report.struct_size = (uint32_t)sizeof(report);
    if ((freehand_abi_evaluate_resource_guard(&sample, sizeof(sample), &report, sizeof(report))
            != (uint32_t)FREEHAND_STATUS_OK)
            || (report.eff_ram_warn_tenths != 780u)
            || (report.eff_ram_crit_tenths != 900u)
            || (report.eff_vram_warn_tenths != 850u)
            || (report.eff_debounce_ticks != 2u)
            || (report.verdict != (uint32_t)FREEHAND_RES_WARN)) {
        return false;
    }

    /* 2) 16 GB RAM + 8 GB VRAM: pre-allocated 97.4% VRAM with 68% RAM must WARN only (no false stop!). */
    freehand_abi_reset_resource_guard();
    (void)freehand_zero_memory(&sample, sizeof(sample), sizeof(sample));
    sample.struct_size = (uint32_t)sizeof(sample);
    sample.ram_total_bytes = 16ULL * gib;
    sample.ram_used_bytes = (16ULL * gib * 68u) / 100u;
    sample.vram_total_bytes = 8ULL * gib;
    sample.vram_used_bytes = (8ULL * gib * 974u) / 1000u;
    report.struct_size = (uint32_t)sizeof(report);
    if ((freehand_abi_evaluate_resource_guard(&sample, sizeof(sample), &report, sizeof(report))
            != (uint32_t)FREEHAND_STATUS_OK)
            || (report.verdict != (uint32_t)FREEHAND_RES_WARN)
            || (report.eff_vram_crit_tenths != 990u)
            || (report.eff_debounce_ticks != 3u)) {
        return false;
    }

    /* 3) Combined WDDM paging freeze (97.4% VRAM + 86% RAM): debounced ticks 1 & 2, CRITICAL STOP on tick 3. */
    sample.ram_used_bytes = (16ULL * gib * 86u) / 100u;
    report.struct_size = (uint32_t)sizeof(report);
    if ((freehand_abi_evaluate_resource_guard(&sample, sizeof(sample), &report, sizeof(report))
            != (uint32_t)FREEHAND_STATUS_OK)
            || (report.verdict != (uint32_t)FREEHAND_RES_WARN)
            || ((report.trigger_flags & (uint32_t)FREEHAND_RES_FLAG_DEBOUNCING) == 0u)
            || (report.consecutive_critical_ticks != 1u)) {
        return false;
    }
    report.struct_size = (uint32_t)sizeof(report);
    if ((freehand_abi_evaluate_resource_guard(&sample, sizeof(sample), &report, sizeof(report))
            != (uint32_t)FREEHAND_STATUS_OK)
            || (report.verdict != (uint32_t)FREEHAND_RES_WARN)
            || (report.consecutive_critical_ticks != 2u)) {
        return false;
    }
    report.struct_size = (uint32_t)sizeof(report);
    if ((freehand_abi_evaluate_resource_guard(&sample, sizeof(sample), &report, sizeof(report))
            != (uint32_t)FREEHAND_STATUS_OK)
            || (report.verdict != (uint32_t)FREEHAND_RES_CRITICAL_STOP)
            || ((report.trigger_flags & (uint32_t)FREEHAND_RES_FLAG_COMBINED_CRIT) == 0u)
            || (report.consecutive_critical_ticks != 3u)) {
        return false;
    }

    /* 4) 64 GB DDR5 + 24 GB VRAM auto-calibration: RAM warn=90%, crit=97%, VRAM warn=92%, debounce=3. */
    freehand_abi_reset_resource_guard();
    (void)freehand_zero_memory(&sample, sizeof(sample), sizeof(sample));
    sample.struct_size = (uint32_t)sizeof(sample);
    sample.ram_total_bytes = 64ULL * gib;
    sample.ram_used_bytes = (64ULL * gib * 50u) / 100u;
    sample.vram_total_bytes = 24ULL * gib;
    sample.vram_used_bytes = (24ULL * gib * 50u) / 100u;
    report.struct_size = (uint32_t)sizeof(report);
    if ((freehand_abi_evaluate_resource_guard(&sample, sizeof(sample), &report, sizeof(report))
            != (uint32_t)FREEHAND_STATUS_OK)
            || (report.eff_ram_warn_tenths != 900u)
            || (report.eff_ram_crit_tenths != 970u)
            || (report.eff_vram_warn_tenths != 920u)
            || (report.verdict != (uint32_t)FREEHAND_RES_OK)) {
        return false;
    }
    return freehand_resource_guard_canaries_healthy();
}

static bool freehand_test_token_estimator_utf8_code_and_base64(void)
{
    freehand_token_stats_t stats;
    const char *code = "def calc(a, b): return {'sum': a + b, 'prod': a * b}\n";
    /* 3 CJK chars (9 UTF-8 bytes) -> ~5 tokens. */
    const uint8_t cjk_bytes[9] = {0xE4u, 0xB8u, 0xADu, 0xE6u, 0x96u, 0x87u, 0xE5u, 0xADu, 0x97u};
    uint8_t b64_buf[256];
    const char *prefix = "data:image/png;base64,";
    size_t idx = 0u;

    stats.struct_size = (uint32_t)sizeof(stats);
    if ((freehand_abi_estimate_tokens((const uint8_t *)code, 53u, &stats, sizeof(stats))
            != (uint32_t)FREEHAND_STATUS_OK)
            || (stats.estimated_tokens < 14u)
            || (stats.code_symbol_tokens < 6u)
            || (stats.bss_canaries_ok != 1u)) {
        return false;
    }
    stats.struct_size = (uint32_t)sizeof(stats);
    if ((freehand_abi_estimate_tokens(cjk_bytes, sizeof(cjk_bytes), &stats, sizeof(stats))
            != (uint32_t)FREEHAND_STATUS_OK)
            || (stats.cjk_multibyte_tokens != 5u)) {
        return false;
    }
    for (idx = 0u; idx < 22u; idx += 1u) {
        b64_buf[idx] = (uint8_t)prefix[idx];
    }
    for (idx = 22u; idx < 222u; idx += 1u) {
        b64_buf[idx] = (uint8_t)'A';
    }
    stats.struct_size = (uint32_t)sizeof(stats);
    if ((freehand_abi_estimate_tokens(b64_buf, 222u, &stats, sizeof(stats))
            != (uint32_t)FREEHAND_STATUS_OK)
            || (stats.base64_skipped_bytes < 200u)
            || (stats.estimated_tokens < 85u)
            || (stats.estimated_tokens > 110u)) {
        return false;
    }
    return freehand_token_estimator_canaries_healthy();
}

static bool freehand_test_flash_io_waves_wrr_and_fault_isolation(void)
{
    freehand_flash_io_request_t reqs[5];
    freehand_flash_io_config_t cfg;
    uint32_t order[5];
    freehand_flash_io_extent_t extents[5];
    freehand_flash_io_status_t statuses[5];
    freehand_flash_io_report_t report;
    uint32_t max_req = 0u;
    uint32_t def_depth = 0u;
    uint32_t page_b = 0u;
    uint32_t canaries = 0u;
    uint32_t feat = 0u;

    if (freehand_abi_version() < 7u) {
        return false;
    }
    if ((freehand_abi_flash_validate_range(0u, 512u, 4096u) != 1u)
            || (freehand_abi_flash_validate_range(4000u, 512u, 4096u) != 0u)
            || (freehand_abi_flash_validate_range(0xFFFFFFFFFFFFFF00ULL, 512u, 0xFFFFFFFFFFFFFFFFULL) != 0u)
            || (freehand_abi_flash_validate_range(0u, 0u, 4096u) != 0u)) {
        return false;
    }
    if ((freehand_flash_qos_validate(1u, 4u, 1u, &feat) != FREEHAND_STATUS_OK)
            || (feat != ((3u << 24u) | (0u << 8u)))
            || (freehand_flash_qos_validate(1u, 0u, 1u, &feat) == FREEHAND_STATUS_OK)
            || (freehand_flash_qos_validate(2u, 1u, 1u, &feat) == FREEHAND_STATUS_OK)) {
        return false;
    }
    (void)freehand_zero_memory(reqs, sizeof(reqs), sizeof(reqs));
    (void)freehand_zero_memory(&cfg, sizeof(cfg), sizeof(cfg));
    /* Req 0: Low priority @ 2048 (512B); Req 1: High @ 0 (512B); Req 2: High @ 512 (512B);
     * Req 3: Out-of-bounds (isolated fault); Req 4: Low @ 2560 (512B). */
    reqs[0].request_id = 10u;
    reqs[0].priority_class = (uint32_t)FREEHAND_FLASH_QOS_LOW;
    reqs[0].file_offset_u64 = 2048u;
    reqs[0].payload_bytes_u32 = 512u;
    reqs[1].request_id = 11u;
    reqs[1].priority_class = (uint32_t)FREEHAND_FLASH_QOS_HIGH;
    reqs[1].file_offset_u64 = 0u;
    reqs[1].payload_bytes_u32 = 512u;
    reqs[2].request_id = 12u;
    reqs[2].priority_class = (uint32_t)FREEHAND_FLASH_QOS_HIGH;
    reqs[2].file_offset_u64 = 512u;
    reqs[2].payload_bytes_u32 = 512u;
    reqs[3].request_id = 13u;
    reqs[3].priority_class = (uint32_t)FREEHAND_FLASH_QOS_HIGH;
    reqs[3].file_offset_u64 = 9000u;
    reqs[3].payload_bytes_u32 = 512u;
    reqs[4].request_id = 14u;
    reqs[4].priority_class = (uint32_t)FREEHAND_FLASH_QOS_LOW;
    reqs[4].file_offset_u64 = 2560u;
    reqs[4].payload_bytes_u32 = 512u;

    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.operation = (uint32_t)FREEHAND_FLASH_OP_VERIFY;
    cfg.read_policy = (uint32_t)FREEHAND_FLASH_POLICY_FUSED;
    cfg.wave_depth = 2u;
    cfg.wrr_enabled = 1u;
    cfg.wrr_high_credits = 2u;
    cfg.wrr_low_credits = 1u;
    cfg.coalesce_gap_bytes = 512u;
    cfg.max_extent_bytes = 65536u;

    if (freehand_abi_flash_plan_waves(
            reqs, 5u, sizeof(reqs[0]), 8192u, &cfg, sizeof(cfg),
            order, 5u, extents, 5u, sizeof(extents[0]),
            statuses, 5u, sizeof(statuses[0]), &report, sizeof(report))
            != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    if ((report.total_requests != 5u) || (report.valid_requests != 4u)
            || (report.rejected_requests != 1u) || (report.wave_count != 2u)
            || (report.extent_count != 2u) || (report.coalesced_requests != 2u)
            || (report.high_priority_count != 2u) || (report.low_priority_count != 2u)
            || (report.bss_canaries_ok != 1u)
            || (statuses[3].code != (uint32_t)FREEHAND_FLASH_CODE_BOUNDS_ERR)
            || (statuses[1].wave_index != 0u) || (statuses[2].wave_index != 0u)
            || (extents[0].file_offset_u64 != 0u) || (extents[0].read_bytes_u32 != 1024u)
            || (extents[1].file_offset_u64 != 2048u) || (extents[1].read_bytes_u32 != 1024u)) {
        return false;
    }
    /* Pipelined policy must emit 1 extent per valid request without merging. */
    cfg.read_policy = (uint32_t)FREEHAND_FLASH_POLICY_PIPELINED;
    if ((freehand_abi_flash_plan_waves(
            reqs, 5u, sizeof(reqs[0]), 8192u, &cfg, sizeof(cfg),
            order, 5u, extents, 5u, sizeof(extents[0]),
            statuses, 5u, sizeof(statuses[0]), &report, sizeof(report))
            != (uint32_t)FREEHAND_STATUS_OK)
            || (report.extent_count != 4u) || (report.coalesced_requests != 0u)) {
        return false;
    }
    if ((freehand_abi_flash_health_status(&max_req, &def_depth, &page_b, &canaries)
            != (uint32_t)FREEHAND_STATUS_OK)
            || (max_req != (uint32_t)FREEHAND_FLASH_MAX_REQUESTS)
            || (def_depth != (uint32_t)FREEHAND_FLASH_DEFAULT_WAVE_DEPTH)
            || (page_b != (uint32_t)FREEHAND_FLASH_PAGE_BYTES)
            || (canaries != 1u)) {
        return false;
    }
    return freehand_flash_io_canaries_healthy();
}

static bool freehand_test_c99_trace_profiler_and_fault_capture(void)
{
    freehand_c99_trace_event_t events[16];
    freehand_c99_subsys_profile_t profiles[16];
    freehand_c99_trace_summary_t summary;
    uint32_t ev_count = 0u;
    uint32_t prof_count = 0u;

    if (freehand_abi_version() < 8u) {
        return false;
    }
    freehand_abi_trace_reset();
    freehand_c99_trace_record((uint32_t)FREEHAND_SUBSYS_FLASH_IO, 1u, 0u, 8u, 2u, 4096u);
    freehand_c99_trace_record((uint32_t)FREEHAND_SUBSYS_VCTX_PAGER, 1u, 2u, 4u, 0u, 1024u);
    (void)freehand_zero_memory(&summary, sizeof(summary), sizeof(summary));
    if (freehand_abi_trace_drain(
            0u, events, 16u, sizeof(events[0]), &ev_count, &summary, sizeof(summary))
            != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    if ((ev_count != 2u) || (summary.latest_seq_id != 2u) || (summary.total_faults != 1u)
            || (summary.total_calls != 2u) || (summary.total_bytes != 5120u)
            || (summary.bss_canaries_ok != 1u)
            || (events[0].subsystem_id != (uint32_t)FREEHAND_SUBSYS_FLASH_IO)
            || (events[1].subsystem_id != (uint32_t)FREEHAND_SUBSYS_VCTX_PAGER)
            || (events[1].status_code != 2u)) {
        return false;
    }
    if (freehand_abi_trace_snapshot_profiles(
            profiles, 16u, sizeof(profiles[0]), &prof_count, &summary, sizeof(summary))
            != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    if ((prof_count != ((uint32_t)FREEHAND_SUBSYS_COUNT - 1u))
            || (profiles[(uint32_t)FREEHAND_SUBSYS_FLASH_IO - 1u].call_count != 1u)
            || (profiles[(uint32_t)FREEHAND_SUBSYS_VCTX_PAGER - 1u].error_count != 1u)) {
        return false;
    }
    return freehand_c99_trace_canaries_healthy();
}

static bool freehand_test_auto_calibration_and_resource_safeguards(void)
{
    freehand_auto_calib_input_t in_cfg;
    freehand_auto_calib_report_t rep;
    freehand_resource_sample_t rs;
    freehand_resource_report_t rrep;

    if (freehand_abi_version() < 9u) {
        return false;
    }
    (void)freehand_zero_memory(&in_cfg, sizeof(in_cfg), sizeof(in_cfg));
    (void)freehand_zero_memory(&rep, sizeof(rep), sizeof(rep));
    in_cfg.struct_size = (uint32_t)sizeof(in_cfg);
    in_cfg.window_tokens = 1048576ULL;
    in_cfg.effective_cap_percent = 50u;
    in_cfg.ram_total_bytes = 16ULL * 1073741824ULL;
    in_cfg.vram_total_bytes = 8ULL * 1073741824ULL;
    rep.struct_size = (uint32_t)sizeof(rep);
    if (freehand_abi_calibrate_auto_profile(&in_cfg, sizeof(in_cfg), &rep, sizeof(rep))
            != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    if ((rep.effective_window_tokens != 524288ULL)
            || (rep.hardware_safe_window_tokens != 32768ULL)
            || ((rep.safeguard_flags & (uint32_t)FREEHAND_CALIB_FLAG_VRAM_WINDOW_OVERSIZED) == 0u)
            || ((rep.safeguard_flags & (uint32_t)FREEHAND_CALIB_FLAG_ZERO_HEADROOM_FIXED) == 0u)
            || ((rep.safeguard_flags & (uint32_t)FREEHAND_CALIB_FLAG_ZERO_KEEP_RECENT_FIXED) == 0u)
            || (rep.synced_reserve_tokens == 0u)
            || (rep.synced_keep_recent_tokens == 0u)
            || (rep.synced_keep_recent_tokens >= rep.synced_threshold_tokens)) {
        return false;
    }
    /* Explicit 32k budget on 32k window must stay 32k and never clamp back to 0. */
    in_cfg.window_tokens = 32768ULL;
    in_cfg.effective_cap_percent = 50u;
    in_cfg.explicit_l1_budget = 32768ULL;
    in_cfg.requested_reserve = 4096ULL;
    in_cfg.requested_keep_recent = 60000ULL;
    if (freehand_abi_calibrate_auto_profile(&in_cfg, sizeof(in_cfg), &rep, sizeof(rep))
            != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    if ((rep.synced_l1_budget_tokens != 32768ULL)
            || ((rep.safeguard_flags & (uint32_t)FREEHAND_CALIB_FLAG_KEEP_RECENT_CLAMPED) == 0u)
            || (rep.synced_keep_recent_tokens >= rep.synced_threshold_tokens)) {
        return false;
    }
    /* Resource guard warn > auto-critical inversion safeguard. */
    freehand_abi_reset_resource_guard();
    (void)freehand_zero_memory(&rs, sizeof(rs), sizeof(rs));
    (void)freehand_zero_memory(&rrep, sizeof(rrep), sizeof(rrep));
    rs.struct_size = (uint32_t)sizeof(rs);
    rrep.struct_size = (uint32_t)sizeof(rrep);
    rs.ram_total_bytes = 16ULL * 1073741824ULL;
    rs.ram_used_bytes = 8ULL * 1073741824ULL;
    rs.ram_warn_tenths = 960u;
    rs.ram_critical_tenths = 0u;
    if (freehand_abi_evaluate_resource_guard(&rs, sizeof(rs), &rrep, sizeof(rrep))
            != (uint32_t)FREEHAND_STATUS_OK) {
        return false;
    }
    return (rrep.eff_ram_warn_tenths < rrep.eff_ram_crit_tenths);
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

    if (!freehand_test_memory_safety_guards()) {
        freehand_write_test_line("FAIL: freehand_test_memory_safety_guards");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_memory_safety_guards");

    if (!freehand_test_vctx_fhvc_codec_and_graph()) {
        freehand_write_test_line("FAIL: freehand_test_vctx_fhvc_codec_and_graph");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_vctx_fhvc_codec_and_graph");

    if (!freehand_test_vctx_spider_reliable_path()) {
        freehand_write_test_line("FAIL: freehand_test_vctx_spider_reliable_path");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_vctx_spider_reliable_path");

    if (!freehand_test_stream_loop_guard_and_log_sanitizer()) {
        freehand_write_test_line("FAIL: freehand_test_stream_loop_guard_and_log_sanitizer");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_stream_loop_guard_and_log_sanitizer");

    if (!freehand_test_resource_guard_boundaries()) {
        freehand_write_test_line("FAIL: freehand_test_resource_guard_boundaries");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_resource_guard_boundaries");

    if (!freehand_test_token_estimator_utf8_code_and_base64()) {
        freehand_write_test_line("FAIL: freehand_test_token_estimator_utf8_code_and_base64");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_token_estimator_utf8_code_and_base64");

    if (!freehand_test_flash_io_waves_wrr_and_fault_isolation()) {
        freehand_write_test_line("FAIL: freehand_test_flash_io_waves_wrr_and_fault_isolation");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_flash_io_waves_wrr_and_fault_isolation");

    if (!freehand_test_c99_trace_profiler_and_fault_capture()) {
        freehand_write_test_line("FAIL: freehand_test_c99_trace_profiler_and_fault_capture");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_c99_trace_profiler_and_fault_capture");

    if (!freehand_test_auto_calibration_and_resource_safeguards()) {
        freehand_write_test_line("FAIL: freehand_test_auto_calibration_and_resource_safeguards");
        return 1;
    }
    freehand_write_test_line("PASS: freehand_test_auto_calibration_and_resource_safeguards");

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
