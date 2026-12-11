"""The person's workbench: files, Git, terminals and app management. No agent tools or context changes."""
from __future__ import annotations

import csv
import io
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path
from typing import Any
from urllib.parse import urlsplit

from freehand import __version__, limits, session, workbench_state
from freehand.runtime import auth
from freehand.terminals import Terminal


class WorkbenchError(ValueError):
    def __init__(self, message: str, status: int = 400, *, code: str = "workbench") -> None:
        super().__init__(message)
        self.status = status
        self.code = code


def require(condition: Any, message: str, status: int = 400) -> None:
    if not condition:
        raise WorkbenchError(message, status)


def read_json(path: Path) -> dict:
    try:
        value = json.loads(path.read_text(encoding="utf-8"))
        return value if isinstance(value, dict) else {}
    except (OSError, ValueError):
        return {}


def inside(root: Path, raw: str = ".", exists: bool = True) -> Path:
    require(isinstance(raw, str) and not any(ord(c) < 32 for c in raw), "Invalid path.")
    root = root.resolve()
    path = (root / raw).resolve()
    require(path == root or root in path.parents, "That path is outside this working folder.", 403)
    require(not exists or path.exists(), "That path no longer exists.", 404)
    return path


def inventory(root: Path) -> tuple[int, int, bool]:
    size = count = 0
    for folder, dirs, files in os.walk(root, followlinks=False):
        dirs[:] = [d for d in dirs if not (Path(folder) / d).is_symlink()]
        for name in files:
            path = Path(folder) / name
            if path.is_symlink():
                continue
            try:
                size += path.stat().st_size
                count += 1
            except OSError:
                pass
            if count >= 200_000:
                return size, count, True
    return size, count, False


def all_records(trash: bool = False) -> list[dict]:
    root = auth.home() / ("trash" if trash else "sessions")
    return [{**session.info(p), "id": p.name, "trash": trash} for p in root.glob("*")
            if p.is_dir() and not p.is_symlink() and (p / "session.json").is_file()]


def run(cwd: Path, args: list[str], timeout: int = 20) -> str:
    try:
        result = subprocess.run(args, cwd=cwd, stdin=subprocess.DEVNULL, capture_output=True,
                                encoding="utf-8", errors="replace", timeout=timeout,
                                env={**{k: v for k, v in os.environ.items() if not k.startswith("GIT_")},
                                     "GIT_LITERAL_PATHSPECS": "1", "GIT_TERMINAL_PROMPT": "0"})
    except subprocess.TimeoutExpired:
        raise WorkbenchError("The operation timed out. Check the terminal before trying it again.", 409) from None
    except OSError:
        raise WorkbenchError(f"Could not start {args[0]}. Is it installed?", 409) from None
    require(result.returncode == 0, (result.stderr or result.stdout or "The operation failed.")[-4000:], 409)
    return result.stdout[:1_000_000]


GIT = [*session.GIT, "-c", "credential.interactive=false"]


def git(cwd: Path, *args: str, timeout: int = 20) -> str:
    return run(cwd, [*GIT, *args], timeout)


def in_related_worktree(cwd: Path, path: Path) -> bool:
    """Allow a resolved reply file only in another live, registered worktree of cwd's repository."""
    def identity(folder: Path) -> tuple[Path, Path] | None:
        lines = git(folder, "rev-parse", "--show-toplevel", "--git-common-dir", timeout=2).splitlines()
        if len(lines) != 2 or not all(lines):
            return None
        return (folder / lines[0]).resolve(), (folder / lines[1]).resolve()

    try:
        listing = git(cwd, "worktree", "list", "--porcelain", "-z", timeout=2)
        # NUL framing preserves spaces, quotes and Unicode; truncated output must not grant access.
        if not listing.endswith("\0\0"):
            return False
        for block in listing.split("\0\0"):
            fields = dict(field.split(" ", 1) if " " in field else (field, "") for field in block.split("\0"))
            raw = fields.get("worktree")
            if not raw or "bare" in fields or "prunable" in fields:
                continue
            root = Path(raw).resolve()
            if root not in path.parents:
                continue
            source = identity(cwd)
            if not source or root == source[0]:
                continue
            # A stale registration or a replaced/symlinked directory is not an authorization.
            return identity(root) == (root, source[1])
    except (WorkbenchError, OSError, ValueError, RuntimeError):
        return False
    return False


def git_root(cwd: Path) -> Path:
    return Path(git(cwd, "rev-parse", "--show-toplevel").strip()).resolve()


def git_status(cwd: Path) -> dict:
    root = git_root(cwd)
    fields = git(root, "status", "--porcelain=v1", "-z", "--untracked-files=normal").split("\0")
    rows = []
    while fields:
        row = fields.pop(0)
        if not row:
            continue
        old = fields.pop(0) if row[0] in "RC" or row[1] in "RC" else None
        rows.append({"index": row[0], "worktree": row[1], "path": row[3:], "from": old})
    branch = git(root, "branch", "--show-current").strip()
    branches = git(root, "for-each-ref", "--format=%(refname:short)", "refs/heads").splitlines()
    worktrees = []
    for block in git(root, "worktree", "list", "--porcelain").strip().split("\n\n"):
        entry = dict(line.partition(" ")[::2] for line in block.splitlines())
        if entry.get("worktree"):
            worktrees.append(entry)
    log = git(root, "log", "-30", "--format=%h%x09%an%x09%ar%x09%s") if branches else ""
    upstream, ahead, behind = "", 0, 0
    try:
        upstream = git(root, "rev-parse", "--abbrev-ref", "@{upstream}").strip()
        ahead, behind = map(int, git(root, "rev-list", "--left-right", "--count", "HEAD...@{upstream}").split())
    except WorkbenchError:
        pass
    return {"root": str(root), "branch": branch, "branches": branches, "files": rows, "log": log,
            "upstream": upstream, "ahead": ahead, "behind": behind, "worktrees": worktrees,
            "remotes": git(root, "remote").splitlines(), "stashes": git(root, "stash", "list").splitlines()}


def endpoint(value: Any) -> str:
    require(isinstance(value, str), "An endpoint must be a URL.")
    try:
        parsed = urlsplit(value)
        require(parsed.scheme in ("http", "https") and parsed.hostname and not parsed.username
                and not parsed.password and not parsed.query and not parsed.fragment,
                "Use an http(s) endpoint without credentials, query parameters or fragments.")
        require(parsed.scheme == "https" or parsed.hostname in ("127.0.0.1", "localhost", "::1"),
                "Remote endpoints must use HTTPS. HTTP is allowed only on loopback.")
    except ValueError:
        raise WorkbenchError("Invalid endpoint URL.") from None
    return value.rstrip("/")


def parse_mcp(command: str, pairs: str) -> tuple[list[str], dict[str, str]]:
    try:
        argv, entries = shlex.split(command), shlex.split(pairs)
    except ValueError as exc:
        raise WorkbenchError(f"Check the quotes: {exc}") from None
    require(all("=" in item and item.split("=", 1)[0] for item in entries), "Use NAME=VALUE for each entry.")
    return argv, dict(item.split("=", 1) for item in entries)


def scripts(project: str | None) -> list[dict]:
    """The person's own commands for a project (Run in the header), from their config.json, never from the
    repository: opening a folder runs nothing from it."""
    saved = session.load_settings().get("project_scripts")
    items = saved.get(project) if project and isinstance(saved, dict) else None
    return [i for i in items if isinstance(i, dict)] if isinstance(items, list) else []


