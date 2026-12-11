"""
File:        src/freehand/runtime/native_core.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  Zero-dependency Python 3.9+ ctypes binding to FreeHand's compiled pure ISO C99 shared
  library (freehand_core.dll / libfreehand_core.so / libfreehand_core.dylib), with
  transparent pure-Python fallback for minimal container environments.

Why:
  Executes FreeHand's MISRA-C:2023 / NASA Power of 10 audited C99 modules directly from
  Python for context-budget + Context Rot scoring, prefix-cache economics, O(N) ANSI/CR
  terminal output cleaning, offline FHCS SSD stack serialization, Smart Stack Selection,
  and usage telemetry validation.

Role:        runtime-native-abi-binding
Invariants:  standard library only | Python 3.9+ syntax | ABI v1 handshake | struct_size checked
Connects:    desktop/native/dist/freehand_core.dll -> this -> cache_stack.py, control.py, workbench.py
Depends:
  - ctypes, os, pathlib, sys: standard-library dynamic library loading and C-struct marshaling.
Expected:    Loads freehand_core.dll when present (engine_name() == "c99-native") and returns
             exact structured dicts matching the pure-Python container fallback bit-for-bit.
Importance:  High — single source of truth connecting C99 performance/safety to Python runtime.
VerifiedBy:  tests/test_native_core_binding.py
"""
from __future__ import annotations

import ctypes
import os
from pathlib import Path
import sys
from typing import Any

# Expected version returned by freehand_abi_version().
EXPECTED_ABI_VERSION = 1
# Maximum stack frames supported by the bounded C99 flat-stack array.
MAXIMUM_OFFLINE_FRAMES = 256
# Header byte size of the deterministic FHCS v1 offline binary stack file.
OFFLINE_HEADER_BYTES = 24
# Per-entry byte size of the deterministic FHCS v1 offline binary stack file.
OFFLINE_ENTRY_BYTES = 40
# Header byte size of the deterministic FHBI v1 Key-Value SSD Block Index file.
SSD_INDEX_HEADER_BYTES = 24
# Per-record byte size of the deterministic FHBI v1 Key-Value SSD Block Index file.
SSD_INDEX_RECORD_BYTES = 80
# Minimum and latest supported C ABI versions.
MINIMUM_ABI_VERSION = 1
EXPECTED_ABI_V2_VERSION = 2
EXPECTED_ABI_V3_VERSION = 3
EXPECTED_ABI_V4_VERSION = 4
EXPECTED_ABI_V5_VERSION = 5
EXPECTED_ABI_V6_VERSION = 6
EXPECTED_ABI_V7_VERSION = 7
EXPECTED_ABI_V8_VERSION = 8
EXPECTED_ABI_V9_VERSION = 9
# Maximum virtual pages supported by the C99 3-Layer Virtual Context MMU (ABI v3).
MAXIMUM_VCTX_PAGES = 4096
# Header and record byte sizes for the deterministic FHVC v1 virtual index format.
VCTX_INDEX_HEADER_BYTES = 32
VCTX_INDEX_RECORD_BYTES = 104


class _AbiAutoCalibInput(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("effective_cap_percent", ctypes.c_uint32),
        ("is_compact_model", ctypes.c_uint32),
        ("reserved_pad", ctypes.c_uint32),
        ("window_tokens", ctypes.c_uint64),
        ("explicit_l1_budget", ctypes.c_uint64),
        ("requested_threshold", ctypes.c_uint64),
        ("requested_reserve", ctypes.c_uint64),
        ("requested_keep_recent", ctypes.c_uint64),
        ("ram_total_bytes", ctypes.c_uint64),
        ("vram_total_bytes", ctypes.c_uint64),
    ]


class _AbiAutoCalibReport(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("safeguard_flags", ctypes.c_uint32),
        ("recommended_effective_cap_pct", ctypes.c_uint32),
        ("recommended_spider_preset_id", ctypes.c_uint32),
        ("recommended_min_rel_q15", ctypes.c_uint32),
        ("recommended_max_hops", ctypes.c_uint32),
        ("recommended_micro_offload_tokens", ctypes.c_uint32),
        ("recommended_keep_recent_turns", ctypes.c_uint32),
        ("effective_window_tokens", ctypes.c_uint64),
        ("hardware_safe_window_tokens", ctypes.c_uint64),
        ("synced_l1_budget_tokens", ctypes.c_uint64),
        ("synced_reserve_tokens", ctypes.c_uint64),
        ("synced_threshold_tokens", ctypes.c_uint64),
        ("synced_keep_recent_tokens", ctypes.c_uint64),
        ("min_safe_reserve_tokens", ctypes.c_uint64),
    ]


class _AbiContextInput(ctypes.Structure):
    _fields_ = [
        ("system_tokens", ctypes.c_uint64),
        ("messages_tokens", ctypes.c_uint64),
        ("tool_calls_tokens", ctypes.c_uint64),
        ("tool_outputs_tokens", ctypes.c_uint64),
        ("reasoning_tokens", ctypes.c_uint64),
        ("window_tokens", ctypes.c_uint64),
        ("reserve_tokens", ctypes.c_uint64),
        ("effective_cap_percent", ctypes.c_uint32),
        ("reserved_pad", ctypes.c_uint32),
    ]


class _AbiContextReport(ctypes.Structure):
    _fields_ = [
        ("total_used_tokens", ctypes.c_uint64),
        ("usable_window_tokens", ctypes.c_uint64),
        ("free_headroom_tokens", ctypes.c_uint64),
        ("effective_window_tokens", ctypes.c_uint64),
        ("used_percent_tenths", ctypes.c_uint32),
        ("effective_used_percent_tenths", ctypes.c_uint32),
        ("noise_ratio_tenths", ctypes.c_uint32),
        ("rot_risk_level", ctypes.c_uint32),
        ("is_near_limit", ctypes.c_uint32),
        ("is_overflowing", ctypes.c_uint32),
    ]


class _AbiCacheInput(ctypes.Structure):
    _fields_ = [
        ("input_tokens", ctypes.c_uint64),
        ("cached_read_tokens", ctypes.c_uint64),
        ("cache_write_tokens", ctypes.c_uint64),
        ("remaining_after_prune_tokens", ctypes.c_uint64),
        ("pruned_tokens", ctypes.c_uint64),
        ("input_rate_microdollars_per_million", ctypes.c_uint64),
        ("cached_rate_microdollars_per_million", ctypes.c_uint64),
        ("write_rate_microdollars_per_million", ctypes.c_uint64),
        ("elapsed_seconds", ctypes.c_uint64),
        ("ttl_seconds", ctypes.c_uint64),
        ("matched_prefix_frames", ctypes.c_uint32),
        ("reserved_pad", ctypes.c_uint32),
    ]


class _AbiCacheReport(ctypes.Structure):
    _fields_ = [
        ("ttl_remaining_seconds", ctypes.c_uint64),
        ("saved_microdollars", ctypes.c_uint64),
        ("prune_bust_microdollars", ctypes.c_uint64),
        ("is_cache_hot", ctypes.c_uint32),
        ("cache_hit_tenths", ctypes.c_uint32),
        ("prune_breakeven_turns", ctypes.c_uint32),
        ("is_prune_economical", ctypes.c_uint32),
    ]


class _AbiUsageSample(ctypes.Structure):
    _fields_ = [
        ("input_tokens", ctypes.c_uint64),
        ("output_tokens", ctypes.c_uint64),
        ("cost_microdollars", ctypes.c_uint64),
        ("window_used_tenths", ctypes.c_uint32),
        ("window_minutes", ctypes.c_uint32),
    ]


class _AbiOfflineStackEntry(ctypes.Structure):
    _fields_ = [
        ("frame_index", ctypes.c_uint32),
        ("token_count", ctypes.c_uint32),
        ("tier", ctypes.c_uint32),
        ("is_masked", ctypes.c_uint32),
        ("prefix_hash_lo", ctypes.c_uint64),
        ("prefix_hash_hi", ctypes.c_uint64),
        ("keyword_bloom_u64", ctypes.c_uint64),
    ]


class _AbiSmartSelectReport(ctypes.Structure):
    _fields_ = [
        ("selected_tokens", ctypes.c_uint64),
        ("offloaded_tokens", ctypes.c_uint64),
        ("selected_count", ctypes.c_uint32),
        ("offloaded_count", ctypes.c_uint32),
    ]


