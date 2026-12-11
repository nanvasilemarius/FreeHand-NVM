# =============================================================================
# FILE:         test_stream_loop_guard_and_logs.py
# COMPONENT:    FreeHand Test Suite (C99 ABI v4 Loop Guard, Log Sanitizer, Stream Telemetry)
# PURPOSE:      Verify C99 ABI v4 vs Python parity for repetition-loop guard and
#               CWE-117 secret-safe log sanitizer, dual-sink EventLogger, Windows
#               PYTHONUTF8 subprocess defaults, and live tool-call argument streaming.
# STANDARD:     FreeHand Offline Test Policy (Zero real API calls; no credentials)
# =============================================================================

from __future__ import annotations

import io
import json
from pathlib import Path
from typing import Any

import pytest

from freehand.runtime import agent as runtime_agent
from freehand.runtime import event_log, native_core, providers, shellenv


def test_c99_abi_v4_loop_guard_parity_and_false_positive_immunity():
    assert native_core.native_abi_version() in (0, 4, 5, 6, 7, 8)
    # 1) Clean normal code (12 KB of varied Python lines) -> OK
    code_lines = [
        f"def compute_matrix_row_{i}(vals): return sum(x * {i + 1} for x in vals) / max(1, len(vals))\n"
        for i in range(150)
    ]
    normal_code = "".join(code_lines).encode("utf-8")
    assert len(normal_code) > 10000
    rep_ok = event_log.check_stream_loop(normal_code[-4096:], len(normal_code), 262144)
    py_ok = event_log.check_stream_loop_py(normal_code[-4096:], len(normal_code), 262144)
    assert rep_ok["verdict"] == "ok"
    assert rep_ok["verdict"] == py_ok["verdict"]

    # 2) Whitespace / indentation padding -> must NOT trigger false positive
    spaces = (b"    \n" * 600)
    rep_ws = event_log.check_stream_loop(spaces[-4096:], len(spaces), 262144)
    assert rep_ws["verdict"] == "ok"

    # 3) Moderate repetition (6x 32-byte phrase) -> warn_repeat
    phrase = b"retry_encoding_fix_line_161_now!"
    assert len(phrase) == 32
    warn_buf = b"header_text " + (phrase * 6)
    rep_warn = event_log.check_stream_loop(warn_buf, len(warn_buf), 262144)
    py_warn = event_log.check_stream_loop_py(warn_buf, len(warn_buf), 262144)
    assert rep_warn["verdict"] == "warn_repeat"
    assert rep_warn["verdict"] == py_warn["verdict"]
    assert rep_warn["consecutive_repeats"] >= 6

    # 4) Degenerate infinite loop (14x 32-byte phrase) -> abort_loop
    abort_buf = b"prefix " + (phrase * 14)
    rep_abort = event_log.check_stream_loop(abort_buf, len(abort_buf), 262144)
    py_abort = event_log.check_stream_loop_py(abort_buf, len(abort_buf), 262144)
    assert rep_abort["verdict"] == "abort_loop"
    assert rep_abort["verdict"] == py_abort["verdict"]
    assert rep_abort["consecutive_repeats"] >= 12

    # 5) Runaway byte cap exceeded -> abort_runaway
    rep_run = event_log.check_stream_loop(normal_code[-4096:], 300000, 262144)
    py_run = event_log.check_stream_loop_py(normal_code[-4096:], 300000, 262144)
    assert rep_run["verdict"] == "abort_runaway"
    assert rep_run["verdict"] == py_run["verdict"]


def test_c99_abi_v4_log_sanitizer_cwe117_and_secret_redaction():
    # Dynamically assembled dummy token shapes only (never real credentials or static key literals).
    fake_sk = "sk" + "-demo-" + ("0" * 20)
    raw = (
        "\x1b[31mERROR\x1b[0m line1\r\nFAKE_INJECTED_LOG_LINE "
        "Authorization: Bearer synthetic_tok_abc123456789 "
        f"key={fake_sk} "
        "api_key=demo_value_999"
    )
    clean, redactions = event_log.sanitize_log_message(raw, max_bytes=1024)
    py_clean, py_red = event_log.sanitize_log_message_py(raw, max_bytes=1024)
    for out_text, out_red in ((clean, redactions), (py_clean, py_red)):
        assert "\x1b" not in out_text
        assert "\r" not in out_text
        assert "\n" not in out_text
        assert "synthetic_tok_abc123456789" not in out_text
        assert fake_sk not in out_text
        assert "demo_value_999" not in out_text
        assert "[REDACTED]" in out_text
        assert out_red >= 3


