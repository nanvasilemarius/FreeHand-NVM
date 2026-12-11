"""Regression tests for MFlashKV-inspired C99 ABI v7 Flash-IO & L1/L2/L3 sync integrity."""
from __future__ import annotations

import json
from pathlib import Path

from freehand.runtime import flash_io, native_core, ssd_bridge, vctx_spider, vctx_store


def test_flash_io_c99_vs_python_bit_for_bit_parity():
    """C99 ABI v7 freehand_flash_plan_waves must match Python fallback bit-for-bit."""
    reqs = [
        {"request_id": 10, "priority_class": flash_io.QOS_LOW, "file_offset_u64": 2048, "payload_bytes_u32": 512},
        {"request_id": 11, "priority_class": flash_io.QOS_HIGH, "file_offset_u64": 0, "payload_bytes_u32": 512},
        {"request_id": 12, "priority_class": flash_io.QOS_HIGH, "file_offset_u64": 512, "payload_bytes_u32": 512},
        {"request_id": 13, "priority_class": flash_io.QOS_HIGH, "file_offset_u64": 99999, "payload_bytes_u32": 512},
        {"request_id": 14, "priority_class": flash_io.QOS_LOW, "file_offset_u64": 2560, "payload_bytes_u32": 512},
        {"request_id": 15, "priority_class": flash_io.QOS_LOW, "file_offset_u64": -16, "payload_bytes_u32": 64},
    ]
    for policy in (flash_io.POLICY_FUSED, flash_io.POLICY_PIPELINED):
        py_ord, py_ext, py_st, py_rep = flash_io.plan_flash_waves_py(
            reqs,
            file_size_u64=8192,
            operation=flash_io.OP_VERIFY,
            read_policy=policy,
            wave_depth=2,
            wrr_enabled=True,
            wrr_high_credits=2,
            wrr_low_credits=1,
            coalesce_gap_bytes=512,
            max_extent_bytes=65536,
        )
        assert py_rep["valid_requests"] == 4
        assert py_rep["rejected_requests"] == 2
        assert py_st[3]["code"] == flash_io.CODE_BOUNDS_ERR
        assert py_st[5]["code"] == flash_io.CODE_BOUNDS_ERR
        if policy == flash_io.POLICY_FUSED:
            assert py_rep["extent_count"] == 2
            assert py_rep["coalesced_requests"] == 2
        else:
            assert py_rep["extent_count"] == 4
            assert py_rep["coalesced_requests"] == 0

        if native_core.native_abi_version() >= 7:
            c_res = native_core.flash_plan_waves_native(
                reqs,
                file_size_u64=8192,
                operation=flash_io.OP_VERIFY,
                read_policy=policy,
                wave_depth=2,
                wrr_enabled=True,
                wrr_high_credits=2,
                wrr_low_credits=1,
                coalesce_gap_bytes=512,
                max_extent_bytes=65536,
            )
            assert c_res is not None
            c_ord, c_ext, c_st, c_rep = c_res
            assert c_ord == py_ord
            assert c_ext == py_ext
            assert c_st == py_st
            for key in (
                "total_requests", "valid_requests", "rejected_requests",
                "wave_count", "extent_count", "high_priority_count",
                "low_priority_count", "coalesced_requests", "total_payload_bytes",
                "total_extent_bytes", "qos_feature_word",
            ):
                assert c_rep[key] == py_rep[key], f"Mismatch on {key}"
            assert c_rep["bss_canaries_ok"] is True


def test_flash_io_range_overflow_and_bounds():
    """Overflow-checked range validation rejects wraparound, zero-length, and >16MiB payloads."""
    assert flash_io.validate_range(0, 4096, 4096) is True
    assert flash_io.validate_range(4096, 1, 4096) is False
    assert flash_io.validate_range(0, 0, 4096) is False
    assert flash_io.validate_range((1 << 64) - 64, 128, (1 << 64) - 1) is False
    assert flash_io.validate_range(-1, 64, 4096) is False
    assert flash_io.validate_range(0, flash_io.FLASH_MAX_PAYLOAD_BYTES + 1, 1 << 30) is False


