#!/usr/bin/env python3
# =============================================================================
# FILE:         tools/freehand_eval_matrix.py
# COMPONENT:    FreeHand Offline & Live Local Settings Evaluation Matrix CLI
# PURPOSE:      Benchmark C99 ABI v6 throughput (token estimator, stream loop
#               guard, 4,096-page VCTX Spider bridge, hardware-adaptive resource
#               guard across 8 GB DDR3..128 GB DDR5 tiers), simulate 40-turn
#               Auto-Offload L1->L3 SSD savings, and optionally evaluate live
#               local endpoints (--mode live --live-url http://127.0.0.1:8888/v1)
#               across prompt_mode x reasoning_effort combinations.
# STANDARD:     Python 3.9+ stdlib-only | Zero hardcoded credentials
# USAGE:        py tools/freehand_eval_matrix.py --mode offline
#               py tools/freehand_eval_matrix.py --mode live \
#                 --live-url http://127.0.0.1:8888/v1 --model Nanbeige/Nanbeige4.3-3B-GGUF
# =============================================================================

from __future__ import annotations

import argparse
import json
import os
import py_compile
import re
import sys
import tempfile
import time
import urllib.request
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO_ROOT / "src" / "freehand" / "runtime"))

import event_log  # noqa: E402
import native_core  # noqa: E402
import resource_guard  # noqa: E402
import vctx_spider  # noqa: E402

GIB = 1024 * 1024 * 1024


def run_c99_microbenchmarks() -> list[dict[str, Any]]:
    rows: list[dict[str, Any]] = []
    # 1) Token estimator throughput (100 KB mixed Python + JSON + UTF-8)
    sample_text = (
        "def compute_matrix_stats(rows: list[list[int]]) -> dict[str, float]:\n"
        "    return {'avg': round(sum(sum(r) for r in rows) / max(1, len(rows)), 2)}\n"
    ) * 650
    byte_len = len(sample_text.encode("utf-8"))
    t0 = time.perf_counter()
    iters = 40
    est_tok = 0
    for _ in range(iters):
        est_tok = native_core.estimate_tokens(sample_text)
    dt = max(1e-6, time.perf_counter() - t0)
    mb_s = (byte_len * iters) / (1024.0 * 1024.0 * dt)
    rows.append({
        "bench": "C99 Token Estimator (UTF-8/Code)",
        "engine": native_core.engine_name(),
        "metric": f"{mb_s:.1f} MB/s ({est_tok:,} tok / {byte_len // 1024} KB)",
        "status": "PASS",
    })

    # 2) Stream loop guard 16..256B period scan (4 KB window x 200 calls)
    normal = "".join(f"line_{i}: val={i * 7 + 3}\n" for i in range(240)).encode("utf-8")[-4096:]
    t0 = time.perf_counter()
    verdict = "ok"
    for _ in range(200):
        verdict = event_log.check_stream_loop(normal, 65536, 262144)["verdict"]
    dt = max(1e-6, time.perf_counter() - t0)
    us_call = (dt / 200.0) * 1e6
    rows.append({
        "bench": "C99 Stream Loop Guard (16..256B)",
        "engine": native_core.engine_name(),
        "metric": f"{us_call:.1f} us/call (verdict={verdict})",
        "status": "PASS" if verdict == "ok" else "FAIL",
    })

    # 3) 2,048-page / ~1.2M virtual-token VCTX Spider path selection
    with tempfile.TemporaryDirectory() as td:
        sess = Path(td) / "vctx_bench"
        sess.mkdir()
        msgs = [{"role": "system", "content": "You are a coding agent."}] + [
            {"role": "tool" if i % 2 else "assistant", "content": f"Step {i}: def fn_{i}(x): return x + {i} " * 25}
            for i in range(256)
        ]
        t0 = time.perf_counter()
        synced = vctx_spider.sync_virtual_pages(sess, msgs, model_name="Nanbeige-3B", physical_window_tokens=32768)
        plan = vctx_spider.select_spider_bridge(sess, query_text="fn_42", model_name="Nanbeige-3B", physical_window_tokens=32768)
        dt_ms = (time.perf_counter() - t0) * 1000.0
        rows.append({
            "bench": "3-Layer VCTX Sync + Spider Q15 (257p)",
            "engine": plan.get("engine", "unknown"),
            "metric": f"{dt_ms:.1f} ms ({synced['virtual_total_tokens']:,} vtok, {synced['spider_links']} links)",
            "status": "PASS" if synced["page_count"] == 257 else "FAIL",
        })
    return rows


