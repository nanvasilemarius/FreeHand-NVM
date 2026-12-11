"""
File:        src/freehand/runtime/c99_profiler.py
Created:     2026-12-11
Modified:    2026-12-11
License:     MIT (FreeHand contributors)

Summary:
  Python 3.9+ stdlib bridge for FreeHand's C99 ABI v8 zero-allocation profiler and low-level
  fault trace ring buffer. Drains events with ISO-8601 UTC + local wall-clock timestamps and
  monotonic microsecond offsets into <session>/log/c99_trace.jsonl and forwards C99 faults to
  Live Logs.

Role:        runtime-c99-profiler-trace-logger
Invariants:  standard library only | Python 3.9+ syntax | bounded log size | thread-safe
Connects:    native_core.py -> this -> agent.py, control.py, workbench.py
VerifiedBy:  tests/test_flash_io_and_l3_sync.py
"""
from __future__ import annotations

from datetime import datetime, timezone
import json
from pathlib import Path
import threading
import time
from typing import Any, Callable

try:
    from . import native_core as _native_core
except ImportError:
    import native_core as _native_core  # type: ignore[no-redef]

SUBSYSTEM_NAMES = {
    0: "unknown",
    1: "native_abi",
    2: "context_budget",
    3: "cache_stack",
    4: "ssd_bridge",
    5: "vctx_codec",
    6: "vctx_spider",
    7: "vctx_pager",
    8: "stream_loop",
    9: "resource_guard",
    10: "token_estimator",
    11: "flash_io",
}

OP_NAMES = {
    (2, 1): "compute_context_budget",
    (2, 2): "calibrate_auto_profile",
    (4, 1): "plan_prebuffer_bridge",
    (5, 1): "serialize_index",
    (5, 2): "deserialize_index",
    (6, 1): "wire_spider_web",
    (7, 1): "select_spider_bridge",
    (8, 1): "check_stream_loop",
    (9, 1): "evaluate_resource_guard",
    (10, 1): "estimate_tokens",
    (11, 1): "flash_plan_waves",
}

MAX_TRACE_LOG_BYTES = 4 * 1024 * 1024

_LOCK = threading.Lock()
_LAST_DRAINED_SEQ: dict[str, int] = {}
_T0_MONO = time.monotonic()


def trace_log_path(session_dir: Path) -> Path:
    """Return canonical timestamped C99 profiler/fault trace log path inside session log/."""
    return Path(session_dir) / "log" / "c99_trace.jsonl"


def subsystem_name(subsystem_id: int) -> str:
    """Translate a C99 enum freehand_c99_subsystem_id integer to a readable subsystem name."""
    return SUBSYSTEM_NAMES.get(int(subsystem_id), f"subsys_{int(subsystem_id)}")


def op_name(subsystem_id: int, op_id: int) -> str:
    """Translate a (subsystem_id, op_id) pair to a readable C99 operation name."""
    return OP_NAMES.get((int(subsystem_id), int(op_id)), f"op_{int(op_id)}")


