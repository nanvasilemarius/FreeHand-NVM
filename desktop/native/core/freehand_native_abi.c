/**
 * @file desktop/native/core/freehand_native_abi.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements the 11 exported versioned C ABI v1 entry points bridging FreeHand's pure ISO C99
 *   core modules into Python via standard-library ctypes with strict struct-size checks.
 *
 * @role        native-core-abi
 * @invariants  zero OS headers | zero heap allocation | zero banned libc | <= 50 NLOC per function
 * @connects    freehand_native_abi.h -> this -> freehand_core.dll / libfreehand_core.so
 * @depends
 *   - freehand_native_abi.h: public ABI v1 declarations and fixed-width structs.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_native_core_binding.py
 * @abi         ISO C99 C-ABI v1
 */

#include "freehand_native_abi.h"

uint32_t freehand_abi_version(void)
{
    return (uint32_t)FREEHAND_NATIVE_ABI_VERSION;
}

uint32_t freehand_abi_compute_context_budget(
    const freehand_abi_context_input_t *input,
    size_t input_struct_size,
    freehand_abi_context_report_t *report_out,
    size_t report_struct_size
)
{
    /* Core input struct mapped from ABI payload. */
    freehand_context_budget_input_t core_in;
    /* Core output report struct. */
    freehand_context_budget_report_t core_out;
    /* Core call status. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((input == NULL) || (report_out == NULL)
            || (input_struct_size != sizeof(*input)) || (report_struct_size != sizeof(*report_out))) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_zero_memory(&core_in, sizeof(core_in), sizeof(core_in));
    core_in.system_tokens = input->system_tokens;
    core_in.messages_tokens = input->messages_tokens;
    core_in.tool_calls_tokens = input->tool_calls_tokens;
    core_in.tool_outputs_tokens = input->tool_outputs_tokens;
    core_in.reasoning_tokens = input->reasoning_tokens;
    core_in.window_tokens = input->window_tokens;
    core_in.reserve_tokens = input->reserve_tokens;
    core_in.effective_cap_percent = input->effective_cap_percent;
    status = freehand_compute_context_budget(&core_in, &core_out);
    if (status != FREEHAND_STATUS_OK) {
        return (uint32_t)status;
    }
    report_out->total_used_tokens = core_out.total_used_tokens;
    report_out->usable_window_tokens = core_out.usable_window_tokens;
    report_out->free_headroom_tokens = core_out.free_headroom_tokens;
    report_out->effective_window_tokens = core_out.effective_window_tokens;
    report_out->used_percent_tenths = core_out.used_percent_tenths;
    report_out->effective_used_percent_tenths = core_out.effective_used_percent_tenths;
    report_out->noise_ratio_tenths = core_out.noise_ratio_tenths;
    report_out->rot_risk_level = core_out.rot_risk_level;
    report_out->is_near_limit = core_out.is_near_limit ? 1u : 0u;
    report_out->is_overflowing = core_out.is_overflowing ? 1u : 0u;
    return (uint32_t)FREEHAND_STATUS_OK;
}

uint32_t freehand_abi_compute_cache_economics(
    const freehand_abi_cache_input_t *input,
    size_t input_struct_size,
    freehand_abi_cache_report_t *report_out,
    size_t report_struct_size
)
{
    /* Core cache economics input. */
    freehand_cache_economics_input_t core_in;
    /* Core cache economics report. */
    freehand_cache_economics_report_t core_out;
    /* Core call status. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((input == NULL) || (report_out == NULL)
            || (input_struct_size != sizeof(*input)) || (report_struct_size != sizeof(*report_out))) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_zero_memory(&core_in, sizeof(core_in), sizeof(core_in));
    core_in.input_tokens = input->input_tokens;
    core_in.cached_read_tokens = input->cached_read_tokens;
    core_in.cache_write_tokens = input->cache_write_tokens;
    core_in.remaining_after_prune_tokens = input->remaining_after_prune_tokens;
    core_in.pruned_tokens = input->pruned_tokens;
    core_in.input_rate_microdollars_per_million = input->input_rate_microdollars_per_million;
    core_in.cached_rate_microdollars_per_million = input->cached_rate_microdollars_per_million;
    core_in.write_rate_microdollars_per_million = input->write_rate_microdollars_per_million;
    core_in.elapsed_seconds = input->elapsed_seconds;
    core_in.ttl_seconds = input->ttl_seconds;
    core_in.matched_prefix_frames = input->matched_prefix_frames;
    status = freehand_compute_cache_economics(&core_in, &core_out);
    if (status != FREEHAND_STATUS_OK) {
        return (uint32_t)status;
    }
    report_out->ttl_remaining_seconds = core_out.ttl_remaining_seconds;
    report_out->saved_microdollars = core_out.saved_microdollars;
    report_out->prune_bust_microdollars = core_out.prune_bust_microdollars;
    report_out->is_cache_hot = core_out.is_cache_hot ? 1u : 0u;
    report_out->cache_hit_tenths = core_out.cache_hit_tenths;
    report_out->prune_breakeven_turns = core_out.prune_breakeven_turns;
    report_out->is_prune_economical = core_out.is_prune_economical ? 1u : 0u;
    return (uint32_t)FREEHAND_STATUS_OK;
}

uint32_t freehand_abi_longest_prefix_match(
    const uint64_t *previous_lo,
    const uint64_t *previous_hi,
    uint32_t previous_count,
    const uint64_t *current_lo,
    const uint64_t *current_hi,
    const uint32_t *current_tokens,
    uint32_t current_count,
    uint32_t *matched_frames_out,
    uint64_t *matched_tokens_out
)
{
    /* Minimum frame count across both arrays. */
    uint32_t limit = (previous_count < current_count) ? previous_count : current_count;
    /* Current frame index. */
    uint32_t index = 0u;
    /* Running matched token total. */
    uint64_t matched_tokens = 0u;

    if ((matched_frames_out == NULL) || (matched_tokens_out == NULL)) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    *matched_frames_out = 0u;
    *matched_tokens_out = 0u;
    if (limit == 0u) {
        return (uint32_t)FREEHAND_STATUS_OK;
    }
    if ((previous_lo == NULL) || (previous_hi == NULL)
            || (current_lo == NULL) || (current_hi == NULL) || (current_tokens == NULL)) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    for (index = 0u; index < limit; index++) {
        if ((previous_lo[index] != current_lo[index]) || (previous_hi[index] != current_hi[index])) {
            break;
        }
        matched_tokens += (uint64_t)current_tokens[index];
    }
    *matched_frames_out = index;
    *matched_tokens_out = matched_tokens;
    return (uint32_t)FREEHAND_STATUS_OK;
}

