/**
 * @file desktop/native/core/freehand_flash_io.h
 * @created 2026-12-11
 * @modified 2026-12-11
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Declares FreeHand's hardware-agnostic, MFlashKV-inspired batched L3 Flash-IO planner in
 *   pure ISO C99 (ABI v7): overflow-checked 4 KiB extent validation and coalescing, 2-phase
 *   wave slicing (Fused vs Pipelined read policy), Weighted Round-Robin (WRR) High/Low QoS
 *   credit scheduling, and per-request IoStatus fault isolation.
 *
 * @role        native-core-flash-io
 * @invariants  zero OS headers | zero heap | zero banned libc | padding-free ABI v7 structs
 * @connects    freehand_safe_memory.h, freehand_checked_math.h -> this -> freehand_native_abi.h
 * @depends
 *   - <stdbool.h>, <stddef.h>, <stdint.h>: freestanding fixed-width types.
 *   - freehand_safe_memory.h: freehand_status_t error contract.
 * @verified_by desktop/native/tests/test_freehand_native_core.c & tests/test_flash_io_and_l3_sync.py
 * @abi         ISO C99 freestanding-compatible core (ABI v7)
 */

#ifndef FREEHAND_NATIVE_CORE_FLASH_IO_H
#define FREEHAND_NATIVE_CORE_FLASH_IO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freehand_safe_memory.h"

enum freehand_flash_io_limits {
    FREEHAND_FLASH_PAGE_BYTES = 4096u,
    FREEHAND_FLASH_MAX_REQUESTS = 4096u,
    FREEHAND_FLASH_DEFAULT_WAVE_DEPTH = 64u,
    FREEHAND_FLASH_MAX_WAVE_DEPTH = 256u,
    FREEHAND_FLASH_MAX_EXTENTS = 4096u,
    FREEHAND_FLASH_MAX_PAYLOAD_BYTES = 16777216u,
    FREEHAND_FLASH_DEFAULT_COALESCE_GAP = 4096u,
    FREEHAND_FLASH_DEFAULT_MAX_EXTENT = 1048576u,
    FREEHAND_FLASH_QOS_MIN_WEIGHT = 1u,
    FREEHAND_FLASH_QOS_MAX_WEIGHT = 256u,
    FREEHAND_FLASH_REQUEST_BYTES = 40u,
    FREEHAND_FLASH_CONFIG_BYTES = 40u,
    FREEHAND_FLASH_EXTENT_BYTES = 32u,
    FREEHAND_FLASH_STATUS_BYTES = 16u,
    FREEHAND_FLASH_REPORT_BYTES = 64u
};

enum freehand_flash_io_op {
    FREEHAND_FLASH_OP_READ = 0u,
    FREEHAND_FLASH_OP_WRITE = 1u,
    FREEHAND_FLASH_OP_VERIFY = 2u
};

enum freehand_flash_read_policy {
    FREEHAND_FLASH_POLICY_FUSED = 0u,
    FREEHAND_FLASH_POLICY_PIPELINED = 1u
};

/* WRR QoS priority classes mirroring NVMe Create SQ QPRIO semantics (1 = High, 3 = Low). */
enum freehand_flash_qos_class {
    FREEHAND_FLASH_QOS_HIGH = 1u,
    FREEHAND_FLASH_QOS_LOW = 3u
};

/* Per-request fault-isolated result codes inspired by mflashkv::IoCode. */
enum freehand_flash_io_code {
    FREEHAND_FLASH_CODE_PENDING = 0u,
    FREEHAND_FLASH_CODE_SUCCESS = 1u,
    FREEHAND_FLASH_CODE_BOUNDS_ERR = 2u,
    FREEHAND_FLASH_CODE_IO_ERR = 3u,
    FREEHAND_FLASH_CODE_CORRUPT_CRC = 4u,
    FREEHAND_FLASH_CODE_NOT_COMPLETED = 5u
};

typedef struct freehand_flash_io_request {
    /* Caller-assigned 1-based page or block identifier. */
    uint32_t request_id;
    /* WRR QoS priority class (FREEHAND_FLASH_QOS_HIGH or FREEHAND_FLASH_QOS_LOW). */
    uint32_t priority_class;
    /* Caller flags carried verbatim for diagnostics. */
    uint32_t flags;
    /* Explicit alignment padding reserved as zero. */
    uint32_t reserved_pad;
    /* Byte offset inside backing .dat file. */
    uint64_t file_offset_u64;
    /* Exact byte length of payload inside backing .dat file. */
    uint32_t payload_bytes_u32;
    /* Optional caller wave hint (0 = automatic wave assignment). */
    uint32_t wave_hint_u32;
    /* Expected FNV-64a integrity checksum of payload bytes. */
    uint64_t expected_crc64;
} freehand_flash_io_request_t;