def test_bug1_bug2_bug4_vctx_and_ssd_bridge_preserve_payloads_blooms_and_pins(tmp_path: Path):
    """Paging out an item to a stub must NEVER overwrite L3 payload pointers, Blooms, tokens, or pins."""
    session_dir = tmp_path / "sess"
    state_dir = session_dir / ".state"
    prompt_text = "System base prompt."
    tools = [{"type": "function", "name": "bash"}]
    bulky_output = "ERROR_TOKEN_ALPHA_9981 " + ("diagnostics_payload_line\n" * 60)
    items = [
        {"role": "user", "content": "Inspect alpha error"},
        {"type": "function_call_output", "call_id": "c1", "output": bulky_output},
        {"role": "assistant", "content": "Investigating now."},
        {"role": "user", "content": "Recent follow up"},
    ]

    # Initial sync of both stores with page #2 user-pinned.
    v_init = vctx_spider.sync_virtual_pages(
        session_dir,
        [{"role": "system", "content": prompt_text}] + items,
        user_pinned_pages={2},
    )
    ssd_bridge.sync_session_blocks(state_dir, prompt_text, tools, items)

    orig_page3 = v_init["pages"][2]
    assert orig_page3["page_id"] == 3
    orig_kw = orig_page3["keyword_bloom_u64"]
    orig_sym = orig_page3["symbol_bloom_u64"]
    orig_off = orig_page3["payload_offset_u64"]
    orig_len = orig_page3["payload_bytes_u32"]
    orig_tok = orig_page3["token_count"]

    # Simulate VCTX page-out replacing item[1] (page #3 / block #3) with an L3 stub.
    items[1]["output"] = "[L3 SSD page #3 paged out · 500 tok · key=deadbeef · run `freehand vctx pagein 3`]"

    # Re-sync BOTH stores WITHOUT passing user_pinned_pages (next turn behavior).
    v_after = vctx_spider.sync_virtual_pages(
        session_dir,
        [{"role": "system", "content": prompt_text}] + items,
    )
    ssd_entries, _ = ssd_bridge.sync_session_blocks(state_dir, prompt_text, tools, items)

    # Bug #1 check: VCTX page #3 keeps original offset, length, Blooms, tokens, and FLAG_PAGED_OUT.
    after_page3 = v_after["pages"][2]
    assert after_page3["payload_offset_u64"] == orig_off
    assert after_page3["payload_bytes_u32"] == orig_len
    assert after_page3["keyword_bloom_u64"] == orig_kw
    assert after_page3["symbol_bloom_u64"] == orig_sym
    assert after_page3["token_count"] == orig_tok
    assert (after_page3["flags"] & vctx_spider.FLAG_PAGED_OUT) != 0
    assert (after_page3["flags"] & vctx_spider.FLAG_L1_GPU) == 0

    # Bug #4 check: User pin on page #2 survived next-turn sync!
    assert (v_after["pages"][1]["flags"] & vctx_spider.FLAG_USER_PINNED) != 0

    # Verbatim restore from VCTX returns the ORIGINAL full output, NOT the stub!
    restored_vctx = vctx_spider.read_virtual_page(session_dir, 3)
    assert restored_vctx is not None
    assert restored_vctx["message"]["output"] == bulky_output

    # Bug #2 check: ssd_bridge recognized `[L3 SSD page #` stub and preserved full payload too!
    blk3 = next(e for e in ssd_entries if e["block_id"] == 3)
    assert (blk3["flags"] & ssd_bridge.FLAG_ARCHIVED_ON_SSD) != 0
    restored_ssd = ssd_bridge.read_block_payload(state_dir, blk3)
    assert isinstance(restored_ssd, dict)
    assert restored_ssd["output"] == bulky_output

    # Spider overview exposes real resident_layer & is_paged_out accurately.
    plan = vctx_spider.select_spider_bridge(session_dir, query_text="ERROR_TOKEN_ALPHA_9981")
    pg3_view = next(p for p in plan["pages"] if p["page_id"] == 3)
    assert pg3_view["is_paged_out"] is True
    assert pg3_view["resident_layer"] == "L3_SSD"
    assert pg3_view["reliability_q15"] > 0