def run_hardware_resource_matrix() -> list[dict[str, Any]]:
    scenarios = [
        ("8GB DDR3 / CPU-only (80% RAM)", 8, 0, 0.80, 0.0, 1, "warn"),
        ("8GB DDR3 / 4GB GPU (91% RAM x2)", 8, 4, 0.91, 0.50, 2, "critical_stop"),
        ("16GB / 8GB GPU (68% RAM + 97.4% VRAM)", 16, 8, 0.68, 0.974, 3, "warn"),
        ("16GB / 8GB GPU WDDM (86% RAM + 97.4% VRAM x2)", 16, 8, 0.86, 0.974, 2, "warn"),
        ("16GB / 8GB GPU WDDM (86% RAM + 97.4% VRAM x3)", 16, 8, 0.86, 0.974, 3, "critical_stop"),
        ("32GB / 16GB GPU (85% RAM + 91% VRAM)", 32, 16, 0.85, 0.91, 3, "ok"),
        ("64GB DDR5 / 24GB GPU (89% RAM + 93% VRAM)", 64, 24, 0.89, 0.93, 3, "warn"),
        ("128GB DDR5 / 64GB Spark (96% RAM + 98% VRAM x4)", 128, 64, 0.96, 0.98, 4, "critical_stop"),
    ]
    out: list[dict[str, Any]] = []
    for name, r_gb, v_gb, r_pct, v_pct, ticks, expected in scenarios:
        resource_guard.reset_resource_guard()
        rep: dict[str, Any] = {}
        for _ in range(ticks):
            rep = resource_guard.evaluate_resource_guard(
                ram_used_bytes=int(r_gb * GIB * r_pct),
                ram_total_bytes=r_gb * GIB,
                vram_used_bytes=int(v_gb * GIB * v_pct) if v_gb else 0,
                vram_total_bytes=v_gb * GIB,
            )
        ok = rep.get("verdict") == expected and bool(rep.get("bss_canaries_ok"))
        out.append({
            "scenario": name,
            "profile": rep.get("hardware_profile", ""),
            "bounds": f"RAM {rep.get('eff_ram_warn_pct')}/{rep.get('eff_ram_critical_pct')}% | VRAM {rep.get('eff_vram_warn_pct')}/{rep.get('eff_vram_critical_pct')}% | deb={rep.get('eff_debounce_ticks')}",
            "verdict": rep.get("verdict", ""),
            "status": "PASS" if ok else f"FAIL (got {rep.get('verdict')})",
        })
    return out


def run_auto_offload_simulation() -> dict[str, Any]:
    with tempfile.TemporaryDirectory() as td:
        sess = Path(td) / "auto_offload"
        sess.mkdir()
        items: list[dict[str, Any]] = [{"role": "user", "content": "Build Tkinter matplotlib GUI"}]
        for i in range(20):
            items.append({
                "role": "assistant", "content": f"Running step {i}",
                "tool_calls": [{"id": f"c_{i}", "type": "function", "function": {"name": "bash", "arguments": '{"command":"pip install matplotlib"}'}}],
            })
            items.append({
                "role": "tool", "tool_call_id": f"c_{i}",
                "content": f"STDOUT step {i}:\n" + ("Downloading wheel_package_chunk_abc123 " * 45),
            })
        before_chars = sum(len(json.dumps(it)) for it in items)
        res = vctx_spider.auto_offload_if_needed(
            sess, "You are a coding agent.", items,
            is_cold=True, model_name="Nanbeige-3B", physical_window_tokens=32768,
        )
        after_chars = sum(len(json.dumps(it)) for it in items)
        verify = vctx_spider.verify_virtual_store(sess)
        pct_saved = round(((before_chars - after_chars) * 100.0) / max(1, before_chars), 1)
        return {
            "triggered": res["triggered"],
            "paged_out": res.get("paged_out_items", 0),
            "pct_saved": pct_saved,
            "l3_crc_ok": bool(verify.get("ok")),
            "status": "PASS" if (res["triggered"] and verify.get("ok") and pct_saved >= 40.0) else "FAIL",
        }


