# =============================================================================
# FILE:         test_resource_guard.py
# COMPONENT:    FreeHand Test Suite (C99 ABI v6 Resource Guard & Token Estimator)
# PURPOSE:      Verify C99 ABI v6 vs Python parity across all 4 RAM tiers and
#               5 GPU VRAM tiers (8 GB DDR3 / 4 GB VRAM / CPU-only up to 64 GB
#               DDR5 / 24-128 GB VRAM), combined WDDM freeze detection, 3-tick
#               sustained debounce, real-time trace logging, and C99 BPE-aware
#               UTF-8/code/base64 token estimation.
# STANDARD:     FreeHand Offline Test Policy (Zero real API calls; no credentials)
# =============================================================================

from __future__ import annotations

from pathlib import Path

from freehand.runtime import agent as runtime_agent
from freehand.runtime import native_core, resource_guard

GIB = 1024 * 1024 * 1024


def test_c99_abi_v6_hardware_adaptive_auto_calibration_across_all_tiers():
    assert native_core.native_abi_version() in (0, 6, 7, 8, 9)

    # (ram_gb, vram_gb, exp_ram_w, exp_ram_c, exp_vram_w, exp_vram_c, exp_deb)
    tier_matrix = [
        (8, 0, 78.0, 90.0, 0.0, 0.0, 2),      # 8 GB DDR3 CPU-only laptop
        (8, 4, 78.0, 90.0, 85.0, 97.0, 2),    # 8 GB DDR3 + 4 GB entry GPU
        (16, 8, 85.0, 95.0, 90.0, 99.0, 3),   # 16 GB + 8 GB mid GPU (e.g. RTX 3060 Ti)
        (32, 16, 88.0, 96.0, 92.0, 99.0, 3),  # 32 GB + 16 GB pro GPU
        (64, 24, 90.0, 97.0, 92.0, 99.0, 3),  # 64 GB DDR5 + 24 GB GPU
        (128, 64, 90.0, 97.0, 94.0, 99.5, 4), # 128 GB DDR5 + multi-GPU / Spark
    ]
    for ram_gb, vram_gb, exp_rw, exp_rc, exp_vw, exp_vc, exp_deb in tier_matrix:
        resource_guard.reset_resource_guard()
        kwargs = dict(
            ram_used_bytes=int(ram_gb * GIB * 0.50),
            ram_total_bytes=ram_gb * GIB,
            vram_used_bytes=int(vram_gb * GIB * 0.50) if vram_gb else 0,
            vram_total_bytes=vram_gb * GIB,
        )
        res = resource_guard.evaluate_resource_guard(**kwargs)
        resource_guard.reset_resource_guard()
        py_res = resource_guard.evaluate_resource_guard_py(**kwargs)
        assert res["verdict"] == "ok" == py_res["verdict"]
        assert res["eff_ram_warn_pct"] == exp_rw == py_res["eff_ram_warn_pct"]
        assert res["eff_ram_critical_pct"] == exp_rc == py_res["eff_ram_critical_pct"]
        assert res["eff_vram_warn_pct"] == exp_vw == py_res["eff_vram_warn_pct"]
        assert res["eff_vram_critical_pct"] == exp_vc == py_res["eff_vram_critical_pct"]
        assert res["eff_debounce_ticks"] == exp_deb == py_res["eff_debounce_ticks"]
        assert res["bss_canaries_ok"] is True


