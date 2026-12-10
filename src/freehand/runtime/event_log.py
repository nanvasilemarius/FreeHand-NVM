"""
File:        src/freehand/runtime/event_log.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  Dual-sink, C99-sanitized multi-level structured logging and stream loop-guard helper
  (TRACE / DEBUG / INFO / WARN / ERROR / SECURITY) for FreeHand sessions.

Why:
  Writes rich diagnostic telemetry (TTFT, decode tok/s, streamed tool-call heartbeats, C99
  canary checks, VCTX syncs, loop-guard warnings/aborts, and tool exits) to both human-readable
  log/harness.log and rotated structured log/events.jsonl while scrubbing CRLF log injection
  (CWE-117) and API credentials through compiled C99 ABI v4 (with exact pure-Python fallback).

Role:        runtime-structured-event-logger
Invariants:  standard library only | Python 3.9+ syntax | CWE-117 & secret redacted | rotated bounds
Connects:    native_core.py -> this -> agent.py, providers.py, control.py, workbench.py
Depends:
  - json, os, pathlib, re, threading, time, typing: stdlib JSONL I/O, locking, and fallback regex.
Expected:    Zero credential leaks, bounded log sizes, exact C99/Python parity for loop & log guards.
Importance:  High — primary observability and runaway-stream safety layer for local & cloud models.
VerifiedBy:  tests/test_stream_loop_guard_and_logs.py
"""
from __future__ import annotations

import json
import os
from pathlib import Path
import re
import threading
import time
from typing import Any

try:
    from . import native_core
except ImportError:
    import native_core  # type: ignore[no-redef]

LEVELS = ("TRACE", "DEBUG", "INFO", "WARN", "ERROR", "SECURITY")
LEVEL_RANK = {name: idx for idx, name in enumerate(LEVELS)}

# Hard log rotation ceilings preventing unbounded disk growth during multi-hour sessions.
MAX_HARNESS_LOG_BYTES = 10 * 1024 * 1024
MAX_EVENTS_JSONL_BYTES = 20 * 1024 * 1024

_ANSI_RE = re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]|\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)")
_SECRET_RE = re.compile(
    r"(?i)(?:bearer\s+|sk-|aiza|ghp_|gho_|github_pat_|akia|xoxb-|api_key=|token=)[A-Za-z0-9_.\-/+=]{6,}"
)
_PERIOD_MIN = 16
_PERIOD_MAX = 256


def sanitize_log_message_py(raw_text: str, max_bytes: int = 2048) -> tuple[str, int]:
    """Pure-Python CWE-117 & secret redactor matching C99 freehand_sanitize_log_message()."""
    if not raw_text:
        return "", 0
    cleaned = _ANSI_RE.sub("", raw_text)
    cleaned, count = _SECRET_RE.subn("[REDACTED]", cleaned)
    chars: list[str] = []
    for ch in cleaned:
        code = ord(ch)
        if ch in ("\r", "\n", "\t"):
            chars.append(" ")
        elif code >= 0x20 and code != 0x7F:
            chars.append(ch)
    out = "".join(chars)
    encoded = out.encode("utf-8", "replace")
    if len(encoded) > max_bytes:
        encoded = encoded[:max_bytes]
        out = encoded.decode("utf-8", "ignore")
    return out, int(count)


def sanitize_log_message(raw_text: str, max_bytes: int = 2048) -> tuple[str, int]:
    """Sanitize a log string via C99 ABI v4 when loaded, else pure-Python fallback."""
    native_res = native_core.sanitize_log_message_native(raw_text, max_bytes=max_bytes)
    if native_res is not None:
        return native_res
    return sanitize_log_message_py(raw_text, max_bytes=max_bytes)