class _AbiSsdBlockKey(ctypes.Structure):
    _fields_ = [
        ("block_id", ctypes.c_uint32),
        ("token_count", ctypes.c_uint32),
        ("tier", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
        ("content_hash_lo", ctypes.c_uint64),
        ("content_hash_hi", ctypes.c_uint64),
        ("prefix_hash_lo", ctypes.c_uint64),
        ("prefix_hash_hi", ctypes.c_uint64),
        ("keyword_bloom_u64", ctypes.c_uint64),
        ("payload_offset_u64", ctypes.c_uint64),
        ("payload_bytes_u32", ctypes.c_uint32),
        ("sync_generation_u32", ctypes.c_uint32),
        ("payload_crc64", ctypes.c_uint64),
    ]


class _AbiPrebufferPlanReport(ctypes.Structure):
    _fields_ = [
        ("staged_count", ctypes.c_uint32),
        ("archived_count", ctypes.c_uint32),
        ("staged_tokens", ctypes.c_uint64),
        ("archived_tokens", ctypes.c_uint64),
        ("saved_percent_tenths", ctypes.c_uint32),
        ("reserved_pad", ctypes.c_uint32),
    ]


class _AbiVctxPage(ctypes.Structure):
    _fields_ = [
        ("page_id", ctypes.c_uint32),
        ("token_count", ctypes.c_uint32),
        ("tier", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
        ("content_hash_lo", ctypes.c_uint64),
        ("content_hash_hi", ctypes.c_uint64),
        ("keyword_bloom_u64", ctypes.c_uint64),
        ("symbol_bloom_u64", ctypes.c_uint64),
        ("payload_offset_u64", ctypes.c_uint64),
        ("payload_bytes_u32", ctypes.c_uint32),
        ("last_access_turn", ctypes.c_uint32),
        ("payload_crc64", ctypes.c_uint64),
        ("spider_target_id", ctypes.c_uint32 * 4),
        ("spider_weight_q15", ctypes.c_uint16 * 4),
        ("base_importance_q15", ctypes.c_uint16),
        ("reserved_pad_0", ctypes.c_uint16),
        ("sync_generation_u32", ctypes.c_uint32),
    ]


class _AbiVctxSpiderConfig(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("l1_budget_tokens", ctypes.c_uint32),
        ("keep_recent_turns", ctypes.c_uint32),
        ("max_hops", ctypes.c_uint32),
        ("min_reliability_q15", ctypes.c_uint16),
        ("hop_decay_q15", ctypes.c_uint16),
        ("temperature_q15", ctypes.c_uint16),
        ("symbol_weight_q15", ctypes.c_uint16),
        ("query_keyword_bloom_u64", ctypes.c_uint64),
        ("query_symbol_bloom_u64", ctypes.c_uint64),
    ]


class _AbiVctxSpiderReport(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("total_pages", ctypes.c_uint32),
        ("staged_pages", ctypes.c_uint32),
        ("paged_out_pages", ctypes.c_uint32),
        ("pruned_weak_edges", ctypes.c_uint32),
        ("spider_hops_executed", ctypes.c_uint32),
        ("saved_percent_tenths", ctypes.c_uint32),
        ("max_branch_reliability_q15", ctypes.c_uint32),
        ("virtual_total_tokens", ctypes.c_uint64),
        ("staged_tokens", ctypes.c_uint64),
        ("paged_out_tokens", ctypes.c_uint64),
    ]


class _AbiStreamLoopReport(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("verdict", ctypes.c_uint32),
        ("detected_period_bytes", ctypes.c_uint32),
        ("consecutive_repeats", ctypes.c_uint32),
        ("bss_canaries_ok", ctypes.c_uint32),
        ("usage_percent_tenths", ctypes.c_uint32),
        ("total_streamed_bytes", ctypes.c_uint64),
    ]


class _AbiResourceSample(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("ram_warn_tenths", ctypes.c_uint32),
        ("ram_critical_tenths", ctypes.c_uint32),
        ("vram_warn_tenths", ctypes.c_uint32),
        ("vram_critical_tenths", ctypes.c_uint32),
        ("debounce_ticks", ctypes.c_uint32),
        ("cpu_percent_tenths", ctypes.c_uint32),
        ("reserved_pad", ctypes.c_uint32),
        ("ram_used_bytes", ctypes.c_uint64),
        ("ram_total_bytes", ctypes.c_uint64),
        ("vram_used_bytes", ctypes.c_uint64),
        ("vram_total_bytes", ctypes.c_uint64),
        ("commit_used_bytes", ctypes.c_uint64),
        ("commit_total_bytes", ctypes.c_uint64),
    ]


class _AbiResourceReport(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("verdict", ctypes.c_uint32),
        ("trigger_flags", ctypes.c_uint32),
        ("ram_used_tenths", ctypes.c_uint32),
        ("vram_used_tenths", ctypes.c_uint32),
        ("commit_used_tenths", ctypes.c_uint32),
        ("peak_pressure_tenths", ctypes.c_uint32),
        ("bss_canaries_ok", ctypes.c_uint32),
        ("consecutive_critical_ticks", ctypes.c_uint32),
        ("eff_ram_warn_tenths", ctypes.c_uint32),
        ("eff_ram_crit_tenths", ctypes.c_uint32),
        ("eff_vram_warn_tenths", ctypes.c_uint32),
        ("eff_vram_crit_tenths", ctypes.c_uint32),
        ("eff_debounce_ticks", ctypes.c_uint32),
        ("hardware_tier_id", ctypes.c_uint32),
        ("raw_critical_active", ctypes.c_uint32),
        ("total_samples", ctypes.c_uint64),
        ("total_warnings", ctypes.c_uint64),
    ]


class _AbiTokenStats(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("bss_canaries_ok", ctypes.c_uint32),
        ("estimated_tokens", ctypes.c_uint64),
        ("ascii_word_tokens", ctypes.c_uint64),
        ("code_symbol_tokens", ctypes.c_uint64),
        ("cjk_multibyte_tokens", ctypes.c_uint64),
        ("base64_skipped_bytes", ctypes.c_uint64),
    ]


class _AbiFlashIoRequest(ctypes.Structure):
    _fields_ = [
        ("request_id", ctypes.c_uint32),
        ("priority_class", ctypes.c_uint32),
        ("flags", ctypes.c_uint32),
        ("reserved_pad", ctypes.c_uint32),
        ("file_offset_u64", ctypes.c_uint64),
        ("payload_bytes_u32", ctypes.c_uint32),
        ("wave_hint_u32", ctypes.c_uint32),
        ("expected_crc64", ctypes.c_uint64),
    ]


class _AbiFlashIoConfig(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("operation", ctypes.c_uint32),
        ("read_policy", ctypes.c_uint32),
        ("wave_depth", ctypes.c_uint32),
        ("wrr_enabled", ctypes.c_uint32),
        ("wrr_high_credits", ctypes.c_uint32),
        ("wrr_low_credits", ctypes.c_uint32),
        ("coalesce_gap_bytes", ctypes.c_uint32),
        ("max_extent_bytes", ctypes.c_uint32),
        ("reserved_pad", ctypes.c_uint32),
    ]


class _AbiFlashIoExtent(ctypes.Structure):
    _fields_ = [
        ("wave_index", ctypes.c_uint32),
        ("first_order_pos", ctypes.c_uint32),
        ("request_count", ctypes.c_uint32),
        ("priority_class", ctypes.c_uint32),
        ("file_offset_u64", ctypes.c_uint64),
        ("read_bytes_u32", ctypes.c_uint32),
        ("reserved_pad", ctypes.c_uint32),
    ]


class _AbiFlashIoStatus(ctypes.Structure):
    _fields_ = [
        ("request_id", ctypes.c_uint32),
        ("code", ctypes.c_uint32),
        ("wave_index", ctypes.c_uint32),
        ("extent_index", ctypes.c_uint32),
    ]


class _AbiFlashIoReport(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("total_requests", ctypes.c_uint32),
        ("valid_requests", ctypes.c_uint32),
        ("rejected_requests", ctypes.c_uint32),
        ("wave_count", ctypes.c_uint32),
        ("extent_count", ctypes.c_uint32),
        ("high_priority_count", ctypes.c_uint32),
        ("low_priority_count", ctypes.c_uint32),
        ("coalesced_requests", ctypes.c_uint32),
        ("bss_canaries_ok", ctypes.c_uint32),
        ("total_payload_bytes", ctypes.c_uint64),
        ("total_extent_bytes", ctypes.c_uint64),
        ("qos_feature_word", ctypes.c_uint32),
        ("reserved_pad", ctypes.c_uint32),
    ]


class _AbiTraceEvent(ctypes.Structure):
    _fields_ = [
        ("seq_id", ctypes.c_uint32),
        ("subsystem_id", ctypes.c_uint32),
        ("op_id", ctypes.c_uint32),
        ("status_code", ctypes.c_uint32),
        ("items_processed", ctypes.c_uint32),
        ("detail_u32", ctypes.c_uint32),
        ("bytes_processed_u64", ctypes.c_uint64),
    ]


class _AbiSubsysProfile(ctypes.Structure):
    _fields_ = [
        ("subsystem_id", ctypes.c_uint32),
        ("last_op_id", ctypes.c_uint32),
        ("last_status_code", ctypes.c_uint32),
        ("error_count", ctypes.c_uint32),
        ("call_count", ctypes.c_uint64),
        ("items_total", ctypes.c_uint64),
        ("bytes_total", ctypes.c_uint64),
    ]


class _AbiTraceSummary(ctypes.Structure):
    _fields_ = [
        ("struct_size", ctypes.c_uint32),
        ("ring_capacity", ctypes.c_uint32),
        ("latest_seq_id", ctypes.c_uint32),
        ("total_faults", ctypes.c_uint32),
        ("dropped_events", ctypes.c_uint32),
        ("bss_canaries_ok", ctypes.c_uint32),
        ("total_calls", ctypes.c_uint64),
        ("total_bytes", ctypes.c_uint64),
    ]


def _candidate_library_paths() -> list[Path]:
    """Return ordered filesystem paths where freehand_core shared library may reside."""
    # Explicit environment override if provided by the launcher or test harness.
    override_path = os.environ.get("FREEHAND_CORE_LIB")
    # Platform-specific shared library filename.
    if sys.platform == "win32":
        library_name = "freehand_core.dll"
    elif sys.platform == "darwin":
        library_name = "libfreehand_core.dylib"
    else:
        library_name = "libfreehand_core.so"
    # Repository root inferred from src/freehand/runtime/native_core.py.
    module_directory = Path(__file__).resolve().parent
    # Candidate paths ordered from explicit override to build outputs.
    candidates: list[Path] = []
    if override_path:
        candidates.append(Path(override_path))
    if len(module_directory.parents) >= 3:
        repo_root = module_directory.parents[2]
        candidates.append(repo_root / "desktop" / "native" / "dist" / library_name)
        candidates.append(repo_root / "desktop" / "win" / "dist" / library_name)
    candidates.append(module_directory / library_name)
    candidates.append(Path(sys.executable).resolve().parent / library_name)
    return candidates


def _configure_signatures(library: ctypes.CDLL) -> None:
    """Attach explicit ctypes argument and return types for all 11 exported ABI v1 functions."""
    library.freehand_abi_version.argtypes = []
    library.freehand_abi_version.restype = ctypes.c_uint32

    library.freehand_abi_compute_context_budget.argtypes = [
        ctypes.POINTER(_AbiContextInput),
        ctypes.c_size_t,
        ctypes.POINTER(_AbiContextReport),
        ctypes.c_size_t,
    ]
    library.freehand_abi_compute_context_budget.restype = ctypes.c_uint32

    library.freehand_abi_compute_cache_economics.argtypes = [
        ctypes.POINTER(_AbiCacheInput),
        ctypes.c_size_t,
        ctypes.POINTER(_AbiCacheReport),
        ctypes.c_size_t,
    ]
    library.freehand_abi_compute_cache_economics.restype = ctypes.c_uint32

    library.freehand_abi_longest_prefix_match.argtypes = [
        ctypes.POINTER(ctypes.c_uint64),
        ctypes.POINTER(ctypes.c_uint64),
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint64),
        ctypes.POINTER(ctypes.c_uint64),
        ctypes.POINTER(ctypes.c_uint32),
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint32),
        ctypes.POINTER(ctypes.c_uint64),
    ]
    library.freehand_abi_longest_prefix_match.restype = ctypes.c_uint32

    library.freehand_abi_clean_terminal_output.argtypes = [
        ctypes.c_char_p,
        ctypes.c_size_t,
        ctypes.c_char_p,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_size_t),
        ctypes.POINTER(ctypes.c_size_t),
    ]
    library.freehand_abi_clean_terminal_output.restype = ctypes.c_uint32

    library.freehand_abi_validate_usage_sample.argtypes = [
        ctypes.POINTER(_AbiUsageSample),
        ctypes.c_size_t,
        ctypes.POINTER(_AbiUsageSample),
        ctypes.c_size_t,
    ]
    library.freehand_abi_validate_usage_sample.restype = ctypes.c_uint32

    library.freehand_abi_sanitize_usage_note.argtypes = [
        ctypes.c_char_p,
        ctypes.c_char_p,
        ctypes.c_size_t,
    ]
    library.freehand_abi_sanitize_usage_note.restype = ctypes.c_uint32

    library.freehand_abi_compute_keyword_bloom.argtypes = [
        ctypes.c_char_p,
        ctypes.c_size_t,
    ]
    library.freehand_abi_compute_keyword_bloom.restype = ctypes.c_uint64

    library.freehand_abi_serialize_offline_stack.argtypes = [
        ctypes.POINTER(_AbiOfflineStackEntry),
        ctypes.c_uint32,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_uint8),
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_size_t),
    ]
    library.freehand_abi_serialize_offline_stack.restype = ctypes.c_uint32

    library.freehand_abi_deserialize_offline_stack.argtypes = [
        ctypes.POINTER(ctypes.c_uint8),
        ctypes.c_size_t,
        ctypes.POINTER(_AbiOfflineStackEntry),
        ctypes.c_uint32,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_uint32),
    ]
    library.freehand_abi_deserialize_offline_stack.restype = ctypes.c_uint32

    library.freehand_abi_smart_select_stack.argtypes = [
        ctypes.POINTER(_AbiOfflineStackEntry),
        ctypes.c_uint32,
        ctypes.c_size_t,
        ctypes.c_uint64,
        ctypes.c_uint64,
        ctypes.c_uint32,
        ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint8),
        ctypes.c_uint32,
        ctypes.POINTER(_AbiSmartSelectReport),
        ctypes.c_size_t,
    ]
    library.freehand_abi_smart_select_stack.restype = ctypes.c_uint32

    if hasattr(library, "freehand_abi_compute_payload_crc64"):
        library.freehand_abi_compute_payload_crc64.argtypes = [
            ctypes.POINTER(ctypes.c_uint8),
            ctypes.c_size_t,
        ]
        library.freehand_abi_compute_payload_crc64.restype = ctypes.c_uint64

        library.freehand_abi_serialize_ssd_index.argtypes = [
            ctypes.POINTER(_AbiSsdBlockKey),
            ctypes.c_uint32,
            ctypes.c_uint32,
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_uint8),
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_size_t),
        ]
        library.freehand_abi_serialize_ssd_index.restype = ctypes.c_uint32

        library.freehand_abi_deserialize_ssd_index.argtypes = [
            ctypes.POINTER(ctypes.c_uint8),
            ctypes.c_size_t,
            ctypes.POINTER(_AbiSsdBlockKey),
            ctypes.c_uint32,
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_uint32),
            ctypes.POINTER(ctypes.c_uint32),
        ]
        library.freehand_abi_deserialize_ssd_index.restype = ctypes.c_uint32

        library.freehand_abi_plan_prebuffer_bridge.argtypes = [
            ctypes.POINTER(_AbiSsdBlockKey),
            ctypes.c_uint32,
            ctypes.c_size_t,
            ctypes.c_uint64,
            ctypes.c_uint64,
            ctypes.c_uint32,
            ctypes.c_uint32,
            ctypes.POINTER(ctypes.c_uint8),
            ctypes.c_uint32,
            ctypes.POINTER(_AbiPrebufferPlanReport),
            ctypes.c_size_t,
        ]
        library.freehand_abi_plan_prebuffer_bridge.restype = ctypes.c_uint32

    if hasattr(library, "freehand_abi_vctx_select_spider_bridge"):
        library.freehand_abi_compute_symbol_bloom.argtypes = [ctypes.c_char_p, ctypes.c_size_t]
        library.freehand_abi_compute_symbol_bloom.restype = ctypes.c_uint64

        library.freehand_abi_vctx_wire_spider_web.argtypes = [
            ctypes.POINTER(_AbiVctxPage),
            ctypes.c_uint32,
            ctypes.c_size_t,
            ctypes.c_uint16,
            ctypes.c_uint16,
        ]
        library.freehand_abi_vctx_wire_spider_web.restype = ctypes.c_uint32

        library.freehand_abi_vctx_serialize_index.argtypes = [
            ctypes.POINTER(_AbiVctxPage),
            ctypes.c_uint32,
            ctypes.c_uint32,
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_uint8),
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_size_t),
        ]
        library.freehand_abi_vctx_serialize_index.restype = ctypes.c_uint32

        library.freehand_abi_vctx_deserialize_index.argtypes = [
            ctypes.POINTER(ctypes.c_uint8),
            ctypes.c_size_t,
            ctypes.POINTER(_AbiVctxPage),
            ctypes.c_uint32,
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_uint32),
            ctypes.POINTER(ctypes.c_uint32),
        ]
        library.freehand_abi_vctx_deserialize_index.restype = ctypes.c_uint32

        library.freehand_abi_vctx_select_spider_bridge.argtypes = [
            ctypes.POINTER(_AbiVctxPage),
            ctypes.c_uint32,
            ctypes.c_size_t,
            ctypes.POINTER(_AbiVctxSpiderConfig),
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_uint8),
            ctypes.POINTER(ctypes.c_uint16),
            ctypes.c_uint32,
            ctypes.POINTER(_AbiVctxSpiderReport),
            ctypes.c_size_t,
        ]
        library.freehand_abi_vctx_select_spider_bridge.restype = ctypes.c_uint32

    if hasattr(library, "freehand_abi_vctx_health_status"):
        library.freehand_abi_vctx_health_status.argtypes = [
            ctypes.POINTER(ctypes.c_uint32),
            ctypes.POINTER(ctypes.c_uint32),
            ctypes.POINTER(ctypes.c_uint32),
            ctypes.POINTER(ctypes.c_uint32),
        ]
        library.freehand_abi_vctx_health_status.restype = ctypes.c_uint32

    if hasattr(library, "freehand_abi_check_stream_loop"):
        library.freehand_abi_check_stream_loop.argtypes = [
            ctypes.POINTER(ctypes.c_uint8),
            ctypes.c_size_t,
            ctypes.c_uint64,
            ctypes.c_uint64,
            ctypes.POINTER(_AbiStreamLoopReport),
            ctypes.c_size_t,
        ]
        library.freehand_abi_check_stream_loop.restype = ctypes.c_uint32

    if hasattr(library, "freehand_abi_sanitize_log_message"):
        library.freehand_abi_sanitize_log_message.argtypes = [
            ctypes.c_char_p,
            ctypes.c_size_t,
            ctypes.c_char_p,
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_size_t),
            ctypes.POINTER(ctypes.c_uint32),
        ]
        library.freehand_abi_sanitize_log_message.restype = ctypes.c_uint32

    if hasattr(library, "freehand_abi_evaluate_resource_guard"):
        library.freehand_abi_evaluate_resource_guard.argtypes = [
            ctypes.POINTER(_AbiResourceSample),
            ctypes.c_size_t,
            ctypes.POINTER(_AbiResourceReport),
            ctypes.c_size_t,
        ]
        library.freehand_abi_evaluate_resource_guard.restype = ctypes.c_uint32

    if hasattr(library, "freehand_abi_reset_resource_guard"):
        library.freehand_abi_reset_resource_guard.argtypes = []
        library.freehand_abi_reset_resource_guard.restype = None

    if hasattr(library, "freehand_abi_estimate_tokens"):
        library.freehand_abi_estimate_tokens.argtypes = [
            ctypes.POINTER(ctypes.c_uint8),
            ctypes.c_size_t,
            ctypes.POINTER(_AbiTokenStats),
            ctypes.c_size_t,
        ]
        library.freehand_abi_estimate_tokens.restype = ctypes.c_uint32

    if hasattr(library, "freehand_abi_flash_validate_range"):
        library.freehand_abi_flash_validate_range.argtypes = [
            ctypes.c_uint64,
            ctypes.c_uint32,
            ctypes.c_uint64,
        ]
        library.freehand_abi_flash_validate_range.restype = ctypes.c_uint32

    if hasattr(library, "freehand_abi_flash_plan_waves"):
        library.freehand_abi_flash_plan_waves.argtypes = [
            ctypes.POINTER(_AbiFlashIoRequest),
            ctypes.c_uint32,
            ctypes.c_size_t,
            ctypes.c_uint64,
            ctypes.POINTER(_AbiFlashIoConfig),
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_uint32),
            ctypes.c_uint32,
            ctypes.POINTER(_AbiFlashIoExtent),
            ctypes.c_uint32,
            ctypes.c_size_t,
            ctypes.POINTER(_AbiFlashIoStatus),
            ctypes.c_uint32,
            ctypes.c_size_t,
            ctypes.POINTER(_AbiFlashIoReport),
            ctypes.c_size_t,
        ]
        library.freehand_abi_flash_plan_waves.restype = ctypes.c_uint32

    if hasattr(library, "freehand_abi_flash_health_status"):
        library.freehand_abi_flash_health_status.argtypes = [
            ctypes.POINTER(ctypes.c_uint32),
            ctypes.POINTER(ctypes.c_uint32),
            ctypes.POINTER(ctypes.c_uint32),
            ctypes.POINTER(ctypes.c_uint32),
        ]
        library.freehand_abi_flash_health_status.restype = ctypes.c_uint32

    if hasattr(library, "freehand_abi_trace_drain"):
        library.freehand_abi_trace_drain.argtypes = [
            ctypes.c_uint32,
            ctypes.POINTER(_AbiTraceEvent),
            ctypes.c_uint32,
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_uint32),
            ctypes.POINTER(_AbiTraceSummary),
            ctypes.c_size_t,
        ]
        library.freehand_abi_trace_drain.restype = ctypes.c_uint32

    if hasattr(library, "freehand_abi_trace_snapshot_profiles"):
        library.freehand_abi_trace_snapshot_profiles.argtypes = [
            ctypes.POINTER(_AbiSubsysProfile),
            ctypes.c_uint32,
            ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_uint32),
            ctypes.POINTER(_AbiTraceSummary),
            ctypes.c_size_t,
        ]
        library.freehand_abi_trace_snapshot_profiles.restype = ctypes.c_uint32

    if hasattr(library, "freehand_abi_trace_reset"):
        library.freehand_abi_trace_reset.argtypes = []
        library.freehand_abi_trace_reset.restype = None

    if hasattr(library, "freehand_abi_calibrate_auto_profile"):
        library.freehand_abi_calibrate_auto_profile.argtypes = [
            ctypes.POINTER(_AbiAutoCalibInput),
            ctypes.c_size_t,
            ctypes.POINTER(_AbiAutoCalibReport),
            ctypes.c_size_t,
        ]
        library.freehand_abi_calibrate_auto_profile.restype = ctypes.c_uint32


