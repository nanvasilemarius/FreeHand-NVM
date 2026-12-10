"""
File:        src/freehand/runtime/vctx_presets.py
Created:     2026-12-10
Modified:    2026-12-10
License:     MIT (FreeHand contributors)

Summary:
  Hardware- and model-adaptive Spider Chain Bridge calibration presets (Strict, Balanced, Deep)
  and dynamic L1 physical window budget scaling for FreeHand's 3-Layer Virtual Context MMU.

Why:
  Adapts reliability cutoffs, hop depth, inverse temperature, and Claude-Code-inspired tool-output
  micro-offloading thresholds across ANY hardware tier — from 4-8 GB VRAM local GPUs (8K-35K L1
  window) to 32 GB GPUs, multi-GPU rigs, NVIDIA DGX Spark (128 GB unified memory), and Frontier
  Cloud APIs (200K-1M+ L1 windows) — without ever hardcoding a single hardware size.

Role:        runtime-vctx-adaptive-presets
Invariants:  standard library only | Python 3.9+ syntax | Q15 integer constants | deterministic
Connects:    session.resolve_context_window() -> this -> vctx_spider.py, control.py, workbench.py
Depends:
  - re, typing: standard library pattern matching and type annotations.
Expected:    Returns calibrated Q15 Spider parameters and hardware-adaptive L1 budgets.
Importance:  High — prevents weak-branch hallucination on compact models while scaling to 1M+ L1.
VerifiedBy:  tests/test_vctx_spider_mmu.py
"""
from __future__ import annotations

import re
from typing import Any

# Canonical Q15 scale matching desktop/native/core/freehand_checked_math.h.
Q15_ONE = 32768
VALID_SPIDER_PRESETS = ("auto", "strict", "balanced", "deep")

# Pattern identifying compact local parameter tiers (<= 8B) that benefit from stricter cutoffs.
_COMPACT_MODEL_RE = re.compile(
    r"(?:^|[-_/:.\s])(?:0\.5|1|1\.5|2|3|4|6|7|8)b(?:$|[-_/:.\s])|nanbeige|tinyllama|phi-?3-mini|gemma-?2b",
    re.IGNORECASE,
)

# Calibrated Q15 Spider preset profiles.
SPIDER_PRESET_PROFILES: dict[str, dict[str, Any]] = {
    "strict": {
        "preset": "strict",
        "max_hops": 2,
        "min_reliability_q15": 14746,      # 0.45 hard hallucination cutoff
        "hop_decay_q15": 27853,            # 0.85 decay per hop
        "temperature_q15": 9830,           # 0.30 sharp inverse-temperature filter
        "symbol_weight_q15": 22938,        # 0.70 code-symbol priority
        "l1_utilization_ratio": 0.72,      # Leave generous headroom for generation + KV stability
        "micro_offload_tokens": 1800,      # Offload oversized tool outputs earlier on compact models
        "keep_recent_turns": 6,
    },
    "balanced": {
        "preset": "balanced",
        "max_hops": 3,
        "min_reliability_q15": 9830,       # 0.30 balanced reliability floor
        "hop_decay_q15": 28836,            # 0.88 decay per hop
        "temperature_q15": 16384,          # 0.50 balanced edge sharpness
        "symbol_weight_q15": 21299,        # 0.65 code-symbol priority
        "l1_utilization_ratio": 0.78,      # Matches Claude Code progressive headroom discipline
        "micro_offload_tokens": 3500,      # Offload huge grep/log outputs to L3 with compact preview
        "keep_recent_turns": 10,
    },
    "deep": {
        "preset": "deep",
        "max_hops": 3,
        "min_reliability_q15": 6554,       # 0.20 exploratory multi-hop bridge
        "hop_decay_q15": 29819,            # 0.91 gentler hop decay
        "temperature_q15": 22938,          # 0.70 broader semantic recall
        "symbol_weight_q15": 19661,        # 0.60 code-symbol priority
        "l1_utilization_ratio": 0.84,      # Deeper L1 fill for high-VRAM / Frontier sweeps
        "micro_offload_tokens": 6000,
        "keep_recent_turns": 14,
    },
}


def normalize_spider_preset(preset_value: str | None) -> str:
    """Normalize user/config spider_preset value into one of auto|strict|balanced|deep."""
    cleaned = str(preset_value or "auto").strip().lower()
    if cleaned in VALID_SPIDER_PRESETS:
        return cleaned
    return "auto"


def is_compact_model_name(model_name: str, physical_window_tokens: int = 0) -> bool:
    """Return True when the active model is a compact <=8B model or constrained <=36K L1 tier."""
    normalized = str(model_name or "").strip()
    if normalized and _COMPACT_MODEL_RE.search(normalized):
        return True
    if 0 < int(physical_window_tokens) <= 36000:
        return True
    return False


def classify_hardware_window_tier(physical_window_tokens: int) -> str:
    """Classify the detected L1 physical context window into a human-readable hardware tier."""
    window = max(0, int(physical_window_tokens))
    if window <= 0:
        return "adaptive"
    if window <= 40000:
        return "compact-vram"
    if window <= 160000:
        return "workstation-gpu"
    if window <= 512000:
        return "multi-gpu-or-frontier"
    return "ultra-1m-frontier"


def resolve_spider_preset(
    model_name: str = "",
    *,
    preset_override: str | None = "auto",
    physical_window_tokens: int = 0,
    explicit_l1_budget: int = 0,
) -> dict[str, Any]:
    """Resolve model- and hardware-adaptive Spider Bridge settings for ANY GPU or Cloud tier."""
    requested = normalize_spider_preset(preset_override)
    if requested == "auto":
        effective_name = "strict" if is_compact_model_name(model_name, physical_window_tokens) else "balanced"
    else:
        effective_name = requested

    profile = dict(SPIDER_PRESET_PROFILES[effective_name])
    window = max(4096, int(physical_window_tokens)) if int(physical_window_tokens) > 0 else 128000
    ratio = float(profile["l1_utilization_ratio"])
    # Dynamically scale L1 budget to whatever physical GPU / multi-GPU / Spark / Cloud window is active.
    adaptive_budget = int(window * ratio)
    if int(explicit_l1_budget) > 0:
        l1_budget_tokens = max(2048, min(int(explicit_l1_budget), window))
    else:
        l1_budget_tokens = max(2048, adaptive_budget)

    # Scale tail hot turns gently with larger workstation/multi-GPU/Cloud windows.
    base_recent = int(profile["keep_recent_turns"])
    if window >= 256000:
        keep_recent = base_recent + 8
    elif window >= 120000:
        keep_recent = base_recent + 4
    else:
        keep_recent = base_recent

    profile.update({
        "requested_preset": requested,
        "effective_preset": effective_name,
        "hardware_tier": classify_hardware_window_tier(window),
        "physical_window_tokens": window,
        "l1_budget_tokens": l1_budget_tokens,
        "keep_recent_turns": keep_recent,
        "min_reliability_pct": round((int(profile["min_reliability_q15"]) * 100.0) / Q15_ONE, 1),
    })
    return profile
