"""
File:        src/freehand/runtime/cache_stack.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  Pure Python 3.9+ standard-library flat-stack key-value prefix index, prompt-cache
  economics calculator, terminal escape-sequence cleaner, and loopback-only local
  llama.cpp disk key-value cache slot client.

Why:
  Provider prompt caches match strictly from byte zero. Unordered mutations, non-canonical
  JSON key order, and verbose ANSI terminal escape sequences silently invalidate cached
  prefixes or bloat input token spend. This module enforces strict bottom-to-top prefix
  hash chaining, predicts whether a cache is HOT or COLD, computes exact pruning
  break-even turns, strips invisible terminal noise before model billing, and optionally
  saves/restores disk-backed key-value cache slots on local llama.cpp servers.

Role:        runtime-cache-economics
Invariants:  standard library only | Python 3.9+ syntax | bounded buffers | loopback-only disk slots
Connects:    runtime/agent.py & control.py -> this -> desktop/native/core/freehand_cache_stack.c parity
Depends:
  - hashlib: deterministic SHA-256 frame and cumulative prefix hashing.
  - json: canonical key-sorted serialization for byte-stable prefix comparison.
  - math: ceiling division for exact pruning break-even turn counts.
  - re: bounded ANSI escape-sequence stripping and filename sanitization.
  - time: elapsed interval calculation for provider cache expiration detection.
  - urllib.parse & urllib.request: loopback-restricted HTTP requests to local llama.cpp slot endpoints.
Expected:    Deterministic prefix matching, accurate HOT/COLD state and break-even counts, lossless
             semantic terminal output cleaning, and safe no-op degradation when local slots are absent.
Importance:  High — directly controls input/cached/write token cost efficiency across all sessions.
VerifiedBy:  tests/test_cache_stack_and_token_opt.py & desktop/native/tests/test_freehand_native_core.c
"""
from __future__ import annotations

import hashlib
import json
import math
import os
import re
import struct
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path
from typing import Any

try:
    from . import native_core as _native_core
except ImportError:
    import native_core as _native_core  # type: ignore[no-redef]

# Regular expression matching ANSI Control Sequence Introducer (colors, cursor movement) codes.
_ANSI_CSI_PATTERN = re.compile(r"\x1b\[[0-9;?]*[ -/]*[@-~]")
# Regular expression matching ANSI Operating System Command (window title, hyperlinks) codes.
_ANSI_OSC_PATTERN = re.compile(r"\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)")
# Regular expression matching two-byte ANSI escape codes.
_ANSI_TWO_BYTE_PATTERN = re.compile(r"\x1b[@-Z\\-_]")
# Regular expression collapsing four or more consecutive newlines down to three.
_EXCESS_BLANK_LINES_PATTERN = re.compile(r"\n{4,}")

# Allowed loopback hostnames for local llama.cpp disk key-value slot persistence.
LOOPBACK_HOSTS = frozenset({"localhost", "127.0.0.1", "::1"})
# Default ephemeral provider prompt-cache time-to-live in seconds (5 minutes).
DEFAULT_TTL_SECONDS = 300
# Extended ephemeral provider prompt-cache time-to-live in seconds (1 hour).
EXTENDED_TTL_SECONDS = 3600
# Maximum break-even turn cap returned when pruning yields zero per-turn cache savings.
MAXIMUM_BREAKEVEN_TURNS = 999999
# Maximum HTTP response size accepted from a local llama.cpp slot endpoint (64 KiB).
MAXIMUM_SLOT_RESPONSE_BYTES = 65536


def canonical_json(value: Any) -> str:
    """Serialize *value* into deterministic key-sorted compact JSON to prevent prefix drift."""
    return json.dumps(value, sort_keys=True, separators=(",", ":"), ensure_ascii=False)


def ttl_seconds_for(cache_ttl_setting: Any) -> int:
    """Return provider cache lifetime in seconds for the configured cache_ttl string."""
    # Normalized lowercase TTL option string.
    normalized_ttl = str(cache_ttl_setting or "").strip().lower()
    return EXTENDED_TTL_SECONDS if normalized_ttl == "1h" else DEFAULT_TTL_SECONDS


