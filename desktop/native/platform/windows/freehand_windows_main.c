/**
 * @file desktop/native/platform/windows/freehand_windows_main.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Win32 STA entry point for FreeHand's Windows 11 native shell. Wires Per-Monitor DPI v2,
 *   AppUserModelID, single-instance mutex, DWM dark titlebar, native menus/accelerators, WebView2,
 *   and the Job-Object-managed local Python server.
 *
 * @role        windows-pal-entrypoint
 * @invariants  zero heap | zero goto | <= 55 NLOC per function | volatile token wipe on exit
 * @connects    freehand_windows_server.h, freehand_windows_dialogs.h, freehand_windows_webview.h -> this
 * @depends
 *   - <windows.h>, <dwmapi.h>, <objbase.h>, <shobjidl.h>: Win32 windowing, DWM dark mode, COM STA.
 * @verified_by desktop/native/build.ps1 -Test
 * @abi         ISO C99 Win64 GUI subsystem; Documented Deviation D-6 for WNDPROC callback
 */

#if !defined(WIN32_LEAN_AND_MEAN)
#define WIN32_LEAN_AND_MEAN (1)
#endif
#include <windows.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shobjidl.h>

#include "freehand_windows_dialogs.h"
#include "freehand_windows_server.h"
#include "freehand_windows_webview.h"

enum freehand_menu_commands {
    FREEHAND_CMD_NEW_SESSION = 40001u,
    FREEHAND_CMD_OPEN_FOLDER = 40002u,
    FREEHAND_CMD_GO_ANYWHERE = 40003u,
    FREEHAND_CMD_SETTINGS = 40004u,
    FREEHAND_CMD_RESTART_SERVER = 40005u,
    FREEHAND_CMD_EXIT = 40006u,
    FREEHAND_CMD_RELOAD = 40010u,
    FREEHAND_CMD_DEVTOOLS = 40011u,
    FREEHAND_CMD_CHECK_UPDATES = 40020u
};

enum freehand_window_metrics {
    FREEHAND_DEFAULT_WIDTH = 1280,
    FREEHAND_DEFAULT_HEIGHT = 860,
    FREEHAND_MINIMUM_WIDTH = 640,
    FREEHAND_MINIMUM_HEIGHT = 480,
    FREEHAND_ICON_RESOURCE_ID = 101,
    FREEHAND_DWM_DARK_ATTRIBUTE = 20
};

static const wchar_t FREEHAND_WINDOW_CLASS[] = L"FreehandDesktopWindowClass";
static const wchar_t FREEHAND_MUTEX_NAME[] = L"Local\\FreehandDesktopSingleInstance";
static const wchar_t FREEHAND_APP_ID[] = L"com.microsoft.freehand";

typedef struct freehand_windows_application {
    /* Primary top-level Win32 window handle. */
    HWND window_handle;
    /* Named single-instance mutex handle. */
    HANDLE instance_mutex;
    /* Keyboard accelerator table for File/View menu shortcuts. */
    HACCEL accelerator_table;
    /* Local FreeHand Python web server manager. */
    freehand_windows_server_t server_state;
    /* Desktop bridge state for dialogs, notices, and persisted folder. */
    freehand_windows_bridge_t bridge_state;
} freehand_windows_application_t;

static freehand_windows_application_t global_app;