def _load_native_library() -> tuple[ctypes.CDLL | None, str, int]:
    """Attempt to load freehand_core shared library and verify ABI v1..v9 compatibility."""
    for candidate_path in _candidate_library_paths():
        if not candidate_path.is_file():
            continue
        try:
            loaded_library = ctypes.CDLL(str(candidate_path))
            _configure_signatures(loaded_library)
            abi_ver = int(loaded_library.freehand_abi_version())
            if MINIMUM_ABI_VERSION <= abi_ver <= EXPECTED_ABI_V9_VERSION:
                return loaded_library, str(candidate_path), abi_ver
        except (OSError, AttributeError, ValueError):
            continue
    return None, "", 0


# Loaded C99 shared library handle (None when running in pure-Python container fallback mode).
_NATIVE_LIBRARY, _NATIVE_LIBRARY_PATH, _NATIVE_ABI_VERSION = _load_native_library()


def native_abi_version() -> int:
    """Return the loaded C ABI version (2 for v2 SSD bridge, 1 for v1, 0 for fallback)."""
    return _NATIVE_ABI_VERSION


def is_native_core_loaded() -> bool:
    """Return True when the compiled C99 freehand_core shared library is active."""
    return _NATIVE_LIBRARY is not None


def engine_name() -> str:
    """Return 'c99-native' when freehand_core DLL/SO is bound, else 'python-fallback'."""
    return "c99-native" if _NATIVE_LIBRARY is not None else "python-fallback"


def native_library_path() -> str:
    """Return the loaded native library path, or empty string when using Python fallback."""
    return _NATIVE_LIBRARY_PATH


def clean_terminal_output_native(raw_text: str) -> tuple[str, int] | None:
    """Invoke C99 O(N) ANSI/CR cleaner, returning None if native core is unavailable."""
    if _NATIVE_LIBRARY is None:
        return None
    # UTF-8 encoded raw terminal bytes.
    raw_bytes = raw_text.encode("utf-8", "replace")
    # Output buffer sized safely for raw_bytes plus NUL terminator.
    output_capacity = len(raw_bytes) + 1
    # Mutable C character buffer receiving cleaned output.
    output_buffer = ctypes.create_string_buffer(output_capacity)
    # Output cleaned byte length.
    output_length = ctypes.c_size_t(0)
    # Stripped byte count.
    stripped_bytes = ctypes.c_size_t(0)
    # C99 status code.
    status_code = _NATIVE_LIBRARY.freehand_abi_clean_terminal_output(
        raw_bytes,
        len(raw_bytes),
        output_buffer,
        output_capacity,
        ctypes.byref(output_length),
        ctypes.byref(stripped_bytes),
    )
    if status_code != 0:
        return None
    cleaned_text = output_buffer.raw[: output_length.value].decode("utf-8", "replace")
    return cleaned_text, int(stripped_bytes.value)


def compute_context_budget_native(
    *,
    system_tokens: int,
    messages_tokens: int,
    tool_calls_tokens: int,
    tool_outputs_tokens: int,
    reasoning_tokens: int,
    window_tokens: int,
    reserve_tokens: int,
    effective_cap_percent: int = 100,
) -> dict[str, Any] | None:
    """Invoke C99 context-budget + Context Rot calculator, returning None if unavailable."""
    if _NATIVE_LIBRARY is None:
        return None
    # Populated C ABI input struct.
    abi_input = _AbiContextInput(
        system_tokens=max(0, int(system_tokens)),
        messages_tokens=max(0, int(messages_tokens)),
        tool_calls_tokens=max(0, int(tool_calls_tokens)),
        tool_outputs_tokens=max(0, int(tool_outputs_tokens)),
        reasoning_tokens=max(0, int(reasoning_tokens)),
        window_tokens=max(0, int(window_tokens)),
        reserve_tokens=max(0, int(reserve_tokens)),
        effective_cap_percent=max(0, int(effective_cap_percent)),
        reserved_pad=0,
    )
    # Populated C ABI output report struct.
    abi_report = _AbiContextReport()
    # C99 status code.
    status_code = _NATIVE_LIBRARY.freehand_abi_compute_context_budget(
        ctypes.byref(abi_input),
        ctypes.sizeof(abi_input),
        ctypes.byref(abi_report),
        ctypes.sizeof(abi_report),
    )
    if status_code != 0:
        return None
    # Human-readable Context Rot level name.
    rot_names = {0: "clean", 1: "watch", 2: "high"}
    return {
        "total_used_tokens": int(abi_report.total_used_tokens),
        "usable_window_tokens": int(abi_report.usable_window_tokens),
        "free_headroom_tokens": int(abi_report.free_headroom_tokens),
        "effective_window_tokens": int(abi_report.effective_window_tokens),
        "used_percent": round(int(abi_report.used_percent_tenths) / 10.0, 1),
        "effective_used_percent": round(int(abi_report.effective_used_percent_tenths) / 10.0, 1),
        "noise_ratio_pct": round(int(abi_report.noise_ratio_tenths) / 10.0, 1),
        "rot_risk_level": rot_names.get(int(abi_report.rot_risk_level), "clean"),
        "is_near_limit": bool(abi_report.is_near_limit),
        "is_overflowing": bool(abi_report.is_overflowing),
    }


