/**
 * @file desktop/native/platform/windows/freehand_windows_webview.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Hosts Microsoft Edge WebView2 inside FreeHand's Windows 11 native shell using dynamic Evergreen
 *   runtime discovery, static COM handlers (zero malloc), and core loopback origin enforcement.
 *
 * @role        windows-pal-webview
 * @invariants  zero heap | strict COM IID matching | loopback origin guard | volatile URL wipe
 * @connects    core/freehand_bridge_protocol.h & freehand_windows_dialogs.h -> this -> main.c
 * @depends
 *   - freehand_windows_dialogs.h: bridge RPC state.
 *   - freehand_windows_webview_abi.h: minimal C99 WebView2 COM ABI.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 Win64 COM STA
 */

#ifndef FREEHAND_NATIVE_WINDOWS_WEBVIEW_H
#define FREEHAND_NATIVE_WINDOWS_WEBVIEW_H

#include "freehand_windows_dialogs.h"
#include "freehand_windows_webview_abi.h"

freehand_status_t freehand_windows_discover_webview2(
    wchar_t *runtime_directory_out,
    size_t runtime_directory_capacity,
    wchar_t *loader_dll_path_out,
    size_t loader_dll_path_capacity
);

freehand_status_t freehand_windows_initialize_webview(
    HWND parent_window,
    freehand_windows_bridge_t *bridge_state
);

freehand_status_t freehand_windows_navigate_webview(
    const char *server_url_utf8,
    const char *allowed_origin_utf8
);

void freehand_windows_resize_webview(HWND parent_window);
void freehand_windows_send_menu_command(const char *command_name);
void freehand_windows_reload_webview(void);
void freehand_windows_open_devtools(void);
void freehand_windows_shutdown_webview(void);

#endif /* FREEHAND_NATIVE_WINDOWS_WEBVIEW_H */
