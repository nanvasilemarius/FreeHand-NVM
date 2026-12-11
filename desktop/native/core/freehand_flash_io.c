/**
 * @file desktop/native/core/freehand_flash_io.c
 * @created 2026-12-11
 * @modified 2026-12-11
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements FreeHand's hardware-agnostic, MFlashKV-inspired batched L3 Flash-IO planner in
 *   pure ISO C99: checked 4 KiB extent validation and coalescing, WRR High/Low QoS credit
 *   scheduling, intra-wave offset sorting, and per-request IoStatus fault isolation.
 *
 * @role        native-core-flash-io
 * @invariants  zero OS headers | zero heap | zero recursion | canary-fenced BSS | <= 55 NLOC/fn
 * @connects    freehand_flash_io.h -> this -> freehand_native_abi.c
 * @depends
 *   - freehand_flash_io.h: ABI v7 contracts and compile-time size assertions.
 *   - freehand_checked_math.h: overflow-checked u64 addition (SEI CERT INT30-C).
 *   - freehand_memory_guard.h: dual-64-bit BSS canaries and disjoint range checks.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_flash_io_and_l3_sync.py
 * @abi         ISO C99 freestanding-compatible core (ABI v7)
 */

#include "freehand_flash_io.h"

#include "freehand_checked_math.h"
#include "freehand_memory_guard.h"

static const uint32_t FREEHAND_FLASH_INVALID_SLOT = 0xFFFFFFFFu;

typedef struct freehand_flash_bss {
    freehand_canary_pair_t front_canary;
    uint32_t high_queue[FREEHAND_FLASH_MAX_REQUESTS];
    uint32_t low_queue[FREEHAND_FLASH_MAX_REQUESTS];
    freehand_canary_pair_t back_canary;
} freehand_flash_bss_t;

static freehand_flash_bss_t g_flash_bss;
static bool g_flash_bss_ready = false;

static bool freehand_flash_bss_prepare(void)
{
    if (!g_flash_bss_ready) {
        (void)freehand_guard_canary_stamp(&g_flash_bss.front_canary);
        (void)freehand_guard_canary_stamp(&g_flash_bss.back_canary);
        g_flash_bss_ready = true;
    }
    return freehand_guard_canary_verify(&g_flash_bss.front_canary)
        && freehand_guard_canary_verify(&g_flash_bss.back_canary);
}

bool freehand_flash_io_canaries_healthy(void)
{
    return freehand_flash_bss_prepare();
}

