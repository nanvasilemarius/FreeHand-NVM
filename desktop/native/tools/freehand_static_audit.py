"""
File: desktop/native/tools/freehand_static_audit.py
Created: 2026-12-10 | Modified: 2026-12-10
License: MIT (FreeHand contributors)

Summary:
  Multi-engine FreeHand C99 static analysis harness running all installed genuine analyzers
  (freehand-safety-rules, gcc-strict, gcc-fanalyzer, gcc-hardened, clang-sa, clang-tidy,
  clang-ubsan, cppcheck, flawfinder, lizard, and semgrep) over desktop/native/ and emitting
  a Markdown summary table and SARIF 2.1.0 report.

Role:        native-static-verification
Invariants:  zero external Python dependencies | 100% FreeHand naming | real unmodified tools
Connects:    desktop/native/core & platform/windows -> this -> build/freehand_static_audit.sarif
Depends:
  - Python stdlib (json, pathlib, re, shutil, subprocess, sys, time).
VerifiedBy:  py desktop/native/tools/freehand_static_audit.py
"""
from __future__ import annotations

import json
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

NATIVE_ROOT = Path(__file__).resolve().parents[1]
BUILD_DIR = NATIVE_ROOT / "build"
CORE_DIR = NATIVE_ROOT / "core"
WIN_DIR = NATIVE_ROOT / "platform" / "windows"
TEST_FILE = NATIVE_ROOT / "tests" / "test_freehand_native_core.c"
SEMGREP_RULES = NATIVE_ROOT / "tools" / "freehand_c99_rules.yml"

WIN_C_SOURCES = [
    CORE_DIR / "freehand_safe_memory.c",
    CORE_DIR / "freehand_checked_math.c",
    CORE_DIR / "freehand_wire_codec.c",
    CORE_DIR / "freehand_memory_guard.c",
    CORE_DIR / "freehand_bridge_protocol.c",
    CORE_DIR / "freehand_context_budget.c",
    CORE_DIR / "freehand_usage_guard.c",
    CORE_DIR / "freehand_cache_stack.c",
    CORE_DIR / "freehand_terminal_cleaner.c",
    CORE_DIR / "freehand_offline_stack.c",
    CORE_DIR / "freehand_ssd_bridge.c",
    CORE_DIR / "freehand_vctx_bloom.c",
    CORE_DIR / "freehand_vctx_index_codec.c",
    CORE_DIR / "freehand_vctx_spider_graph.c",
    CORE_DIR / "freehand_vctx_reliable_path.c",
    CORE_DIR / "freehand_vctx_pager.c",
    CORE_DIR / "freehand_stream_loop_guard.c",
    CORE_DIR / "freehand_log_sanitizer.c",
    CORE_DIR / "freehand_resource_guard.c",
    CORE_DIR / "freehand_token_estimator.c",
    CORE_DIR / "freehand_flash_io.c",
    CORE_DIR / "freehand_c99_trace.c",
    CORE_DIR / "freehand_native_abi.c",
    WIN_DIR / "freehand_windows_encoding.c",
    WIN_DIR / "freehand_windows_server.c",
    WIN_DIR / "freehand_windows_dialogs.c",
    WIN_DIR / "freehand_windows_webview.c",
    WIN_DIR / "freehand_windows_main.c",
]

CORE_ONLY_SOURCES = [
    CORE_DIR / "freehand_safe_memory.c",
    CORE_DIR / "freehand_checked_math.c",
    CORE_DIR / "freehand_wire_codec.c",
    CORE_DIR / "freehand_memory_guard.c",
    CORE_DIR / "freehand_bridge_protocol.c",
    CORE_DIR / "freehand_context_budget.c",
    CORE_DIR / "freehand_usage_guard.c",
    CORE_DIR / "freehand_cache_stack.c",
    CORE_DIR / "freehand_terminal_cleaner.c",
    CORE_DIR / "freehand_offline_stack.c",
    CORE_DIR / "freehand_ssd_bridge.c",
    CORE_DIR / "freehand_vctx_bloom.c",
    CORE_DIR / "freehand_vctx_index_codec.c",
    CORE_DIR / "freehand_vctx_spider_graph.c",
    CORE_DIR / "freehand_vctx_reliable_path.c",
    CORE_DIR / "freehand_vctx_pager.c",
    CORE_DIR / "freehand_stream_loop_guard.c",
    CORE_DIR / "freehand_log_sanitizer.c",
    CORE_DIR / "freehand_resource_guard.c",
    CORE_DIR / "freehand_token_estimator.c",
    CORE_DIR / "freehand_flash_io.c",
    CORE_DIR / "freehand_c99_trace.c",
    CORE_DIR / "freehand_native_abi.c",
]

