/**
 * @file desktop/native/platform/windows/freehand_windows_server.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Manages the local FreeHand Python web server inside a Windows Job Object with a dedicated
 *   non-blocking background monitor thread and volatile zeroization of loopback tokens on shutdown.
 *
 * @role        windows-pal-process-manager
 * @invariants  JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | zero heap | volatile token wipe on stop
 * @connects    core/freehand_bridge_protocol.h -> this -> freehand_windows_main.c
 * @depends
 *   - freehand_windows_encoding.h: Win32 types and bounded UTF-8/UTF-16 helpers.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 Win64 UCRT
 */

#ifndef FREEHAND_NATIVE_WINDOWS_SERVER_H
#define FREEHAND_NATIVE_WINDOWS_SERVER_H

#include "freehand_windows_encoding.h"

enum freehand_server_window_messages {
    FREEHAND_WM_SERVER_READY = (WM_APP + 101u),
    FREEHAND_WM_SERVER_EXITED = (WM_APP + 102u),
    FREEHAND_WM_SERVER_FAILED = (WM_APP + 103u)
};

typedef struct freehand_windows_server_state {
    /* Window handle receiving asynchronous readiness and exit notifications. */
    HWND target_window_handle;
    /* Win32 Job Object handle configured with JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE. */
    HANDLE job_object_handle;
    /* Child process handle running `freehand web --json`. */
    HANDLE child_process_handle;
    /* Read end of stdout pipe for the readiness JSON line. */
    HANDLE stdout_read_handle;
    /* Background monitor thread handle. */
    HANDLE monitor_thread_handle;
    /* Critical section guarding URL and origin state across threads. */
    CRITICAL_SECTION state_lock;
    /* True once state_lock is initialized. */
    bool is_lock_initialized;
    /* Monotonic restart generation counter. */
    uint32_t generation_number;
    /* Full loopback URL containing the 256-bit authentication token (wiped on stop). */
    char server_url_utf8[FREEHAND_URL_CAPACITY];
    /* Allowed loopback origin prefix (`http://127.0.0.1:<port>`). */
    char allowed_origin_utf8[FREEHAND_URL_CAPACITY];
    /* Working directory passed to the spawned local server. */
    wchar_t working_directory[FREEHAND_PATH_CAPACITY];
} freehand_windows_server_t;

freehand_status_t freehand_windows_initialize_server(
    freehand_windows_server_t *server_state,
    HWND target_window_handle
);

freehand_status_t freehand_windows_resolve_server_command(
    wchar_t *command_line_out,
    size_t command_line_capacity,
    wchar_t *repository_source_out,
    size_t repository_source_capacity
);

freehand_status_t freehand_windows_start_server(
    freehand_windows_server_t *server_state,
    const wchar_t *working_directory
);

freehand_status_t freehand_windows_restart_server(
    freehand_windows_server_t *server_state
);

freehand_status_t freehand_windows_copy_server_address(
    freehand_windows_server_t *server_state,
    char *url_out_utf8,
    size_t url_capacity,
    char *origin_out_utf8,
    size_t origin_capacity
);

void freehand_windows_shutdown_server(
    freehand_windows_server_t *server_state
);

#endif /* FREEHAND_NATIVE_WINDOWS_SERVER_H */