def save_scripts(project: str, items: Any) -> list[dict]:
    require(isinstance(items, list) and len(items) <= 30, "Save up to 30 scripts.")
    clean = []
    for item in items:
        require(isinstance(item, dict), "Invalid script.")
        name, command = str(item.get("name") or "").strip(), str(item.get("command") or "").strip()
        require(name and command and len(name) <= 60 and len(command) <= 4000 and "\n" not in command,
                "Each script needs a name (up to 60 characters) and one command line.")
        clean.append({"name": name, "command": command, "setup": bool(item.get("setup"))})
    saved = session.load_settings().get("project_scripts")
    saved = dict(saved) if isinstance(saved, dict) else {}
    if clean:
        saved[project] = clean
    else:
        saved.pop(project, None)
    session.save_setting("project_scripts", saved)
    return clean


ADVANCED = {"provider", "model", "api_base", "api_key_env", "auth", "reasoning_effort", "gateway",
            "request_extra", "bash_timeout_s", "retry_budget_s", "shell_environment_policy", "request_max_retries",
            "stream_max_retries", "unbounded_connection_retries", "stream_idle_timeout_ms", "compaction",
            "context_window", "max_output_tokens", "model_options", "service_tier",
            "prompt_mode", "spider_preset", "effective_context_pct", "cache_ttl",
            "prebuffer_budget_tokens", "keep_reasoning_items", "kv_slot_persistence", "loop_guard",
            "auto_vctx_offload", "resource_guard", "resource_warn_pct", "resource_critical_pct",
            "resource_vram_warn_pct", "resource_vram_critical_pct", "resource_debounce_ticks",
            "subprocess_max_ram_mb"}


def validate_advanced(values: dict) -> None:
    for key, value in values.items():
        if value is None:
            continue
        if key == "compaction":
            from freehand.runtime.compaction import validate
            validate(value)
        elif key == "api_base":
            endpoint(value)
        elif key == "gateway":
            require(isinstance(value, dict)
                    and set(value) <= {"api_base", "api_key_env", "accounts", "anthropic_api_base"},
                    "Gateway uses api_base, api_key_env, accounts and optional anthropic_api_base.")
            endpoint(value.get("api_base"))
            if "anthropic_api_base" in value:
                endpoint(value["anthropic_api_base"])
            accounts = value.get("accounts", {})
            require(isinstance(accounts, dict) and len(accounts) <= 100
                    and all(isinstance(k, str) and isinstance(v, str) for k, v in accounts.items()),
                    "Gateway accounts must map model prefixes to account names.")
            key_env = value.get("api_key_env", "OPENAI_API_KEY")
            require(isinstance(key_env, str) and re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", key_env),
                    "Choose the environment variable containing the gateway key.")
        elif key == "provider":
            from freehand.runtime import providers
            require(value in providers.PROVIDERS, "Unknown provider.")
        elif key == "auth":
            require(value in ("auto", "chatgpt", "api_key", "google", "none"), "Unknown authentication method.")
        elif key == "api_key_env":
            require(isinstance(value, str) and re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*", value),
                    "Choose the environment variable containing the API key.")
        elif key == "service_tier":
            require(isinstance(value, str) and 0 < len(value) <= 100 and not any(c.isspace() for c in value),
                    "Service tier must be a nonempty name, or null to leave it unspecified.")
        elif key in ("context_window", "max_output_tokens"):
            require(type(value) is int and 1 <= value <= 100_000_000, f"Invalid {key} token limit.")
        elif key == "model_options":
            require(isinstance(value, dict) and len(value) <= 200, "Model options must be an object of model IDs.")
            allowed = {"context_window", "max_output_tokens", "reasoning_effort", "request_extra", "service_tier"}
            for model, options in value.items():
                require(isinstance(model, str) and 0 < len(model) <= 1000 and isinstance(options, dict)
                        and set(options) <= allowed, "Invalid model options.")
                validate_advanced(options)
        elif key in ("request_extra", "shell_environment_policy"):
            require(isinstance(value, dict), f"{key} must be a JSON object.")
        elif key in ("bash_timeout_s", "retry_budget_s"):
            require(type(value) in (int, float) and 1 <= value <= 86400, f"{key} must be 1–86400 seconds.")
        elif key in ("request_max_retries", "stream_max_retries"):
            require(type(value) is int and 0 <= value <= 100, f"{key} must be 0–100 retries.")
        elif key == "stream_idle_timeout_ms":
            require(type(value) is int and 1 <= value <= 86400000, f"{key} must be 1–86400000 milliseconds.")
        elif key == "unbounded_connection_retries":
            require(type(value) is bool, f"{key} must be true or false.")
        else:
            require(isinstance(value, str) and len(value) <= 1000, f"Invalid {key}.")


def locked(path: Path) -> bool:
    try:
        from freehand import filelock
        with (path / ".state" / "session.lock").open("r") as stream:
            try:
                if filelock.lock_file(stream, exclusive=False, blocking=False):
                    filelock.unlock_file(stream)
            except BlockingIOError:
                return True
    except OSError:
        pass
    return False


