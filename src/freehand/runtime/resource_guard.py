# =============================================================================
# FILE:         resource_guard.py
# COMPONENT:    FreeHand Runtime — Hardware-Adaptive System Resource Guard
# PURPOSE:      Auto-calibrate independent RAM, GPU VRAM, Pagefile/Commit,
#               combined WDDM paging freeze, and multi-tick debounce boundaries
#               across every hardware tier (8 GB DDR3 / 4 GB VRAM / CPU-only up
#               to 64-128 GB+ DDR5 / Multi-GPU) via C99 ABI v6, enforce Windows
#               Job Object child limits, detect local llama-server / Unsloth
#               reloads, and record real-time rotated trace logs.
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

WARN_DEFAULT_PCT = 0.0
CRITICAL_DEFAULT_PCT = 0.0
MAX_RESOURCE_TRACE_BYTES = 5 * 1024 * 1024
_GIB = 1024 * 1024 * 1024

FLAG_RAM_WARN = 1
FLAG_RAM_CRITICAL = 2
FLAG_VRAM_WARN = 4
FLAG_VRAM_CRITICAL = 8
FLAG_CANARY_FAULT = 16
FLAG_COMBINED_CRIT = 32
FLAG_COMMIT_CRIT = 64
FLAG_DEBOUNCING = 128

_VRAM_LOCK = threading.Lock()
_VRAM_CACHE: tuple[float, int, int] = (0.0, 0, 0)
_PY_DEBOUNCE_LOCK = threading.Lock()
_PY_CONSEC_CRIT = 0
_PY_SAMPLES = 0
_PY_WARNINGS = 0


def reset_resource_guard() -> None:
    """Reset both C99 ABI v6 and pure-Python fallback debounce counters."""
    global _PY_CONSEC_CRIT, _PY_SAMPLES, _PY_WARNINGS
    native_core.reset_resource_guard_native()
    with _PY_DEBOUNCE_LOCK:
        _PY_CONSEC_CRIT = 0
        _PY_SAMPLES = 0
        _PY_WARNINGS = 0


def decode_trigger_flags(flags: int) -> list[str]:
    """Decode C99 ABI v6 resource trigger bitmask into human-readable domain names."""
    labels: list[str] = []
    if flags & FLAG_RAM_CRITICAL:
        labels.append("RAM_CRITICAL")
    elif flags & FLAG_RAM_WARN:
        labels.append("RAM_WARN")
    if flags & FLAG_VRAM_CRITICAL:
        labels.append("VRAM_CRITICAL")
    elif flags & FLAG_VRAM_WARN:
        labels.append("VRAM_WARN")
    if flags & FLAG_COMBINED_CRIT:
        labels.append("COMBINED_WDDM_CRITICAL")
    if flags & FLAG_COMMIT_CRIT:
        labels.append("COMMIT_CRITICAL")
    if flags & FLAG_DEBOUNCING:
        labels.append("DEBOUNCING")
    if flags & FLAG_CANARY_FAULT:
        labels.append("CANARY_FAULT")
    return labels


def format_hardware_profile(ram_total_bytes: int, vram_total_bytes: int) -> str:
    """Build a concise human-readable hardware profile tag for UI and logs."""
    ram_gb = max(1, int(round(max(0, ram_total_bytes) / float(_GIB)))) if ram_total_bytes > 0 else 0
    vram_gb = max(1, int(round(max(0, vram_total_bytes) / float(_GIB)))) if vram_total_bytes > 0 else 0
    ram_part = f"{ram_gb} GB RAM" if ram_gb else "RAM ?"
    vram_part = f"{vram_gb} GB VRAM" if vram_gb else "CPU-only"
    return f"{ram_part} / {vram_part}"


