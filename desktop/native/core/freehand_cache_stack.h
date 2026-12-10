/**
 * @file desktop/native/core/freehand_cache_stack.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Pure ISO C99 flat-stack key-value prefix index and KV-cache economics engine. Enforces
 *   strict bottom-to-top prefix hash chaining (preventing random-order cache poisoning), detects
 *   exact prefix divergence points, and computes HOT/COLD state and pruning break-even turns.
 *
 * @role        native-core-cache-stack
 * @invariants  zero OS headers | zero heap allocation | zero floating point | deterministic u64 math
 * @connects    freehand_safe_memory.h -> this -> freehand_cache_stack.c
 * @depends
 *   - freehand_safe_memory.h: status codes and fixed-width types.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_CACHE_STACK_H
#define FREEHAND_NATIVE_CACHE_STACK_H

#include "freehand_safe_memory.h"

enum freehand_cache_stack_limits {
    FREEHAND_CACHE_STACK_CAPACITY = 256u,
    FREEHAND_CACHE_MAX_BREAKEVEN_TURNS = 1000000u
};

typedef enum freehand_cache_tier {
    FREEHAND_CACHE_TIER_PINNED = 0,
    FREEHAND_CACHE_TIER_HISTORY = 1,
    FREEHAND_CACHE_TIER_VOLATILE = 2
} freehand_cache_tier_t;

typedef struct freehand_cache_frame {
    /* Low 64 bits of this frame's content hash. */
    uint64_t frame_hash_lo;
    /* High 64 bits of this frame's content hash. */
    uint64_t frame_hash_hi;
    /* Low 64 bits of cumulative prefix hash H[i] = Mix(H[i-1], frame[i]). */
    uint64_t prefix_hash_lo;
    /* High 64 bits of cumulative prefix hash H[i] = Mix(H[i-1], frame[i]). */
    uint64_t prefix_hash_hi;
    /* Estimated token count for this frame. */
    uint32_t token_count;
    /* Stability tier (pinned static base, frozen history, or volatile tail). */
    freehand_cache_tier_t tier;
    /* True when raw observation bytes were replaced by an observation mask. */
    bool is_masked;
} freehand_cache_frame_t;

typedef struct freehand_cache_stack {
    /* Ordered flat array of prefix-chained cache frames. */
    freehand_cache_frame_t frames[FREEHAND_CACHE_STACK_CAPACITY];
    /* Active frame count (0..FREEHAND_CACHE_STACK_CAPACITY). */
    uint32_t count;
    /* Cumulative token count across all active frames. */
    uint64_t total_tokens;
} freehand_cache_stack_t;

typedef struct freehand_cache_economics_input {
    /* Total input tokens billed on the turn (plain + cached + written). */
    uint64_t input_tokens;
    /* Input tokens served from provider KV cache. */
    uint64_t cached_read_tokens;
    /* Input tokens written to provider KV cache. */
    uint64_t cache_write_tokens;
    /* Tokens that would remain after a candidate prune/mask operation. */
    uint64_t remaining_after_prune_tokens;
    /* Tokens removed by a candidate prune/mask operation. */
    uint64_t pruned_tokens;
    /* Standard uncached input price in microdollars per 1M tokens. */
    uint64_t input_rate_microdollars_per_million;
    /* Cached input read price in microdollars per 1M tokens. */
    uint64_t cached_rate_microdollars_per_million;
    /* Cache write price in microdollars per 1M tokens. */
    uint64_t write_rate_microdollars_per_million;
    /* Seconds elapsed since the previous cached request. */
    uint64_t elapsed_seconds;
    /* Provider cache TTL in seconds (e.g., 300s or 3600s). */
    uint64_t ttl_seconds;
    /* Matched prefix frame count from flat-stack comparison. */
    uint32_t matched_prefix_frames;
} freehand_cache_economics_input_t;

typedef struct freehand_cache_economics_report {
    /* True when provider prefix cache is expected to still be resident in GPU VRAM. */
    bool is_cache_hot;
    /* Remaining TTL seconds (0 when cold). */
    uint64_t ttl_remaining_seconds;
    /* Cache hit ratio in tenths of a percent (0..1000). */
    uint32_t cache_hit_tenths;
    /* Microdollars saved on this turn relative to full uncached input billing. */
    uint64_t saved_microdollars;
    /* Estimated cache-write penalty (microdollars) if a mid-prefix prune busts a hot cache. */
    uint64_t prune_bust_microdollars;
    /* Subsequent turns required for cached-read savings to amortize prune_bust_microdollars. */
    uint32_t prune_breakeven_turns;
    /* True when pruning incurs zero bust penalty (cache cold) or amortizes in <= 4 turns. */
    bool is_prune_economical;
} freehand_cache_economics_report_t;

freehand_status_t freehand_cache_stack_reset(freehand_cache_stack_t *stack);

freehand_status_t freehand_cache_stack_push(
    freehand_cache_stack_t *stack,
    uint64_t frame_hash_lo,
    uint64_t frame_hash_hi,
    uint32_t token_count,
    freehand_cache_tier_t tier,
    bool is_masked
);

freehand_status_t freehand_cache_stack_longest_prefix_match(
    const freehand_cache_stack_t *previous_stack,
    const freehand_cache_stack_t *current_stack,
    uint32_t *matched_frames_out,
    uint64_t *matched_tokens_out
);

freehand_status_t freehand_compute_cache_economics(
    const freehand_cache_economics_input_t *input,
    freehand_cache_economics_report_t *report_out
);

#endif /* FREEHAND_NATIVE_CACHE_STACK_H */