class Workbench:
    def __init__(self, hub: Any) -> None:
        self.hub = hub
        auth.home().mkdir(parents=True, exist_ok=True, mode=0o700)
        self.started = time.time()
        self.terminals: dict[str, Terminal] = {}
        self.lock = threading.RLock()

    def context(self, data: dict) -> tuple[Any, Path]:
        sid = data.get("session")
        require(isinstance(sid, str) and sid, "Open or create a conversation first.", 409)
        c = self.hub.controller(sid)
        cwd = Path(c.agent.cfg.get("workdir") or c.cwd).resolve()
        require(cwd.is_dir(),
          "The working folder is missing. Restore it or start a conversation in another folder.", 409)
        return c, cwd

    def place(self, data: dict) -> tuple[Any, Path, str | None]:
        """A conversation's folder and project, or, before there is a conversation, a project of the sidebar."""
        if data.get("session"):
            c, cwd = self.context(data)
            return c, cwd, session.project_path(session.info(c.dir))
        raw = data.get("folder")
        require(isinstance(raw, str) and raw, "Choose a project first.", 409)
        folder = Path(raw).expanduser().resolve()
        listed = {str(Path(p["path"]).resolve()) for p in self.hub.projects(self.hub.cwd, limit=10**6)}
        require(str(folder) in listed and folder.is_dir(), "That folder is not a project of the sidebar.", 404)
        return None, folder, str(folder)

    def idle_folder(self, cwd: Path, terminals: bool = False) -> None:
        if terminals:
            require(not any(Path(t.cwd) == cwd.resolve() and t.process.poll() is None
                            for t in list(self.terminals.values())),
                    "Close terminals in this working folder before moving or removing it.", 409)
        for c in list(self.hub.controllers.values()):
            if Path(c.agent.cfg.get("workdir") or c.cwd).resolve() == cwd.resolve():
                c.idle()
        for record in all_records():
            if Path(record.get("cwd") or "/").resolve() == cwd.resolve():
                require(not locked(record["path"]), "A session is working in this folder.", 409)

    def get(self, action: str, data: dict) -> dict:
        if action == "connections":
            from freehand import connections
            return connections.overview()
        if action == "state":
            return workbench_state.read()
        if action == "health":
            from freehand.runtime import native_core as _native_core
            return {"version": __version__, "pid": os.getpid(), "started": self.started,
                    "busy": self.hub.busy(), "build": self.hub.build, "home": str(auth.home()),
                    "git": bool(shutil.which("git")), "disk_free": shutil.disk_usage(auth.home()).free,
                    "ui_bytes": workbench_state.size(), "terminals": len(self.terminals),
                    "core_engine": _native_core.engine_name(),
                    "config_ok": self.config_problem() is None, "config_error": self.config_problem()}
        if action == "trash":
            return {"items": [{"id": s["id"], "title": s.get("title"), "cwd": s.get("cwd"),
                               "updated": s.get("updated")} for s in all_records(True)]}
        if action == "workspaces":
            records = all_records() + all_records(True)
            rows = []
            for path in sorted((auth.home() / "workspaces").glob("*")):
                if not path.is_dir() or path.is_symlink():
                    continue
                size, count, cut = inventory(path)
                owners = [{"id": s["id"], "title": s.get("title"), "trash": s["trash"]} for s in records
                          if Path(s.get("cwd") or "/").resolve() == path.resolve()]
                rows.append({"id": path.name, "path": str(path), "bytes": size, "files": count,
                             "partial": cut, "owners": owners})
            return {"items": rows, "free": shutil.disk_usage(auth.home()).free}
        if action in ("usage", "tasks"):
            from freehand import ui                 # here, not at the top: ui is heavy and imports half the package
            import math
            rows = []
            seen = json.loads(workbench_state.read().get("freehand.seen", "{}"))
            for s in self.hub.listed_sessions():
                row = self.hub.row(s)
                meta = s.get("meta") or {}
                row["busy"] = row["busy"] or locked(s["path"])
                ended = read_json(s["path"] / ".state" / "workbench.json")
                outcome = ended.get("outcome")
                state = outcome or meta.get("status", "")
                if not row["busy"] and meta.get("status") == "running":
                    state = "interrupted"
                config = read_json(s["path"] / "config.json")
                service = ui.service_text(config, str(meta.get("auth") or ""))
                raw_cost = meta.get("cost_usd", 0)
                safe_cost = (float(raw_cost) if isinstance(raw_cost, (int, float)) and not isinstance(raw_cost, bool)
                             and math.isfinite(float(raw_cost)) and float(raw_cost) >= 0 else 0.0)
                raw_in = meta.get("input_tokens", 0)
                raw_out = meta.get("output_tokens", 0)
                raw_cached = meta.get("cached_tokens", 0)
                raw_write = meta.get("cache_write_tokens", 0)
                raw_saved = meta.get("cache_saved_usd", 0.0)
                safe_in = max(0, int(raw_in)) if isinstance(raw_in, (int, float)) and not isinstance(raw_in, bool) else 0
                safe_out = max(0, int(raw_out)) if isinstance(raw_out, (int, float)) and not isinstance(raw_out, bool) else 0
                safe_cached = max(0, int(raw_cached)) if isinstance(raw_cached, (int, float)) and not isinstance(raw_cached, bool) else 0
                safe_write = max(0, int(raw_write)) if isinstance(raw_write, (int, float)) and not isinstance(raw_write, bool) else 0
                safe_saved = (float(raw_saved) if isinstance(raw_saved, (int, float)) and not isinstance(raw_saved, bool)
                              and math.isfinite(float(raw_saved)) and float(raw_saved) >= 0 else 0.0)
                from freehand.runtime import native_core as _native_core
                validated = _native_core.validate_usage_sample_native(
                    input_tokens=safe_in,
                    output_tokens=safe_out,
                    cost_microdollars=round(safe_cost * 1e6),
                    window_used_tenths=0,
                    window_minutes=0,
                )
                if validated is not None:
                    safe_in = validated["input_tokens"]
                    safe_out = validated["output_tokens"]
                    safe_cost = round(validated["cost_microdollars"] / 1e6, 6)
                raw_summary = ended.get("summary") or "" if outcome == state else ""
                clean_summary = _native_core.sanitize_usage_note_native(raw_summary, 300) if raw_summary else ""
                if clean_summary is None:
                    clean_summary = limits.sanitize_detail(raw_summary, 300)
                row.update({"updated": s["updated"], "cost": safe_cost,
                            "cost_known": meta.get("cost_known", True), "model": config.get("model", ""),
                            # a plan is not billed by the token: its cost is what the same use would cost by key
                            "service": service, "plan": service in ui.PLAN_SERVICES,
                            "input": safe_in, "output": safe_out, "cached": safe_cached,
                            "cache_write": safe_write, "cache_saved_usd": round(safe_saved, 6),
                            "status": state, "seen": seen.get(s["id"], 0),
                            "summary": clean_summary})
                c = self.hub.controllers.get(s["id"])
                if row["busy"]:                         # for Activity: since when, and what it is at now
                    live = (c.agent.meta if c else None) or meta
                    row.update({"since": (c and (c.asked_at or c.elsewhere_since)) or s.get("asked") or s["updated"],
                                "doing": c.doing if c and c.busy else None,
                                "steps": live.get("model_calls", 0), "commands": live.get("bash_calls", 0)})
                rows.append(row)
            return {"items": rows, "synced_at": time.time(),
              "note": "Local session estimates, not a provider bill or remaining subscription quota."}
        if action == "context-breakdown":
            c, _ = self.context(data)
            return c.context()
        if action == "context-preview":
            from freehand.runtime import (
                agent as _agent_mod,
                c99_profiler as _c99_profiler,
                flash_io as _flash_io,
                native_core as _native_core,
                vctx_presets as _vctx_presets,
            )
            settings = session.read_settings()
            cfg = {**_agent_mod.DEFAULT_CONFIG, **settings}
            if isinstance(data.get("model"), str) and data["model"].strip():
                cfg["model"] = data["model"].strip()
            prompt_mode = str(cfg.get("prompt_mode") or "agentic_full").strip().lower()
            if prompt_mode == "direct_chat":
                prompt_text = (
                    "You are a concise, accurate coding assistant. "
                    "Return clean, complete, runnable code directly.\n"
                )
                tool_defs: list[dict[str, Any]] = []
            elif prompt_mode == "compact_agent":
                prompt_text = (
                    "You are a coding agent with one bash tool. "
                    "Inspect only what you need, write clean code, verify with one command, and reply concisely.\n"
                )
                tool_defs = _agent_mod.tool_specs()
            else:
                prompt_text = session.PROMPT.read_text(encoding="utf-8") if session.PROMPT.is_file() else ""
                tool_defs = _agent_mod.tool_specs()
            system_tokens = round(len(prompt_text) / 4) if prompt_text else 0
            tool_schema_tokens = round(len(json.dumps(tool_defs)) / 4) if tool_defs else 0
            used_tokens = system_tokens + tool_schema_tokens
            window = session.resolve_context_window(cfg)
            comp = cfg.get("compaction") or {}
            reserve_tokens = int(comp.get("reserve_tokens") or 16384)
            raw_cap = int(cfg.get("effective_context_pct") or 100)
            effective_cap_pct = raw_cap if raw_cap in (25, 40, 50, 100) else 100
            budget = _native_core.compute_context_budget_native(
                system_tokens=system_tokens,
                messages_tokens=0,
                tool_calls_tokens=tool_schema_tokens,
                tool_outputs_tokens=0,
                reasoning_tokens=0,
                window_tokens=int(window) if window else 0,
                reserve_tokens=reserve_tokens,
                effective_cap_percent=effective_cap_pct,
            )
            free_tokens = max(0, int(window) - used_tokens) if window else 0
            used_percent = (
                float(budget["used_percent"]) if budget is not None
                else (round(min(100.0, (used_tokens * 100.0) / float(window)), 1) if window else 0.0)
            )
            effective_window = (
                int(budget["effective_window_tokens"]) if budget is not None
                else ((int(window) * effective_cap_pct) // 100 if window else 0)
            )
            effective_used = (
                float(budget["effective_used_percent"]) if budget is not None
                else (round(min(100.0, (used_tokens * 100.0) / float(effective_window)), 1) if effective_window else 0.0)
            )
            from freehand.runtime import (
                compaction as _comp_mod,
                resource_guard as _rg_mod,
            )
            comp_cfg = _comp_mod.settings(cfg)
            _, ram_total_b = _rg_mod.probe_system_memory()
            _, vram_total_b = _rg_mod.probe_gpu_vram()
            calibration = _native_core.calibrate_auto_profile_native(
                window_tokens=int(window) if window else 0,
                effective_cap_percent=effective_cap_pct,
                explicit_l1_budget=int(cfg.get("prebuffer_budget_tokens") or 0),
                requested_threshold=int(comp_cfg.get("threshold_tokens") or 0),
                requested_reserve=int(comp_cfg.get("reserve_tokens") or 0),
                requested_keep_recent=int(comp_cfg.get("keep_recent_tokens") or 0),
                ram_total_bytes=int(ram_total_b or 0),
                vram_total_bytes=int(vram_total_b or 0),
                is_compact_model=_vctx_presets.is_compact_model_name(
                    str(cfg.get("model") or ""), int(window) if window else 0
                ),
            )
            return {
                "preview": True,
                "items": [],
                "tokens": used_tokens,
                "window": window or None,
                "breakdown": {
                    "preview": True,
                    "system_tokens": system_tokens,
                    "messages_tokens": 0,
                    "tool_calls_tokens": tool_schema_tokens,
                    "tool_outputs_tokens": 0,
                    "reasoning_tokens": 0,
                    "images_count": 0,
                    "used_tokens": used_tokens,
                    "window_tokens": int(window) if window else 0,
                    "reserve_tokens": reserve_tokens,
                    "free_tokens": free_tokens,
                    "used_percent": used_percent,
                    "effective_cap_pct": effective_cap_pct,
                    "effective_window_tokens": effective_window,
                    "effective_used_percent": effective_used,
                    "noise_ratio_pct": float(budget["noise_ratio_pct"]) if budget is not None else 0.0,
                    "rot_risk_level": str(budget["rot_risk_level"]) if budget is not None else "clean",
                    "preserve_thinking": bool(cfg.get("keep_reasoning_items", True)),
                    "auto_vctx_offload": bool(cfg.get("auto_vctx_offload", False)),
                    "cache_ttl": str(cfg.get("cache_ttl") or "5m"),
                    "prompt_mode": prompt_mode,
                    "spider_preset": _vctx_presets.normalize_spider_preset(cfg.get("spider_preset")),
                    "prebuffer_budget_tokens": int(cfg.get("prebuffer_budget_tokens") or 0),
                    "core_engine": _native_core.engine_name(),
                    "core_abi_version": _native_core.native_abi_version(),
                    "calibration": calibration,
                    "flash_io": _flash_io.flash_io_status_snapshot(),
                    "c99_profiler": _c99_profiler.profiler_snapshot(),
                    "offline_stack_bytes": 0,
                    "ssd_bridge": {"block_count": 0, "index_bytes": 0, "data_bytes": 0,
                                   "staged_count": 0, "archived_count": 0, "blocks": []},
                    "vctx": {
                        "page_count": 0,
                        "virtual_tokens": 0,
                        "l1_gpu_pages": 0,
                        "l3_ssd_pages": 0,
                        "spider_links": 0,
                        "sync_epoch": 0,
                        "index_bytes": 0,
                        "data_bytes": 0,
                        **{
                            k: v for k, v in _vctx_presets.resolve_spider_preset(
                                str(cfg.get("model") or ""),
                                preset_override=cfg.get("spider_preset"),
                                physical_window_tokens=int(window) if window else 0,
                                explicit_l1_budget=int(cfg.get("prebuffer_budget_tokens") or 0),
                                effective_context_pct=effective_cap_pct,
                            ).items()
                            if k in ("effective_preset", "hardware_tier", "l1_budget_tokens", "min_reliability_pct", "max_hops")
                        },
                        "spider_preset": _vctx_presets.normalize_spider_preset(cfg.get("spider_preset")),
                        "health": _native_core.vctx_health_status_native(),
                        "flash_io": _flash_io.flash_io_status_snapshot(),
                    },
                    "item_count": 0,
                    "stack_depth": 1,
                    "cached_tokens": 0,
                    "cache_write_tokens": 0,
                    "cache_state": "cold",
                    "ttl_remaining_s": 0,
                    "cache_hit_pct": 0.0,
                    "cache_saved_usd": 0.0,
                },
            }
        if action == "ssd-bridge":
            c, _ = self.context(data)
            return c.ssd_bridge_overview()
        if action == "vctx-spider":
            c, _ = self.context(data)
            query = str(data.get("query") or "")
            preset = str(data.get("preset") or "") or None
            budget = int(data.get("budget_tokens") or 0)
            min_rel = float(data["min_reliability_pct"]) if data.get("min_reliability_pct") not in (None, "", "0") else None
            hops = int(data["max_hops"]) if data.get("max_hops") not in (None, "", "-1") else None
            sym_w = float(data["symbol_weight_pct"]) if data.get("symbol_weight_pct") not in (None, "", "-1") else None
            return c.vctx_spider_overview(
                query=query,
                preset_override=preset,
                budget_tokens=budget,
                min_reliability_pct=min_rel,
                max_hops=hops,
                symbol_weight_pct=sym_w,
            )
        if action == "vctx-verify":
            c, _ = self.context(data)
            return c.verify_vctx_integrity()
        if action == "logs":
            c, _ = self.context(data)
            raw_levels = str(data.get("levels") or "").strip()
            levels = [lv.strip().upper() for lv in raw_levels.split(",") if lv.strip()] if raw_levels else None
            subsys = str(data.get("subsys") or "").strip()
            query = str(data.get("q") or "").strip()[:200]
            try:
                limit = int(data.get("limit") or 300)
            except (TypeError, ValueError):
                limit = 300
            return c.logs(levels=levels, subsys=subsys, query=query, limit=limit)
        if action == "logs-export":
            c, _ = self.context(data)
            fmt = str(data.get("format") or "jsonl").strip().lower()
            return c.export_logs(fmt=fmt)
        if action == "resource-status":
            from freehand.runtime import resource_guard as _rg
            settings = session.load_settings()
            cfg_src: dict[str, Any] = dict(settings)
            trace: list[dict] = []
            if data.get("session"):
                try:
                    c, _ = self.context(data)
                    cfg_src = dict(c.agent.cfg)
                    trace = _rg.read_resource_trace(c.agent.log_dir, limit=60)
                except WorkbenchError:
                    trace = []
            ram_u, ram_t, com_u, com_t = _rg.probe_system_memory_full()
            vram_u, vram_t = _rg.probe_gpu_vram(min_interval_s=0.5)
            rep = _rg.evaluate_resource_guard(
                ram_used_bytes=ram_u, ram_total_bytes=ram_t,
                vram_used_bytes=vram_u, vram_total_bytes=vram_t,
                commit_used_bytes=com_u, commit_total_bytes=com_t,
                ram_warn_pct=float(cfg_src.get("resource_warn_pct") or 0.0),
                ram_critical_pct=float(cfg_src.get("resource_critical_pct") or 0.0),
                vram_warn_pct=float(cfg_src.get("resource_vram_warn_pct") or 0.0),
                vram_critical_pct=float(cfg_src.get("resource_vram_critical_pct") or 0.0),
                debounce_ticks=int(cfg_src.get("resource_debounce_ticks") or 0),
            )
            cfg_out = {
                "resource_guard": bool(cfg_src.get("resource_guard", True)),
                "resource_warn_pct": float(cfg_src.get("resource_warn_pct") or 0),
                "resource_critical_pct": float(cfg_src.get("resource_critical_pct") or 0),
                "resource_vram_warn_pct": float(cfg_src.get("resource_vram_warn_pct") or 0),
                "resource_vram_critical_pct": float(cfg_src.get("resource_vram_critical_pct") or 0),
                "resource_debounce_ticks": int(cfg_src.get("resource_debounce_ticks") or 0),
                "resource_toast_enabled": bool(cfg_src.get("resource_toast_enabled", True)),
                "resource_toast_max_count": max(1, min(100, int(cfg_src.get("resource_toast_max_count") or 1))),
                "resource_toast_window": (
                    str(cfg_src.get("resource_toast_window") or "hour")
                    if str(cfg_src.get("resource_toast_window") or "hour") in ("second", "minute", "hour", "8hours")
                    else "hour"
                ),
            }
            return {"status": rep, "config": cfg_out, "trace": trace}
        if action == "limits":
            rows = []
            for cred in self.hub.credentials():      # a service nothing can report on has no row: none is made up
                found = limits.read(cred["id"], data.get("fresh") == "1") if cred["present"] else None
                if found:
                    rows.append({"id": cred["id"], "name": cred["name"], **found})
            return {"items": rows}
        if action == "model-metadata":
            model = data.get("model", "")
            require(isinstance(model, str) and len(model) <= 500, "Invalid model ID.")
            return {"model": model, "metadata": session.model_metadata(model)}
        if action == "advanced":
            from freehand.runtime import vctx_presets as _vctx_presets
            settings = session.read_settings()
            # Arbitrary request bodies may contain credentials. Only the routing/knob allowlist is returned.
            return {"values": {k: v for k, v in settings.items() if k in ADVANCED},
                    "defaults": {"models": session.DEFAULT_MODELS,
                                 "reasoning_effort": session.DEFAULT_CONFIG["reasoning_effort"]},
                    "model_templates": _vctx_presets.MODEL_SIZE_TEMPLATES,
                    "providers": ["openai-responses", "openai-chat", "anthropic", "copilot"]}
        if action == "skills":
            root = auth.home() / "skills"
            rows = []
            for path in sorted(root.glob("*/SKILL.md")):
                if path.is_symlink() or path.parent.is_symlink() or path.stat().st_size > 1_000_000:
                    continue
                rows.append({"name": path.parent.name, "text": path.read_text(encoding="utf-8"), "path": str(path)})
            return {"items": rows}
        if action in ("git-summary", "scripts"):
            _, cwd, project = self.place(data)
            if action == "scripts":
                return {"items": scripts(project), "project": project}
            from freehand import gitflow
            return gitflow.summary(cwd, pr=data.get("pr") != "0")
        c, cwd = self.context(data)
        if action == "files":
            base = c.dir if data.get("root") == "session" else cwd
            folder = inside(base, data.get("path") or ".")
            require(folder.is_dir(), "Select a directory.")
            rows = []
            for path in sorted(folder.iterdir(), key=lambda p: (not p.is_dir(), p.name.lower())):
                if len(rows) >= 2000:
                    break
                if path.name == ".git" or not (path.resolve() == base or base in path.resolve().parents):
                    continue
                try:
                    stat = path.stat()
                    rows.append({"name": path.name, "path": str(path), "directory": path.is_dir(),
                                 "bytes": stat.st_size, "modified": stat.st_mtime, "symlink": path.is_symlink()})
                except OSError:
                    pass
            return {"root": str(base), "folder": str(folder), "items": rows, "cut": len(rows) == 2000}
        if action == "git":
            return git_status(cwd)
        if action == "git-commit":
            revision = data.get("commit", "")
            require(isinstance(revision, str) and re.fullmatch(r"[a-fA-F0-9]{4,64}", revision), "Invalid commit ID.")
            patch = git(git_root(cwd), "show", "--no-ext-diff", "--no-textconv", "--no-color", revision, "--")
            return {"patch": patch[:400_000], "cut": len(patch) > 400_000}
        if action == "git-diff":
            root = git_root(cwd)
            path = str(inside(root, data.get("path") or ".", exists=False).relative_to(root))
            staged = data.get("staged") == "1"
            if data.get("untracked") == "1":
                file = inside(root, path)
                require(file.is_file() and file.stat().st_size <= 1_000_000,
                  "This file is too large to show as a diff.")
                try:
                    patch = "\n".join("+" + line for line in file.read_text(encoding="utf-8").splitlines())
                except UnicodeError:
                    patch = "Binary file. Open the file preview instead."
            else:
                patch = git(root, "diff", "--no-ext-diff", "--no-textconv", "--no-color",
                            *(["--cached"] if staged else []), "--", path)
            return {"patch": patch[:400_000], "cut": len(patch) > 400_000, "path": path}
        if action == "terminals":
            return {"items": [t.read(int(data.get("after") or 0)) for t in self.terminals.values()
                              if t.owner == c.dir.name and (not data.get("id") or data["id"] == t.id)]}
        if action == "csv":
            path = inside(cwd, data.get("path", ""))
            require(path.is_file() and path.stat().st_size <= 2_000_000, "CSV preview is limited to 2 MB.")
            try:
                text = path.read_text(encoding="utf-8-sig")
            except UnicodeError:
                raise WorkbenchError("CSV must be UTF-8 encoded.") from None
            delimiter = "\t" if path.suffix.lower() == ".tsv" else ","
            rows = []
            for row in csv.reader(io.StringIO(text), delimiter=delimiter):
                rows.append(row[:100])
                if len(rows) > 1000:
                    break
            return {"rows": rows[:1000], "cut": len(rows) > 1000, "path": str(path)}
        raise WorkbenchError("Not found.", 404)

    @staticmethod
    def config_problem() -> str | None:
        try:
            session.read_settings()
        except session.SettingsError as exc:
            return str(exc)
        return None

    def post(self, action: str, data: dict) -> dict:
        if action in ("state", "endpoint-key", "advanced", "connection", "connection-models", "limits-install"):
            return self._post(action, data)
        with self.lock:
            return self._post(action, data)

    def _post(self, action: str, data: dict) -> dict:
        if action in ("connection", "connection-models"):
            from freehand import connections
            if action == "connection-models":
                return connections.models(data, self.hub.cwd)
            return connections.mutate(data)
        if action == "limits-install":           # minutes of npm: not under the lock the other actions share
            require(data.get("confirm") is True, "Confirm the installation first.")
            return limits.install(str(data.get("service") or ""))
        if action == "state":
            return workbench_state.patch(data.get("changes"), data.get("client", ""), data.get("seq", 0))
        if action == "restore":
            name = data.get("id")
            require(isinstance(name, str) and re.fullmatch(r"[A-Za-z0-9_.-]+", name), "Invalid trash entry.")
            source = inside(auth.home() / "trash", name)
            require(source.is_dir() and (source / "session.json").is_file(), "Not a session.")
            target = session.sessions_dir() / name
            require(not target.exists(), "A session already has this name; nothing was overwritten.", 409)
            shutil.move(str(source), str(target))
            return {"id": name}
        if action == "cleanup":
            root = auth.home() / "workspaces"
            path = inside(root, data.get("id", ""))
            require(path.parent == root.resolve() and path.is_dir(), "Select a workspace.")
            require(data.get("confirm") == path.name, "Type the workspace ID to confirm removal.")
            refs = [s for s in all_records() + all_records(True)
                    if Path(s.get("cwd") or "/").resolve() == path.resolve()]
            require(not refs,
              "This workspace is still owned by sessions (including Trash). Restore or remove them first.",
                    409)
            self.idle_folder(path, terminals=True)
            shutil.rmtree(path)
            return {"ok": True}
        if action == "purge":
            name = data.get("id")
            require(isinstance(name, str) and re.fullmatch(r"[A-Za-z0-9_.-]+", name), "Invalid trash entry.")
            require(data.get("confirm") == name, "Type the session ID to permanently delete it.")
            path = inside(auth.home() / "trash", name)
            require((path / "session.json").is_file(), "Not a session.")
            shutil.rmtree(path)
            return {"ok": True}
        if action == "endpoint-key":
            from freehand import connections
            name, key = data.get("name"), data.get("key")
            require(isinstance(name, str) and re.fullmatch(r"[A-Z_][A-Z0-9_]{0,100}", name),
                    "Use an uppercase environment-variable name, such as CUSTOM_API_KEY.")
            cleaned = connections.validate_api_key(key) if key is not None else None
            auth.Store().set_api_key(name, cleaned)
            return {"ok": True}
        if action == "advanced":
            values = data.get("values")
            require(isinstance(values, dict) and not (set(values) - ADVANCED), "Unknown advanced setting.")
            require(len(json.dumps(values)) <= 100_000, "Settings are too large.")
            validate_advanced(values)
            with session._settings_lock():
                settings = session.read_settings()
                for key, value in values.items():
                    if value is None:
                        settings.pop(key, None)
                    else:
                        settings[key] = value
                session.sync_connection(settings)
                session.write_settings(settings)
            return {"ok": True}
        if action == "skill":
            name = data.get("name", "")
            require(isinstance(name, str) and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]{0,80}", name),
                    "Use letters, numbers, dots, underscores or dashes for the skill name.")
            root = auth.home() / "skills"
            path = inside(root, name, exists=False)
            require(path.parent == root.resolve() and not path.is_symlink(), "Invalid skill folder.")
            target = path / "SKILL.md"
            require(not target.is_symlink(), "A linked skill cannot be edited here.")
            if data.get("remove"):
                require(data.get("confirm") is True, "Confirm removal.")
                target.unlink()
            else:
                text = data.get("text")
                require(isinstance(text, str) and 0 < len(text.encode()) <= 1_000_000,
                  "Skill text is empty or too large.")
                require(not target.exists() or data.get("replace") is True,
                  "This skill exists. Confirm replacement.", 409)
                path.mkdir(parents=True, exist_ok=True)
                temp = path / ".SKILL.md.tmp"
                temp.write_text(text, encoding="utf-8")
                os.replace(temp, target)
            return {"ok": True}
        if action == "repair-config":
            require(data.get("confirm") is True and self.config_problem(), "Only an invalid config can be reset here.")
            path = session.settings_path()
            backup = path.with_name(f"config.recovery-{time.time_ns()}.json")
            path.rename(backup)
            session.write_settings({})
            return {"backup": str(backup)}
        if action == "scripts":
            _, _, project = self.place(data)
            require(project, "Project scripts belong to a project; this conversation has none.", 409)
            return {"items": save_scripts(project, data.get("items"))}
        if action == "context-defaults":
            key = str(data.get("key") or "")
            value = data.get("value")
            if key == "prompt_mode":
                require(value in ("agentic_full", "compact_agent", "direct_chat"),
                        "prompt_mode must be 'agentic_full', 'compact_agent', or 'direct_chat'.")
            elif key == "spider_preset":
                require(value in ("auto", "strict", "balanced", "deep"),
                        "spider_preset must be 'auto', 'strict', 'balanced', or 'deep'.")
            elif key == "effective_context_pct":
                require(type(value) is int and value in (25, 40, 50, 100),
                        "effective_context_pct must be 25, 40, 50, or 100.")
            elif key == "cache_ttl":
                require(value in ("5m", "1h"), "cache_ttl must be '5m' or '1h'.")
            elif key == "prebuffer_budget_tokens":
                require(type(value) is int and (value == 0 or 512 <= value <= 2_000_000),
                        "prebuffer_budget_tokens must be 0 (Auto) or 512..2000000.")
            elif key in ("keep_reasoning_items", "auto_vctx_offload", "resource_guard"):
                require(type(value) is bool, f"{key} must be true or false.")
            else:
                raise WorkbenchError("Unsupported context default setting.")
            session.save_setting(key, value)
            if data.get("session"):
                from freehand.control import ControlError
                try:
                    c, _ = self.context(data)
                    c.configure(key, value)
                except (WorkbenchError, ControlError):
                    pass
            return {"ok": True, "key": key, "value": value}
        if action == "auto-calibrate-context":
            from freehand.control import ControlError
            from freehand.runtime import (
                compaction as _comp_mod,
                native_core as _native_core,
                resource_guard as _rg_mod,
                vctx_presets as _vctx_presets,
            )
            cfg = session.load_settings()
            ctrl = None
            if data.get("session"):
                try:
                    ctrl, _ = self.context(data)
                    cfg = dict(ctrl.agent.cfg)
                except (WorkbenchError, ControlError):
                    ctrl = None
            window = int(data.get("window_tokens") or session.resolve_context_window(cfg) or 0)
            req_cap = int(data.get("effective_context_pct") or 0)
            req_budget = int(data.get("prebuffer_budget_tokens") or 0)
            _, ram_total_b = _rg_mod.probe_system_memory()
            _, vram_total_b = _rg_mod.probe_gpu_vram()
            model_name = str(cfg.get("model") or "")
            calib = _native_core.calibrate_auto_profile_native(
                window_tokens=window,
                effective_cap_percent=req_cap,
                explicit_l1_budget=req_budget,
                requested_threshold=0,
                requested_reserve=0,
                requested_keep_recent=0,
                ram_total_bytes=int(ram_total_b or 0),
                vram_total_bytes=int(vram_total_b or 0),
                is_compact_model=_vctx_presets.is_compact_model_name(model_name, window),
            )
            if data.get("apply") is True:
                existing_comp = dict(cfg.get("compaction") or {}) if isinstance(cfg.get("compaction"), dict) else {}
                next_comp = {
                    "enabled": bool(data.get("enable_compaction", True)),
                    "threshold_tokens": None,
                    "reserve_tokens": int(calib["synced_reserve_tokens"]),
                    "keep_recent_tokens": int(calib["synced_keep_recent_tokens"]),
                }
                if isinstance(existing_comp.get("model_overrides"), dict):
                    next_comp["model_overrides"] = existing_comp["model_overrides"]
                _comp_mod.validate(next_comp)
                applied = {
                    "effective_context_pct": int(
                        req_cap if req_cap in (25, 40, 50, 100) else calib["recommended_effective_cap_pct"]
                    ),
                    "spider_preset": str(calib["recommended_spider_preset"]),
                    "prebuffer_budget_tokens": int(req_budget if req_budget > 0 else 0),
                    "auto_vctx_offload": True,
                    "keep_reasoning_items": True,
                    "resource_guard": True,
                    "resource_warn_pct": 0,
                    "resource_critical_pct": 0,
                    "resource_vram_warn_pct": 0,
                    "resource_vram_critical_pct": 0,
                    "resource_debounce_ticks": 0,
                    "compaction": next_comp,
                }
                for k, v in applied.items():
                    session.save_setting(k, v)
                if ctrl is not None:
                    for k, v in applied.items():
                        try:
                            ctrl.configure(k, v)
                        except ControlError:
                            pass
                return {"ok": True, "calibration": calib, "applied": applied}
            return {"ok": True, "calibration": calib}
        if action == "resource-config":
            updates: dict[str, Any] = {}
            if "resource_guard" in data:
                require(type(data["resource_guard"]) is bool, "resource_guard must be true or false.")
                updates["resource_guard"] = data["resource_guard"]
            for k in ("resource_warn_pct", "resource_critical_pct", "resource_vram_warn_pct",
                      "resource_vram_critical_pct"):
                if k in data:
                    val = float(data[k] or 0)
                    require(val == 0 or (50.0 <= val <= 99.5), f"{k} must be 0 (Auto) or 50..99.5.")
                    updates[k] = 0 if val == 0 else round(val, 1)
            # Enforce warn < stop safeguard when both thresholds are manually provided.
            if (updates.get("resource_warn_pct", 0) > 0 and updates.get("resource_critical_pct", 0) > 0
                    and updates["resource_warn_pct"] >= updates["resource_critical_pct"]):
                updates["resource_critical_pct"] = min(99.5, round(updates["resource_warn_pct"] + 1.0, 1))
                if updates["resource_warn_pct"] >= updates["resource_critical_pct"]:
                    updates["resource_warn_pct"] = round(updates["resource_critical_pct"] - 1.0, 1)
            if (updates.get("resource_vram_warn_pct", 0) > 0 and updates.get("resource_vram_critical_pct", 0) > 0
                    and updates["resource_vram_warn_pct"] >= updates["resource_vram_critical_pct"]):
                updates["resource_vram_critical_pct"] = min(99.5, round(updates["resource_vram_warn_pct"] + 1.0, 1))
                if updates["resource_vram_warn_pct"] >= updates["resource_vram_critical_pct"]:
                    updates["resource_vram_warn_pct"] = round(updates["resource_vram_critical_pct"] - 1.0, 1)
            if "resource_debounce_ticks" in data:
                deb = int(data["resource_debounce_ticks"] or 0)
                require(0 <= deb <= 15, "resource_debounce_ticks must be 0 (Auto) or 1..15.")
                updates["resource_debounce_ticks"] = deb
            if "resource_toast_enabled" in data:
                require(type(data["resource_toast_enabled"]) is bool, "resource_toast_enabled must be true or false.")
                updates["resource_toast_enabled"] = data["resource_toast_enabled"]
            if "resource_toast_max_count" in data:
                cnt = int(data["resource_toast_max_count"] or 1)
                require(1 <= cnt <= 100, "resource_toast_max_count must be between 1 and 100.")
                updates["resource_toast_max_count"] = cnt
            if "resource_toast_window" in data:
                win = str(data["resource_toast_window"] or "hour")
                require(win in ("second", "minute", "hour", "8hours"),
                        "resource_toast_window must be 'second', 'minute', 'hour', or '8hours'.")
                updates["resource_toast_window"] = win
            for k, v in updates.items():
                session.save_setting(k, v)
            if data.get("session"):
                from freehand.control import ControlError
                try:
                    c, _ = self.context(data)
                    for k, v in updates.items():
                        c.configure(k, v)
                except (WorkbenchError, ControlError):
                    pass
            return {"ok": True, "updated": updates}
        c, cwd = self.context(data)
        if action == "terminal":
            operation = data.get("action")
            if operation == "start":
                require(len(self.terminals) < 12,
                        "Close a terminal before opening another (maximum 12).", 409)
                command, name = data.get("command"), data.get("name")
                require(command is None or (isinstance(command, str) and len(command) <= 4000),
                        "A script is one command line of up to 4000 characters.")
                term = Terminal(cwd, c.dir.name)
                term.name = str(name)[:60] if isinstance(name, str) else ""
                self.terminals[term.id] = term
                if command:
                    term.write(command.strip() + "\r")
                return term.read()
            term = self.terminals.get(data.get("id"))
            require(term and term.owner == c.dir.name, "No such terminal in this session.", 404)
            if operation == "input":
                require(isinstance(data.get("text"), str), "Terminal input must be text.")
                term.write(data["text"])
            elif operation == "resize":
                term.resize(int(data.get("rows", 30)), int(data.get("cols", 100)))
            elif operation == "close":
                term.close()
                self.terminals.pop(term.id)
            else:
                raise WorkbenchError("Unknown terminal operation.")
            return {"ok": True}
        if action == "context-prune":
            require(data.get("confirm") is True, "Confirm pruning bulky tool outputs.")
            max_chars = int(data.get("max_chars") or 4000)
            keep_recent = int(data.get("keep_recent") or 4)
            return c.prune_tool_outputs(max_chars=max_chars, keep_recent=keep_recent)
        if action == "context-mask":
            require(data.get("confirm") is True, "Confirm masking historical observations.")
            keep_recent = int(data.get("keep_recent") or 6)
            min_chars = int(data.get("min_chars") or 400)
            return c.mask_observations(keep_recent=keep_recent, min_chars=min_chars)
        if action == "context-smart-reload":
            require(data.get("confirm") is True, "Confirm Smart Cold Reload from SSD stack.")
            focus = str(data.get("focus") or "")
            keep_recent = int(data.get("keep_recent") or 6)
            return c.smart_cold_reload(focus_query=focus, keep_recent=keep_recent)
        if action == "ssd-bridge-stage":
            require(data.get("confirm") is True, "Confirm staging selected blocks into the GPU Pre-Buffer Bridge.")
            focus = str(data.get("focus") or "")
            pinned = data.get("pinned_blocks") if isinstance(data.get("pinned_blocks"), list) else []
            budget = int(data.get("budget_tokens") or 0)
            keep_recent = int(data.get("keep_recent") or 4)
            return c.stage_prebuffer_bridge(
                focus_query=focus, pinned_blocks=pinned, budget_tokens=budget, keep_recent=keep_recent
            )
        if action == "ssd-bridge-restore":
            require(data.get("confirm") is True, "Confirm restoring archived SSD block into active context.")
            block_id = int(data.get("block_id") or 0)
            require(block_id >= 2, "Choose an archived block ID (>= 2) to restore.")
            return c.restore_ssd_block(block_id)
        if action == "vctx-spider-stage":
            require(data.get("confirm") is True, "Confirm staging the Maximum-Reliability Spider Path into L1.")
            focus = str(data.get("focus") or "")
            pinned = data.get("pinned_pages") if isinstance(data.get("pinned_pages"), list) else []
            budget = int(data.get("budget_tokens") or 0)
            preset = str(data.get("preset") or "") or None
            min_rel = float(data["min_reliability_pct"]) if data.get("min_reliability_pct") not in (None, "", 0) else None
            hops = int(data["max_hops"]) if data.get("max_hops") not in (None, "", -1) else None
            sym_w = float(data["symbol_weight_pct"]) if data.get("symbol_weight_pct") not in (None, "", -1) else None
            return c.stage_spider_bridge(
                focus_query=focus,
                pinned_pages=pinned,
                budget_tokens=budget,
                preset_override=preset,
                min_reliability_pct=min_rel,
                max_hops=hops,
                symbol_weight_pct=sym_w,
            )
        if action == "vctx-pagein":
            require(data.get("confirm") is True, "Confirm paging in virtual page verbatim from L3 SSD.")
            page_id = int(data.get("page_id") or 0)
            require(page_id >= 2, "Choose a virtual page ID (>= 2) to page in.")
            return c.page_in_virtual_page(page_id)
        if action == "context-handoff":
            focus = str(data.get("focus") or "")
            return {"markdown": c.handoff_brief(focus=focus)}
        if action == "open-folder":
            if sys.platform == "win32":
                os.startfile(str(cwd))
            else:
                run(cwd, ["/usr/bin/open", str(cwd)] if sys.platform == "darwin" else ["xdg-open", str(cwd)])
            return {"ok": True}
        if action == "editor":
            editor = data.get("editor") or "code"
            require(editor in ("code", "cursor", "windsurf", "zed"), "Choose a supported editor.")
            target = inside(cwd, data.get("path") or ".")
            line = int(data.get("line") or 1)
            args = [editor, str(target)]
            if target.is_file() and editor != "zed":
                args = [editor, "--goto", f"{target}:{max(1, line)}"]
            run(cwd, args)
            return {"ok": True}
        if action in ("save-as", "promote"):
            self.idle_folder(cwd)
            source = inside(cwd, data.get("path") or ".")
            raw = data.get("destination")
            require(isinstance(raw, str) and bool(raw.strip()) and Path(raw).expanduser().is_absolute(),
                    "Choose an absolute destination path.")
            target = Path(raw).expanduser().resolve()
            require(not target.exists(),
              "The destination already exists. Choose a new name; nothing was overwritten.", 409)
            require(target.parent.is_dir(), "The destination's parent folder does not exist.")
            require(target != source and source not in target.parents, "Choose a destination outside the source.")
            if action == "promote":
                require(session.project_path(session.info(c.dir)) is None,
                  "Only No project workspaces can be moved here.")
                require(source == cwd, "Move the whole workspace, not a subdirectory.")
            if action == "promote" and data.get("move"):
                self.idle_folder(cwd, terminals=True)
                require(data.get("confirm") is True, "Confirm moving the files; the old conversation stays in place.")
                refs = [s for s in all_records() + all_records(True)
                        if Path(s.get("cwd") or "/").resolve() == cwd]
                require(len(refs) == 1, "This workspace is shared with another conversation or Trash entry. "
                        "Copy it instead, so the other conversation keeps its files.", 409)
                require(not (cwd / ".git").is_file(), "This is a linked worktree. Manage its location in Git instead.")
                shutil.move(str(cwd), str(target))
                cwd.mkdir(parents=True, exist_ok=True)
                self.hub.list_project(str(target), True)
                return {"path": str(target), "needs_trust": True, "original_kept": False}
            # Never follow links out of the selected tree while exporting an artifact.
            if source.is_dir():
                shutil.copytree(source, target, symlinks=True, ignore=shutil.ignore_patterns(".git"))
            else:
                shutil.copy2(source, target)
            if action == "promote":
                # Preserve the old working directory/context. The new project gets a fresh conversation.
                self.hub.list_project(str(target), True)
                return {"path": str(target), "needs_trust": True, "original_kept": True}
            return {"path": str(target)}
        if action == "git":
            self.idle_folder(cwd)
            root = git_root(cwd)
            operation = data.get("action")
            paths = data.get("paths") or []
            require(isinstance(paths, list) and all(isinstance(p, str) for p in paths), "Invalid paths.")
            paths = [str(inside(root, p, exists=False).relative_to(root)) for p in paths]
            ref = str(data.get("branch") or "")
            if operation in ("stage", "unstage", "discard"):
                require(paths, "Select at least one file.")
                if operation == "stage":
                    out = git(root, "add", "--", *paths)
                elif operation == "unstage":
                    try:
                        git(root, "rev-parse", "--verify", "HEAD")
                        out = git(root, "restore", "--staged", "--", *paths)
                    except WorkbenchError:
                        out = git(root, "rm", "--cached", "--", *paths)
                else:
                    require(data.get("confirm") is True, "Confirm discarding these unstaged changes.")
                    out = git(root, "restore", "--worktree", "--", *paths)
            elif operation in ("commit-all", "commit-push", "push-auto", "create-pr", "merge-back"):
                from freehand import gitflow
                out = ""
                require(operation == "commit-all" or data.get("confirm") is True, "Confirm the push.")
                if operation in ("commit-all", "commit-push"):
                    out = gitflow.commit_all(root, data.get("message"))
                if operation in ("commit-push", "push-auto"):
                    out += gitflow.push(root)
                if operation == "create-pr":
                    if isinstance(data.get("message"), str) and data["message"].strip():
                        out = gitflow.commit_all(root, data["message"])
                    return {**gitflow.create_pr(root, str(data.get("title") or ""), str(data.get("body") or "")),
                            "commit": out}
                if operation == "merge-back":
                    return gitflow.merge_back(root)
                return {"output": out}
            elif operation == "commit":
                message = data.get("message")
                require(isinstance(message, str) and message.strip(), "Write a commit message.")
                out = git(root, "commit", "-m", message[:10000], timeout=120)
            elif operation in ("remote-add", "remote-remove"):
                name = data.get("name", "")
                require(isinstance(name, str) and re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", name),
                        "Choose a valid remote name.")
                require(data.get("confirm") is True, "Confirm the remote configuration change.")
                if operation == "remote-add":
                    url = data.get("url", "")
                    require(isinstance(url, str) and (url.startswith("https://")
                            or re.fullmatch(r"[A-Za-z0-9_.-]+@[A-Za-z0-9_.-]+:[A-Za-z0-9_./-]+", url)),
                            "Use an HTTPS or user@host:repository Git URL.")
                    if url.startswith("https://"):
                        endpoint(url)
                    out = git(root, "remote", "add", name, url)
                else:
                    out = git(root, "remote", "remove", name)
            elif operation == "branch-delete":
                git(root, "check-ref-format", "--branch", ref)
                require(data.get("confirm") is True and not ref.startswith("-"), "Confirm deleting the merged branch.")
                out = git(root, "branch", "--delete", "--", ref)
            elif operation in ("fetch", "pull", "push"):
                require(data.get("confirm") is True, "Confirm the remote operation.")
                extra = ["--ff-only"] if operation == "pull" else []
                if operation == "push" and data.get("upstream"):
                    remote = str(data["upstream"])
                    require(remote in git(root, "remote").splitlines(), "Choose a configured remote.")
                    branch = git(root, "branch", "--show-current").strip()
                    require(branch, "Switch to a branch before setting its upstream.")
                    extra = ["--set-upstream", remote, branch]
                out = git(root, operation, *extra, timeout=120)
            elif operation in ("switch", "branch", "merge", "worktree-add"):
                git(root, "check-ref-format", "--branch", ref)
                require(not ref.startswith("-"), "Invalid branch.")
                if operation == "worktree-add":
                    parent = auth.home() / "worktrees"
                    parent.mkdir(parents=True, exist_ok=True)
                    target = parent / (re.sub(r"[^A-Za-z0-9_.-]", "-", ref)[:60] + "-" + str(time.time_ns()))
                    out = git(root, "worktree", "add", "-b", ref, str(target))
                    self.hub.list_project(str(target), True)
                    return {"output": out, "path": str(target)}
                out = git(root, *({"switch": ["switch", ref], "branch": ["switch", "-c", ref],
                                  "merge": ["merge", "--no-edit", ref]}[operation]), timeout=120)
            elif operation == "worktree-remove":
                raw = data.get("path")
                require(isinstance(raw, str), "Select a worktree.")
                target = Path(raw).resolve()
                worktrees = git_status(root)["worktrees"]
                require(any(Path(w["worktree"]).resolve() == target for w in worktrees), "Unknown worktree.")
                require(target != root, "Cannot remove the current worktree.")
                require(data.get("confirm") is True, "Confirm removing the clean worktree.")
                self.idle_folder(target, terminals=True)
                require(not any(Path(s.get("cwd") or "/").resolve() == target for s in all_records()),
                        "Move active conversations to Trash before removing their worktree.", 409)
                out = git(root, "worktree", "remove", "--", str(target))
            elif operation in ("stash", "stash-pop"):
                out = git(root, "stash", *(["push", "-u"] if operation == "stash" else ["pop"]))
            else:
                raise WorkbenchError("Unknown Git operation.")
            return {"output": out}
        raise WorkbenchError("Not found.", 404)

    def terminals_running(self) -> bool:
        return any(t.process.poll() is None for t in list(self.terminals.values()))

    def close(self) -> None:
        for term in list(self.terminals.values()):
            term.close()