def test_preallocated_vram_warns_only_and_combined_wddm_debounces_3_ticks(tmp_path: Path):
    """97.4% pre-allocated VRAM with 68% RAM must WARN only; combined 97.4% VRAM + 86% RAM stops after 3 ticks."""
    ag = runtime_agent.Agent(tmp_path / "sess_rg_v6")
    stops: list[str] = []
    events: list[dict] = []
    resource_guard.reset_resource_guard()

    samples = iter([
        # Tick 1: Healthy 16 GB RAM (68%) + pre-allocated 8 GB VRAM (97.4%) -> WARN only (no false stop!)
        (int(16 * GIB * 0.68), 16 * GIB, int(8 * GIB * 0.974), 8 * GIB, int(20 * GIB * 0.60), 20 * GIB),
        # Tick 2: Combined WDDM critical (86% RAM + 97.4% VRAM) tick 1/3 -> debouncing WARN
        (int(16 * GIB * 0.86), 16 * GIB, int(8 * GIB * 0.974), 8 * GIB, int(20 * GIB * 0.70), 20 * GIB),
        # Tick 3: Combined WDDM critical tick 2/3 -> debouncing WARN
        (int(16 * GIB * 0.86), 16 * GIB, int(8 * GIB * 0.974), 8 * GIB, int(20 * GIB * 0.70), 20 * GIB),
        # Tick 4: Combined WDDM critical tick 3/3 -> CRITICAL FORCE STOP!
        (int(16 * GIB * 0.86), 16 * GIB, int(8 * GIB * 0.974), 8 * GIB, int(20 * GIB * 0.70), 20 * GIB),
    ])
    wd = resource_guard.ResourceWatchdog(
        ag.log_dir,
        on_log=ag.log_event,
        on_event=lambda rep: events.append(rep),
        on_force_stop=lambda reason: (stops.append(reason), ag._force_stop_resource(reason)),
        sample_fn=lambda: next(samples),
    )

    r1 = wd.sample_once()
    assert r1["verdict"] == "warn"
    assert "VRAM_WARN" in r1["triggers"]
    assert not stops

    r2 = wd.sample_once()
    assert r2["verdict"] == "warn"
    assert "DEBOUNCING" in r2["triggers"]
    assert r2["consecutive_critical_ticks"] == 1
    assert not stops

    r3 = wd.sample_once()
    assert r3["verdict"] == "warn"
    assert r3["consecutive_critical_ticks"] == 2
    assert not stops

    r4 = wd.sample_once()
    assert r4["verdict"] == "critical_stop"
    assert "COMBINED_WDDM_CRITICAL" in r4["triggers"]
    assert len(stops) == 1
    assert ag._cancel.is_set() is True

    trace = resource_guard.read_resource_trace(ag.log_dir)
    assert len(trace) == 4
    assert [t["verdict"] for t in trace] == ["warn", "warn", "warn", "critical_stop"]


def test_c99_abi_v6_token_estimator_parity_and_base64_immunity():
    samples = [
        "",
        "Hello world, this is a simple English sentence.",
        "def calculate_stats(datasets: list[list[int]]) -> dict[str, float]: return {'avg': sum(x)/len(x)}",
        "中文测试文本与日本語テスト",
        "data:image/png;base64," + ("QUJDREVGR0hJSktMTU5PUFFSU1RVVldYWVo=" * 12),
    ]
    for text in samples:
        py_res = native_core.estimate_tokens_py(text)
        c_res = native_core.estimate_tokens_native(text)
        if c_res is not None:
            assert c_res["estimated_tokens"] == py_res["estimated_tokens"]
            assert c_res["ascii_word_tokens"] == py_res["ascii_word_tokens"]
            assert c_res["code_symbol_tokens"] == py_res["code_symbol_tokens"]
            assert c_res["cjk_multibyte_tokens"] == py_res["cjk_multibyte_tokens"]
            assert c_res["base64_skipped_bytes"] == py_res["base64_skipped_bytes"]
            assert c_res["bss_canaries_ok"] is True
    # Base64 image payload must NOT inflate to thousands of text tokens.
    b64_est = native_core.estimate_tokens(samples[-1])
    assert 85 <= b64_est <= 115


def test_probe_system_memory_full_returns_ram_and_commit():
    r_u, r_t, c_u, c_t = resource_guard.probe_system_memory_full()
    assert r_t > 0
    assert 0 < r_u <= r_t
    assert c_t >= 0 and c_u >= 0