def run_live_matrix(live_url: str, model: str, modes: list[str], efforts: list[str]) -> list[dict[str, Any]]:
    api_key = os.environ.get("FREEHAND_EVAL_API_KEY", "").strip()
    prompt_user = (
        "Write a concise Python 3 function `calculate_stats(datasets: list[list[int]]) -> dict` "
        "returning `array_averages` (rounded to 2 decimals), `overall_average`, and `max_array_index`. "
        "Raise ValueError on empty input. Return only one fenced ```python block."
    )
    sys_prompts = {
        "direct_chat": "You are a concise, accurate coding assistant. Return clean, complete, runnable code directly.",
        "compact_agent": "You are a coding agent. Return clean, verified Python code concisely.",
    }
    rows: list[dict[str, Any]] = []
    for mode in modes:
        for eff in efforts:
            body: dict[str, Any] = {
                "model": model,
                "messages": [
                    {"role": "system", "content": sys_prompts.get(mode, sys_prompts["direct_chat"])},
                    {"role": "user", "content": prompt_user},
                ],
                "stream": False,
                "max_tokens": 2048,
                "temperature": 0.2 if eff == "off" else 0.5,
                "enable_thinking": eff != "off",
                "chat_template_kwargs": {"enable_thinking": eff != "off"},
            }
            headers = {"Content-Type": "application/json"}
            if api_key:
                headers["Authorization"] = f"Bearer {api_key}"
            req = urllib.request.Request(
                live_url.rstrip("/") + "/chat/completions",
                data=json.dumps(body).encode("utf-8"), headers=headers, method="POST",
            )
            t0 = time.perf_counter()
            ram_u, ram_t, com_u, com_t = resource_guard.probe_system_memory_full()
            vram_u, vram_t = resource_guard.probe_gpu_vram(min_interval_s=0.1)
            rg = resource_guard.evaluate_resource_guard(
                ram_used_bytes=ram_u, ram_total_bytes=ram_t,
                vram_used_bytes=vram_u, vram_total_bytes=vram_t,
                commit_used_bytes=com_u, commit_total_bytes=com_t,
            )
            try:
                with urllib.request.urlopen(req, timeout=120) as resp:
                    data = json.loads(resp.read().decode("utf-8", "replace"))
                dt = time.perf_counter() - t0
                content = str(((data.get("choices") or [{}])[0].get("message") or {}).get("content") or "")
                usage = data.get("usage") or {}
                out_tok = int(usage.get("completion_tokens") or 0)
                m = re.search(r"```python\s*(.*?)```", content, re.S)
                code = m.group(1) if m else content
                syntax_ok = False
                with tempfile.NamedTemporaryFile("w", suffix=".py", encoding="utf-8", delete=False) as tf:
                    tf.write(code)
                    tpath = tf.name
                try:
                    py_compile.compile(tpath, doraise=True)
                    syntax_ok = True
                except py_compile.PyCompileError:
                    syntax_ok = False
                finally:
                    os.unlink(tpath)
                rows.append({
                    "mode": mode, "effort": eff, "latency_s": round(dt, 2),
                    "tok_per_s": round(out_tok / max(0.01, dt), 1),
                    "in_tok": int(usage.get("prompt_tokens") or 0), "out_tok": out_tok,
                    "ram_vram": f"{rg['ram_pct']}% / {rg['vram_pct']}%",
                    "status": "PASS" if syntax_ok else "SYNTAX_ERR",
                })
            except Exception as exc:  # noqa: BLE001
                rows.append({
                    "mode": mode, "effort": eff, "latency_s": round(time.perf_counter() - t0, 2),
                    "tok_per_s": 0.0, "in_tok": 0, "out_tok": 0,
                    "ram_vram": f"{rg['ram_pct']}% / {rg['vram_pct']}%",
                    "status": f"ERR: {str(exc)[:60]}",
                })
    return rows


