/**
 * @file desktop/native/core/freehand_cache_stack.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements deterministic flat-stack prefix hash chaining, longest prefix match detection,
 *   and HOT/COLD cache-bust break-even arithmetic for FreeHand's KV-cache optimization engine.
 *
 * @role        native-core-cache-stack
 * @invariants  zero OS headers | zero heap allocation | zero floating point | <= 50 NLOC per function
 * @connects    freehand_cache_stack.h -> this -> test_freehand_native_core.c
 * @depends
 *   - freehand_cache_stack.h: flat-stack and economics struct definitions.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_cache_stack.h"

static const uint64_t FREEHAND_SPLITMIX_GAMMA = 0x9E3779B97F4A7C15ULL;
static const uint64_t FREEHAND_MIX_MUL_A = 0xBF58476D1CE4E5B9ULL;
static const uint64_t FREEHAND_MIX_MUL_B = 0x94D049BB133111EBULL;
static const uint64_t FREEHAND_ONE_MILLION = 1000000ULL;

static uint64_t freehand_mix_u64(uint64_t value)
{
    /* Avalanche mixing step 1. */
    uint64_t mixed = value + FREEHAND_SPLITMIX_GAMMA;

    mixed = (mixed ^ (mixed >> 30u)) * FREEHAND_MIX_MUL_A;
    mixed = (mixed ^ (mixed >> 27u)) * FREEHAND_MIX_MUL_B;
    return mixed ^ (mixed >> 31u);
}

static uint64_t freehand_tokens_cost_microdollars(uint64_t token_count, uint64_t rate_per_million)
{
    /* Quotient component avoiding u64 overflow for large token counts. */
    uint64_t whole_millions = token_count / FREEHAND_ONE_MILLION;
    /* Remainder tokens under 1,000,000. */
    uint64_t remainder_tokens = token_count % FREEHAND_ONE_MILLION;
    /* Remainder cost component. */
    uint64_t remainder_cost = (remainder_tokens * rate_per_million) / FREEHAND_ONE_MILLION;

    if ((rate_per_million > 0u) && (whole_millions > (UINT64_MAX / rate_per_million))) {
        return UINT64_MAX;
    }
    return (whole_millions * rate_per_million) + remainder_cost;
}

