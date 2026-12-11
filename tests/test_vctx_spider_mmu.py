"""
File:        tests/test_vctx_spider_mmu.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  Comprehensive offline test suite verifying FreeHand's 3-Layer Virtual Context MMU and C99 ABI v3
  Maximum-Reliability Spider Chain Bridge: bit-for-bit C99 vs Python parity, Maximum-Reliability
  beating shorter weak hops, hard hallucination cutoff pruning, dual-CRC64 tamper rejection,
  hardware-adaptive presets (8GB VRAM -> 32GB -> Multi-GPU/DGX Spark -> 1M Cloud), 2,048-page
  (~1.23M virtual token) scaling benchmark, and zero-tool `freehand vctx` CLI verification.

Role:        offline-vctx-spider-verification
Invariants:  zero real model API calls | zero credentials | deterministic offline execution
VerifiedBy:  pytest -q tests/test_vctx_spider_mmu.py
"""
from __future__ import annotations

import json
from pathlib import Path
import time

from freehand.runtime import native_core, vctx_presets, vctx_spider, vctx_store


def test_c99_abi_v3_and_bloom_parity():
    samples = [
        "def round_threshold_v2(val): return src/freehand/runtime/vctx_spider.py",
        "camelCaseIdentifier + snake_case_fn + path/to/file.c:120 + ordinary prose words",
        "plain natural language sentence without code symbols",
        "",
    ]
    assert native_core.native_abi_version() in (0, 3, 4, 5, 6, 7, 8, 9)
    for text in samples:
        py_sym = vctx_spider.compute_symbol_bloom_py(text)
        c_sym = native_core.compute_symbol_bloom_native(text)
        if c_sym is not None:
            assert c_sym == py_sym
    assert vctx_spider.compute_symbol_bloom_py(samples[0]) != 0
    assert vctx_spider.compute_symbol_bloom_py(samples[2]) == 0


def test_c99_vs_python_fhvc_codec_and_tamper_rejection():
    pages = [
        {
            "page_id": i + 1,
            "token_count": 350 + (i * 17),
            "tier": 0 if i == 0 else 1,
            "flags": vctx_spider.FLAG_PINNED_BASE if i == 0 else vctx_spider.FLAG_L3_SSD,
            "content_hash": f"{i + 1:032x}",
            "keyword_bloom_u64": vctx_spider.compute_keyword_bloom_py(f"module alpha beta turn_{i}"),
            "symbol_bloom_u64": vctx_spider.compute_symbol_bloom_py(f"src/mod_{i % 3}.py fn_alpha_{i % 2}"),
            "payload_offset_u64": i * 512,
            "payload_bytes_u32": 420,
            "last_access_turn": i + 1,
            "payload_crc64": vctx_store.compute_fnv64a_bytes(f"payload-{i}".encode()),
            "spider_target_id": [0, 0, 0, 0],
            "spider_weight_q15": [0, 0, 0, 0],
            "base_importance_q15": 24576 if i == 0 else 16384,
            "sync_generation_u32": 4,
        }
        for i in range(6)
    ]
    wired_py = vctx_spider.wire_spider_web_py(pages, temperature_q15=9830, symbol_weight_q15=22938)
    wired_c = native_core.vctx_wire_spider_web_native(pages, temperature_q15=9830, symbol_weight_q15=22938)
    if wired_c is not None:
        assert wired_c == wired_py

    raw_py = vctx_spider.serialize_vctx_index_py(wired_py, sync_epoch=11)
    raw_c = native_core.vctx_serialize_index_native(wired_py, sync_epoch=11)
    if raw_c is not None:
        assert raw_c == raw_py

    dec_py = vctx_spider.deserialize_vctx_index_py(raw_py)
    assert dec_py is not None
    assert dec_py[1] == 11
    assert dec_py[0] == wired_py
    if raw_c is not None:
        dec_c = native_core.vctx_deserialize_index_native(raw_c)
        assert dec_c is not None
        assert dec_c == dec_py

    # Header bit-flip, payload bit-flip, truncation, and trailing byte must all be rejected.
    bad_hdr = bytearray(raw_py)
    bad_hdr[8] ^= 0x01
    assert vctx_spider.deserialize_vctx_index_py(bytes(bad_hdr)) is None
    if native_core.native_abi_version() >= 3:
        assert native_core.vctx_deserialize_index_native(bytes(bad_hdr)) is None

    bad_body = bytearray(raw_py)
    bad_body[-1] ^= 0x80
    assert vctx_spider.deserialize_vctx_index_py(bytes(bad_body)) is None
    assert vctx_spider.deserialize_vctx_index_py(raw_py[:-4]) is None
    assert vctx_spider.deserialize_vctx_index_py(raw_py + b"\x00") is None
    if native_core.native_abi_version() >= 3:
        assert native_core.vctx_deserialize_index_native(bytes(bad_body)) is None
        assert native_core.vctx_deserialize_index_native(raw_py[:-4]) is None
        assert native_core.vctx_deserialize_index_native(raw_py + b"\x00") is None


