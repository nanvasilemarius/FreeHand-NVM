/**
 * @file desktop/native/core/freehand_native_abi.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Versioned, padding-safe ISO C99 shared-library ABI (freehand_core.dll / .so / .dylib)
 *   exposing FreeHand's audited context budget, Context Rot scoring, flat-stack cache economics,
 *   O(N) ANSI/CR terminal cleaner, offline FHCS SSD stack, Smart Stack Selector, and usage guard
 *   directly to Python via standard-library ctypes.
 *
 * @role        native-core-abi
 * @invariants  zero OS headers | fixed-width ABI structs | explicit struct_size handshake | ABI v1
 * @connects    core modules -> this -> src/freehand/runtime/native_core.py
 * @depends
 *   - freehand_context_budget.h, freehand_cache_stack.h, freehand_offline_stack.h,
 *     freehand_terminal_cleaner.h, freehand_usage_guard.h.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_native_core_binding.py
 * @abi         ISO C99 C-ABI v1 (Win64 / Linux / macOS)
 */

#ifndef FREEHAND_NATIVE_ABI_H
#define FREEHAND_NATIVE_ABI_H

#include "freehand_c99_trace.h"
#include "freehand_cache_stack.h"
#include "freehand_checked_math.h"
#include "freehand_context_budget.h"
#include "freehand_flash_io.h"
#include "freehand_log_sanitizer.h"
#include "freehand_memory_guard.h"
#include "freehand_offline_stack.h"
#include "freehand_resource_guard.h"
#include "freehand_ssd_bridge.h"
#include "freehand_stream_loop_guard.h"
#include "freehand_terminal_cleaner.h"
#include "freehand_token_estimator.h"
#include "freehand_usage_guard.h"
#include "freehand_vctx_bloom.h"
#include "freehand_vctx_index_codec.h"
#include "freehand_vctx_pager.h"
#include "freehand_vctx_reliable_path.h"
#include "freehand_vctx_spider_graph.h"
#include "freehand_vctx_types.h"
#include "freehand_wire_codec.h"

#if defined(_WIN32)
#if defined(FREEHAND_BUILD_SHARED)
#define FREEHAND_ABI_EXPORT __declspec(dllexport)
#else
#define FREEHAND_ABI_EXPORT
#endif
#elif defined(__GNUC__) || defined(__clang__)
#define FREEHAND_ABI_EXPORT __attribute__((visibility("default")))
#else
#define FREEHAND_ABI_EXPORT
#endif

enum freehand_abi_constants {
    FREEHAND_NATIVE_ABI_VERSION = 9u
};

typedef struct freehand_abi_context_input {
    /* Tokens used by system prompt and permanent instructions. */
    uint64_t system_tokens;
    /* Tokens used by user and assistant conversation turns. */
    uint64_t messages_tokens;
    /* Tokens used by tool call arguments. */
    uint64_t tool_calls_tokens;
    /* Tokens used by command and tool outputs. */
    uint64_t tool_outputs_tokens;
    /* Tokens used by reasoning blocks. */
    uint64_t reasoning_tokens;
    /* Active model context window size in tokens. */
    uint64_t window_tokens;
    /* Reserved output headroom in tokens. */
    uint64_t reserve_tokens;
    /* User-selected effective window cap percentage (25..100). */
    uint32_t effective_cap_percent;
    /* Explicit alignment padding reserved as zero. */
    uint32_t reserved_pad;
} freehand_abi_context_input_t;