typedef struct freehand_flash_io_config {
    /* Must equal sizeof(freehand_flash_io_config_t) == 40u. */
    uint32_t struct_size;
    /* Operation kind (READ, WRITE, or VERIFY). */
    uint32_t operation;
    /* Read execution policy (FUSED coalesces 4 KiB-window extents; PIPELINED keeps 1:1). */
    uint32_t read_policy;
    /* Maximum requests per wave (1..FREEHAND_FLASH_MAX_WAVE_DEPTH). */
    uint32_t wave_depth;
    /* Non-zero enables WRR High/Low QoS interleaving; 0 preserves arrival order. */
    uint32_t wrr_enabled;
    /* Effective High-priority credits per WRR round (1..256). */
    uint32_t wrr_high_credits;
    /* Effective Low-priority credits per WRR round (1..256). */
    uint32_t wrr_low_credits;
    /* Maximum byte gap merged between adjacent offsets in FUSED mode. */
    uint32_t coalesce_gap_bytes;
    /* Soft upper bound in bytes for a single coalesced extent read. */
    uint32_t max_extent_bytes;
    /* Explicit alignment padding reserved as zero. */
    uint32_t reserved_pad;
} freehand_flash_io_config_t;

typedef struct freehand_flash_io_extent {
    /* Zero-based wave index executing this extent. */
    uint32_t wave_index;
    /* Starting index in order_out[] covered by this extent. */
    uint32_t first_order_pos;
    /* Number of consecutive ordered requests served by this extent. */
    uint32_t request_count;
    /* Highest QoS priority class present among requests in this extent. */
    uint32_t priority_class;
    /* Starting byte offset in the backing .dat file. */
    uint64_t file_offset_u64;
    /* Exact byte span to read in one bounded seek+read syscall. */
    uint32_t read_bytes_u32;
    /* Explicit alignment padding reserved as zero. */
    uint32_t reserved_pad;
} freehand_flash_io_extent_t;

typedef struct freehand_flash_io_status {
    /* Echoes request_id from the corresponding input request. */
    uint32_t request_id;
    /* Fault-isolated status code (freehand_flash_io_code). */
    uint32_t code;
    /* Zero-based assigned wave index, or UINT32_MAX when rejected. */
    uint32_t wave_index;
    /* Zero-based assigned extent index, or UINT32_MAX when rejected. */
    uint32_t extent_index;
} freehand_flash_io_status_t;

typedef struct freehand_flash_io_report {
    /* Must equal sizeof(freehand_flash_io_report_t) == 64u. */
    uint32_t struct_size;
    /* Total input requests evaluated. */
    uint32_t total_requests;
    /* Requests passing strict range/QoS validation and scheduled into waves. */
    uint32_t valid_requests;
    /* Requests isolated with FREEHAND_FLASH_CODE_BOUNDS_ERR. */
    uint32_t rejected_requests;
    /* Number of waves planned. */
    uint32_t wave_count;
    /* Number of coalesced or pipelined file extents planned. */
    uint32_t extent_count;
    /* Valid requests scheduled from the High-priority QoS queue. */
    uint32_t high_priority_count;
    /* Valid requests scheduled from the Low-priority QoS queue. */
    uint32_t low_priority_count;
    /* Valid requests saved from separate reads via extent coalescing. */
    uint32_t coalesced_requests;
    /* Non-zero when dual 64-bit BSS scratchpad canaries verified intact. */
    uint32_t bss_canaries_ok;
    /* Sum of valid payload bytes requested (checked u64). */
    uint64_t total_payload_bytes;
    /* Sum of planned extent read spans in bytes (checked u64). */
    uint64_t total_extent_bytes;
    /* Packed NVMe-style WRR arbitration feature word for diagnostics. */
    uint32_t qos_feature_word;
    /* Explicit alignment padding reserved as zero. */
    uint32_t reserved_pad;
} freehand_flash_io_report_t;

typedef char freehand_flash_req_size_assert[
    (sizeof(freehand_flash_io_request_t) == (size_t)FREEHAND_FLASH_REQUEST_BYTES) ? 1 : -1
];
typedef char freehand_flash_cfg_size_assert[
    (sizeof(freehand_flash_io_config_t) == (size_t)FREEHAND_FLASH_CONFIG_BYTES) ? 1 : -1
];
typedef char freehand_flash_ext_size_assert[
    (sizeof(freehand_flash_io_extent_t) == (size_t)FREEHAND_FLASH_EXTENT_BYTES) ? 1 : -1
];
typedef char freehand_flash_stat_size_assert[
    (sizeof(freehand_flash_io_status_t) == (size_t)FREEHAND_FLASH_STATUS_BYTES) ? 1 : -1
];
typedef char freehand_flash_rep_size_assert[
    (sizeof(freehand_flash_io_report_t) == (size_t)FREEHAND_FLASH_REPORT_BYTES) ? 1 : -1
];

freehand_status_t freehand_flash_qos_validate(
    uint32_t wrr_enabled,
    uint32_t high_credits,
    uint32_t low_credits,
    uint32_t *feature_word_out
);

bool freehand_flash_extent_validate_range(
    uint64_t file_offset_u64,
    uint32_t payload_bytes_u32,
    uint64_t file_size_u64
);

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
);

bool freehand_flash_io_canaries_healthy(void);

#endif /* FREEHAND_NATIVE_CORE_FLASH_IO_H */
