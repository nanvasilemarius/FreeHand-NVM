"""
File:        src/freehand/runtime/vctx_spider.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  L2 RAM Virtual Context MMU orchestrator and bit-for-bit Python 3.9+ fallback matching FreeHand's
  compiled C99 ABI v3 4,096-page Virtual Context & Maximum-Reliability Spider Chain Bridge.

Why:
  Mirrors conversation turns into content-deduplicated L3 NVMe/SSD pages (~2M-4M virtual tokens),
  builds dual Keyword + Symbol Bloom signatures, wires deterministic 4-link Spider Web edges, and
  stages only the highest-reliability causal branches into the active L1 GPU/Cloud window while
  pruning weak hallucination-prone links below min_reliability_q15.

Role:        runtime-vctx-l2-orchestrator
Invariants:  standard library only | Python 3.9+ syntax | bit-for-bit C99 ABI v3 parity | zero auto-mutation
Connects:    native_core.py, vctx_store.py, vctx_presets.py -> this -> agent.py, control.py, cli.py
Depends:
  - hashlib, json, pathlib, struct, typing: stdlib hashing, canonical serialization, Little-Endian wire codec.
Expected:    Identical FHVC v1 bytes, Bloom filters, Spider links, and reliable staging masks in C99 & Python.
Importance:  High — core 3-layer virtual context bridge for local 4-16GB GPUs, DGX Spark, and Frontier LLMs.
VerifiedBy:  tests/test_vctx_spider_mmu.py
"""
from __future__ import annotations

import hashlib
import json
from pathlib import Path
import struct
from typing import Any

try:
    from . import flash_io as _flash_io
    from . import native_core
    from .vctx_presets import Q15_ONE, resolve_spider_preset
    from .vctx_store import (
        FNV64_OFFSET_BASIS,
        FNV64_PRIME,
        MASK_U64,
        append_page_payloads_batch,
        atomic_write_bytes,
        compute_fnv64a_bytes,
        load_index_bytes,
        read_verified_page_payload,
        read_verified_pages_batch,
        vctx_data_path,
        vctx_index_path,
    )
except ImportError:
    import flash_io as _flash_io  # type: ignore[no-redef]
    import native_core  # type: ignore[no-redef]
    from vctx_presets import Q15_ONE, resolve_spider_preset  # type: ignore[no-redef]
    from vctx_store import (  # type: ignore[no-redef]
        FNV64_OFFSET_BASIS,
        FNV64_PRIME,
        MASK_U64,
        append_page_payloads_batch,
        atomic_write_bytes,
        compute_fnv64a_bytes,
        load_index_bytes,
        read_verified_page_payload,
        read_verified_pages_batch,
        vctx_data_path,
        vctx_index_path,
    )

# Constants mirroring desktop/native/core/freehand_vctx_types.h.
VCTX_MAX_PAGES = 4096
VCTX_SPIDER_DEGREE = 4
VCTX_MAX_HOPS = 3
VCTX_FORMAT_VERSION = 1
VCTX_HEADER_BYTES = 32
VCTX_RECORD_BYTES = 104
VCTX_MAX_SCAN_BYTES = 262144
VCTX_GRAPH_WINDOW = 64
VCTX_HUB_STRIDE = 16
VCTX_MAGIC = b"FHVC"

# Page tier and residence flags mirroring enum freehand_vctx_page_flags.
FLAG_NONE = 0
FLAG_PINNED_BASE = 1
FLAG_USER_PINNED = 2
FLAG_L1_GPU = 4
FLAG_L2_RAM = 8
FLAG_L3_SSD = 16
FLAG_PAGED_OUT = 32
FLAG_MICRO_OFFLOADED = 64

_PAGE_STRUCT = struct.Struct("<IIIIQQQQQIIQ4I4HHHI")
_HEADER_PREFIX_STRUCT = struct.Struct("<4sHHIIQ")


def _q15_clamp(value: int) -> int:
    if value <= 0:
        return 0
    if value >= Q15_ONE:
        return Q15_ONE
    return int(value)


def _q15_mul(left_q15: int, right_q15: int) -> int:
    a = _q15_clamp(left_q15)
    b = _q15_clamp(right_q15)
    return _q15_clamp(((a * b) + 16384) >> 15)