uint32_t freehand_abi_clean_terminal_output(
    const char *raw_input,
    size_t raw_input_length,
    char *clean_output,
    size_t clean_output_capacity,
    size_t *clean_output_length_out,
    size_t *stripped_bytes_out
)
{
    return (uint32_t)freehand_clean_terminal_output_utf8(
        raw_input,
        raw_input_length,
        clean_output,
        clean_output_capacity,
        clean_output_length_out,
        stripped_bytes_out
    );
}

uint32_t freehand_abi_validate_usage_sample(
    const freehand_abi_usage_sample_t *raw_sample,
    size_t raw_struct_size,
    freehand_abi_usage_sample_t *clean_out,
    size_t clean_struct_size
)
{
    /* Core raw sample. */
    freehand_usage_sample_t core_in;
    /* Core validated sample. */
    freehand_usage_sample_t core_out;
    /* Core status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((raw_sample == NULL) || (clean_out == NULL)
            || (raw_struct_size != sizeof(*raw_sample)) || (clean_struct_size != sizeof(*clean_out))) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    core_in.input_tokens = raw_sample->input_tokens;
    core_in.output_tokens = raw_sample->output_tokens;
    core_in.cost_microdollars = raw_sample->cost_microdollars;
    core_in.window_used_tenths = raw_sample->window_used_tenths;
    core_in.window_minutes = raw_sample->window_minutes;
    status = freehand_validate_usage_sample(&core_in, &core_out);
    if (status != FREEHAND_STATUS_OK) {
        return (uint32_t)status;
    }
    clean_out->input_tokens = core_out.input_tokens;
    clean_out->output_tokens = core_out.output_tokens;
    clean_out->cost_microdollars = core_out.cost_microdollars;
    clean_out->window_used_tenths = core_out.window_used_tenths;
    clean_out->window_minutes = core_out.window_minutes;
    return (uint32_t)FREEHAND_STATUS_OK;
}

uint32_t freehand_abi_sanitize_usage_note(
    const char *raw_note,
    char *clean_out,
    size_t clean_capacity
)
{
    return (uint32_t)freehand_sanitize_usage_note(raw_note, clean_out, clean_capacity);
}

uint64_t freehand_abi_compute_keyword_bloom(
    const char *text_bytes,
    size_t text_length
)
{
    return freehand_compute_keyword_bloom_u64(text_bytes, text_length);
}

static freehand_status_t freehand_load_entries_into_stack(
    const freehand_offline_stack_entry_t *entries,
    uint32_t entry_count,
    size_t entry_struct_size,
    freehand_offline_stack_t *stack_out
)
{
    /* Entry loop index. */
    uint32_t index = 0u;

    if ((entry_struct_size != sizeof(freehand_offline_stack_entry_t))
            || (entry_count > (uint32_t)FREEHAND_CACHE_STACK_CAPACITY)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if ((entry_count > 0u) && (entries == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_zero_memory(stack_out, sizeof(*stack_out), sizeof(*stack_out));
    stack_out->count = entry_count;
    for (index = 0u; index < entry_count; index++) {
        stack_out->entries[index] = entries[index];
    }
    return FREEHAND_STATUS_OK;
}

uint32_t freehand_abi_serialize_offline_stack(
    const freehand_offline_stack_entry_t *entries,
    uint32_t entry_count,
    size_t entry_struct_size,
    uint8_t *buffer_out,
    size_t buffer_capacity,
    size_t *bytes_written_out
)
{
    /* Bounded stack staging struct. */
    freehand_offline_stack_t stack;
    /* Load status code. */
    freehand_status_t status = freehand_load_entries_into_stack(entries, entry_count, entry_struct_size, &stack);

    if (status != FREEHAND_STATUS_OK) {
        return (uint32_t)status;
    }
    return (uint32_t)freehand_serialize_offline_stack(&stack, buffer_out, buffer_capacity, bytes_written_out);
}

uint32_t freehand_abi_deserialize_offline_stack(
    const uint8_t *buffer_bytes,
    size_t buffer_length,
    freehand_offline_stack_entry_t *entries_out,
    uint32_t entries_capacity,
    size_t entry_struct_size,
    uint32_t *entry_count_out
)
{
    /* Deserialized offline stack. */
    freehand_offline_stack_t stack;
    /* Core status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;
    /* Entry copy index. */
    uint32_t index = 0u;

    if ((entries_out == NULL) || (entry_count_out == NULL)
            || (entry_struct_size != sizeof(freehand_offline_stack_entry_t))) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_deserialize_offline_stack(buffer_bytes, buffer_length, &stack);
    if (status != FREEHAND_STATUS_OK) {
        return (uint32_t)status;
    }
    if (stack.count > entries_capacity) {
        return (uint32_t)FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    for (index = 0u; index < stack.count; index++) {
        entries_out[index] = stack.entries[index];
    }
    *entry_count_out = stack.count;
    return (uint32_t)FREEHAND_STATUS_OK;
}

uint32_t freehand_abi_smart_select_stack(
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
)
{
    /* Bounded stack staging struct. */
    freehand_offline_stack_t stack;
    /* Core selection report. */
    freehand_smart_select_report_t core_report;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((report_out == NULL) || (report_struct_size != sizeof(*report_out))) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_load_entries_into_stack(entries, entry_count, entry_struct_size, &stack);
    if (status != FREEHAND_STATUS_OK) {
        return (uint32_t)status;
    }
    status = freehand_smart_select_stack_frames(
        &stack,
        query_bloom_u64,
        token_budget,
        keep_recent_frames,
        is_cache_hot != 0u,
        keep_mask_out,
        keep_mask_capacity,
        &core_report
    );
    if (status != FREEHAND_STATUS_OK) {
        return (uint32_t)status;
    }
    report_out->selected_tokens = core_report.selected_tokens;
    report_out->offloaded_tokens = core_report.offloaded_tokens;
    report_out->selected_count = core_report.selected_count;
    report_out->offloaded_count = core_report.offloaded_count;
    return (uint32_t)FREEHAND_STATUS_OK;
}

uint64_t freehand_abi_compute_payload_crc64(
    const uint8_t *payload_bytes,
    size_t payload_length
)
{
    return freehand_compute_payload_crc64(payload_bytes, payload_length);
}

static freehand_status_t freehand_load_ssd_keys(
    const freehand_ssd_block_key_t *entries,
    uint32_t entry_count,
    uint32_t sync_generation,
    size_t entry_struct_size,
    freehand_ssd_block_index_t *index_out
)
{
    /* Key record copy index. */
    uint32_t index = 0u;

    if ((entry_struct_size != sizeof(freehand_ssd_block_key_t))
            || (entry_count > (uint32_t)FREEHAND_CACHE_STACK_CAPACITY)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if ((entry_count > 0u) && (entries == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_zero_memory(index_out, sizeof(*index_out), sizeof(*index_out));
    index_out->count = entry_count;
    index_out->sync_generation = sync_generation;
    for (index = 0u; index < entry_count; index++) {
        index_out->entries[index] = entries[index];
    }
    return FREEHAND_STATUS_OK;
}

uint32_t freehand_abi_serialize_ssd_index(
    const freehand_ssd_block_key_t *entries,
    uint32_t entry_count,
    uint32_t sync_generation,
    size_t entry_struct_size,
    uint8_t *buffer_out,
    size_t buffer_capacity,
    size_t *bytes_written_out
)
{
    /* Bounded SSD key index struct. */
    freehand_ssd_block_index_t index_table;
    /* Load status code. */
    freehand_status_t status = freehand_load_ssd_keys(
        entries, entry_count, sync_generation, entry_struct_size, &index_table
    );

    if (status != FREEHAND_STATUS_OK) {
        return (uint32_t)status;
    }
    return (uint32_t)freehand_serialize_ssd_index(&index_table, buffer_out, buffer_capacity, bytes_written_out);
}

uint32_t freehand_abi_deserialize_ssd_index(
    const uint8_t *buffer_bytes,
    size_t buffer_length,
    freehand_ssd_block_key_t *entries_out,
    uint32_t entries_capacity,
    size_t entry_struct_size,
    uint32_t *entry_count_out,
    uint32_t *sync_generation_out
)
{
    /* Deserialized SSD key index. */
    freehand_ssd_block_index_t index_table;
    /* Core status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;
    /* Record copy index. */
    uint32_t index = 0u;

    if ((entries_out == NULL) || (entry_count_out == NULL) || (sync_generation_out == NULL)
            || (entry_struct_size != sizeof(freehand_ssd_block_key_t))) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_deserialize_ssd_index(buffer_bytes, buffer_length, &index_table);
    if (status != FREEHAND_STATUS_OK) {
        return (uint32_t)status;
    }
    if (index_table.count > entries_capacity) {
        return (uint32_t)FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    for (index = 0u; index < index_table.count; index++) {
        entries_out[index] = index_table.entries[index];
    }
    *entry_count_out = index_table.count;
    *sync_generation_out = index_table.sync_generation;
    return (uint32_t)FREEHAND_STATUS_OK;
}

uint32_t freehand_abi_plan_prebuffer_bridge(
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
)
{
    /* Bounded SSD key index struct. */
    freehand_ssd_block_index_t index_table;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((report_out == NULL) || (report_struct_size != sizeof(*report_out))) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_load_ssd_keys(entries, entry_count, 0u, entry_struct_size, &index_table);
    if (status != FREEHAND_STATUS_OK) {
        return (uint32_t)status;
    }
    return (uint32_t)freehand_plan_prebuffer_bridge(
        &index_table,
        query_bloom_u64,
        prebuffer_token_budget,
        keep_recent_blocks,
        is_cache_hot != 0u,
        stage_mask_out,
        stage_mask_capacity,
        report_out
    );
}

uint64_t freehand_abi_compute_symbol_bloom(
    const char *text_bytes,
    size_t text_length
)
{
    return freehand_vctx_symbol_bloom_u64(text_bytes, text_length);
}

uint32_t freehand_abi_vctx_wire_spider_web(
    freehand_vctx_page_t *pages,
    uint32_t page_count,
    size_t page_struct_size,
    uint16_t temperature_q15,
    uint16_t symbol_weight_q15
)
{
    uint32_t rc = 0u;

    if (page_struct_size != sizeof(freehand_vctx_page_t)) {
        freehand_c99_trace_record((uint32_t)FREEHAND_SUBSYS_VCTX_SPIDER, 1u, (uint32_t)FREEHAND_VCTX_ERR_RANGE, page_count, 0u, 0u);
        return (uint32_t)FREEHAND_VCTX_ERR_RANGE;
    }
    rc = (uint32_t)freehand_vctx_wire_spider_web(
        pages, page_count, temperature_q15, symbol_weight_q15
    );
    freehand_c99_trace_record(
        (uint32_t)FREEHAND_SUBSYS_VCTX_SPIDER, 1u, rc, page_count,
        (uint32_t)symbol_weight_q15, (uint64_t)page_count * (uint64_t)sizeof(freehand_vctx_page_t)
    );
    return rc;
}

uint32_t freehand_abi_vctx_serialize_index(
    const freehand_vctx_page_t *pages,
    uint32_t page_count,
    uint32_t sync_epoch_u32,
    size_t page_struct_size,
    uint8_t *buffer_out,
    size_t buffer_capacity,
    size_t *bytes_written_out
)
{
    if (page_struct_size != sizeof(freehand_vctx_page_t)) {
        return (uint32_t)FREEHAND_VCTX_ERR_RANGE;
    }
    return (uint32_t)freehand_vctx_serialize_index(
        pages, page_count, sync_epoch_u32, buffer_out, buffer_capacity, bytes_written_out
    );
}

uint32_t freehand_abi_vctx_deserialize_index(
    const uint8_t *buffer_in,
    size_t buffer_length,
    freehand_vctx_page_t *pages_out,
    uint32_t max_pages,
    size_t page_struct_size,
    uint32_t *page_count_out,
    uint32_t *sync_epoch_out
)
{
    if (page_struct_size != sizeof(freehand_vctx_page_t)) {
        return (uint32_t)FREEHAND_VCTX_ERR_RANGE;
    }
    return (uint32_t)freehand_vctx_deserialize_index(
        buffer_in, buffer_length, pages_out, max_pages, page_count_out, sync_epoch_out
    );
}

uint32_t freehand_abi_vctx_select_spider_bridge(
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
)
{
    uint32_t rc = 0u;

    if ((page_struct_size != sizeof(freehand_vctx_page_t))
        || (config_struct_size != sizeof(freehand_vctx_spider_config_t))
        || (report_struct_size != sizeof(freehand_vctx_spider_report_t))) {
        freehand_c99_trace_record((uint32_t)FREEHAND_SUBSYS_VCTX_PAGER, 1u, (uint32_t)FREEHAND_VCTX_ERR_RANGE, page_count, 0u, 0u);
        return (uint32_t)FREEHAND_VCTX_ERR_RANGE;
    }
    if (output_capacity < page_count) {
        freehand_c99_trace_record((uint32_t)FREEHAND_SUBSYS_VCTX_PAGER, 1u, (uint32_t)FREEHAND_VCTX_ERR_BUFFER_SMALL, page_count, output_capacity, 0u);
        return (uint32_t)FREEHAND_VCTX_ERR_BUFFER_SMALL;
    }
    rc = (uint32_t)freehand_vctx_select_spider_bridge(
        pages, page_count, config, stage_mask_out, reliability_out_q15, report_out
    );
    freehand_c99_trace_record(
        (uint32_t)FREEHAND_SUBSYS_VCTX_PAGER, 1u, rc, page_count,
        (report_out != NULL) ? report_out->staged_pages : 0u,
        (report_out != NULL) ? report_out->virtual_total_tokens : 0u
    );
    return rc;
}

uint32_t freehand_abi_vctx_health_status(
    uint32_t *max_pages_out,
    uint32_t *record_bytes_out,
    uint32_t *bss_canaries_ok_out,
    uint32_t *max_hops_out
)
{
    if ((max_pages_out == NULL) || (record_bytes_out == NULL)
        || (bss_canaries_ok_out == NULL) || (max_hops_out == NULL)) {
        return (uint32_t)FREEHAND_VCTX_ERR_NULL;
    }
    *max_pages_out = (uint32_t)FREEHAND_VCTX_MAX_PAGES;
    *record_bytes_out = (uint32_t)FREEHAND_VCTX_RECORD_BYTES;
    *bss_canaries_ok_out = (freehand_vctx_path_scratchpad_healthy()
        && freehand_stream_guard_canaries_healthy()
        && freehand_resource_guard_canaries_healthy()
        && freehand_token_estimator_canaries_healthy()
        && freehand_flash_io_canaries_healthy()
        && freehand_c99_trace_canaries_healthy()) ? 1u : 0u;
    *max_hops_out = (uint32_t)FREEHAND_VCTX_MAX_HOPS;
    return (uint32_t)FREEHAND_VCTX_OK;
}

uint32_t freehand_abi_check_stream_loop(
    const uint8_t *tail_bytes,
    size_t tail_length,
    uint64_t total_streamed_bytes,
    uint64_t max_bytes_limit,
    freehand_stream_loop_report_t *report_out,
    size_t report_struct_size
)
{
    if ((report_out == NULL) || (report_struct_size != sizeof(freehand_stream_loop_report_t))) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    return (uint32_t)freehand_check_stream_loop(
        tail_bytes, tail_length, total_streamed_bytes, max_bytes_limit, report_out
    );
}

uint32_t freehand_abi_sanitize_log_message(
    const char *raw_input,
    size_t raw_length,
    char *clean_out,
    size_t clean_capacity,
    size_t *clean_length_out,
    uint32_t *redactions_out
)
{
    return (uint32_t)freehand_sanitize_log_message(
        raw_input, raw_length, clean_out, clean_capacity, clean_length_out, redactions_out
    );
}

uint32_t freehand_abi_evaluate_resource_guard(
    const freehand_resource_sample_t *sample,
    size_t sample_struct_size,
    freehand_resource_report_t *report_out,
    size_t report_struct_size
)
{
    uint32_t rc = 0u;

    if ((sample == NULL) || (report_out == NULL)
            || (sample_struct_size != sizeof(freehand_resource_sample_t))
            || (report_struct_size != sizeof(freehand_resource_report_t))) {
        freehand_c99_trace_record((uint32_t)FREEHAND_SUBSYS_RESOURCE_GUARD, 1u, (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT, 0u, 0u, 0u);
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    rc = (uint32_t)freehand_evaluate_resource_guard(sample, report_out);
    if ((rc != 0u) || (report_out->verdict != 0u)) {
        freehand_c99_trace_record(
            (uint32_t)FREEHAND_SUBSYS_RESOURCE_GUARD, 1u, rc, 1u,
            report_out->verdict, sample->ram_used_bytes
        );
    }
    return rc;
}

void freehand_abi_reset_resource_guard(void)
{
    freehand_reset_resource_guard();
}

uint32_t freehand_abi_estimate_tokens(
    const uint8_t *utf8_bytes,
    size_t byte_length,
    freehand_token_stats_t *stats_out,
    size_t stats_struct_size
)
{
    if ((stats_out == NULL) || (stats_struct_size != sizeof(freehand_token_stats_t))) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    return (uint32_t)freehand_estimate_tokens(utf8_bytes, byte_length, stats_out);
}

uint32_t freehand_abi_flash_validate_range(
    uint64_t file_offset_u64,
    uint32_t payload_bytes_u32,
    uint64_t file_size_u64
)
{
    return freehand_flash_extent_validate_range(file_offset_u64, payload_bytes_u32, file_size_u64)
        ? 1u : 0u;
}

uint32_t freehand_abi_flash_plan_waves(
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
)
{
    uint32_t rc = 0u;

    if ((request_struct_size != sizeof(freehand_flash_io_request_t))
            || (config_struct_size != sizeof(freehand_flash_io_config_t))
            || (extent_struct_size != sizeof(freehand_flash_io_extent_t))
            || (status_struct_size != sizeof(freehand_flash_io_status_t))
            || (report_struct_size != sizeof(freehand_flash_io_report_t))) {
        freehand_c99_trace_record((uint32_t)FREEHAND_SUBSYS_FLASH_IO, 1u, (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT, request_count, 0u, 0u);
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    rc = (uint32_t)freehand_flash_plan_waves(
        requests, request_count, file_size_u64, config,
        order_out, order_capacity, extents_out, extents_capacity,
        statuses_out, statuses_capacity, report_out
    );
    freehand_c99_trace_record(
        (uint32_t)FREEHAND_SUBSYS_FLASH_IO, 1u, rc, request_count,
        (report_out != NULL) ? report_out->rejected_requests : 0u,
        (report_out != NULL) ? report_out->total_extent_bytes : 0u
    );
    return rc;
}

uint32_t freehand_abi_flash_health_status(
    uint32_t *max_requests_out,
    uint32_t *default_wave_depth_out,
    uint32_t *page_bytes_out,
    uint32_t *bss_canaries_ok_out
)
{
    if ((max_requests_out == NULL) || (default_wave_depth_out == NULL)
            || (page_bytes_out == NULL) || (bss_canaries_ok_out == NULL)) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    *max_requests_out = (uint32_t)FREEHAND_FLASH_MAX_REQUESTS;
    *default_wave_depth_out = (uint32_t)FREEHAND_FLASH_DEFAULT_WAVE_DEPTH;
    *page_bytes_out = (uint32_t)FREEHAND_FLASH_PAGE_BYTES;
    *bss_canaries_ok_out = freehand_flash_io_canaries_healthy() ? 1u : 0u;
    return (uint32_t)FREEHAND_STATUS_OK;
}

uint32_t freehand_abi_trace_drain(
    uint32_t after_seq_id,
    freehand_c99_trace_event_t *events_out,
    uint32_t max_events,
    size_t event_struct_size,
    uint32_t *event_count_out,
    freehand_c99_trace_summary_t *summary_out,
    size_t summary_struct_size
)
{
    if ((event_struct_size != sizeof(freehand_c99_trace_event_t))
            || (summary_struct_size != sizeof(freehand_c99_trace_summary_t))) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    return (uint32_t)freehand_c99_trace_drain(
        after_seq_id, events_out, max_events, event_count_out, summary_out
    );
}

uint32_t freehand_abi_trace_snapshot_profiles(
    freehand_c99_subsys_profile_t *profiles_out,
    uint32_t profiles_capacity,
    size_t profile_struct_size,
    uint32_t *profile_count_out,
    freehand_c99_trace_summary_t *summary_out,
    size_t summary_struct_size
)
{
    if ((profile_struct_size != sizeof(freehand_c99_subsys_profile_t))
            || (summary_struct_size != sizeof(freehand_c99_trace_summary_t))) {
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    return (uint32_t)freehand_c99_trace_snapshot_profiles(
        profiles_out, profiles_capacity, profile_count_out, summary_out
    );
}

void freehand_abi_trace_reset(void)
{
    freehand_c99_trace_reset();
}

uint32_t freehand_abi_calibrate_auto_profile(
    const freehand_auto_calib_input_t *input,
    size_t input_struct_size,
    freehand_auto_calib_report_t *report_out,
    size_t report_struct_size
)
{
    uint32_t rc = 0u;

    if ((input == NULL) || (report_out == NULL)
            || (input_struct_size != sizeof(freehand_auto_calib_input_t))
            || (report_struct_size != sizeof(freehand_auto_calib_report_t))) {
        freehand_c99_trace_record(
            (uint32_t)FREEHAND_SUBSYS_CONTEXT_BUDGET, 2u,
            (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT, 0u, 0u, 0u
        );
        return (uint32_t)FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    rc = (uint32_t)freehand_calibrate_auto_profile(input, report_out);
    freehand_c99_trace_record(
        (uint32_t)FREEHAND_SUBSYS_CONTEXT_BUDGET, 2u, rc, 1u,
        report_out->safeguard_flags, report_out->synced_l1_budget_tokens
    );
    return rc;
}