def check_stream_loop_py(
    tail_bytes: bytes,
    total_streamed_bytes: int,
    max_bytes_limit: int = 0,
) -> dict[str, Any]:
    """Pure-Python sliding-window repetition detector matching C99 freehand_check_stream_loop()."""
    window = tail_bytes[-4096:] if tail_bytes else b""
    wlen = len(window)
    best_period = 0
    best_repeats = 0
    for period in range(_PERIOD_MIN, _PERIOD_MAX + 1):
        if wlen < period * 2:
            break
        if window[wlen - 1] != window[wlen - 1 - period] or window[wlen - 2] != window[wlen - 2 - period]:
            continue
        tail = window[wlen - period:]
        distinct = {b for b in tail if b > 0x20}
        if len(distinct) < 3:
            continue
        reps = 1
        pos = wlen - period
        while pos >= period:
            pos -= period
            if window[pos:pos + period] != tail:
                break
            reps += 1
        if reps > best_repeats:
            best_repeats = reps
            best_period = period
    total_b = max(0, int(total_streamed_bytes))
    limit_b = max(0, int(max_bytes_limit))
    usage_tenths = 0
    if limit_b > 0:
        usage_tenths = min(1000, ((total_b * 1000) + (limit_b // 2)) // limit_b)
    if limit_b > 0 and total_b > limit_b:
        verdict_code, verdict = 3, "abort_runaway"
    elif best_repeats >= 12:
        verdict_code, verdict = 2, "abort_loop"
    elif best_repeats >= 6 or (limit_b > 0 and usage_tenths >= 700):
        verdict_code, verdict = 1, "warn_repeat"
    else:
        verdict_code, verdict = 0, "ok"
    return {
        "verdict_code": verdict_code,
        "verdict": verdict,
        "detected_period_bytes": best_period,
        "consecutive_repeats": best_repeats,
        "bss_canaries_ok": True,
        "usage_percent": round(usage_tenths / 10.0, 1),
        "total_streamed_bytes": total_b,
        "engine": "python-fallback",
    }


def check_stream_loop(
    tail_bytes: bytes,
    total_streamed_bytes: int,
    max_bytes_limit: int = 0,
) -> dict[str, Any]:
    """Run C99 ABI v4 canary-fenced stream loop guard when loaded, else pure-Python fallback."""
    native_res = native_core.check_stream_loop_native(tail_bytes, total_streamed_bytes, max_bytes_limit)
    if native_res is not None:
        return native_res
    return check_stream_loop_py(tail_bytes, total_streamed_bytes, max_bytes_limit)


def _rotate_if_oversized(path: Path, max_bytes: int) -> None:
    try:
        if path.is_file() and path.stat().st_size >= max_bytes:
            backup = path.with_name(path.name + ".1")
            os.replace(path, backup)
    except OSError:
        pass


def _sanitize_fields(fields: dict[str, Any]) -> tuple[dict[str, Any], int]:
    clean: dict[str, Any] = {}
    total_redactions = 0
    for key, val in fields.items():
        if val is None or isinstance(val, (bool, int, float)):
            clean[str(key)] = val
        elif isinstance(val, str):
            sanitized, red = sanitize_log_message(val, max_bytes=1024)
            clean[str(key)] = sanitized
            total_redactions += red
        else:
            raw = json.dumps(val, ensure_ascii=False, default=str)[:1024]
            sanitized, red = sanitize_log_message(raw, max_bytes=1024)
            clean[str(key)] = sanitized
            total_redactions += red
    return clean, total_redactions


class EventLogger:
    """Thread-safe dual-sink session logger writing C99-sanitized harness.log and events.jsonl."""

    def __init__(self, log_dir: Path) -> None:
        self.log_dir = Path(log_dir)
        self.harness_path = self.log_dir / "harness.log"
        self.events_path = self.log_dir / "events.jsonl"
        self._lock = threading.Lock()
        self._seq = 0

    def emit(
        self,
        level: str,
        subsys: str,
        message: str,
        *,
        turn: int = 0,
        mirror_text: bool = True,
        **fields: Any,
    ) -> dict[str, Any]:
        lvl = str(level or "INFO").upper()
        if lvl not in LEVEL_RANK:
            lvl = "INFO"
        clean_sub = re.sub(r"[^a-zA-Z0-9_.-]", "", str(subsys or "core"))[:24] or "core"
        clean_msg, red_msg = sanitize_log_message(str(message or ""), max_bytes=2048)
        clean_fields, red_fields = _sanitize_fields(fields)
        redactions = red_msg + red_fields
        now_ts = time.time()
        millis = int((now_ts % 1.0) * 1000)
        clock = time.strftime("%H:%M:%S", time.localtime(now_ts)) + f".{millis:03d}"
        iso = time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime(now_ts)) + f".{millis:03d}"
        with self._lock:
            self._seq += 1
            record: dict[str, Any] = {
                "seq": self._seq,
                "ts": round(now_ts, 3),
                "time": clock,
                "iso": iso,
                "level": lvl,
                "subsys": clean_sub,
                "turn": int(turn or 0),
                "msg": clean_msg,
                "fields": clean_fields,
                "redactions": redactions,
                "c99_sanitized": native_core.native_abi_version() >= 4,
            }
            try:
                self.log_dir.mkdir(parents=True, exist_ok=True)
                _rotate_if_oversized(self.events_path, MAX_EVENTS_JSONL_BYTES)
                with self.events_path.open("a", encoding="utf-8") as fh:
                    fh.write(json.dumps(record, ensure_ascii=False, separators=(",", ":")) + "\n")
                if mirror_text and lvl != "TRACE":
                    _rotate_if_oversized(self.harness_path, MAX_HARNESS_LOG_BYTES)
                    extra = ""
                    if clean_fields:
                        extra = " | " + " ".join(f"{k}={v}" for k, v in list(clean_fields.items())[:8])
                    with self.harness_path.open("a", encoding="utf-8") as fh:
                        fh.write(f"{clock} [{lvl:<8}] [{clean_sub}] {clean_msg}{extra}\n")
            except OSError:
                pass
        return record


def read_events(
    session_dir: Path,
    *,
    levels: set[str] | None = None,
    subsys: str = "",
    query: str = "",
    limit: int = 300,
) -> dict[str, Any]:
    """Read and filter recent structured events from log/events.jsonl (with harness.log fallback)."""
    base = Path(session_dir)
    if (base / "events.jsonl").is_file() or (base / "harness.log").is_file() or base.name == "log":
        events_path = base / "events.jsonl"
        harness_path = base / "harness.log"
    else:
        events_path = base / "log" / "events.jsonl"
        harness_path = base / "log" / "harness.log"
    all_rows: list[dict[str, Any]] = []
    if events_path.is_file():
        try:
            lines = events_path.read_text(encoding="utf-8", errors="replace").splitlines()
            for idx, ln in enumerate(lines[-2000:], start=1):
                try:
                    row = json.loads(ln)
                    if isinstance(row, dict):
                        row.setdefault("seq", idx)
                        all_rows.append(row)
                except json.JSONDecodeError:
                    continue
        except OSError:
            pass
    elif harness_path.is_file():
        try:
            for idx, ln in enumerate(harness_path.read_text(encoding="utf-8", errors="replace").splitlines()[-500:], 1):
                clean_ln, _ = sanitize_log_message(ln, max_bytes=1024)
                all_rows.append({
                    "seq": idx, "ts": 0.0, "time": clean_ln[:8], "level": "INFO",
                    "subsys": "harness", "turn": 0, "msg": clean_ln, "fields": {},
                })
        except OSError:
            pass

    counts = {lvl: 0 for lvl in LEVELS}
    for row in all_rows:
        lvl = str(row.get("level") or "INFO").upper()
        if lvl in counts:
            counts[lvl] += 1

    want_levels = {lvl.upper() for lvl in levels} if levels else None
    want_sub = subsys.strip().lower()
    want_q = query.strip().lower()
    filtered: list[dict[str, Any]] = []
    for row in all_rows:
        lvl = str(row.get("level") or "INFO").upper()
        sub = str(row.get("subsys") or "").lower()
        if want_levels and lvl not in want_levels:
            continue
        if want_sub and want_sub != "all" and sub != want_sub:
            continue
        if want_q:
            hay = f"{row.get('msg', '')} {sub} {json.dumps(row.get('fields') or {}, ensure_ascii=False)}".lower()
            if want_q not in hay:
                continue
        filtered.append(row)

    cap = max(1, min(int(limit or 300), 2000))
    return {
        "items": filtered[-cap:],
        "total": len(all_rows),
        "filtered": len(filtered),
        "counts": counts,
        "c99_sanitized": native_core.native_abi_version() >= 4,
    }


def export_events(session_dir: Path, fmt: str = "jsonl") -> tuple[str, str]:
    """Export sanitized session logs as JSONL or formatted plain text."""
    data = read_events(session_dir, limit=2000)
    rows = data["items"]
    if str(fmt or "jsonl").lower() == "txt":
        lines = [
            f"{r.get('iso') or r.get('time', '')} [{r.get('level', 'INFO'):<8}] "
            f"[{r.get('subsys', 'core')}] t{r.get('turn', 0)} {r.get('msg', '')}"
            + (" | " + json.dumps(r["fields"], ensure_ascii=False) if r.get("fields") else "")
            for r in rows
        ]
        return "\n".join(lines) + ("\n" if lines else ""), "text/plain; charset=utf-8"
    return "\n".join(json.dumps(r, ensure_ascii=False) for r in rows) + ("\n" if rows else ""), "application/x-ndjson; charset=utf-8"