def compute_cache_economics_native(
    *,
    input_tokens: int,
    cached_tokens: int,
    cache_write_tokens: int,
    remaining_after_prune_tokens: int,
    pruned_tokens: int,
    input_rate_per_tok: float,
    cached_rate_per_tok: float,
    write_rate_per_tok: float,
    elapsed_seconds: int,
    ttl_seconds: int,
    matched_prefix_frames: int,
) -> dict[str, Any] | None:
    """Invoke C99 HOT/COLD cache economics & break-even calculator."""
    if _NATIVE_LIBRARY is None:
        return None
    # C ABI input struct with rates scaled to integer microdollars per 1M tokens.
    abi_input = _AbiCacheInput(
        input_tokens=max(0, int(input_tokens)),
        cached_read_tokens=max(0, int(cached_tokens)),
        cache_write_tokens=max(0, int(cache_write_tokens)),
        remaining_after_prune_tokens=max(0, int(remaining_after_prune_tokens)),
        pruned_tokens=max(0, int(pruned_tokens)),
        input_rate_microdollars_per_million=max(0, round(float(input_rate_per_tok) * 1e12)),
        cached_rate_microdollars_per_million=max(0, round(float(cached_rate_per_tok) * 1e12)),
        write_rate_microdollars_per_million=max(0, round(float(write_rate_per_tok) * 1e12)),
        elapsed_seconds=max(0, int(elapsed_seconds)),
        ttl_seconds=max(0, int(ttl_seconds)),
        matched_prefix_frames=max(0, int(matched_prefix_frames)),
        reserved_pad=0,
    )
    # C ABI output struct.
    abi_report = _AbiCacheReport()
    # C99 status code.
    status_code = _NATIVE_LIBRARY.freehand_abi_compute_cache_economics(
        ctypes.byref(abi_input),
        ctypes.sizeof(abi_input),
        ctypes.byref(abi_report),
        ctypes.sizeof(abi_report),
    )
    if status_code != 0:
        return None
    is_hot = bool(abi_report.is_cache_hot)
    breakeven = int(abi_report.prune_breakeven_turns)
    if not is_hot:
        recommendation = "safe_cold_resume" if pruned_tokens > 0 else "idle"
    elif abi_report.is_prune_economical:
        recommendation = f"profitable_in_{breakeven}_turns"
    else:
        recommendation = "wait_cache_hot"
    return {
        "cache_state": "hot" if is_hot else "cold",
        "ttl_remaining_s": int(abi_report.ttl_remaining_seconds),
        "cache_hit_pct": round(int(abi_report.cache_hit_tenths) / 10.0, 1),
        "cache_saved_usd": round(int(abi_report.saved_microdollars) / 1e6, 6),
        "prune_bust_cost_usd": round(int(abi_report.prune_bust_microdollars) / 1e6, 6),
        "prune_breakeven_turns": breakeven,
        "recommendation": recommendation,
    }


def _split_hex_digest_128(hex_digest: str) -> tuple[int, int]:
    """Split the first 32 hex chars of a SHA-256 digest into (low_u64, high_u64)."""
    normalized = (str(hex_digest or "") + ("0" * 32))[:32]
    low_u64 = int(normalized[:16], 16)
    high_u64 = int(normalized[16:32], 16)
    return low_u64, high_u64


def longest_prefix_match_native(
    previous_hashes: list[str],
    current_hashes: list[str],
    current_tokens: list[int],
) -> tuple[int, int] | None:
    """Invoke C99 flat-stack longest prefix match over 128-bit digest arrays."""
    if _NATIVE_LIBRARY is None:
        return None
    previous_count = len(previous_hashes)
    current_count = len(current_hashes)
    if previous_count == 0 or current_count == 0:
        return 0, 0
    prev_lo_arr = (ctypes.c_uint64 * previous_count)()
    prev_hi_arr = (ctypes.c_uint64 * previous_count)()
    for index, digest in enumerate(previous_hashes):
        prev_lo_arr[index], prev_hi_arr[index] = _split_hex_digest_128(digest)
    curr_lo_arr = (ctypes.c_uint64 * current_count)()
    curr_hi_arr = (ctypes.c_uint64 * current_count)()
    curr_tok_arr = (ctypes.c_uint32 * current_count)()
    for index, digest in enumerate(current_hashes):
        curr_lo_arr[index], curr_hi_arr[index] = _split_hex_digest_128(digest)
        curr_tok_arr[index] = max(0, min(int(current_tokens[index]), 0xFFFFFFFF))
    matched_frames = ctypes.c_uint32(0)
    matched_tokens = ctypes.c_uint64(0)
    status_code = _NATIVE_LIBRARY.freehand_abi_longest_prefix_match(
        prev_lo_arr,
        prev_hi_arr,
        previous_count,
        curr_lo_arr,
        curr_hi_arr,
        curr_tok_arr,
        current_count,
        ctypes.byref(matched_frames),
        ctypes.byref(matched_tokens),
    )
    if status_code != 0:
        return None
    return int(matched_frames.value), int(matched_tokens.value)


def compute_keyword_bloom_native(text: str) -> int | None:
    """Compute a 64-bit keyword Bloom filter signature in C99."""
    if _NATIVE_LIBRARY is None:
        return None
    encoded = text.encode("utf-8", "replace")
    return int(_NATIVE_LIBRARY.freehand_abi_compute_keyword_bloom(encoded, len(encoded)))


def _entries_to_c_array(entries: list[dict[str, Any]]) -> Any:
    """Convert Python offline-stack entry dicts into a ctypes array of _AbiOfflineStackEntry."""
    bounded_entries = entries[:MAXIMUM_OFFLINE_FRAMES]
    array_type = _AbiOfflineStackEntry * max(1, len(bounded_entries))
    c_array = array_type()
    for index, entry in enumerate(bounded_entries):
        lo_val, hi_val = _split_hex_digest_128(str(entry.get("prefix_hash") or ""))
        c_array[index] = _AbiOfflineStackEntry(
            frame_index=max(0, int(entry.get("frame_index", index))),
            token_count=max(0, int(entry.get("token_count", 0))),
            tier=max(0, int(entry.get("tier", 1))),
            is_masked=1 if entry.get("is_masked") else 0,
            prefix_hash_lo=lo_val,
            prefix_hash_hi=hi_val,
            keyword_bloom_u64=int(entry.get("keyword_bloom_u64", 0)) & 0xFFFFFFFFFFFFFFFF,
        )
    return c_array, len(bounded_entries)


def serialize_offline_stack_native(entries: list[dict[str, Any]]) -> bytes | None:
    """Serialize flat-stack entries into checksummed FHCS v1 binary bytes in C99."""
    if _NATIVE_LIBRARY is None:
        return None
    c_array, count = _entries_to_c_array(entries)
    capacity = OFFLINE_HEADER_BYTES + (count * OFFLINE_ENTRY_BYTES)
    out_buffer = (ctypes.c_uint8 * max(1, capacity))()
    bytes_written = ctypes.c_size_t(0)
    status_code = _NATIVE_LIBRARY.freehand_abi_serialize_offline_stack(
        c_array,
        count,
        ctypes.sizeof(_AbiOfflineStackEntry),
        out_buffer,
        capacity,
        ctypes.byref(bytes_written),
    )
    if status_code != 0:
        return None
    return bytes(out_buffer[: bytes_written.value])


def deserialize_offline_stack_native(raw_bytes: bytes) -> list[dict[str, Any]] | None:
    """Deserialize and verify checksummed FHCS v1 binary bytes in C99."""
    if _NATIVE_LIBRARY is None or not raw_bytes:
        return None
    in_buffer = (ctypes.c_uint8 * len(raw_bytes)).from_buffer_copy(raw_bytes)
    out_array = (_AbiOfflineStackEntry * MAXIMUM_OFFLINE_FRAMES)()
    entry_count = ctypes.c_uint32(0)
    status_code = _NATIVE_LIBRARY.freehand_abi_deserialize_offline_stack(
        in_buffer,
        len(raw_bytes),
        out_array,
        MAXIMUM_OFFLINE_FRAMES,
        ctypes.sizeof(_AbiOfflineStackEntry),
        ctypes.byref(entry_count),
    )
    if status_code != 0:
        return None
    result: list[dict[str, Any]] = []
    for index in range(int(entry_count.value)):
        item = out_array[index]
        result.append({
            "frame_index": int(item.frame_index),
            "token_count": int(item.token_count),
            "tier": int(item.tier),
            "is_masked": bool(item.is_masked),
            "prefix_hash": f"{int(item.prefix_hash_lo):016x}{int(item.prefix_hash_hi):016x}",
            "keyword_bloom_u64": int(item.keyword_bloom_u64),
        })
    return result


def smart_select_stack_native(
    entries: list[dict[str, Any]],
    *,
    query_bloom_u64: int,
    token_budget: int,
    keep_recent_frames: int,
    is_cache_hot: bool,
) -> tuple[list[bool], dict[str, int]] | None:
    """Run C99 monotonic Smart Stack Selector returning (keep_mask, report)."""
    if _NATIVE_LIBRARY is None:
        return None
    c_array, count = _entries_to_c_array(entries)
    if count == 0:
        return [], {"selected_count": 0, "offloaded_count": 0, "selected_tokens": 0, "offloaded_tokens": 0}
    keep_mask = (ctypes.c_uint8 * count)()
    abi_report = _AbiSmartSelectReport()
    status_code = _NATIVE_LIBRARY.freehand_abi_smart_select_stack(
        c_array,
        count,
        ctypes.sizeof(_AbiOfflineStackEntry),
        int(query_bloom_u64) & 0xFFFFFFFFFFFFFFFF,
        max(0, int(token_budget)),
        max(0, int(keep_recent_frames)),
        1 if is_cache_hot else 0,
        keep_mask,
        count,
        ctypes.byref(abi_report),
        ctypes.sizeof(abi_report),
    )
    if status_code != 0:
        return None
    return [bool(keep_mask[i]) for i in range(count)], {
        "selected_count": int(abi_report.selected_count),
        "offloaded_count": int(abi_report.offloaded_count),
        "selected_tokens": int(abi_report.selected_tokens),
        "offloaded_tokens": int(abi_report.offloaded_tokens),
    }


def validate_usage_sample_native(
    *,
    input_tokens: int,
    output_tokens: int,
    cost_microdollars: int,
    window_used_tenths: int,
    window_minutes: int,
) -> dict[str, int] | None:
    """Validate and clamp a usage sample through the C99 protective barrier."""
    if _NATIVE_LIBRARY is None:
        return None
    raw_sample = _AbiUsageSample(
        input_tokens=max(0, int(input_tokens)),
        output_tokens=max(0, int(output_tokens)),
        cost_microdollars=max(0, int(cost_microdollars)),
        window_used_tenths=max(0, int(window_used_tenths)),
        window_minutes=max(0, int(window_minutes)),
    )
    clean_sample = _AbiUsageSample()
    status_code = _NATIVE_LIBRARY.freehand_abi_validate_usage_sample(
        ctypes.byref(raw_sample),
        ctypes.sizeof(raw_sample),
        ctypes.byref(clean_sample),
        ctypes.sizeof(clean_sample),
    )
    if status_code != 0:
        return None
    return {
        "input_tokens": int(clean_sample.input_tokens),
        "output_tokens": int(clean_sample.output_tokens),
        "cost_microdollars": int(clean_sample.cost_microdollars),
        "window_used_tenths": int(clean_sample.window_used_tenths),
        "window_minutes": int(clean_sample.window_minutes),
    }


def sanitize_usage_note_native(raw_note: str, max_bytes: int = 300) -> str | None:
    """Redact credentials and strip control bytes from usage notes in C99."""
    if _NATIVE_LIBRARY is None:
        return None
    encoded = raw_note.encode("utf-8", "replace")
    capacity = max(32, int(max_bytes) + 1)
    out_buffer = ctypes.create_string_buffer(capacity)
    status_code = _NATIVE_LIBRARY.freehand_abi_sanitize_usage_note(encoded, out_buffer, capacity)
    if status_code != 0:
        return None
    return out_buffer.value.decode("utf-8", "replace")


