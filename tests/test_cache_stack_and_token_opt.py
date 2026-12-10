"""
File:        tests/test_cache_stack_and_token_opt.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  Offline automated verification suite for FreeHand's Flat-Stack Prefix Index, HOT/COLD
  KV-cache break-even economics, ANSI/progress-bar terminal output cleaner, multi-vendor
  provider prompt-caching fixes, human-triggered Observation Masking, loopback-only local
  llama.cpp disk KV slot save/restore, and expanded BibTeX literature integrity.

Role:        unit-verification
Invariants:  100% offline (zero live network or model API calls) | deterministic timestamps & fixtures
Connects:    runtime/cache_stack.py, runtime/providers.py, control.py, docs/references.bib -> this
Depends:
  - pytest & Python stdlib (http.server, json, threading, pathlib).
Expected:    Every assertion passes cleanly on global Python 3.14+ with zero skipped core invariants.
Importance:  High — guards against silent prompt-cache regressions and token-cost leaks.
VerifiedBy:  pytest -q tests/test_cache_stack_and_token_opt.py
"""
from __future__ import annotations

from http.server import BaseHTTPRequestHandler, HTTPServer
import json
from pathlib import Path
import threading
from types import SimpleNamespace

from freehand.control import Controller
from freehand.runtime import cache_stack, providers


def test_flat_cache_stack_prefix_chain_and_divergence_detection():
    # Static system prompt shared across turns.
    system_prompt = "You are a coding agent."
    # Single bash tool schema.
    tool_specifications = [{"name": "bash", "parameters": {"type": "object"}}]
    # First turn transcript items.
    turn_one_items = [
        {"role": "user", "content": "Inspect project"},
        {"role": "assistant", "content": "Running ls"},
        {"role": "tool", "content": "README.md\nsrc/"},
    ]
    # Second turn transcript items modifying index 2 (middle divergence).
    turn_two_items = [
        {"role": "user", "content": "Inspect project"},
        {"role": "assistant", "content": "Running ls"},
        {"role": "tool", "content": "MODIFIED OUTPUT"},
    ]
    # Flat stack built for turn one.
    stack_one = cache_stack.FlatCacheStack.build(system_prompt, tool_specifications, turn_one_items)
    # Flat stack built for turn two.
    stack_two = cache_stack.FlatCacheStack.build(system_prompt, tool_specifications, turn_two_items)
    # Exact prefix match count and tokens (pinned base + item 0 + item 1 = 3 frames).
    matched_frames, matched_tokens = stack_two.longest_prefix_match(stack_one.prefix_hashes)
    assert matched_frames == 3
    assert matched_tokens > 0
    assert stack_one.top_hash != stack_two.top_hash


def test_hot_vs_cold_cache_economics_and_breakeven_turns():
    # HOT cache scenario: 60s elapsed out of 300s TTL; pruning 40K out of 100K costs a 60K cache write.
    hot_report = cache_stack.compute_cache_economics(
        input_tokens=100_000,
        cached_tokens=85_000,
        remaining_after_prune_tokens=60_000,
        pruned_tokens=40_000,
        input_rate_per_tok=5e-6,
        cached_rate_per_tok=0.5e-6,
        write_rate_per_tok=6.25e-6,
        last_cache_ts=1000.0,
        ttl_s=300,
        matched_prefix_frames=4,
        now_ts=1060.0,
    )
    assert hot_report["cache_state"] == "hot"
    assert hot_report["ttl_remaining_s"] == 240
    assert hot_report["cache_hit_pct"] == 85.0
    assert hot_report["prune_breakeven_turns"] == 19
    assert hot_report["recommendation"] == "wait_cache_hot"

    # COLD resume scenario: user returns 2 days later (172800s); cache-bust penalty is $0.
    cold_report = cache_stack.compute_cache_economics(
        input_tokens=100_000,
        cached_tokens=85_000,
        remaining_after_prune_tokens=60_000,
        pruned_tokens=40_000,
        input_rate_per_tok=5e-6,
        cached_rate_per_tok=0.5e-6,
        write_rate_per_tok=6.25e-6,
        last_cache_ts=1000.0,
        ttl_s=300,
        matched_prefix_frames=4,
        now_ts=173_800.0,
    )
    assert cold_report["cache_state"] == "cold"
    assert cold_report["prune_bust_cost_usd"] == 0.0
    assert cold_report["prune_breakeven_turns"] == 0
    assert cold_report["recommendation"] == "safe_cold_resume"


def test_clean_terminal_output_strips_ansi_and_progress_redraws():
    # Synthetic noisy terminal output with ANSI colors, OSC hyperlinks, and CR download bar redraws.
    noisy_output = (
        "\x1b[32mPASS\x1b[0m tests/test_core.py\n"
        "Downloading 10%\rDownloading 50%\rDownloading 100%\n\n\n\n\n"
        "\x1b]0;Window Title\x07Done.\n"
    )
    cleaned_text, characters_removed = cache_stack.clean_terminal_output(noisy_output)
    assert "\x1b" not in cleaned_text
    assert "Downloading 10%" not in cleaned_text
    assert "Downloading 100%" in cleaned_text
    assert "PASS tests/test_core.py" in cleaned_text
    assert "Done." in cleaned_text
    assert characters_removed > 30