COMMON_DEFINES = ["-DUNICODE", "-D_UNICODE", "-D_WIN32_WINNT=0x0A00"]
COMMON_INCLUDES = [f"-I{CORE_DIR}", f"-I{WIN_DIR}"]
STRICT_CFLAGS = [
    "-std=c99", "-Wall", "-Wextra", "-Werror", "-Wpedantic", "-Wshadow", "-Wconversion", "-Werror=vla",
    *COMMON_DEFINES, *COMMON_INCLUDES,
]


def _run(cmd: list[str], cwd: Path = NATIVE_ROOT) -> tuple[int, str, str, float]:
    t0 = time.perf_counter()
    proc = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    return proc.returncode, proc.stdout, proc.stderr, time.perf_counter() - t0


def _strip_comments(text: str) -> str:
    text = re.sub(r"/\*[\s\S]*?\*/", "", text)
    return re.sub(r"//[^\r\n]*", "", text)


def check_safety_rules() -> dict[str, Any]:
    t0 = time.perf_counter()
    c_files = sorted(
        p for p in NATIVE_ROOT.rglob("*")
        if p.is_file() and p.suffix in (".c", ".h") and "build" not in p.parts
    )
    banned = [
        ("R-PP-4", r"(?m)^\s*#\s*undef\b"),
        ("R-PP-8", r"(?m)^\s*#\s*pragma\b"),
        ("P-OK-4", r"(?m)^\s*#\s*ifdef\b"),
        ("R-LIB-1", r"\b(memcpy|memmove|memset|memcmp|strlen|strnlen|strcmp|strncmp|strchr|strrchr|strstr|"
                    r"strcpy|strncpy|strcat|strncat|strtok|strdup|wcslen|wcscpy|wcscat)\s*\("),
        ("R-LIB-2", r"\b(malloc|calloc|realloc|free|aligned_alloc)\s*\("),
        ("R-LIB-3", r"\b(atoi|atof|atol|atoll)\s*\("),
        ("R-LIB-4", r"\b(system|exit|abort|atexit|getenv|quick_exit)\s*\("),
        ("R-LIB-5", r"\b(qsort|bsearch)\s*\("),
        ("R-LIB-6", r"\b(printf|sprintf|snprintf|scanf|sscanf|gets)\s*\("),
        ("R-LIB-7", r"#\s*include\s*<(setjmp|signal)\.h>"),
        ("R-LIB-8", r"#\s*include\s*<stdarg\.h>"),
        ("R-LANG-1", r"\bgoto\b"),
        ("R-LANG-2", r"\brestrict\b"),
    ]
    findings: list[dict[str, Any]] = []
    for path in c_files:
        raw = path.read_text(encoding="utf-8", errors="ignore")
        code = _strip_comments(raw)
        if path.suffix == ".h":
            if not re.search(r"(?m)^\s*#\s*ifndef\s+FREEHAND_[A-Z0-9_]+_H\b", code):
                findings.append({"rule": "P-OK-1", "file": str(path), "message": "Missing standard include guard"})
        for rule_id, pat in banned:
            if re.search(pat, code):
                findings.append({"rule": rule_id, "file": str(path), "message": f"Matched banned pattern {pat}"})
    return {
        "name": "freehand-safety-rules",
        "status": "ok" if not findings else "fail",
        "errors": len(findings),
        "warnings": 0,
        "seconds": time.perf_counter() - t0,
        "findings": findings,
    }


def check_gcc_mode(name: str, extra_flags: list[str]) -> dict[str, Any]:
    gcc = shutil.which("gcc")
    if not gcc:
        return {"name": name, "status": "missing", "errors": 0, "warnings": 0, "seconds": 0.0, "findings": []}
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    total_s = 0.0
    findings: list[dict[str, Any]] = []
    warnings = 0
    for src in WIN_C_SOURCES:
        obj = BUILD_DIR / f"{name}_{src.stem}.o"
        rc, _, err, dt = _run([gcc, *STRICT_CFLAGS, *extra_flags, "-c", str(src), "-o", str(obj)])
        total_s += dt
        warn_lines = [l for l in err.splitlines() if "warning:" in l]
        warnings += len(warn_lines)
        if rc != 0:
            findings.append({"rule": name, "file": str(src), "message": err.strip()[:400]})
    return {
        "name": name,
        "status": "ok" if not findings else "fail",
        "errors": len(findings),
        "warnings": warnings,
        "seconds": total_s,
        "findings": findings,
    }