typedef struct freehand_abi_context_report {
    /* Sum of all active token categories. */
    uint64_t total_used_tokens;
    /* Usable token ceiling after subtracting reserve_tokens. */
    uint64_t usable_window_tokens;
    /* Remaining tokens before reaching window_tokens. */
    uint64_t free_headroom_tokens;
    /* Effective working window after applying effective_cap_percent. */
    uint64_t effective_window_tokens;
    /* Utilization of nominal window in tenths of a percent (0..1000). */
    uint32_t used_percent_tenths;
    /* Utilization of effective working window in tenths of a percent (0..1000). */
    uint32_t effective_used_percent_tenths;
    /* Share of used tokens held by tool outputs + reasoning in tenths of a percent. */
    uint32_t noise_ratio_tenths;
    /* Context Rot health classification (0 = CLEAN, 1 = WATCH, 2 = HIGH). */
    uint32_t rot_risk_level;
    /* Non-zero when total_used_tokens has reached usable_window_tokens. */
    uint32_t is_near_limit;
    /* Non-zero when total_used_tokens exceeds window_tokens. */
    uint32_t is_overflowing;
} freehand_abi_context_report_t;

typedef struct freehand_abi_cache_input {
    /* Total input tokens billed on the turn. */
    uint64_t input_tokens;
    /* Input tokens served from provider KV cache. */
    uint64_t cached_read_tokens;
    /* Input tokens written to provider KV cache. */
    uint64_t cache_write_tokens;
    /* Tokens remaining after a candidate prune/mask operation. */
    uint64_t remaining_after_prune_tokens;
    /* Tokens removed by a candidate prune/mask operation. */
    uint64_t pruned_tokens;
    /* Uncached input rate in microdollars per 1M tokens. */
    uint64_t input_rate_microdollars_per_million;
    /* Cached read rate in microdollars per 1M tokens. */
    uint64_t cached_rate_microdollars_per_million;
    /* Cache write rate in microdollars per 1M tokens. */
    uint64_t write_rate_microdollars_per_million;
    /* Seconds elapsed since the previous cached request. */
    uint64_t elapsed_seconds;
    /* Provider cache TTL in seconds. */
    uint64_t ttl_seconds;
    /* Matched prefix frame count from flat-stack comparison. */
    uint32_t matched_prefix_frames;
    /* Explicit alignment padding reserved as zero. */
    uint32_t reserved_pad;
} freehand_abi_cache_input_t;

typedef struct freehand_abi_cache_report {
    /* Remaining TTL seconds (0 when cold). */
    uint64_t ttl_remaining_seconds;
    /* Microdollars saved relative to uncached input billing. */
    uint64_t saved_microdollars;
    /* Estimated cache-write penalty (microdollars) on hot cache bust. */
    uint64_t prune_bust_microdollars;
    /* Non-zero when provider prefix cache is HOT. */
    uint32_t is_cache_hot;
    /* Cache hit ratio in tenths of a percent (0..1000). */
    uint32_t cache_hit_tenths;
    /* Break-even turn horizon for pruning a hot cache. */
    uint32_t prune_breakeven_turns;
    /* Non-zero when pruning is economical (cold or <= 4 turns). */
    uint32_t is_prune_economical;
} freehand_abi_cache_report_t;

typedef struct freehand_abi_usage_sample {
    /* Input token count. */
    uint64_t input_tokens;
    /* Output token count. */
    uint64_t output_tokens;
    /* Estimated cost in microdollars. */
    uint64_t cost_microdollars;
    /* Quota window utilization in tenths of a percent (0..1000). */
    uint32_t window_used_tenths;
    /* Quota rolling window duration in minutes. */
    uint32_t window_minutes;
} freehand_abi_usage_sample_t;

typedef struct freehand_abi_smart_select_report {
    /* Total tokens retained in active context. */
    uint64_t selected_tokens;
    /* Total tokens offloaded offline to SSD. */
    uint64_t offloaded_tokens;
    /* Count of frames kept full in active context. */
    uint32_t selected_count;
    /* Count of history frames offloaded to 1-line SSD pointers. */
    uint32_t offloaded_count;
} freehand_abi_smart_select_report_t;

