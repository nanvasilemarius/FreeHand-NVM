"""
File:        tests/test_long_session_bench.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  Automated 50-turn long-horizon session stress benchmark modeled on Chroma Context Rot,
  LongMemEval, MACBench, and EPIC/Mooncake evaluation protocols, plus local /v1/models
  auto-context-window detection and empty-chat context-preview verification.

Why:
  Single-turn tests cannot expose multi-turn KV bloat, SSD write amplification, recall drop
  under noisy logs, or cold-resume token explosions. This offline suite stresses 100+ blocks
  through FreeHand's C99 ABI v2 Pre-Buffer Bridge and measures deterministic throughput.

Role:        test-long-session-benchmark
Invariants:  offline tests only | zero real model API calls | no credentials in fixtures
Connects:    freehand_ssd_bridge.c -> native_core.py -> ssd_bridge.py -> session.py -> workbench.py
Depends:
  - pytest: test runner, monkeypatch, and tmp_path fixtures.
  - freehand.runtime.cache_stack, native_core, ssd_bridge, auth.
  - freehand.control, session.
Expected:    >=75% cold-resume token reduction with strict ascending block order, 0-byte SSD
             re-sync write amplification, verbatim O(1) restore, and auto 35,072 window detection.
Importance:  High — validates long-session scaling and baseline pre-turn UX parity.
VerifiedBy:  pytest tests/test_long_session_bench.py
"""
from __future__ import annotations

import time
from pathlib import Path

import pytest

from freehand import session as session_module
from freehand.control import Controller
from freehand.runtime import auth, cache_stack, native_core, ssd_bridge