freehand_status_t freehand_cache_stack_reset(freehand_cache_stack_t *stack)
{
    if (stack == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    return freehand_zero_memory(stack, sizeof(*stack), sizeof(*stack));
}

freehand_status_t freehand_cache_stack_push(
    freehand_cache_stack_t *stack,
    uint64_t frame_hash_lo,
    uint64_t frame_hash_hi,
    uint32_t token_count,
    freehand_cache_tier_t tier,
    bool is_masked
)
{
    /* Previous cumulative prefix hash low 64 bits. */
    uint64_t prev_lo = 0u;
    /* Previous cumulative prefix hash high 64 bits. */
    uint64_t prev_hi = 0u;
    /* Target slot pointer inside the flat stack array. */
    freehand_cache_frame_t *slot = NULL;

    if (stack == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (stack->count >= (uint32_t)FREEHAND_CACHE_STACK_CAPACITY) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    if (stack->count > 0u) {
        prev_lo = stack->frames[stack->count - 1u].prefix_hash_lo;
        prev_hi = stack->frames[stack->count - 1u].prefix_hash_hi;
    }
    slot = &stack->frames[stack->count];
    slot->frame_hash_lo = frame_hash_lo;
    slot->frame_hash_hi = frame_hash_hi;
    slot->prefix_hash_lo = freehand_mix_u64(prev_lo ^ frame_hash_lo ^ (uint64_t)stack->count);
    slot->prefix_hash_hi = freehand_mix_u64(prev_hi ^ frame_hash_hi ^ slot->prefix_hash_lo);
    slot->token_count = token_count;
    slot->tier = tier;
    slot->is_masked = is_masked;
    stack->count++;
    if ((uint64_t)token_count <= (UINT64_MAX - stack->total_tokens)) {
        stack->total_tokens += (uint64_t)token_count;
    } else {
        stack->total_tokens = UINT64_MAX;
    }
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_cache_stack_longest_prefix_match(
    const freehand_cache_stack_t *previous_stack,
    const freehand_cache_stack_t *current_stack,
    uint32_t *matched_frames_out,
    uint64_t *matched_tokens_out
)
{
    /* Minimum frame count across both stacks. */
    uint32_t limit = 0u;
    /* Current stack frame index. */
    uint32_t index = 0u;
    /* Running matched token total. */
    uint64_t matched_tokens = 0u;

    if ((previous_stack == NULL) || (current_stack == NULL)
            || (matched_frames_out == NULL) || (matched_tokens_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    limit = (previous_stack->count < current_stack->count) ? previous_stack->count : current_stack->count;
    for (index = 0u; index < limit; index++) {
        /* Previous frame at index. */
        const freehand_cache_frame_t *prev = &previous_stack->frames[index];
        /* Current frame at index. */
        const freehand_cache_frame_t *curr = &current_stack->frames[index];

        if ((prev->prefix_hash_lo != curr->prefix_hash_lo)
                || (prev->prefix_hash_hi != curr->prefix_hash_hi)
                || (prev->frame_hash_lo != curr->frame_hash_lo)
                || (prev->frame_hash_hi != curr->frame_hash_hi)) {
            break;
        }
        matched_tokens += (uint64_t)curr->token_count;
    }
    *matched_frames_out = index;
    *matched_tokens_out = matched_tokens;
    return FREEHAND_STATUS_OK;
}

static uint32_t freehand_compute_hit_tenths(uint64_t cached_tokens, uint64_t input_tokens)
{
    /* Scaled hit ratio in tenths of a percent. */
    uint64_t scaled = 0u;

    if ((input_tokens == 0u) || (cached_tokens == 0u)) {
        return 0u;
    }
    if (cached_tokens >= input_tokens) {
        return 1000u;
    }
    if (cached_tokens <= (UINT64_MAX / 1000u)) {
        scaled = (cached_tokens * 1000u) / input_tokens;
    } else {
        scaled = cached_tokens / (input_tokens / 1000u);
    }
    return (scaled > 1000u) ? 1000u : (uint32_t)scaled;
}

freehand_status_t freehand_compute_cache_economics(
    const freehand_cache_economics_input_t *input,
    freehand_cache_economics_report_t *report_out
)
{
    /* Per-turn microdollar savings from removing pruned_tokens when reading from cache. */
    uint64_t per_turn_saved = 0u;
    /* Uncached vs cached read savings on the current turn. */
    uint64_t uncached_read_cost = 0u;
    /* Actual cached read cost on the current turn. */
    uint64_t actual_read_cost = 0u;
    /* Ceiling division numerator for break-even turn count. */
    uint64_t breakeven = 0u;

    if ((input == NULL) || (report_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_zero_memory(report_out, sizeof(*report_out), sizeof(*report_out));
    report_out->cache_hit_tenths = freehand_compute_hit_tenths(input->cached_read_tokens, input->input_tokens);
    if ((input->matched_prefix_frames > 0u) && (input->ttl_seconds > 0u)
            && (input->elapsed_seconds < input->ttl_seconds)) {
        report_out->is_cache_hot = true;
        report_out->ttl_remaining_seconds = input->ttl_seconds - input->elapsed_seconds;
    }
    uncached_read_cost = freehand_tokens_cost_microdollars(
        input->cached_read_tokens,
        input->input_rate_microdollars_per_million
    );
    actual_read_cost = freehand_tokens_cost_microdollars(
        input->cached_read_tokens,
        input->cached_rate_microdollars_per_million
    );
    if (uncached_read_cost > actual_read_cost) {
        report_out->saved_microdollars = uncached_read_cost - actual_read_cost;
    }
    if (!report_out->is_cache_hot) {
        report_out->is_prune_economical = (input->pruned_tokens > 0u);
        return FREEHAND_STATUS_OK;
    }
    report_out->prune_bust_microdollars = freehand_tokens_cost_microdollars(
        input->remaining_after_prune_tokens,
        input->write_rate_microdollars_per_million
    );
    per_turn_saved = freehand_tokens_cost_microdollars(
        input->pruned_tokens,
        input->cached_rate_microdollars_per_million
    );
    if (per_turn_saved == 0u) {
        report_out->prune_breakeven_turns = (uint32_t)FREEHAND_CACHE_MAX_BREAKEVEN_TURNS;
        report_out->is_prune_economical = false;
        return FREEHAND_STATUS_OK;
    }
    breakeven = (report_out->prune_bust_microdollars + per_turn_saved - 1u) / per_turn_saved;
    if (breakeven > (uint64_t)FREEHAND_CACHE_MAX_BREAKEVEN_TURNS) {
        breakeven = (uint64_t)FREEHAND_CACHE_MAX_BREAKEVEN_TURNS;
    }
    report_out->prune_breakeven_turns = (uint32_t)breakeven;
    report_out->is_prune_economical = (report_out->prune_breakeven_turns <= 4u);
    return FREEHAND_STATUS_OK;
}