def test_resource_toast_rate_limit_settings_defaults_and_validation(tmp_path, monkeypatch):
    from freehand import session
    from freehand.runtime import agent as _agent
    from freehand.workbench import Workbench, WorkbenchError

    monkeypatch.setattr(session.auth, "home", lambda: tmp_path)
    assert _agent.DEFAULT_CONFIG["resource_toast_enabled"] is True
    assert _agent.DEFAULT_CONFIG["resource_toast_max_count"] == 1
    assert _agent.DEFAULT_CONFIG["resource_toast_window"] == "hour"

    wb = Workbench(hub=None)
    res = wb.post("resource-config", {
        "resource_toast_enabled": False,
        "resource_toast_max_count": 3,
        "resource_toast_window": "8hours",
    })
    assert res["ok"] is True
    assert res["updated"]["resource_toast_enabled"] is False
    assert res["updated"]["resource_toast_max_count"] == 3
    assert res["updated"]["resource_toast_window"] == "8hours"

    status = wb.get("resource-status", {})
    assert status["config"]["resource_toast_enabled"] is False
    assert status["config"]["resource_toast_max_count"] == 3
    assert status["config"]["resource_toast_window"] == "8hours"

    try:
        wb.post("resource-config", {"resource_toast_window": "weekly"})
        raise AssertionError("Expected WorkbenchError for invalid window")
    except WorkbenchError as exc:
        assert "resource_toast_window" in str(exc)

    try:
        wb.post("resource-config", {"resource_toast_max_count": 999})
        raise AssertionError("Expected WorkbenchError for out-of-range max_count")
    except WorkbenchError as exc:
        assert "resource_toast_max_count" in str(exc)


def test_strata_local_preset_registered(tmp_path, monkeypatch):
    from freehand import connections, session

    monkeypatch.setattr(session.auth, "home", lambda: tmp_path)
    presets = {p["id"]: p for p in connections.overview()["presets"]}
    assert "strata" in presets
    strata = presets["strata"]
    assert strata["config"]["api_base"] == "http://127.0.0.1:47831/v1"
    assert strata["config"]["api_key_env"] == "STRATA_API_KEY"
    assert strata["config"]["auth"] == "api_key"


def test_compaction_summary_caps_effort_and_preserves_session_title(tmp_path):
    import json
    from types import SimpleNamespace
    from freehand import session
    from freehand.runtime import compaction

    local_agent = SimpleNamespace(cfg={"api_base": "http://127.0.0.1:47831/v1", "reasoning_effort": "max"})
    cloud_agent = SimpleNamespace(cfg={"api_base": "https://api.openai.com/v1", "reasoning_effort": "max"})
    assert compaction.SummaryRequest(local_agent).cfg["reasoning_effort"] == "none"
    assert compaction.SummaryRequest(cloud_agent).cfg["reasoning_effort"] == "low"

    sdir = tmp_path / "sess"
    sdir.mkdir()
    (sdir / "transcript.json").write_text(json.dumps([
        {"role": "user", "content": compaction.PREFIX + "## Goal\nOld summary" + compaction.SUFFIX},
        {"role": "user", "content": "[harness] turn 3 | context 5,884 / 262,144 tokens"},
        {"role": "user", "content": "Build the Python stats chart"},
    ]), encoding="utf-8")
    assert session.first_user_text(sdir) == "Build the Python stats chart"


def test_undelivered_steer_messages_are_returned_and_inbox_cleared(tmp_path, monkeypatch):
    from freehand import control, session

    monkeypatch.setattr(session.auth, "home", lambda: tmp_path)
    proj = tmp_path / "proj"
    proj.mkdir()
    sdir = session.create(proj, interactive=True, overrides={"provider": "openai-chat", "api_base": "http://127.0.0.1:47831/v1", "auth": "none"})
    c = control.Controller(sdir, proj)
    events: list[dict] = []
    c.emit = lambda ev: events.append(ev)  # type: ignore[method-assign]
    c.turn = lambda text, images: False    # type: ignore[method-assign]
    c.agent.queue_message("use python 3.15 please", [])
    c.waiting.append({"id": "q1", "text": "use python 3.15 please", "mode": "steer", "images": []})
    c.queued.append("use python 3.15 please")
    c.work("initial prompt", [])
    returned = [e for e in events if e.get("type") == "returned"]
    assert returned and "use python 3.15 please" in returned[0]["texts"]
    assert c.agent.take_pending() == []
    assert c.waiting == [] and c.queued == []