def test_provider_chat_prompt_cache_key_ttl_and_usage_normalization():
    # Minimal mock agent object for testing Chat.body() and Chat.usage().
    mock_agent = SimpleNamespace(
        cfg={
            "model": "anthropic/claude-sonnet-4-6",
            "api_base": "https://openrouter.ai/api/v1",
            "stream": True,
            "cache_ttl": "1h",
            "prompt_cache_key": True,
        },
        prompt="System instructions.",
        items=[
            {"role": "user", "content": "Hello"},
            {"role": "assistant", "content": "Hi"},
            {"role": "user", "content": "Next step"},
        ],
        tools=[{"name": "bash", "description": "Run shell", "parameters": {"type": "object"}}],
        meta={"session_id": "00000000-0000-0000-0000-000000000123"},
        request_ends=[1, 2],
    )
    chat_provider = providers.Chat()
    body = chat_provider.body(mock_agent)
    # Verify extended 1h ephemeral cache_control breakpoint was attached.
    first_content = body["messages"][0]["content"]
    assert isinstance(first_content, list)
    assert first_content[-1]["cache_control"] == {"type": "ephemeral", "ttl": "1h"}

    # Verify OpenAI-compatible loopback host receives prompt_cache_key.
    mock_agent.cfg["api_base"] = "http://127.0.0.1:8000/v1"
    mock_agent.cfg["model"] = "qwen3"
    local_body = chat_provider.body(mock_agent)
    assert local_body["prompt_cache_key"] == "00000000-0000-0000-0000-000000000123"

    # Verify multi-vendor usage normalization (Gemini/DeepSeek/Anthropic keys).
    normalized = chat_provider.usage({
        "prompt_tokens": 12000,
        "cached_content_token_count": 9000,
        "cache_creation_input_tokens": 1500,
        "completion_tokens": 300,
    })
    assert normalized["input_tokens"] == 12000
    assert normalized["input_tokens_details"]["cached_tokens"] == 9000
    assert normalized["input_tokens_details"]["cache_write_tokens"] == 1500


def test_llamacpp_kv_slot_store_enforces_loopback_and_roundtrips():
    # Non-loopback host must be refused safely without network I/O.
    remote_store = cache_stack.LlamaCppKvSlotStore("https://remote.example.com/v1")
    assert remote_store.is_loopback is False
    assert remote_store.save_slot("sess1", "abcdef1234567890") is None

    # Local loopback mock llama.cpp slot endpoint.
    recorded_actions: list[tuple[str, str]] = []

    class _MockSlotHandler(BaseHTTPRequestHandler):
        def do_POST(self):
            length = int(self.headers.get("Content-Length") or 0)
            payload = json.loads(self.rfile.read(length).decode("utf-8"))
            recorded_actions.append((self.path, payload["filename"]))
            reply = json.dumps({"n_saved": 1024, "filename": payload["filename"]}).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(reply)))
            self.end_headers()
            self.wfile.write(reply)

        def log_message(self, format, *args):
            pass

    server = HTTPServer(("127.0.0.1", 0), _MockSlotHandler)
    port = server.server_address[1]
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        local_store = cache_stack.LlamaCppKvSlotStore(f"http://127.0.0.1:{port}/v1")
        assert local_store.is_loopback is True
        saved = local_store.save_slot("sess-42", "deadbeef1234567890")
        restored = local_store.restore_slot("sess-42", "deadbeef1234567890")
        assert saved is not None and saved["n_saved"] == 1024
        assert restored is not None
        assert recorded_actions[0][0] == "/slots/0?action=save"
        assert recorded_actions[1][0] == "/slots/0?action=restore"
        assert recorded_actions[0][1] == "fh_kv_sess-42_deadbeef12345678.bin"
    finally:
        server.shutdown()
        server.server_close()


def test_controller_observation_masking_preserves_recent_turns(tmp_path):
    # Create an isolated lightweight Controller stub without calling any real model API.
    session_dir = tmp_path / "sess"
    session_dir.mkdir()
    saved_flag = {"saved": False}
    big_log = "x" * 2000
    items = [
        {"role": "user", "content": "start"},
        {"type": "function_call", "name": "bash", "arguments": '{"command":"ls"}'},
        {"type": "function_call_output", "output": big_log},
        {"role": "assistant", "content": "mid"},
        {"type": "function_call_output", "output": big_log},
        {"role": "user", "content": "recent1"},
        {"type": "function_call_output", "output": big_log},
    ]
    fake_agent = SimpleNamespace(
        items=items,
        prompt="You are a coding agent.",
        tools=[],
        cfg={"context_window": 200000, "model": "claude-opus-5-5"},
        meta={"last_context_tokens": 5000, "input_tokens": 10000, "cached_tokens": 8000, "cache_write_tokens": 1000},
        save_transcript=lambda: saved_flag.__setitem__("saved", True),
    )
    controller = Controller.__new__(Controller)
    controller.dir = session_dir
    controller.cwd = tmp_path
    controller.busy = False
    controller.agent = fake_agent

    result = controller.mask_observations(keep_recent=2, min_chars=400)
    assert result["masked_items"] == 2
    assert result["saved_chars"] > 3000
    assert saved_flag["saved"] is True
    assert "[observation masked by user" in items[2]["output"]
    assert "[observation masked by user" in items[4]["output"]
    # Recent item within keep_recent=2 must remain untouched.
    assert items[6]["output"] == big_log


def test_expanded_bibtex_contains_verified_kv_cache_and_token_papers():
    docs_dir = Path(__file__).resolve().parents[1] / "docs" / "research_article_that_come_with_this_software"
    bibtex_text = (docs_dir / "references.bib").read_text(encoding="utf-8")
    assert "xxxxx" not in bibtex_text.lower()
    entry_count = bibtex_text.count("@article{") + bibtex_text.count("@inproceedings{")
    assert entry_count >= 24
    for arxiv_id in (
        "2312.07104",
        "2403.19708",
        "2405.16444",
        "2407.09979",
        "2508.21433",
        "2510.09665",
        "2604.22750",
        "2607.08057",
        "2608.25399",
        "2610.34817",
        "2611.22238",
    ):
        assert arxiv_id in bibtex_text