def test_bug5_per_request_fault_isolation_and_ssd_bounds(tmp_path: Path):
    """Corrupting 1 byte in page #2 must isolate ONLY page #2 as CORRUPT_CRC inside a coalesced wave."""
    session_dir = tmp_path / "fault_sess"
    msgs = [
        {"role": "system", "content": "Base system prompt"},
        {"role": "user", "content": "Page two unique content payload"},
        {"role": "assistant", "content": "Page three unique content payload"},
        {"role": "user", "content": "Page four unique content payload"},
    ]
    sync_res = vctx_spider.sync_virtual_pages(session_dir, msgs)
    assert sync_res["page_count"] == 4

    # Clean verify passes with coalesced extents.
    ok_verify = vctx_spider.verify_virtual_store(session_dir)
    assert ok_verify["ok"] is True
    assert ok_verify["pages_checked"] == 4
    assert ok_verify["pages_corrupt"] == 0
    assert ok_verify["flash_io"]["extent_count"] == 1
    assert ok_verify["flash_io"]["coalesced_requests"] == 3

    # Flip 1 byte inside page #2's payload on disk.
    p2 = sync_res["pages"][1]
    dat_file = vctx_store.vctx_data_path(session_dir)
    blob = bytearray(dat_file.read_bytes())
    target_pos = int(p2["payload_offset_u64"]) + 5
    blob[target_pos] ^= 0xFF
    dat_file.write_bytes(bytes(blob))

    bad_verify = vctx_spider.verify_virtual_store(session_dir)
    assert bad_verify["ok"] is False
    assert bad_verify["pages_corrupt"] == 1
    assert bad_verify["corrupt_page_ids"] == [2]
    assert bad_verify["flash_io"]["ok_count"] == 3
    assert bad_verify["flash_io"]["corrupt_crc_count"] == 1

    # Batch read returns healthy payloads for 1, 3, 4 and omits corrupted 2.
    payloads, statuses, _ = vctx_spider.read_virtual_pages_batch(session_dir, [1, 2, 3, 4], high_priority_ids={1})
    assert set(payloads.keys()) == {1, 3, 4}
    st_by_id = {s["request_id"]: s["code"] for s in statuses}
    assert st_by_id[1] == flash_io.CODE_SUCCESS
    assert st_by_id[2] == flash_io.CODE_CORRUPT_CRC
    assert st_by_id[3] == flash_io.CODE_SUCCESS
    assert st_by_id[4] == flash_io.CODE_SUCCESS

    # ssd_bridge.read_block_payload safely rejects out-of-bounds offset/size.
    state_dir = session_dir / ".state"
    ssd_bridge.sync_session_blocks(state_dir, "Base", [], msgs[1:])
    assert ssd_bridge.read_block_payload(state_dir, {
        "payload_offset_u64": 999999999, "payload_bytes_u32": 128, "payload_crc64": 123,
    }) is None
    assert ssd_bridge.read_block_payload(state_dir, {
        "payload_offset_u64": 0, "payload_bytes_u32": flash_io.FLASH_MAX_PAYLOAD_BYTES + 10, "payload_crc64": 123,
    }) is None
    ssd_ver = ssd_bridge.verify_ssd_store(state_dir)
    assert ssd_ver["ok"] is True
    assert ssd_ver["block_count"] == 4


def test_auto_offload_preserves_original_payload_for_pagein(tmp_path: Path):
    """auto_offload_if_needed must keep original bulky tool outputs restorable via read_virtual_page."""
    session_dir = tmp_path / "auto_offload"
    prompt_text = "System prompt."
    bulky = "UNIQUE_STACK_TRACE_XYZ777 " + ("line_data_0123456789\n" * 180)
    items = [
        {"role": "user", "content": "Run test suite"},
        {"type": "function_call_output", "call_id": "c1", "output": bulky},
        {"role": "assistant", "content": "Saw trace"},
        {"type": "function_call_output", "call_id": "c2", "output": bulky + " extra"},
        {"role": "assistant", "content": "Checking more"},
        {"role": "user", "content": "Recent 1"},
        {"role": "assistant", "content": "Recent 2"},
        {"role": "user", "content": "Recent 3"},
        {"role": "assistant", "content": "Recent 4"},
    ]
    res = vctx_spider.auto_offload_if_needed(
        session_dir,
        prompt_text,
        items,
        is_cold=True,
        physical_window_tokens=2048,
        effective_cap_pct=100,
    )
    assert res["triggered"] is True
    assert res["paged_out_items"] >= 1
    # Verify the paged-out item was replaced by a stub in memory, AND L3 still restores the verbatim original!
    assert "[L3 SSD page #3 paged out" in items[1]["output"]
    restored = vctx_spider.read_virtual_page(session_dir, 3)
    assert restored is not None
    assert restored["message"]["output"] == bulky
    # Verify L3 store passes full Flash-IO wave CRC verification.
    ver = vctx_spider.verify_virtual_store(session_dir)
    assert ver["ok"] is True