def compute_payload_crc64_native(payload_bytes: bytes) -> int | None:
    """Compute FNV-64 integrity checksum for an SSD block payload in C99 (ABI v2)."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 2:
        return None
    length = len(payload_bytes)
    if length == 0:
        dummy = (ctypes.c_uint8 * 1)()
        return int(_NATIVE_LIBRARY.freehand_abi_compute_payload_crc64(dummy, 0))
    buf = (ctypes.c_uint8 * length).from_buffer_copy(payload_bytes)
    return int(_NATIVE_LIBRARY.freehand_abi_compute_payload_crc64(buf, length))


def _ssd_entries_to_c_array(entries: list[dict[str, Any]]) -> Any:
    """Convert Python SSD key dicts into a ctypes array of _AbiSsdBlockKey."""
    bounded = entries[:MAXIMUM_OFFLINE_FRAMES]
    c_array = (_AbiSsdBlockKey * max(1, len(bounded)))()
    for index, entry in enumerate(bounded):
        content_lo, content_hi = _split_hex_digest_128(str(entry.get("content_hash") or ""))
        prefix_lo, prefix_hi = _split_hex_digest_128(str(entry.get("prefix_hash") or ""))
        c_array[index] = _AbiSsdBlockKey(
            block_id=max(1, int(entry.get("block_id", index + 1))),
            token_count=max(0, int(entry.get("token_count", 0))),
            tier=max(0, int(entry.get("tier", 1))),
            flags=max(0, int(entry.get("flags", 0))),
            content_hash_lo=content_lo,
            content_hash_hi=content_hi,
            prefix_hash_lo=prefix_lo,
            prefix_hash_hi=prefix_hi,
            keyword_bloom_u64=int(entry.get("keyword_bloom_u64", 0)) & 0xFFFFFFFFFFFFFFFF,
            payload_offset_u64=max(0, int(entry.get("payload_offset_u64", 0))),
            payload_bytes_u32=max(0, int(entry.get("payload_bytes_u32", 0))),
            sync_generation_u32=max(0, int(entry.get("sync_generation_u32", 0))),
            payload_crc64=int(entry.get("payload_crc64", 0)) & 0xFFFFFFFFFFFFFFFF,
        )
    return c_array, len(bounded)


def serialize_ssd_index_native(entries: list[dict[str, Any]], sync_generation: int = 1) -> bytes | None:
    """Serialize Key-Value SSD Block Index into checksummed FHBI v1 bytes in C99."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 2:
        return None
    c_array, count = _ssd_entries_to_c_array(entries)
    capacity = SSD_INDEX_HEADER_BYTES + (count * SSD_INDEX_RECORD_BYTES)
    out_buffer = (ctypes.c_uint8 * max(1, capacity))()
    bytes_written = ctypes.c_size_t(0)
    status_code = _NATIVE_LIBRARY.freehand_abi_serialize_ssd_index(
        c_array,
        count,
        max(0, int(sync_generation)),
        ctypes.sizeof(_AbiSsdBlockKey),
        out_buffer,
        capacity,
        ctypes.byref(bytes_written),
    )
    if status_code != 0:
        return None
    return bytes(out_buffer[: bytes_written.value])


def deserialize_ssd_index_native(raw_bytes: bytes) -> tuple[list[dict[str, Any]], int] | None:
    """Deserialize and verify checksummed FHBI v1 Key-Value SSD Index bytes in C99."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 2 or not raw_bytes:
        return None
    in_buffer = (ctypes.c_uint8 * len(raw_bytes)).from_buffer_copy(raw_bytes)
    out_array = (_AbiSsdBlockKey * MAXIMUM_OFFLINE_FRAMES)()
    entry_count = ctypes.c_uint32(0)
    sync_generation = ctypes.c_uint32(0)
    status_code = _NATIVE_LIBRARY.freehand_abi_deserialize_ssd_index(
        in_buffer,
        len(raw_bytes),
        out_array,
        MAXIMUM_OFFLINE_FRAMES,
        ctypes.sizeof(_AbiSsdBlockKey),
        ctypes.byref(entry_count),
        ctypes.byref(sync_generation),
    )
    if status_code != 0:
        return None
    result: list[dict[str, Any]] = []
    for index in range(int(entry_count.value)):
        item = out_array[index]
        result.append({
            "block_id": int(item.block_id),
            "token_count": int(item.token_count),
            "tier": int(item.tier),
            "flags": int(item.flags),
            "content_hash": f"{int(item.content_hash_lo):016x}{int(item.content_hash_hi):016x}",
            "prefix_hash": f"{int(item.prefix_hash_lo):016x}{int(item.prefix_hash_hi):016x}",
            "keyword_bloom_u64": int(item.keyword_bloom_u64),
            "payload_offset_u64": int(item.payload_offset_u64),
            "payload_bytes_u32": int(item.payload_bytes_u32),
            "sync_generation_u32": int(item.sync_generation_u32),
            "payload_crc64": int(item.payload_crc64),
        })
    return result, int(sync_generation.value)


def plan_prebuffer_bridge_native(
    entries: list[dict[str, Any]],
    *,
    query_bloom_u64: int,
    prebuffer_token_budget: int,
    keep_recent_blocks: int,
    is_cache_hot: bool,
) -> tuple[list[bool], dict[str, Any]] | None:
    """Invoke C99 monotonic SSD-to-GPU Pre-Buffer Staging Planner (ABI v2)."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 2:
        return None
    c_array, count = _ssd_entries_to_c_array(entries)
    if count == 0:
        return [], {
            "staged_count": 0, "archived_count": 0,
            "staged_tokens": 0, "archived_tokens": 0, "saved_percent": 0.0,
        }
    stage_mask = (ctypes.c_uint8 * count)()
    abi_report = _AbiPrebufferPlanReport()
    status_code = _NATIVE_LIBRARY.freehand_abi_plan_prebuffer_bridge(
        c_array,
        count,
        ctypes.sizeof(_AbiSsdBlockKey),
        int(query_bloom_u64) & 0xFFFFFFFFFFFFFFFF,
        max(0, int(prebuffer_token_budget)),
        max(0, int(keep_recent_blocks)),
        1 if is_cache_hot else 0,
        stage_mask,
        count,
        ctypes.byref(abi_report),
        ctypes.sizeof(abi_report),
    )
    if status_code != 0:
        return None
    return [bool(stage_mask[i]) for i in range(count)], {
        "staged_count": int(abi_report.staged_count),
        "archived_count": int(abi_report.archived_count),
        "staged_tokens": int(abi_report.staged_tokens),
        "archived_tokens": int(abi_report.archived_tokens),
        "saved_percent": round(int(abi_report.saved_percent_tenths) / 10.0, 1),
    }


def compute_symbol_bloom_native(text_value: str) -> int | None:
    """Compute 64-bit code-symbol & file-path Bloom filter in C99 (ABI v3)."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 3:
        return None
    raw_bytes = text_value.encode("utf-8", "replace")
    return int(_NATIVE_LIBRARY.freehand_abi_compute_symbol_bloom(raw_bytes, len(raw_bytes)))


def _vctx_pages_to_c_array(pages: list[dict[str, Any]]) -> tuple[Any, int]:
    bounded = pages[:MAXIMUM_VCTX_PAGES]
    c_array = (_AbiVctxPage * max(1, len(bounded)))()
    for idx, page in enumerate(bounded):
        c_lo, c_hi = _split_hex_digest_128(str(page.get("content_hash", "")))
        targets_in = list(page.get("spider_target_id") or [0, 0, 0, 0])[:4]
        weights_in = list(page.get("spider_weight_q15") or [0, 0, 0, 0])[:4]
        while len(targets_in) < 4:
            targets_in.append(0)
        while len(weights_in) < 4:
            weights_in.append(0)
        c_array[idx] = _AbiVctxPage(
            page_id=max(1, int(page.get("page_id", idx + 1))),
            token_count=max(0, int(page.get("token_count", 0))),
            tier=max(0, min(2, int(page.get("tier", 1)))),
            flags=max(0, int(page.get("flags", 0))),
            content_hash_lo=c_lo,
            content_hash_hi=c_hi,
            keyword_bloom_u64=int(page.get("keyword_bloom_u64", 0)) & 0xFFFFFFFFFFFFFFFF,
            symbol_bloom_u64=int(page.get("symbol_bloom_u64", 0)) & 0xFFFFFFFFFFFFFFFF,
            payload_offset_u64=max(0, int(page.get("payload_offset_u64", 0))),
            payload_bytes_u32=max(0, int(page.get("payload_bytes_u32", 0))),
            last_access_turn=max(0, int(page.get("last_access_turn", 0))),
            payload_crc64=int(page.get("payload_crc64", 0)) & 0xFFFFFFFFFFFFFFFF,
            spider_target_id=(ctypes.c_uint32 * 4)(*(max(0, int(v)) for v in targets_in)),
            spider_weight_q15=(ctypes.c_uint16 * 4)(*(max(0, min(32768, int(v))) for v in weights_in)),
            base_importance_q15=max(0, min(32768, int(page.get("base_importance_q15", 8192)))),
            reserved_pad_0=0,
            sync_generation_u32=max(0, int(page.get("sync_generation_u32", 0))),
        )
    return c_array, len(bounded)


def _vctx_c_page_to_dict(item: _AbiVctxPage) -> dict[str, Any]:
    return {
        "page_id": int(item.page_id),
        "token_count": int(item.token_count),
        "tier": int(item.tier),
        "flags": int(item.flags),
        "content_hash": f"{int(item.content_hash_lo):016x}{int(item.content_hash_hi):016x}",
        "keyword_bloom_u64": int(item.keyword_bloom_u64),
        "symbol_bloom_u64": int(item.symbol_bloom_u64),
        "payload_offset_u64": int(item.payload_offset_u64),
        "payload_bytes_u32": int(item.payload_bytes_u32),
        "last_access_turn": int(item.last_access_turn),
        "payload_crc64": int(item.payload_crc64),
        "spider_target_id": [int(item.spider_target_id[k]) for k in range(4)],
        "spider_weight_q15": [int(item.spider_weight_q15[k]) for k in range(4)],
        "base_importance_q15": int(item.base_importance_q15),
        "sync_generation_u32": int(item.sync_generation_u32),
    }


def vctx_wire_spider_web_native(
    pages: list[dict[str, Any]],
    *,
    temperature_q15: int = 16384,
    symbol_weight_q15: int = 21299,
) -> list[dict[str, Any]] | None:
    """Deterministically wire Top-4 outgoing Spider Web links across up to 4,096 pages in C99."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 3:
        return None
    c_array, count = _vctx_pages_to_c_array(pages)
    if count == 0:
        return []
    status_code = _NATIVE_LIBRARY.freehand_abi_vctx_wire_spider_web(
        c_array,
        count,
        ctypes.sizeof(_AbiVctxPage),
        max(0, min(32768, int(temperature_q15))),
        max(0, min(32768, int(symbol_weight_q15))),
    )
    if status_code != 0:
        return None
    return [_vctx_c_page_to_dict(c_array[i]) for i in range(count)]


def vctx_serialize_index_native(pages: list[dict[str, Any]], sync_epoch: int = 1) -> bytes | None:
    """Serialize up to 4,096 Virtual Context pages into dual-CRC64 FHVC v1 bytes in C99."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 3:
        return None
    c_array, count = _vctx_pages_to_c_array(pages)
    capacity = VCTX_INDEX_HEADER_BYTES + (count * VCTX_INDEX_RECORD_BYTES)
    out_buffer = (ctypes.c_uint8 * max(1, capacity))()
    bytes_written = ctypes.c_size_t(0)
    status_code = _NATIVE_LIBRARY.freehand_abi_vctx_serialize_index(
        c_array,
        count,
        max(0, int(sync_epoch)),
        ctypes.sizeof(_AbiVctxPage),
        out_buffer,
        capacity,
        ctypes.byref(bytes_written),
    )
    if status_code != 0:
        return None
    return bytes(out_buffer[: bytes_written.value])


def vctx_deserialize_index_native(raw_bytes: bytes) -> tuple[list[dict[str, Any]], int] | None:
    """Deserialize and dual-CRC64 verify FHVC v1 bytes into Virtual Context page dicts in C99."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 3 or not raw_bytes:
        return None
    in_buffer = (ctypes.c_uint8 * len(raw_bytes)).from_buffer_copy(raw_bytes)
    out_array = (_AbiVctxPage * MAXIMUM_VCTX_PAGES)()
    page_count = ctypes.c_uint32(0)
    sync_epoch = ctypes.c_uint32(0)
    status_code = _NATIVE_LIBRARY.freehand_abi_vctx_deserialize_index(
        in_buffer,
        len(raw_bytes),
        out_array,
        MAXIMUM_VCTX_PAGES,
        ctypes.sizeof(_AbiVctxPage),
        ctypes.byref(page_count),
        ctypes.byref(sync_epoch),
    )
    if status_code != 0:
        return None
    return [_vctx_c_page_to_dict(out_array[i]) for i in range(int(page_count.value))], int(sync_epoch.value)


