# =============================================================================
# FILE:         resource_guard.py
# COMPONENT:    FreeHand Runtime — Real-Time System Resource Guard & Watchdog
# PURPOSE:      Enforce deterministic 85% WARNING and 95% CRITICAL FORCE-STOP
#               boundaries across system RAM and GPU VRAM via C99 ABI v5
#               (freehand_resource_guard.c), apply Windows Job Object resource
#               limits to spawned bash children, detect local llama-server /
#               Unsloth reloads, and write real-time rotated trace logs.
# STANDARD:     Python 3.9+ stdlib-only | Standalone container-mode compatible
# VERIFIED_BY:  tests/test_resource_guard.py
# =============================================================================

from __future__ import annotations

import ctypes
import json
import os
import shutil
import subprocess
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any, Callable

try:
    from . import native_core
except ImportError:
    import native_core  # noqa: E402

WARN_DEFAULT_PCT = 85.0
CRITICAL_DEFAULT_PCT = 95.0
MAX_RESOURCE_TRACE_BYTES = 5 * 1024 * 1024

FLAG_RAM_WARN = 1
FLAG_RAM_CRITICAL = 2
FLAG_VRAM_WARN = 4
FLAG_VRAM_CRITICAL = 8
FLAG_CANARY_FAULT = 16

_VRAM_LOCK = threading.Lock()
_VRAM_CACHE: tuple[float, int, int] = (0.0, 0, 0)


def decode_trigger_flags(flags: int) -> list[str]:
    """Decode C99 resource trigger bitmask into human-readable domain names."""
    labels: list[str] = []
    if flags & FLAG_RAM_CRITICAL:
        labels.append("RAM_CRITICAL")
    elif flags & FLAG_RAM_WARN:
        labels.append("RAM_WARN")
    if flags & FLAG_VRAM_CRITICAL:
        labels.append("VRAM_CRITICAL")
    elif flags & FLAG_VRAM_WARN:
        labels.append("VRAM_WARN")
    if flags & FLAG_CANARY_FAULT:
        labels.append("CANARY_FAULT")
    return labels


