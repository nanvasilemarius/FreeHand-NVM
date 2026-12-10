"""
File:        tests/test_ssd_prebuffer_bridge.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  Verifies FreeHand's C99 ABI v2 Key-Value SSD Block Index (FHBI v1), content-addressed
  deduplicated SSD value store, O(1) seek+read verbatim block restore with FNV-64 checksum
  verification, monotonic SSD-to-GPU Pre-Buffer Bridge staging ([1, 9] -> GPU), and Opt-In
  Prompt Modes (agentic_full / compact_agent / direct_chat) across Frontier and Local LLMs.

Why:
  Guarantees bit-for-bit parity between freehand_ssd_bridge.c (compiled C99) and the pure-Python
  stdlib fallback, ensures corrupted SSD payloads are rejected cleanly, and confirms default
  agentic_full mode never alters prompt.md or bash tool schemas.

Role:        test-ssd-prebuffer-bridge
Invariants:  offline tests only | zero real model API calls | no credentials in fixtures
Connects:    freehand_ssd_bridge.c -> native_core.py -> ssd_bridge.py -> control.py
Depends:
  - pytest: test runner and tmp_path fixtures.
  - freehand.runtime.native_core, ssd_bridge, cache_stack, providers.
  - freehand.control, session.
Expected:    100% pass with ABI v2 loaded on Windows and exact parity with pure-Python fallback.
Importance:  High — guards Key-Value SSD storage integrity and Prompt Mode isolation.
VerifiedBy:  pytest tests/test_ssd_prebuffer_bridge.py
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

import pytest

from freehand import session as session_module
from freehand.control import ControlError, Controller
from freehand.runtime import native_core, providers, ssd_bridge


def test_abi_v2_loaded_and_crc64_parity() -> None:
    """Confirm C99 ABI v2 is active on Windows and FNV-64 CRC matches Python bit-for-bit."""
    sample = b'{"role":"assistant","content":"SSD block payload #9"}'
    py_crc = ssd_bridge._compute_payload_crc64_python(sample)
    actual_crc = ssd_bridge.compute_payload_crc64(sample)
    assert actual_crc == py_crc
    if sys.platform == "win32":
        assert native_core.native_abi_version() >= 2
        assert native_core.compute_payload_crc64_native(sample) == py_crc


def test_fhbi_v1_index_roundtrip_parity_and_corruption_rejection() -> None:
    """Confirm C99 and Python FHBI v1 serializers emit identical bytes and reject bit flips."""
    entries = []
    for idx in range(9):
        entries.append({
            "block_id": idx + 1,
            "token_count": 500 if idx in (0, 8) else 2000,
            "tier": 0 if idx == 0 else (2 if idx == 8 else 1),
            "flags": ssd_bridge.FLAG_PINNED_BASE if idx == 0 else ssd_bridge.FLAG_HOT_CLONED,
            "content_hash": f"{idx + 10:032x}",
            "prefix_hash": f"{idx + 20:032x}",
            "keyword_bloom_u64": (1 << (idx + 1)),
            "payload_offset_u64": idx * 512,
            "payload_bytes_u32": 256,
            "sync_generation_u32": 3,
            "payload_crc64": 0x1122334455667788 ^ idx,
        })
    native_bytes = native_core.serialize_ssd_index_native(entries, sync_generation=3)
    py_bytes = ssd_bridge._serialize_ssd_index_python(entries, sync_generation=3)
    assert py_bytes[:4] == b"FHBI"
    if sys.platform == "win32":
        assert native_bytes == py_bytes

    parsed = ssd_bridge.deserialize_ssd_index(py_bytes)
    assert parsed is not None
    loaded_entries, loaded_gen = parsed
    assert loaded_gen == 3 and len(loaded_entries) == 9
    assert loaded_entries[8]["block_id"] == 9
    assert loaded_entries[8]["payload_offset_u64"] == 8 * 512

    tampered = bytearray(py_bytes)
    tampered[-3] ^= 0xFF
    assert ssd_bridge.deserialize_ssd_index(bytes(tampered)) is None
    assert ssd_bridge._deserialize_ssd_index_python(bytes(tampered)) is None


def test_prebuffer_bridge_planner_stages_block_1_and_9_on_cold() -> None:
    """On COLD with tight budget, Bridge stages [1, 9] monotonically; on HOT keeps all 9 untouched."""
    entries = [
        {
            "block_id": idx + 1,
            "token_count": 500 if idx in (0, 8) else 2000,
            "tier": 0 if idx == 0 else (2 if idx == 8 else 1),
            "flags": ssd_bridge.FLAG_PINNED_BASE if idx == 0 else ssd_bridge.FLAG_HOT_CLONED,
            "content_hash": f"{idx + 1:032x}",
            "prefix_hash": f"{idx + 1:032x}",
            "keyword_bloom_u64": 0,
            "payload_offset_u64": idx * 128,
            "payload_bytes_u32": 64,
            "sync_generation_u32": 1,
            "payload_crc64": 12345,
        }
        for idx in range(9)
    ]
    hot_mask, hot_report = ssd_bridge.plan_prebuffer_bridge(
        entries, prebuffer_token_budget=1500, keep_recent_blocks=1, is_cache_hot=True
    )
    assert all(hot_mask) and hot_report["archived_count"] == 0

    cold_mask, cold_report = ssd_bridge.plan_prebuffer_bridge(
        entries, prebuffer_token_budget=1500, keep_recent_blocks=1, is_cache_hot=False
    )
    py_mask, py_report = ssd_bridge._plan_prebuffer_bridge_python(
        entries, query_bloom_u64=0, prebuffer_token_budget=1500, keep_recent_blocks=1, is_cache_hot=False
    )
    assert cold_mask == py_mask
    assert cold_report == py_report
    assert cold_mask[0] is True and cold_mask[8] is True
    assert all(not cold_mask[i] for i in range(1, 8))
    assert cold_report["staged_count"] == 2
    assert cold_report["archived_count"] == 7
    assert cold_report["saved_percent"] > 90.0


def test_ssd_kv_store_dedup_stage_and_o1_verbatim_restore(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    """Verify SSD deduplication, Pre-Buffer staging into pointers, and O(1) CRC64-verified restore."""
    monkeypatch.setenv("FREEHAND_HOME", str(tmp_path / "fh_home"))
    workdir = tmp_path / "work"
    workdir.mkdir()
    session_dir = session_module.create(workdir, interactive=True)
    controller = Controller(session_dir, workdir)
    controller.agent.cfg["context_window"] = 20_000
    original_block_3_text = "DETAILED_DATABASE_LOG_BLOCK_3 " * 60
    original_block_4_text = "UNRELATED_BUILD_TRACE_BLOCK_4 " * 60
    controller.agent.items = [
        {"role": "user", "content": "Investigate database deadlock."},
        {"type": "function_call_output", "call_id": "c1", "output": original_block_3_text},
        {"type": "function_call_output", "call_id": "c2", "output": original_block_4_text},
        {"role": "assistant", "content": "Inspecting deadlock logs."},
        {"role": "user", "content": "Summarize root cause."},
    ]
    controller.agent.save_transcript()

    # Sync twice without changes -> ssd_blocks.dat must NOT grow (content-hash deduplication).
    overview1 = controller.ssd_bridge_overview()
    dat_size_after_first = overview1["data_bytes"]
    overview2 = controller.ssd_bridge_overview()
    assert overview2["data_bytes"] == dat_size_after_first
    assert overview2["block_count"] == 6

    # Stage Pre-Buffer Bridge keeping Block #1 + recent tail (budget=500 forces archiving bulky middle blocks).
    staged = controller.stage_prebuffer_bridge(focus_query="", pinned_blocks=[1], budget_tokens=500, keep_recent=2)
    assert staged["archived_items"] >= 1
    assert "[SSD block #3 archived" in controller.agent.items[1]["output"]
    assert "[SSD block #4 archived" in controller.agent.items[2]["output"]

    # O(1) seek+read restore Block #3 verbatim back into GPU context!
    restored = controller.restore_ssd_block(3)
    assert restored["restored_block_id"] == 3
    assert controller.agent.items[1]["output"] == original_block_3_text


def test_opt_in_prompt_modes_preserve_agentic_default_and_strip_tools_in_direct_chat(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """Default agentic_full keeps prompt.md & bash tool; direct_chat drops tools & trims prompt to ~20t."""
    monkeypatch.setenv("FREEHAND_HOME", str(tmp_path / "fh_home"))
    workdir = tmp_path / "work"
    workdir.mkdir()
    session_dir = session_module.create(workdir, interactive=True)
    controller = Controller(session_dir, workdir)

    # Default mode must keep full prompt.md and bash tool.
    assert controller.agent.cfg.get("prompt_mode") == "agentic_full"
    assert len(controller.agent.tools) == 1
    full_prompt_len = len(controller.agent.prompt)
    assert full_prompt_len > 300

    # Switch to compact_agent: short prompt + bash tool still available.
    controller.configure("prompt_mode", "compact_agent")
    assert len(controller.agent.tools) == 1
    assert len(controller.agent.prompt) < 200

    # Switch to direct_chat: minimal prompt + 0 tools (omitted from OpenAIChat request body).
    controller.configure("prompt_mode", "direct_chat")
    assert controller.agent.tools == []
    assert len(controller.agent.prompt) < 140
    chat_body = providers.Chat().body(controller.agent)
    assert "tools" not in chat_body

    # Switch back to agentic_full: original prompt.md restored verbatim.
    controller.configure("prompt_mode", "agentic_full")
    assert len(controller.agent.tools) == 1
    assert len(controller.agent.prompt) == full_prompt_len

    saved_cfg = json.loads((session_dir / "config.json").read_text(encoding="utf-8"))
    assert saved_cfg["prompt_mode"] == "agentic_full"
    with pytest.raises(ControlError):
        controller.configure("prompt_mode", "invalid_mode")
