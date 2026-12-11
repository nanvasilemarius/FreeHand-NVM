#!/usr/bin/env bash
# ==============================================================================
# FreeHand-NVM (v0.1.6) — 1-Click Safeguarded Build & Run Launcher (macOS)
# Double-click in Finder or run from Terminal. Compiles libfreehand_core.dylib
# + native Cocoa/WKWebView shell, runs C99 unit tests, verifies SHA-384, launches.
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

echo ""
echo "[FreeHand-NVM] 1-Click Safeguarded Build & Run (macOS)"
echo "------------------------------------------------------------"

# Safeguard 1: Verify macOS host.
if [ "$(uname -s)" != "Darwin" ]; then
  echo "[ERROR] This launcher is intended for macOS hosts (detected: $(uname -s))." >&2
  exit 1
fi

# Safeguard 2: Verify Xcode Command Line Tools (clang).
if ! command -v clang >/dev/null 2>&1; then
  echo "[ERROR] Apple clang was not found. Install Xcode Command Line Tools: xcode-select --install" >&2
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

CORE_DYLIB="$DIST_DIR/libfreehand_core.dylib"
TEST_BIN="$BUILD_DIR/test_freehand_native_core"
APP_BIN="$DIST_DIR/freehand-macos"

echo "[STEP 1/3] Compiling libfreehand_core.dylib (ISO C99) and running C99 unit tests..."
clang "${STRICT_FLAGS[@]}" -fPIC -DFREEHAND_BUILD_SHARED=1 -dynamiclib "${CORE_SOURCES[@]}" -o "$CORE_DYLIB"
clang "${STRICT_FLAGS[@]}" "${CORE_SOURCES[@]}" "$NATIVE_DIR/tests/test_freehand_native_core.c" -o "$TEST_BIN"
"$TEST_BIN"

echo "[STEP 2/3] Verifying SHA-384 integrity and Python C99 ABI binding..."
(cd "$DIST_DIR" && shasum -a 384 "libfreehand_core.dylib" > SHA384SUMS-macos.txt && shasum -a 384 -c SHA384SUMS-macos.txt)
python3 -I -c "import sys; sys.path.insert(0, 'src/freehand/runtime'); import native_core; assert native_core.engine_name() == 'c99-native', native_core.engine_name(); print('[OK]    Python runtime bound to:', native_core.native_library_path())"

echo "[STEP 3/3] Compiling and launching native macOS Cocoa/WKWebView shell..."
clang -O2 -fobjc-arc -I"$NATIVE_DIR/core" "${CORE_SOURCES[@]}" \
  "$NATIVE_DIR/platform/macos/freehand_macos_main.m" \
  -framework Cocoa -framework WebKit -o "$APP_BIN"
exec "$APP_BIN"
