<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/readme-header-dark.svg?v=bold-2">
    <img src="docs/assets/readme-header-light.svg?v=bold-2" alt="Freehand. Give the model a freehand!" width="640">
  </picture>
</p>

<p align="center">
  <a href="https://microsoft.github.io/FreeHand/"><img alt="Project Page" src="https://img.shields.io/badge/project_page-FreeHand-FF8A2A?style=for-the-badge&labelColor=0B0B0C"></a>
  <a href="https://arxiv.org/abs/2612.02442"><img alt="arXiv" src="https://img.shields.io/badge/arXiv-2612.02442-FF4A4A?style=for-the-badge&logo=arxiv&logoColor=white&labelColor=0B0B0C"></a>
  <a href="https://pypi.org/project/freehand-ai/"><img alt="PyPI" src="https://img.shields.io/pypi/v/freehand-ai?style=for-the-badge&logo=pypi&logoColor=white&labelColor=0B0B0C&color=0E9FD8"></a>
  <a href="pyproject.toml"><img alt="Python 3.10+" src="https://img.shields.io/badge/python-3.10+-D43DD0?style=for-the-badge&logo=python&logoColor=white&labelColor=0B0B0C"></a>
  <a href="LICENSE"><img alt="License: MIT" src="https://img.shields.io/badge/license-MIT-3A78FF?style=for-the-badge&labelColor=0B0B0C"></a>
</p>

<p align="center"><b>English</b> · <a href="README.zh-CN.md">简体中文</a> · <a href="README.ja.md">日本語</a> · <a href="README.ko.md">한국어</a> · <a href="README.fr.md">Français</a> · <a href="README.es.md">Español</a></p>

# Freehand