def _pct_tenths(used: int, total: int) -> int:
    if total <= 0 or used <= 0:
        return 0
    if used >= total:
        return 1000
    return min(1000, (used * 1000) // total)


def evaluate_resource_guard_py(
    *,
    ram_used_bytes: int,
    ram_total_bytes: int,
    vram_used_bytes: int = 0,
    vram_total_bytes: int = 0,
    warn_pct: float = WARN_DEFAULT_PCT,
    critical_pct: float = CRITICAL_DEFAULT_PCT,
) -> dict[str, Any]:
    """Pure-Python deterministic fallback matching C99 freehand_evaluate_resource_guard()."""
    warn_t = int(round(float(warn_pct) * 10.0)) if warn_pct else 850
    crit_t = int(round(float(critical_pct) * 10.0)) if critical_pct else 950
    warn_t = max(500, min(940, warn_t))
    crit_t = max(warn_t + 10, min(995, crit_t))
    ram_t = _pct_tenths(max(0, int(ram_used_bytes)), max(0, int(ram_total_bytes)))
    vram_t = _pct_tenths(max(0, int(vram_used_bytes)), max(0, int(vram_total_bytes)))
    peak_t = max(ram_t, vram_t)
    flags = 0
    if ram_t >= crit_t:
        flags |= FLAG_RAM_CRITICAL
    elif ram_t >= warn_t:
        flags |= FLAG_RAM_WARN
    if vram_t >= crit_t:
        flags |= FLAG_VRAM_CRITICAL
    elif vram_t >= warn_t:
        flags |= FLAG_VRAM_WARN
    if peak_t >= crit_t:
        verdict_code, verdict = 2, "critical_stop"
    elif peak_t >= warn_t:
        verdict_code, verdict = 1, "warn"
    else:
        verdict_code, verdict = 0, "ok"
    return {
        "verdict_code": verdict_code,
        "verdict": verdict,
        "trigger_flags": flags,
        "ram_pct": round(ram_t / 10.0, 1),
        "vram_pct": round(vram_t / 10.0, 1),
        "peak_pct": round(peak_t / 10.0, 1),
        "bss_canaries_ok": True,
        "consecutive_critical_ticks": 1 if verdict_code == 2 else 0,
        "total_samples": 1,
        "total_warnings": 1 if verdict_code >= 1 else 0,
        "engine": "python-fallback",
    }


def evaluate_resource_guard(
    *,
    ram_used_bytes: int,
    ram_total_bytes: int,
    vram_used_bytes: int = 0,
    vram_total_bytes: int = 0,
    cpu_percent: float = 0.0,
    warn_pct: float = WARN_DEFAULT_PCT,
    critical_pct: float = CRITICAL_DEFAULT_PCT,
) -> dict[str, Any]:
    """Evaluate RAM + GPU VRAM pressure via C99 ABI v5 when loaded, else pure-Python fallback."""
    native_res = native_core.evaluate_resource_guard_native(
        ram_used_bytes=ram_used_bytes,
        ram_total_bytes=ram_total_bytes,
        vram_used_bytes=vram_used_bytes,
        vram_total_bytes=vram_total_bytes,
        cpu_percent=cpu_percent,
        warn_pct=warn_pct,
        critical_pct=critical_pct,
    )
    res = native_res if native_res is not None else evaluate_resource_guard_py(
        ram_used_bytes=ram_used_bytes,
        ram_total_bytes=ram_total_bytes,
        vram_used_bytes=vram_used_bytes,
        vram_total_bytes=vram_total_bytes,
        warn_pct=warn_pct,
        critical_pct=critical_pct,
    )
    res["triggers"] = decode_trigger_flags(int(res.get("trigger_flags") or 0))
    res["ram_used_mb"] = round(max(0, int(ram_used_bytes)) / (1024.0 * 1024.0), 1)
    res["ram_total_mb"] = round(max(0, int(ram_total_bytes)) / (1024.0 * 1024.0), 1)
    res["vram_used_mb"] = round(max(0, int(vram_used_bytes)) / (1024.0 * 1024.0), 1)
    res["vram_total_mb"] = round(max(0, int(vram_total_bytes)) / (1024.0 * 1024.0), 1)
    res["warn_pct"] = float(warn_pct or WARN_DEFAULT_PCT)
    res["critical_pct"] = float(critical_pct or CRITICAL_DEFAULT_PCT)
    return res


def probe_system_memory() -> tuple[int, int]:
    """Read live OS physical RAM (used_bytes, total_bytes) with zero third-party dependencies."""
    if os.name == "nt":
        class _MEMORYSTATUSEX(ctypes.Structure):
            _fields_ = [
                ("dwLength", ctypes.c_uint32),
                ("dwMemoryLoad", ctypes.c_uint32),
                ("ullTotalPhys", ctypes.c_uint64),
                ("ullAvailPhys", ctypes.c_uint64),
                ("ullTotalPageFile", ctypes.c_uint64),
                ("ullAvailPageFile", ctypes.c_uint64),
                ("ullTotalVirtual", ctypes.c_uint64),
                ("ullAvailVirtual", ctypes.c_uint64),
                ("ullAvailExtendedVirtual", ctypes.c_uint64),
            ]
        try:
            stat = _MEMORYSTATUSEX()
            stat.dwLength = ctypes.sizeof(_MEMORYSTATUSEX)
            if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(stat)):  # type: ignore[attr-defined]
                total = int(stat.ullTotalPhys)
                used = max(0, total - int(stat.ullAvailPhys))
                return used, total
        except Exception:  # noqa: BLE001
            return 0, 0
    meminfo = Path("/proc/meminfo")
    if meminfo.is_file():
        try:
            vals: dict[str, int] = {}
            for line in meminfo.read_text(encoding="utf-8", errors="ignore").splitlines():
                parts = line.split(":")
                if len(parts) == 2:
                    num = parts[1].strip().split()[0]
                    if num.isdigit():
                        vals[parts[0].strip()] = int(num) * 1024
            total = vals.get("MemTotal", 0)
            avail = vals.get("MemAvailable", vals.get("MemFree", 0))
            if total > 0:
                return max(0, total - avail), total
        except OSError:
            return 0, 0
    return 0, 0