def test_cli_vctx_verify_command(tmp_path: Path, capsys):
    """freehand vctx verify --json outputs valid Flash-IO wave/extent/canary telemetry."""
    import argparse
    from freehand import cli

    session_dir = tmp_path / "cli_sess"
    session_dir.mkdir(parents=True)
    vctx_spider.sync_virtual_pages(
        session_dir,
        [{"role": "system", "content": "Sys"}, {"role": "user", "content": "Hello Flash-IO"}],
    )
    args = argparse.Namespace(session=str(session_dir), vctx_action="verify", json=True, preset="auto")
    # Monkey-free direct path via FREEHAND_SESSION env.
    import os
    old_env = os.environ.get("FREEHAND_SESSION")
    os.environ["FREEHAND_SESSION"] = str(session_dir)
    args.session = None
    try:
        rc = cli.cmd_vctx(args)
    finally:
        if old_env is None:
            os.environ.pop("FREEHAND_SESSION", None)
        else:
            os.environ["FREEHAND_SESSION"] = old_env
    assert rc == 0
    out = json.loads(capsys.readouterr().out)
    assert out["ok"] is True
    assert out["pages_checked"] == 2
    assert out["flash_io"]["extent_count"] == 1
    assert out["flash_io"]["coalesced_requests"] == 1


def test_c99_abi_v8_profiler_and_timestamped_trace_log(tmp_path: Path):
    """C99 ABI v8 ring buffer drains timestamped JSONL events to log/c99_trace.jsonl and reports profiles."""
    from freehand.runtime import c99_profiler

    session_dir = tmp_path / "trace_sess"
    native_core.trace_reset_native()
    vctx_spider.sync_virtual_pages(
        session_dir,
        [{"role": "system", "content": "Sys"}, {"role": "user", "content": "Trace me"}],
    )
    vctx_spider.verify_virtual_store(session_dir)
    logged_faults: list[str] = []
    res = c99_profiler.drain_and_log_c99_trace(
        session_dir,
        log_event_fn=lambda lvl, sub, msg, **kw: logged_faults.append(f"{lvl}:{sub}:{msg}"),
        phase="unit_test",
    )
    assert res["bss_canaries_ok"] is True
    if native_core.native_abi_version() >= 8:
        assert res["drained_count"] >= 2
        log_file = c99_profiler.trace_log_path(session_dir)
        assert log_file.is_file()
        lines = [json.loads(line) for line in log_file.read_text(encoding="utf-8").splitlines() if line.strip()]
        assert len(lines) >= 2
        assert all("ts_utc" in r and "ts_local" in r and "mono_us" in r and "subsystem" in r for r in lines)
        subsystems_seen = {r["subsystem"] for r in lines}
        assert "flash_io" in subsystems_seen
        prof = c99_profiler.profiler_snapshot(session_dir)
        assert prof["total_calls"] >= 2
        assert prof["bss_canaries_ok"] is True


