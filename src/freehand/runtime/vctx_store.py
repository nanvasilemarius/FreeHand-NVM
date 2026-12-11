"""
File:        src/freehand/runtime/vctx_store.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  Torn-write-safe L3 NVMe/SSD/HDD Virtual Context Backing Store for FreeHand's 3-Layer MMU:
  manages append-only content-addressed vctx_pages.dat payloads (with FNV-64a CRC integrity
  verification and O(1) seek+read page-in) plus atomic .tmp -> fsync -> os.replace commits for
  the dual-CRC64 FHVC v1 vctx_pages.idx page table.

Why:
  Allows sessions to scale to 4,096 virtual pages (~2M-4M virtual tokens) at $0 VRAM and $0 API
  cost while paged out, defending against torn writes, silent disk bit-flips, and path traversal.

Role:        runtime-vctx-l3-store
Invariants:  standard library only | Python 3.9+ syntax | atomic replace | FNV-64a CRC verified
Connects:    .state/vctx_pages.{idx,dat} <-> this <-> vctx_spider.py
Depends:
  - json, os, pathlib, typing: standard library atomic file I/O and canonical JSON encoding.
Expected:    Zero write amplification for unchanged pages, atomic index commit, O(1) verified read.
Importance:  High — durability and data-integrity boundary for offline L3 virtual context memory.
VerifiedBy:  tests/test_vctx_spider_mmu.py
"""
from __future__ import annotations

import json
import os
from pathlib import Path
from typing import Any

try:
    from . import flash_io as _flash_io
except ImportError:
    import flash_io as _flash_io  # type: ignore[no-redef]

# Canonical FNV-1a 64-bit constants matching desktop/native/core/freehand_vctx_bloom.c.
FNV64_OFFSET_BASIS = 14695981039346656037
FNV64_PRIME = 1099511628211
MASK_U64 = 0xFFFFFFFFFFFFFFFF
MAX_PAGE_PAYLOAD_BYTES = 16 * 1024 * 1024


def compute_fnv64a_bytes(payload_bytes: bytes) -> int:
    """Compute canonical 64-bit FNV-1a checksum matching freehand_vctx_fnv64a_bytes() bit-for-bit."""
    if not payload_bytes:
        return 0
    digest = FNV64_OFFSET_BASIS
    for byte_val in payload_bytes:
        digest ^= byte_val
        digest = (digest * FNV64_PRIME) & MASK_U64
    return digest


def vctx_index_path(session_dir: Path) -> Path:
    """Return canonical L3 FHVC v1 page-table path inside session .state/."""
    return Path(session_dir) / ".state" / "vctx_pages.idx"


def vctx_data_path(session_dir: Path) -> Path:
    """Return canonical L3 append-only payload data path inside session .state/."""
    return Path(session_dir) / ".state" / "vctx_pages.dat"


def atomic_write_bytes(target_path: Path, raw_bytes: bytes) -> None:
    """Atomically write raw_bytes via sibling .tmp + fsync + os.replace to defeat torn writes."""
    target = Path(target_path)
    target.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = target.with_name(f"{target.name}.tmp.{os.getpid()}")
    try:
        with tmp_path.open("wb") as handle:
            handle.write(raw_bytes)
            handle.flush()
            try:
                os.fsync(handle.fileno())
            except OSError:
                pass
        os.replace(tmp_path, target)
    except Exception:
        try:
            if tmp_path.exists():
                tmp_path.unlink()
        except OSError:
            pass
        raise


def append_page_payload(session_dir: Path, payload_bytes: bytes) -> tuple[int, int, int]:
    """Append one raw payload to L3 vctx_pages.dat with fsync and return (offset, byte_len, fnv64a_crc)."""
    results = append_page_payloads_batch(session_dir, [payload_bytes])
    return results[0]


def append_page_payloads_batch(
    session_dir: Path,
    payloads: list[bytes],
    *,
    sync_dat: bool = True,
) -> list[tuple[int, int, int]]:
    """Append multiple payloads over one file handle + fsync before atomic .idx commit."""
    return _flash_io.execute_batched_appends(
        vctx_data_path(session_dir),
        payloads,
        crc_fn=compute_fnv64a_bytes,
        sync_dat=sync_dat,
    )


def read_verified_pages_batch(
    session_dir: Path,
    pages: list[dict[str, Any]],
    *,
    high_priority_ids: set[int] | None = None,
    operation: int = _flash_io.OP_READ,
    read_policy: int = _flash_io.POLICY_FUSED,
) -> tuple[dict[int, dict[str, Any]], list[dict[str, Any]], dict[str, Any]]:
    """Wave-batched, WRR QoS-scheduled single-FD verified read over L3 vctx_pages.dat."""
    hi_ids = high_priority_ids or set()
    requests: list[dict[str, Any]] = []
    for idx, page in enumerate(pages):
        pid = int(page.get("page_id", idx + 1))
        prio = _flash_io.QOS_HIGH if pid in hi_ids else _flash_io.QOS_LOW
        requests.append({
            "request_id": pid,
            "priority_class": prio,
            "flags": int(page.get("flags", 0)),
            "file_offset_u64": int(page.get("payload_offset_u64", 0)),
            "payload_bytes_u32": int(page.get("payload_bytes_u32", 0)),
            "expected_crc64": int(page.get("payload_crc64", 0)) & MASK_U64,
        })
    return _flash_io.execute_batched_reads(
        vctx_data_path(session_dir),
        requests,
        crc_fn=compute_fnv64a_bytes,
        decode_json=True,
        operation=operation,
        read_policy=read_policy,
    )


def read_verified_page_payload(
    session_dir: Path,
    *,
    payload_offset_u64: int,
    payload_bytes_u32: int,
    expected_crc64: int,
) -> dict[str, Any] | None:
    """Direct O(1) seek+read from L3 vctx_pages.dat with checked range and FNV-64a CRC verification."""
    offset = int(payload_offset_u64)
    length = int(payload_bytes_u32)
    if offset < 0 or length <= 0 or length > MAX_PAGE_PAYLOAD_BYTES:
        return None
    data_file = vctx_data_path(session_dir)
    if not data_file.is_file():
        return None
    try:
        file_size = data_file.stat().st_size
        if not _flash_io.validate_range(offset, length, file_size):
            return None
        with data_file.open("rb") as handle:
            handle.seek(offset)
            raw = handle.read(length)
    except OSError:
        return None
    if len(raw) != length:
        return None
    if compute_fnv64a_bytes(raw) != (int(expected_crc64) & MASK_U64):
        return None
    try:
        decoded = json.loads(raw.decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError):
        return None
    return decoded if isinstance(decoded, dict) else None


def load_index_bytes(session_dir: Path) -> bytes:
    """Read raw FHVC v1 index bytes from L3 if present, else return b''."""
    idx_file = vctx_index_path(session_dir)
    if not idx_file.is_file():
        return b""
    try:
        return idx_file.read_bytes()
    except OSError:
        return b""