def is_loopback_endpoint(endpoint_url: str) -> bool:
    """Return True only when *endpoint_url* targets HTTP(S) on a local loopback host."""
    # Parsed URL components of the candidate endpoint.
    parsed_url = urllib.parse.urlparse(str(endpoint_url or "").strip())
    # Normalized lowercase hostname.
    hostname = (parsed_url.hostname or "").lower()
    return parsed_url.scheme in ("http", "https") and hostname in LOOPBACK_HOSTS


def clean_terminal_output(raw_text: str) -> tuple[str, int]:
    """Strip ANSI escape codes and collapse carriage-return progress redraws.

    Routes through the compiled C99 finite-state-machine cleaner when freehand_core is loaded,
    falling back transparently to pure Python inside benchmark containers.
    """
    if not raw_text:
        return raw_text, 0
    native_result = _native_core.clean_terminal_output_native(raw_text)
    if native_result is not None:
        return native_result
    return _clean_terminal_output_python(raw_text)


def _clean_terminal_output_python(raw_text: str) -> tuple[str, int]:
    """Pure-Python fallback for ANSI escape stripping and carriage-return collapsing."""
    if not raw_text:
        return raw_text, 0
    # Character length before cleaning, used for telemetry accounting.
    original_length = len(raw_text)
    # Text after removing OSC, CSI, and two-byte ANSI escape codes.
    cleaned_text = _ANSI_OSC_PATTERN.sub("", raw_text)
    cleaned_text = _ANSI_CSI_PATTERN.sub("", cleaned_text)
    cleaned_text = _ANSI_TWO_BYTE_PATTERN.sub("", cleaned_text)
    if "\r" in cleaned_text:
        # Accumulated output lines after collapsing carriage-return progress-bar redraws.
        collapsed_lines: list[str] = []
        for raw_line in cleaned_text.split("\n"):
            if "\r" in raw_line:
                # Non-empty segments separated by carriage returns on a single terminal line.
                line_segments = [segment for segment in raw_line.split("\r") if segment]
                collapsed_lines.append(line_segments[-1] if line_segments else "")
            else:
                collapsed_lines.append(raw_line)
        cleaned_text = "\n".join(collapsed_lines)
    cleaned_text = _EXCESS_BLANK_LINES_PATTERN.sub("\n\n\n", cleaned_text)
    # Total invisible control/redraw characters removed from the model-facing output.
    characters_removed = max(0, original_length - len(cleaned_text))
    return cleaned_text, characters_removed