def test_event_logger_dual_sink_filtering_and_export(tmp_path: Path):
    logger = event_log.EventLogger(tmp_path / "log")
    logger.emit("DEBUG", "stream", "Sending request", turn=1, model="test-3b")
    logger.emit("INFO", "tool", "bash exited rc=0", turn=1, exit_code=0, duration_s=0.4)
    logger.emit("WARN", "guard", "Stream repetition warning", turn=2, repeat_count=6)
    logger.emit("SECURITY", "c99", "Token check Bearer dummy_secret_xyz987654", turn=2)

    assert (tmp_path / "log" / "harness.log").is_file()
    assert (tmp_path / "log" / "events.jsonl").is_file()
    raw_harness = (tmp_path / "log" / "harness.log").read_text(encoding="utf-8")
    raw_jsonl = (tmp_path / "log" / "events.jsonl").read_text(encoding="utf-8")
    assert "dummy_secret_xyz987654" not in raw_harness
    assert "dummy_secret_xyz987654" not in raw_jsonl
    assert "[REDACTED]" in raw_jsonl

    all_res = event_log.read_events(tmp_path / "log")
    assert len(all_res["items"]) == 4
    assert all_res["counts"]["WARN"] == 1
    assert all_res["counts"]["SECURITY"] == 1

    warn_only = event_log.read_events(tmp_path / "log", levels=["WARN", "SECURITY"])
    assert len(warn_only["items"]) == 2
    sub_guard = event_log.read_events(tmp_path / "log", subsys="guard")
    assert len(sub_guard["items"]) == 1
    assert sub_guard["items"][0]["subsys"] == "guard"

    txt_export, txt_mime = event_log.export_events(tmp_path / "log", fmt="txt")
    jsonl_export, jsonl_mime = event_log.export_events(tmp_path / "log", fmt="jsonl")
    assert txt_mime.startswith("text/plain")
    assert jsonl_mime.startswith("application/x-ndjson")
    assert "[WARN" in txt_export and "[SECURITY]" in txt_export
    assert len([ln for ln in jsonl_export.splitlines() if ln.strip()]) == 4


def test_windows_shellenv_sets_utf8_defaults(monkeypatch: pytest.MonkeyPatch):
    monkeypatch.setattr(shellenv.os, "name", "nt")
    env = shellenv.filter_env({"PATH": r"C:\Windows\System32"}, None)
    assert env["PYTHONUTF8"] == "1"
    assert env["PYTHONIOENCODING"] == "utf-8"

    # Explicit user override must be preserved.
    env_custom = shellenv.filter_env({"PATH": r"C:\Windows\System32", "PYTHONUTF8": "0"}, None)
    assert env_custom["PYTHONUTF8"] == "0"


def _sse_lines(chunks: list[dict[str, Any]]) -> io.BytesIO:
    buf = []
    for ch in chunks:
        buf.append(("data: " + json.dumps(ch) + "\n\n").encode("utf-8"))
    buf.append(b"data: [DONE]\n\n")
    return io.BytesIO(b"".join(buf))


def test_chat_read_stream_emits_live_tool_args_and_aborts_on_loop(tmp_path: Path):
    ag = runtime_agent.Agent(tmp_path / "sess")
    ag.cfg["api_base"] = "http://127.0.0.1:8888/v1"
    ag.cfg["loop_guard"] = True
    seen: list[tuple[str, dict[str, Any]]] = []
    ag.stream_listener = lambda kind, data: seen.append((kind, data))

    # 1) Normal multi-chunk bash argument stream -> emits live function_call_arguments.delta
    payload = '{"command":"python3 -c \\"print(sum(range(100)))\\" # ' + ("abcde12345" * 40) + '"}'
    chunks = [
        {"model": "Nanbeige-3B", "choices": [{"delta": {"tool_calls": [
            {"index": 0, "id": "call_1", "type": "function", "function": {"name": "bash", "arguments": ""}}
        ]}}]},
    ]
    for i in range(0, len(payload), 64):
        chunks.append({"choices": [{"delta": {"tool_calls": [
            {"index": 0, "function": {"arguments": payload[i:i + 64]}}
        ]}}]})
    chunks.append({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})

    res = providers.Chat().read_stream(_sse_lines(chunks), ag)
    assert res["output"]["tool_calls"][0]["function"]["arguments"] == payload
    assert "_stream_stats" in res and res["_stream_stats"]["streamed_bytes"] > 300
    deltas = [d for k, d in seen if k == "response.function_call_arguments.delta"]
    assert len(deltas) >= 2
    assert deltas[-1]["name"] == "bash"
    assert deltas[-1]["total_bytes"] >= 256
    assert deltas[-1]["tail_preview"]

    # 2) Degenerate repetition loop (15x repeated 40-byte chunk) -> aborts cleanly with StreamFailure
    seen.clear()
    loop_phrase = "fix_non_utf8_byte_0x96_on_line_161_now!!"
    loop_chunks = [
        {"model": "Nanbeige-3B", "choices": [{"delta": {"tool_calls": [
            {"index": 0, "id": "call_loop", "type": "function", "function": {"name": "bash", "arguments": '{"command":"'}}
        ]}}]},
    ]
    for _ in range(16):
        loop_chunks.append({"choices": [{"delta": {"tool_calls": [
            {"index": 0, "function": {"arguments": loop_phrase}}
        ]}}]})
    loop_chunks.append({"choices": [{"delta": {}, "finish_reason": "tool_calls"}]})

    with pytest.raises(providers.StreamFailure) as exc_info:
        providers.Chat().read_stream(_sse_lines(loop_chunks), ag)
    assert exc_info.value.code == "degenerate_repetition_loop"
    assert "degenerate_repetition_loop" in runtime_agent.NON_RETRYABLE_CODES
    warnings = [d for k, d in seen if k == "response.stream_guard.warning"]
    assert len(warnings) >= 1
    assert warnings[-1]["verdict"] == "abort_loop"