def drain_and_log_c99_trace(
    session_dir: Path | None,
    *,
    log_event_fn: Callable[..., Any] | None = None,
    phase: str = "",
) -> dict[str, Any]:
    """Drain new C99 ABI v8 trace events, append timestamped JSONL to log/c99_trace.jsonl, and alert faults."""
    key = str(Path(session_dir).resolve()) if session_dir is not None else "__global__"
    with _LOCK:
        after_seq = _LAST_DRAINED_SEQ.get(key, 0)
        drained = _native_core.trace_drain_native(after_seq_id=after_seq, max_events=256)
        if drained is None:
            return {
                "engine": _native_core.engine_name(),
                "abi_version": _native_core.native_abi_version(),
                "drained_count": 0,
                "faults_in_batch": 0,
                "bss_canaries_ok": True,
                "log_path": str(trace_log_path(session_dir)) if session_dir else "",
            }
        events, summary = drained
        if int(summary.get("latest_seq_id", 0)) < after_seq:
            # Handle trace reset cleanly.
            drained2 = _native_core.trace_drain_native(after_seq_id=0, max_events=256)
            if drained2 is not None:
                events, summary = drained2
        _LAST_DRAINED_SEQ[key] = int(summary.get("latest_seq_id", after_seq))

    now_utc = datetime.now(timezone.utc)
    now_local = datetime.now().astimezone()
    ts_utc = now_utc.strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z"
    ts_local = now_local.strftime("%Y-%m-%d %H:%M:%S.%f")[:-3]
    mono_us = int((time.monotonic() - _T0_MONO) * 1_000_000)

    enriched: list[dict[str, Any]] = []
    faults_in_batch = 0
    for ev in events:
        sid = int(ev["subsystem_id"])
        oid = int(ev["op_id"])
        sc = int(ev["status_code"])
        is_fault = sc != 0
        if is_fault:
            faults_in_batch += 1
        rec = {
            "ts_utc": ts_utc,
            "ts_local": ts_local,
            "mono_us": mono_us,
            "seq": int(ev["seq_id"]),
            "subsystem": subsystem_name(sid),
            "subsystem_id": sid,
            "op": op_name(sid, oid),
            "op_id": oid,
            "status_code": sc,
            "level": "ERROR" if is_fault else "TRACE",
            "items": int(ev["items_processed"]),
            "detail": int(ev["detail_u32"]),
            "bytes": int(ev["bytes_processed_u64"]),
            "phase": phase,
        }
        enriched.append(rec)
        if is_fault and log_event_fn is not None:
            log_event_fn(
                "ERROR", "c99",
                f"C99 fault in {rec['subsystem']}.{rec['op']} (status={sc}, items={rec['items']}, detail={rec['detail']})",
                c99_subsystem=rec["subsystem"], c99_op=rec["op"], status_code=sc,
                items=rec["items"], detail=rec["detail"], seq=rec["seq"],
            )

    if not summary.get("bss_canaries_ok", True) and log_event_fn is not None:
        log_event_fn("SECURITY", "c99", "C99 ABI v8 trace BSS canary mismatch detected", **summary)

    log_file_str = ""
    if session_dir is not None and enriched:
        log_file = trace_log_path(session_dir)
        log_file_str = str(log_file)
        try:
            log_file.parent.mkdir(parents=True, exist_ok=True)
            if log_file.is_file() and log_file.stat().st_size > MAX_TRACE_LOG_BYTES:
                prev = log_file.with_suffix(".jsonl.prev")
                try:
                    if prev.exists():
                        prev.unlink()
                    log_file.replace(prev)
                except OSError:
                    pass
            lines = "\n".join(json.dumps(r, ensure_ascii=False, separators=(",", ":")) for r in enriched) + "\n"
            with log_file.open("a", encoding="utf-8") as handle:
                handle.write(lines)
        except OSError:
            pass
    elif session_dir is not None:
        log_file_str = str(trace_log_path(session_dir))

    return {
        **summary,
        "drained_count": len(enriched),
        "faults_in_batch": faults_in_batch,
        "log_path": log_file_str,
    }


def profiler_snapshot(session_dir: Path | None = None) -> dict[str, Any]:
    """Return live C99 per-subsystem profiler table, fault count, and trace log path."""
    snap = _native_core.trace_snapshot_profiles_native()
    log_path = str(trace_log_path(session_dir)) if session_dir is not None else ""
    if snap is None:
        return {
            "engine": _native_core.engine_name(),
            "abi_version": _native_core.native_abi_version(),
            "bss_canaries_ok": True,
            "total_calls": 0,
            "total_faults": 0,
            "total_bytes": 0,
            "latest_seq_id": 0,
            "log_path": log_path,
            "subsystems": [],
        }
    profiles, summary = snap
    active_rows = []
    for row in profiles:
        sid = int(row["subsystem_id"])
        active_rows.append({
            "subsystem": subsystem_name(sid),
            "subsystem_id": sid,
            "calls": int(row["call_count"]),
            "errors": int(row["error_count"]),
            "items": int(row["items_total"]),
            "bytes": int(row["bytes_total"]),
            "last_op": op_name(sid, int(row["last_op_id"])),
            "last_status": int(row["last_status_code"]),
        })
    return {
        **summary,
        "log_path": log_path,
        "subsystems": active_rows,
    }