def test_max_reliability_path_beats_shorter_weak_shortcut_and_prunes():
    q_sym = vctx_spider.compute_symbol_bloom("round_threshold_v2")
    pages = [
        {
            "page_id": i + 1,
            "token_count": 300,
            "tier": 1,
            "flags": vctx_spider.FLAG_L3_SSD,
            "content_hash": f"{i + 1:032x}",
            "keyword_bloom_u64": 0,
            "symbol_bloom_u64": q_sym if i == 0 else 0,
            "payload_offset_u64": 0,
            "payload_bytes_u32": 100,
            "last_access_turn": i + 1,
            "payload_crc64": 1,
            "spider_target_id": [0, 0, 0, 0],
            "spider_weight_q15": [0, 0, 0, 0],
            "base_importance_q15": 8192,
            "sync_generation_u32": 1,
        }
        for i in range(5)
    ]
    # Page 1 -> 4 direct shortcut is weak (0.40 -> pruned < 0.45); 1 -> 2 -> 3 -> 4 (0.95/hop) wins!
    pages[0]["spider_target_id"] = [2, 4, 5, 0]
    pages[0]["spider_weight_q15"] = [31130, 13107, 6554, 0]
    pages[1]["spider_target_id"] = [3, 0, 0, 0]
    pages[1]["spider_weight_q15"] = [31130, 0, 0, 0]
    pages[2]["spider_target_id"] = [4, 0, 0, 0]
    pages[2]["spider_weight_q15"] = [31130, 0, 0, 0]

    kwargs = dict(
        l1_budget_tokens=1500,
        keep_recent_turns=0,
        max_hops=3,
        min_reliability_q15=14746,  # 0.45 hard cutoff
        hop_decay_q15=31130,        # 0.95 per hop
        temperature_q15=9830,
        symbol_weight_q15=32768,
        query_keyword_bloom_u64=0,
        query_symbol_bloom_u64=q_sym,
    )
    py_mask, py_rel, py_rep = vctx_spider.select_spider_bridge_py(pages, **kwargs)
    assert py_mask == [True, True, True, True, False]
    assert py_rel[3] > 14746
    assert py_rel[4] == 0
    assert py_rep["pruned_weak_edges"] >= 2

    c_res = native_core.vctx_select_spider_bridge_native(pages, **kwargs)
    if c_res is not None:
        assert c_res == (py_mask, py_rel, py_rep)


def test_hardware_and_model_adaptive_presets():
    # Compact 8GB GPU + 3B model -> Strict cutoff, compact-vram tier.
    small = vctx_presets.resolve_spider_preset(
        "Nanbeige/Nanbeige4.3-3B-GGUF", preset_override="auto", physical_window_tokens=35072
    )
    assert small["effective_preset"] == "strict"
    assert small["hardware_tier"] == "compact-vram"
    assert small["min_reliability_pct"] == 45.0
    assert 20000 <= small["l1_budget_tokens"] <= 35072

    # 32GB Workstation GPU -> Balanced cutoff, workstation-gpu tier.
    gpu32 = vctx_presets.resolve_spider_preset(
        "qwen3-32b", preset_override="auto", physical_window_tokens=131072
    )
    assert gpu32["effective_preset"] == "balanced"
    assert gpu32["hardware_tier"] == "workstation-gpu"
    assert gpu32["l1_budget_tokens"] > 90000

    # Multi-GPU / NVIDIA DGX Spark / Frontier 1M window -> ultra-1m-frontier tier, >700K L1 budget.
    frontier_1m = vctx_presets.resolve_spider_preset(
        "claude-opus-5-5", preset_override="auto", physical_window_tokens=1_000_000
    )
    assert frontier_1m["effective_preset"] == "balanced"
    assert frontier_1m["hardware_tier"] == "ultra-1m-frontier"
    assert frontier_1m["l1_budget_tokens"] >= 750_000