static HMENU freehand_build_menu_bar(void)
{
    /* Top-level menu bar. */
    HMENU menu_bar = CreateMenu();
    /* File submenu. */
    HMENU file_menu = CreatePopupMenu();
    /* View submenu. */
    HMENU view_menu = CreatePopupMenu();
    /* Help submenu. */
    HMENU help_menu = CreatePopupMenu();

    if ((menu_bar == NULL) || (file_menu == NULL) || (view_menu == NULL) || (help_menu == NULL)) {
        return menu_bar;
    }
    (void)AppendMenuW(file_menu, MF_STRING, (UINT_PTR)FREEHAND_CMD_NEW_SESSION, L"&New Session\tCtrl+N");
    (void)AppendMenuW(file_menu, MF_STRING, (UINT_PTR)FREEHAND_CMD_OPEN_FOLDER, L"&Open Folder...\tCtrl+O");
    (void)AppendMenuW(file_menu, MF_STRING, (UINT_PTR)FREEHAND_CMD_GO_ANYWHERE, L"&Go Anywhere\tCtrl+K");
    (void)AppendMenuW(file_menu, MF_SEPARATOR, 0u, NULL);
    (void)AppendMenuW(file_menu, MF_STRING, (UINT_PTR)FREEHAND_CMD_SETTINGS, L"&Settings...\tCtrl+,");
    (void)AppendMenuW(file_menu, MF_STRING, (UINT_PTR)FREEHAND_CMD_RESTART_SERVER, L"&Restart Local Service");
    (void)AppendMenuW(file_menu, MF_SEPARATOR, 0u, NULL);
    (void)AppendMenuW(file_menu, MF_STRING, (UINT_PTR)FREEHAND_CMD_EXIT, L"E&xit\tAlt+F4");
    (void)AppendMenuW(view_menu, MF_STRING, (UINT_PTR)FREEHAND_CMD_RELOAD, L"&Reload\tCtrl+R");
    (void)AppendMenuW(view_menu, MF_STRING, (UINT_PTR)FREEHAND_CMD_DEVTOOLS, L"&Developer Tools\tF12");
    (void)AppendMenuW(help_menu, MF_STRING, (UINT_PTR)FREEHAND_CMD_CHECK_UPDATES, L"&Check for Updates...");
    (void)AppendMenuW(menu_bar, MF_POPUP, (UINT_PTR)file_menu, L"&File");
    (void)AppendMenuW(menu_bar, MF_POPUP, (UINT_PTR)view_menu, L"&View");
    (void)AppendMenuW(menu_bar, MF_POPUP, (UINT_PTR)help_menu, L"&Help");
    return menu_bar;
}

static HACCEL freehand_build_accelerators(void)
{
    /* Static keyboard accelerator entries (only shell-level Reload/DevTools; UI shortcuts stay in webview). */
    ACCEL table[2];

    table[0].fVirt = FCONTROL | FVIRTKEY;
    table[0].key = (WORD)'R';
    table[0].cmd = (WORD)FREEHAND_CMD_RELOAD;
    table[1].fVirt = FVIRTKEY;
    table[1].key = (WORD)VK_F12;
    table[1].cmd = (WORD)FREEHAND_CMD_DEVTOOLS;
    return CreateAcceleratorTableW(table, 2);
}

static void freehand_run_menu_command(HWND window_handle, uint32_t command_id)
{
    if (command_id == (uint32_t)FREEHAND_CMD_NEW_SESSION) {
        freehand_windows_send_menu_command("new-session");
    } else if (command_id == (uint32_t)FREEHAND_CMD_OPEN_FOLDER) {
        freehand_windows_send_menu_command("open-folder");
    } else if (command_id == (uint32_t)FREEHAND_CMD_GO_ANYWHERE) {
        freehand_windows_send_menu_command("go-anywhere");
    } else if (command_id == (uint32_t)FREEHAND_CMD_SETTINGS) {
        freehand_windows_send_menu_command("settings");
    } else if (command_id == (uint32_t)FREEHAND_CMD_RESTART_SERVER) {
        (void)freehand_windows_restart_server(&global_app.server_state);
    } else if (command_id == (uint32_t)FREEHAND_CMD_RELOAD) {
        freehand_windows_reload_webview();
    } else if (command_id == (uint32_t)FREEHAND_CMD_DEVTOOLS) {
        freehand_windows_open_devtools();
    } else if (command_id == (uint32_t)FREEHAND_CMD_CHECK_UPDATES) {
        freehand_windows_send_menu_command("check-updates");
    } else if (command_id == (uint32_t)FREEHAND_CMD_EXIT) {
        (void)PostMessageW(window_handle, WM_CLOSE, 0u, 0);
    }
}