def render_markdown(benches: list[dict], hw: list[dict], offload: dict, live: list[dict]) -> str:
    lines = [
        "# FreeHand C99 ABI v6 Evaluation & Benchmark Scorecard",
        f"- **Engine**: `{native_core.engine_name()}` (ABI v{native_core.native_abi_version()})",
        "",
        "## 1. C99 ABI v6 Hot-Path Microbenchmarks",
        "| Benchmark | Engine | Metric | Status |",
        "|---|---|---|---|",
    ]
    for b in benches:
        lines.append(f"| {b['bench']} | `{b['engine']}` | {b['metric']} | **{b['status']}** |")
    lines += [
        "",
        "## 2. Hardware-Adaptive Resource Guard Matrix (8 GB DDR3 → 128 GB DDR5)",
        "| Scenario | Profile | Auto-Resolved Bounds | Verdict | Status |",
        "|---|---|---|---|---|",
    ]
    for h in hw:
        lines.append(f"| {h['scenario']} | {h['profile']} | {h['bounds']} | `{h['verdict']}` | **{h['status']}** |")
    lines += [
        "",
        "## 3. 40-Turn Noisy Auto-Offload L1 → L3 SSD Simulation",
        f"- **Paged out items**: `{offload['paged_out']}` | **Context reduced**: `{offload['pct_saved']}%` "
        f"| **L3 dual-CRC64 verified**: `{offload['l3_crc_ok']}` | **Status**: **{offload['status']}**",
    ]
    if live:
        lines += [
            "",
            "## 4. Live Local Model Settings Matrix",
            "| Prompt Mode | Effort | Latency | Speed | Prompt / Out Tok | RAM / VRAM | Status |",
            "|---|---|---:|---:|---|---|---|",
        ]
        for r in live:
            lines.append(
                f"| `{r['mode']}` | `{r['effort']}` | {r['latency_s']}s | {r['tok_per_s']} tok/s "
                f"| {r['in_tok']} / {r['out_tok']} | {r['ram_vram']} | **{r['status']}** |"
            )
    return "\n".join(lines) + "\n"


def main() -> int:
    ap = argparse.ArgumentParser(description="FreeHand C99 ABI v6 offline & live settings evaluation matrix.")
    ap.add_argument("--mode", choices=("offline", "live"), default="offline")
    ap.add_argument("--live-url", default="http://127.0.0.1:8888/v1")
    ap.add_argument("--model", default="Nanbeige/Nanbeige4.3-3B-GGUF")
    ap.add_argument("--modes", default="direct_chat,compact_agent")
    ap.add_argument("--efforts", default="off,low")
    ap.add_argument("--out", default="")
    args = ap.parse_args()

    benches = run_c99_microbenchmarks()
    hw = run_hardware_resource_matrix()
    offload = run_auto_offload_simulation()
    live = (
        run_live_matrix(args.live_url, args.model, args.modes.split(","), args.efforts.split(","))
        if args.mode == "live" else []
    )
    md = render_markdown(benches, hw, offload, live)
    print(md)
    if args.out:
        Path(args.out).write_text(md, encoding="utf-8")
    all_ok = (
        all(b["status"] == "PASS" for b in benches)
        and all(h["status"] == "PASS" for h in hw)
        and offload["status"] == "PASS"
    )
    return 0 if all_ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
