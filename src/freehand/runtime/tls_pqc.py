"""
File:        src/freehand/runtime/tls_pqc.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  Post-quantum hybrid TLS 1.3 context builder preferring NIST FIPS 203 ML-KEM key exchange
  (X25519MLKEM768 / SecP256r1MLKEM768) when OpenSSL 3.5+ is available.

Why:
  Protects outbound API, WebSocket, and remote MCP traffic against harvest-now-decrypt-later
  threats while falling back cleanly on older OpenSSL builds without third-party dependencies.

Role:        runtime-transport-security
Invariants:  standard library only | Python 3.9+ syntax | minimum TLS 1.2 | zero credential logging
Connects:    runtime/providers.py, runtime/wsclient.py, mcp.py -> this
Depends:
  - ssl: standard-library TLS context and group configuration.
Expected:    Returns a verified SSLContext negotiating hybrid ML-KEM on OpenSSL 3.5+.
Importance:  High — secures every outbound model and tool network channel.
VerifiedBy:  tests/test_pqc_and_caching.py
"""
from __future__ import annotations

import ssl
from typing import Any

# NIST FIPS 203 hybrid post-quantum key exchange groups first, followed by classical CNSA/TLS 1.3 groups.
PQ_PREFERRED_GROUPS = "X25519MLKEM768:SecP256r1MLKEM768:X25519:prime256v1:secp384r1"


def create_tls_context() -> ssl.SSLContext:
    """Create a hardened default TLS context preferring TLS 1.3 and hybrid ML-KEM key exchange."""
    context = ssl.create_default_context()
    if hasattr(ssl, "TLSVersion"):
        context.minimum_version = ssl.TLSVersion.TLSv1_2
    set_groups = getattr(context, "set_groups", None)
    if callable(set_groups):
        try:
            set_groups(PQ_PREFERRED_GROUPS)
        except (ssl.SSLError, ValueError, OSError):
            # Older OpenSSL builds without FIPS 203 ML-KEM fall back safely to system defaults.
            pass
    return context


def pqc_tls_status() -> dict[str, Any]:
    """Report OpenSSL version and whether NIST FIPS 203 hybrid ML-KEM groups were accepted."""
    context = ssl.create_default_context()
    set_groups = getattr(context, "set_groups", None)
    hybrid_enabled = False
    if callable(set_groups):
        try:
            set_groups(PQ_PREFERRED_GROUPS)
            hybrid_enabled = True
        except (ssl.SSLError, ValueError, OSError):
            hybrid_enabled = False
    return {
        "openssl_version": ssl.OPENSSL_VERSION,
        "hybrid_mlkem_groups": hybrid_enabled,
        "preferred_groups": PQ_PREFERRED_GROUPS if hybrid_enabled else "default",
    }
