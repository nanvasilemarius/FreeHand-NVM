"""Regression tests for NIST FIPS 203 PQC TLS, 256-bit tokens, overview TTL cache, and cached /api/models."""
from __future__ import annotations

import ssl
from pathlib import Path

from freehand import server, ui
from freehand.runtime import tls_pqc


def test_pqc_tls_context_and_status():
    status = tls_pqc.pqc_tls_status()
    assert isinstance(status["openssl_version"], str) and status["openssl_version"]
    ctx = tls_pqc.create_tls_context()
    assert isinstance(ctx, ssl.SSLContext)
    if hasattr(ssl, "TLSVersion"):
        assert ctx.minimum_version >= ssl.TLSVersion.TLSv1_2
    if hasattr(ctx, "set_groups"):
        assert status["hybrid_mlkem_groups"] is True
        assert "X25519MLKEM768" in status["preferred_groups"]


def test_server_uses_256bit_tokens_and_overview_ttl_cache(tmp_path: Path, monkeypatch):
    hub = server.Hub(tmp_path)
    try:
        # 32 random bytes base64url-encoded without padding is 43 characters (>= 256 bits entropy).
        assert len(hub.token) >= 43
        ticket = hub.issue_ticket("/api/sessions/abc/")
        assert len(ticket) >= 43

        calls = {"count": 0}
        real_listed = hub.listed_sessions

        def counting_listed():
            calls["count"] += 1
            return real_listed()

        monkeypatch.setattr(hub, "listed_sessions", counting_listed)
        first = hub.overview(tmp_path)
        second = hub.overview(tmp_path)
        assert first["version"] == second["version"]
        assert calls["count"] == 1

        hub.invalidate_overview()
        hub.overview(tmp_path)
        assert calls["count"] == 2
    finally:
        hub.close()


def test_models_reply_cached_only_never_blocks_on_remote_fetch(monkeypatch):
    def fail_list(_cfg):
        raise AssertionError("cached_only=True must not block on synchronous remote list_models()")

    monkeypatch.setattr(ui, "list_models", fail_list)
    monkeypatch.setattr(ui, "warm_models", lambda _cfg: None)
    cfg = {"provider": "openai-responses", "model": "gpt-6.1-sol", "api_base": "https://example.invalid/v1"}
    reply = ui.models_reply(cfg, cached_only=True)
    assert reply["current"] == "gpt-6.1-sol"
    assert reply["models"] == ["gpt-6.1-sol"]
    assert reply["stale"] is True