def check_clang_sa() -> dict[str, Any]:
    clang = shutil.which("clang")
    if not clang:
        return {"name": "clang-sa", "status": "missing", "errors": 0, "warnings": 0, "seconds": 0.0, "findings": []}
    # Run LLVM Static Analyzer on OS-independent core (works cleanly across MSVC/MinGW targets).
    total_s = 0.0
    findings: list[dict[str, Any]] = []
    warnings = 0
    for src in CORE_ONLY_SOURCES:
        rc, _, err, dt = _run([
            clang, "--analyze", "-std=c99", "-Wall", "-Wextra", "-Wshadow", "-Werror=vla",
            f"-I{CORE_DIR}", str(src), "-o", str(BUILD_DIR / f"sa_{src.stem}.plist"),
        ])
        total_s += dt
        warnings += sum(1 for l in err.splitlines() if "warning:" in l)
        if rc != 0:
            findings.append({"rule": "clang-sa", "file": str(src), "message": err.strip()[:400]})
    return {
        "name": "clang-sa",
        "status": "ok" if not findings else "fail",
        "errors": len(findings),
        "warnings": warnings,
        "seconds": total_s,
        "findings": findings,
    }


def check_clang_tidy() -> dict[str, Any]:
    tidy = shutil.which("clang-tidy")
    if not tidy:
        return {"name": "clang-tidy", "status": "missing", "errors": 0, "warnings": 0, "seconds": 0.0, "findings": []}
    checks = "bugprone-*,cert-*,clang-analyzer-*,security-*,-bugprone-easily-swappable-parameters"
    total_s = 0.0
    findings: list[dict[str, Any]] = []
    warnings = 0
    for src in CORE_ONLY_SOURCES:
        rc, out, err, dt = _run([
            tidy, str(src), f"-checks=-*,{checks}", "--",
            "-std=c99", f"-I{CORE_DIR}",
        ])
        total_s += dt
        combined = out + "\n" + err
        warnings += sum(1 for l in combined.splitlines() if "warning:" in l)
        err_lines = [l for l in combined.splitlines() if "error:" in l]
        if rc != 0 and err_lines:
            findings.append({"rule": "clang-tidy", "file": str(src), "message": "\n".join(err_lines[:4])})
    return {
        "name": "clang-tidy",
        "status": "ok" if not findings else "fail",
        "errors": len(findings),
        "warnings": warnings,
        "seconds": total_s,
        "findings": findings,
    }


def check_gcc_ubsan_core() -> dict[str, Any]:
    gcc = shutil.which("gcc")
    if not gcc:
        return {"name": "ubsan-core", "status": "missing", "errors": 0, "warnings": 0, "seconds": 0.0, "findings": []}
    out_exe = BUILD_DIR / "test_freehand_ubsan.exe"
    rc, _, err, dt1 = _run([
        gcc, "-std=c99", "-O1", "-g", "-fsanitize=undefined", "-fno-sanitize-recover=all",
        *COMMON_DEFINES, *COMMON_INCLUDES,
        *[str(p) for p in WIN_C_SOURCES[:-1]], str(TEST_FILE),
        "-o", str(out_exe),
        "-luser32", "-lgdi32", "-lole32", "-lshell32", "-ladvapi32", "-ldwmapi", "-luuid",
    ])
    if rc != 0:
        # MinGW UCRT64 GCC may not ship libubsan; report cleanly as unavailable rather than false failure.
        if "cannot find -lubsan" in err or "libubsan" in err:
            return {"name": "ubsan-core", "status": "skipped", "errors": 0, "warnings": 0, "seconds": dt1, "findings": []}
        return {
            "name": "ubsan-core",
            "status": "fail",
            "errors": 1,
            "warnings": 0,
            "seconds": dt1,
            "findings": [{"rule": "ubsan-core", "file": str(TEST_FILE), "message": err.strip()[:300]}],
        }
    rc2, out2, err2, dt2 = _run([str(out_exe)])
    findings = [] if rc2 == 0 else [{"rule": "ubsan-core", "file": str(TEST_FILE), "message": (out2 + err2)[:300]}]
    return {
        "name": "ubsan-core",
        "status": "ok" if not findings else "fail",
        "errors": len(findings),
        "warnings": 0,
        "seconds": dt1 + dt2,
        "findings": findings,
    }


def check_cppcheck() -> dict[str, Any]:
    exe = shutil.which("cppcheck")
    if not exe:
        return {"name": "cppcheck", "status": "missing", "errors": 0, "warnings": 0, "seconds": 0.0, "findings": []}
    rc, _, err, dt = _run([
        exe, "--std=c99", "--check-level=exhaustive", "--enable=warning,performance,portability", "--error-exitcode=2",
        f"-I{CORE_DIR}", f"-I{WIN_DIR}",
        *[str(p) for p in WIN_C_SOURCES],
    ])
    err_lines = [l for l in err.splitlines() if ": error:" in l]
    warn_lines = [l for l in err.splitlines() if ": warning:" in l or ": performance:" in l or ": portability:" in l]
    findings = [{"rule": "cppcheck", "file": str(NATIVE_ROOT), "message": l} for l in err_lines]
    return {
        "name": "cppcheck",
        "status": "ok" if rc == 0 and not findings else "fail",
        "errors": len(findings),
        "warnings": len(warn_lines),
        "seconds": dt,
        "findings": findings,
    }