def vctx_select_spider_bridge_native(
    pages: list[dict[str, Any]],
    *,
    l1_budget_tokens: int,
    keep_recent_turns: int,
    max_hops: int,
    min_reliability_q15: int,
    hop_decay_q15: int,
    temperature_q15: int,
    symbol_weight_q15: int,
    query_keyword_bloom_u64: int,
    query_symbol_bloom_u64: int,
) -> tuple[list[bool], list[int], dict[str, Any]] | None:
    """Run C99 Maximum-Reliability Path Spider Bridge across up to 4,096 virtual pages (ABI v3)."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 3:
        return None
    c_array, count = _vctx_pages_to_c_array(pages)
    if count == 0:
        return [], [], {
            "total_pages": 0, "staged_pages": 0, "paged_out_pages": 0,
            "pruned_weak_edges": 0, "spider_hops_executed": 0,
            "saved_percent": 0.0, "max_branch_reliability_q15": 0,
            "virtual_total_tokens": 0, "staged_tokens": 0, "paged_out_tokens": 0,
        }
    cfg = _AbiVctxSpiderConfig(
        struct_size=ctypes.sizeof(_AbiVctxSpiderConfig),
        l1_budget_tokens=max(0, int(l1_budget_tokens)),
        keep_recent_turns=max(0, int(keep_recent_turns)),
        max_hops=max(0, min(3, int(max_hops))),
        min_reliability_q15=max(0, min(32768, int(min_reliability_q15))),
        hop_decay_q15=max(0, min(32768, int(hop_decay_q15))),
        temperature_q15=max(0, min(32768, int(temperature_q15))),
        symbol_weight_q15=max(0, min(32768, int(symbol_weight_q15))),
        query_keyword_bloom_u64=int(query_keyword_bloom_u64) & 0xFFFFFFFFFFFFFFFF,
        query_symbol_bloom_u64=int(query_symbol_bloom_u64) & 0xFFFFFFFFFFFFFFFF,
    )
    stage_mask = (ctypes.c_uint8 * count)()
    rel_out = (ctypes.c_uint16 * count)()
    rep = _AbiVctxSpiderReport(struct_size=ctypes.sizeof(_AbiVctxSpiderReport))
    status_code = _NATIVE_LIBRARY.freehand_abi_vctx_select_spider_bridge(
        c_array,
        count,
        ctypes.sizeof(_AbiVctxPage),
        ctypes.byref(cfg),
        ctypes.sizeof(cfg),
        stage_mask,
        rel_out,
        count,
        ctypes.byref(rep),
        ctypes.sizeof(rep),
    )
    if status_code != 0:
        return None
    return [bool(stage_mask[i]) for i in range(count)], [int(rel_out[i]) for i in range(count)], {
        "total_pages": int(rep.total_pages),
        "staged_pages": int(rep.staged_pages),
        "paged_out_pages": int(rep.paged_out_pages),
        "pruned_weak_edges": int(rep.pruned_weak_edges),
        "spider_hops_executed": int(rep.spider_hops_executed),
        "saved_percent": round(int(rep.saved_percent_tenths) / 10.0, 1),
        "max_branch_reliability_q15": int(rep.max_branch_reliability_q15),
        "virtual_total_tokens": int(rep.virtual_total_tokens),
        "staged_tokens": int(rep.staged_tokens),
        "paged_out_tokens": int(rep.paged_out_tokens),
    }


def vctx_health_status_native() -> dict[str, Any]:
    """Query live C99 ABI v3 Virtual Context capacity and BSS canary health status."""
    if _NATIVE_LIBRARY is None or not hasattr(_NATIVE_LIBRARY, "freehand_abi_vctx_health_status"):
        return {
            "engine": engine_name(),
            "abi_version": _NATIVE_ABI_VERSION,
            "max_pages": MAXIMUM_VCTX_PAGES,
            "record_bytes": VCTX_INDEX_RECORD_BYTES,
            "bss_canaries_ok": True,
            "max_hops": 3,
        }
    max_pages = ctypes.c_uint32(0)
    record_bytes = ctypes.c_uint32(0)
    canaries_ok = ctypes.c_uint32(0)
    max_hops = ctypes.c_uint32(0)
    status = _NATIVE_LIBRARY.freehand_abi_vctx_health_status(
        ctypes.byref(max_pages),
        ctypes.byref(record_bytes),
        ctypes.byref(canaries_ok),
        ctypes.byref(max_hops),
    )
    if status != 0:
        return {
            "engine": engine_name(),
            "abi_version": _NATIVE_ABI_VERSION,
            "max_pages": MAXIMUM_VCTX_PAGES,
            "record_bytes": VCTX_INDEX_RECORD_BYTES,
            "bss_canaries_ok": False,
            "max_hops": 3,
        }
    return {
        "engine": engine_name(),
        "abi_version": _NATIVE_ABI_VERSION,
        "max_pages": int(max_pages.value),
        "record_bytes": int(record_bytes.value),
        "bss_canaries_ok": bool(canaries_ok.value),
        "max_hops": int(max_hops.value),
    }


def check_stream_loop_native(
    tail_bytes: bytes,
    total_streamed_bytes: int,
    max_bytes_limit: int = 0,
) -> dict[str, Any] | None:
    """Invoke C99 ABI v4 canary-fenced degenerate repetition-loop & runaway-byte classifier."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 4:
        return None
    window = tail_bytes[-4096:] if tail_bytes else b""
    length = len(window)
    in_buf = (ctypes.c_uint8 * max(1, length))()
    if length > 0:
        ctypes.memmove(in_buf, window, length)
    report = _AbiStreamLoopReport(struct_size=ctypes.sizeof(_AbiStreamLoopReport))
    status = _NATIVE_LIBRARY.freehand_abi_check_stream_loop(
        in_buf,
        length,
        max(0, int(total_streamed_bytes)),
        max(0, int(max_bytes_limit)),
        ctypes.byref(report),
        ctypes.sizeof(report),
    )
    if status != 0:
        return None
    verdict_names = {0: "ok", 1: "warn_repeat", 2: "abort_loop", 3: "abort_runaway"}
    return {
        "verdict_code": int(report.verdict),
        "verdict": verdict_names.get(int(report.verdict), "ok"),
        "detected_period_bytes": int(report.detected_period_bytes),
        "consecutive_repeats": int(report.consecutive_repeats),
        "bss_canaries_ok": bool(report.bss_canaries_ok),
        "usage_percent": round(int(report.usage_percent_tenths) / 10.0, 1),
        "total_streamed_bytes": int(report.total_streamed_bytes),
        "engine": "c99-native",
    }


def sanitize_log_message_native(raw_text: str, max_bytes: int = 2048) -> tuple[str, int] | None:
    """Invoke C99 ABI v4 CWE-117 log sanitizer and credential redactor."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 4:
        return None
    encoded = raw_text.encode("utf-8", "replace")
    capacity = max(32, min(int(max_bytes) + 1, 16384))
    out_buf = ctypes.create_string_buffer(capacity)
    clean_len = ctypes.c_size_t(0)
    redactions = ctypes.c_uint32(0)
    status = _NATIVE_LIBRARY.freehand_abi_sanitize_log_message(
        encoded,
        len(encoded),
        out_buf,
        capacity,
        ctypes.byref(clean_len),
        ctypes.byref(redactions),
    )
    if status != 0:
        return None
    return out_buf.raw[: clean_len.value].decode("utf-8", "replace"), int(redactions.value)


def evaluate_resource_guard_native(
    *,
    ram_used_bytes: int,
    ram_total_bytes: int,
    vram_used_bytes: int = 0,
    vram_total_bytes: int = 0,
    commit_used_bytes: int = 0,
    commit_total_bytes: int = 0,
    cpu_percent: float = 0.0,
    ram_warn_pct: float = 0.0,
    ram_critical_pct: float = 0.0,
    vram_warn_pct: float = 0.0,
    vram_critical_pct: float = 0.0,
    debounce_ticks: int = 0,
) -> dict[str, Any] | None:
    """Invoke C99 ABI v6 hardware-adaptive resource guard (0 = Auto calibration per host)."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 6:
        return None
    sample = _AbiResourceSample(
        struct_size=ctypes.sizeof(_AbiResourceSample),
        ram_warn_tenths=max(0, int(round(float(ram_warn_pct or 0.0) * 10.0))),
        ram_critical_tenths=max(0, int(round(float(ram_critical_pct or 0.0) * 10.0))),
        vram_warn_tenths=max(0, int(round(float(vram_warn_pct or 0.0) * 10.0))),
        vram_critical_tenths=max(0, int(round(float(vram_critical_pct or 0.0) * 10.0))),
        debounce_ticks=max(0, int(debounce_ticks or 0)),
        cpu_percent_tenths=max(0, min(1000, int(round(float(cpu_percent) * 10.0)))),
        reserved_pad=0,
        ram_used_bytes=max(0, int(ram_used_bytes)),
        ram_total_bytes=max(0, int(ram_total_bytes)),
        vram_used_bytes=max(0, int(vram_used_bytes)),
        vram_total_bytes=max(0, int(vram_total_bytes)),
        commit_used_bytes=max(0, int(commit_used_bytes)),
        commit_total_bytes=max(0, int(commit_total_bytes)),
    )
    report = _AbiResourceReport(struct_size=ctypes.sizeof(_AbiResourceReport))
    status = _NATIVE_LIBRARY.freehand_abi_evaluate_resource_guard(
        ctypes.byref(sample),
        ctypes.sizeof(sample),
        ctypes.byref(report),
        ctypes.sizeof(report),
    )
    if status != 0 and int(report.bss_canaries_ok) != 0:
        return None
    verdict_names = {0: "ok", 1: "warn", 2: "critical_stop"}
    return {
        "verdict_code": int(report.verdict),
        "verdict": verdict_names.get(int(report.verdict), "critical_stop"),
        "trigger_flags": int(report.trigger_flags),
        "ram_pct": round(int(report.ram_used_tenths) / 10.0, 1),
        "vram_pct": round(int(report.vram_used_tenths) / 10.0, 1),
        "commit_pct": round(int(report.commit_used_tenths) / 10.0, 1),
        "peak_pct": round(int(report.peak_pressure_tenths) / 10.0, 1),
        "bss_canaries_ok": bool(report.bss_canaries_ok),
        "consecutive_critical_ticks": int(report.consecutive_critical_ticks),
        "eff_ram_warn_pct": round(int(report.eff_ram_warn_tenths) / 10.0, 1),
        "eff_ram_critical_pct": round(int(report.eff_ram_crit_tenths) / 10.0, 1),
        "eff_vram_warn_pct": round(int(report.eff_vram_warn_tenths) / 10.0, 1),
        "eff_vram_critical_pct": round(int(report.eff_vram_crit_tenths) / 10.0, 1),
        "eff_debounce_ticks": int(report.eff_debounce_ticks),
        "hardware_tier_id": int(report.hardware_tier_id),
        "raw_critical_active": bool(report.raw_critical_active),
        "total_samples": int(report.total_samples),
        "total_warnings": int(report.total_warnings),
        "engine": "c99-native",
    }


def reset_resource_guard_native() -> None:
    """Reset C99 ABI v6 resource-guard BSS counters and re-stamp dual canaries."""
    if _NATIVE_LIBRARY is not None and _NATIVE_ABI_VERSION >= 5:
        _NATIVE_LIBRARY.freehand_abi_reset_resource_guard()