/* Documented Deviation D-6: Windows RegisterClassExW mandates WNDPROC callback signature. */
static LRESULT CALLBACK freehand_window_procedure(
    HWND window_handle,
    UINT message_id,
    WPARAM word_param,
    LPARAM long_param
)
{
    /* Temporary URL buffer wiped immediately after WebView2 navigation. */
    char server_url[FREEHAND_URL_CAPACITY];
    /* Temporary allowed origin buffer. */
    char allowed_origin[FREEHAND_URL_CAPACITY];

    if (message_id == WM_SIZE) {
        freehand_windows_resize_webview(window_handle);
        return 0;
    }
    if (message_id == WM_GETMINMAXINFO) {
        /* Win32 minimum track size structure. */
        MINMAXINFO *limits = (MINMAXINFO *)long_param;

        if (limits != NULL) {
            limits->ptMinTrackSize.x = (LONG)FREEHAND_MINIMUM_WIDTH;
            limits->ptMinTrackSize.y = (LONG)FREEHAND_MINIMUM_HEIGHT;
        }
        return 0;
    }
    if (message_id == WM_COMMAND) {
        freehand_run_menu_command(window_handle, (uint32_t)(word_param & 0xFFFFu));
        return 0;
    }
    if (message_id == (UINT)FREEHAND_WM_SERVER_READY) {
        if (freehand_windows_copy_server_address(
                &global_app.server_state,
                server_url,
                sizeof(server_url),
                allowed_origin,
                sizeof(allowed_origin)) == FREEHAND_STATUS_OK) {
            (void)freehand_windows_navigate_webview(server_url, allowed_origin);
            (void)freehand_zero_memory(server_url, sizeof(server_url), sizeof(server_url));
        }
        return 0;
    }
    if (message_id == (UINT)FREEHAND_WM_SERVER_FAILED) {
        (void)MessageBoxW(
            window_handle,
            L"Could not start the local FreeHand Python service. Verify Python 3.14+ and FreeHand are installed.",
            L"Freehand",
            MB_OK | MB_ICONERROR
        );
        return 0;
    }
    if (message_id == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window_handle, message_id, word_param, long_param);
}

static void freehand_enable_dpi_awareness(void)
{
    /* Documented Deviation D-6: dynamic Win32 lookup for Windows 10/11 DPI awareness. */
    typedef BOOL (WINAPI *freehand_dpi_fn)(DPI_AWARENESS_CONTEXT);
    /* Loaded user32.dll module handle. */
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    /* Raw symbol pointer from GetProcAddress. */
    FARPROC symbol = NULL;
    /* Typed DPI function pointer. */
    freehand_dpi_fn set_dpi = NULL;

    if (user32 == NULL) {
        return;
    }
    symbol = GetProcAddress(user32, "SetProcessDpiAwarenessContext");
    if (symbol != NULL) {
        (void)freehand_copy_memory(&set_dpi, sizeof(set_dpi), &symbol, sizeof(symbol));
        (void)set_dpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    }
}

static HWND freehand_create_window(HINSTANCE instance_handle)
{
    /* Win32 window class registration struct. */
    WNDCLASSEXW window_class;
    /* Embedded multi-resolution icon handle. */
    HICON app_icon = LoadIconW(instance_handle, MAKEINTRESOURCEW(FREEHAND_ICON_RESOURCE_ID));
    /* Native top-level menu bar. */
    HMENU menu_bar = freehand_build_menu_bar();
    /* Created window handle. */
    HWND created = NULL;
    /* Dark titlebar flag for DwmSetWindowAttribute. */
    BOOL dark_mode = TRUE;

    (void)freehand_zero_memory(&window_class, sizeof(window_class), sizeof(window_class));
    window_class.cbSize = (UINT)sizeof(window_class);
    window_class.lpfnWndProc = freehand_window_procedure;
    window_class.hInstance = instance_handle;
    window_class.hCursor = LoadCursorW(NULL, IDC_ARROW);
    window_class.hIcon = app_icon;
    window_class.hIconSm = app_icon;
    window_class.hbrBackground = CreateSolidBrush(RGB(15, 15, 17));
    window_class.lpszClassName = FREEHAND_WINDOW_CLASS;
    if (RegisterClassExW(&window_class) == 0u) {
        return NULL;
    }
    created = CreateWindowExW(
        0u,
        FREEHAND_WINDOW_CLASS,
        L"Freehand",
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        (int)FREEHAND_DEFAULT_WIDTH,
        (int)FREEHAND_DEFAULT_HEIGHT,
        NULL,
        menu_bar,
        instance_handle,
        NULL
    );
    if (created != NULL) {
        (void)DwmSetWindowAttribute(created, (DWORD)FREEHAND_DWM_DARK_ATTRIBUTE, &dark_mode, (DWORD)sizeof(dark_mode));
    }
    return created;
}

