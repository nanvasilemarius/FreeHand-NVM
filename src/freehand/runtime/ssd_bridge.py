"""
File:        src/freehand/runtime/ssd_bridge.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  Pure Python 3.9+ stdlib Content-Addressed Key-Value SSD Block Store (.state/ssd_blocks.idx +
  .state/ssd_blocks.dat) and SSD-to-GPU Pre-Buffer Bridge driver accelerated by FreeHand's
  compiled ISO C99 ABI v2 shared library with bit-for-bit Python fallback parity.

Why:
  GPU KV prefix caches expire after 5m–1h for economic reasons. Cloning numbered session blocks
  [1..N] into a deduplicated Key-Value SSD store while HOT allows FreeHand to stage only
  selected blocks (e.g., Block #1 pinned base + Block #9 active/relevant tail) through a small
  Pre-Buffer Bridge on COLD resumes, cutting cold-resume token cost by 70–95% while keeping
  every archived block (#2..#8) O(1) seek+read restorable with FNV-64 integrity verification.

Role:        runtime-ssd-prebuffer-bridge
Invariants:  standard library only | Python 3.9+ syntax | atomic index writes | CRC64 verified reads
Connects:    runtime/agent.py & control.py -> this -> runtime/native_core.py -> freehand_ssd_bridge.c
Depends:
  - hashlib, json, os, struct, pathlib: deterministic hashing, canonical JSON, atomic I/O.
  - cache_stack, native_core: C99 ABI v2 acceleration and keyword Bloom hashing.
Expected:    Zero wasted SSD writes on unchanged blocks, direct O(1) seek+read payload restore,
             tamper detection via FNV-64 checksums, and monotonic ascending Pre-Buffer staging.
Importance:  High — bridges local NVMe/SSD storage to Frontier Cloud and Local GPU KV memory.
VerifiedBy:  tests/test_ssd_prebuffer_bridge.py & desktop/native/tests/test_freehand_native_core.c
"""
from __future__ import annotations

import hashlib
import json
import struct
from pathlib import Path
from typing import Any

try:
    from . import cache_stack as _cache_stack
    from . import flash_io as _flash_io
    from . import native_core as _native_core
    from . import vctx_store as _vctx_store
except ImportError:
    import cache_stack as _cache_stack  # type: ignore[no-redef]
    import flash_io as _flash_io  # type: ignore[no-redef]
    import native_core as _native_core  # type: ignore[no-redef]
    import vctx_store as _vctx_store  # type: ignore[no-redef]

# Bitmask flags matching desktop/native/core/freehand_ssd_bridge.h exactly.
FLAG_NONE = 0
FLAG_PINNED_BASE = 1
FLAG_USER_PINNED = 2
FLAG_HOT_CLONED = 4
FLAG_BRIDGED_TO_GPU = 8
FLAG_ARCHIVED_ON_SSD = 16

_FHBI_MAGIC = 0x49424846
_FHBI_VERSION = 1
_FNV64_OFFSET = 14695981039346656037
_FNV64_PRIME = 1099511628211
_FNV64_MASK = 0xFFFFFFFFFFFFFFFF
_FHBI_HEADER_STRUCT = struct.Struct("<IIIIQ")
_FHBI_KEY_STRUCT = struct.Struct("<IIIIQQQQQQIIQ")
_TIER_TO_ID = {"pinned": 0, "history": 1, "volatile": 2}


def _compute_payload_crc64_python(payload_bytes: bytes) -> int:
    """Pure-Python FNV-1a 64-bit checksum matching C99 freehand_compute_payload_crc64."""
    checksum = _FNV64_OFFSET
    for byte_value in payload_bytes:
        checksum ^= byte_value
        checksum = (checksum * _FNV64_PRIME) & _FNV64_MASK
    return checksum


def compute_payload_crc64(payload_bytes: bytes) -> int:
    """Compute FNV-64 integrity checksum via C99 ABI v2 or pure-Python fallback."""
    native_crc = _native_core.compute_payload_crc64_native(payload_bytes)
    if native_crc is not None:
        return native_crc
    return _compute_payload_crc64_python(payload_bytes)