def estimate_tokens_native(text: str) -> dict[str, Any] | None:
    """Invoke C99 ABI v6 single-pass BPE-aware UTF-8/code token estimator."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 6:
        return None
    raw = text.encode("utf-8", "replace") if text else b""
    length = len(raw)
    buf = (ctypes.c_uint8 * max(1, length))()
    if length > 0:
        ctypes.memmove(buf, raw, length)
    stats = _AbiTokenStats(struct_size=ctypes.sizeof(_AbiTokenStats))
    status = _NATIVE_LIBRARY.freehand_abi_estimate_tokens(
        buf, length, ctypes.byref(stats), ctypes.sizeof(stats)
    )
    if status != 0:
        return None
    return {
        "estimated_tokens": int(stats.estimated_tokens),
        "ascii_word_tokens": int(stats.ascii_word_tokens),
        "code_symbol_tokens": int(stats.code_symbol_tokens),
        "cjk_multibyte_tokens": int(stats.cjk_multibyte_tokens),
        "base64_skipped_bytes": int(stats.base64_skipped_bytes),
        "bss_canaries_ok": bool(stats.bss_canaries_ok),
        "engine": "c99-native",
    }


def estimate_tokens_py(text: str) -> dict[str, Any]:
    """Pure-Python single-pass token estimator matching C99 freehand_estimate_tokens()."""
    if not text:
        return {
            "estimated_tokens": 0, "ascii_word_tokens": 0, "code_symbol_tokens": 0,
            "cjk_multibyte_tokens": 0, "base64_skipped_bytes": 0,
            "bss_canaries_ok": True, "engine": "python-fallback",
        }
    raw = text.encode("utf-8", "replace")
    n = len(raw)
    idx = word_run = punct_run = word_tok = sym_tok = mb_half = img_tok = skipped_b64 = 0
    marker = b"base64,"
    while idx < n:
        ch = raw[idx]
        if ch == 98 and raw[idx:idx + 7] == marker:
            cur = idx + 7
            while cur < n and (
                (97 <= raw[cur] <= 122) or (65 <= raw[cur] <= 90) or (48 <= raw[cur] <= 57)
                or raw[cur] in (95, 43, 47, 61)
            ):
                cur += 1
            if (cur - (idx + 7)) >= 128:
                if word_run:
                    word_tok += (word_run + 3) // 4
                    word_run = 0
                if punct_run:
                    sym_tok += (punct_run * 2 + 2) // 3
                    punct_run = 0
                skipped_b64 += cur - idx
                img_tok += 85
                idx = cur
                continue
        if (97 <= ch <= 122) or (65 <= ch <= 90) or (48 <= ch <= 57) or ch == 95:
            if punct_run:
                sym_tok += (punct_run * 2 + 2) // 3
                punct_run = 0
            word_run += 1
        elif 0x21 <= ch <= 0x7E:
            if word_run:
                word_tok += (word_run + 3) // 4
                word_run = 0
            punct_run += 1
        elif ch >= 0xC0:
            if word_run:
                word_tok += (word_run + 3) // 4
                word_run = 0
            if punct_run:
                sym_tok += (punct_run * 2 + 2) // 3
                punct_run = 0
            mb_half += 3 if ch >= 0xE0 else 2
        elif ch <= 0x20:
            if word_run:
                word_tok += (word_run + 3) // 4
                word_run = 0
            if punct_run:
                sym_tok += (punct_run * 2 + 2) // 3
                punct_run = 0
        idx += 1
    if word_run:
        word_tok += (word_run + 3) // 4
    if punct_run:
        sym_tok += (punct_run * 2 + 2) // 3
    cjk_tok = (mb_half + 1) // 2
    est = word_tok + sym_tok + cjk_tok + img_tok
    if n > 0 and est == 0:
        est = 1
    return {
        "estimated_tokens": est,
        "ascii_word_tokens": word_tok,
        "code_symbol_tokens": sym_tok,
        "cjk_multibyte_tokens": cjk_tok,
        "base64_skipped_bytes": skipped_b64,
        "bss_canaries_ok": True,
        "engine": "python-fallback",
    }


def estimate_tokens(text: str) -> int:
    """Fast single-pass BPE-aware token count via C99 ABI v6 when loaded, else Python fallback."""
    if not text:
        return 0
    res = estimate_tokens_native(text)
    if res is not None:
        return int(res["estimated_tokens"])
    return int(estimate_tokens_py(text)["estimated_tokens"])


def flash_validate_range_native(
    file_offset_u64: int,
    payload_bytes_u32: int,
    file_size_u64: int,
) -> bool | None:
    """Invoke C99 ABI v7 overflow-checked L3 extent bounds validation."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 7:
        return None
    if file_offset_u64 < 0 or payload_bytes_u32 < 0 or file_size_u64 < 0:
        return False
    if file_offset_u64 > 0xFFFFFFFFFFFFFFFF or payload_bytes_u32 > 0xFFFFFFFF or file_size_u64 > 0xFFFFFFFFFFFFFFFF:
        return False
    res = int(_NATIVE_LIBRARY.freehand_abi_flash_validate_range(
        int(file_offset_u64), int(payload_bytes_u32), int(file_size_u64)
    ))
    return res == 1


def flash_plan_waves_native(
    requests: list[dict[str, Any]],
    *,
    file_size_u64: int,
    operation: int = 0,
    read_policy: int = 0,
    wave_depth: int = 64,
    wrr_enabled: bool = True,
    wrr_high_credits: int = 16,
    wrr_low_credits: int = 4,
    coalesce_gap_bytes: int = 4096,
    max_extent_bytes: int = 1048576,
) -> tuple[list[int], list[dict[str, Any]], list[dict[str, Any]], dict[str, Any]] | None:
    """Invoke C99 ABI v7 WRR QoS + 4 KiB extent coalescing wave planner."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 7:
        return None
    count = len(requests)
    if count > MAXIMUM_VCTX_PAGES:
        return None
    cfg = _AbiFlashIoConfig(
        struct_size=ctypes.sizeof(_AbiFlashIoConfig),
        operation=max(0, int(operation)),
        read_policy=max(0, int(read_policy)),
        wave_depth=max(1, int(wave_depth)),
        wrr_enabled=1 if wrr_enabled else 0,
        wrr_high_credits=max(1, int(wrr_high_credits)),
        wrr_low_credits=max(1, int(wrr_low_credits)),
        coalesce_gap_bytes=max(0, int(coalesce_gap_bytes)),
        max_extent_bytes=max(1, int(max_extent_bytes)),
        reserved_pad=0,
    )
    rep = _AbiFlashIoReport(struct_size=ctypes.sizeof(_AbiFlashIoReport))
    if count == 0:
        status = _NATIVE_LIBRARY.freehand_abi_flash_plan_waves(
            None, 0, ctypes.sizeof(_AbiFlashIoRequest), max(0, int(file_size_u64)),
            ctypes.byref(cfg), ctypes.sizeof(cfg),
            None, 0, None, 0, ctypes.sizeof(_AbiFlashIoExtent),
            None, 0, ctypes.sizeof(_AbiFlashIoStatus),
            ctypes.byref(rep), ctypes.sizeof(rep),
        )
        if status != 0:
            return None
        return [], [], [], {
            "total_requests": 0, "valid_requests": 0, "rejected_requests": 0,
            "wave_count": 0, "extent_count": 0, "high_priority_count": 0,
            "low_priority_count": 0, "coalesced_requests": 0,
            "bss_canaries_ok": bool(rep.bss_canaries_ok),
            "total_payload_bytes": 0, "total_extent_bytes": 0,
            "qos_feature_word": int(rep.qos_feature_word),
            "engine": "c99-native", "abi_version": _NATIVE_ABI_VERSION,
        }

    req_arr = (_AbiFlashIoRequest * count)()
    for idx, item in enumerate(requests):
        off = int(item.get("file_offset_u64", 0))
        plen = int(item.get("payload_bytes_u32", 0))
        req_arr[idx].request_id = int(item.get("request_id", idx + 1)) & 0xFFFFFFFF
        req_arr[idx].priority_class = int(item.get("priority_class", 3)) & 0xFFFFFFFF
        req_arr[idx].flags = int(item.get("flags", 0)) & 0xFFFFFFFF
        req_arr[idx].reserved_pad = 0
        # Preserve negative inputs as UINT64_MAX / 0 so C99 range validator cleanly rejects them.
        req_arr[idx].file_offset_u64 = 0xFFFFFFFFFFFFFFFF if off < 0 else (off & 0xFFFFFFFFFFFFFFFF)
        req_arr[idx].payload_bytes_u32 = 0 if plen <= 0 else (plen & 0xFFFFFFFF)
        req_arr[idx].wave_hint_u32 = int(item.get("wave_hint_u32", 0)) & 0xFFFFFFFF
        req_arr[idx].expected_crc64 = int(item.get("expected_crc64", 0)) & 0xFFFFFFFFFFFFFFFF

    ord_arr = (ctypes.c_uint32 * count)()
    ext_arr = (_AbiFlashIoExtent * count)()
    st_arr = (_AbiFlashIoStatus * count)()
    status = _NATIVE_LIBRARY.freehand_abi_flash_plan_waves(
        req_arr, count, ctypes.sizeof(_AbiFlashIoRequest), max(0, int(file_size_u64)),
        ctypes.byref(cfg), ctypes.sizeof(cfg),
        ord_arr, count, ext_arr, count, ctypes.sizeof(_AbiFlashIoExtent),
        st_arr, count, ctypes.sizeof(_AbiFlashIoStatus),
        ctypes.byref(rep), ctypes.sizeof(rep),
    )
    if status != 0:
        return None
    valid_n = int(rep.valid_requests)
    ext_n = int(rep.extent_count)
    order_list = [int(ord_arr[i]) for i in range(valid_n)]
    extents_list = [
        {
            "wave_index": int(ext_arr[i].wave_index),
            "first_order_pos": int(ext_arr[i].first_order_pos),
            "request_count": int(ext_arr[i].request_count),
            "priority_class": int(ext_arr[i].priority_class),
            "file_offset_u64": int(ext_arr[i].file_offset_u64),
            "read_bytes_u32": int(ext_arr[i].read_bytes_u32),
        }
        for i in range(ext_n)
    ]
    statuses_list = [
        {
            "request_id": int(st_arr[i].request_id),
            "code": int(st_arr[i].code),
            "wave_index": int(st_arr[i].wave_index),
            "extent_index": int(st_arr[i].extent_index),
        }
        for i in range(count)
    ]
    report_dict = {
        "total_requests": int(rep.total_requests),
        "valid_requests": valid_n,
        "rejected_requests": int(rep.rejected_requests),
        "wave_count": int(rep.wave_count),
        "extent_count": ext_n,
        "high_priority_count": int(rep.high_priority_count),
        "low_priority_count": int(rep.low_priority_count),
        "coalesced_requests": int(rep.coalesced_requests),
        "bss_canaries_ok": bool(rep.bss_canaries_ok),
        "total_payload_bytes": int(rep.total_payload_bytes),
        "total_extent_bytes": int(rep.total_extent_bytes),
        "qos_feature_word": int(rep.qos_feature_word),
        "engine": "c99-native",
        "abi_version": _NATIVE_ABI_VERSION,
    }
    return order_list, extents_list, statuses_list, report_dict


def flash_health_status_native() -> dict[str, Any]:
    """Return C99 ABI v7 Flash-IO limits and dual-64-bit BSS canary health."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 7:
        return {
            "engine": "python-fallback",
            "abi_version": _NATIVE_ABI_VERSION,
            "max_requests": MAXIMUM_VCTX_PAGES,
            "default_wave_depth": 64,
            "page_bytes": 4096,
            "bss_canaries_ok": True,
            "hardware_mode": "hardware-agnostic-l3",
        }
    max_req = ctypes.c_uint32(0)
    def_depth = ctypes.c_uint32(0)
    page_b = ctypes.c_uint32(0)
    canaries = ctypes.c_uint32(0)
    status = _NATIVE_LIBRARY.freehand_abi_flash_health_status(
        ctypes.byref(max_req), ctypes.byref(def_depth),
        ctypes.byref(page_b), ctypes.byref(canaries),
    )
    if status != 0:
        return {
            "engine": "python-fallback",
            "abi_version": _NATIVE_ABI_VERSION,
            "max_requests": MAXIMUM_VCTX_PAGES,
            "default_wave_depth": 64,
            "page_bytes": 4096,
            "bss_canaries_ok": False,
            "hardware_mode": "hardware-agnostic-l3",
        }
    return {
        "engine": "c99-native",
        "abi_version": _NATIVE_ABI_VERSION,
        "max_requests": int(max_req.value),
        "default_wave_depth": int(def_depth.value),
        "page_bytes": int(page_b.value),
        "bss_canaries_ok": bool(canaries.value),
        "hardware_mode": "hardware-agnostic-l3",
    }


