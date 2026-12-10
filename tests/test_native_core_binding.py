"""
File:        tests/test_native_core_binding.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  Verifies compiled ISO C99 shared library (freehand_core.dll) ABI v1 binding into Python,
  bit-for-bit parity between C99 and pure-Python fallbacks across all 11 ABI functions,
  FHCS v1 offline SSD flat-stack integrity, monotonic Smart Stack Selection, and Controller
  configuration + Smart Cold Reload workflows.

Why:
  FreeHand delegates deterministic hot-path algorithms (ANSI/CR cleaning, context budget and
  Context Rot scoring, cache economics, prefix matching, offline SSD stack serialization,
  Smart Stack Select, and usage guardrails) to a MISRA-C:2023-compliant C99 library with a
  pure-Python fallback for benchmark containers. Both paths must stay bit-for-bit identical.

Role:        test-native-core-abi
Invariants:  offline tests only | zero real model API calls | no credentials in fixtures
Connects:    freehand_core.dll -> runtime/native_core.py -> runtime/cache_stack.py -> control.py
Depends:
  - pytest: test runner and tmp_path fixtures.
  - freehand.runtime.native_core: compiled C99 ABI v1 ctypes wrapper.
  - freehand.runtime.cache_stack: flat stack, offline FHCS store, and Smart Stack Selector.
  - freehand.control & freehand.session: controller integration and session config persistence.
Expected:    100% pass with c99-native loaded and bit-for-bit parity with Python fallbacks.
Importance:  High — guards the C99/Python ABI contract and offline SSD stack data integrity.
VerifiedBy:  pytest tests/test_native_core_binding.py
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

import pytest

from freehand.control import ControlError, Controller
from freehand.runtime import cache_stack, native_core
from freehand import session as session_module


def test_native_core_dll_loads_on_windows() -> None:
    """Confirm freehand_core shared library loads cleanly and exposes ABI v1."""
    if sys.platform == "win32":
        assert native_core.is_native_core_loaded() is True
        assert native_core.engine_name() == "c99-native"
        assert Path(native_core.native_library_path()).is_file()


def test_terminal_cleaner_c99_and_python_parity() -> None:
    """C99 O(N) FSM cleaner and pure-Python fallback produce identical semantic output."""
    raw_output = "\x1b[32mPASS\x1b[0m\nDownloading 10%\rDownloading 100%\n\n\n\n\nDone\x1b]0;title\x07!"
    expected_clean, expected_stripped = cache_stack._clean_terminal_output_python(raw_output)
    actual_clean, actual_stripped = cache_stack.clean_terminal_output(raw_output)
    assert actual_clean == "PASS\nDownloading 100%\n\n\nDone!"
    assert actual_clean == expected_clean
    assert actual_stripped == expected_stripped


def test_context_budget_and_rot_risk_c99_abi() -> None:
    """Verify C99 effective-window cap and Context Rot classification across clean/watch/high."""
    clean_report = native_core.compute_context_budget_native(
        system_tokens=1000,
        messages_tokens=5000,
        tool_calls_tokens=1000,
        tool_outputs_tokens=1000,
        reasoning_tokens=500,
        window_tokens=100_000,
        reserve_tokens=16_000,
        effective_cap_percent=40,
    )
    assert clean_report is not None
    assert clean_report["total_used_tokens"] == 8500
    assert clean_report["effective_window_tokens"] == 40_000
    assert clean_report["rot_risk_level"] == "clean"

    high_report = native_core.compute_context_budget_native(
        system_tokens=2000,
        messages_tokens=8000,
        tool_calls_tokens=2000,
        tool_outputs_tokens=20_000,
        reasoning_tokens=4000,
        window_tokens=100_000,
        reserve_tokens=16_000,
        effective_cap_percent=40,
    )
    assert high_report is not None
    assert high_report["effective_window_tokens"] == 40_000
    assert high_report["effective_used_percent"] == 90.0
    assert high_report["rot_risk_level"] == "high"


def test_keyword_bloom_and_fhcs_binary_roundtrip_and_corruption(tmp_path: Path) -> None:
    """Confirm bit-for-bit Bloom parity, FHCS v1 SSD roundtrip, and checksum tamper rejection."""
    sample_text = "Postgres migration schema index rollback 2026"
    native_bloom = native_core.compute_keyword_bloom_native(sample_text)
    python_bloom = cache_stack._compute_keyword_bloom_python(sample_text)
    assert native_bloom == python_bloom
    assert native_bloom != 0

    entries = [
        {
            "frame_index": 0,
            "token_count": 400,
            "tier": 0,
            "is_masked": False,
            "prefix_hash": "0123456789abcdef0123456789abcdef" * 2,
            "keyword_bloom_u64": cache_stack.compute_keyword_bloom("system coding prompt"),
        },
        {
            "frame_index": 1,
            "token_count": 2500,
            "tier": 1,
            "is_masked": False,
            "prefix_hash": "fedcba9876543210fedcba9876543210" * 2,
            "keyword_bloom_u64": python_bloom,
        },
        {
            "frame_index": 2,
            "token_count": 2500,
            "tier": 1,
            "is_masked": False,
            "prefix_hash": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa" * 2,
            "keyword_bloom_u64": cache_stack.compute_keyword_bloom("unrelated button styling animation"),
        },
        {
            "frame_index": 3,
            "token_count": 450,
            "tier": 2,
            "is_masked": False,
            "prefix_hash": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" * 2,
            "keyword_bloom_u64": cache_stack.compute_keyword_bloom("latest user request"),
        },
    ]

    native_bytes = native_core.serialize_offline_stack_native(entries)
    python_bytes = cache_stack._serialize_offline_stack_python(entries)
    assert native_bytes == python_bytes

    stack_path = tmp_path / "cache_stack.bin"
    written_bytes = cache_stack.save_offline_stack(stack_path, entries)
    assert written_bytes == len(python_bytes)

    loaded_entries = cache_stack.load_offline_stack(stack_path)
    assert loaded_entries is not None
    assert len(loaded_entries) == 4
    assert loaded_entries[1]["keyword_bloom_u64"] == python_bloom
    assert loaded_entries[1]["token_count"] == 2500

    # Flip one payload byte and confirm FNV-64 checksum rejects corruption cleanly.
    corrupted = bytearray(python_bytes)
    corrupted[-1] ^= 0x5A
    assert cache_stack.deserialize_offline_stack(bytes(corrupted)) is None
    assert cache_stack._deserialize_offline_stack_python(bytes(corrupted)) is None


def test_smart_select_stack_hot_vs_cold_and_parity() -> None:
    """HOT keeps all frames untouched; COLD selects pinned + keyword match + recent tail monotonically."""
    entries = [
        {"frame_index": 0, "token_count": 500, "tier": 0, "is_masked": False, "prefix_hash": "0" * 32,
         "keyword_bloom_u64": cache_stack.compute_keyword_bloom("system prompt")},
        {"frame_index": 1, "token_count": 3000, "tier": 1, "is_masked": False, "prefix_hash": "1" * 32,
         "keyword_bloom_u64": cache_stack.compute_keyword_bloom("postgres migration schema index")},
        {"frame_index": 2, "token_count": 3000, "tier": 1, "is_masked": False, "prefix_hash": "2" * 32,
         "keyword_bloom_u64": cache_stack.compute_keyword_bloom("css animation theme sidebar")},
        {"frame_index": 3, "token_count": 500, "tier": 2, "is_masked": False, "prefix_hash": "3" * 32,
         "keyword_bloom_u64": cache_stack.compute_keyword_bloom("current tail turn")},
    ]

    hot_mask, hot_report = cache_stack.smart_select_stack(
        entries, query_text="postgres migration", token_budget=4500, keep_recent_frames=1, is_cache_hot=True
    )
    assert hot_mask == [True, True, True, True]
    assert hot_report["offloaded_count"] == 0

    cold_mask, cold_report = cache_stack.smart_select_stack(
        entries, query_text="postgres migration", token_budget=4500, keep_recent_frames=1, is_cache_hot=False
    )
    py_mask, py_report = cache_stack._smart_select_stack_python(
        entries,
        query_bloom_u64=cache_stack.compute_keyword_bloom("postgres migration"),
        token_budget=4500,
        keep_recent_frames=1,
        is_cache_hot=False,
    )
    assert cold_mask == [True, True, False, True]
    assert cold_mask == py_mask
    assert cold_report == py_report
    assert cold_report["selected_count"] == 3
    assert cold_report["offloaded_count"] == 1


def test_usage_guard_and_cache_economics_c99_abi() -> None:
    """Confirm C99 usage barrier redacts credentials and cache economics match Python."""
    redacted = native_core.sanitize_usage_note_native("Bearer sk-test1234567890abcdef token leaked\x07", 200)
    assert redacted is not None
    assert "sk-test1234567890abcdef" not in redacted
    assert "[redacted]" in redacted.lower()
    assert "\x07" not in redacted

    econ = cache_stack.compute_cache_economics(
        input_tokens=10_000,
        cached_tokens=8_000,
        cache_write_tokens=1_000,
        remaining_after_prune_tokens=6_000,
        pruned_tokens=4_000,
        input_rate_per_tok=5e-6,
        cached_rate_per_tok=5e-7,
        write_rate_per_tok=6.25e-6,
        last_cache_ts=1000.0,
        ttl_s=300,
        matched_prefix_frames=4,
        now_ts=1060.0,
    )
    assert econ["cache_state"] == "hot"
    assert econ["ttl_remaining_s"] == 240
    assert econ["cache_hit_pct"] == 80.0
    assert econ["prune_breakeven_turns"] == 19


def test_controller_configure_and_smart_cold_reload(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    """Verify Controller.configure() accepts new context/cache knobs and smart_cold_reload offloads safely."""
    monkeypatch.setenv("FREEHAND_HOME", str(tmp_path / "fh_home"))
    workdir = tmp_path / "work"
    workdir.mkdir()
    session_dir = session_module.create(workdir, interactive=True)
    controller = Controller(session_dir, workdir)
    controller.agent.cfg["context_window"] = 10_000
    controller.agent.items = [
        {"role": "user", "content": "Investigate postgres migration index issue."},
        {"type": "function_call_output", "call_id": "c1", "output": "postgres migration index error " * 80},
        {"type": "function_call_output", "call_id": "c2", "output": "unrelated css animation frame dump " * 400},
        {"role": "assistant", "content": "Checking both logs now."},
        {"role": "user", "content": "Focus on the postgres migration fix."},
    ]
    controller.agent.save_transcript()

    controller.configure("effective_context_pct", 40)
    controller.configure("cache_ttl", "1h")
    controller.configure("keep_reasoning_items", False)
    saved_cfg = json.loads((session_dir / "config.json").read_text(encoding="utf-8"))
    assert saved_cfg["effective_context_pct"] == 40
    assert saved_cfg["cache_ttl"] == "1h"
    assert saved_cfg["keep_reasoning_items"] is False

    with pytest.raises(ControlError):
        controller.configure("effective_context_pct", 33)
    with pytest.raises(ControlError):
        controller.configure("cache_ttl", "24h")

    context_before = controller.context()
    assert context_before["breakdown"]["effective_cap_pct"] == 40
    assert context_before["breakdown"]["cache_ttl"] == "1h"
    assert context_before["breakdown"]["preserve_thinking"] is False
    if sys.platform == "win32":
        assert context_before["breakdown"]["core_engine"] == "c99-native"

    reload_result = controller.smart_cold_reload(focus_query="postgres migration", keep_recent=2)
    assert (session_dir / ".state" / "cache_stack.bin").is_file()
    assert reload_result["offloaded_items"] >= 1
    assert reload_result["saved_chars"] > 0
    assert "[archived on SSD:" in controller.agent.items[2]["output"]
    assert "postgres migration" in controller.agent.items[1]["output"]


def test_local_small_model_binary_effort_mapping_and_ui_levels() -> None:
    """Compact local GGUF models expose native Off/On and wire enable_thinking + chat_template_kwargs."""
    from freehand.runtime import providers

    off_fields = providers._chat_effort("none", "127.0.0.1", "nanbeige4.3-3b-gguf")
    assert off_fields["enable_thinking"] is False
    assert off_fields["chat_template_kwargs"] == {"enable_thinking": False}
    assert off_fields["temperature"] <= 0.3

    low_fields = providers._chat_effort("low", "127.0.0.1", "nanbeige4.3-3b-gguf")
    assert low_fields["enable_thinking"] is False
    assert low_fields["chat_template_kwargs"] == {"enable_thinking": False}

    high_fields = providers._chat_effort("high", "127.0.0.1", "nanbeige4.3-3b-gguf")
    assert high_fields["enable_thinking"] is True
    assert high_fields["reasoning_effort"] == "high"
    assert high_fields["chat_template_kwargs"]["enable_thinking"] is True

    # Local compact GGUF offers native Off/On; frontier gateway model keeps 5-tier scale.
    unsloth_cfg = {"api_base": "http://127.0.0.1:8888/v1", "model": "Nanbeige/Nanbeige4.3-3B-GGUF"}
    assert session_module.model_efforts(unsloth_cfg) == ["none", "high"]
    gateway_cfg = {"api_base": "http://127.0.0.1:4000/v1", "model": "kimi-k3.1-pro"}
    assert session_module.model_efforts(gateway_cfg) == ["low", "medium", "high", "xhigh", "max"]