static void freehand_run_message_loop(void)
{
    /* Win32 message structure populated by GetMessageW. */
    MSG message;

    /* Non-terminating Win32 STA event loop (NASA Power of 10 Rule 2 event-loop exception). */
    for (;;) {
        if (GetMessageW(&message, NULL, 0u, 0u) <= 0) {
            break;
        }
        if ((global_app.accelerator_table == NULL)
                || (TranslateAcceleratorW(global_app.window_handle, global_app.accelerator_table, &message) == 0)) {
            (void)TranslateMessage(&message);
            (void)DispatchMessageW(&message);
        }
    }
}

int WINAPI wWinMain(
    HINSTANCE instance_handle,
    HINSTANCE previous_instance,
    PWSTR command_line_args,
    int show_command
)
{
    /* Initialization status across subsystems. */
    freehand_status_t status = FREEHAND_STATUS_SYSTEM_ERROR;

    (void)previous_instance;
    (void)command_line_args;
    (void)freehand_zero_memory(&global_app, sizeof(global_app), sizeof(global_app));
    freehand_enable_dpi_awareness();
    (void)SetCurrentProcessExplicitAppUserModelID(FREEHAND_APP_ID);

    global_app.instance_mutex = CreateMutexW(NULL, TRUE, FREEHAND_MUTEX_NAME);
    if ((global_app.instance_mutex != NULL) && (GetLastError() == ERROR_ALREADY_EXISTS)) {
        /* Existing primary window handle when activating already-running instance. */
        HWND existing = FindWindowW(FREEHAND_WINDOW_CLASS, NULL);

        if (existing != NULL) {
            (void)ShowWindow(existing, SW_RESTORE);
            (void)SetForegroundWindow(existing);
        }
        (void)CloseHandle(global_app.instance_mutex);
        return 0;
    }
    if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED))) {
        return 1;
    }
    global_app.window_handle = freehand_create_window(instance_handle);
    if (global_app.window_handle == NULL) {
        CoUninitialize();
        return 1;
    }
    global_app.accelerator_table = freehand_build_accelerators();
    status = freehand_windows_initialize_server(&global_app.server_state, global_app.window_handle);
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_windows_initialize_bridge(&global_app.bridge_state, global_app.window_handle, &global_app.server_state);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_windows_initialize_webview(global_app.window_handle, &global_app.bridge_state);
    }
    if (status != FREEHAND_STATUS_OK) {
        (void)MessageBoxW(
            global_app.window_handle,
            L"Microsoft Edge WebView2 Runtime is required to run Freehand Desktop for Windows.",
            L"Freehand",
            MB_OK | MB_ICONERROR
        );
    } else {
        (void)freehand_windows_start_server(&global_app.server_state, global_app.bridge_state.last_folder_path);
    }
    (void)ShowWindow(global_app.window_handle, show_command);
    (void)UpdateWindow(global_app.window_handle);
    freehand_run_message_loop();

    freehand_windows_shutdown_webview();
    freehand_windows_shutdown_bridge(&global_app.bridge_state);
    freehand_windows_shutdown_server(&global_app.server_state);
    if (global_app.accelerator_table != NULL) {
        (void)DestroyAcceleratorTable(global_app.accelerator_table);
    }
    if (global_app.instance_mutex != NULL) {
        (void)CloseHandle(global_app.instance_mutex);
    }
    CoUninitialize();
    return 0;
}