def probe_gpu_vram(min_interval_s: float = 2.0) -> tuple[int, int]:
    """Read live GPU VRAM (used_bytes, total_bytes) via cached non-blocking nvidia-smi."""
    global _VRAM_CACHE
    now_s = time.monotonic()
    with _VRAM_LOCK:
        ts, cached_used, cached_total = _VRAM_CACHE
        if (now_s - ts) < min_interval_s and ts > 0.0:
            return cached_used, cached_total
    exe = shutil.which("nvidia-smi")
    if not exe:
        with _VRAM_LOCK:
            _VRAM_CACHE = (now_s, 0, 0)
        return 0, 0
    kwargs: dict[str, Any] = {}
    if os.name == "nt":
        kwargs["creationflags"] = 0x08000000  # CREATE_NO_WINDOW
    try:
        proc = subprocess.run(
            [exe, "--query-gpu=memory.used,memory.total", "--format=csv,noheader,nounits"],
            capture_output=True, text=True, timeout=1.5, check=False, **kwargs,
        )
        used_b = 0
        total_b = 0
        if proc.returncode == 0:
            for line in proc.stdout.splitlines():
                parts = [p.strip() for p in line.split(",")]
                if len(parts) >= 2:
                    try:
                        u_mib = float(parts[0])
                        t_mib = float(parts[1])
                        used_b += int(u_mib * 1024 * 1024)
                        total_b += int(t_mib * 1024 * 1024)
                    except ValueError:
                        continue
        with _VRAM_LOCK:
            _VRAM_CACHE = (now_s, used_b, total_b)
        return used_b, total_b
    except (OSError, subprocess.SubprocessError):
        with _VRAM_LOCK:
            _VRAM_CACHE = (now_s, 0, 0)
        return 0, 0


def probe_local_server_cache_cold(api_base: str) -> bool | None:
    """Detect if a local llama.cpp / Unsloth server was reloaded and has an empty KV cache.

    Returns True when all active slots report n_past == 0 (cache is cold), False when any slot
    holds cached prompt tokens, or None if the endpoint is remote or does not expose /slots.
    """
    if not api_base:
        return None
    parsed = urllib.parse.urlparse(str(api_base))
    host = (parsed.hostname or "").lower()
    if host not in ("127.0.0.1", "localhost", "::1"):
        return None
    root = f"{parsed.scheme or 'http'}://{parsed.netloc}"
    try:
        req = urllib.request.Request(f"{root}/slots", method="GET")
        with urllib.request.urlopen(req, timeout=0.6) as resp:
            if resp.status != 200:
                return None
            data = json.loads(resp.read(65536).decode("utf-8", "replace"))
        if not isinstance(data, list) or not data:
            return None
        max_past = 0
        for slot in data:
            if isinstance(slot, dict):
                past = int(slot.get("n_past") or slot.get("prompt_tokens") or slot.get("n_decoded") or 0)
                if past > max_past:
                    max_past = past
        return max_past == 0
    except (OSError, urllib.error.URLError, ValueError):
        return None