<!-- agentopt-series-line:start -->
> 🧭 **Freehand is part of the AgentOpt series**, which covers each part of an agent system: [SkillLens](https://microsoft.github.io/SkillLens/) · [SkillOpt](https://microsoft.github.io/SkillOpt/) · [Resource2Skill](https://microsoft.github.io/Resource2Skill/) · [EnvOpt](https://microsoft.github.io/EnvOpt/) · [EvalOpt](https://microsoft.github.io/EvalOpt/) · **Freehand**. See the [AgentOpt series page](https://microsoft.github.io/SkillOpt/agentopt/).
<!-- agentopt-series-line:end -->

<p align="center">
  <a href="https://trendshift.io/repositories/392718?utm_source=trendshift-badge&utm_medium=badge&utm_campaign=badge-trendshift-392718" target="_blank" rel="noopener noreferrer"><img src="https://trendshift.io/api/badge/trendshift/repositories/392718/daily?language=Python" alt="microsoft%2FFreeHand | Trendshift" width="250" height="55"/></a>
  <a href="https://trendshift.io/repositories/392718?utm_source=trendshift-badge&utm_medium=badge&utm_campaign=badge-trendshift-392718" target="_blank" rel="noopener noreferrer"><img src="https://trendshift.io/api/badge/trendshift/repositories/392718/weekly?language=Python" alt="microsoft%2FFreeHand | Trendshift" width="250" height="55"/></a>
</p>

**An agent harness that leaves the decisions to the model — extended with a compiled MISRA ISO C99 native core (ABI v7), Windows/Linux/macOS desktop shell, 3-Layer Virtual Context MMU + Q15 Spider Bridge, MFlashKV-inspired hardware-agnostic L3 Flash-IO wave engine, Resource & Stream Loop Guards, and Post-Quantum TLS hardening (v0.1.6, modified version by Nan Vasile-Marius).**

Freehand gives a frontier model a runtime description of about 200 words, one `bash` tool, and control over its own
context. In the **upstream** Microsoft Research evaluation ([`microsoft/FreeHand`](https://github.com/microsoft/FreeHand),
[arXiv:2612.02442](https://arxiv.org/abs/2612.02442)), the unmodified harness was evaluated across five benchmarks with
three model families ([Upstream Baseline Results](#results-upstream-baseline-only--not-re-benchmarked-on-freehand-nvm)).
**Those upstream numbers have NOT been re-benchmarked on this modified `FreeHand-NVM` fork** — see the engineering
validity notice below.

**Use it with a frontier model.** Freehand leaves the decisions to the model, so it pays off when the model can make
them well: with weaker models, traditional harnesses still do better ([Upstream Baseline Results](#results-upstream-baseline-only--not-re-benchmarked-on-freehand-nvm)).

[Downloads](#pre-built-downloads-with-sha-384--sha-256-verification) · [Quick start](#quick-start) · [Context & Model Tuning Guide](docs/CONTEXT_AND_MODEL_TUNING_GUIDE.md) · [Paper](https://arxiv.org/abs/2612.02442) · [Usage](docs/usage.md) · [Gateways](docs/gateway.md) ·
[Benchmarks](docs/benchmarks.md) · [Security](docs/security.md) · [Changelog](CHANGELOG.md)

> Alpha. **Freehand has no sandbox:** the model's commands run with your permissions and nothing asks first. Use a
> container or VM for code you do not trust ([how](docs/container.md)), and read the
> [security model](docs/security.md).

> [!WARNING]
> **Upstream Historical Benchmark Chart — Invalidated / Not Re-Evaluated on `FreeHand-NVM`:**
> The chart below is reproduced verbatim from the original [`microsoft/FreeHand`](https://github.com/microsoft/FreeHand)
> paper ([arXiv:2612.02442](https://arxiv.org/abs/2612.02442)) for historical reference only. Because `FreeHand-NVM`
> modifies the runtime, native C99 ABI v7 core, L3 Virtual Context / Flash-IO storage layer, Resource/Loop Guards,
> and desktop/web interfaces, **these figures are stale and non-representative of this modified build**. None of the
> five end-to-end live-model benchmarks below have been re-run on `FreeHand-NVM`.

<p align="center">
  <img src="docs/assets/readme-header-benchmarks.png" alt="Upstream microsoft/FreeHand historical baseline chart (arXiv:2612.02442) — NOT re-benchmarked on modified FreeHand-NVM build.">
  <br>
  <sub><em>Historical upstream baseline from <code>microsoft/FreeHand</code> (arXiv:2612.02442). Not valid for and not re-measured on modified <code>FreeHand-NVM</code>.</em></sub>
</p>

## News

- **[2026.12 — v0.1.6 Modified Edition by Nan Vasile-Marius]** 🚀 Added native **Windows 10/11 ISO C99 + WebView2 desktop shell** (`Freehand.exe`), compiled **`freehand_core` ABI v7** (`ctypes` binding + bit-for-bit pure-Python 3.9+ container fallback), **3-Layer Virtual Context MMU (4,096 pages, Q15 Spider Bridge)**, **MFlashKV-inspired Hardware-Agnostic L3 Flash-IO Engine** (4 KiB coalesced waves, WRR High/Low QoS scheduling, per-request fault isolation, `fsync`-before-index durability — works on any CPU/Intel/AMD/ARM/NVIDIA host with zero CUDA lock-in), **Hardware-Adaptive Resource Guard & Stream Loop Guard**, **BPE-aware UTF-8/code token estimator**, **Strata / Unsloth Studio / llama.cpp** local presets, **Post-Quantum hybrid TLS 1.3**, **16-locale i18n** (with Arabic RTL), **MCP SSRF/rug-pull hardening**, and an **11-engine MISRA-C:2023 / NASA Power-of-10 static analysis suite** (0 errors).
- **[2026.12]** 📄 Released the [Freehand paper](https://arxiv.org/abs/2612.02442) and open-sourced `freehand-ai` on [PyPI](https://pypi.org/project/freehand-ai/).

## What's New in v0.1.6 (Modified Edition)

| Area | Additions & Improvements |
|---|---|
| **Pure ISO C99 Native Desktop & Core ABI v7 (`desktop/native/`)** | Modular cross-platform C99 core + Win32/WebView2, GTK3/WebKitGTK, and Cocoa/WKWebView native shells and compiled shared library (`freehand_core.dll` / `.so` / `.dylib`, **ABI v7**) bound directly into Python via stdlib `ctypes` (`src/freehand/runtime/native_core.py`). Zero heap allocation, zero banned libc, dual 64-bit BSS canaries, verified with **0 errors** across active static analyzers (`freehand-safety-rules`, GCC strict/`-fanalyzer`/hardened, Clang SA/Tidy, Cppcheck, Flawfinder, Lizard, Semgrep). |
| **3-Layer Virtual Context MMU, Q15 Spider Bridge & Hardware-Agnostic Flash-IO** | Content-deduplicated L3 SSD backing stores (`FHVC` v1 up to 4,096 pages + `FHBI` v1 Pre-Buffer Bridge) with stub-preserving bidirectional sync, Q15 Maximum-Reliability Spider Chain selection, and an **MFlashKV-inspired Flash-IO Engine** (`freehand_flash_io.c` + `flash_io.py`): single-FD 4 KiB extent coalescing (Fused/Pipelined waves), WRR High/Low QoS priority scheduling, per-request `IoStatus` fault isolation, `fsync`-before-index durability, and live CLI (`freehand vctx verify`) + Web UI telemetry on any CPU, Intel, AMD, ARM, or NVIDIA host. |
| **Hardware-Adaptive Resource Guard, Loop Guard & Token Estimator** | C99 ABI v4–v6 safety modules providing real-time RAM/VRAM/Pagefile pressure tracking (85% warn, 95% critical force-stop with debounce & Windows Job limits), streaming repetition loop detection, CWE-117 log sanitization, single-pass UTF-8/CJK/code/base64 token estimation, and live Workbench Live Logs. |
| **Live Top-Bar Context & Prefix Cache Ring Popover** | Always-accessible header pill (`#ctx-pill`) with SVG progress ring, `C99 Native` engine badge, Context Rot health indicator (`Clean` / `Watch` / `Rot risk` + noise %), **Effective Cap** (`100%` / `50%` / `40% Claude-Code` / `25%`), `HOT`/`COLD` TTL countdown (`5m` / `1h`), **Preserve thinking in prefix** toggle, hover tooltips on every metric/control, and 1-click **Smart Cold Reload (SSD)**, **Mask older outputs**, and **Prune bulky**. |
| **Token & KV-Cache Cost Optimizations** | O(N) C99 ANSI/CR progress-bar cleaner (`strip_ansi_output: True`, preserving raw logs in `log/outputs/`), canonical sorted-key tool JSON, `prompt_cache_key` & rolling Anthropic `cache_control` (`5m`/`1h`) fixes, unified multi-vendor cache accounting (`cache_saved_usd`, hit %), and loopback-only local `llama.cpp` disk KV slot save/restore (`/slots/0?action=save\|restore`). |
| **Models, Local Servers & Security Hardening** | Built-in presets for **Unsloth Studio** (`127.0.0.1:8888/v1`), Ollama, LM Studio, vLLM, llama.cpp, Hugging Face, Together, Fireworks, Cerebras, SambaNova, and OpenAI/Anthropic/Gemini/Vertex/Bedrock/Azure. Post-Quantum TLS 1.3 (`X25519MLKEM768` preference when OpenSSL 3.5+ supports it), atomic credential writes with CRLF/remote-HTTP blocking, MCP SSRF/redirect/env-isolation/16 MiB cap/rug-pull hashing, and C99 Usage protective barrier. |
| **UI, Accessibility & 16-Locale i18n** | Live **Compact / Comfortable** density, overflow-safe proportional font scaling (`12px`–`22px`), native Win32 system font discovery (`EnumFontFamiliesExW`), theme-aware dropdowns, fixed keyboard shortcuts (`TranslateAcceleratorW`), and **16 locales** (`en`, `de`, `fr`, `es`, `it`, `pt`, `nl`, `pl`, `ro`, `sv`, `el`, `zh`, `ja`, `id`, `hi`, `ar` with RTL). |
| **Research Audit & Literature** | Independent technical audit of `arXiv:2612.02442` and 28 verified BibTeX references covering Context Rot, Lost in the Middle, CachedAttention, Mooncake, LMCache, Observation Masking, and Prefix-Cache economics in [RESEARCH_AUDIT_AND_REFERENCES.md](docs/research_article_that_come_with_this_software/RESEARCH_AUDIT_AND_REFERENCES.md) and [references.bib](docs/research_article_that_come_with_this_software/references.bib). |

## Install

Supported platforms: **Windows 10/11 (native C99 + WebView2 desktop app & CLI/Web), macOS, and Linux** (plus WSL2).

### Pre-Built Downloads (with SHA-384 & SHA-256 Verification)

Download the pre-built native ISO C99 release for your operating system from **[GitHub Releases (Latest)](https://github.com/nanvasilemarius/FreeHand-NVM/releases/latest)**:

| Platform | Direct Download (v0.1.6) | Included Binaries |
|---|---|---|
| **Windows 10/11 (x64)** | [FreeHand-NVM-v0.1.6-windows-x64.zip](https://github.com/nanvasilemarius/FreeHand-NVM/releases/latest/download/FreeHand-NVM-v0.1.6-windows-x64.zip) | `Freehand.exe` (Win32 + WebView2), `freehand_core.dll` (ABI v7), `Build-and-Run-Windows.bat` |
| **Linux (x64)** | [FreeHand-NVM-v0.1.6-linux-x64.tar.gz](https://github.com/nanvasilemarius/FreeHand-NVM/releases/latest/download/FreeHand-NVM-v0.1.6-linux-x64.tar.gz) | `freehand-desktop` (GTK3 + WebKitGTK), `libfreehand_core.so` (ABI v7), `build-and-run-linux.sh` |
| **macOS Universal (Apple Silicon + Intel)** | [FreeHand-NVM-v0.1.6-macos-universal.tar.gz](https://github.com/nanvasilemarius/FreeHand-NVM/releases/latest/download/FreeHand-NVM-v0.1.6-macos-universal.tar.gz) | `freehand-macos` (Cocoa + WKWebView), `libfreehand_core.dylib` (ABI v7), `build-and-run-macos.command` |
| **Integrity Checksums (All Platforms)** | [SHA384SUMS.txt](https://github.com/nanvasilemarius/FreeHand-NVM/releases/latest/download/SHA384SUMS.txt) · [SHA256SUMS.txt](https://github.com/nanvasilemarius/FreeHand-NVM/releases/latest/download/SHA256SUMS.txt) | Combined CNSA 2.0 SHA-384 & SHA-256 verification manifests |

Verify your download before running:
- **Windows (PowerShell):** `Get-FileHash -Algorithm SHA384 .\FreeHand-NVM-v0.1.6-windows-x64.zip`
- **Linux:** `sha384sum -c --ignore-missing SHA384SUMS.txt`
- **macOS:** `shasum -a 384 -c --ignore-missing SHA384SUMS.txt`

### 1-Click Safeguarded Build & Run (From Source)

Each launcher verifies your compiler & Python 3.10+ toolchain, compiles the ISO C99 core shared library (`freehand_core.dll` / `.so` / `.dylib`) + native shell, executes the C99 unit tests, verifies SHA-384 binary checksums, confirms Python ABI binding (`c99-native`), and refuses to launch if any safeguard fails:

| OS | 1-Click Launcher | Requirements |
|---|---|---|
| **Windows 10/11** | Double-click [`Build-and-Run-Windows.bat`](Build-and-Run-Windows.bat) | Python 3.10+, MSYS2 UCRT64 GCC (`C:\msys64\ucrt64\bin\gcc.exe`), Evergreen WebView2 (pre-installed on Win 11) |
| **Linux** | `./build-and-run-linux.sh` | Python 3.10+, `gcc` or `clang` (optional `libgtk-3-dev libwebkit2gtk-4.1-dev` for native shell; falls back to `freehand web`) |
| **macOS** | Double-click [`build-and-run-macos.command`](build-and-run-macos.command) | Python 3.10+, Xcode Command Line Tools (`xcode-select --install`) |

> **Contributor Secret Safeguard:** Enable the included pre-commit hook (`git config core.hooksPath .githooks`) to block accidental commits of API keys, `auth.json`, `.env`, or private files.

See [desktop/README.md](desktop/README.md) for manual CMake / Electron build details.

On macOS or Linux:

```bash
curl -LsSf https://raw.githubusercontent.com/microsoft/FreeHand/main/install.sh | sh
```

Or install from [PyPI](https://pypi.org/project/freehand-ai/) (Python 3.10+):

```bash
pip install freehand-ai
# or: uv tool install freehand-ai
```

The script installs [uv](https://docs.astral.sh/uv/) if it is missing, then Freehand with its own Python 3.12. If you
already have uv, the same thing is `uv tool install --python 3.12 git+https://github.com/microsoft/FreeHand`.
`freehand update` upgrades the uv tool installation. To work on Freehand itself, see [Development](#development).

## Quick start

### Terminal

```bash
freehand login            # Continue with ChatGPT (Plus or Pro); or an API key: freehand login openai | anthropic
cd your/project
freehand                  # interactive session in this directory
freehand -c               # continue the last session here
freehand -p "fix the failing test"   # headless: activity on stderr, the final summary on stdout
freehand web              # the same sessions in a browser window
```

Every command, key, slash command and setting is in [docs/usage.md](docs/usage.md) and
[docs/config.md](docs/config.md).

### Desktop app (beta)

<p align="center">
  <img src="docs/assets/desktop-demo.webp" width="900" alt="The Freehand desktop app opens with its animated logo. In the textkit project, the request 'Add a word_count function to textkit.py, with tests.' GPT-6-astra reads the code, adds the function and seven tests, runs them, and reports that all 12 tests pass.">
  <br>
  <sub>GPT-6-astra in the desktop app, from launch. The model's 22 seconds of work play at 2× speed.</sub>
</p>

The desktop app is optional. It puts files, changes, Git and a terminal next to the conversation, and shares its
sessions and settings with the terminal, so a session started in one continues in the other.

Unsigned preview installers (macOS Apple Silicon `.dmg`/`.zip` and Linux `.AppImage`, `.deb` and `.rpm`) are
available on [GitHub Releases](https://github.com/microsoft/FreeHand/releases). Because signed and notarized macOS
builds are not published yet, drag **Freehand.app** into **Applications** and clear the quarantine attribute once
before opening:

```bash
xattr -cr /Applications/Freehand.app
```

Or build it from source (Node 22.12 or later, and `freehand` from [Install](#install)):

```bash
git clone https://github.com/microsoft/FreeHand.git && cd FreeHand/desktop
npm install
npm run app        # builds desktop/dist/mac-arm64/Freehand.app; `npm start` runs it without building
```

Sign in from the app, or with `freehand login`. More in [desktop/README.md](desktop/README.md),
[docs/web-ui.md](docs/web-ui.md) and [docs/workbench.md](docs/workbench.md).

## The idea

https://github.com/user-attachments/assets/ed6a45ba-9923-444d-b872-0a55e5368f16

The Bitter Lesson holds that knowledge built into AI systems helps at first and is eventually outgrown by general
methods. Mainstream harnesses build in a great deal: prompts prescribe how to approach a task, tool suites and
timeouts fix how to act, and threshold compaction decides what to remember, all before the model has seen the task.
For weaker models these presets are a crutch; for frontier models they become a cage. Freehand follows one rule:
**give the model a shell, its own memory, and a meter, and let it decide everything else.**

<p align="center">
  <img src="docs/assets/harness-overview.png" width="900"
       alt="Mainstream harnesses (Codex, Claude Code, Gemini CLI, DeepSeek Harness, OpenCode, Pi) give the model detailed instructions, 20+ preset tools, runtime reminders and auto-compaction at a fixed threshold. Freehand gives it a runtime description of about 200 words and one bash tool with model-set timeouts, and the model prunes its own history.">
</p>

| Decision | Typical harness | Freehand |
|---|---|---|
| How to approach the task (strategy) | rules, workflows and reminders in a long system prompt | a purely descriptive runtime prompt, with no rules |
| What tools to use (execution) | dozens of pre-designed tools | one `bash` tool, from which the model builds what the task needs |
| How long a command runs (execution) | fixed timeouts and poll intervals | the model sets each command's timeout and can run jobs detached |
| What stays in context (memory) | automatic compaction at a fixed threshold | the model manages its own context at runtime |

Automatic compaction is still available as an option and is off by default. If you prefer it, turn it on in
**Settings → Context** or in `config.json`; see [docs/config.md](docs/config.md#optional-context-compaction).
While it is off, a last-resort fallback summarizes only when the context would no longer fit the model's window, so
a small model does not end its turn there.
Its implementation is adapted from [pi](https://github.com/badlogic/pi-mono).

Before the task begins the model sees about 0.35K tokens and one tool. After every turn it also sees its own meter:
context size, tokens (with the cached share), cost and elapsed time.

The model-facing side stays this small on purpose. The human-facing side is complete: the desktop app (beta), a
browser interface (`freehand web`) and a terminal interface, with streaming Markdown, interrupt, sessions and resume,
per-turn undo, model switching, cost and context display, and HTML export.
[`freehand acp`](docs/acp.md) also exposes the same agent over ACP v1 for editors and other local clients.

## Results (Upstream Baseline Only — Not Re-Benchmarked on `FreeHand-NVM`)

> [!CAUTION]
> **Benchmark Validity & Behavioral-Change Disclaimer:**
> Every score, cost, and timing figure in the table below originates exclusively from the unmodified upstream
> [`microsoft/FreeHand`](https://github.com/microsoft/FreeHand) evaluation ([arXiv:2612.02442](https://arxiv.org/abs/2612.02442)).
> **Do not interpret or cite these figures as measured results of `FreeHand-NVM`.**
>
> - **Why these baseline numbers are invalidated here:** `FreeHand-NVM` introduces substantial runtime, native ISO C99
>   (ABI v7), L3 Virtual Context / Flash-IO storage, Resource Guard, Stream Loop Guard, token-estimation, and UI
>   modifications that alter execution behavior and overhead relative to upstream.
> - **What HAS been verified locally on `FreeHand-NVM` (offline only):** Strict ISO C99 compilation and 14 native core
>   unit test suites, multi-engine MISRA-C:2023 / NASA Power-of-10 static analysis (0 errors on active Windows analyzers;
>   `ubsan-core` skipped on Windows MinGW), Python 3.9 stdlib-only runtime import checks, `pyflakes` on modified modules,
>   JS syntax checks, and offline `pytest` unit/parity/regression tests using mocked/fake providers.
> - **What has NOT been tested or re-benchmarked:** End-to-end live-model evaluations (Terminal-Bench 4, Terminal-Bench
>   Science, Agents' Last Exam, OSWorld 2.1, AutomationBench), real-API token/cost/latency regressions across providers,
>   and full native Linux/macOS desktop GUI runs.

For historical upstream baseline context only, across 11 settings in the original `microsoft/FreeHand` paper (five
benchmarks with GPT-6-astra, Claude Opus 5.5 and Gemini 4 Carbon), the unmodified upstream harness reported:

| Benchmark | Model | Freehand (score · cost per task) | First-party harness (score · cost per task) |
|---|---|---|---|
| Terminal-Bench 4 | GPT-6-astra | **57.1%** · **$3.34** | Codex 54.6% · $6.13 |
| | Claude Opus 5.5 | **61.9%** · **$3.38** | Claude Code 54.9% · $4.91 |
| | Gemini 4 Carbon | **57.1%** · **$8.76** | Gemini CLI 49.5% · $13.72 |
| Terminal-Bench Science | GPT-6-astra | **63.8%** · **$8.54** | Codex 58.1% · $12.99 |
| | Claude Opus 5.5 | **55.2%** · **$8.16** | Claude Code 54.3% · $12.86 |
| Agents' Last Exam | GPT-6-astra | **67.5%** · **$2.06** | Codex 63.6% · $4.64 |
| | Claude Opus 5.5 | **66.5%** · **$1.20** | Claude Code 62.2% · $2.29 |
| OSWorld 2.1 | GPT-6-astra | **76.2%** · **$4.51** | Codex 68.3% · $15.33 |
| | Claude Opus 5.5 | **80.1%** · **$2.09** | Claude Code 74.9% · $4.47 |
| AutomationBench | GPT-6-astra | **49.5%** · **$0.61** | Codex 44.8% · $0.89 |
| | Claude Opus 5.5 | **54.4%** · **$0.19** | Claude Code 47.9% · $0.27 |

With lower-tier models the order reverses. On Terminal-Bench 4 the first-party harness scores higher with GPT-6 Sol
(Codex 34.9% vs. 29.2%), Claude Sonnet 5.5 (Claude Code 41.6% vs. 34.9%) and DeepSeek V4.1 Flash (DeepSeek Harness
28.9% vs. 23.8%). Freehand is built for frontier models; with a smaller model, that model's first-party harness may
serve you better.

The other baselines, ablations and analysis are in the paper; [docs/benchmarks.md](docs/benchmarks.md) shows how to
run the benchmarks with Freehand.

## Models and providers

| Provider | How to sign in |
|---|---|
| OpenAI (default) | `freehand login`, with a ChatGPT Plus or Pro plan, or `freehand login openai` with an API key |
| Anthropic | `freehand login anthropic`, then `freehand --provider anthropic` |
| GitHub Copilot (experimental) | [Install the optional SDK](docs/copilot.md), then `freehand login copilot` |
| Amazon Bedrock | `freehand login bedrock` (Claude) or `freehand login bedrock-openai`, with a Bedrock API key and a region |
| Azure OpenAI, Claude in Microsoft Foundry | `freehand login azure` or `freehand login azure-claude`, with an API key, the resource and the deployment |
| Google Vertex AI | `pip install 'freehand-ai[vertex]'` and `gcloud auth application-default login`, then `freehand login vertex` (Gemini) or `freehand login vertex-claude`, with the project |
| Local inference (Unsloth Studio, Ollama, LM Studio, vLLM, llama.cpp) | Add directly in **Settings → Models** (e.g. Unsloth Studio at `http://127.0.0.1:8888/v1` with `UNSLOTH_API_KEY`) or via `--provider openai-chat --api-base <url>` |
| Any OpenAI-compatible Chat Completions API | `freehand --provider openai-chat --api-base <url> --api-key-env <VAR>` |
| A gateway such as LiteLLM, for GPT, Claude and Gemini behind one key | [docs/gateway.md](docs/gateway.md) |

`/model` switches the model, and the provider with it, in a running session.

## Security

Freehand is a local tool that acts with your permissions. It has no sandbox and no approval prompt: you draw the
boundary around Freehand, and inside it every decision is the model's.

- Commands run as you, with your files, network, credentials and environment variables.
- For code you do not trust, use a container or VM: [docs/container.md](docs/container.md).
- Repository content is untrusted input. `AGENTS.md` and project skills load only in folders you have trusted.
- No telemetry. Freehand talks only to the model service and MCP servers you configure (in the web and desktop
  interfaces, public web links in replies also load site favicons from Google's favicon service; see
  [docs/security.md](docs/security.md)).

The full model, including undo, local files and the browser interface, is in [docs/security.md](docs/security.md). To
report a vulnerability, see [SECURITY.md](SECURITY.md).

## Development

```bash
git clone https://github.com/microsoft/FreeHand.git && cd FreeHand
uv sync --extra dev
uv run pyflakes src tests
uv run pytest -q
```

The code layout and the rules for a change are in [CONTRIBUTING.md](CONTRIBUTING.md) and [AGENTS.md](AGENTS.md).

<!-- agentopt-series:start -->
## 🧭 AgentOpt Series

Freehand is part of the **AgentOpt** series from Microsoft Research. Each project tackles one part of an agent system: its skills, its training environments, the evaluator that judges it, or the harness it runs in. Projects are listed by release date.

| Project | What it does | Paper | Code | Project page |
|---|---|---|---|---|
| SkillLens | Studies what makes model-generated skills useful, from experience to extraction to use | [arXiv](https://arxiv.org/abs/2605.23899) | [Code](https://github.com/microsoft/SkillLens) | [Project page](https://microsoft.github.io/SkillLens/) |
| SkillOpt | Trains reusable natural-language skills for frozen agents | [arXiv](https://arxiv.org/abs/2605.23904) | [Code](https://github.com/microsoft/SkillOpt) | [Project page](https://microsoft.github.io/SkillOpt/) |
| Resource2Skill | Distills human tutorials and resources into executable agent skills | [arXiv](https://arxiv.org/abs/2606.29538) | [Code](https://github.com/microsoft/Resource2Skill) | [Project page](https://microsoft.github.io/Resource2Skill/) |
| EnvOpt | Builds the training environments an agent needs | [arXiv](https://arxiv.org/abs/2611.41901) | [Code](https://github.com/microsoft/EnvOpt) | [Project page](https://microsoft.github.io/EnvOpt/) |
| EvalOpt | Evolves evaluators for open-ended tasks from human feedback | [arXiv](https://arxiv.org/abs/2612.02431) | [Code](https://github.com/microsoft/EvalOpt) | [Project page](https://microsoft.github.io/EvalOpt/) |
| **Freehand** (this repo) | An agent harness that leaves the decisions to the model | [arXiv](https://arxiv.org/abs/2612.02442) | [Code](https://github.com/microsoft/FreeHand) | [Project page](https://microsoft.github.io/FreeHand/) |

More AgentOpt projects are on the way. Overview: [AgentOpt series page](https://microsoft.github.io/SkillOpt/agentopt/).
<!-- agentopt-series:end -->

## References & Architectural Attributions

This modified edition (`FreeHand-NVM`) builds on and explicitly attributes all upstream projects, papers, and standards referenced across its modifications (full license texts in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)):

- **Upstream Microsoft FreeHand** — [https://github.com/microsoft/FreeHand](https://github.com/microsoft/FreeHand) (MIT License · Paper: [arXiv:2612.02442](https://arxiv.org/abs/2612.02442)).
  - *What changed:* Extended with a pure freestanding MISRA-C:2023 ISO C99 native core ([`desktop/native/`](desktop/native/), ABI v7), native Windows WebView2 / Linux GTK3+WebKitGTK / macOS WKWebView desktop shells, 3-Layer Virtual Context MMU + Q15 Spider Chain Bridge, hardware-adaptive Resource Guard & Stream Loop Guard, BPE-aware UTF-8/code token estimator, local server presets (Strata, Unsloth Studio, llama.cpp), Post-Quantum TLS 1.3 preference, and 16-locale UI.
- **MiniMax MFlashKV** — [https://github.com/MiniMax-AI/MFlashKV](https://github.com/MiniMax-AI/MFlashKV) (`https://github.com/MiniMax-AI/MFlashKV.git`, MIT License · Technical Paper: [MFlashKV-MiniMax.pdf](https://github.com/MiniMax-AI/MFlashKV/blob/main/docs/MFlashKV-MiniMax.pdf)).
  - *What we used (architectural patterns):* 2-phase wave batching (`Fused` coalesced-extent vs `Pipelined` read policies, [`API_IOLINK.md`](https://github.com/MiniMax-AI/MFlashKV/blob/main/API_IOLINK.md)), per-request fault-isolated `IoStatus` result codes ([`include/mflashkv/batch.hpp`](https://github.com/MiniMax-AI/MFlashKV/blob/main/include/mflashkv/batch.hpp)), overflow-checked 4 KiB extent range validation ([`target/dma_slots.h`](https://github.com/MiniMax-AI/MFlashKV/blob/main/target/dma_slots.h)), and Weighted Round-Robin (WRR) High/Low QoS priority credit scheduling ([`target/nvme_qos.h`](https://github.com/MiniMax-AI/MFlashKV/blob/main/target/nvme_qos.h)).
  - *What we changed:* Clean-room, hardware-agnostic reimplementation in freestanding MISRA-C:2023 ISO C99 ([`desktop/native/core/freehand_flash_io.h`](desktop/native/core/freehand_flash_io.h), [`desktop/native/core/freehand_flash_io.c`](desktop/native/core/freehand_flash_io.c)) and stdlib-only Python 3.9+ ([`src/freehand/runtime/flash_io.py`](src/freehand/runtime/flash_io.py)) operating strictly on filesystem-safe `.state/*.dat` L3 backing stores with `fsync`-before-index durability. No Linux kernel module (`mflashkv_target.ko`), CUDA/SM90+, Ascend NPU, or raw NVMe LBA code is included, so it runs reliably across Windows, Linux, and macOS on any CPU, Intel, AMD, ARM, legacy GTX 1000-series, or modern GPU host.
- **C99 Safety & Hash Standards Referenced:**
  - [MISRA C:2023](https://www.misra.org.uk/) · [NASA/JPL Power of 10 Rules (Holzmann, 2006)](https://spinroot.com/gerard/pdf/P10.pdf) · [SEI CERT C Coding Standard](https://wiki.sei.cmu.edu/confluence/display/c/SEI+CERT+C+Coding+Standard) (INT30-C / INT33-C / CWE-117 / CWE-119 / CWE-190).
  - [FNV-1a 64-bit Checksum Specification](http://www.isthe.com/chongo/tech/comp/fnv/) (Fowler–Noll–Vo) used across FHCS/FHBI/FHVC integrity verification.
- **pi-mono (`@earendil-works/pi-coding-agent`, `@earendil-works/pi-ai`)** — [https://github.com/badlogic/pi-mono](https://github.com/badlogic/pi-mono) (MIT License): Python port of optional context compaction in [`src/freehand/runtime/compaction.py`](src/freehand/runtime/compaction.py).
- **Icons & Model Metadata:**
  - [`@lobehub/icons-static-svg`](https://github.com/lobehub/lobe-icons) (MIT) · [`models.dev`](https://github.com/anomalyco/models.dev) (MIT) · [`@pierre/trees`](https://www.npmjs.com/package/@pierre/trees) (Apache-2.0) · [Lucide Icons](https://lucide.dev) (ISC) & [Feather Icons](https://feathericons.com) (MIT) · [Simple Icons](https://simpleicons.org) (CC0-1.0).
- **Research Literature & BibTeX Audit:** 28 verified academic references in [RESEARCH_AUDIT_AND_REFERENCES.md](docs/research_article_that_come_with_this_software/RESEARCH_AUDIT_AND_REFERENCES.md) and [references.bib](docs/research_article_that_come_with_this_software/references.bib).

## Contributing

This project welcomes contributions and suggestions. See [CONTRIBUTING.md](CONTRIBUTING.md).

## Citation

If you find Freehand useful in your research, please cite:

```bibtex
@article{zeng2026freehand,
  title  = {Freehand: The Bitter Lesson Comes to Agent Harnesses},
  author = {Zeng, Zezi and Zhao, Yuke and Tian, Muzhao and Yang, Yifan and Dai, Qi and Liu, Bei and Qiu, Kai
            and Luo, Zhaoxin and Li, Ji and Fu, Rao and Castro, Carlos and Fu, Shengyu and Zhuang, Bohan
            and Zhu, Jihua and Luo, Chong},
  journal = {arXiv preprint arXiv:2612.02442},
  year   = {2026}
}
```

## Trademarks

This project may contain trademarks or logos for projects, products, or services. Authorized use of Microsoft
trademarks or logos is subject to and must follow
[Microsoft's Trademark & Brand Guidelines](https://www.microsoft.com/legal/intellectualproperty/trademarks/usage/general).
Use of Microsoft trademarks or logos in modified versions of this project must not cause confusion or imply Microsoft
sponsorship. Any use of third-party trademarks or logos are subject to those third-party's policies.

Freehand is not affiliated with or endorsed by OpenAI, Anthropic or Google. ChatGPT, Codex, Claude, Claude Code,
Gemini and Gemini CLI are trademarks of their owners and are named here only to describe compatibility.

## License

MIT. See [LICENSE](LICENSE).
