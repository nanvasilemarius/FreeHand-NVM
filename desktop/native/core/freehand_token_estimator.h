/**
 * @file desktop/native/core/freehand_token_estimator.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Pure ISO C99 freestanding single-pass BPE-aware UTF-8 & code token estimator
 *   handling ASCII words, dense code operators/punctuation, CJK/Emoji multibyte
 *   sequences, and inline base64 data-URI image runs with dual 128-bit BSS canaries.
 *
 * @role        native-core-token-estimator
 * @invariants  zero OS headers | zero heap | zero recursion | dual BSS canaries | <= 55 NLOC/fn
 * @connects    freehand_native_abi.h -> this -> freehand_token_estimator.c
 * @depends
 *   - stdbool.h, stddef.h, stdint.h
 *   - freehand_safe_memory.h: freehand_status_t
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 13)
 * @abi         ISO C99 freestanding-compatible core (ABI v6)
 */

#ifndef FREEHAND_TOKEN_ESTIMATOR_H
#define FREEHAND_TOKEN_ESTIMATOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freehand_safe_memory.h"

enum {
    FREEHAND_TOKEN_BASE64_MIN_RUN = 128u,
    FREEHAND_TOKEN_IMAGE_FLAT_COST = 85u
};

typedef struct freehand_token_stats {
    uint32_t struct_size;
    uint32_t bss_canaries_ok;
    uint64_t estimated_tokens;
    uint64_t ascii_word_tokens;
    uint64_t code_symbol_tokens;
    uint64_t cjk_multibyte_tokens;
    uint64_t base64_skipped_bytes;
} freehand_token_stats_t;

typedef char freehand_token_stats_size_check[
    (sizeof(freehand_token_stats_t) == 48u) ? 1 : -1
];

freehand_status_t freehand_estimate_tokens(
    const uint8_t *utf8_bytes,
    size_t byte_length,
    freehand_token_stats_t *stats_out
);

bool freehand_token_estimator_canaries_healthy(void);

#endif /* FREEHAND_TOKEN_ESTIMATOR_H */
