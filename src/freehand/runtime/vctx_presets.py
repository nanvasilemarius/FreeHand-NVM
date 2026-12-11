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
    effective_context_pct: int = 100,
) -> dict[str, Any]:
    """Resolve model- and hardware-adaptive Spider Bridge settings for ANY GPU or Cloud tier."""
    requested = normalize_spider_preset(preset_override)
    if requested == "auto":
        effective_name = "strict" if is_compact_model_name(model_name, physical_window_tokens) else "balanced"
    else:
        effective_name = requested

    profile = dict(SPIDER_PRESET_PROFILES[effective_name])
    window = max(4096, int(physical_window_tokens)) if int(physical_window_tokens) > 0 else 128000
    cap_pct = int(effective_context_pct) if 25 <= int(effective_context_pct) <= 100 else 100
    eff_window = max(min(window, 2048), (window * cap_pct) // 100) if cap_pct < 100 else window
    ratio = float(profile["l1_utilization_ratio"])
    # Dynamically scale L1 budget to whatever physical GPU / multi-GPU / Spark / Cloud window is active.
    adaptive_budget = int(eff_window * ratio)
    if int(explicit_l1_budget) > 0:
        l1_budget_tokens = max(512, min(int(explicit_l1_budget), window))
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
        "symbol_weight_pct": round((int(profile["symbol_weight_q15"]) * 100.0) / Q15_ONE, 1),
    })
    return profile


# Six canonical per-model override templates spanning every hardware and parameter pool:
# from 0.5B-1B edge models on 2-4 GB VRAM up to multi-GPU / NVIDIA DGX Spark and 1M-2M Frontier LLMs.
MODEL_SIZE_TEMPLATES: list[dict[str, Any]] = [
    {
        "id": "ultra_1b",
        "label": "Ultra-Small 0.5B–1.5B (2–4 GB VRAM / CPU)",
        "example_key": "openai-chat/qwen2.5-1.5b-instruct",
        "override": {
            "threshold_tokens": 4096,
            "reserve_tokens": 1024,
            "keep_recent_tokens": 2048,
            "l1_budget_tokens": 4096,
            "spider_preset": "strict",
            "min_reliability_pct": 60,
            "max_hops": 1,
            "symbol_weight_pct": 80,
            "micro_offload_tokens": 800,
            "prompt_mode": "direct_chat",
            "effective_context_pct": 40,
        },
    },
    {
        "id": "compact_3b_8b",
        "label": "Compact Local 3B–8B (6–8 GB VRAM · e.g. Nanbeige 3B / Llama 8B)",
        "example_key": "openai-chat/Nanbeige/Nanbeige4.3-3B-GGUF",
        "override": {
            "threshold_tokens": 24000,
            "reserve_tokens": 4096,
            "keep_recent_tokens": 8000,
            "l1_budget_tokens": 24000,
            "spider_preset": "strict",
            "min_reliability_pct": 45,
            "max_hops": 2,
            "symbol_weight_pct": 70,
            "micro_offload_tokens": 1800,
            "prompt_mode": "compact_agent",
            "effective_context_pct": 50,
        },
    },
    {
        "id": "moe_8gb_32k",
        "label": "Local MoE 30B–35B Compact (8 GB VRAM / 16 GB RAM · 32K Sweet Spot)",
        "example_key": "openai-chat/qwen4-35b-a3b-compact",
        "override": {
            "threshold_tokens": 26000,
            "reserve_tokens": 4096,
            "keep_recent_tokens": 8192,
            "l1_budget_tokens": 32768,
            "spider_preset": "strict",
            "min_reliability_pct": 45,
            "max_hops": 2,
            "symbol_weight_pct": 70,
            "micro_offload_tokens": 1800,
            "prompt_mode": "compact_agent",
            "effective_context_pct": 50,
        },
    },
    {
        "id": "mid_14b_32b",
        "label": "Workstation 14B–32B (16–32 GB VRAM · e.g. Qwen3-32B)",
        "example_key": "openai-chat/qwen3-32b",
        "override": {
            "threshold_tokens": 96000,
            "reserve_tokens": 12000,
            "keep_recent_tokens": 24000,
            "l1_budget_tokens": 96000,
            "spider_preset": "balanced",
            "min_reliability_pct": 35,
            "max_hops": 2,
            "symbol_weight_pct": 65,
            "micro_offload_tokens": 3000,
            "prompt_mode": "agentic_full",
            "effective_context_pct": 100,
        },
    },
    {
        "id": "large_70b_128b",
        "label": "Large Local 70B–128B+ (Multi-GPU / NVIDIA DGX Spark 128 GB)",
        "example_key": "openai-chat/llama-3.3-70b-instruct",
        "override": {
            "threshold_tokens": 192000,
            "reserve_tokens": 16384,
            "keep_recent_tokens": 48000,
            "l1_budget_tokens": 192000,
            "spider_preset": "balanced",
            "min_reliability_pct": 30,
            "max_hops": 3,
            "symbol_weight_pct": 65,
            "micro_offload_tokens": 4500,
            "prompt_mode": "agentic_full",
            "effective_context_pct": 100,
        },
    },
    {
        "id": "frontier_200k",
        "label": "Top-Tier Frontier Cloud (200K–400K · Claude / GPT-6)",
        "example_key": "anthropic/claude-opus-5-5",
        "override": {
            "threshold_tokens": 240000,
            "reserve_tokens": 16384,
            "keep_recent_tokens": 60000,
            "l1_budget_tokens": 240000,
            "spider_preset": "balanced",
            "min_reliability_pct": 30,
            "max_hops": 3,
            "symbol_weight_pct": 65,
            "micro_offload_tokens": 4000,
            "prompt_mode": "agentic_full",
            "effective_context_pct": 100,
        },
    },
    {
        "id": "extreme_1m",
        "label": "Extreme Long-Context Frontier (1M–2M · Multi-Node / Ultra)",
        "example_key": "openai-responses/gpt-6.2-astra",
        "override": {
            "threshold_tokens": 780000,
            "reserve_tokens": 32768,
            "keep_recent_tokens": 120000,
            "l1_budget_tokens": 780000,
            "spider_preset": "deep",
            "min_reliability_pct": 20,
            "max_hops": 3,
            "symbol_weight_pct": 60,
            "micro_offload_tokens": 8000,
            "prompt_mode": "agentic_full",
            "effective_context_pct": 100,
        },
    },
]


def lookup_model_override(cfg: dict[str, Any]) -> dict[str, Any]:
    """Return matching compaction.model_overrides entry for cfg['provider']/cfg['model'], or {}."""
    comp = cfg.get("compaction")
    if not isinstance(comp, dict):
        return {}
    overrides = comp.get("model_overrides")
    if not isinstance(overrides, dict):
        return {}
    key = f"{cfg.get('provider', 'openai-responses')}/{cfg.get('model', '')}"
    found = overrides.get(key)
    return dict(found) if isinstance(found, dict) else {}