def _serialize_ssd_index_python(entries: list[dict[str, Any]], sync_generation: int = 1) -> bytes:
    """Pure-Python FHBI v1 serializer matching C99 bit-for-bit."""
    bounded = entries[: _native_core.MAXIMUM_OFFLINE_FRAMES]
    chunks: list[bytes] = []
    for index, entry in enumerate(bounded):
        content_hex = (str(entry.get("content_hash") or "") + ("0" * 32))[:32]
        prefix_hex = (str(entry.get("prefix_hash") or "") + ("0" * 32))[:32]
        chunks.append(
            _FHBI_KEY_STRUCT.pack(
                max(1, int(entry.get("block_id", index + 1))),
                max(0, int(entry.get("token_count", 0))),
                max(0, int(entry.get("tier", 1))),
                max(0, int(entry.get("flags", 0))),
                int(content_hex[:16], 16),
                int(content_hex[16:32], 16),
                int(prefix_hex[:16], 16),
                int(prefix_hex[16:32], 16),
                int(entry.get("keyword_bloom_u64", 0)) & _FNV64_MASK,
                max(0, int(entry.get("payload_offset_u64", 0))),
                max(0, int(entry.get("payload_bytes_u32", 0))),
                max(0, int(entry.get("sync_generation_u32", sync_generation))),
                int(entry.get("payload_crc64", 0)) & _FNV64_MASK,
            )
        )
    payload = b"".join(chunks)
    table_checksum = _compute_payload_crc64_python(payload)
    header = _FHBI_HEADER_STRUCT.pack(_FHBI_MAGIC, _FHBI_VERSION, len(bounded), max(0, int(sync_generation)), table_checksum)
    return header + payload


def _deserialize_ssd_index_python(raw_bytes: bytes) -> tuple[list[dict[str, Any]], int] | None:
    """Pure-Python FHBI v1 deserializer with FNV-64 integrity verification."""
    if not raw_bytes or len(raw_bytes) < _FHBI_HEADER_STRUCT.size:
        return None
    magic, version, count, sync_gen, stored_checksum = _FHBI_HEADER_STRUCT.unpack_from(raw_bytes, 0)
    if magic != _FHBI_MAGIC or version != _FHBI_VERSION or count > _native_core.MAXIMUM_OFFLINE_FRAMES:
        return None
    expected_bytes = _FHBI_HEADER_STRUCT.size + (count * _FHBI_KEY_STRUCT.size)
    if len(raw_bytes) != expected_bytes:
        return None
    payload = raw_bytes[_FHBI_HEADER_STRUCT.size :]
    if _compute_payload_crc64_python(payload) != stored_checksum:
        return None
    entries: list[dict[str, Any]] = []
    for index in range(count):
        offset = index * _FHBI_KEY_STRUCT.size
        (
            block_id, token_count, tier, flags,
            content_lo, content_hi, prefix_lo, prefix_hi,
            bloom_u64, payload_offset, payload_bytes, entry_gen, payload_crc,
        ) = _FHBI_KEY_STRUCT.unpack_from(payload, offset)
        entries.append({
            "block_id": block_id,
            "token_count": token_count,
            "tier": tier,
            "flags": flags,
            "content_hash": f"{content_lo:016x}{content_hi:016x}",
            "prefix_hash": f"{prefix_lo:016x}{prefix_hi:016x}",
            "keyword_bloom_u64": bloom_u64,
            "payload_offset_u64": payload_offset,
            "payload_bytes_u32": payload_bytes,
            "sync_generation_u32": entry_gen,
            "payload_crc64": payload_crc,
        })
    return entries, sync_gen


def serialize_ssd_index(entries: list[dict[str, Any]], sync_generation: int = 1) -> bytes:
    """Serialize SSD Block Index via C99 ABI v2 or pure-Python fallback."""
    native_bytes = _native_core.serialize_ssd_index_native(entries, sync_generation=sync_generation)
    if native_bytes is not None:
        return native_bytes
    return _serialize_ssd_index_python(entries, sync_generation=sync_generation)