def test_8k_critical_offload_handles_bulky_function_call_on_turn_2(tmp_path: Path):
    """Under 8K critical pressure with only 4 items, bulky function_call arguments offload as valid JSON."""
    session_dir = tmp_path / "tight_8k"
    huge_script = "print('hello_cube')\n" * 400
    orig_args = json.dumps({"command": f"cat << 'EOF' > cube.py\n{huge_script}\nEOF"})
    items = [
        {"role": "user", "content": "Build ASCII cube"},
        {"type": "function_call", "call_id": "c1", "name": "bash", "arguments": orig_args},
        {"type": "function_call_output", "call_id": "c1", "output": "ok"},
        {"role": "assistant", "content": "Created cube.py."},
    ]
    res = vctx_spider.auto_offload_if_needed(
        session_dir,
        "Compact system prompt.",
        items,
        is_cold=False,
        physical_window_tokens=2048,
        effective_cap_pct=50,
    )
    assert res["triggered"] is True
    assert res["paged_out_items"] >= 1
    # Replaced function_call arguments MUST stay valid JSON on the wire!
    parsed_stub = json.loads(items[1]["arguments"])
    assert parsed_stub["_l3_offloaded_page"] == 3
    # Verbatim original function_call is still intact on L3 SSD!
    restored = vctx_spider.read_virtual_page(session_dir, 3)
    assert restored is not None
    assert restored["message"]["arguments"] == orig_args
    # Flash-IO write stats recorded the batched append.
    fio_snap = flash_io.flash_io_status_snapshot()
    assert fio_snap["write_stats"]["append_payloads"] >= 1
    assert fio_snap["write_stats"]["append_bytes_written"] > 0


def test_hot_cache_hysteresis_prevents_tiny_per_turn_thrashing(tmp_path: Path):
    """While KV cache is HOT and physical load < 85%, tiny (<2000 char) offloads must defer."""
    session_dir = tmp_path / "hysteresis_sess"
    small_out = "grep_match_line_12345\n" * 18  # ~400 chars (<2000 char hysteresis floor)
    items = [
        {"role": "user", "content": "Inspect app " + ("context_payload_token " * 700)},
        {"type": "function_call_output", "call_id": "c1", "output": small_out},
        {"role": "assistant", "content": "Checking lines."},
        {"role": "user", "content": "Continue."},
    ]
    res = vctx_spider.auto_offload_if_needed(
        session_dir,
        "Compact system prompt.",
        items,
        is_cold=False,
        physical_window_tokens=8192,
        effective_cap_pct=50,
    )
    assert res["triggered"] is False
    assert res["reason"] == "hot_cache_hysteresis_deferred"
    # Original output remains untouched so Strata keeps 95-98% KV cache reuse!
    assert items[1]["output"] == small_out


def test_c99_abi_v9_auto_calibration_parity_and_safeguards():
    """Verify C99 ABI v9 calibration matches Python fallback and fixes zero headroom / oversized 1M windows."""
    kwargs = dict(
        window_tokens=1_048_576,
        effective_cap_percent=50,
        explicit_l1_budget=0,
        requested_threshold=0,
        requested_reserve=0,
        requested_keep_recent=0,
        ram_total_bytes=16 * 1073741824,
        vram_total_bytes=8 * 1073741824,
        is_compact_model=False,
    )
    native_cal = native_core.calibrate_auto_profile_native(**kwargs)
    py_cal = native_core._calibrate_auto_profile_python(**kwargs)
    if native_core.native_abi_version() >= 9:
        assert native_cal["engine"] == "c99-native"
    for field in (
        "safeguard_flags",
        "effective_window_tokens",
        "hardware_safe_window_tokens",
        "synced_l1_budget_tokens",
        "synced_reserve_tokens",
        "synced_threshold_tokens",
        "synced_keep_recent_tokens",
        "recommended_effective_cap_pct",
        "recommended_spider_preset",
    ):
        assert native_cal[field] == py_cal[field], f"Mismatch on {field}: {native_cal} vs {py_cal}"
    assert native_cal["hardware_safe_window_tokens"] == 32768
    assert "vram_window_oversized" in native_cal["safeguards"]
    assert "zero_headroom_fixed" in native_cal["safeguards"]
    assert "zero_keep_recent_fixed" in native_cal["safeguards"]
    assert native_cal["synced_reserve_tokens"] >= 1024
    assert 512 <= native_cal["synced_keep_recent_tokens"] < native_cal["synced_threshold_tokens"]

    # Explicit 32k budget on 32k window must stay 32k (never snap back to 0/Auto).
    cal_32k = native_core.calibrate_auto_profile_native(
        window_tokens=32768,
        effective_cap_percent=50,
        explicit_l1_budget=32768,
        requested_reserve=4096,
        requested_keep_recent=60000,
        ram_total_bytes=16 * 1073741824,
        vram_total_bytes=8 * 1073741824,
    )
    assert cal_32k["synced_l1_budget_tokens"] == 32768
    assert "keep_recent_clamped" in cal_32k["safeguards"]
    assert cal_32k["synced_keep_recent_tokens"] < cal_32k["synced_threshold_tokens"]


