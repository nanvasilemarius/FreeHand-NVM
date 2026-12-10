"""Regression tests for memory/speed vulnerability fixes and native Windows backend support."""
from __future__ import annotations

import os
import queue
import socket
import struct
import threading
import time
from pathlib import Path

import pytest

from freehand import acp_mcp, control, filelock, server, session, terminals
from freehand.runtime import agent, providers, wsclient


def test_wsclient_rejects_oversized_frame_without_allocating():
    s_client, s_server = socket.socketpair()
    try:
        ws = object.__new__(wsclient.WebSocket)
        ws.sock = s_client
        ws._send_lock = threading.Lock()
        ws._buf = bytearray()
        ws._pos = 0
        ws.closed = False
        # Craft a 64-bit WebSocket text frame claiming 1 GiB (> MAX_MESSAGE_BYTES).
        oversized = struct.pack("!BBQ", 0x81, 127, 1024 * 1024 * 1024)
        s_server.sendall(oversized)
        with pytest.raises(wsclient.Closed, match="allowed limit"):
            ws.recv_json()
    finally:
        s_client.close()
        s_server.close()


def test_providers_anthropic_rejects_oversized_local_image(tmp_path: Path):
    big = tmp_path / "huge.png"
    # Minimal PNG magic header followed by 21 MiB of zero bytes (> 20 MiB cap).
    with big.open("wb") as handle:
        handle.write(b"\x89PNG\r\n\x1a\n\x00\x00\x00\r")
        handle.seek(21 * 1024 * 1024)
        handle.write(b"\x00")
    adapter = providers.Anthropic()
    prepared = adapter.materialize_images(
        [{"role": "user", "content": [{"type": "image", "path": str(big)}]}],
        workdir=str(tmp_path),
    )
    block = prepared[0]["content"][0]
    assert block["type"] == "text"
    assert "20 MB" in block["text"]


def test_session_info_mtime_cache_invalidates_on_change(tmp_path: Path):
    d = tmp_path / "sess1"
    (d / ".state").mkdir(parents=True)
    (d / "session.json").write_text('{"id":"sess1","title":"First","cwd":"."}\n', encoding="utf-8")
    first = session.info(d)
    assert first["title"] == "First"
    # Mutating returned dict must not poison the cache.
    first["title"] = "Mutated"
    assert session.info(d)["title"] == "First"
    # Changing file size/content invalidates cache immediately.
    (d / "session.json").write_text('{"id":"sess1","title":"Updated Longer Title","cwd":"."}\n', encoding="utf-8")
    assert session.info(d)["title"] == "Updated Longer Title"


def test_hub_rejects_windows_backslash_traversal_and_bounds_sse_queue(tmp_path: Path):
    hub = server.Hub(tmp_path)
    try:
        with pytest.raises(server.ApiError) as exc_info:
            hub.controller("..\\escape")
        assert exc_info.value.status == 404
        assert server.SSE_QUEUE_MAX == 512
        assert server.MAX_IDLE_CONTROLLERS == 16
    finally:
        hub.close()


def test_filelock_exclusive_contention_cross_platform(tmp_path: Path):
    lock_path = tmp_path / "shared.lock"
    with lock_path.open("a+") as first, lock_path.open("a+") as second:
        assert filelock.lock_file(first, exclusive=True, blocking=False) is True
        with pytest.raises(BlockingIOError):
            filelock.lock_file(second, exclusive=True, blocking=False)
        filelock.unlock_file(first)
        assert filelock.lock_file(second, exclusive=True, blocking=False) is True
        filelock.unlock_file(second)


def test_agent_resolve_shell_skips_wsl_stub():
    assert agent._is_wsl_bash_stub(r"C:\Windows\System32\bash.exe")
    argv = agent._resolve_shell("echo hello")
    assert len(argv) >= 3
    assert argv[-1] == "echo hello"
    if os.name == "nt":
        assert not agent._is_wsl_bash_stub(argv[0])


@pytest.mark.skipif(os.name != "nt", reason="Windows ConPTY test")
def test_windows_conpty_terminal_io_resize_and_close(tmp_path: Path):
    term = terminals.Terminal(tmp_path, "pytest")
    try:
        assert term._win_pty is not None
        term.resize(30, 100)
        time.sleep(0.4)
        term.write("echo FREEHAND_PTY_PASS\r\n")
        output = ""
        for _ in range(50):
            time.sleep(0.1)
            output = term.read(0)["output"]
            if "FREEHAND_PTY_PASS" in output:
                break
        assert "FREEHAND_PTY_PASS" in output
    finally:
        term.close()


def test_acp_mcp_imports_cleanly_and_controller_close():
    assert hasattr(acp_mcp, "Broker")
    assert hasattr(control.Controller, "watch_tick")
    assert hasattr(control.Controller, "close")
    q: queue.Queue[int] = queue.Queue(maxsize=server.SSE_QUEUE_MAX)
    assert q.maxsize == 512