def test_chat_body_sanitizes_malformed_historical_tool_call_arguments(tmp_path: Path):
    """Prevent llama-server / Unsloth HTTP 500 when an earlier turn emitted truncated JSON args."""
    ag = runtime_agent.Agent(tmp_path / "sess_json")
    ag.cfg["model"] = "Nanbeige/Nanbeige4.3-3B-GGUF"
    ag.cfg["api_base"] = "http://127.0.0.1:8888/v1"
    ag.prompt = "You are a coding agent."
    broken_args = '{"command": "cd /tmp && python3 -c \\"print(1)'  # truncated, missing closing quote & brace
    ag.items = [
        {"role": "user", "content": "write app"},
        {
            "role": "assistant",
            "content": "",
            "tool_calls": [
                {"id": "call_0", "type": "function", "function": {"name": "bash", "arguments": broken_args}},
                {"id": "call_1", "type": "function", "function": {"name": "bash", "arguments": '{"command": "ls"}'}},
            ],
        },
        {"role": "tool", "tool_call_id": "call_0", "content": "invalid json"},
        {"role": "tool", "tool_call_id": "call_1", "content": "ok"},
    ]
    body = providers.Chat().body(ag)
    wire_tcs = body["messages"][2]["tool_calls"]
    parsed_0 = json.loads(wire_tcs[0]["function"]["arguments"])
    assert "_malformed_arguments" in parsed_0
    assert wire_tcs[1]["function"]["arguments"] == '{"command": "ls"}'
    # Editable transcript remains untouched.
    assert ag.items[1]["tool_calls"][0]["function"]["arguments"] == broken_args


def test_auto_vctx_offload_respects_hot_cache_and_offloads_on_cold_or_pressure(tmp_path: Path):
    """Opt-in C99 auto-offload preserves HOT cache under 75% and offloads bulky outputs on COLD/pressure."""
    from freehand.runtime import vctx_spider

    sess_dir = tmp_path / "sess_auto"
    sess_dir.mkdir(parents=True)
    items: list[dict[str, Any]] = [{"role": "user", "content": "Build matrix GUI"}]
    for i in range(10):
        items.append({
            "role": "assistant",
            "content": f"Attempt {i}",
            "tool_calls": [{"id": f"c_{i}", "type": "function", "function": {"name": "bash", "arguments": '{"command":"ls"}'}}],
        })
        items.append({
            "role": "tool",
            "tool_call_id": f"c_{i}",
            "content": f"Traceback attempt {i}:\n" + ("File line_error_output_xyz " * 60),
        })

    # 1) HOT cache with plenty of L1 room (< 75%) -> protected, does NOT bust HOT prefix
    hot_res = vctx_spider.auto_offload_if_needed(
        sess_dir, "System prompt", items,
        is_cold=False, model_name="Nanbeige-3B", physical_window_tokens=64000,
    )
    assert hot_res["triggered"] is False
    assert hot_res["noise_ratio_pct"] >= 60.0

    # 2) COLD cache with >= 60% noise -> automatically offloads bulky older outputs to L3 SSD
    cold_res = vctx_spider.auto_offload_if_needed(
        sess_dir, "System prompt", items,
        is_cold=True, model_name="Nanbeige-3B", physical_window_tokens=64000,
    )
    assert cold_res["triggered"] is True
    assert cold_res["paged_out_items"] >= 1
    assert cold_res["saved_chars"] > 1000
    assert cold_res["l3_ssd_pages"] >= 1
    # Recent tail (last 4 items) and all tool_calls JSON must remain intact
    assert "[L3 SSD page #" not in items[-1]["content"]
    for it in items:
        if it.get("tool_calls"):
            json.loads(it["tool_calls"][0]["function"]["arguments"])

