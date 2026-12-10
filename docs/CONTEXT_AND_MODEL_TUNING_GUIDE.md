# FreeHand Context, 3-Layer C99 Bridge & Model Tuning Guide

This guide explains how FreeHand's **3-Layer Virtual Context (`L3 SSD → L2 C99 Spider → L1 GPU`)**, **Rolling Summary**, **Hardware-Adaptive Resource Guard**, and **Reasoning Effort** settings interact — and the exact recommended settings by model class and context window so you avoid stalls, KV-cache invalidation, or overthinking loops.

---

## 1. Quick Settings Matrix by Model Class & Context Window

| Model Class | Examples | Context Window | Prompt Mode | Reasoning Effort | Auto-offload L1 → L3 SSD | Rolling Summary (`When to summarize`) |
|---|---|---:|---|---|---|---|
| **Ultra-Small / Small Local (1B–8B)** | Nanbeige4.3-3B, Qwen2.5-Coder-3B/7B (Unsloth, Ollama, LM Studio) | `8K–32K` | `Compact Agent (~140t)` or `Direct Chat (0-tool)` | **`Off`** (simple code) / **`Low`–`Medium`** (multi-step) | **ON** (`Strict` cutoff `>=45%`) | **OFF** *(or `Start at`: blank/Auto, `Headroom`: `4096`, `Keep recent`: `4096`)* |
| **Local MoE / Mid-Size (14B–35B-A3B)** | Qwen4-35B-A3B-Compact (Strata), Qwen3-30B-A3B | `32K–262K` | `Agentic Full` or `Compact Agent` | **`Medium`** or **`High`** *(avoid `Max`/`X-High` — causes `Hmm, hmm...` loops)* | **ON** (`Balanced` or `Deep`) | **OFF** *(or `Start at`: blank/Auto, `Headroom`: `6144`–`8192`, `Keep recent`: `8192`)* |
| **Frontier Cloud (70B–Frontier)** | Claude, GPT-5, Gemini, Groq / OpenRouter 70B+ | `128K–1M+` | `Agentic Full` | **`Medium`** (daily) / **`High`–`Max`** (deep audits) | **ON** (`Deep` 3-hop) | **OFF** or **Auto** (`Headroom`: `16384`, `Keep recent`: `20000`) |

---

## 2. Critical Misconfiguration Warnings

### Warning A — Never Set `Start at` Below `4,096` or Below `Keep recent`
In **Settings → Context → Rolling summary settings**:
- **Broken example**: `Start at = 780`, `Headroom = 327`, `Keep recent = 1200`.
  - Because `Keep recent (1200) >= Start at (780)` and `780` is reached on Turn 1, Rolling Summary fires on **every single turn**, destroys the HOT GPU KV cache, and wastes minutes summarizing instead of coding.
- **Correct setup**:
  - Either turn **Summarize automatically = OFF** (recommended when **Auto-offload L1 → L3 SSD** is ON), **or** click **Auto-fit to window** so `Start at` stays blank (**Auto = window − headroom**), `Headroom` is ~20% of the model window (`4,096–16,384`), and `Keep recent` is strictly `<= 40%` of `Start at`.

### Warning B — Local MoE Models (e.g. Qwen4-35B-A3B on 16 GB RAM / 8 GB VRAM)
- When Strata runs a 35B-A3B MoE model on a 16 GB RAM / 8 GB VRAM computer, active layers sit in GPU VRAM (~75–85%) while inactive experts stay mapped in system RAM (~85–95%).
- FreeHand's **Auto (16 GB RAM / 8 GB VRAM)** Resource Guard profile warns at **85% RAM** and force-stops at **95% RAM** (sustained for 3 ticks).
- If you run 35B MoE models on 16 GB RAM:
  - In **Settings → Context → System Resource Guard**, raise **RAM Warn %** to `95` and **RAM Stop %** to `98` (or turn **Resource warning popups** OFF / `1 per hour` so notifications stay quiet while Live Logs continue tracing).
  - Avoid **`Max`** reasoning effort on local MoE models — `Medium` or `High` gives the best coding quality without multi-minute `"Hmm, hmm..."` repetition loops.
  - Keep **Strata's *"Tools for apps on this computer"* OFF** when connecting from FreeHand so FreeHand's single sandboxed `bash` tool does not collide with Strata's built-in tool runner.

### Warning C — Unsloth / `llama-server` Context & Parallel Slots
- Setting `Context = 5000` with `Reasoning Budget = 512` will truncate 200-line GUI scripts mid-function. Use **`Context = 16384`–`32768`** (or `Auto` with `q8_0`/`q4_0` KV cache) and set **Parallel Slots = `1`** (instead of `auto`/`4`) for single-chat runs to cut KV-cache memory by 4x and boost tokens/sec.

---

## 3. How the Two Context Grids Work (C99 ABI v6 + Python Runtime)

Both grids in **Settings → Context** are backed by FreeHand's compiled **MISRA-C:2023 / NASA Power of 10 C99 engine (`freehand_core.dll` / `.so` / `.dylib`, ABI v6)** and persist verified binary stores inside each session's `.state/` directory:

1. **3-Layer Virtual Context & Spider Chain Bridge (`L3 SSD → L2 C99 → L1 GPU`)**:
   - **L3 SSD (`.state/vctx_pages.dat` + `vctx_index.bin`)**: Stores up to **4,096 virtual pages (~2M–4M tokens)** with **FHVC v1 dual-CRC64** integrity headers. Click **Verify L3 CRC64 & Canaries** anytime to verify every page checksum and C99 static BSS canary fence.
   - **L2 C99 Spider Graph**: Computes Q15 fixed-point semantic + symbol reliability scores (`0–100%`) and prunes weak edges below the active cutoff (`Strict >=45%`, `Balanced >=30%`, `Deep >=20%`) to prevent Context Rot.
   - **L1 GPU Physical Working Window**: **Why do all tiles show `L1` and `0` in `L3` early in a chat?** Because while L1 usage is under **75%** and the prefix cache is **HOT**, keeping all pages in L1 avoids breaking the GPU KV cache (re-prefilling). Once L1 crosses **75%**, or cache turns **COLD** with `>= 60%` noise (with **Auto-offload L1 → L3 SSD** ON), or you manually click **Stage Reliable Spider Path → L1 GPU**, bulky lower-reliability pages are paged out to L3 SSD as 1-line pointers and can be restored verbatim in O(1) by clicking any dimmed `L3` tile.
2. **SSD Block Grid → Pre-Buffer Bridge → GPU**:
   - Provides manual per-block inspection, keyword filtering, pinning (`#1 BASE` is always pinned), and 1-click staging/restoring of individual transcript blocks with 64-bit hashes.

---

## 4. Raw Generated Tokens & Raw Thinking Tokens

In **Settings → Appearance → Raw token display**:
- **Show raw generated tokens**: Displays the verbatim unformatted token output live (with byte & approximate token counts) instead of rendered Markdown.
- **Show raw thinking tokens**: Streams `reasoning_content` / thinking deltas live in a collapsible monospace panel whenever the model produces reasoning tokens.