def test_2048_page_1_2m_virtual_token_scaling_and_zero_write_amp(tmp_path: Path):
    q_sym = vctx_spider.compute_symbol_bloom("kernel_kv_bridge_v3")
    pages = [
        {
            "page_id": i + 1,
            "token_count": 600,
            "tier": 0 if i == 0 else 1,
            "flags": vctx_spider.FLAG_PINNED_BASE if i == 0 else vctx_spider.FLAG_L3_SSD,
            "content_hash": f"{i + 1:032x}",
            "keyword_bloom_u64": 0,
            "symbol_bloom_u64": q_sym if i == 1200 else 0,
            "payload_offset_u64": 0,
            "payload_bytes_u32": 100,
            "last_access_turn": i + 1,
            "payload_crc64": 1,
            "spider_target_id": [0, 0, 0, 0],
            "spider_weight_q15": [0, 0, 0, 0],
            "base_importance_q15": 8192,
            "sync_generation_u32": 1,
        }
        for i in range(2048)
    ]
    t0 = time.perf_counter()
    res = native_core.vctx_select_spider_bridge_native(
        pages,
        l1_budget_tokens=32000,
        keep_recent_turns=8,
        max_hops=3,
        min_reliability_q15=14746,
        hop_decay_q15=27853,
        temperature_q15=9830,
        symbol_weight_q15=32768,
        query_keyword_bloom_u64=0,
        query_symbol_bloom_u64=q_sym,
    )
    elapsed_ms = (time.perf_counter() - t0) * 1000.0
    if res is not None:
        mask, _rel, rep = res
        assert rep["virtual_total_tokens"] == 1_228_800
        assert mask[0] is True and mask[1200] is True and mask[2047] is True
        assert rep["saved_percent"] >= 95.0
        assert elapsed_ms < 500.0

    # End-to-end L3 store sync, zero write amplification on repeat sync, and O(1) verified page-in.
    msgs = [
        {"role": "system", "content": "System instructions for FreeHand."},
        {"role": "user", "content": "Inspect src/freehand/runtime/vctx_spider.py and kernel_kv_bridge_v3"},
        {"role": "assistant", "content": "Checked kernel_kv_bridge_v3 inside src/freehand/runtime/vctx_spider.py"},
        {"role": "user", "content": "Now update unrelated README footer"},
    ]
    first = vctx_spider.sync_virtual_pages(
        tmp_path, msgs, model_name="Nanbeige/Nanbeige4.3-3B-GGUF", physical_window_tokens=35072
    )
    assert first["page_count"] == 4
    assert first["new_pages_written"] == 4
    dat_size_1 = vctx_store.vctx_data_path(tmp_path).stat().st_size

    second = vctx_spider.sync_virtual_pages(
        tmp_path, msgs, model_name="Nanbeige/Nanbeige4.3-3B-GGUF", physical_window_tokens=35072
    )
    assert second["new_pages_written"] == 0
    assert vctx_store.vctx_data_path(tmp_path).stat().st_size == dat_size_1

    paged = vctx_spider.read_virtual_page(tmp_path, 2)
    assert paged is not None
    assert paged["message"]["content"] == msgs[1]["content"]


def test_vctx_cli_status_spider_and_pagein(tmp_path: Path, monkeypatch, capsys):
    from freehand import cli

    session_dir = tmp_path / "sess_vctx_test"
    session_dir.mkdir(parents=True)
    (session_dir / "config.json").write_text(
        json.dumps({"model": "Nanbeige/Nanbeige4.3-3B-GGUF", "context_window": 35072}), encoding="utf-8"
    )
    msgs = [
        {"role": "system", "content": "Base system prompt."},
        {"role": "user", "content": "Debug freehand_vctx_solve_reliable_paths in desktop/native/core/"},
        {"role": "assistant", "content": "Verified freehand_vctx_solve_reliable_paths Q15 saturation."},
    ]
    vctx_spider.sync_virtual_pages(
        session_dir, msgs, model_name="Nanbeige/Nanbeige4.3-3B-GGUF", physical_window_tokens=35072
    )
    monkeypatch.setenv("FREEHAND_SESSION", str(session_dir))

    assert cli.main(["vctx", "--json", "status"]) == 0
    status_out = json.loads(capsys.readouterr().out)
    assert status_out["page_count"] == 3
    assert status_out["virtual_tokens"] > 0

    assert cli.main(["vctx", "--json", "spider", "freehand_vctx_solve_reliable_paths"]) == 0
    spider_out = json.loads(capsys.readouterr().out)
    assert spider_out["preset"] == "strict"
    assert 2 in spider_out["staged_page_ids"]

    assert cli.main(["vctx", "pagein", "2"]) == 0
    page_msg = json.loads(capsys.readouterr().out)
    assert "freehand_vctx_solve_reliable_paths" in page_msg["content"]