freehand_status_t freehand_flash_qos_validate(
    uint32_t wrr_enabled,
    uint32_t high_credits,
    uint32_t low_credits,
    uint32_t *feature_word_out
)
{
    if ((feature_word_out == NULL) || (wrr_enabled > 1u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (wrr_enabled == 0u) {
        *feature_word_out = 0u;
        return FREEHAND_STATUS_OK;
    }
    if ((high_credits < (uint32_t)FREEHAND_FLASH_QOS_MIN_WEIGHT)
            || (high_credits > (uint32_t)FREEHAND_FLASH_QOS_MAX_WEIGHT)
            || (low_credits < (uint32_t)FREEHAND_FLASH_QOS_MIN_WEIGHT)
            || (low_credits > (uint32_t)FREEHAND_FLASH_QOS_MAX_WEIGHT)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    /* Match NVMe arbitration feature word layout (zero-based credits in bits 31:24 and 15:8). */
    *feature_word_out = ((high_credits - 1u) << 24u) | ((low_credits - 1u) << 8u);
    return FREEHAND_STATUS_OK;
}

bool freehand_flash_extent_validate_range(
    uint64_t file_offset_u64,
    uint32_t payload_bytes_u32,
    uint64_t file_size_u64
)
{
    uint64_t end_offset = 0u;

    if ((payload_bytes_u32 == 0u) || (payload_bytes_u32 > (uint32_t)FREEHAND_FLASH_MAX_PAYLOAD_BYTES)) {
        return false;
    }
    if (freehand_checked_add_u64(file_offset_u64, (uint64_t)payload_bytes_u32, &end_offset)
            != FREEHAND_STATUS_OK) {
        return false;
    }
    return end_offset <= file_size_u64;
}

static freehand_status_t freehand_flash_validate_config(
    const freehand_flash_io_config_t *config,
    uint32_t *feature_word_out
)
{
    if (config->struct_size != (uint32_t)sizeof(freehand_flash_io_config_t)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if ((config->operation > (uint32_t)FREEHAND_FLASH_OP_VERIFY)
            || (config->read_policy > (uint32_t)FREEHAND_FLASH_POLICY_PIPELINED)
            || (config->wave_depth == 0u)
            || (config->wave_depth > (uint32_t)FREEHAND_FLASH_MAX_WAVE_DEPTH)
            || (config->max_extent_bytes == 0u)
            || (config->max_extent_bytes > (uint32_t)FREEHAND_FLASH_MAX_PAYLOAD_BYTES)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    return freehand_flash_qos_validate(
        config->wrr_enabled,
        config->wrr_high_credits,
        config->wrr_low_credits,
        feature_word_out
    );
}

static bool freehand_flash_buffers_disjoint(
    const freehand_flash_io_request_t *requests,
    uint32_t request_count,
    const uint32_t *order_out,
    const freehand_flash_io_extent_t *extents_out,
    const freehand_flash_io_status_t *statuses_out,
    const freehand_flash_io_report_t *report_out
)
{
    size_t req_bytes = (size_t)request_count * sizeof(freehand_flash_io_request_t);
    size_t ord_bytes = (size_t)request_count * sizeof(uint32_t);
    size_t ext_bytes = (size_t)request_count * sizeof(freehand_flash_io_extent_t);
    size_t st_bytes = (size_t)request_count * sizeof(freehand_flash_io_status_t);
    size_t rep_bytes = sizeof(freehand_flash_io_report_t);

    if (request_count == 0u) {
        return true;
    }
    return freehand_guard_ranges_disjoint(requests, req_bytes, order_out, ord_bytes)
        && freehand_guard_ranges_disjoint(requests, req_bytes, extents_out, ext_bytes)
        && freehand_guard_ranges_disjoint(requests, req_bytes, statuses_out, st_bytes)
        && freehand_guard_ranges_disjoint(order_out, ord_bytes, extents_out, ext_bytes)
        && freehand_guard_ranges_disjoint(order_out, ord_bytes, statuses_out, st_bytes)
        && freehand_guard_ranges_disjoint(extents_out, ext_bytes, statuses_out, st_bytes)
        && freehand_guard_ranges_disjoint(statuses_out, st_bytes, report_out, rep_bytes);
}

static void freehand_flash_partition_requests(
    const freehand_flash_io_request_t *requests,
    uint32_t request_count,
    uint64_t file_size_u64,
    freehand_flash_io_status_t *statuses_out,
    uint32_t *high_count_out,
    uint32_t *low_count_out,
    uint32_t *rejected_out,
    uint64_t *payload_bytes_out
)
{
    uint32_t idx = 0u;
    uint32_t hi = 0u;
    uint32_t lo = 0u;
    uint32_t rej = 0u;
    uint64_t total_payload = 0u;

    for (idx = 0u; idx < request_count; idx += 1u) {
        uint32_t prio = requests[idx].priority_class;
        bool prio_ok = (prio == (uint32_t)FREEHAND_FLASH_QOS_HIGH)
            || (prio == (uint32_t)FREEHAND_FLASH_QOS_LOW);
        bool range_ok = freehand_flash_extent_validate_range(
            requests[idx].file_offset_u64,
            requests[idx].payload_bytes_u32,
            file_size_u64
        );

        statuses_out[idx].request_id = requests[idx].request_id;
        statuses_out[idx].wave_index = FREEHAND_FLASH_INVALID_SLOT;
        statuses_out[idx].extent_index = FREEHAND_FLASH_INVALID_SLOT;
        if (!prio_ok || !range_ok) {
            statuses_out[idx].code = (uint32_t)FREEHAND_FLASH_CODE_BOUNDS_ERR;
            rej += 1u;
            continue;
        }
        statuses_out[idx].code = (uint32_t)FREEHAND_FLASH_CODE_PENDING;
        total_payload = freehand_saturating_add_u64(
            total_payload, (uint64_t)requests[idx].payload_bytes_u32
        );
        if (prio == (uint32_t)FREEHAND_FLASH_QOS_HIGH) {
            g_flash_bss.high_queue[hi] = idx;
            hi += 1u;
        } else {
            g_flash_bss.low_queue[lo] = idx;
            lo += 1u;
        }
    }
    *high_count_out = hi;
    *low_count_out = lo;
    *rejected_out = rej;
    *payload_bytes_out = total_payload;
}

static uint32_t freehand_flash_schedule_wrr(
    uint32_t request_count,
    const freehand_flash_io_status_t *statuses,
    const freehand_flash_io_config_t *config,
    uint32_t high_count,
    uint32_t low_count,
    uint32_t *order_out
)
{
    uint32_t emitted = 0u;
    uint32_t hi_pos = 0u;
    uint32_t lo_pos = 0u;
    uint32_t idx = 0u;
    uint32_t total_valid = high_count + low_count;

    if (config->wrr_enabled == 0u) {
        for (idx = 0u; idx < request_count; idx += 1u) {
            if (statuses[idx].code == (uint32_t)FREEHAND_FLASH_CODE_PENDING) {
                order_out[emitted] = idx;
                emitted += 1u;
            }
        }
        return emitted;
    }
    /* Bounded by total_valid rounds because every round emits at least one item. */
    for (idx = 0u; (idx < total_valid) && (emitted < total_valid); idx += 1u) {
        uint32_t credit = 0u;
        for (credit = 0u; (credit < config->wrr_high_credits) && (hi_pos < high_count); credit += 1u) {
            order_out[emitted] = g_flash_bss.high_queue[hi_pos];
            emitted += 1u;
            hi_pos += 1u;
        }
        for (credit = 0u; (credit < config->wrr_low_credits) && (lo_pos < low_count); credit += 1u) {
            order_out[emitted] = g_flash_bss.low_queue[lo_pos];
            emitted += 1u;
            lo_pos += 1u;
        }
    }
    return emitted;
}

static void freehand_flash_sort_wave_by_offset(
    const freehand_flash_io_request_t *requests,
    uint32_t *order_out,
    uint32_t wave_start,
    uint32_t wave_end
)
{
    uint32_t pos = 0u;
    bool already_sorted = true;

    /* Fast-path O(N) scan: append-only .dat waves are usually already offset-monotonic. */
    for (pos = wave_start + 1u; pos < wave_end; pos += 1u) {
        uint32_t prev_idx = order_out[pos - 1u];
        uint32_t cur_idx = order_out[pos];
        uint64_t prev_off = requests[prev_idx].file_offset_u64;
        uint64_t cur_off = requests[cur_idx].file_offset_u64;
        if ((prev_off > cur_off) || ((prev_off == cur_off) && (prev_idx > cur_idx))) {
            already_sorted = false;
            break;
        }
    }
    if (already_sorted) {
        return;
    }
    /* Insertion sort keeps wave_depth <= 256 deterministic without qsort or recursion. */
    for (pos = wave_start + 1u; pos < wave_end; pos += 1u) {
        uint32_t key_idx = order_out[pos];
        uint64_t key_off = requests[key_idx].file_offset_u64;
        uint32_t scan = pos;

        while (scan > wave_start) {
            uint32_t prev_idx = order_out[scan - 1u];
            uint64_t prev_off = requests[prev_idx].file_offset_u64;
            if ((prev_off < key_off) || ((prev_off == key_off) && (prev_idx < key_idx))) {
                break;
            }
            order_out[scan] = prev_idx;
            scan -= 1u;
        }
        order_out[scan] = key_idx;
    }
}

static bool freehand_flash_can_coalesce(
    const freehand_flash_io_extent_t *cur_ext,
    const freehand_flash_io_request_t *req,
    const freehand_flash_io_config_t *config,
    uint64_t *merged_end_out
)
{
    uint64_t cur_end = 0u;
    uint64_t gap_limit = 0u;
    uint64_t req_end = 0u;
    uint64_t merged_end = 0u;
    uint64_t merged_span = 0u;

    if (config->read_policy != (uint32_t)FREEHAND_FLASH_POLICY_FUSED) {
        return false;
    }
    if (freehand_checked_add_u64(cur_ext->file_offset_u64, (uint64_t)cur_ext->read_bytes_u32, &cur_end)
            != FREEHAND_STATUS_OK) {
        return false;
    }
    if (freehand_checked_add_u64(cur_end, (uint64_t)config->coalesce_gap_bytes, &gap_limit)
            != FREEHAND_STATUS_OK) {
        return false;
    }
    if ((req->file_offset_u64 < cur_ext->file_offset_u64) || (req->file_offset_u64 > gap_limit)) {
        return false;
    }
    if (freehand_checked_add_u64(req->file_offset_u64, (uint64_t)req->payload_bytes_u32, &req_end)
            != FREEHAND_STATUS_OK) {
        return false;
    }
    merged_end = (req_end > cur_end) ? req_end : cur_end;
    merged_span = merged_end - cur_ext->file_offset_u64;
    if ((merged_span > (uint64_t)config->max_extent_bytes)
            || (merged_span > (uint64_t)FREEHAND_FLASH_MAX_PAYLOAD_BYTES)) {
        return false;
    }
    *merged_end_out = merged_end;
    return true;
}

static void freehand_flash_build_wave_extents(
    const freehand_flash_io_request_t *requests,
    const freehand_flash_io_config_t *config,
    const uint32_t *order_out,
    uint32_t wave_index,
    uint32_t wave_start,
    uint32_t wave_end,
    freehand_flash_io_extent_t *extents_out,
    freehand_flash_io_status_t *statuses_out,
    uint32_t *extent_count_io,
    uint64_t *total_extent_bytes_io
)
{
    uint32_t pos = 0u;
    bool has_open = false;
    uint32_t cur_ext_idx = 0u;

    for (pos = wave_start; pos < wave_end; pos += 1u) {
        uint32_t req_idx = order_out[pos];
        const freehand_flash_io_request_t *req = &requests[req_idx];
        uint64_t merged_end = 0u;

        if (has_open && freehand_flash_can_coalesce(&extents_out[cur_ext_idx], req, config, &merged_end)) {
            uint32_t old_bytes = extents_out[cur_ext_idx].read_bytes_u32;
            uint32_t new_bytes = (uint32_t)(merged_end - extents_out[cur_ext_idx].file_offset_u64);
            extents_out[cur_ext_idx].read_bytes_u32 = new_bytes;
            extents_out[cur_ext_idx].request_count += 1u;
            if (req->priority_class == (uint32_t)FREEHAND_FLASH_QOS_HIGH) {
                extents_out[cur_ext_idx].priority_class = (uint32_t)FREEHAND_FLASH_QOS_HIGH;
            }
            if (new_bytes > old_bytes) {
                *total_extent_bytes_io = freehand_saturating_add_u64(
                    *total_extent_bytes_io, (uint64_t)(new_bytes - old_bytes)
                );
            }
        } else {
            cur_ext_idx = *extent_count_io;
            extents_out[cur_ext_idx].wave_index = wave_index;
            extents_out[cur_ext_idx].first_order_pos = pos;
            extents_out[cur_ext_idx].request_count = 1u;
            extents_out[cur_ext_idx].priority_class = req->priority_class;
            extents_out[cur_ext_idx].file_offset_u64 = req->file_offset_u64;
            extents_out[cur_ext_idx].read_bytes_u32 = req->payload_bytes_u32;
            extents_out[cur_ext_idx].reserved_pad = 0u;
            *extent_count_io += 1u;
            *total_extent_bytes_io = freehand_saturating_add_u64(
                *total_extent_bytes_io, (uint64_t)req->payload_bytes_u32
            );
            has_open = true;
        }
        statuses_out[req_idx].wave_index = wave_index;
        statuses_out[req_idx].extent_index = cur_ext_idx;
    }
}

static void freehand_flash_populate_report(
    freehand_flash_io_report_t *report_out,
    uint32_t total_requests,
    uint32_t valid_requests,
    uint32_t rejected_requests,
    uint32_t wave_count,
    uint32_t extent_count,
    uint32_t high_count,
    uint32_t low_count,
    uint32_t canaries_ok,
    uint64_t total_payload_bytes,
    uint64_t total_extent_bytes,
    uint32_t feature_word
)
{
    report_out->struct_size = (uint32_t)sizeof(freehand_flash_io_report_t);
    report_out->total_requests = total_requests;
    report_out->valid_requests = valid_requests;
    report_out->rejected_requests = rejected_requests;
    report_out->wave_count = wave_count;
    report_out->extent_count = extent_count;
    report_out->high_priority_count = high_count;
    report_out->low_priority_count = low_count;
    report_out->coalesced_requests = (valid_requests >= extent_count)
        ? (valid_requests - extent_count)
        : 0u;
    report_out->bss_canaries_ok = canaries_ok;
    report_out->total_payload_bytes = total_payload_bytes;
    report_out->total_extent_bytes = total_extent_bytes;
    report_out->qos_feature_word = feature_word;
    report_out->reserved_pad = 0u;
}

static freehand_status_t freehand_flash_validate_plan_args(
    const freehand_flash_io_request_t *requests,
    uint32_t request_count,
    const freehand_flash_io_config_t *config,
    const uint32_t *order_out,
    uint32_t order_capacity,
    const freehand_flash_io_extent_t *extents_out,
    uint32_t extents_capacity,
    const freehand_flash_io_status_t *statuses_out,
    uint32_t statuses_capacity,
    const freehand_flash_io_report_t *report_out,
    uint32_t *feature_word_out
)
{
    if ((config == NULL) || (report_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (request_count > (uint32_t)FREEHAND_FLASH_MAX_REQUESTS) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    if (freehand_flash_validate_config(config, feature_word_out) != FREEHAND_STATUS_OK) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (!freehand_flash_bss_prepare()) {
        return FREEHAND_STATUS_ORIGIN_REJECTED;
    }
    if (request_count == 0u) {
        return FREEHAND_STATUS_OK;
    }
    if ((requests == NULL) || (order_out == NULL) || (extents_out == NULL) || (statuses_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if ((order_capacity < request_count) || (extents_capacity < request_count)
            || (statuses_capacity < request_count)) {
        return FREEHAND_STATUS_BUFFER_TOO_SMALL;
    }
    if (!freehand_flash_buffers_disjoint(
            requests, request_count, order_out, extents_out, statuses_out, report_out)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    return FREEHAND_STATUS_OK;
}

static uint32_t freehand_flash_slice_all_waves(
    const freehand_flash_io_request_t *requests,
    const freehand_flash_io_config_t *config,
    uint32_t valid,
    uint32_t *order_out,
    freehand_flash_io_extent_t *extents_out,
    freehand_flash_io_status_t *statuses_out,
    uint32_t *extent_count_out,
    uint64_t *total_extents_out
)
{
    uint32_t wave_count = 0u;
    uint32_t wave_start = 0u;

    for (wave_start = 0u; wave_start < valid; wave_start += config->wave_depth) {
        uint32_t rem = valid - wave_start;
        uint32_t wave_len = (rem < config->wave_depth) ? rem : config->wave_depth;
        uint32_t wave_end = wave_start + wave_len;
        freehand_flash_sort_wave_by_offset(requests, order_out, wave_start, wave_end);
        freehand_flash_build_wave_extents(
            requests, config, order_out, wave_count, wave_start, wave_end,
            extents_out, statuses_out, extent_count_out, total_extents_out
        );
        wave_count += 1u;
    }
    return wave_count;
}

freehand_status_t freehand_flash_plan_waves(
    const freehand_flash_io_request_t *requests,
    uint32_t request_count,
    uint64_t file_size_u64,
    const freehand_flash_io_config_t *config,
    uint32_t *order_out,
    uint32_t order_capacity,
    freehand_flash_io_extent_t *extents_out,
    uint32_t extents_capacity,
    freehand_flash_io_status_t *statuses_out,
    uint32_t statuses_capacity,
    freehand_flash_io_report_t *report_out
)
{
    freehand_status_t arg_status = FREEHAND_STATUS_OK;
    uint32_t feature_word = 0u;
    uint32_t high_count = 0u;
    uint32_t low_count = 0u;
    uint32_t rejected = 0u;
    uint32_t valid = 0u;
    uint32_t wave_count = 0u;
    uint32_t extent_count = 0u;
    uint64_t total_payload = 0u;
    uint64_t total_extents = 0u;
    bool canaries_ok = false;

    arg_status = freehand_flash_validate_plan_args(
        requests, request_count, config, order_out, order_capacity,
        extents_out, extents_capacity, statuses_out, statuses_capacity,
        report_out, &feature_word
    );
    if (arg_status != FREEHAND_STATUS_OK) {
        return arg_status;
    }
    if (request_count == 0u) {
        freehand_flash_populate_report(report_out, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 0u, 0u, feature_word);
        return FREEHAND_STATUS_OK;
    }
    freehand_flash_partition_requests(
        requests, request_count, file_size_u64, statuses_out,
        &high_count, &low_count, &rejected, &total_payload
    );
    valid = freehand_flash_schedule_wrr(
        request_count, statuses_out, config, high_count, low_count, order_out
    );
    wave_count = freehand_flash_slice_all_waves(
        requests, config, valid, order_out, extents_out, statuses_out, &extent_count, &total_extents
    );
    canaries_ok = freehand_flash_bss_prepare();
    freehand_flash_populate_report(
        report_out, request_count, valid, rejected, wave_count, extent_count,
        high_count, low_count, canaries_ok ? 1u : 0u, total_payload, total_extents, feature_word
    );
    return canaries_ok ? FREEHAND_STATUS_OK : FREEHAND_STATUS_ORIGIN_REJECTED;
}