class FlatCacheStack:
    """Ordered flat array of content-hashed frames with cumulative SHA-256 prefix chain H[0..N-1]."""

    def __init__(self, frames: list[dict[str, Any]] | None = None) -> None:
        # Ordered list of frame dictionaries from index 0 (pinned base) to top (volatile tail).
        self.frames: list[dict[str, Any]] = frames or []

    @classmethod
    def build(
        cls,
        system_prompt: str,
        tool_specifications: list[dict[str, Any]],
        transcript_items: list[dict[str, Any]],
    ) -> "FlatCacheStack":
        """Build a prefix-chained flat stack over static prompt/tools and ordered transcript items."""
        # Constructed frame list.
        frames: list[dict[str, Any]] = []
        # Previous cumulative SHA-256 digest in hex form.
        previous_prefix_hash = "0" * 64

        def append_frame(frame_kind: str, stability_tier: str, payload: Any, is_masked: bool = False) -> None:
            nonlocal previous_prefix_hash
            # Canonical UTF-8 bytes of the frame payload.
            encoded_bytes = canonical_json(payload).encode("utf-8")
            # Content digest of this single frame.
            frame_hash = hashlib.sha256(encoded_bytes).hexdigest()
            # Cumulative prefix digest chaining previous_prefix_hash, slot index, and frame_hash.
            prefix_hash = hashlib.sha256(
                f"{previous_prefix_hash}:{len(frames)}:{frame_hash}".encode("utf-8")
            ).hexdigest()
            previous_prefix_hash = prefix_hash
            frames.append({
                "index": len(frames),
                "kind": frame_kind,
                "tier": stability_tier,
                "frame_hash": frame_hash,
                "prefix_hash": prefix_hash,
                "tokens": max(1, round(len(encoded_bytes) / 4)),
                "masked": is_masked,
            })

        append_frame("system_and_tools", "pinned", {"prompt": system_prompt, "tools": tool_specifications})
        # Total number of transcript items for separating frozen history from volatile tail.
        total_items = len(transcript_items)
        # First index considered part of the volatile recent tail.
        volatile_start_index = max(0, total_items - 4)
        for item_index, transcript_item in enumerate(transcript_items):
            # Stability tier assigned to this transcript frame.
            item_tier = "volatile" if item_index >= volatile_start_index else "history"
            # Canonical JSON text inspected for user observation masking marker.
            serialized_item = canonical_json(transcript_item)
            # True when the user previously masked this observation.
            item_is_masked = "[observation masked by user" in serialized_item
            append_frame("item", item_tier, transcript_item, is_masked=item_is_masked)
        return cls(frames)

    @property
    def prefix_hashes(self) -> list[str]:
        """Return the ordered list of cumulative prefix hashes H[0..N-1]."""
        return [frame["prefix_hash"] for frame in self.frames]

    @property
    def top_hash(self) -> str:
        """Return the cumulative prefix hash at the top of the stack, or empty string if empty."""
        return self.frames[-1]["prefix_hash"] if self.frames else ""

    @property
    def total_tokens(self) -> int:
        """Return the estimated cumulative token count across all stack frames."""
        return sum(int(frame["tokens"]) for frame in self.frames)

    def longest_prefix_match(self, previous_prefix_hashes: list[str]) -> tuple[int, int]:
        """Return (matched_frame_count, matched_tokens) strictly from stack index 0."""
        if not previous_prefix_hashes or not self.frames:
            return 0, 0
        native_result = _native_core.longest_prefix_match_native(
            previous_prefix_hashes,
            [str(frame["prefix_hash"]) for frame in self.frames],
            [int(frame["tokens"]) for frame in self.frames],
        )
        if native_result is not None:
            return native_result
        # Count of identically matching prefix frames starting at index 0.
        matched_frame_count = 0
        # Estimated token count covered by matched prefix frames.
        matched_token_count = 0
        # Upper bound on frame indices present in both stacks.
        compare_limit = min(len(previous_prefix_hashes), len(self.frames))
        for frame_index in range(compare_limit):
            if previous_prefix_hashes[frame_index] != self.frames[frame_index]["prefix_hash"]:
                break
            matched_frame_count += 1
            matched_token_count += int(self.frames[frame_index]["tokens"])
        return matched_frame_count, matched_token_count