def deserialize_ssd_index(raw_bytes: bytes) -> tuple[list[dict[str, Any]], int] | None:
    """Deserialize and verify SSD Block Index via C99 ABI v2 or pure-Python fallback."""
    if not raw_bytes:
        return None
    if _native_core.native_abi_version() >= 2:
        return _native_core.deserialize_ssd_index_native(raw_bytes)
    return _deserialize_ssd_index_python(raw_bytes)


def _plan_prebuffer_bridge_python(
    entries: list[dict[str, Any]],
    *,
    query_bloom_u64: int,
    prebuffer_token_budget: int,
    keep_recent_blocks: int,
    is_cache_hot: bool,
) -> tuple[list[bool], dict[str, Any]]:
    """Pure-Python Pre-Buffer Bridge planner matching C99 freehand_plan_prebuffer_bridge."""
    count = min(len(entries), _native_core.MAXIMUM_OFFLINE_FRAMES)
    if count == 0:
        return [], {"staged_count": 0, "archived_count": 0, "staged_tokens": 0, "archived_tokens": 0, "saved_percent": 0.0}
    recent_start = max(0, count - max(0, int(keep_recent_blocks)))
    stage_mask = [False] * count
    committed_tokens = 0
    for index in range(count):
        flags = int(entries[index].get("flags", 0))
        must_stage = bool(
            is_cache_hot
            or int(entries[index].get("tier", 1)) == 0
            or (flags & FLAG_PINNED_BASE)
            or (flags & FLAG_USER_PINNED)
            or index >= recent_start
        )
        stage_mask[index] = must_stage
        if must_stage:
            committed_tokens += max(0, int(entries[index].get("token_count", 0)))
    if (not is_cache_hot) and prebuffer_token_budget > committed_tokens:
        for _pass in range(count):
            best_index = count
            best_score = 0
            for cursor in range(count):
                if stage_mask[cursor]:
                    continue
                tokens = max(0, int(entries[cursor].get("token_count", 0)))
                if tokens > (prebuffer_token_budget - committed_tokens):
                    continue
                overlap = bin(int(entries[cursor].get("keyword_bloom_u64", 0)) & query_bloom_u64).count("1")
                score = (overlap * 20) + (cursor + 1) + (0 if (int(entries[cursor].get("flags", 0)) & FLAG_ARCHIVED_ON_SSD) else 4)
                if score > best_score:
                    best_score = score
                    best_index = cursor
            if best_index >= count:
                break
            stage_mask[best_index] = True
            committed_tokens += max(0, int(entries[best_index].get("token_count", 0)))
    staged_count = sum(1 for kept in stage_mask if kept)
    staged_tokens = sum(max(0, int(entries[i].get("token_count", 0))) for i, kept in enumerate(stage_mask) if kept)
    total_tokens = sum(max(0, int(entries[i].get("token_count", 0))) for i in range(count))
    archived_tokens = max(0, total_tokens - staged_tokens)
    saved_tenths = int((archived_tokens * 1000) // total_tokens) if total_tokens > 0 else 0
    return stage_mask, {
        "staged_count": staged_count,
        "archived_count": count - staged_count,
        "staged_tokens": staged_tokens,
        "archived_tokens": archived_tokens,
        "saved_percent": round(saved_tenths / 10.0, 1),
    }


def plan_prebuffer_bridge(
    entries: list[dict[str, Any]],
    *,
    query_text: str = "",
    pinned_block_ids: set[int] | None = None,
    prebuffer_token_budget: int = 8192,
    keep_recent_blocks: int = 4,
    is_cache_hot: bool = False,
) -> tuple[list[bool], dict[str, Any]]:
    """Plan which SSD blocks enter the Pre-Buffer Bridge in strict ascending order."""
    pinned = set(pinned_block_ids or ())
    annotated: list[dict[str, Any]] = []
    for entry in entries[: _native_core.MAXIMUM_OFFLINE_FRAMES]:
        flags = int(entry.get("flags", 0))
        if int(entry.get("block_id", 0)) in pinned:
            flags |= FLAG_USER_PINNED
        annotated.append({**entry, "flags": flags})
    query_bloom = _cache_stack.compute_keyword_bloom(query_text)
    native_result = _native_core.plan_prebuffer_bridge_native(
        annotated,
        query_bloom_u64=query_bloom,
        prebuffer_token_budget=prebuffer_token_budget,
        keep_recent_blocks=keep_recent_blocks,
        is_cache_hot=is_cache_hot,
    )
    if native_result is not None:
        return native_result
    return _plan_prebuffer_bridge_python(
        annotated,
        query_bloom_u64=query_bloom,
        prebuffer_token_budget=prebuffer_token_budget,
        keep_recent_blocks=keep_recent_blocks,
        is_cache_hot=is_cache_hot,
    )


def load_ssd_index(state_dir: Path) -> tuple[list[dict[str, Any]], int]:
    """Load and checksum-verify .state/ssd_blocks.idx; returns ([], 0) if absent or corrupt."""
    idx_path = state_dir / "ssd_blocks.idx"
    if not idx_path.is_file():
        return [], 0
    try:
        parsed = deserialize_ssd_index(idx_path.read_bytes())
    except OSError:
        return [], 0
    return parsed if parsed is not None else ([], 0)


def sync_session_blocks(
    state_dir: Path,
    system_prompt: str,
    tool_specifications: list[dict[str, Any]],
    transcript_items: list[dict[str, Any]],
) -> tuple[list[dict[str, Any]], int]:
    """Clone and content-deduplicate numbered blocks [1..N] into .state/ssd_blocks.idx + .dat."""
    state_dir.mkdir(parents=True, exist_ok=True)
    existing_entries, prev_generation = load_ssd_index(state_dir)
    # Content-addressed deduplication map: 32-hex content_hash -> (offset, bytes, crc64).
    known_blobs: dict[str, tuple[int, int, int]] = {}
    for entry in existing_entries:
        ch = str(entry.get("content_hash") or "")[:32]
        if ch and int(entry.get("payload_bytes_u32", 0)) > 0:
            known_blobs[ch] = (
                int(entry["payload_offset_u64"]),
                int(entry["payload_bytes_u32"]),
                int(entry["payload_crc64"]),
            )
    dat_path = state_dir / "ssd_blocks.dat"
    next_generation = prev_generation + 1
    stack = _cache_stack.FlatCacheStack.build(system_prompt, tool_specifications, transcript_items)
    existing_by_id: dict[int, dict[str, Any]] = {
        int(e.get("block_id", 0)): e for e in existing_entries if int(e.get("block_id", 0)) > 0
    }
    new_entries: list[dict[str, Any]] = []
    pending_appends: list[tuple[str, bytes]] = []
    pending_keys: set[str] = set()

    for frame in stack.frames[: _native_core.MAXIMUM_OFFLINE_FRAMES]:
        frame_index = int(frame["index"])
        block_id = frame_index + 1
        if frame_index == 0:
            payload_obj: Any = {"kind": "system_and_tools", "prompt": system_prompt, "tools": tool_specifications}
        else:
            item_pos = frame_index - 1
            payload_obj = transcript_items[item_pos] if 0 <= item_pos < len(transcript_items) else {}
        canonical_text = _cache_stack.canonical_json(payload_obj)
        encoded_payload = canonical_text.encode("utf-8")
        content_hash_full = hashlib.sha256(encoded_payload).hexdigest()
        content_key_32 = content_hash_full[:32]
        is_archived_pointer = _flash_io.is_archived_stub_text(canonical_text)

        # Never overwrite an already-archived full block's SSD offset with any VCTX or SSD stub!
        prior_same_id = existing_by_id.get(block_id)
        prior_user_pin = (
            FLAG_USER_PINNED
            if (prior_same_id is not None and (int(prior_same_id.get("flags", 0)) & FLAG_USER_PINNED))
            else 0
        )
        if is_archived_pointer and prior_same_id is not None and int(prior_same_id.get("payload_bytes_u32", 0)) > 0:
            payload_offset = int(prior_same_id["payload_offset_u64"])
            payload_size = int(prior_same_id["payload_bytes_u32"])
            payload_crc = int(prior_same_id["payload_crc64"])
            stored_content_hash = str(prior_same_id["content_hash"])
            stored_bloom = int(prior_same_id["keyword_bloom_u64"])
            stored_tokens = max(int(frame["tokens"]), int(prior_same_id["token_count"]))
            flags = FLAG_HOT_CLONED | FLAG_ARCHIVED_ON_SSD | prior_user_pin
        else:
            if content_key_32 in known_blobs:
                payload_offset, payload_size, payload_crc = known_blobs[content_key_32]
            else:
                payload_offset = 0
                payload_size = len(encoded_payload)
                payload_crc = 0
                if content_key_32 not in pending_keys:
                    pending_keys.add(content_key_32)
                    pending_appends.append((content_key_32, encoded_payload))
            stored_content_hash = content_key_32
            stored_bloom = _cache_stack.compute_keyword_bloom(canonical_text)
            stored_tokens = int(frame["tokens"])
            flags = FLAG_HOT_CLONED | prior_user_pin | (FLAG_PINNED_BASE if block_id == 1 else FLAG_BRIDGED_TO_GPU)

        new_entries.append({
            "block_id": block_id,
            "token_count": stored_tokens,
            "tier": _TIER_TO_ID.get(str(frame.get("tier") or "history"), 1),
            "flags": flags,
            "content_hash": stored_content_hash,
            "prefix_hash": str(frame.get("prefix_hash") or "")[:32],
            "keyword_bloom_u64": stored_bloom,
            "payload_offset_u64": payload_offset,
            "payload_bytes_u32": payload_size,
            "sync_generation_u32": next_generation,
            "payload_crc64": payload_crc,
        })

    if pending_appends:
        appended = _flash_io.execute_batched_appends(
            dat_path, [raw for _, raw in pending_appends], crc_fn=compute_payload_crc64, sync_dat=True
        )
        for (ckey, _), meta in zip(pending_appends, appended):
            known_blobs[ckey] = meta
        for entry in new_entries:
            ckey = str(entry["content_hash"])
            if entry["payload_crc64"] == 0 and ckey in known_blobs:
                off, sz, crc = known_blobs[ckey]
                entry["payload_offset_u64"] = off
                entry["payload_bytes_u32"] = sz
                entry["payload_crc64"] = crc

    idx_bytes = serialize_ssd_index(new_entries, sync_generation=next_generation)
    _vctx_store.atomic_write_bytes(state_dir / "ssd_blocks.idx", idx_bytes)
    return new_entries, next_generation


def read_block_payload(state_dir: Path, block_entry: dict[str, Any]) -> Any | None:
    """Directly seek+read one block from ssd_blocks.dat with checked range and FNV-64 verification."""
    dat_path = state_dir / "ssd_blocks.dat"
    offset = int(block_entry.get("payload_offset_u64", 0))
    size = int(block_entry.get("payload_bytes_u32", 0))
    expected_crc = int(block_entry.get("payload_crc64", 0))
    if not dat_path.is_file() or offset < 0 or size <= 0 or size > _flash_io.FLASH_MAX_PAYLOAD_BYTES:
        return None
    try:
        file_size = dat_path.stat().st_size
        if not _flash_io.validate_range(offset, size, file_size):
            return None
        with open(dat_path, "rb") as dat_file:
            dat_file.seek(offset)
            raw_bytes = dat_file.read(size)
    except OSError:
        return None
    if len(raw_bytes) != size or compute_payload_crc64(raw_bytes) != expected_crc:
        return None
    try:
        return json.loads(raw_bytes.decode("utf-8"))
    except (ValueError, UnicodeDecodeError):
        return None


def read_blocks_batch(
    state_dir: Path,
    entries: list[dict[str, Any]],
    *,
    operation: int = _flash_io.OP_READ,
    read_policy: int = _flash_io.POLICY_FUSED,
) -> tuple[dict[int, Any], list[dict[str, Any]], dict[str, Any]]:
    """Wave-batched, WRR QoS-scheduled single-FD verified read over ssd_blocks.dat."""
    requests: list[dict[str, Any]] = []
    for idx, entry in enumerate(entries):
        flags = int(entry.get("flags", 0))
        is_hi = (flags & (FLAG_PINNED_BASE | FLAG_USER_PINNED)) != 0
        requests.append({
            "request_id": int(entry.get("block_id", idx + 1)),
            "priority_class": _flash_io.QOS_HIGH if is_hi else _flash_io.QOS_LOW,
            "flags": flags,
            "file_offset_u64": int(entry.get("payload_offset_u64", 0)),
            "payload_bytes_u32": int(entry.get("payload_bytes_u32", 0)),
            "expected_crc64": int(entry.get("payload_crc64", 0)) & _FNV64_MASK,
        })
    return _flash_io.execute_batched_reads(
        state_dir / "ssd_blocks.dat",
        requests,
        crc_fn=compute_payload_crc64,
        decode_json=True,
        operation=operation,
        read_policy=read_policy,
    )


def verify_ssd_store(state_dir: Path) -> dict[str, Any]:
    """Audit .state/ssd_blocks.idx + .dat via Flash-IO batched waves with per-block fault isolation."""
    entries, gen = load_ssd_index(state_dir)
    if not entries:
        return {
            "ok": True,
            "block_count": 0,
            "sync_generation": gen,
            "blocks_corrupt": 0,
            "corrupt_block_ids": [],
            "flash_io": _flash_io.flash_io_status_snapshot(),
        }
    _, statuses, report = read_blocks_batch(state_dir, entries, operation=_flash_io.OP_VERIFY)
    corrupt_ids = [
        int(st["request_id"])
        for st in statuses
        if int(st.get("code", _flash_io.CODE_NOT_COMPLETED)) != _flash_io.CODE_SUCCESS
    ]
    return {
        "ok": bool(report.get("bss_canaries_ok", True)) and len(corrupt_ids) == 0,
        "block_count": len(entries),
        "sync_generation": gen,
        "blocks_corrupt": len(corrupt_ids),
        "corrupt_block_ids": corrupt_ids[:20],
        "flash_io": report,
    }


def summarize_bridge_state(state_dir: Path, entries: list[dict[str, Any]], sync_generation: int) -> dict[str, Any]:
    """Return compact SSD -> Pre-Buffer Bridge -> GPU telemetry for header popover & Settings."""
    idx_path = state_dir / "ssd_blocks.idx"
    dat_path = state_dir / "ssd_blocks.dat"
    archived_ids = [int(e["block_id"]) for e in entries if int(e.get("flags", 0)) & FLAG_ARCHIVED_ON_SSD]
    staged_ids = [int(e["block_id"]) for e in entries if not (int(e.get("flags", 0)) & FLAG_ARCHIVED_ON_SSD)]
    return {
        "block_count": len(entries),
        "sync_generation": int(sync_generation),
        "index_bytes": idx_path.stat().st_size if idx_path.is_file() else 0,
        "data_bytes": dat_path.stat().st_size if dat_path.is_file() else 0,
        "staged_count": len(staged_ids),
        "archived_count": len(archived_ids),
        "staged_ids": staged_ids,
        "archived_ids": archived_ids,
        "flash_io": _flash_io.flash_io_status_snapshot(),
        "blocks": [
            {
                "block_id": int(e["block_id"]),
                "tokens": int(e["token_count"]),
                "tier": int(e["tier"]),
                "flags": int(e["flags"]),
                "content_key": str(e.get("content_hash") or "")[:8],
                "archived": bool(int(e.get("flags", 0)) & FLAG_ARCHIVED_ON_SSD),
                "pinned": bool(int(e.get("flags", 0)) & (FLAG_PINNED_BASE | FLAG_USER_PINNED)),
                "payload_bytes": int(e.get("payload_bytes_u32", 0)),
            }
            for e in entries
        ],
    }