def test_preturn_context_defaults_propagate_to_new_session_and_ui_wiring(tmp_path: Path, monkeypatch):
    from freehand import session as session_module

    monkeypatch.setenv("FREEHAND_HOME", str(tmp_path / "fh_home"))
    session_module.save_setting("prompt_mode", "compact_agent")
    session_module.save_setting("spider_preset", "strict")
    session_module.save_setting("effective_context_pct", 50)
    session_module.save_setting("cache_ttl", "1h")
    session_module.save_setting("keep_reasoning_items", False)

    workdir = tmp_path / "proj"
    workdir.mkdir()
    cfg = session_module.new_config(workdir, interactive=True)
    assert cfg["prompt_mode"] == "compact_agent"
    assert cfg["spider_preset"] == "strict"
    assert cfg["effective_context_pct"] == 50
    assert cfg["cache_ttl"] == "1h"
    assert cfg["keep_reasoning_items"] is False

    # Verify C99 keyword Bloom parity and zero broken api("POST", ...) calls in workbench.js.
    sample = "src/freehand/runtime/vctx_spider.py round_threshold_v2"
    assert vctx_spider.compute_keyword_bloom(sample) == vctx_spider.compute_keyword_bloom_py(sample)
    wb_js = Path("src/freehand/web/workbench.js").read_text(encoding="utf-8")
    assert 'api("POST"' not in wb_js
    assert 'context: "context"' in wb_js

    # Verify live C99 BSS canary/health export, L3 dual-CRC64 verify_virtual_store, and granular overrides.
    health = native_core.vctx_health_status_native()
    assert health["max_pages"] == 4096
    assert health["record_bytes"] == 104
    assert health["bss_canaries_ok"] is True
    assert health["max_hops"] == 3

    sess_dir = tmp_path / "verify_sess"
    sess_dir.mkdir()
    msgs = [
        {"role": "system", "content": "Base rules."},
        {"role": "user", "content": "Check freehand_abi_vctx_health_status in desktop/native/core/"},
    ]
    vctx_spider.sync_virtual_pages(sess_dir, msgs, model_name="Nanbeige/Nanbeige4.3-3B-GGUF", physical_window_tokens=35072)
    verified = vctx_spider.verify_virtual_store(sess_dir)
    assert verified["ok"] is True
    assert verified["index_crc_ok"] is True
    assert verified["pages_checked"] == 2
    assert verified["pages_corrupt"] == 0

    custom_plan = vctx_spider.select_spider_bridge(
        sess_dir,
        query_text="freehand_abi_vctx_health_status",
        min_reliability_pct_override=60.0,
        max_hops_override=1,
        symbol_weight_pct_override=80.0,
    )
    assert custom_plan["preset"]["max_hops"] == 1
    assert abs(custom_plan["preset"]["min_reliability_pct"] - 60.0) <= 0.2
    assert abs(custom_plan["preset"]["symbol_weight_pct"] - 80.0) <= 0.2


def test_six_tier_model_size_override_templates_validate_and_lookup():
    from freehand.runtime import compaction

    assert len(vctx_presets.MODEL_SIZE_TEMPLATES) >= 6
    tier_ids = [t["id"] for t in vctx_presets.MODEL_SIZE_TEMPLATES]
    assert tier_ids == [
        "ultra_1b", "compact_3b_8b", "moe_8gb_32k", "mid_14b_32b", "large_70b_128b", "frontier_200k", "extreme_1m"
    ]
    overrides_map = {t["example_key"]: t["override"] for t in vctx_presets.MODEL_SIZE_TEMPLATES}
    validated = compaction.validate({"enabled": True, "model_overrides": overrides_map})
    assert len(validated["model_overrides"]) == len(vctx_presets.MODEL_SIZE_TEMPLATES)

    cfg_1b = {
        "provider": "openai-chat",
        "model": "qwen2.5-1.5b-instruct",
        "compaction": validated,
    }
    ovr_1b = vctx_presets.lookup_model_override(cfg_1b)
    assert ovr_1b["spider_preset"] == "strict"
    assert ovr_1b["min_reliability_pct"] == 60
    assert ovr_1b["max_hops"] == 1
    assert ovr_1b["prompt_mode"] == "direct_chat"

    cfg_1m = {
        "provider": "openai-responses",
        "model": "gpt-6.2-astra",
        "compaction": validated,
    }
    ovr_1m = vctx_presets.lookup_model_override(cfg_1m)
    assert ovr_1m["l1_budget_tokens"] == 780000
    assert ovr_1m["spider_preset"] == "deep"