def _pct_tenths(used: int, total: int) -> int:
    if total <= 0 or used <= 0:
        return 0
    if used >= total:
        return 1000
    return min(1000, (used * 1000) // total)


def _clamp_int(val: int, lo: int, hi: int) -> int:
    return lo if val < lo else (hi if val > hi else val)


def _resolve_profile_py(
    ram_total_bytes: int,
    vram_total_bytes: int,
    ram_warn_pct: float,
    ram_critical_pct: float,
    vram_warn_pct: float,
    vram_critical_pct: float,
    debounce_ticks: int,
) -> dict[str, int]:
    if 0 < ram_total_bytes <= 8 * _GIB:
        ram_tier, ram_w, ram_c, com_c = 0, 780, 900, 920
    elif ram_total_bytes <= 16 * _GIB:
        ram_tier, ram_w, ram_c, com_c = 1, 850, 950, 950
    elif ram_total_bytes <= 32 * _GIB:
        ram_tier, ram_w, ram_c, com_c = 2, 880, 960, 960
    else:
        ram_tier, ram_w, ram_c, com_c = 3, 900, 970, 970

    if vram_total_bytes <= 0:
        vram_tier, vram_w, vram_c, comb_v, deb = 0, 0, 0, 0, 2
    elif vram_total_bytes <= 6 * _GIB:
        vram_tier, vram_w, vram_c, comb_v, deb = 1, 850, 970, 920, 2
    elif vram_total_bytes <= 12 * _GIB:
        vram_tier, vram_w, vram_c, comb_v, deb = 2, 900, 990, 950, 3
    elif vram_total_bytes <= 24 * _GIB:
        vram_tier, vram_w, vram_c, comb_v, deb = 3, 920, 990, 960, 3
    else:
        vram_tier, vram_w, vram_c, comb_v, deb = 4, 940, 995, 970, 4

    if ram_warn_pct > 0:
        ram_w = _clamp_int(int(round(ram_warn_pct * 10.0)), 500, 960)
    if ram_critical_pct > 0:
        ram_c = _clamp_int(int(round(ram_critical_pct * 10.0)), ram_w + 10, 995)
    if vram_total_bytes > 0 and vram_warn_pct > 0:
        vram_w = _clamp_int(int(round(vram_warn_pct * 10.0)), 500, 960)
    if vram_total_bytes > 0 and vram_critical_pct > 0:
        vram_c = _clamp_int(int(round(vram_critical_pct * 10.0)), vram_w + 10, 995)
    if debounce_ticks > 0:
        deb = _clamp_int(int(debounce_ticks), 1, 15)

    return {
        "ram_w": ram_w, "ram_c": ram_c, "com_c": com_c,
        "vram_w": vram_w, "vram_c": vram_c, "comb_v": comb_v,
        "deb": deb, "tier_id": (ram_tier << 4) | vram_tier,
    }


def evaluate_resource_guard_py(
    *,
    ram_used_bytes: int,
    ram_total_bytes: int,
    vram_used_bytes: int = 0,
    vram_total_bytes: int = 0,
    commit_used_bytes: int = 0,
    commit_total_bytes: int = 0,
    ram_warn_pct: float = 0.0,
    ram_critical_pct: float = 0.0,
    vram_warn_pct: float = 0.0,
    vram_critical_pct: float = 0.0,
    debounce_ticks: int = 0,
) -> dict[str, Any]:
    """Pure-Python deterministic fallback matching C99 ABI v6 freehand_evaluate_resource_guard()."""
    global _PY_CONSEC_CRIT, _PY_SAMPLES, _PY_WARNINGS
    prof = _resolve_profile_py(
        max(0, int(ram_total_bytes)), max(0, int(vram_total_bytes)),
        float(ram_warn_pct or 0.0), float(ram_critical_pct or 0.0),
        float(vram_warn_pct or 0.0), float(vram_critical_pct or 0.0),
        int(debounce_ticks or 0),
    )
    ram_t = _pct_tenths(max(0, int(ram_used_bytes)), max(0, int(ram_total_bytes)))
    vram_t = _pct_tenths(max(0, int(vram_used_bytes)), max(0, int(vram_total_bytes)))
    com_t = _pct_tenths(max(0, int(commit_used_bytes)), max(0, int(commit_total_bytes)))
    has_vram = int(vram_total_bytes) > 0
    flags = 0
    raw_crit = False
    any_warn = False

    if ram_t >= prof["ram_c"]:
        flags |= FLAG_RAM_CRITICAL
        raw_crit = True
    elif ram_t >= prof["ram_w"]:
        flags |= FLAG_RAM_WARN
        any_warn = True
    if has_vram:
        if vram_t >= prof["vram_c"]:
            flags |= FLAG_VRAM_CRITICAL
            raw_crit = True
        elif vram_t >= prof["vram_w"]:
            flags |= FLAG_VRAM_WARN
            any_warn = True
        if vram_t >= prof["comb_v"] and ram_t >= prof["ram_w"]:
            flags |= FLAG_COMBINED_CRIT
            raw_crit = True
    if com_t >= prof["com_c"] and ram_t >= prof["ram_w"]:
        flags |= FLAG_COMMIT_CRIT
        raw_crit = True

    with _PY_DEBOUNCE_LOCK:
        _PY_SAMPLES += 1
        if raw_crit:
            _PY_WARNINGS += 1
            _PY_CONSEC_CRIT += 1
            if _PY_CONSEC_CRIT >= prof["deb"]:
                verdict_code, verdict = 2, "critical_stop"
            else:
                verdict_code, verdict = 1, "warn"
                flags |= FLAG_DEBOUNCING
        else:
            _PY_CONSEC_CRIT = 0
            if any_warn:
                _PY_WARNINGS += 1
                verdict_code, verdict = 1, "warn"
            else:
                verdict_code, verdict = 0, "ok"
        c_ticks, t_samp, t_warn = _PY_CONSEC_CRIT, _PY_SAMPLES, _PY_WARNINGS

    return {
        "verdict_code": verdict_code,
        "verdict": verdict,
        "trigger_flags": flags,
        "ram_pct": round(ram_t / 10.0, 1),
        "vram_pct": round(vram_t / 10.0, 1),
        "commit_pct": round(com_t / 10.0, 1),
        "peak_pct": round(max(ram_t, vram_t) / 10.0, 1),
        "bss_canaries_ok": True,
        "consecutive_critical_ticks": c_ticks,
        "eff_ram_warn_pct": round(prof["ram_w"] / 10.0, 1),
        "eff_ram_critical_pct": round(prof["ram_c"] / 10.0, 1),
        "eff_vram_warn_pct": round(prof["vram_w"] / 10.0, 1),
        "eff_vram_critical_pct": round(prof["vram_c"] / 10.0, 1),
        "eff_debounce_ticks": prof["deb"],
        "hardware_tier_id": prof["tier_id"],
        "raw_critical_active": raw_crit,
        "total_samples": t_samp,
        "total_warnings": t_warn,
        "engine": "python-fallback",
    }


def evaluate_resource_guard(
    *,
    ram_used_bytes: int,
    ram_total_bytes: int,
    vram_used_bytes: int = 0,
    vram_total_bytes: int = 0,
    commit_used_bytes: int = 0,
    commit_total_bytes: int = 0,
    cpu_percent: float = 0.0,
    ram_warn_pct: float = 0.0,
    ram_critical_pct: float = 0.0,
    vram_warn_pct: float = 0.0,
    vram_critical_pct: float = 0.0,
    debounce_ticks: int = 0,
    warn_pct: float = 0.0,
    critical_pct: float = 0.0,
) -> dict[str, Any]:
    """Evaluate RAM, Commit, and GPU VRAM via C99 ABI v6 hardware-adaptive engine (or Python fallback)."""
    eff_ram_w = float(ram_warn_pct or warn_pct or 0.0)
    eff_ram_c = float(ram_critical_pct or critical_pct or 0.0)
    native_res = native_core.evaluate_resource_guard_native(
        ram_used_bytes=ram_used_bytes,
        ram_total_bytes=ram_total_bytes,
        vram_used_bytes=vram_used_bytes,
        vram_total_bytes=vram_total_bytes,
        commit_used_bytes=commit_used_bytes,
        commit_total_bytes=commit_total_bytes,
        cpu_percent=cpu_percent,
        ram_warn_pct=eff_ram_w,
        ram_critical_pct=eff_ram_c,
        vram_warn_pct=vram_warn_pct,
        vram_critical_pct=vram_critical_pct,
        debounce_ticks=debounce_ticks,
    )
    res = native_res if native_res is not None else evaluate_resource_guard_py(
        ram_used_bytes=ram_used_bytes,
        ram_total_bytes=ram_total_bytes,
        vram_used_bytes=vram_used_bytes,
        vram_total_bytes=vram_total_bytes,
        commit_used_bytes=commit_used_bytes,
        commit_total_bytes=commit_total_bytes,
        ram_warn_pct=eff_ram_w,
        ram_critical_pct=eff_ram_c,
        vram_warn_pct=vram_warn_pct,
        vram_critical_pct=vram_critical_pct,
        debounce_ticks=debounce_ticks,
    )
    res["triggers"] = decode_trigger_flags(int(res.get("trigger_flags") or 0))
    res["ram_used_mb"] = round(max(0, int(ram_used_bytes)) / (1024.0 * 1024.0), 1)
    res["ram_total_mb"] = round(max(0, int(ram_total_bytes)) / (1024.0 * 1024.0), 1)
    res["vram_used_mb"] = round(max(0, int(vram_used_bytes)) / (1024.0 * 1024.0), 1)
    res["vram_total_mb"] = round(max(0, int(vram_total_bytes)) / (1024.0 * 1024.0), 1)
    res["commit_used_mb"] = round(max(0, int(commit_used_bytes)) / (1024.0 * 1024.0), 1)
    res["commit_total_mb"] = round(max(0, int(commit_total_bytes)) / (1024.0 * 1024.0), 1)
    res["hardware_profile"] = format_hardware_profile(ram_total_bytes, vram_total_bytes)
    res["warn_pct"] = float(res.get("eff_ram_warn_pct") or 85.0)
    res["critical_pct"] = float(res.get("eff_ram_critical_pct") or 95.0)
    return res


def probe_system_memory_full() -> tuple[int, int, int, int]:
    """Read live OS RAM + Pagefile/Commit Charge (ram_used, ram_total, commit_used, commit_total)."""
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
                r_tot = int(stat.ullTotalPhys)
                r_used = max(0, r_tot - int(stat.ullAvailPhys))
                c_tot = int(stat.ullTotalPageFile)
                c_used = max(0, c_tot - int(stat.ullAvailPageFile))
                return r_used, r_tot, c_used, c_tot
        except Exception:  # noqa: BLE001
            return 0, 0, 0, 0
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
            r_tot = vals.get("MemTotal", 0)
            r_avail = vals.get("MemAvailable", vals.get("MemFree", 0))
            c_tot = vals.get("CommitLimit", 0)
            c_used = vals.get("Committed_AS", 0)
            if r_tot > 0:
                return max(0, r_tot - r_avail), r_tot, c_used, c_tot
        except OSError:
            return 0, 0, 0, 0
    return 0, 0, 0, 0


def probe_system_memory() -> tuple[int, int]:
    """Read live OS physical RAM (used_bytes, total_bytes)."""
    r_used, r_tot, _, _ = probe_system_memory_full()
    return r_used, r_tot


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
                        used_b += int(float(parts[0]) * 1024 * 1024)
                        total_b += int(float(parts[1]) * 1024 * 1024)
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
    """Detect if a local llama.cpp / Unsloth server was reloaded and has an empty KV cache."""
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
            flags = 0x00000020 | 0x00002000  # PRIORITY_CLASS | KILL_ON_JOB_CLOSE
            info.BasicLimitInformation.PriorityClass = 0x00004000  # BELOW_NORMAL_PRIORITY_CLASS
            if self.max_ram_mb >= 256:
                flags |= 0x00000200  # JOB_OBJECT_LIMIT_JOB_MEMORY
                info.JobMemoryLimit = self.max_ram_mb * 1024 * 1024
            info.BasicLimitInformation.LimitFlags = flags
            k32.SetInformationJobObject(job, 9, ctypes.byref(info), ctypes.sizeof(info))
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
    """Real-time turn watchdog enforcing hardware-adaptive RAM/VRAM/Commit limits via C99 ABI v6."""

    def __init__(
        self,
        log_dir: Path,
        *,
        on_log: Callable[..., Any] | None = None,
        on_event: Callable[[dict[str, Any]], Any] | None = None,
        on_force_stop: Callable[[str], Any] | None = None,
        ram_warn_pct: float = 0.0,
        ram_critical_pct: float = 0.0,
        vram_warn_pct: float = 0.0,
        vram_critical_pct: float = 0.0,
        debounce_ticks: int = 0,
        warn_pct: float = 0.0,
        critical_pct: float = 0.0,
        interval_s: float = 1.0,
        sample_fn: Callable[[], tuple[int, ...]] | None = None,
    ) -> None:
        self.log_dir = Path(log_dir)
        self.trace_path = self.log_dir / "resource_trace.jsonl"
        self._on_log = on_log
        self._on_event = on_event
        self._on_force_stop = on_force_stop
        self.ram_warn_pct = float(ram_warn_pct or warn_pct or 0.0)
        self.ram_critical_pct = float(ram_critical_pct or critical_pct or 0.0)
        self.vram_warn_pct = float(vram_warn_pct or 0.0)
        self.vram_critical_pct = float(vram_critical_pct or 0.0)
        self.debounce_ticks = int(debounce_ticks or 0)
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
                "commit_pct": report.get("commit_pct", 0.0),
                "peak_pct": report["peak_pct"],
                "eff_ram_warn_pct": report.get("eff_ram_warn_pct"),
                "eff_ram_critical_pct": report.get("eff_ram_critical_pct"),
                "eff_vram_warn_pct": report.get("eff_vram_warn_pct"),
                "eff_vram_critical_pct": report.get("eff_vram_critical_pct"),
                "debounce": f"{report.get('consecutive_critical_ticks', 0)}/{report.get('eff_debounce_ticks', 3)}",
                "profile": report.get("hardware_profile"),
                "triggers": report["triggers"],
                "canaries_ok": report["bss_canaries_ok"],
                "engine": report["engine"],
            }
            with self.trace_path.open("a", encoding="utf-8") as fh:
                fh.write(json.dumps(rec, separators=(",", ":")) + "\n")
        except OSError:
            pass

    def sample_once(self) -> dict[str, Any]:
        """Take one live RAM + Commit + GPU VRAM sample, evaluate in C99 ABI v6, log, and enforce."""
        if self._sample_fn is not None:
            raw_s = self._sample_fn()
            if len(raw_s) >= 6:
                ram_u, ram_t, vram_u, vram_t, com_u, com_t = raw_s[:6]
            else:
                ram_u, ram_t, vram_u, vram_t = raw_s[:4]
                com_u, com_t = 0, 0
        else:
            ram_u, ram_t, com_u, com_t = probe_system_memory_full()
            vram_u, vram_t = probe_gpu_vram()
        report = evaluate_resource_guard(
            ram_used_bytes=ram_u,
            ram_total_bytes=ram_t,
            vram_used_bytes=vram_u,
            vram_total_bytes=vram_t,
            commit_used_bytes=com_u,
            commit_total_bytes=com_t,
            ram_warn_pct=self.ram_warn_pct,
            ram_critical_pct=self.ram_critical_pct,
            vram_warn_pct=self.vram_warn_pct,
            vram_critical_pct=self.vram_critical_pct,
            debounce_ticks=self.debounce_ticks,
        )
        self.last_report = report
        self._write_trace(report)
        verdict = report["verdict"]
        summary = (
            f"RAM {report['ram_pct']}% ({report['ram_used_mb']:.0f}/{report['ram_total_mb']:.0f} MB) | "
            f"VRAM {report['vram_pct']}% ({report['vram_used_mb']:.0f}/{report['vram_total_mb']:.0f} MB) | "
            f"Commit {report.get('commit_pct', 0.0)}% [{report['hardware_profile']}]"
        )
        if self._on_log is not None:
            self._on_log(
                "TRACE", "resource", f"Resource sample: {summary}",
                ram_pct=report["ram_pct"], vram_pct=report["vram_pct"],
                commit_pct=report.get("commit_pct", 0.0), verdict=verdict,
                profile=report["hardware_profile"], engine=report["engine"],
            )
        if verdict == "warn":
            now_m = time.monotonic()
            if (now_m - self._last_warn_ts) >= 5.0 or (int(report.get("trigger_flags") or 0) & FLAG_DEBOUNCING):
                self._last_warn_ts = now_m
                if self._on_log is not None:
                    self._on_log(
                        "WARN", "resource",
                        f"Resource boundary warning (RAM>={report['eff_ram_warn_pct']:.0f}% / "
                        f"VRAM>={report['eff_vram_warn_pct']:.0f}%): {summary}",
                        triggers=",".join(report["triggers"]),
                        debounce=f"{report['consecutive_critical_ticks']}/{report['eff_debounce_ticks']}",
                    )
                if self._on_event is not None:
                    self._on_event(report)
        elif verdict == "critical_stop":
            reason = (
                f"CRITICAL resource guard ({report['consecutive_critical_ticks']}/{report['eff_debounce_ticks']} ticks): "
                f"force-stopped turn to protect OS ({summary}, triggers={','.join(report['triggers']) or 'THRESHOLD'})."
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
        reset_resource_guard()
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