def compute_cache_economics(
    *,
    input_tokens: int,
    cached_tokens: int,
    remaining_after_prune_tokens: int,
    pruned_tokens: int,
    input_rate_per_tok: float,
    cached_rate_per_tok: float,
    write_rate_per_tok: float,
    last_cache_ts: float | None,
    ttl_s: int,
    matched_prefix_frames: int,
    now_ts: float | None = None,
    cache_write_tokens: int = 0,
) -> dict[str, Any]:
    """Compute HOT/COLD prefix status, cache hit percentage, savings, and pruning break-even turns."""
    # Current Unix wall-clock timestamp in seconds.
    current_timestamp = time.time() if now_ts is None else now_ts
    # Seconds elapsed since the previous cached model request.
    elapsed_seconds = max(0.0, current_timestamp - float(last_cache_ts)) if last_cache_ts else float(ttl_s + 1)
    native_result = _native_core.compute_cache_economics_native(
        input_tokens=input_tokens,
        cached_tokens=cached_tokens,
        cache_write_tokens=cache_write_tokens,
        remaining_after_prune_tokens=remaining_after_prune_tokens,
        pruned_tokens=pruned_tokens,
        input_rate_per_tok=input_rate_per_tok,
        cached_rate_per_tok=cached_rate_per_tok,
        write_rate_per_tok=write_rate_per_tok,
        elapsed_seconds=int(elapsed_seconds),
        ttl_seconds=ttl_s,
        matched_prefix_frames=matched_prefix_frames,
    )
    if native_result is not None:
        return native_result
    # True when the provider prefix cache is expected to still be resident in GPU memory.
    is_cache_hot = bool(matched_prefix_frames > 0 and ttl_s > 0 and elapsed_seconds < ttl_s)
    # Remaining seconds before provider cache eviction.
    ttl_remaining_seconds = max(0, int(ttl_s - elapsed_seconds)) if is_cache_hot else 0
    # Percentage of total input tokens served from cache (0.0..100.0).
    cache_hit_percentage = (
        round(min(100.0, (cached_tokens * 100.0) / float(input_tokens)), 1) if input_tokens > 0 else 0.0
    )
    # Estimated USD saved relative to paying full uncached input token rates.
    cache_saved_dollars = max(0.0, cached_tokens * max(0.0, input_rate_per_tok - cached_rate_per_tok))
    if not is_cache_hot:
        return {
            "cache_state": "cold",
            "ttl_remaining_s": 0,
            "cache_hit_pct": cache_hit_percentage,
            "cache_saved_usd": round(cache_saved_dollars, 6),
            "prune_bust_cost_usd": 0.0,
            "prune_breakeven_turns": 0,
            "recommendation": "safe_cold_resume" if pruned_tokens > 0 else "idle",
        }
    # Estimated cache-write cost incurred if a mid-prefix edit invalidates a HOT cache.
    cache_bust_cost_dollars = max(0.0, remaining_after_prune_tokens * write_rate_per_tok)
    # Per-turn cached-read savings from removing pruned_tokens from future turns.
    per_turn_savings_dollars = max(0.0, pruned_tokens * cached_rate_per_tok)
    if per_turn_savings_dollars <= 0.0:
        breakeven_turns = MAXIMUM_BREAKEVEN_TURNS
        recommendation = "wait_cache_hot"
    else:
        breakeven_turns = int(math.ceil(cache_bust_cost_dollars / per_turn_savings_dollars))
        recommendation = f"profitable_in_{breakeven_turns}_turns" if breakeven_turns <= 4 else "wait_cache_hot"
    return {
        "cache_state": "hot",
        "ttl_remaining_s": ttl_remaining_seconds,
        "cache_hit_pct": cache_hit_percentage,
        "cache_saved_usd": round(cache_saved_dollars, 6),
        "prune_bust_cost_usd": round(cache_bust_cost_dollars, 6),
        "prune_breakeven_turns": breakeven_turns,
        "recommendation": recommendation,
    }