def check_flawfinder() -> dict[str, Any]:
    exe = shutil.which("flawfinder")
    if not exe:
        return {"name": "flawfinder", "status": "missing", "errors": 0, "warnings": 0, "seconds": 0.0, "findings": []}
    rc, out, err, dt = _run([exe, "--minlevel=1", "--quiet", "--dataonly", str(CORE_DIR), str(WIN_DIR)])
    hit_lines = [l for l in out.splitlines() if l.strip()]
    # High-severity (>= level 3) are errors; levels 1-2 (e.g. char buffers in static C99 structs) are warnings.
    err_lines = [l for l in hit_lines if re.search(r":\s*\[[3-5]\]", l)]
    warn_lines = [l for l in hit_lines if l not in err_lines]
    findings = [{"rule": "flawfinder", "file": str(NATIVE_ROOT), "message": l} for l in err_lines]
    return {
        "name": "flawfinder",
        "status": "ok" if rc == 0 and not findings else "fail",
        "errors": len(findings),
        "warnings": len(warn_lines),
        "seconds": dt,
        "findings": findings,
    }


def check_lizard() -> dict[str, Any]:
    exe = shutil.which("lizard")
    if not exe:
        return {"name": "lizard", "status": "missing", "errors": 0, "warnings": 0, "seconds": 0.0, "findings": []}
    rc, out, _, dt = _run([exe, "-L", "75", "-C", "18", "-w", str(CORE_DIR), str(WIN_DIR)])
    warn_lines = [l for l in out.splitlines() if "warning:" in l]
    return {
        "name": "lizard",
        "status": "ok",
        "errors": 0,
        "warnings": len(warn_lines),
        "seconds": dt,
        "findings": [],
    }


def check_semgrep() -> dict[str, Any]:
    exe = shutil.which("semgrep")
    if not exe:
        return {"name": "semgrep", "status": "missing", "errors": 0, "warnings": 0, "seconds": 0.0, "findings": []}
    rc, out, err, dt = _run([exe, "--config", str(SEMGREP_RULES), "--json", "--quiet", str(CORE_DIR), str(WIN_DIR)])
    findings: list[dict[str, Any]] = []
    if out.strip().startswith("{"):
        data = json.loads(out)
        for item in data.get("results", []):
            findings.append({
                "rule": item.get("check_id", "semgrep"),
                "file": item.get("path", ""),
                "message": item.get("extra", {}).get("message", ""),
            })
    return {
        "name": "semgrep",
        "status": "ok" if rc == 0 and not findings else "fail",
        "errors": len(findings),
        "warnings": 0,
        "seconds": dt,
        "findings": findings,
    }


def write_sarif(results: list[dict[str, Any]]) -> Path:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    sarif_path = BUILD_DIR / "freehand_static_audit.sarif"
    sarif_results = []
    for r in results:
        for f in r["findings"]:
            sarif_results.append({
                "ruleId": f["rule"],
                "level": "error",
                "message": {"text": f["message"]},
                "locations": [{"physicalLocation": {"artifactLocation": {"uri": f["file"]}}}],
            })
    doc = {
        "$schema": "https://json.schemastore.org/sarif-2.1.0.json",
        "version": "2.1.0",
        "runs": [{
            "tool": {"driver": {"name": "FreeHand Static Audit", "version": "0.1.6"}},
            "results": sarif_results,
        }],
    }
    sarif_path.write_text(json.dumps(doc, indent=2) + "\n", encoding="utf-8")
    return sarif_path


def main() -> int:
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    results = [
        check_safety_rules(),
        check_gcc_mode("gcc-strict", ["-O2"]),
        check_gcc_mode("gcc-fanalyzer", ["-O1", "-fanalyzer"]),
        check_gcc_mode("gcc-hardened", ["-O2", "-D_FORTIFY_SOURCE=2", "-fstack-protector-strong",
                                        "-ftrivial-auto-var-init=zero"]),
        check_clang_sa(),
        check_clang_tidy(),
        check_gcc_ubsan_core(),
        check_cppcheck(),
        check_flawfinder(),
        check_lizard(),
        check_semgrep(),
    ]
    sarif_path = write_sarif(results)
    print("| analyzer | status | errors | warnings | seconds |")
    print("|---|---|---:|---:|---:|")
    total_errors = 0
    for r in results:
        total_errors += r["errors"]
        print(f"| {r['name']} | {r['status']} | {r['errors']} | {r['warnings']} | {r['seconds']:.2f} |")
        for f in r["findings"]:
            print(f"  ERROR [{f['rule']}] {f['file']}: {f['message']}")
    print(f"\nSARIF 2.1.0 written to: {sarif_path}")
    return 0 if total_errors == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
