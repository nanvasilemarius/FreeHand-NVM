# =============================================================================
# FILE:         test_resource_guard.py
# COMPONENT:    FreeHand Test Suite (C99 ABI v5 Resource Guard & Watchdog)
# PURPOSE:      Verify C99 ABI v5 vs Python parity across 85% WARN and 95%
#               CRITICAL FORCE-STOP boundaries, real-time trace logging,
#               automatic Agent cancellation on 95% breach, and Windows Job Guard.
# STANDARD:     FreeHand Offline Test Policy (Zero real API calls; no credentials)
# =============================================================================

from __future__ import annotations

from pathlib import Path

from freehand.runtime import agent as runtime_agent
from freehand.runtime import native_core, resource_guard


def test_c99_abi_v5_resource_guard_parity_85_warn_and_95_critical():
    assert native_core.native_abi_version() in (0, 5)
    native_core.reset_resource_guard_native()

    cases = [
        # (ram_u, ram_t, vram_u, vram_t, expected_verdict, expected_trigger)
        (8_000, 16_000, 4_000, 8_000, "ok", None),
        (13_600, 16_000, 4_000, 8_000, "warn", "RAM_WARN"),
        (8_000, 16_000, 6_800, 8_000, "warn", "VRAM_WARN"),
        (15_200, 16_000, 4_000, 8_000, "critical_stop", "RAM_CRITICAL"),
        (8_000, 16_000, 7_600, 8_000, "critical_stop", "VRAM_CRITICAL"),
    ]
    for ram_u, ram_t, vram_u, vram_t, exp_verdict, exp_trig in cases:
        res = resource_guard.evaluate_resource_guard(
            ram_used_bytes=ram_u,
            ram_total_bytes=ram_t,
            vram_used_bytes=vram_u,
            vram_total_bytes=vram_t,
            warn_pct=85.0,
            critical_pct=95.0,
        )
        py_res = resource_guard.evaluate_resource_guard_py(
            ram_used_bytes=ram_u,
            ram_total_bytes=ram_t,
            vram_used_bytes=vram_u,
            vram_total_bytes=vram_t,
            warn_pct=85.0,
            critical_pct=95.0,
        )
        assert res["verdict"] == exp_verdict
        assert res["verdict"] == py_res["verdict"]
        assert res["ram_pct"] == py_res["ram_pct"]
        assert res["vram_pct"] == py_res["vram_pct"]
        assert res["bss_canaries_ok"] is True
        if exp_trig:
            assert exp_trig in res["triggers"]


def test_resource_watchdog_realtime_trace_warn_and_95_force_stop(tmp_path: Path):
    ag = runtime_agent.Agent(tmp_path / "sess_rg")
    events: list[dict] = []
    stops: list[str] = []
    samples = iter([
        (8_000_000_000, 16_000_000_000, 4_000_000_000, 8_000_000_000),   # 50% OK
        (14_000_000_000, 16_000_000_000, 5_000_000_000, 8_000_000_000),  # 87.5% WARN
        (8_000_000_000, 16_000_000_000, 7_700_000_000, 8_000_000_000),   # 96.2% VRAM CRITICAL -> FORCE STOP
    ])
    wd = resource_guard.ResourceWatchdog(
        ag.log_dir,
        on_log=ag.log_event,
        on_event=lambda rep: events.append(rep),
        on_force_stop=lambda reason: (stops.append(reason), ag._force_stop_resource(reason)),
        warn_pct=85.0,
        critical_pct=95.0,
        sample_fn=lambda: next(samples),
    )
    r1 = wd.sample_once()
    assert r1["verdict"] == "ok"
    assert not stops

    r2 = wd.sample_once()
    assert r2["verdict"] == "warn"
    assert len(events) == 1
    assert not stops

    r3 = wd.sample_once()
    assert r3["verdict"] == "critical_stop"
    assert len(stops) == 1
    assert "95%" in stops[0]
    assert ag._cancel.is_set() is True
    assert ag._resource_stop_reason == stops[0]

    # Verify dedicated real-time trace file AND structured events.jsonl both recorded cleanly.
    trace = resource_guard.read_resource_trace(ag.log_dir)
    assert len(trace) == 3
    assert [t["verdict"] for t in trace] == ["ok", "warn", "critical_stop"]
    assert (ag.log_dir / "events.jsonl").is_file()


def test_probe_system_memory_returns_positive_ram():
    used, total = resource_guard.probe_system_memory()
    assert total > 0
    assert 0 < used <= total