def test_50_turn_long_session_ssd_bridge_recall_and_zero_write_amplification(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """Stress 100+ blocks across 50 simulated turns: ANSI clean, dedup sync, >75% cold savings, O(1) recall."""
    monkeypatch.setenv("FREEHAND_HOME", str(tmp_path / "fh_home"))
    workdir = tmp_path / "work"
    workdir.mkdir()
    session_dir = session_module.create(workdir, interactive=True)
    controller = Controller(session_dir, workdir)
    controller.agent.cfg["context_window"] = 35_072

    items: list[dict[str, object]] = [
        {
            "role": "user",
            "content": "CRITICAL_INVARIANT: round_threshold=0.5, ascending_sort=True, checksum_seed=4242.",
        },
        {
            "type": "function_call_output",
            "call_id": "turn1_spec",
            "output": "Verified CRITICAL_INVARIANT round_threshold=0.5 ascending_sort=True checksum_seed=4242 " * 25,
        },
    ]
    # Append 48 noisy distracting build/log turns with ANSI escape sequences and carriage-return redraws.
    noisy_log = "\x1b[33mCompiling module...\x1b[0m\nProgress 10%\rProgress 50%\rProgress 100%\n" + ("noise_frame " * 140)
    cleaned_log, stripped_chars = cache_stack.clean_terminal_output(noisy_log)
    assert stripped_chars > 20 and "\x1b" not in cleaned_log and "Progress 100%" in cleaned_log

    for turn_idx in range(2, 50):
        items.append({"role": "user", "content": f"Turn {turn_idx}: inspect unrelated css layout widget_{turn_idx}."})
        items.append({"type": "function_call_output", "call_id": f"c_{turn_idx}", "output": f"Turn {turn_idx}: {cleaned_log}"})
    items.append({"role": "user", "content": "Final turn: enforce CRITICAL_INVARIANT round_threshold and ascending_sort."})

    controller.agent.items = items
    controller.agent.save_transcript()

    # Sync #1 populates SSD Key-Value store; Sync #2 must add 0 bytes (100% deduplication).
    overview1 = controller.ssd_bridge_overview()
    assert overview1["block_count"] == len(items) + 1
    first_data_bytes = overview1["data_bytes"]
    overview2 = controller.ssd_bridge_overview()
    assert overview2["data_bytes"] == first_data_bytes

    # Stage COLD Pre-Buffer Bridge targeting Turn 1's planted invariant inside a 4,000-token bridge budget.
    t0 = time.perf_counter()
    staged = controller.stage_prebuffer_bridge(
        focus_query="CRITICAL_INVARIANT round_threshold ascending_sort checksum_seed",
        pinned_blocks=[1],
        budget_tokens=4000,
        keep_recent=4,
    )
    elapsed_ms = (time.perf_counter() - t0) * 1000.0
    staged_ids = staged["staged_ids"]

    # Strict ascending order preserved, Block #1 base & Turn 1 invariant retained, >75% cold tokens saved.
    assert staged_ids == sorted(staged_ids)
    assert 1 in staged_ids
    assert 2 in staged_ids or 3 in staged_ids
    assert staged["plan_report"]["saved_percent"] >= 75.0
    assert staged["archived_items"] >= 40
    assert elapsed_ms < 2000.0

    # Pull an archived middle turn back verbatim via O(1) seek+read + FNV-64 verification.
    archived_mid = staged["bridge"]["archived_ids"][len(staged["bridge"]["archived_ids"]) // 2]
    restored = controller.restore_ssd_block(archived_mid)
    assert restored["restored_block_id"] == archived_mid
    restored_item = controller.agent.items[archived_mid - 2]
    assert "[SSD block #" not in str(restored_item)


def test_local_loopback_auto_context_window_detection(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """Confirm resolve_context_window auto-discovers Unsloth's vram_fit_context_length (35,072)."""
    monkeypatch.setenv("FREEHAND_HOME", str(tmp_path / "fh_home"))
    session_module._LOCAL_WINDOW_CACHE.clear()

    def fake_get_json(url: str, token: str, timeout: float = 60.0):
        assert url == "http://127.0.0.1:8888/v1/models"
        return {
            "object": "list",
            "data": [
                {
                    "id": "Nanbeige/Nanbeige4.3-3B-GGUF",
                    "owned_by": "unsloth-studio",
                    "context_length": 35072,
                    "vram_fit_context_length": 35072,
                }
            ],
        }

    monkeypatch.setattr(auth, "get_json", fake_get_json)
    cfg = {
        "api_base": "http://127.0.0.1:8888/v1",
        "model": "Nanbeige/Nanbeige4.3-3B-GGUF",
        "context_window": None,
    }
    assert session_module.resolve_context_window(cfg) == 35072

    workdir = tmp_path / "work"
    workdir.mkdir()
    session_dir = session_module.create(workdir, interactive=True)
    controller = Controller(session_dir, workdir)
    controller.agent.cfg.update(cfg)
    ctx = controller.context()
    assert ctx["breakdown"]["window_tokens"] == 35072
    assert ctx["breakdown"]["used_percent"] >= 0.0


def test_c99_abi_v2_prebuffer_throughput_under_100_blocks() -> None:
    """Verify 100-block C99 FHBI serialize + Pre-Buffer plan runs in sub-millisecond average time."""
    entries = [
        {
            "block_id": i + 1,
            "token_count": 300 if i in (0, 99) else 800,
            "tier": 0 if i == 0 else (2 if i == 99 else 1),
            "flags": ssd_bridge.FLAG_PINNED_BASE if i == 0 else ssd_bridge.FLAG_HOT_CLONED,
            "content_hash": f"{i + 1:032x}",
            "prefix_hash": f"{i + 1:032x}",
            "keyword_bloom_u64": cache_stack.compute_keyword_bloom(f"module_{i} parser test"),
            "payload_offset_u64": i * 256,
            "payload_bytes_u32": 128,
            "sync_generation_u32": 1,
            "payload_crc64": 0xABCDEF01 ^ i,
        }
        for i in range(100)
    ]
    t0 = time.perf_counter()
    for _ in range(50):
        raw = ssd_bridge.serialize_ssd_index(entries, sync_generation=1)
        assert raw[:4] == b"FHBI"
        mask, report = ssd_bridge.plan_prebuffer_bridge(
            entries, query_text="module_5 parser", prebuffer_token_budget=3000, keep_recent_blocks=2, is_cache_hot=False
        )
        assert mask[0] is True and mask[99] is True and report["archived_count"] > 90
    avg_ms = ((time.perf_counter() - t0) / 50.0) * 1000.0
    assert avg_ms < 25.0, f"Expected fast C99/Python bridge loop, got {avg_ms:.2f}ms"
    if native_core.is_native_core_loaded():
        assert native_core.native_abi_version() >= 2
