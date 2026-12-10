/**
 * @file desktop/native/platform/windows/freehand_windows_dialogs.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Native Windows dialog, tray notification, window attention/focus, and state persistence
 *   handlers answering `window.freehandDesktop` RPC requests.
 *
 * @role        windows-pal-bridge
 * @invariants  zero heap allocation | atomic file persistence | bounded JSON RPC buffers
 * @connects    core/freehand_bridge_protocol.h & freehand_windows_server.h -> this
 * @depends
 *   - freehand_windows_server.h: managed server process for restartService requests.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 Win64 UCRT
 */

#ifndef FREEHAND_NATIVE_WINDOWS_DIALOGS_H
#define FREEHAND_NATIVE_WINDOWS_DIALOGS_H

#include "freehand_windows_server.h"

typedef struct freehand_windows_bridge_state {
    /* Top-level Win32 window handle owning modal dialogs and notifications. */
    HWND window_handle;
    /* Managed local FreeHand server controller. */
    freehand_windows_server_t *server_state;
    /* Path to %APPDATA%\Freehand\desktop-state.json. */
    wchar_t state_file_path[FREEHAND_PATH_CAPACITY];
    /* Last remembered working directory. */
    wchar_t last_folder_path[FREEHAND_PATH_CAPACITY];
    /* True when Shell_NotifyIconW has registered our notification icon. */
    bool is_notify_icon_registered;
} freehand_windows_bridge_t;

freehand_status_t freehand_windows_initialize_bridge(
    freehand_windows_bridge_t *bridge_state,
    HWND window_handle,
    freehand_windows_server_t *server_state
);

freehand_status_t freehand_windows_dispatch_bridge_json(
    freehand_windows_bridge_t *bridge_state,
    const char *request_json,
    char *response_json_out,
    size_t response_json_capacity,
    bool *has_response_out
);

void freehand_windows_shutdown_bridge(
    freehand_windows_bridge_t *bridge_state
);

#endif /* FREEHAND_NATIVE_WINDOWS_DIALOGS_H */
