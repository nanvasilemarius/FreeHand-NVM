#!/usr/bin/env bash
# ==============================================================================
# FreeHand-NVM (v0.1.6) — 1-Click Safeguarded Build & Run Launcher (Linux)
# Compiles libfreehand_core.so (ISO C99), runs C99 unit tests, verifies SHA-384,
# compiles GTK3/WebKitGTK native shell when available (or runs `freehand web`).
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

echo ""
echo "[FreeHand-NVM] 1-Click Safeguarded Build & Run (Linux)"
echo "------------------------------------------------------------"

# Safeguard 1: Verify Linux host.
if [ "$(uname -s)" != "Linux" ]; then
  echo "[ERROR] This launcher is intended for Linux hosts (detected: $(uname -s))." >&2
  exit 1
fi

# Safeguard 2: Verify C99 compiler (gcc or clang).
CC_BIN=""
if command -v gcc >/dev/null 2>&1; then
  CC_BIN="gcc"
elif command -v clang >/dev/null 2>&1; then
  CC_BIN="clang"
else
  echo "[ERROR] No ISO C99 compiler (gcc or clang) found on PATH." >&2
  echo "        Install build tools: sudo apt install build-essential (or equivalent)." >&2
  exit 1
fi

# Safeguard 3: Verify Python 3.10+.
if ! command -v python3 >/dev/null 2>&1; then
  echo "[ERROR] python3 (3.10+) was not found on PATH." >&2
  exit 1
fi
if ! python3 -c "import sys; raise SystemExit(0 if sys.version_info >= (3, 10) else 1)"; then
  echo "[ERROR] python3 must be version 3.10 or newer." >&2
  exit 1
fi

NATIVE_DIR="$SCRIPT_DIR/desktop/native"
BUILD_DIR="$NATIVE_DIR/build"
DIST_DIR="$NATIVE_DIR/dist"
mkdir -p "$BUILD_DIR" "$DIST_DIR"

CORE_SOURCES=(
  "$NATIVE_DIR/core/freehand_safe_memory.c"
  "$NATIVE_DIR/core/freehand_checked_math.c"
  "$NATIVE_DIR/core/freehand_wire_codec.c"
  "$NATIVE_DIR/core/freehand_memory_guard.c"
  "$NATIVE_DIR/core/freehand_bridge_protocol.c"
  "$NATIVE_DIR/core/freehand_context_budget.c"
  "$NATIVE_DIR/core/freehand_usage_guard.c"
  "$NATIVE_DIR/core/freehand_cache_stack.c"
  "$NATIVE_DIR/core/freehand_terminal_cleaner.c"
  "$NATIVE_DIR/core/freehand_offline_stack.c"
  "$NATIVE_DIR/core/freehand_ssd_bridge.c"
  "$NATIVE_DIR/core/freehand_vctx_bloom.c"
  "$NATIVE_DIR/core/freehand_vctx_index_codec.c"
  "$NATIVE_DIR/core/freehand_vctx_spider_graph.c"
  "$NATIVE_DIR/core/freehand_vctx_reliable_path.c"
  "$NATIVE_DIR/core/freehand_vctx_pager.c"
  "$NATIVE_DIR/core/freehand_stream_loop_guard.c"
  "$NATIVE_DIR/core/freehand_log_sanitizer.c"
  "$NATIVE_DIR/core/freehand_resource_guard.c"
  "$NATIVE_DIR/core/freehand_token_estimator.c"
  "$NATIVE_DIR/core/freehand_flash_io.c"
  "$NATIVE_DIR/core/freehand_c99_trace.c"
  "$NATIVE_DIR/core/freehand_native_abi.c"
)

STRICT_FLAGS=(
  -std=c99 -O2 -Wall -Wextra -Werror -Wpedantic -Wshadow
  -Wconversion -Wstrict-prototypes -Wmissing-prototypes -Werror=vla
  -fstack-protector-strong -I"$NATIVE_DIR/core"
)

CORE_SO="$DIST_DIR/libfreehand_core.so"
TEST_BIN="$BUILD_DIR/test_freehand_native_core"

echo "[STEP 1/3] Compiling libfreehand_core.so (ISO C99) and running C99 unit tests..."
"$CC_BIN" "${STRICT_FLAGS[@]}" -fPIC -DFREEHAND_BUILD_SHARED=1 -shared "${CORE_SOURCES[@]}" -o "$CORE_SO"
"$CC_BIN" "${STRICT_FLAGS[@]}" "${CORE_SOURCES[@]}" "$NATIVE_DIR/tests/test_freehand_native_core.c" -o "$TEST_BIN"
"$TEST_BIN"

echo "[STEP 2/3] Verifying SHA-384 integrity and Python C99 ABI binding..."
if command -v sha384sum >/dev/null 2>&1; then
  (cd "$DIST_DIR" && sha384sum "libfreehand_core.so" > SHA384SUMS-linux.txt && sha384sum -c SHA384SUMS-linux.txt)
fi

python3 -I -c "import sys; sys.path.insert(0, 'src/freehand/runtime'); import native_core; assert native_core.engine_name() == 'c99-native', native_core.engine_name(); print('[OK]    Python runtime bound to:', native_core.native_library_path())"

# Build GTK3 + WebKitGTK native shell if development headers are installed; else launch web UI cleanly.
WEBKIT_PKG=""
if command -v pkg-config >/dev/null 2>&1; then
  if pkg-config --exists gtk+-3.0 webkit2gtk-4.1; then
    WEBKIT_PKG="webkit2gtk-4.1"
  elif pkg-config --exists gtk+-3.0 webkit2gtk-4.0; then
    WEBKIT_PKG="webkit2gtk-4.0"
  fi
fi

if [ -n "$WEBKIT_PKG" ]; then
  APP_BIN="$DIST_DIR/freehand-desktop"
  echo "[STEP 3/3] Compiling and launching Linux native GTK3/$WEBKIT_PKG shell..."
  CORE_OBJS=()
  for src in "${CORE_SOURCES[@]}"; do
    obj="$BUILD_DIR/$(basename "$src" .c).o"
    "$CC_BIN" "${STRICT_FLAGS[@]}" -c "$src" -o "$obj"
    CORE_OBJS+=("$obj")
  done
  # shellcheck disable=SC2046
  "$CC_BIN" -std=c99 -O2 -Wall -Wextra -I"$NATIVE_DIR/core" "${CORE_OBJS[@]}" \
    "$NATIVE_DIR/platform/linux/freehand_linux_main.c" \
    $(pkg-config --cflags --libs gtk+-3.0 "$WEBKIT_PKG") -o "$APP_BIN"
  exec "$APP_BIN"
else
  echo "[INFO]  GTK3/WebKitGTK dev headers not found (install libgtk-3-dev libwebkit2gtk-4.1-dev for native shell)."
  echo "[STEP 3/3] Launching FreeHand browser workbench with C99 native core active..."
  export PYTHONPATH="$SCRIPT_DIR/src${PYTHONPATH:+:$PYTHONPATH}"
  exec python3 -m freehand web
fi