class LlamaCppKvSlotStore:
    """Loopback-only disk key-value cache slot save/restore client for local llama.cpp servers."""

    def __init__(self, api_base: str, timeout_seconds: float = 5.0) -> None:
        # Configured OpenAI-compatible API base URL.
        self.api_base = str(api_base or "").strip()
        # Bounded socket timeout for local slot operations.
        self.timeout_seconds = float(timeout_seconds)
        # True only when api_base resolves to a local loopback host.
        self.is_loopback = is_loopback_endpoint(self.api_base)
        # Parsed components for deriving the llama.cpp server root URL.
        parsed_url = urllib.parse.urlparse(self.api_base)
        # Path stripped of trailing /v1 OpenAI prefix so /slots/0 hits llama.cpp directly.
        base_path = parsed_url.path.rstrip("/")
        if base_path.endswith("/v1"):
            base_path = base_path[:-3]
        # Root server URL for slot save/restore requests.
        self.root_url = f"{parsed_url.scheme}://{parsed_url.netloc}{base_path}".rstrip("/") if self.is_loopback else ""

    @staticmethod
    def slot_filename(session_identifier: str, prefix_hash: str) -> str:
        """Build a safe, single-segment disk filename keyed by session ID and prefix hash."""
        # Sanitized session identifier fragment (alphanumeric, underscore, dash).
        safe_session = re.sub(r"[^A-Za-z0-9_-]", "", str(session_identifier or "session"))[:24] or "session"
        # Sanitized lowercase hex prefix hash fragment.
        safe_prefix = re.sub(r"[^a-f0-9]", "", str(prefix_hash or "").lower())[:16] or "0000000000000000"
        return f"fh_kv_{safe_session}_{safe_prefix}.bin"

    def _run_slot_action(self, action_name: str, filename: str, slot_index: int = 0) -> dict[str, Any] | None:
        """Send a bounded POST /slots/<slot_index>?action=<save|restore> call to loopback llama.cpp."""
        if not self.is_loopback or action_name not in ("save", "restore"):
            return None
        # Target llama.cpp slot endpoint URL.
        endpoint_url = f"{self.root_url}/slots/{int(slot_index)}?action={action_name}"
        # JSON payload naming the disk snapshot file inside llama.cpp's --slot-save-path directory.
        request_body = json.dumps({"filename": filename}).encode("utf-8")
        # HTTP POST request object.
        request = urllib.request.Request(
            endpoint_url,
            data=request_body,
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        try:
            with urllib.request.urlopen(request, timeout=self.timeout_seconds) as response:
                # Bounded UTF-8 decoded server reply.
                response_text = response.read(MAXIMUM_SLOT_RESPONSE_BYTES).decode("utf-8", "replace")
                return json.loads(response_text) if response_text.strip() else {"ok": True}
        except (urllib.error.URLError, TimeoutError, OSError, ValueError):
            return None

    def save_slot(self, session_identifier: str, prefix_hash: str, slot_index: int = 0) -> dict[str, Any] | None:
        """Persist the active GPU key-value cache slot to disk keyed by *prefix_hash*."""
        return self._run_slot_action("save", self.slot_filename(session_identifier, prefix_hash), slot_index=slot_index)

    def restore_slot(self, session_identifier: str, prefix_hash: str, slot_index: int = 0) -> dict[str, Any] | None:
        """Reload a previously saved disk key-value cache slot onto GPU for *prefix_hash*."""
        return self._run_slot_action(
            "restore",
            self.slot_filename(session_identifier, prefix_hash),
            slot_index=slot_index,
        )


# FNV-1a 64-bit hash parameters matching desktop/native/core/freehand_offline_stack.c bit-for-bit.
_FNV64_OFFSET = 14695981039346656037
_FNV64_PRIME = 1099511628211
_FNV64_MASK = 0xFFFFFFFFFFFFFFFF
_FHCS_MAGIC = 0x53434846
_FHCS_VERSION = 1
_FHCS_HEADER_STRUCT = struct.Struct("<IIIIQ")
_FHCS_ENTRY_STRUCT = struct.Struct("<IIIIQQQ")
_TIER_NAME_TO_ID = {"pinned": 0, "history": 1, "volatile": 2}


def _fnv64_bytes_python(data: bytes) -> int:
    """Compute FNV-1a 64-bit checksum over raw bytes (pure-Python parity with C99)."""
    hash_value = _FNV64_OFFSET
    for byte_value in data:
        hash_value ^= byte_value
        hash_value = (hash_value * _FNV64_PRIME) & _FNV64_MASK
    return hash_value


def _compute_keyword_bloom_python(text: str) -> int:
    """Pure-Python 64-bit keyword Bloom filter matching C99 freehand_compute_keyword_bloom_u64."""
    if not text:
        return 0
    raw_bytes = text.encode("utf-8", "replace")
    bloom_bits = 0
    word_hash = _FNV64_OFFSET
    word_length = 0
    for offset in range(len(raw_bytes) + 1):
        byte_value = raw_bytes[offset] if offset < len(raw_bytes) else 32
        if 65 <= byte_value <= 90:
            byte_value += 32
        is_word = (97 <= byte_value <= 122) or (48 <= byte_value <= 57) or (byte_value == 95)
        if is_word:
            word_hash ^= byte_value
            word_hash = (word_hash * _FNV64_PRIME) & _FNV64_MASK
            word_length += 1
        else:
            if word_length >= 3:
                bit_one = word_hash & 63
                bit_two = (word_hash >> 17) & 63
                bloom_bits |= (1 << bit_one) | (1 << bit_two)
            word_hash = _FNV64_OFFSET
            word_length = 0
    return bloom_bits


def compute_keyword_bloom(text: str) -> int:
    """Compute a 64-bit keyword Bloom signature via C99 native core (or pure-Python fallback)."""
    if not text:
        return 0
    native_bits = _native_core.compute_keyword_bloom_native(text)
    if native_bits is not None:
        return native_bits
    return _compute_keyword_bloom_python(text)


def _serialize_offline_stack_python(entries: list[dict[str, Any]]) -> bytes:
    """Pure-Python FHCS v1 binary serializer matching C99 bit-for-bit."""
    bounded = entries[: _native_core.MAXIMUM_OFFLINE_FRAMES]
    payload_chunks: list[bytes] = []
    for index, entry in enumerate(bounded):
        normalized_hex = (str(entry.get("prefix_hash") or "") + ("0" * 32))[:32]
        prefix_lo = int(normalized_hex[:16], 16)
        prefix_hi = int(normalized_hex[16:32], 16)
        payload_chunks.append(
            _FHCS_ENTRY_STRUCT.pack(
                max(0, int(entry.get("frame_index", index))),
                max(0, int(entry.get("token_count", 0))),
                max(0, int(entry.get("tier", 1))),
                1 if entry.get("is_masked") else 0,
                prefix_lo,
                prefix_hi,
                int(entry.get("keyword_bloom_u64", 0)) & _FNV64_MASK,
            )
        )
    payload_bytes = b"".join(payload_chunks)
    checksum = _fnv64_bytes_python(payload_bytes)
    header_bytes = _FHCS_HEADER_STRUCT.pack(_FHCS_MAGIC, _FHCS_VERSION, len(bounded), 0, checksum)
    return header_bytes + payload_bytes


def _deserialize_offline_stack_python(raw_bytes: bytes) -> list[dict[str, Any]] | None:
    """Pure-Python FHCS v1 binary deserializer with FNV-64 integrity verification."""
    if not raw_bytes or len(raw_bytes) < _FHCS_HEADER_STRUCT.size:
        return None
    magic, version, frame_count, _reserved, stored_checksum = _FHCS_HEADER_STRUCT.unpack_from(raw_bytes, 0)
    if magic != _FHCS_MAGIC or version != _FHCS_VERSION or frame_count > _native_core.MAXIMUM_OFFLINE_FRAMES:
        return None
    expected_bytes = _FHCS_HEADER_STRUCT.size + (frame_count * _FHCS_ENTRY_STRUCT.size)
    if len(raw_bytes) != expected_bytes:
        return None
    payload = raw_bytes[_FHCS_HEADER_STRUCT.size :]
    if _fnv64_bytes_python(payload) != stored_checksum:
        return None
    entries: list[dict[str, Any]] = []
    for index in range(frame_count):
        offset = index * _FHCS_ENTRY_STRUCT.size
        frame_index, token_count, tier, is_masked, prefix_lo, prefix_hi, bloom_u64 = _FHCS_ENTRY_STRUCT.unpack_from(
            payload, offset
        )
        entries.append({
            "frame_index": frame_index,
            "token_count": token_count,
            "tier": tier,
            "is_masked": bool(is_masked),
            "prefix_hash": f"{prefix_lo:016x}{prefix_hi:016x}",
            "keyword_bloom_u64": bloom_u64,
        })
    return entries


def serialize_offline_stack(entries: list[dict[str, Any]]) -> bytes:
    """Serialize offline stack metadata to checksummed FHCS v1 bytes via C99 or Python fallback."""
    native_bytes = _native_core.serialize_offline_stack_native(entries)
    if native_bytes is not None:
        return native_bytes
    return _serialize_offline_stack_python(entries)


def deserialize_offline_stack(raw_bytes: bytes) -> list[dict[str, Any]] | None:
    """Deserialize and verify checksummed FHCS v1 bytes via C99 or Python fallback."""
    if not raw_bytes:
        return None
    if _native_core.is_native_core_loaded():
        return _native_core.deserialize_offline_stack_native(raw_bytes)
    return _deserialize_offline_stack_python(raw_bytes)


def build_offline_stack_entries(
    stack: FlatCacheStack,
    system_prompt: str,
    transcript_items: list[dict[str, Any]],
) -> list[dict[str, Any]]:
    """Build FHCS offline stack entries with 64-bit keyword Bloom signatures for each frame."""
    entries: list[dict[str, Any]] = []
    for frame in stack.frames[: _native_core.MAXIMUM_OFFLINE_FRAMES]:
        frame_index = int(frame["index"])
        if frame_index == 0:
            raw_text = str(system_prompt or "")
        else:
            item_position = frame_index - 1
            raw_text = (
                canonical_json(transcript_items[item_position])
                if 0 <= item_position < len(transcript_items)
                else ""
            )
        entries.append({
            "frame_index": frame_index,
            "token_count": int(frame["tokens"]),
            "tier": _TIER_NAME_TO_ID.get(str(frame.get("tier") or "history"), 1),
            "is_masked": bool(frame.get("masked")),
            "prefix_hash": str(frame.get("prefix_hash") or ""),
            "keyword_bloom_u64": compute_keyword_bloom(raw_text),
        })
    return entries


def save_offline_stack(target_path: Path, entries: list[dict[str, Any]]) -> int:
    """Atomically write checksummed FHCS v1 flat-stack index to SSD/HDD; return bytes written."""
    encoded = serialize_offline_stack(entries)
    target_path.parent.mkdir(parents=True, exist_ok=True)
    temp_path = target_path.with_suffix(".bin.tmp")
    temp_path.write_bytes(encoded)
    os.replace(temp_path, target_path)
    return len(encoded)


def load_offline_stack(source_path: Path) -> list[dict[str, Any]] | None:
    """Read and checksum-verify an offline FHCS v1 flat-stack index from SSD/HDD."""
    if not source_path.is_file():
        return None
    try:
        return deserialize_offline_stack(source_path.read_bytes())
    except OSError:
        return None


def _smart_select_stack_python(
    entries: list[dict[str, Any]],
    *,
    query_bloom_u64: int,
    token_budget: int,
    keep_recent_frames: int,
    is_cache_hot: bool,
) -> tuple[list[bool], dict[str, int]]:
    """Pure-Python Smart Stack Selector matching C99 freehand_smart_select_stack_frames."""
    count = min(len(entries), _native_core.MAXIMUM_OFFLINE_FRAMES)
    if count == 0:
        return [], {"selected_count": 0, "offloaded_count": 0, "selected_tokens": 0, "offloaded_tokens": 0}
    recent_start = max(0, count - max(0, int(keep_recent_frames)))
    keep_mask = [False] * count
    used_tokens = 0
    for index in range(count):
        must_keep = bool(is_cache_hot or int(entries[index].get("tier", 1)) == 0 or index >= recent_start)
        keep_mask[index] = must_keep
        if must_keep:
            used_tokens += max(0, int(entries[index].get("token_count", 0)))
    if (not is_cache_hot) and token_budget > used_tokens:
        for _pass in range(count):
            best_index = count
            best_score = 0
            for cursor in range(count):
                if keep_mask[cursor]:
                    continue
                tokens = max(0, int(entries[cursor].get("token_count", 0)))
                if tokens > (token_budget - used_tokens):
                    continue
                overlap_bits = bin(int(entries[cursor].get("keyword_bloom_u64", 0)) & query_bloom_u64).count("1")
                score = (overlap_bits * 16) + (cursor + 1) + (0 if entries[cursor].get("is_masked") else 4)
                if score > best_score:
                    best_score = score
                    best_index = cursor
            if best_index >= count:
                break
            keep_mask[best_index] = True
            used_tokens += max(0, int(entries[best_index].get("token_count", 0)))
    selected_count = sum(1 for kept in keep_mask if kept)
    selected_tokens = sum(max(0, int(entries[i].get("token_count", 0))) for i, kept in enumerate(keep_mask) if kept)
    total_tokens = sum(max(0, int(entries[i].get("token_count", 0))) for i in range(count))
    return keep_mask, {
        "selected_count": selected_count,
        "offloaded_count": count - selected_count,
        "selected_tokens": selected_tokens,
        "offloaded_tokens": max(0, total_tokens - selected_tokens),
    }


def smart_select_stack(
    entries: list[dict[str, Any]],
    *,
    query_text: str,
    token_budget: int,
    keep_recent_frames: int = 6,
    is_cache_hot: bool = False,
) -> tuple[list[bool], dict[str, int]]:
    """Select active context frames in strict ascending order via C99 or Python fallback."""
    query_bloom_u64 = compute_keyword_bloom(query_text)
    native_result = _native_core.smart_select_stack_native(
        entries,
        query_bloom_u64=query_bloom_u64,
        token_budget=token_budget,
        keep_recent_frames=keep_recent_frames,
        is_cache_hot=is_cache_hot,
    )
    if native_result is not None:
        return native_result
    return _smart_select_stack_python(
        entries,
        query_bloom_u64=query_bloom_u64,
        token_budget=token_budget,
        keep_recent_frames=keep_recent_frames,
        is_cache_hot=is_cache_hot,
    )