class WindowsJobGuard:
    """Apply Windows Job Object below-normal priority & optional RAM cap to a spawned child PID."""

    def __init__(self, pid: int, max_ram_mb: int = 0) -> None:
        self.pid = int(pid or 0)
        self.max_ram_mb = max(0, int(max_ram_mb or 0))
        self._job_handle: int = 0
        self.applied = False

    def __enter__(self) -> "WindowsJobGuard":
        if os.name != "nt" or self.pid <= 0:
            return self
        try:
            k32 = ctypes.windll.kernel32  # type: ignore[attr-defined]
            job = k32.CreateJobObjectW(None, None)
            if not job:
                return self

            class _IO_COUNTERS(ctypes.Structure):
                _fields_ = [(n, ctypes.c_uint64) for n in (
                    "ReadOperationCount", "WriteOperationCount", "OtherOperationCount",
                    "ReadTransferCount", "WriteTransferCount", "OtherTransferCount",
                )]

            class _BASIC_LIMIT(ctypes.Structure):
                _fields_ = [
                    ("PerProcessUserTimeLimit", ctypes.c_int64),
                    ("PerJobUserTimeLimit", ctypes.c_int64),
                    ("LimitFlags", ctypes.c_uint32),
                    ("MinimumWorkingSetSize", ctypes.c_size_t),
                    ("MaximumWorkingSetSize", ctypes.c_size_t),
                    ("ActiveProcessLimit", ctypes.c_uint32),
                    ("Affinity", ctypes.c_size_t),
                    ("PriorityClass", ctypes.c_uint32),
                    ("SchedulingClass", ctypes.c_uint32),
                ]

            class _EXT_LIMIT(ctypes.Structure):
                _fields_ = [
                    ("BasicLimitInformation", _BASIC_LIMIT),
                    ("IoInfo", _IO_COUNTERS),
                    ("ProcessMemoryLimit", ctypes.c_size_t),
                    ("JobMemoryLimit", ctypes.c_size_t),
                    ("PeakProcessMemoryUsed", ctypes.c_size_t),
                    ("PeakJobMemoryUsed", ctypes.c_size_t),
                ]

            info = _EXT_LIMIT()
            # JOB_OBJECT_LIMIT_PRIORITY_CLASS (0x20) | JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE (0x2000)
            flags = 0x00000020 | 0x00002000
            info.BasicLimitInformation.PriorityClass = 0x00004000  # BELOW_NORMAL_PRIORITY_CLASS
            if self.max_ram_mb >= 256:
                flags |= 0x00000200  # JOB_OBJECT_LIMIT_JOB_MEMORY
                info.JobMemoryLimit = self.max_ram_mb * 1024 * 1024
            info.BasicLimitInformation.LimitFlags = flags
            # JobObjectExtendedLimitInformation = 9
            k32.SetInformationJobObject(job, 9, ctypes.byref(info), ctypes.sizeof(info))
            # PROCESS_SET_QUOTA (0x100) | PROCESS_TERMINATE (0x1)
            proc_h = k32.OpenProcess(0x0101, False, self.pid)
            if proc_h:
                try:
                    if k32.AssignProcessToJobObject(job, proc_h):
                        self.applied = True
                finally:
                    k32.CloseHandle(proc_h)
            self._job_handle = int(job)
        except Exception:  # noqa: BLE001
            self.close()
        return self

    def close(self) -> None:
        if os.name == "nt" and self._job_handle:
            try:
                ctypes.windll.kernel32.CloseHandle(self._job_handle)  # type: ignore[attr-defined]
            except Exception:  # noqa: BLE001
                pass
            self._job_handle = 0

    def __exit__(self, *_exc: Any) -> None:
        self.close()