def test_resource_guard_warn_below_crit_safeguard():
    """Overriding RAM Warn % above Auto RAM Stop % must never invert warn >= stop."""
    native_core.reset_resource_guard_native()
    rep = native_core.evaluate_resource_guard_native(
        ram_used_bytes=8 * 1073741824,
        ram_total_bytes=16 * 1073741824,
        ram_warn_pct=96.0,
        ram_critical_pct=0.0,
    )
    if rep is not None:
        assert rep["eff_ram_warn_pct"] < rep["eff_ram_critical_pct"]


def test_compaction_and_spider_honor_effective_context_pct():
    """Verify compaction.threshold() and vctx_presets.resolve_spider_preset() honor effective_context_pct."""
    from freehand.runtime import compaction, vctx_presets

    cfg_full = {"context_window": 65536, "effective_context_pct": 100, "compaction": {"reserve_tokens": 4096}}
    cfg_half = {"context_window": 65536, "effective_context_pct": 50, "compaction": {"reserve_tokens": 4096}}
    assert compaction.threshold(cfg_full, compaction.settings(cfg_full)) == 65536 - 4096
    assert compaction.threshold(cfg_half, compaction.settings(cfg_half)) == 32768 - 4096

    pr_full = vctx_presets.resolve_spider_preset("qwen4-35b", physical_window_tokens=65536, effective_context_pct=100)
    pr_half = vctx_presets.resolve_spider_preset("qwen4-35b", physical_window_tokens=65536, effective_context_pct=50)
    assert pr_half["l1_budget_tokens"] < pr_full["l1_budget_tokens"]
    assert any(t["id"] == "moe_8gb_32k" for t in vctx_presets.MODEL_SIZE_TEMPLATES)


def test_workbench_persists_32k_budget_and_auto_calibrates(tmp_path, monkeypatch):
    """Selecting 32k prebuffer_budget_tokens and running auto-calibrate must persist cleanly."""
    from types import SimpleNamespace
    from freehand import session as session_mod, workbench as wb_mod

    monkeypatch.setenv("FREEHAND_HOME", str(tmp_path / "home"))
    hub = SimpleNamespace(sessions={}, workdir=tmp_path)
    wb = wb_mod.Workbench(hub)
    res_set = wb.post("context-defaults", {"key": "prebuffer_budget_tokens", "value": 32768})
    assert res_set["ok"] is True
    assert session_mod.load_settings().get("prebuffer_budget_tokens") == 32768

    res_cal = wb.post("auto-calibrate-context", {"window_tokens": 32768, "prebuffer_budget_tokens": 32768, "apply": True})
    assert res_cal["ok"] is True
    saved = session_mod.load_settings()
    assert saved["prebuffer_budget_tokens"] == 32768
    assert saved["compaction"]["reserve_tokens"] >= 1024
    assert saved["compaction"]["keep_recent_tokens"] >= 512
    assert saved["effective_context_pct"] in (40, 50)
    assert saved["auto_vctx_offload"] is True
    assert saved["keep_reasoning_items"] is True

    # Resource config warn >= crit safeguard on backend too.
    res_rg = wb.post("resource-config", {"resource_warn_pct": 95.0, "resource_critical_pct": 90.0})
    assert res_rg["updated"]["resource_warn_pct"] < res_rg["updated"]["resource_critical_pct"]


