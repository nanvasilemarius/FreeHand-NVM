/**
 * @file desktop/native/core/freehand_platform.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Cross-platform C99 Platform Abstraction Layer (PAL) contract defining the native capabilities
 *   implemented by each OS backend (Windows 11 WebView2, Linux WebKitGTK, macOS WKWebView, and
 *   Android WebView/JNI) so core logic stays 100% portable.
 *
 * @role        native-core-pal-contract
 * @invariants  zero OS headers | zero function-like macros | bounded UTF-8 paths and URLs
 * @connects    freehand_safe_memory.h -> this -> desktop/native/platform/{windows,linux,macos,android}
 * @depends
 *   - freehand_safe_memory.h: freehand_status_t and buffer capacity constants.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 Platform Abstraction Layer contract
 */

#ifndef FREEHAND_NATIVE_CORE_PLATFORM_H
#define FREEHAND_NATIVE_CORE_PLATFORM_H

#include "freehand_safe_memory.h"

/**
 * Identifies the compiled operating-system WebView backend.
 */
typedef enum freehand_platform_kind {
    FREEHAND_PLATFORM_WINDOWS_WEBVIEW2 = 1,
    FREEHAND_PLATFORM_LINUX_WEBKITGTK = 2,
    FREEHAND_PLATFORM_MACOS_WKWEBVIEW = 3,
    FREEHAND_PLATFORM_ANDROID_WEBVIEW = 4
} freehand_platform_kind_t;

/**
 * Returns the canonical JS `window.freehandDesktop.platform` identifier for the compiled OS.
 */
const char *freehand_platform_identifier(void);

/**
 * Returns the compiled backend enumeration value.
 */
freehand_platform_kind_t freehand_platform_kind(void);

/**
 * Opens an external http(s) URL in the operating system's default browser.
 */
freehand_status_t freehand_platform_open_external_url(const char *external_url_utf8);

#endif /* FREEHAND_NATIVE_CORE_PLATFORM_H */