class ResourceWatchdog:
    """Real-time turn watchdog enforcing 85% WARN and 95% CRITICAL FORCE-STOP via C99 ABI v5."""

    def __init__(
        self,
        log_dir: Path,
        *,
        on_log: Callable[..., Any] | None = None,
        on_event: Callable[[dict[str, Any]], Any] | None = None,
        on_force_stop: Callable[[str], Any] | None = None,
        warn_pct: float = WARN_DEFAULT_PCT,
        critical_pct: float = CRITICAL_DEFAULT_PCT,
        interval_s: float = 1.0,
        sample_fn: Callable[[], tuple[int, int, int, int]] | None = None,
    ) -> None:
        self.log_dir = Path(log_dir)
        self.trace_path = self.log_dir / "resource_trace.jsonl"
        self._on_log = on_log
        self._on_event = on_event
        self._on_force_stop = on_force_stop
        self.warn_pct = float(warn_pct or WARN_DEFAULT_PCT)
        self.critical_pct = float(critical_pct or CRITICAL_DEFAULT_PCT)
        self.interval_s = max(0.05, float(interval_s))
        self._sample_fn = sample_fn
        self._stop = threading.Event()
        self._thread: threading.Thread | None = None
        self._last_warn_ts = 0.0
        self.forced_stop_reason: str | None = None
        self.last_report: dict[str, Any] | None = None

    def _write_trace(self, report: dict[str, Any]) -> None:
        try:
            self.log_dir.mkdir(parents=True, exist_ok=True)
            if self.trace_path.is_file() and self.trace_path.stat().st_size >= MAX_RESOURCE_TRACE_BYTES:
                os.replace(self.trace_path, self.trace_path.with_name("resource_trace.jsonl.1"))
            now_ts = time.time()
            rec = {
                "ts": round(now_ts, 3),
                "iso": time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime(now_ts)),
                "verdict": report["verdict"],
                "ram_pct": report["ram_pct"],
                "vram_pct": report["vram_pct"],
                "peak_pct": report["peak_pct"],
                "ram_used_mb": report["ram_used_mb"],
                "ram_total_mb": report["ram_total_mb"],
                "vram_used_mb": report["vram_used_mb"],
                "vram_total_mb": report["vram_total_mb"],
                "triggers": report["triggers"],
                "canaries_ok": report["bss_canaries_ok"],
                "engine": report["engine"],
            }
            with self.trace_path.open("a", encoding="utf-8") as fh:
                fh.write(json.dumps(rec, separators=(",", ":")) + "\n")
        except OSError:
            pass

    def sample_once(self) -> dict[str, Any]:
        """Take one live RAM + GPU VRAM reading, evaluate in C99 ABI v5, log, and enforce bounds."""
        if self._sample_fn is not None:
            ram_u, ram_t, vram_u, vram_t = self._sample_fn()
        else:
            ram_u, ram_t = probe_system_memory()
            vram_u, vram_t = probe_gpu_vram()
        report = evaluate_resource_guard(
            ram_used_bytes=ram_u,
            ram_total_bytes=ram_t,
            vram_used_bytes=vram_u,
            vram_total_bytes=vram_t,
            warn_pct=self.warn_pct,
            critical_pct=self.critical_pct,
        )
        self.last_report = report
        self._write_trace(report)
        verdict = report["verdict"]
        summary = (
            f"RAM {report['ram_pct']}% ({report['ram_used_mb']:.0f}/{report['ram_total_mb']:.0f} MB) | "
            f"VRAM {report['vram_pct']}% ({report['vram_used_mb']:.0f}/{report['vram_total_mb']:.0f} MB)"
        )
        if self._on_log is not None:
            self._on_log(
                "TRACE", "resource", f"Resource sample: {summary}",
                ram_pct=report["ram_pct"], vram_pct=report["vram_pct"],
                peak_pct=report["peak_pct"], verdict=verdict, engine=report["engine"],
            )
        if verdict == "warn":
            now_m = time.monotonic()
            if (now_m - self._last_warn_ts) >= 5.0:
                self._last_warn_ts = now_m
                if self._on_log is not None:
                    self._on_log(
                        "WARN", "resource",
                        f"Resource boundary warning (>={self.warn_pct:.0f}%): {summary}",
                        triggers=",".join(report["triggers"]), peak_pct=report["peak_pct"],
                    )
                if self._on_event is not None:
                    self._on_event(report)
        elif verdict == "critical_stop":
            reason = (
                f"CRITICAL resource guard (>={self.critical_pct:.0f}%): force-stopped turn to protect OS "
                f"({summary}, triggers={','.join(report['triggers']) or 'THRESHOLD'})."
            )
            self.forced_stop_reason = reason
            if self._on_log is not None:
                self._on_log(
                    "SECURITY", "resource", reason,
                    triggers=",".join(report["triggers"]), peak_pct=report["peak_pct"],
                    canaries_ok=report["bss_canaries_ok"],
                )
            if self._on_event is not None:
                self._on_event({**report, "message": reason})
            if self._on_force_stop is not None:
                self._on_force_stop(reason)
            self._stop.set()
        return report

    def _run(self) -> None:
        while not self._stop.is_set():
            try:
                self.sample_once()
            except Exception:  # noqa: BLE001
                pass
            if self._stop.wait(self.interval_s):
                break

    def start(self) -> None:
        self._stop.clear()
        self.forced_stop_reason = None
        self._thread = threading.Thread(target=self._run, name="freehand-resource-guard", daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        if self._thread is not None and self._thread.is_alive():
            self._thread.join(timeout=1.5)
        self._thread = None


def read_resource_trace(log_dir: Path, limit: int = 120) -> list[dict[str, Any]]:
    """Read recent C99-evaluated real-time resource trace entries."""
    p = Path(log_dir) / "resource_trace.jsonl"
    if not p.is_file():
        return []
    out: list[dict[str, Any]] = []
    try:
        for ln in p.read_text(encoding="utf-8", errors="replace").splitlines()[-max(1, int(limit)):]:
            try:
                row = json.loads(ln)
                if isinstance(row, dict):
                    out.append(row)
            except json.JSONDecodeError:
                continue
    except OSError:
        return []
    return out
