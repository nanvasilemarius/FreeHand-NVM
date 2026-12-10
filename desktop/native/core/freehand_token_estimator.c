/**
 * @file desktop/native/core/freehand_token_estimator.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements FreeHand's canary-fenced pure ISO C99 single-pass O(N) BPE-aware
 *   UTF-8 & code token estimator replacing naive len/4 estimation in Python hot paths.
 *
 * @role        native-core-token-estimator
 * @invariants  zero OS headers | zero heap | zero recursion | dual BSS canaries | <= 55 NLOC/fn
 * @connects    freehand_token_estimator.h -> this -> freehand_native_abi.c
 * @depends
 *   - freehand_token_estimator.h: stats struct and constants.
 *   - freehand_memory_guard.h: dual 128-bit BSS canary fences.
 * @verified_by desktop/native/tests/test_freehand_native_core.c (Suite 13)
 * @abi         ISO C99 freestanding-compatible core (ABI v6)
 */

#include "freehand_token_estimator.h"

#include "freehand_memory_guard.h"

typedef struct freehand_token_estimator_bss {
    /* Front 128-bit canary fence. */
    freehand_canary_pair_t front_canary;
    /* Total invocations counter. */
    uint64_t total_calls;
    /* Back 128-bit canary fence. */
    freehand_canary_pair_t back_canary;
} freehand_token_estimator_bss_t;

static freehand_token_estimator_bss_t g_token_est_bss;
static bool g_token_est_ready = false;

static bool freehand_token_est_ensure_bss(void) {
    if (!g_token_est_ready) {
        (void)freehand_zero_memory(&g_token_est_bss, sizeof(g_token_est_bss), sizeof(g_token_est_bss));
        (void)freehand_guard_canary_stamp(&g_token_est_bss.front_canary);
        (void)freehand_guard_canary_stamp(&g_token_est_bss.back_canary);
        g_token_est_ready = true;
    }
    return freehand_guard_canary_verify(&g_token_est_bss.front_canary)
        && freehand_guard_canary_verify(&g_token_est_bss.back_canary);
}

bool freehand_token_estimator_canaries_healthy(void) {
    if (!g_token_est_ready) {
        return true;
    }
    return freehand_guard_canary_verify(&g_token_est_bss.front_canary)
        && freehand_guard_canary_verify(&g_token_est_bss.back_canary);
}

static bool freehand_is_ascii_alnum(uint8_t ch) {
    return ((ch >= (uint8_t)'a') && (ch <= (uint8_t)'z'))
        || ((ch >= (uint8_t)'A') && (ch <= (uint8_t)'Z'))
        || ((ch >= (uint8_t)'0') && (ch <= (uint8_t)'9'))
        || (ch == (uint8_t)'_');
}

static bool freehand_is_base64_char(uint8_t ch) {
    return freehand_is_ascii_alnum(ch)
        || (ch == (uint8_t)'+')
        || (ch == (uint8_t)'/')
        || (ch == (uint8_t)'=');
}

static bool freehand_matches_base64_marker(const uint8_t *buf, size_t len, size_t pos) {
    static const uint8_t MARKER[7] = {'b', 'a', 's', 'e', '6', '4', ','};
    size_t idx = 0u;

    if ((pos + 7u) > len) {
        return false;
    }
    for (idx = 0u; idx < 7u; idx += 1u) {
        if (buf[pos + idx] != MARKER[idx]) {
            return false;
        }
    }
    return true;
}

static size_t freehand_try_skip_base64(const uint8_t *buf, size_t len, size_t pos) {
    size_t cursor = pos + 7u;

    if (!freehand_matches_base64_marker(buf, len, pos)) {
        return 0u;
    }
    while ((cursor < len) && freehand_is_base64_char(buf[cursor])) {
        cursor += 1u;
    }
    if ((cursor - (pos + 7u)) >= (size_t)FREEHAND_TOKEN_BASE64_MIN_RUN) {
        return cursor - pos;
    }
    return 0u;
}

typedef struct freehand_token_scan_state {
    uint64_t word_run;
    uint64_t punct_run;
    uint64_t word_tok;
    uint64_t sym_tok;
    uint64_t mb_half_tok;
    uint64_t img_tok;
    uint64_t skipped_b64;
} freehand_token_scan_state_t;

static void freehand_flush_state(freehand_token_scan_state_t *st) {
    if (st->word_run > 0u) {
        st->word_tok += (st->word_run + 3u) / 4u;
        st->word_run = 0u;
    }
    if (st->punct_run > 0u) {
        st->sym_tok += ((st->punct_run * 2u) + 2u) / 3u;
        st->punct_run = 0u;
    }
}

static size_t freehand_token_step_byte(
    const uint8_t *buf,
    size_t len,
    size_t idx,
    freehand_token_scan_state_t *st
) {
    uint8_t ch = buf[idx];

    if (ch == (uint8_t)'b') {
        size_t b64_span = freehand_try_skip_base64(buf, len, idx);
        if (b64_span > 0u) {
            freehand_flush_state(st);
            st->skipped_b64 += (uint64_t)b64_span;
            st->img_tok += (uint64_t)FREEHAND_TOKEN_IMAGE_FLAT_COST;
            return b64_span;
        }
    }
    if (freehand_is_ascii_alnum(ch)) {
        if (st->punct_run > 0u) {
            freehand_flush_state(st);
        }
        st->word_run += 1u;
    } else if ((ch >= 0x21u) && (ch <= 0x7Eu)) {
        if (st->word_run > 0u) {
            freehand_flush_state(st);
        }
        st->punct_run += 1u;
    } else if (ch >= 0xC0u) {
        freehand_flush_state(st);
        st->mb_half_tok += (ch >= 0xE0u) ? 3u : 2u;
    } else if (ch <= 0x20u) {
        freehand_flush_state(st);
    }
    return 1u;
}

freehand_status_t freehand_estimate_tokens(
    const uint8_t *utf8_bytes,
    size_t byte_length,
    freehand_token_stats_t *stats_out
) {
    freehand_token_scan_state_t st;
    size_t idx = 0u;

    if ((stats_out == NULL) || ((byte_length > 0u) && (utf8_bytes == NULL))
            || (stats_out->struct_size != (uint32_t)sizeof(freehand_token_stats_t))) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (!freehand_token_est_ensure_bss()) {
        stats_out->bss_canaries_ok = 0u;
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    (void)freehand_zero_memory(&st, sizeof(st), sizeof(st));
    while (idx < byte_length) {
        idx += freehand_token_step_byte(utf8_bytes, byte_length, idx, &st);
    }
    freehand_flush_state(&st);
    g_token_est_bss.total_calls += 1u;

    stats_out->ascii_word_tokens = st.word_tok;
    stats_out->code_symbol_tokens = st.sym_tok;
    stats_out->cjk_multibyte_tokens = (st.mb_half_tok + 1u) / 2u;
    stats_out->base64_skipped_bytes = st.skipped_b64;
    stats_out->estimated_tokens = st.word_tok + st.sym_tok + stats_out->cjk_multibyte_tokens + st.img_tok;
    if ((byte_length > 0u) && (stats_out->estimated_tokens == 0u)) {
        stats_out->estimated_tokens = 1u;
    }
    stats_out->bss_canaries_ok = freehand_token_estimator_canaries_healthy() ? 1u : 0u;
    return FREEHAND_STATUS_OK;
}