def trace_drain_native(after_seq_id: int = 0, max_events: int = 256) -> tuple[list[dict[str, Any]], dict[str, Any]] | None:
    """Drain C99 ABI v8 low-level fault/trace ring-buffer events since after_seq_id."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 8:
        return None
    cap = max(1, min(int(max_events), 256))
    ev_arr = (_AbiTraceEvent * cap)()
    ev_cnt = ctypes.c_uint32(0)
    summary = _AbiTraceSummary(struct_size=ctypes.sizeof(_AbiTraceSummary))
    status = _NATIVE_LIBRARY.freehand_abi_trace_drain(
        max(0, int(after_seq_id)) & 0xFFFFFFFF,
        ev_arr, cap, ctypes.sizeof(_AbiTraceEvent),
        ctypes.byref(ev_cnt), ctypes.byref(summary), ctypes.sizeof(summary),
    )
    if status != 0:
        return None
    events = [
        {
            "seq_id": int(ev_arr[i].seq_id),
            "subsystem_id": int(ev_arr[i].subsystem_id),
            "op_id": int(ev_arr[i].op_id),
            "status_code": int(ev_arr[i].status_code),
            "items_processed": int(ev_arr[i].items_processed),
            "detail_u32": int(ev_arr[i].detail_u32),
            "bytes_processed_u64": int(ev_arr[i].bytes_processed_u64),
        }
        for i in range(int(ev_cnt.value))
    ]
    return events, {
        "ring_capacity": int(summary.ring_capacity),
        "latest_seq_id": int(summary.latest_seq_id),
        "total_faults": int(summary.total_faults),
        "dropped_events": int(summary.dropped_events),
        "bss_canaries_ok": bool(summary.bss_canaries_ok),
        "total_calls": int(summary.total_calls),
        "total_bytes": int(summary.total_bytes),
        "engine": "c99-native",
        "abi_version": _NATIVE_ABI_VERSION,
    }


def trace_snapshot_profiles_native() -> tuple[list[dict[str, Any]], dict[str, Any]] | None:
    """Read C99 ABI v8 per-subsystem profiler counters and BSS canary health."""
    if _NATIVE_LIBRARY is None or _NATIVE_ABI_VERSION < 8:
        return None
    prof_arr = (_AbiSubsysProfile * 16)()
    prof_cnt = ctypes.c_uint32(0)
    summary = _AbiTraceSummary(struct_size=ctypes.sizeof(_AbiTraceSummary))
    status = _NATIVE_LIBRARY.freehand_abi_trace_snapshot_profiles(
        prof_arr, 16, ctypes.sizeof(_AbiSubsysProfile),
        ctypes.byref(prof_cnt), ctypes.byref(summary), ctypes.sizeof(summary),
    )
    if status != 0:
        return None
    profiles = [
        {
            "subsystem_id": int(prof_arr[i].subsystem_id),
            "last_op_id": int(prof_arr[i].last_op_id),
            "last_status_code": int(prof_arr[i].last_status_code),
            "error_count": int(prof_arr[i].error_count),
            "call_count": int(prof_arr[i].call_count),
            "items_total": int(prof_arr[i].items_total),
            "bytes_total": int(prof_arr[i].bytes_total),
        }
        for i in range(int(prof_cnt.value))
    ]
    return profiles, {
        "ring_capacity": int(summary.ring_capacity),
        "latest_seq_id": int(summary.latest_seq_id),
        "total_faults": int(summary.total_faults),
        "dropped_events": int(summary.dropped_events),
        "bss_canaries_ok": bool(summary.bss_canaries_ok),
        "total_calls": int(summary.total_calls),
        "total_bytes": int(summary.total_bytes),
        "engine": "c99-native",
        "abi_version": _NATIVE_ABI_VERSION,
    }


def trace_reset_native() -> None:
    """Reset C99 ABI v8 trace ring buffer and profiler counters."""
    if _NATIVE_LIBRARY is not None and _NATIVE_ABI_VERSION >= 8:
        _NATIVE_LIBRARY.freehand_abi_trace_reset()


_CALIB_FLAG_NAMES: tuple[tuple[int, str], ...] = (
    (1, "zero_headroom_fixed"),
    (2, "zero_keep_recent_fixed"),
    (4, "keep_recent_clamped"),
    (8, "threshold_low_clamped"),
    (16, "l1_clamped_to_window"),
    (32, "vram_window_oversized"),
    (64, "effective_cap_applied"),
    (128, "headroom_excessive_clamped"),
)
_SPIDER_PRESET_ID_MAP = {1: "strict", 2: "balanced", 3: "deep"}


def _decode_calib_flags(flags: int) -> list[str]:
    return [name for bit, name in _CALIB_FLAG_NAMES if (flags & bit) != 0]


def _calibrate_auto_profile_python(
    *,
    window_tokens: int,
    effective_cap_percent: int,
    explicit_l1_budget: int,
    requested_threshold: int,
    requested_reserve: int,
    requested_keep_recent: int,
    ram_total_bytes: int,
    vram_total_bytes: int,
    is_compact_model: bool,
) -> dict[str, Any]:
    gib = 1073741824
    window = max(2048, min(2_000_000, int(window_tokens))) if int(window_tokens) > 0 else 32768
    rec_cap = 40 if window >= 524288 else 50
    cap = int(effective_cap_percent) if 25 <= int(effective_cap_percent) <= 100 else rec_cap
    eff_win = max(min(window, 2048), (window // 100) * cap + ((window % 100) * cap) // 100)
    flags = 64 if cap < 100 else 0
    if ram_total_bytes <= 0 and vram_total_bytes <= 0:
        hw_safe = window
    else:
        ram_cap = window
        if ram_total_bytes > 0:
            if ram_total_bytes <= 8 * gib:
                ram_cap = 16384
            elif ram_total_bytes <= 16 * gib:
                ram_cap = 32768
            elif ram_total_bytes <= 32 * gib:
                ram_cap = 65536
            elif ram_total_bytes <= 64 * gib:
                ram_cap = 131072
            else:
                ram_cap = 524288
        vram_cap = window
        if vram_total_bytes > 0:
            if vram_total_bytes <= 6 * gib:
                vram_cap = 16384
            elif vram_total_bytes <= 10 * gib:
                vram_cap = 32768
            elif vram_total_bytes <= 16 * gib:
                vram_cap = 65536
            elif vram_total_bytes <= 32 * gib:
                vram_cap = 131072
            else:
                vram_cap = 524288
        hw_safe = min(ram_cap, vram_cap)
    if hw_safe > 0 and window > hw_safe * 2:
        flags |= 32
    if is_compact_model or eff_win <= 36000:
        preset_id, min_rel_q15, max_hops, micro_off, rec_turns, util_pct = 1, 14746, 2, 1800, 6, 72
    elif eff_win >= 256000:
        preset_id, min_rel_q15, max_hops, micro_off, rec_turns, util_pct = 2, 9830, 3, 4000, 16, 78
    else:
        preset_id, min_rel_q15, max_hops, micro_off, rec_turns, util_pct = (
            2, 9830, 3, 3500, (14 if eff_win >= 120000 else 10), 78
        )
    auto_l1 = max(min(eff_win, 2048), (eff_win * util_pct) // 100)
    if int(explicit_l1_budget) > 0:
        if int(explicit_l1_budget) > window:
            synced_l1 = window
            flags |= 16
        else:
            synced_l1 = max(512, min(window, int(explicit_l1_budget)))
    else:
        synced_l1 = auto_l1
    min_res = 1024 if eff_win >= 8192 else 512
    max_res = max(min_res, min(16384, eff_win // 3))
    auto_res = max(min(2048, max_res), min(max_res, eff_win // 5))
    req_res = max(0, int(requested_reserve))
    if req_res == 0:
        synced_res = auto_res
        flags |= 1
    elif req_res < min_res:
        synced_res = min_res
        flags |= 1
    elif req_res > max_res:
        synced_res = max_res
        flags |= 128
    else:
        synced_res = req_res
    auto_thr = (eff_win - synced_res) if eff_win > synced_res else max(eff_win // 2, min(eff_win, 1024))
    min_thr = max(min(auto_thr, 2048), eff_win // 4)
    req_thr = max(0, int(requested_threshold))
    if req_thr == 0:
        synced_thr = auto_thr
    elif req_thr < min_thr < auto_thr:
        synced_thr = min_thr
        flags |= 8
    elif req_thr > auto_thr:
        synced_thr = auto_thr
        flags |= 64
    else:
        synced_thr = req_thr
    max_rec = max(512, min(60000, (synced_thr * 40) // 100))
    auto_rec = max(512, min(min(20000, max_rec), (synced_thr * 30) // 100))
    req_rec = max(0, int(requested_keep_recent))
    if req_rec == 0:
        synced_rec = auto_rec
        flags |= 2
    elif req_rec > max_rec:
        synced_rec = max_rec
        flags |= 4
    elif req_rec < 512:
        synced_rec = 512
        flags |= 2
    else:
        synced_rec = req_rec
    return {
        "engine": "python-fallback",
        "abi_version": _NATIVE_ABI_VERSION,
        "safeguard_flags": flags,
        "safeguards": _decode_calib_flags(flags),
        "recommended_effective_cap_pct": rec_cap,
        "recommended_spider_preset": _SPIDER_PRESET_ID_MAP.get(preset_id, "balanced"),
        "recommended_min_rel_pct": round((min_rel_q15 * 100.0) / 32768.0, 1),
        "recommended_max_hops": max_hops,
        "recommended_micro_offload_tokens": micro_off,
        "recommended_keep_recent_turns": rec_turns,
        "effective_window_tokens": eff_win,
        "hardware_safe_window_tokens": hw_safe,
        "synced_l1_budget_tokens": synced_l1,
        "synced_reserve_tokens": synced_res,
        "synced_threshold_tokens": synced_thr,
        "synced_keep_recent_tokens": synced_rec,
        "min_safe_reserve_tokens": min_res,
    }


def calibrate_auto_profile_native(
    *,
    window_tokens: int,
    effective_cap_percent: int = 0,
    explicit_l1_budget: int = 0,
    requested_threshold: int = 0,
    requested_reserve: int = 0,
    requested_keep_recent: int = 0,
    ram_total_bytes: int = 0,
    vram_total_bytes: int = 0,
    is_compact_model: bool = False,
) -> dict[str, Any]:
    """Compute synchronized, safeguarded context/L1/Spider/compaction budgets via C99 ABI v9."""
    if _NATIVE_LIBRARY is not None and _NATIVE_ABI_VERSION >= 9:
        c_in = _AbiAutoCalibInput(
            struct_size=ctypes.sizeof(_AbiAutoCalibInput),
            effective_cap_percent=max(0, int(effective_cap_percent)),
            is_compact_model=1 if is_compact_model else 0,
            reserved_pad=0,
            window_tokens=max(0, int(window_tokens)),
            explicit_l1_budget=max(0, int(explicit_l1_budget)),
            requested_threshold=max(0, int(requested_threshold)),
            requested_reserve=max(0, int(requested_reserve)),
            requested_keep_recent=max(0, int(requested_keep_recent)),
            ram_total_bytes=max(0, int(ram_total_bytes)),
            vram_total_bytes=max(0, int(vram_total_bytes)),
        )
        c_rep = _AbiAutoCalibReport(struct_size=ctypes.sizeof(_AbiAutoCalibReport))
        rc = _NATIVE_LIBRARY.freehand_abi_calibrate_auto_profile(
            ctypes.byref(c_in), ctypes.sizeof(c_in), ctypes.byref(c_rep), ctypes.sizeof(c_rep),
        )
        if rc == 0:
            flags = int(c_rep.safeguard_flags)
            return {
                "engine": "c99-native",
                "abi_version": _NATIVE_ABI_VERSION,
                "safeguard_flags": flags,
                "safeguards": _decode_calib_flags(flags),
                "recommended_effective_cap_pct": int(c_rep.recommended_effective_cap_pct),
                "recommended_spider_preset": _SPIDER_PRESET_ID_MAP.get(
                    int(c_rep.recommended_spider_preset_id), "balanced"
                ),
                "recommended_min_rel_pct": round((int(c_rep.recommended_min_rel_q15) * 100.0) / 32768.0, 1),
                "recommended_max_hops": int(c_rep.recommended_max_hops),
                "recommended_micro_offload_tokens": int(c_rep.recommended_micro_offload_tokens),
                "recommended_keep_recent_turns": int(c_rep.recommended_keep_recent_turns),
                "effective_window_tokens": int(c_rep.effective_window_tokens),
                "hardware_safe_window_tokens": int(c_rep.hardware_safe_window_tokens),
                "synced_l1_budget_tokens": int(c_rep.synced_l1_budget_tokens),
                "synced_reserve_tokens": int(c_rep.synced_reserve_tokens),
                "synced_threshold_tokens": int(c_rep.synced_threshold_tokens),
                "synced_keep_recent_tokens": int(c_rep.synced_keep_recent_tokens),
                "min_safe_reserve_tokens": int(c_rep.min_safe_reserve_tokens),
            }
    return _calibrate_auto_profile_python(
        window_tokens=window_tokens,
        effective_cap_percent=effective_cap_percent,
        explicit_l1_budget=explicit_l1_budget,
        requested_threshold=requested_threshold,
        requested_reserve=requested_reserve,
        requested_keep_recent=requested_keep_recent,
        ram_total_bytes=ram_total_bytes,
        vram_total_bytes=vram_total_bytes,
        is_compact_model=is_compact_model,
    )