def test_context_panel_i18n_completeness_and_manual_tooltips():
    """Verify all 15 non-English locales translate Context panel keys, guides, and manual button tooltips."""
    import shutil
    import subprocess

    repo_root = Path(__file__).resolve().parent.parent
    wb_js = (repo_root / "src" / "freehand" / "web" / "workbench.js").read_text(encoding="utf-8")
    app_js = (repo_root / "src" / "freehand" / "web" / "app.js").read_text(encoding="utf-8")
    assert "maskBtn.title =" in wb_js
    assert "pruneBtn.title =" in wb_js
    assert "handoffBtn.title =" in wb_js
    assert "Manual context actions guide" in wb_js
    assert "Local energy & electricity cost estimator" in wb_js
    assert "Custom Fork Build (FreeHand-NVM)" in wb_js
    assert "desktop?.checkUpdates" not in wb_js
    assert "window.freehandTranslate" in app_js

    node_bin = shutil.which("node")
    if not node_bin:
        return
    check_js = r"""
const fs = require('fs');
const vm = require('vm');
const code = fs.readFileSync('src/freehand/web/i18n.js', 'utf8');
const ctx = {
  window: {},
  document: { documentElement: {}, body: {}, querySelectorAll: () => [], createTreeWalker: () => ({ nextNode: () => false }) },
  MutationObserver: class { observe() {} },
  NodeFilter: { SHOW_TEXT: 4 },
  requestAnimationFrame: () => {},
};
vm.runInNewContext(code, ctx);
const locales = ['zh','de','fr','es','it','pt','nl','pl','ro','el','sv','ja','id','hi','ar'];
const keys = [
  'Mask older observations', 'Prune bulky tool outputs', 'Copy handoff brief',
  'Manual context actions', 'Manual context actions guide', 'Apply to', 'New conversations',
  'This conversation and new ones', 'Tool outputs', 'SSD Block Grid → Pre-Buffer Bridge → GPU',
  'Cutoff: Preset', 'Hops: Preset', 'Symbol: Preset',
  'How it works', 'Range & Recommended', 'Influences', 'What to expect',
  'Auto-Calibration & Safeguards', 'Auto-Calibrate with Safeguards',
  'Used / Window', 'Prefix cache', 'Mask break-even', '0 turns (cold)',
  'Applied C99 safeguarded auto-calibration across Context, Spider, Resource Guard, and Summary.',
  'Local energy & electricity cost estimator', 'Self-Producer (Solar / Battery)',
  'Grid Tariff (Latest 1–5 bills)', 'Latest 1–5 electricity bills (Amount & kWh)',
  'Custom Fork Build (FreeHand-NVM)', 'Manual Git updates',
  'Replaces raw tool outputs older than the 6 newest turns (>400 chars) with compact 1-line pointers. Full logs remain saved in log/outputs/. Best run when cache is COLD.',
  'Truncates oversized historical tool outputs above 4,000 characters while keeping the 4 newest turns intact. Reduces L1 prompt pressure without deleting recent context.',
  'Generates and copies a structured Markdown checkpoint (goal, modified files, focus, next steps) to paste into a fresh conversation with $0 KV cache impact.',
  'Samples host RAM, GPU VRAM, and OS Commit every ~1s in C99 with dual 128-bit BSS canaries. Stops runaway turns only after sustained critical ticks.',
  'Controls Turn-1 prompt size, active working-window cap, prefix cache TTL, and L2 Spider reliability filtering.',
  'Stages Block #1, pinned tiles, keyword matches, and recent blocks into GPU L1 while archiving unselected blocks verbatim on SSD (FHBI v1 + CRC64).',
  'Computes Q15 fixed-point Dual-Bloom causal reliability paths in C99, pruning weak hallucination edges below cutoff before staging top branches into L1.',
  'Three opt-in tools: Mask replaces old >400-char outputs (keeps last 6 turns); Prune trims >4,000-char outputs (keeps last 4 turns); Handoff copies a Markdown checkpoint.',
  'Summarizes older turns when active tokens reach Start at (respecting Effective cap), archiving the full original transcript untouched.',
  'Headroom is 0 tokens — replies can hit Max tokens before compaction fires. Set Headroom >= 1,024 (recommended: {REC} tok).',
];
const missing = [];
for (const lc of locales) {
  ctx.window.freehandLanguage(lc);
  for (const k of keys) {
    const out = ctx.window.freehandTranslate(k);
    if (!out || out === k) missing.push(`${lc}: ${k}`);
  }
}
if (missing.length) {
  console.error(missing.join('\n'));
  process.exit(1);
}
"""
    proc = subprocess.run([node_bin, "-e", check_js], cwd=str(repo_root), capture_output=True, text=True)
    assert proc.returncode == 0, f"Missing i18n keys:\n{proc.stderr}"