def _q15_ratio(num: int, den: int) -> int:
    if den <= 0 or num <= 0:
        return 0
    if num >= den:
        return Q15_ONE
    return _q15_clamp(((num * Q15_ONE) + (den // 2)) // den)


def _q15_blend(primary: int, secondary: int, weight: int) -> int:
    w = _q15_clamp(weight)
    inv_w = Q15_ONE - w
    return _q15_clamp(_q15_mul(primary, w) + _q15_mul(secondary, inv_w))


def _popcount64(mask: int) -> int:
    return bin(mask & MASK_U64).count("1")


def _stamp_hash(token_hash: int) -> int:
    first_bit = token_hash & 63
    second_bit = (token_hash >> 17) & 63
    return (1 << first_bit) | (1 << second_bit)


def compute_keyword_bloom_py(text: str) -> int:
    """Pure-Python 64-bit keyword Bloom filter matching freehand_vctx_keyword_bloom_u64() bit-for-bit."""
    raw = text.encode("utf-8", "replace")[:VCTX_MAX_SCAN_BYTES]
    bloom = 0
    token_hash = FNV64_OFFSET_BASIS
    token_len = 0
    for byte_val in raw + b"\x00":
        is_kw = (
            (97 <= byte_val <= 122)
            or (65 <= byte_val <= 90)
            or (48 <= byte_val <= 57)
            or byte_val == 95
        )
        if is_kw:
            if token_len < 64:
                lower = byte_val + 32 if 65 <= byte_val <= 90 else byte_val
                token_hash = ((token_hash ^ lower) * FNV64_PRIME) & MASK_U64
                token_len += 1
        else:
            if token_len >= 3:
                bloom |= _stamp_hash(token_hash)
            token_hash = FNV64_OFFSET_BASIS
            token_len = 0
    return bloom & MASK_U64


def compute_symbol_bloom_py(text: str) -> int:
    """Pure-Python 64-bit code-symbol Bloom filter matching freehand_vctx_symbol_bloom_u64() bit-for-bit."""
    raw = text.encode("utf-8", "replace")[:VCTX_MAX_SCAN_BYTES]
    bloom = 0
    token_hash = FNV64_OFFSET_BASIS
    token_len = 0
    has_punct = False
    has_camel = False
    has_digit = False
    prev_lower = False
    for byte_val in raw + b"\x00":
        is_upper = 65 <= byte_val <= 90
        is_lower = 97 <= byte_val <= 122
        is_digit = 48 <= byte_val <= 57
        is_sym = is_upper or is_lower or is_digit or byte_val in (95, 46, 47, 45, 58)
        if is_sym:
            if byte_val in (95, 46, 47):
                has_punct = True
            if prev_lower and is_upper:
                has_camel = True
            if is_digit:
                has_digit = True
            if token_len < 96:
                lower = byte_val + 32 if is_upper else byte_val
                token_hash = ((token_hash ^ lower) * FNV64_PRIME) & MASK_U64
                token_len += 1
            prev_lower = is_lower
        else:
            if token_len >= 3 and (has_punct or has_camel or (has_digit and token_len >= 4)):
                bloom |= _stamp_hash(token_hash)
            token_hash = FNV64_OFFSET_BASIS
            token_len = 0
            has_punct = False
            has_camel = False
            has_digit = False
            prev_lower = False
    return bloom & MASK_U64


def compute_symbol_bloom(text: str) -> int:
    """Compute 64-bit code-symbol Bloom via C99 ABI v3 when loaded, else pure-Python fallback."""
    native_val = native_core.compute_symbol_bloom_native(text)
    return native_val if native_val is not None else compute_symbol_bloom_py(text)


def compute_keyword_bloom(text: str) -> int:
    """Compute 64-bit keyword Bloom via compiled C99 ABI when loaded, else pure-Python fallback."""
    native_val = native_core.compute_keyword_bloom_native(text)
    return native_val if native_val is not None else compute_keyword_bloom_py(text)


def _bloom_overlap_q15(left: int, right: int) -> int:
    shared = _popcount64(left & right)
    if shared == 0:
        return 0
    total = _popcount64(left) + _popcount64(right)
    return _q15_ratio(shared * 2, total)


def _bloom_containment_q15(query_bloom: int, page_bloom: int) -> int:
    q_bits = _popcount64(query_bloom)
    if q_bits == 0:
        return 0
    return _q15_ratio(_popcount64(query_bloom & page_bloom), q_bits)


def wire_spider_web_py(
    pages: list[dict[str, Any]],
    *,
    temperature_q15: int = 16384,
    symbol_weight_q15: int = 21299,
) -> list[dict[str, Any]]:
    """Pure-Python deterministic Top-4 Spider Web builder matching C99 freehand_vctx_wire_spider_web()."""
    count = min(len(pages), VCTX_MAX_PAGES)
    out = [dict(p) for p in pages[:count]]
    sym_w = _q15_clamp(symbol_weight_q15)
    sharpness = Q15_ONE - _q15_clamp(temperature_q15)
    pin_mask = FLAG_PINNED_BASE | FLAG_USER_PINNED
    for src_idx in range(count):
        src = out[src_idx]
        top_ids = [0, 0, 0, 0]
        top_weights = [0, 0, 0, 0]
        for peer_idx in range(count):
            if peer_idx == src_idx:
                continue
            dist = abs(src_idx - peer_idx)
            peer = out[peer_idx]
            if not (
                dist <= VCTX_GRAPH_WINDOW
                or (int(peer.get("flags", 0)) & pin_mask) != 0
                or int(peer.get("base_importance_q15", 0)) >= 24576
                or (peer_idx % VCTX_HUB_STRIDE) == 0
            ):
                continue
            s_sym = int(src.get("symbol_bloom_u64", 0))
            p_sym = int(peer.get("symbol_bloom_u64", 0))
            kw_q15 = _bloom_overlap_q15(int(src.get("keyword_bloom_u64", 0)), int(peer.get("keyword_bloom_u64", 0)))
            if s_sym != 0 and p_sym != 0:
                sym_q15 = _bloom_overlap_q15(s_sym, p_sym)
                sem_q15 = _q15_blend(sym_q15, kw_q15, sym_w)
            else:
                sem_q15 = kw_q15
            boosted = sem_q15
            if dist == 1:
                boosted += 4915
            elif dist <= 4 and sem_q15 > 0:
                boosted += 2458
            sem_q15 = _q15_clamp(boosted)
            if sem_q15 == 0:
                continue
            weight = _q15_blend(_q15_mul(sem_q15, sem_q15), sem_q15, sharpness)
            if weight == 0:
                continue
            cand_id = int(peer.get("page_id", peer_idx + 1))
            for slot in range(VCTX_SPIDER_DEGREE):
                if weight > top_weights[slot] or (
                    weight == top_weights[slot] and (top_ids[slot] == 0 or cand_id < top_ids[slot])
                ):
                    for pos in range(VCTX_SPIDER_DEGREE - 1, slot, -1):
                        top_ids[pos] = top_ids[pos - 1]
                        top_weights[pos] = top_weights[pos - 1]
                    top_ids[slot] = cand_id
                    top_weights[slot] = weight
                    break
        src["spider_target_id"] = top_ids
        src["spider_weight_q15"] = top_weights
    return out


def serialize_vctx_index_py(pages: list[dict[str, Any]], sync_epoch: int = 1) -> bytes:
    """Pure-Python Little-Endian dual-CRC64 FHVC v1 serializer matching C99 bit-for-bit."""
    bounded = pages[:VCTX_MAX_PAGES]
    payload_chunks: list[bytes] = []
    for idx, page in enumerate(bounded):
        c_hex = str(page.get("content_hash", "")).ljust(32, "0")[:32]
        c_lo = int(c_hex[:16], 16)
        c_hi = int(c_hex[16:32], 16)
        targets = (list(page.get("spider_target_id") or [0, 0, 0, 0]) + [0, 0, 0, 0])[:4]
        weights = (list(page.get("spider_weight_q15") or [0, 0, 0, 0]) + [0, 0, 0, 0])[:4]
        payload_chunks.append(_PAGE_STRUCT.pack(
            int(page.get("page_id", idx + 1)),
            max(0, int(page.get("token_count", 0))),
            max(0, min(2, int(page.get("tier", 1)))),
            max(0, int(page.get("flags", 0))),
            c_lo,
            c_hi,
            int(page.get("keyword_bloom_u64", 0)) & MASK_U64,
            int(page.get("symbol_bloom_u64", 0)) & MASK_U64,
            max(0, int(page.get("payload_offset_u64", 0))),
            max(0, int(page.get("payload_bytes_u32", 0))),
            max(0, int(page.get("last_access_turn", 0))),
            int(page.get("payload_crc64", 0)) & MASK_U64,
            int(targets[0]), int(targets[1]), int(targets[2]), int(targets[3]),
            _q15_clamp(int(weights[0])), _q15_clamp(int(weights[1])),
            _q15_clamp(int(weights[2])), _q15_clamp(int(weights[3])),
            _q15_clamp(int(page.get("base_importance_q15", 8192))),
            0,
            max(0, int(page.get("sync_generation_u32", 0))),
        ))
    payload = b"".join(payload_chunks)
    payload_crc = compute_fnv64a_bytes(payload)
    hdr_prefix = _HEADER_PREFIX_STRUCT.pack(
        VCTX_MAGIC, VCTX_FORMAT_VERSION, VCTX_RECORD_BYTES, len(bounded), max(0, int(sync_epoch)), payload_crc
    )
    header_crc = compute_fnv64a_bytes(hdr_prefix)
    return hdr_prefix + struct.pack("<Q", header_crc) + payload


def deserialize_vctx_index_py(raw_bytes: bytes) -> tuple[list[dict[str, Any]], int] | None:
    """Pure-Python dual-CRC64 FHVC v1 deserializer matching C99 validation rules."""
    if len(raw_bytes) < VCTX_HEADER_BYTES:
        return None
    magic, version, rec_size, count, sync_epoch, payload_crc = _HEADER_PREFIX_STRUCT.unpack_from(raw_bytes, 0)
    (header_crc,) = struct.unpack_from("<Q", raw_bytes, 24)
    if header_crc != compute_fnv64a_bytes(raw_bytes[:24]):
        return None
    if magic != VCTX_MAGIC or version != VCTX_FORMAT_VERSION or rec_size != VCTX_RECORD_BYTES:
        return None
    if count > VCTX_MAX_PAGES or len(raw_bytes) != VCTX_HEADER_BYTES + (count * VCTX_RECORD_BYTES):
        return None
    payload = raw_bytes[VCTX_HEADER_BYTES:]
    if compute_fnv64a_bytes(payload) != payload_crc:
        return None
    pages: list[dict[str, Any]] = []
    for idx in range(count):
        fields = _PAGE_STRUCT.unpack_from(payload, idx * VCTX_RECORD_BYTES)
        page_id = fields[0]
        targets = list(fields[12:16])
        weights = list(fields[16:20])
        if page_id == 0 or page_id > VCTX_MAX_PAGES or fields[2] > 2 or fields[20] > Q15_ONE or fields[21] != 0:
            return None
        for t_id, w_val in zip(targets, weights):
            if w_val > Q15_ONE or (t_id != 0 and (t_id == page_id or t_id > count)):
                return None
        pages.append({
            "page_id": page_id,
            "token_count": fields[1],
            "tier": fields[2],
            "flags": fields[3],
            "content_hash": f"{fields[4]:016x}{fields[5]:016x}",
            "keyword_bloom_u64": fields[6],
            "symbol_bloom_u64": fields[7],
            "payload_offset_u64": fields[8],
            "payload_bytes_u32": fields[9],
            "last_access_turn": fields[10],
            "payload_crc64": fields[11],
            "spider_target_id": targets,
            "spider_weight_q15": weights,
            "base_importance_q15": fields[20],
            "sync_generation_u32": fields[22],
        })
    return pages, int(sync_epoch)


def select_spider_bridge_py(
    pages: list[dict[str, Any]],
    *,
    l1_budget_tokens: int,
    keep_recent_turns: int,
    max_hops: int,
    min_reliability_q15: int,
    hop_decay_q15: int,
    temperature_q15: int,
    symbol_weight_q15: int,
    query_keyword_bloom_u64: int,
    query_symbol_bloom_u64: int,
) -> tuple[list[bool], list[int], dict[str, Any]]:
    """Pure-Python Maximum-Reliability Path Spider Bridge matching C99 ABI v3 bit-for-bit."""
    _ = temperature_q15
    count = min(len(pages), VCTX_MAX_PAGES)
    if count == 0:
        return [], [], {
            "total_pages": 0, "staged_pages": 0, "paged_out_pages": 0,
            "pruned_weak_edges": 0, "spider_hops_executed": 0,
            "saved_percent": 0.0, "max_branch_reliability_q15": 0,
            "virtual_total_tokens": 0, "staged_tokens": 0, "paged_out_tokens": 0,
        }
    hops_cap = max(0, min(VCTX_MAX_HOPS, int(max_hops)))
    min_rel = _q15_clamp(min_reliability_q15)
    decay = 27853 if hop_decay_q15 == 0 else _q15_clamp(hop_decay_q15)
    sym_w = _q15_clamp(symbol_weight_q15)
    best_rel = [0] * count
    best_parent = [0] * count
    has_sym = (query_symbol_bloom_u64 & MASK_U64) != 0
    has_kw = (query_keyword_bloom_u64 & MASK_U64) != 0

    for idx in range(count):
        page = pages[idx]
        if not has_sym and not has_kw:
            seed = _q15_clamp(int(page.get("base_importance_q15", 8192)))
        else:
            s_sc = _bloom_containment_q15(query_symbol_bloom_u64, int(page.get("symbol_bloom_u64", 0))) if has_sym else 0
            k_sc = _bloom_containment_q15(query_keyword_bloom_u64, int(page.get("keyword_bloom_u64", 0))) if has_kw else 0
            seed = _q15_blend(s_sc, k_sc, sym_w) if (has_sym and has_kw) else (s_sc if has_sym else k_sc)
        if seed >= min_rel:
            best_rel[idx] = seed

    pruned_edges = 0
    hops_executed = 0
    for hop in range(1, hops_cap + 1):
        next_rel = list(best_rel)
        next_parent = list(best_parent)
        improved = False
        for src_idx in range(count):
            src_rel = best_rel[src_idx]
            if src_rel == 0 or src_rel < min_rel:
                continue
            targets = pages[src_idx].get("spider_target_id") or [0, 0, 0, 0]
            weights = pages[src_idx].get("spider_weight_q15") or [0, 0, 0, 0]
            for k in range(VCTX_SPIDER_DEGREE):
                t_id = int(targets[k])
                edge_q15 = int(weights[k])
                if t_id == 0 or t_id > count or edge_q15 == 0:
                    continue
                cand_rel = _q15_mul(src_rel, _q15_mul(edge_q15, decay))
                if cand_rel < min_rel:
                    pruned_edges += 1
                    continue
                dst_idx = t_id - 1
                if cand_rel > next_rel[dst_idx]:
                    next_rel[dst_idx] = cand_rel
                    next_parent[dst_idx] = int(pages[src_idx].get("page_id", src_idx + 1))
                    improved = True
        best_rel = next_rel
        best_parent = next_parent
        hops_executed = hop
        if not improved:
            break

    pin_mask = FLAG_PINNED_BASE | FLAG_USER_PINNED
    stage_mask = [False] * count
    used_tokens = 0
    budget = max(0, int(l1_budget_tokens))
    for idx in range(count):
        if (int(pages[idx].get("flags", 0)) & pin_mask) != 0:
            stage_mask[idx] = True
            used_tokens += max(0, int(pages[idx].get("token_count", 0)))
    if keep_recent_turns > 0:
        recent_start = max(0, count - keep_recent_turns)
        for cur in range(count - 1, recent_start - 1, -1):
            if stage_mask[cur]:
                continue
            tok = max(0, int(pages[cur].get("token_count", 0)))
            if budget == 0 or (used_tokens + tok) <= budget:
                stage_mask[cur] = True
                used_tokens += tok

    evaluated = [False] * count
    for _pass in range(count):
        best_idx = -1
        best_score = -1
        for idx in range(count):
            if stage_mask[idx] or evaluated[idx] or best_rel[idx] < min_rel:
                continue
            if best_rel[idx] > best_score:
                best_score = best_rel[idx]
                best_idx = idx
        if best_idx < 0:
            break
        evaluated[best_idx] = True
        chain: list[int] = []
        cursor = best_idx
        for _step in range(VCTX_MAX_HOPS + 1):
            if cursor in chain:
                break
            chain.append(cursor)
            p_id = best_parent[cursor]
            if p_id <= 0 or p_id > count:
                break
            cursor = p_id - 1
        chain_cost = sum(max(0, int(pages[n].get("token_count", 0))) for n in chain if not stage_mask[n])
        if budget == 0 or (used_tokens + chain_cost) <= budget:
            for n in chain:
                if not stage_mask[n]:
                    stage_mask[n] = True
                    used_tokens += max(0, int(pages[n].get("token_count", 0)))

    total_tokens = sum(max(0, int(p.get("token_count", 0))) for p in pages[:count])
    staged_tokens = sum(max(0, int(pages[i].get("token_count", 0))) for i in range(count) if stage_mask[i])
    paged_out_tokens = max(0, total_tokens - staged_tokens)
    staged_pages = sum(1 for s in stage_mask if s)
    saved_tenths = 0 if total_tokens == 0 else min(1000, ((paged_out_tokens * 1000) + (total_tokens // 2)) // total_tokens)
    return stage_mask, best_rel, {
        "total_pages": count,
        "staged_pages": staged_pages,
        "paged_out_pages": count - staged_pages,
        "pruned_weak_edges": pruned_edges,
        "spider_hops_executed": hops_executed,
        "saved_percent": round(saved_tenths / 10.0, 1),
        "max_branch_reliability_q15": max(best_rel) if best_rel else 0,
        "virtual_total_tokens": total_tokens,
        "staged_tokens": staged_tokens,
        "paged_out_tokens": paged_out_tokens,
    }


def wire_spider_web(
    pages: list[dict[str, Any]],
    *,
    temperature_q15: int = 16384,
    symbol_weight_q15: int = 21299,
) -> tuple[list[dict[str, Any]], str]:
    """Wire Top-4 Spider Web edges via C99 ABI v3 when loaded, else pure-Python fallback."""
    native_out = native_core.vctx_wire_spider_web_native(
        pages, temperature_q15=temperature_q15, symbol_weight_q15=symbol_weight_q15
    )
    if native_out is not None:
        return native_out, "c99-native"
    return wire_spider_web_py(pages, temperature_q15=temperature_q15, symbol_weight_q15=symbol_weight_q15), "python-fallback"


def serialize_vctx_index(pages: list[dict[str, Any]], sync_epoch: int = 1) -> tuple[bytes, str]:
    """Serialize FHVC v1 index via C99 ABI v3 when loaded, else pure-Python fallback."""
    native_bytes = native_core.vctx_serialize_index_native(pages, sync_epoch=sync_epoch)
    if native_bytes is not None:
        return native_bytes, "c99-native"
    return serialize_vctx_index_py(pages, sync_epoch=sync_epoch), "python-fallback"


def deserialize_vctx_index(raw_bytes: bytes) -> tuple[list[dict[str, Any]], int, str] | None:
    """Deserialize and dual-CRC64 verify FHVC v1 index via C99 ABI v3 or Python fallback."""
    native_res = native_core.vctx_deserialize_index_native(raw_bytes)
    if native_res is not None:
        return native_res[0], native_res[1], "c99-native"
    py_res = deserialize_vctx_index_py(raw_bytes)
    if py_res is not None:
        return py_res[0], py_res[1], "python-fallback"
    return None


def _message_text_and_tokens(msg: dict[str, Any]) -> tuple[str, int]:
    role = str(msg.get("role") or msg.get("type") or "")
    parts: list[str] = [role]
    content = msg.get("content", "")
    if isinstance(content, str) and content:
        parts.append(content)
    elif isinstance(content, list):
        for item in content:
            if isinstance(item, dict):
                blk_txt = item.get("text") or item.get("content") or item.get("thinking")
                if isinstance(blk_txt, str) and blk_txt:
                    parts.append(blk_txt)
                elif item.get("input") is not None:
                    parts.append(json.dumps(item.get("input"), sort_keys=True, ensure_ascii=False))
            elif item:
                parts.append(str(item))
    output_val = msg.get("output")
    if isinstance(output_val, str) and output_val:
        parts.append(output_val)
    if msg.get("type") == "function_call":
        if msg.get("name"):
            parts.append(str(msg.get("name")))
        if msg.get("arguments"):
            parts.append(str(msg.get("arguments")))
    for extra_key in ("reasoning_content", "reasoning"):
        extra_val = msg.get(extra_key)
        if isinstance(extra_val, str) and extra_val:
            parts.append(extra_val)
    for tc in msg.get("tool_calls") or []:
        if isinstance(tc, dict):
            fn = tc.get("function") if isinstance(tc.get("function"), dict) else {}
            parts.append(str(fn.get("name", "")))
            parts.append(str(fn.get("arguments", "")))
    joined = " ".join(p for p in parts if p)
    est_tokens = max(8, native_core.estimate_tokens(joined))
    return joined, est_tokens


def sync_virtual_pages(
    session_dir: Path,
    messages: list[dict[str, Any]],
    *,
    model_name: str = "",
    physical_window_tokens: int = 0,
    preset_override: str = "auto",
    user_pinned_pages: set[int] | None = None,
) -> dict[str, Any]:
    """Mirror conversation messages into deduplicated L3 NVMe/SSD pages and wire the L2 C99 Spider Web."""
    preset = resolve_spider_preset(
        model_name, preset_override=preset_override, physical_window_tokens=physical_window_tokens
    )
    existing_raw = load_index_bytes(session_dir)
    existing_pages: list[dict[str, Any]] = []
    sync_epoch = 1
    if existing_raw:
        decoded = deserialize_vctx_index(existing_raw)
        if decoded is not None:
            existing_pages, sync_epoch, _ = decoded

    by_hash: dict[str, dict[str, Any]] = {
        str(p["content_hash"]): p for p in existing_pages if p.get("content_hash")
    }
    by_page_id: dict[int, dict[str, Any]] = {
        int(p["page_id"]): p for p in existing_pages if int(p.get("page_id", 0)) > 0
    }
    explicit_pins = user_pinned_pages is not None
    pinned_set = set(user_pinned_pages or ())
    micro_threshold = int(preset["micro_offload_tokens"])
    pages: list[dict[str, Any]] = []
    pending_appends: list[tuple[int, str, bytes]] = []
    pending_by_hash: dict[str, int] = {}
    bounded_msgs = messages[:VCTX_MAX_PAGES]
    total_msgs = len(bounded_msgs)

    for idx, msg in enumerate(bounded_msgs):
        page_id = idx + 1
        canonical_bytes = json.dumps(msg, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
        content_hash = hashlib.sha256(canonical_bytes).hexdigest()[:32]
        text_body, token_est = _message_text_and_tokens(msg)
        role = str(msg.get("role", ""))
        item_type = str(msg.get("type", ""))
        is_tool = (role == "tool") or (item_type == "function_call_output")
        tier = 0 if (idx == 0 or role == "system") else (2 if is_tool else 1)
        prior_same_id = by_page_id.get(page_id)
        flags = FLAG_L2_RAM | FLAG_L3_SSD
        if idx == 0 or role == "system":
            flags |= FLAG_PINNED_BASE
        if explicit_pins:
            if page_id in pinned_set:
                flags |= FLAG_USER_PINNED
        elif prior_same_id is not None and (int(prior_same_id.get("flags", 0)) & FLAG_USER_PINNED):
            flags |= FLAG_USER_PINNED
        if is_tool and token_est >= micro_threshold:
            flags |= FLAG_MICRO_OFFLOADED
        is_stub = _flash_io.is_archived_stub_text(text_body)
        if is_stub:
            flags |= FLAG_PAGED_OUT
        else:
            flags |= FLAG_L1_GPU

        # Never overwrite an archived page's L3 payload pointer, CRC64, token count, or Blooms with a stub!
        if is_stub and prior_same_id is not None and int(prior_same_id.get("payload_bytes_u32", 0)) > 0:
            offset = int(prior_same_id["payload_offset_u64"])
            byte_len = int(prior_same_id["payload_bytes_u32"])
            crc64 = int(prior_same_id["payload_crc64"])
            content_hash = str(prior_same_id["content_hash"])
            kw_bloom = int(prior_same_id["keyword_bloom_u64"])
            sym_bloom = int(prior_same_id["symbol_bloom_u64"])
            token_est = max(token_est, int(prior_same_id.get("token_count", 0)))
            last_access = int(prior_same_id.get("last_access_turn", page_id)) or page_id
        else:
            prev = by_hash.get(content_hash)
            last_access = (
                int(prior_same_id.get("last_access_turn", page_id))
                if prior_same_id is not None and str(prior_same_id.get("content_hash")) == content_hash
                else max(page_id, total_msgs)
            )
            if prev is not None and int(prev.get("payload_bytes_u32", 0)) == len(canonical_bytes):
                offset = int(prev["payload_offset_u64"])
                byte_len = int(prev["payload_bytes_u32"])
                crc64 = int(prev["payload_crc64"])
                kw_bloom = int(prev["keyword_bloom_u64"])
                sym_bloom = int(prev["symbol_bloom_u64"])
            else:
                offset = 0
                byte_len = len(canonical_bytes)
                crc64 = 0
                kw_bloom = compute_keyword_bloom(text_body)
                sym_bloom = compute_symbol_bloom(text_body)
                if content_hash not in pending_by_hash:
                    pending_by_hash[content_hash] = len(pending_appends)
                    pending_appends.append((idx, content_hash, canonical_bytes))

        base_imp = 31130 if (flags & (FLAG_PINNED_BASE | FLAG_USER_PINNED)) else (13107 if tier == 2 else 19661)
        pages.append({
            "page_id": page_id,
            "token_count": token_est,
            "tier": tier,
            "flags": flags,
            "content_hash": content_hash,
            "keyword_bloom_u64": kw_bloom,
            "symbol_bloom_u64": sym_bloom,
            "payload_offset_u64": offset,
            "payload_bytes_u32": byte_len,
            "last_access_turn": last_access,
            "payload_crc64": crc64,
            "spider_target_id": [0, 0, 0, 0],
            "spider_weight_q15": [0, 0, 0, 0],
            "base_importance_q15": base_imp,
            "sync_generation_u32": sync_epoch + 1,
        })

    new_appends = len(pending_appends)
    if pending_appends:
        appended_meta = append_page_payloads_batch(
            session_dir, [raw for _, _, raw in pending_appends], sync_dat=True
        )
        hash_to_meta: dict[str, tuple[int, int, int]] = {}
        for (_, chash, _), meta in zip(pending_appends, appended_meta):
            hash_to_meta[chash] = meta
        for page in pages:
            chash = str(page["content_hash"])
            if page["payload_crc64"] == 0 and chash in hash_to_meta:
                off, blen, crc = hash_to_meta[chash]
                page["payload_offset_u64"] = off
                page["payload_bytes_u32"] = blen
                page["payload_crc64"] = crc

    wired_pages, wire_engine = wire_spider_web(
        pages,
        temperature_q15=int(preset["temperature_q15"]),
        symbol_weight_q15=int(preset["symbol_weight_q15"]),
    )
    next_epoch = sync_epoch + (1 if new_appends > 0 or len(wired_pages) != len(existing_pages) else 0)
    idx_bytes, codec_engine = serialize_vctx_index(wired_pages, sync_epoch=next_epoch)
    atomic_write_bytes(vctx_index_path(session_dir), idx_bytes)

    dat_bytes = vctx_data_path(session_dir).stat().st_size if vctx_data_path(session_dir).is_file() else 0
    total_links = sum(sum(1 for t in p["spider_target_id"] if t > 0) for p in wired_pages)
    l3_ssd_pages = sum(1 for p in wired_pages if int(p.get("flags", 0)) & FLAG_PAGED_OUT)
    l1_gpu_pages = len(wired_pages) - l3_ssd_pages
    return {
        "engine": wire_engine if wire_engine == codec_engine else codec_engine,
        "abi_version": native_core.native_abi_version(),
        "flash_io": _flash_io.flash_io_status_snapshot(),
        "sync_epoch": next_epoch,
        "page_count": len(wired_pages),
        "l1_gpu_pages": l1_gpu_pages,
        "l3_ssd_pages": l3_ssd_pages,
        "new_pages_written": new_appends,
        "virtual_total_tokens": sum(int(p["token_count"]) for p in wired_pages),
        "spider_links": total_links,
        "index_bytes": len(idx_bytes),
        "data_bytes": int(dat_bytes),
        "preset": preset,
        "pages": wired_pages,
    }


def load_virtual_pages(session_dir: Path) -> tuple[list[dict[str, Any]], int, str]:
    """Load and dual-CRC64 verify L2 virtual page table from L3 vctx_pages.idx."""
    raw = load_index_bytes(session_dir)
    if not raw:
        return [], 0, native_core.engine_name()
    decoded = deserialize_vctx_index(raw)
    if decoded is None:
        return [], 0, native_core.engine_name()
    return decoded


def select_spider_bridge(
    session_dir: Path,
    *,
    query_text: str = "",
    model_name: str = "",
    physical_window_tokens: int = 0,
    preset_override: str = "auto",
    l1_budget_tokens: int = 0,
    effective_context_pct: int = 100,
    pinned_page_ids: set[int] | None = None,
    min_reliability_pct_override: float | None = None,
    max_hops_override: int | None = None,
    symbol_weight_pct_override: float | None = None,
) -> dict[str, Any]:
    """Select the highest-reliability Spider Chain Bridge into L1 physical memory."""
    pages, sync_epoch, _ = load_virtual_pages(session_dir)
    preset = resolve_spider_preset(
        model_name,
        preset_override=preset_override,
        physical_window_tokens=physical_window_tokens,
        explicit_l1_budget=l1_budget_tokens,
        effective_context_pct=effective_context_pct,
    )
    if min_reliability_pct_override is not None and float(min_reliability_pct_override) > 0:
        clamped_pct = max(5.0, min(95.0, float(min_reliability_pct_override)))
        preset["min_reliability_q15"] = _q15_clamp(round((clamped_pct / 100.0) * Q15_ONE))
        preset["min_reliability_pct"] = round((int(preset["min_reliability_q15"]) * 100.0) / Q15_ONE, 1)
    if max_hops_override is not None and int(max_hops_override) >= 0:
        preset["max_hops"] = max(0, min(VCTX_MAX_HOPS, int(max_hops_override)))
    if symbol_weight_pct_override is not None and float(symbol_weight_pct_override) >= 0:
        sym_pct = max(0.0, min(100.0, float(symbol_weight_pct_override)))
        preset["symbol_weight_q15"] = _q15_clamp(round((sym_pct / 100.0) * Q15_ONE))
    preset["symbol_weight_pct"] = round((int(preset["symbol_weight_q15"]) * 100.0) / Q15_ONE, 1)
    if pinned_page_ids:
        pages = [
            {**p, "flags": int(p["flags"]) | (FLAG_USER_PINNED if int(p["page_id"]) in pinned_page_ids else 0)}
            for p in pages
        ]
    q_kw = compute_keyword_bloom(query_text) if query_text.strip() else 0
    q_sym = compute_symbol_bloom(query_text) if query_text.strip() else 0

    native_res = native_core.vctx_select_spider_bridge_native(
        pages,
        l1_budget_tokens=int(preset["l1_budget_tokens"]),
        keep_recent_turns=int(preset["keep_recent_turns"]),
        max_hops=int(preset["max_hops"]),
        min_reliability_q15=int(preset["min_reliability_q15"]),
        hop_decay_q15=int(preset["hop_decay_q15"]),
        temperature_q15=int(preset["temperature_q15"]),
        symbol_weight_q15=int(preset["symbol_weight_q15"]),
        query_keyword_bloom_u64=q_kw,
        query_symbol_bloom_u64=q_sym,
    )
    if native_res is not None:
        stage_mask, rel_q15, report = native_res
        engine = "c99-native"
    else:
        stage_mask, rel_q15, report = select_spider_bridge_py(
            pages,
            l1_budget_tokens=int(preset["l1_budget_tokens"]),
            keep_recent_turns=int(preset["keep_recent_turns"]),
            max_hops=int(preset["max_hops"]),
            min_reliability_q15=int(preset["min_reliability_q15"]),
            hop_decay_q15=int(preset["hop_decay_q15"]),
            temperature_q15=int(preset["temperature_q15"]),
            symbol_weight_q15=int(preset["symbol_weight_q15"]),
            query_keyword_bloom_u64=q_kw,
            query_symbol_bloom_u64=q_sym,
        )
        engine = "python-fallback"

    enriched_pages: list[dict[str, Any]] = []
    for idx, page in enumerate(pages):
        rel_val = rel_q15[idx] if idx < len(rel_q15) else 0
        staged = stage_mask[idx] if idx < len(stage_mask) else False
        flags_val = int(page.get("flags", 0))
        links = [
            {
                "target_id": int(page["spider_target_id"][k]),
                "weight_pct": round((int(page["spider_weight_q15"][k]) * 100.0) / Q15_ONE, 1),
            }
            for k in range(VCTX_SPIDER_DEGREE)
            if int(page["spider_target_id"][k]) > 0
        ]
        enriched_pages.append({
            **page,
            "staged": bool(staged),
            "layer": "L1_GPU" if staged else "L3_SSD",
            "is_paged_out": bool(flags_val & FLAG_PAGED_OUT),
            "resident_layer": "L3_SSD" if (flags_val & FLAG_PAGED_OUT) else "L1_GPU",
            "micro_offloaded": bool(flags_val & FLAG_MICRO_OFFLOADED),
            "crc64_hex": f"{int(page.get('payload_crc64', 0)):016x}"[:10],
            "reliability_q15": int(rel_val),
            "reliability_pct": round((int(rel_val) * 100.0) / Q15_ONE, 1),
            "links": links,
        })

    return {
        "engine": engine,
        "abi_version": native_core.native_abi_version(),
        "health": native_core.vctx_health_status_native(),
        "flash_io": _flash_io.flash_io_status_snapshot(),
        "sync_epoch": sync_epoch,
        "query": query_text,
        "preset": preset,
        "report": report,
        "staged_page_ids": [p["page_id"] for p in enriched_pages if p["staged"]],
        "pages": enriched_pages,
    }


def _estimate_bucket_tokens(prompt_text: str, items: list[dict[str, Any]]) -> dict[str, int]:
    """Fast deterministic C99 ABI v6 BPE-aware token-bucket estimator for Context Rot checks."""
    est = native_core.estimate_tokens
    sys_tok = est(prompt_text) if prompt_text else 0
    msg_tok = call_tok = out_tok = reas_tok = 0
    for it in items:
        if not isinstance(it, dict):
            continue
        role = str(it.get("role") or "")
        kind = str(it.get("type") or "")
        if kind == "function_call_output" or role == "tool":
            txt = str(it.get("output") if kind == "function_call_output" else it.get("content") or "")
            out_tok += est(txt)
        elif kind == "function_call":
            txt = str(it.get("arguments") or "")
            call_tok += est(txt)
        elif kind == "reasoning":
            txt = json.dumps(it.get("summary") or it.get("content") or "", ensure_ascii=False)
            reas_tok += est(txt)
        else:
            if it.get("reasoning_content") or it.get("reasoning"):
                rtxt = str(it.get("reasoning_content") or it.get("reasoning") or "")
                reas_tok += est(rtxt)
            if isinstance(it.get("tool_calls"), list):
                for tc in it["tool_calls"]:
                    if isinstance(tc, dict):
                        args = str((tc.get("function") or {}).get("arguments") or "")
                        call_tok += est(args)
            c = it.get("content")
            if isinstance(c, list):
                for blk in c:
                    if isinstance(blk, dict) and blk.get("type") == "tool_result":
                        out_tok += est(str(blk.get("content") or ""))
                    elif isinstance(blk, dict) and blk.get("type") == "tool_use":
                        call_tok += est(json.dumps(blk.get("input") or {}, ensure_ascii=False))
                    elif isinstance(blk, dict) and blk.get("type") == "thinking":
                        reas_tok += est(str(blk.get("thinking") or ""))
                    else:
                        msg_tok += est(json.dumps(blk, ensure_ascii=False))
            elif isinstance(c, str) and c:
                msg_tok += est(c)
    return {
        "system_tokens": sys_tok,
        "messages_tokens": msg_tok,
        "tool_calls_tokens": call_tok,
        "tool_outputs_tokens": out_tok,
        "reasoning_tokens": reas_tok,
    }


def auto_offload_if_needed(
    session_dir: Path,
    prompt_text: str,
    items: list[dict[str, Any]],
    *,
    is_cold: bool,
    model_name: str = "",
    physical_window_tokens: int = 0,
    effective_cap_pct: int = 100,
    preset_override: str = "auto",
    explicit_budget_tokens: int = 0,
) -> dict[str, Any]:
    """Opt-in cache-aware C99 L1 GPU -> L3 SSD offloading.

    Never busts a HOT KV prefix cache while L1 has ample headroom. Automatically stages the
    C99 Q15 Maximum-Reliability Spider Path and offloads older bulky tool outputs to L3 SSD when:
      1) KV prefix cache is COLD and (noise_ratio >= 60% or effective_used >= 55%), OR
      2) L1 effective usage reaches critical pressure (>= 75%), preventing 100% overflow/rot.
    """
    if len(items) < 4:
        return {"triggered": False, "reason": "too_short"}
    buckets = _estimate_bucket_tokens(prompt_text, items)
    total_used = sum(buckets.values())
    window = max(0, int(physical_window_tokens or 0))
    cap = int(effective_cap_pct) if int(effective_cap_pct or 100) in (25, 40, 50, 100) else 100
    phys_used_pct = round(min(100.0, (total_used * 100.0) / float(window)), 1) if window > 0 else 0.0
    native_rep = native_core.compute_context_budget_native(
        system_tokens=buckets["system_tokens"],
        messages_tokens=buckets["messages_tokens"],
        tool_calls_tokens=buckets["tool_calls_tokens"],
        tool_outputs_tokens=buckets["tool_outputs_tokens"],
        reasoning_tokens=buckets["reasoning_tokens"],
        window_tokens=window,
        reserve_tokens=0,
        effective_cap_percent=cap,
    )
    if native_rep is not None:
        eff_used_pct = float(native_rep["effective_used_percent"])
        noise_pct = float(native_rep["noise_ratio_pct"])
        eff_window = int(native_rep["effective_window_tokens"])
        budget_engine = "c99-native"
    else:
        eff_window = (window * cap) // 100 if window else 0
        eff_used_pct = round(min(100.0, (total_used * 100.0) / float(eff_window)), 1) if eff_window else 0.0
        noise_tok = buckets["tool_calls_tokens"] + buckets["tool_outputs_tokens"] + buckets["reasoning_tokens"]
        noise_pct = round(min(100.0, (noise_tok * 100.0) / float(total_used)), 1) if total_used else 0.0
        budget_engine = "python-fallback"

    reason = ""
    if (eff_window > 0 and eff_used_pct >= 75.0) or (window > 0 and phys_used_pct >= 75.0):
        reason = "l1_critical_pressure"
    elif len(items) >= 8 and is_cold and (noise_pct >= 60.0 or (eff_window > 0 and eff_used_pct >= 55.0)):
        reason = "cold_cache_high_noise" if noise_pct >= 60.0 else "cold_cache_window_load"
    if not reason:
        return {
            "triggered": False,
            "reason": "hot_cache_protected" if (not is_cold and noise_pct >= 60.0) else "healthy",
            "noise_ratio_pct": noise_pct,
            "effective_used_percent": eff_used_pct,
            "engine": budget_engine,
        }

    vctx_msgs = [{"role": "system", "content": prompt_text}] + list(items)
    sync_virtual_pages(
        session_dir,
        vctx_msgs,
        model_name=model_name,
        physical_window_tokens=window,
        preset_override=preset_override,
    )
    target_budget = int(explicit_budget_tokens) if int(explicit_budget_tokens or 0) > 0 else (
        max(2048, int(eff_window * 0.55)) if eff_window > 0 else max(2048, total_used // 2)
    )
    plan = select_spider_bridge(
        session_dir,
        query_text="",
        model_name=model_name,
        physical_window_tokens=window,
        preset_override=preset_override,
        l1_budget_tokens=target_budget,
    )
    staged_set = set(plan["staged_page_ids"])
    # Under high physical L1 pressure (>=75% of window), keep only the last 2 items hot so huge
    # Turn-1 tool calls/outputs can be offloaded immediately instead of trapping an 8K session.
    critical_phys = (window > 0 and phys_used_pct >= 75.0) or (eff_window > 0 and eff_used_pct >= 95.0)
    tail_keep = 2 if critical_phys else 4
    tail_guard = max(0, len(items) - tail_keep)
    # Collect candidate mutations first so HOT-cache hysteresis can defer tiny (<2000 char) offloads
    # that would otherwise bust a 95%+ KV prefix cache for ~60 tokens every turn.
    pending_ops: list[tuple[Any, int]] = []
    for page in plan["pages"]:
        page_id = int(page["page_id"])
        item_idx = page_id - 2
        if page_id < 2 or item_idx < 0 or item_idx >= tail_guard:
            continue
        if (page_id in staged_set) and not (critical_phys and int(page.get("token_count", 0)) >= 400):
            continue
        item = items[item_idx]
        if not isinstance(item, dict):
            continue
        key_hex = str(page.get("content_hash") or "")[:8]
        stub = (
            f"[L3 SSD page #{page_id} paged out · {page['token_count']} tok · "
            f"key={key_hex} · run `freehand vctx pagein {page_id}`]"
        )
        itype = item.get("type")
        irole = item.get("role")
        if itype == "function_call_output" and isinstance(item.get("output"), str):
            out_s = item["output"]
            if len(out_s) > 160 and "[L3 SSD page #" not in out_s:
                delta = max(0, len(out_s) - len(stub))
                pending_ops.append((lambda it=item, st=stub: it.__setitem__("output", st), delta))
        elif itype == "function_call" and isinstance(item.get("arguments"), str):
            arg_s = item["arguments"]
            if len(arg_s) > 600 and "[L3 SSD page #" not in arg_s:
                stub_json = json.dumps({"_l3_offloaded_page": page_id, "note": stub}, ensure_ascii=False)
                delta = max(0, len(arg_s) - len(stub_json))
                pending_ops.append((lambda it=item, sj=stub_json: it.__setitem__("arguments", sj), delta))
        elif irole == "tool" and isinstance(item.get("content"), str):
            out_s = item["content"]
            if len(out_s) > 160 and "[L3 SSD page #" not in out_s:
                delta = max(0, len(out_s) - len(stub))
                pending_ops.append((lambda it=item, st=stub: it.__setitem__("content", st), delta))
        elif isinstance(item.get("tool_calls"), list):
            tc_targets: list[tuple[dict[str, Any], str]] = []
            delta = 0
            for tc in item["tool_calls"]:
                if isinstance(tc, dict) and isinstance(tc.get("function"), dict):
                    arg_s = tc["function"].get("arguments")
                    if isinstance(arg_s, str) and len(arg_s) > 600 and "[L3 SSD page #" not in arg_s:
                        stub_json = json.dumps({"_l3_offloaded_page": page_id, "note": stub}, ensure_ascii=False)
                        delta += max(0, len(arg_s) - len(stub_json))
                        tc_targets.append((tc["function"], stub_json))
            if tc_targets:
                pending_ops.append((
                    lambda tlist=tc_targets: [fn.__setitem__("arguments", sj) for fn, sj in tlist],
                    delta,
                ))
        elif isinstance(item.get("content"), list):
            blk_targets: list[dict[str, Any]] = []
            delta = 0
            for blk in item["content"]:
                if isinstance(blk, dict) and blk.get("type") == "tool_result":
                    btxt = blk.get("content")
                    if isinstance(btxt, str) and len(btxt) > 160 and "[L3 SSD page #" not in btxt:
                        delta += max(0, len(btxt) - len(stub))
                        blk_targets.append(blk)
            if blk_targets:
                pending_ops.append((
                    lambda blist=blk_targets, st=stub: [b.__setitem__("content", st) for b in blist],
                    delta,
                ))
        elif critical_phys and irole == "assistant" and isinstance(item.get("content"), str):
            asst_s = item["content"]
            if len(asst_s) > 800 and "[L3 SSD page #" not in asst_s:
                delta = max(0, len(asst_s) - len(stub))
                pending_ops.append((lambda it=item, st=stub: it.__setitem__("content", st), delta))

    candidate_saved = sum(d for _, d in pending_ops)
    if (not is_cold) and (window == 0 or phys_used_pct < 85.0) and candidate_saved < 2000:
        return {
            "triggered": False,
            "reason": "hot_cache_hysteresis_deferred",
            "candidate_saved_chars": candidate_saved,
            "noise_ratio_pct": noise_pct,
            "effective_used_percent": eff_used_pct,
            "engine": budget_engine,
        }
    paged_out = 0
    saved_chars = 0
    for apply_fn, delta in pending_ops:
        apply_fn()
        paged_out += 1
        saved_chars += delta
    post_sync = sync_virtual_pages(
        session_dir,
        [{"role": "system", "content": prompt_text}] + list(items),
        model_name=model_name,
        physical_window_tokens=window,
        preset_override=preset_override,
    ) if paged_out else None
    return {
        "triggered": paged_out > 0,
        "reason": reason,
        "paged_out_items": paged_out,
        "saved_chars": saved_chars,
        "noise_ratio_pct": noise_pct,
        "effective_used_percent": eff_used_pct,
        "l1_gpu_pages": post_sync["l1_gpu_pages"] if post_sync else len(items) + 1,
        "l3_ssd_pages": post_sync["l3_ssd_pages"] if post_sync else 0,
        "engine": plan.get("engine", budget_engine),
    }


def verify_virtual_store(session_dir: Path) -> dict[str, Any]:
    """Audit L3 FHVC v1 dual-CRC64 index, wave-batched FNV-64a payloads, and C99 BSS canaries."""
    health = native_core.vctx_health_status_native()
    flash_health = _flash_io.flash_io_status_snapshot()
    raw = load_index_bytes(session_dir)
    if not raw:
        return {
            "ok": bool(health["bss_canaries_ok"]) and bool(flash_health.get("bss_canaries_ok", True)),
            "index_present": False,
            "index_crc_ok": True,
            "pages_checked": 0,
            "pages_corrupt": 0,
            "health": health,
            "flash_io": flash_health,
        }
    decoded = deserialize_vctx_index(raw)
    if decoded is None:
        return {
            "ok": False,
            "index_present": True,
            "index_crc_ok": False,
            "pages_checked": 0,
            "pages_corrupt": 0,
            "health": health,
            "flash_io": flash_health,
        }
    pages, sync_epoch, codec_engine = decoded
    hi_ids = {
        int(p["page_id"])
        for p in pages
        if (int(p.get("flags", 0)) & (FLAG_PINNED_BASE | FLAG_USER_PINNED)) != 0
    }
    _, statuses, flash_report = read_verified_pages_batch(
        session_dir,
        pages,
        high_priority_ids=hi_ids,
        operation=_flash_io.OP_VERIFY,
        read_policy=_flash_io.POLICY_FUSED,
    )
    corrupt_ids: list[int] = []
    bounds_err_ids: list[int] = []
    io_err_ids: list[int] = []
    for st in statuses:
        code = int(st.get("code", _flash_io.CODE_NOT_COMPLETED))
        pid = int(st.get("request_id", 0))
        if code != _flash_io.CODE_SUCCESS:
            corrupt_ids.append(pid)
            if code == _flash_io.CODE_BOUNDS_ERR:
                bounds_err_ids.append(pid)
            elif code == _flash_io.CODE_IO_ERR:
                io_err_ids.append(pid)
    canaries_ok = bool(health["bss_canaries_ok"]) and bool(flash_report.get("bss_canaries_ok", True))
    return {
        "ok": canaries_ok and len(corrupt_ids) == 0,
        "index_present": True,
        "index_crc_ok": True,
        "sync_epoch": sync_epoch,
        "codec_engine": codec_engine,
        "pages_checked": len(pages),
        "pages_corrupt": len(corrupt_ids),
        "corrupt_page_ids": corrupt_ids[:20],
        "bounds_error_page_ids": bounds_err_ids[:20],
        "io_error_page_ids": io_err_ids[:20],
        "health": health,
        "flash_io": flash_report,
    }


def read_virtual_page(session_dir: Path, page_id: int) -> dict[str, Any] | None:
    """Direct O(1) L3 NVMe/SSD page-in by 1-based page_id with full FNV-64a CRC check."""
    pages, _, _ = load_virtual_pages(session_dir)
    if page_id < 1 or page_id > len(pages):
        return None
    page = pages[page_id - 1]
    msg = read_verified_page_payload(
        session_dir,
        payload_offset_u64=int(page["payload_offset_u64"]),
        payload_bytes_u32=int(page["payload_bytes_u32"]),
        expected_crc64=int(page["payload_crc64"]),
    )
    if msg is None:
        return None
    return {"page": page, "message": msg}


def read_virtual_pages_batch(
    session_dir: Path,
    page_ids: list[int],
    *,
    high_priority_ids: set[int] | None = None,
    read_policy: int = _flash_io.POLICY_FUSED,
) -> tuple[dict[int, dict[str, Any]], list[dict[str, Any]], dict[str, Any]]:
    """Wave-batched L3 page-in for multiple 1-based page_ids with per-request fault isolation."""
    pages, _, _ = load_virtual_pages(session_dir)
    selected: list[dict[str, Any]] = []
    for raw_pid in page_ids:
        pid = int(raw_pid)
        if 1 <= pid <= len(pages):
            selected.append(pages[pid - 1])
    return read_verified_pages_batch(
        session_dir,
        selected,
        high_priority_ids=high_priority_ids,
        operation=_flash_io.OP_READ,
        read_policy=read_policy,
    )