FREEHAND_ABI_EXPORT uint32_t freehand_abi_version(void);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_compute_context_budget(
    const freehand_abi_context_input_t *input,
    size_t input_struct_size,
    freehand_abi_context_report_t *report_out,
    size_t report_struct_size
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_compute_cache_economics(
    const freehand_abi_cache_input_t *input,
    size_t input_struct_size,
    freehand_abi_cache_report_t *report_out,
    size_t report_struct_size
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_longest_prefix_match(
    const uint64_t *previous_lo,
    const uint64_t *previous_hi,
    uint32_t previous_count,
    const uint64_t *current_lo,
    const uint64_t *current_hi,
    const uint32_t *current_tokens,
    uint32_t current_count,
    uint32_t *matched_frames_out,
    uint64_t *matched_tokens_out
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_clean_terminal_output(
    const char *raw_input,
    size_t raw_input_length,
    char *clean_output,
    size_t clean_output_capacity,
    size_t *clean_output_length_out,
    size_t *stripped_bytes_out
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_validate_usage_sample(
    const freehand_abi_usage_sample_t *raw_sample,
    size_t raw_struct_size,
    freehand_abi_usage_sample_t *clean_out,
    size_t clean_struct_size
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_sanitize_usage_note(
    const char *raw_note,
    char *clean_out,
    size_t clean_capacity
);

FREEHAND_ABI_EXPORT uint64_t freehand_abi_compute_keyword_bloom(
    const char *text_bytes,
    size_t text_length
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_serialize_offline_stack(
    const freehand_offline_stack_entry_t *entries,
    uint32_t entry_count,
    size_t entry_struct_size,
    uint8_t *buffer_out,
    size_t buffer_capacity,
    size_t *bytes_written_out
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_deserialize_offline_stack(
    const uint8_t *buffer_bytes,
    size_t buffer_length,
    freehand_offline_stack_entry_t *entries_out,
    uint32_t entries_capacity,
    size_t entry_struct_size,
    uint32_t *entry_count_out
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_smart_select_stack(
    const freehand_offline_stack_entry_t *entries,
    uint32_t entry_count,
    size_t entry_struct_size,
    uint64_t query_bloom_u64,
    uint64_t token_budget,
    uint32_t keep_recent_frames,
    uint32_t is_cache_hot,
    uint8_t *keep_mask_out,
    uint32_t keep_mask_capacity,
    freehand_abi_smart_select_report_t *report_out,
    size_t report_struct_size
);

FREEHAND_ABI_EXPORT uint64_t freehand_abi_compute_payload_crc64(
    const uint8_t *payload_bytes,
    size_t payload_length
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_serialize_ssd_index(
    const freehand_ssd_block_key_t *entries,
    uint32_t entry_count,
    uint32_t sync_generation,
    size_t entry_struct_size,
    uint8_t *buffer_out,
    size_t buffer_capacity,
    size_t *bytes_written_out
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_deserialize_ssd_index(
    const uint8_t *buffer_bytes,
    size_t buffer_length,
    freehand_ssd_block_key_t *entries_out,
    uint32_t entries_capacity,
    size_t entry_struct_size,
    uint32_t *entry_count_out,
    uint32_t *sync_generation_out
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_plan_prebuffer_bridge(
    const freehand_ssd_block_key_t *entries,
    uint32_t entry_count,
    size_t entry_struct_size,
    uint64_t query_bloom_u64,
    uint64_t prebuffer_token_budget,
    uint32_t keep_recent_blocks,
    uint32_t is_cache_hot,
    uint8_t *stage_mask_out,
    uint32_t stage_mask_capacity,
    freehand_prebuffer_plan_report_t *report_out,
    size_t report_struct_size
);

FREEHAND_ABI_EXPORT uint64_t freehand_abi_compute_symbol_bloom(
    const char *text_bytes,
    size_t text_length
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_vctx_wire_spider_web(
    freehand_vctx_page_t *pages,
    uint32_t page_count,
    size_t page_struct_size,
    uint16_t temperature_q15,
    uint16_t symbol_weight_q15
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_vctx_serialize_index(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    uint32_t sync_epoch_u32,
    size_t page_struct_size,
    uint8_t *buffer_out,
    size_t buffer_capacity,
    size_t *bytes_written_out
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_vctx_deserialize_index(
    const uint8_t *buffer_in,
    size_t buffer_length,
    freehand_vctx_page_t *pages_out,
    uint32_t max_pages,
    size_t page_struct_size,
    uint32_t *page_count_out,
    uint32_t *sync_epoch_out
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_vctx_select_spider_bridge(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    size_t page_struct_size,
    const freehand_vctx_spider_config_t *config,
    size_t config_struct_size,
    uint8_t *stage_mask_out,
    uint16_t *reliability_out_q15,
    uint32_t output_capacity,
    freehand_vctx_spider_report_t *report_out,
    size_t report_struct_size
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_vctx_health_status(
    uint32_t *max_pages_out,
    uint32_t *record_bytes_out,
    uint32_t *bss_canaries_ok_out,
    uint32_t *max_hops_out
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_check_stream_loop(
    const uint8_t *tail_bytes,
    size_t tail_length,
    uint64_t total_streamed_bytes,
    uint64_t max_bytes_limit,
    freehand_stream_loop_report_t *report_out,
    size_t report_struct_size
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_sanitize_log_message(
    const char *raw_input,
    size_t raw_length,
    char *clean_out,
    size_t clean_capacity,
    size_t *clean_length_out,
    uint32_t *redactions_out
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_evaluate_resource_guard(
    const freehand_resource_sample_t *sample,
    size_t sample_struct_size,
    freehand_resource_report_t *report_out,
    size_t report_struct_size
);

FREEHAND_ABI_EXPORT void freehand_abi_reset_resource_guard(void);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_estimate_tokens(
    const uint8_t *utf8_bytes,
    size_t byte_length,
    freehand_token_stats_t *stats_out,
    size_t stats_struct_size
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_flash_validate_range(
    uint64_t file_offset_u64,
    uint32_t payload_bytes_u32,
    uint64_t file_size_u64
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_flash_plan_waves(
    const freehand_flash_io_request_t *requests,
    uint32_t request_count,
    size_t request_struct_size,
    uint64_t file_size_u64,
    const freehand_flash_io_config_t *config,
    size_t config_struct_size,
    uint32_t *order_out,
    uint32_t order_capacity,
    freehand_flash_io_extent_t *extents_out,
    uint32_t extents_capacity,
    size_t extent_struct_size,
    freehand_flash_io_status_t *statuses_out,
    uint32_t statuses_capacity,
    size_t status_struct_size,
    freehand_flash_io_report_t *report_out,
    size_t report_struct_size
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_flash_health_status(
    uint32_t *max_requests_out,
    uint32_t *default_wave_depth_out,
    uint32_t *page_bytes_out,
    uint32_t *bss_canaries_ok_out
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_trace_drain(
    uint32_t after_seq_id,
    freehand_c99_trace_event_t *events_out,
    uint32_t max_events,
    size_t event_struct_size,
    uint32_t *event_count_out,
    freehand_c99_trace_summary_t *summary_out,
    size_t summary_struct_size
);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_trace_snapshot_profiles(
    freehand_c99_subsys_profile_t *profiles_out,
    uint32_t profiles_capacity,
    size_t profile_struct_size,
    uint32_t *profile_count_out,
    freehand_c99_trace_summary_t *summary_out,
    size_t summary_struct_size
);

FREEHAND_ABI_EXPORT void freehand_abi_trace_reset(void);

FREEHAND_ABI_EXPORT uint32_t freehand_abi_calibrate_auto_profile(
    const freehand_auto_calib_input_t *input,
    size_t input_struct_size,
    freehand_auto_calib_report_t *report_out,
    size_t report_struct_size
);

#endif /* FREEHAND_NATIVE_ABI_H */
