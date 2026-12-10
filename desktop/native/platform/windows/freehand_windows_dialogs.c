/**
 * @file desktop/native/platform/windows/freehand_windows_dialogs.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements Windows native folder/save dialogs (IFileOpenDialog/IFileSaveDialog), FlashWindowEx,
 *   Shell_NotifyIconW balloon notices, atomic state persistence, and `window.freehandDesktop` RPCs.
 *
 * @role        windows-pal-bridge
 * @invariants  zero heap | zero goto | <= 55 NLOC per function | checked COM/Win32 returns
 * @connects    freehand_windows_dialogs.h & core/freehand_bridge_protocol.h -> this
 * @depends
 *   - freehand_windows_dialogs.h: bridge state struct and public dispatch interface.
 *   - core/freehand_bridge_protocol.h: OS-independent JSON RPC reply builder.
 *   - <shobjidl.h>, <shellapi.h>: native Windows shell dialogs and tray notifications.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 Win64 UCRT
 */

#include "freehand_windows_dialogs.h"

#include "freehand_bridge_protocol.h"

#if !defined(COBJMACROS)
#define COBJMACROS (1)
#endif
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>

enum freehand_windows_dialog_constants {
    FREEHAND_NOTIFY_ICON_ID = 1001u,
    FREEHAND_MAX_ENUMERATED_FONTS = 160u,
    FREEHAND_FONT_LIST_CAPACITY = 3072u
};

typedef struct freehand_font_collector {
    /* Newline-delimited unique font family names. */
    char *joined_buffer;
    /* Capacity of joined_buffer in bytes. */
    size_t joined_capacity;
    /* Number of unique font families collected so far. */
    uint32_t font_count;
} freehand_font_collector_t;

static bool freehand_is_safe_font_family_utf8(const char *family_name)
{
    /* Current byte index. */
    size_t index = 0u;
    /* Measured length of family_name. */
    size_t length = 0u;

    if ((family_name == NULL) || (family_name[0] == '\0') || (family_name[0] == '@')) {
        return false;
    }
    if (freehand_measure_text_length(family_name, 65u, &length) != FREEHAND_STATUS_OK) {
        return false;
    }
    if ((length == 0u) || (length > 64u)) {
        return false;
    }
    for (index = 0u; index < length; index++) {
        /* Unsigned character code for safe CSS font-family validation. */
        unsigned char ch = (unsigned char)family_name[index];

        if ((ch < 32u) || (ch == 127u) || (ch == (unsigned char)';') || (ch == (unsigned char)'{')
                || (ch == (unsigned char)'}') || (ch == (unsigned char)'"') || (ch == (unsigned char)'\'')
                || (ch == (unsigned char)'\\') || (ch == (unsigned char)'<') || (ch == (unsigned char)'>')) {
            return false;
        }
    }
    return true;
}

/* Documented Deviation D-6: Win32 GDI EnumFontFamiliesExW callback (OS API contract). */
static int CALLBACK freehand_font_enum_callback(
    const LOGFONTW *logical_font,
    const TEXTMETRICW *text_metric,
    DWORD font_type,
    LPARAM collector_param
)
{
    /* Collector pointer passed through LPARAM. */
    freehand_font_collector_t *collector = (freehand_font_collector_t *)collector_param;
    /* UTF-8 converted font family name. */
    char family_utf8[96];
    /* Needle buffer wrapped with newlines for exact deduplication. */
    char needle_utf8[104];
    /* Substring match index if already present. */
    size_t match_index = 0u;
    /* Append status code. */
    freehand_status_t status = FREEHAND_STATUS_OK;

    (void)text_metric;
    (void)font_type;
    if ((collector == NULL) || (logical_font == NULL)) {
        return 0;
    }
    if (collector->font_count >= (uint32_t)FREEHAND_MAX_ENUMERATED_FONTS) {
        return 0;
    }
    if (freehand_convert_wide_to_utf8(logical_font->lfFaceName, family_utf8, sizeof(family_utf8)) != FREEHAND_STATUS_OK) {
        return 1;
    }
    if (!freehand_is_safe_font_family_utf8(family_utf8)) {
        return 1;
    }
    status = freehand_copy_text(needle_utf8, sizeof(needle_utf8), "\n");
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(needle_utf8, sizeof(needle_utf8), family_utf8);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(needle_utf8, sizeof(needle_utf8), "\n");
    }
    if ((status != FREEHAND_STATUS_OK)
            || (freehand_find_text_substring(collector->joined_buffer, needle_utf8, collector->joined_capacity, &match_index)
                == FREEHAND_STATUS_OK)) {
        return 1;
    }
    status = freehand_append_text(collector->joined_buffer, collector->joined_capacity, family_utf8);
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(collector->joined_buffer, collector->joined_capacity, "\n");
    }
    if (status != FREEHAND_STATUS_OK) {
        return 0;
    }
    collector->font_count++;
    return 1;
}

static freehand_status_t freehand_handle_list_fonts_rpc(
    const char *request_id,
    char *response_out,
    size_t response_capacity
)
{
    /* Bounded newline-delimited list of OS-installed font families. */
    char font_list[FREEHAND_FONT_LIST_CAPACITY];
    /* Win32 GDI font filter struct. */
    LOGFONTW query_font;
    /* Collector state passed to EnumFontFamiliesExW. */
    freehand_font_collector_t collector;
    /* Screen device context for OS font enumeration without touching filesystem. */
    HDC screen_dc = GetDC(NULL);
    /* Maximum safe raw font list length so JSON-escaped reply always fits response_capacity. */
    size_t bounded_capacity = sizeof(font_list);

    if (response_capacity > 128u) {
        /* Half of remaining reply space guarantees newline escaping fits. */
        size_t safe_half = (response_capacity - 128u) / 2u;

        if (safe_half < bounded_capacity) {
            bounded_capacity = safe_half;
        }
    } else {
        bounded_capacity = 2u;
    }
    (void)freehand_zero_memory(&query_font, sizeof(query_font), sizeof(query_font));
    font_list[0] = '\n';
    font_list[1] = '\0';
    collector.joined_buffer = font_list;
    collector.joined_capacity = bounded_capacity;
    collector.font_count = 0u;
    query_font.lfCharSet = DEFAULT_CHARSET;
    if (screen_dc != NULL) {
        (void)EnumFontFamiliesExW(screen_dc, &query_font, freehand_font_enum_callback, (LPARAM)&collector, 0u);
        (void)ReleaseDC(NULL, screen_dc);
    }
    return freehand_build_bridge_reply_json(request_id, font_list + 1u, false, response_out, response_capacity);
}

static freehand_status_t freehand_build_state_paths(
    wchar_t *directory_out,
    size_t directory_capacity,
    wchar_t *file_out,
    size_t file_capacity
)
{
    /* %APPDATA% environment path. */
    wchar_t app_data[FREEHAND_PATH_CAPACITY];
    /* Returned length from GetEnvironmentVariableW. */
    DWORD length = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_NOT_FOUND;

    length = GetEnvironmentVariableW(L"APPDATA", app_data, (DWORD)FREEHAND_PATH_CAPACITY);
    if ((length == 0u) || (length >= (DWORD)FREEHAND_PATH_CAPACITY)) {
        return FREEHAND_STATUS_NOT_FOUND;
    }
    status = freehand_copy_wide_text(directory_out, directory_capacity, app_data);
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_wide_text(directory_out, directory_capacity, L"\\Freehand");
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_copy_wide_text(file_out, file_capacity, directory_out);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_wide_text(file_out, file_capacity, L"\\desktop-state.json");
    }
    return status;
}

static void freehand_load_persisted_folder(freehand_windows_bridge_t *bridge_state)
{
    /* Open state file handle. */
    HANDLE file_handle = INVALID_HANDLE_VALUE;
    /* Raw UTF-8 JSON bytes read from disk. */
    char file_bytes[FREEHAND_URL_CAPACITY];
    /* Extracted UTF-8 folder path. */
    char folder_utf8[FREEHAND_PATH_CAPACITY];
    /* Byte count returned by ReadFile. */
    DWORD bytes_read = 0u;

    if ((bridge_state == NULL) || (bridge_state->state_file_path[0] == L'\0')) {
        return;
    }
    file_handle = CreateFileW(
        bridge_state->state_file_path,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL
    );
    if (file_handle == INVALID_HANDLE_VALUE) {
        return;
    }
    if ((ReadFile(file_handle, file_bytes, (DWORD)(sizeof(file_bytes) - 1u), &bytes_read, NULL) != FALSE)
            && (bytes_read > 0u)) {
        file_bytes[bytes_read] = '\0';
        if (freehand_extract_json_string_field(file_bytes, "folder", folder_utf8, sizeof(folder_utf8))
                == FREEHAND_STATUS_OK) {
            (void)freehand_convert_utf8_to_wide(
                folder_utf8,
                bridge_state->last_folder_path,
                (size_t)FREEHAND_PATH_CAPACITY
            );
        }
    }
    (void)CloseHandle(file_handle);
}

static void freehand_save_persisted_folder(const freehand_windows_bridge_t *bridge_state)
{
    /* State directory path. */
    wchar_t state_directory[FREEHAND_PATH_CAPACITY];
    /* Target state file path. */
    wchar_t state_file[FREEHAND_PATH_CAPACITY];
    /* Atomic temporary staging file path. */
    wchar_t temp_file[FREEHAND_PATH_CAPACITY];
    /* UTF-8 representation of last_folder_path. */
    char folder_utf8[FREEHAND_PATH_CAPACITY];
    /* Serialized JSON payload. */
    char payload[FREEHAND_URL_CAPACITY];
    /* Payload byte count. */
    size_t payload_length = 0u;
    /* Open temporary file handle. */
    HANDLE file_handle = INVALID_HANDLE_VALUE;
    /* Bytes written by WriteFile. */
    DWORD bytes_written = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if (bridge_state == NULL) {
        return;
    }
    status = freehand_build_state_paths(state_directory, (size_t)FREEHAND_PATH_CAPACITY, state_file, (size_t)FREEHAND_PATH_CAPACITY);
    if (status != FREEHAND_STATUS_OK) {
        return;
    }
    (void)CreateDirectoryW(state_directory, NULL);
    status = freehand_copy_wide_text(temp_file, (size_t)FREEHAND_PATH_CAPACITY, state_file);
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_wide_text(temp_file, (size_t)FREEHAND_PATH_CAPACITY, L".tmp");
    }
    folder_utf8[0] = '\0';
    if (bridge_state->last_folder_path[0] != L'\0') {
        (void)freehand_convert_wide_to_utf8(bridge_state->last_folder_path, folder_utf8, sizeof(folder_utf8));
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_copy_text(payload, sizeof(payload), "{\"folder\":\"");
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_json_escaped_text(payload, sizeof(payload), folder_utf8);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(payload, sizeof(payload), "\"}\n");
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_measure_text_length(payload, sizeof(payload), &payload_length);
    }
    if (status != FREEHAND_STATUS_OK) {
        return;
    }
    file_handle = CreateFileW(temp_file, GENERIC_WRITE, 0u, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file_handle == INVALID_HANDLE_VALUE) {
        return;
    }
    (void)WriteFile(file_handle, payload, (DWORD)payload_length, &bytes_written, NULL);
    (void)CloseHandle(file_handle);
    (void)MoveFileExW(temp_file, state_file, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
}

static freehand_status_t freehand_run_folder_dialog(HWND owner_window, wchar_t *path_out, size_t path_capacity)
{
    /* COM IFileOpenDialog instance. */
    IFileOpenDialog *dialog = NULL;
    /* Selected shell item. */
    IShellItem *item = NULL;
    /* COM-allocated display path string. */
    PWSTR shell_path = NULL;
    /* Current dialog option flags. */
    DWORD options = 0u;
    /* Status of folder selection. */
    freehand_status_t status = FREEHAND_STATUS_NOT_FOUND;

    path_out[0] = L'\0';
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&dialog))
            || (dialog == NULL)) {
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    if (SUCCEEDED(IFileOpenDialog_GetOptions(dialog, &options))) {
        (void)IFileOpenDialog_SetOptions(dialog, options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    }
    if (SUCCEEDED(IFileOpenDialog_Show(dialog, owner_window))
            && SUCCEEDED(IFileOpenDialog_GetResult(dialog, &item)) && (item != NULL)) {
        if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &shell_path)) && (shell_path != NULL)) {
            status = freehand_copy_wide_text(path_out, path_capacity, shell_path);
            CoTaskMemFree(shell_path);
        }
        IShellItem_Release(item);
    }
    IFileOpenDialog_Release(dialog);
    return status;
}

static freehand_status_t freehand_run_save_dialog(
    HWND owner_window,
    const wchar_t *suggested_name,
    wchar_t *path_out,
    size_t path_capacity
)
{
    /* COM IFileSaveDialog instance. */
    IFileSaveDialog *dialog = NULL;
    /* Selected shell item. */
    IShellItem *item = NULL;
    /* COM-allocated display path string. */
    PWSTR shell_path = NULL;
    /* Status of save selection. */
    freehand_status_t status = FREEHAND_STATUS_NOT_FOUND;

    path_out[0] = L'\0';
    if (FAILED(CoCreateInstance(&CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileSaveDialog, (void **)&dialog))
            || (dialog == NULL)) {
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    if ((suggested_name != NULL) && (suggested_name[0] != L'\0')) {
        (void)IFileSaveDialog_SetFileName(dialog, suggested_name);
    }
    if (SUCCEEDED(IFileSaveDialog_Show(dialog, owner_window))
            && SUCCEEDED(IFileSaveDialog_GetResult(dialog, &item)) && (item != NULL)) {
        if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &shell_path)) && (shell_path != NULL)) {
            status = freehand_copy_wide_text(path_out, path_capacity, shell_path);
            CoTaskMemFree(shell_path);
        }
        IShellItem_Release(item);
    }
    IFileSaveDialog_Release(dialog);
    return status;
}

static void freehand_post_tray_notice(
    freehand_windows_bridge_t *bridge_state,
    const wchar_t *title_text,
    const wchar_t *body_text
)
{
    /* Shell notification icon descriptor. */
    NOTIFYICONDATAW icon_data;

    if ((bridge_state == NULL) || (bridge_state->window_handle == NULL)) {
        return;
    }
    (void)freehand_zero_memory(&icon_data, sizeof(icon_data), sizeof(icon_data));
    icon_data.cbSize = (DWORD)sizeof(icon_data);
    icon_data.hWnd = bridge_state->window_handle;
    icon_data.uID = (UINT)FREEHAND_NOTIFY_ICON_ID;
    icon_data.uFlags = NIF_INFO | NIF_TIP;
    (void)freehand_copy_wide_text(icon_data.szTip, 128u, L"Freehand");
    (void)freehand_copy_wide_text(icon_data.szInfoTitle, 64u, (title_text != NULL) ? title_text : L"Freehand");
    (void)freehand_copy_wide_text(icon_data.szInfo, 256u, (body_text != NULL) ? body_text : L"");
    icon_data.dwInfoFlags = NIIF_INFO;
    if (!bridge_state->is_notify_icon_registered) {
        if (Shell_NotifyIconW(NIM_ADD, &icon_data) != FALSE) {
            bridge_state->is_notify_icon_registered = true;
        }
    } else {
        (void)Shell_NotifyIconW(NIM_MODIFY, &icon_data);
    }
}

freehand_status_t freehand_windows_initialize_bridge(
    freehand_windows_bridge_t *bridge_state,
    HWND window_handle,
    freehand_windows_server_t *server_state
)
{
    /* Temporary directory path output. */
    wchar_t state_directory[FREEHAND_PATH_CAPACITY];
    /* User profile default working directory. */
    wchar_t user_profile[FREEHAND_PATH_CAPACITY];
    /* Returned length from GetEnvironmentVariableW. */
    DWORD profile_length = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if (bridge_state == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_zero_memory(bridge_state, sizeof(*bridge_state), sizeof(*bridge_state));
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    bridge_state->window_handle = window_handle;
    bridge_state->server_state = server_state;
    profile_length = GetEnvironmentVariableW(L"USERPROFILE", user_profile, (DWORD)FREEHAND_PATH_CAPACITY);
    if ((profile_length > 0u) && (profile_length < (DWORD)FREEHAND_PATH_CAPACITY)) {
        (void)freehand_copy_wide_text(bridge_state->last_folder_path, (size_t)FREEHAND_PATH_CAPACITY, user_profile);
    }
    if (freehand_build_state_paths(
            state_directory,
            (size_t)FREEHAND_PATH_CAPACITY,
            bridge_state->state_file_path,
            (size_t)FREEHAND_PATH_CAPACITY) == FREEHAND_STATUS_OK) {
        freehand_load_persisted_folder(bridge_state);
    }
    return FREEHAND_STATUS_OK;
}

static freehand_status_t freehand_dispatch_invoke_rpc(
    freehand_windows_bridge_t *bridge_state,
    const char *action_name,
    const char *request_id,
    const char *request_json,
    char *response_out,
    size_t response_capacity
)
{
    /* Wide buffer for selected folder or save path. */
    wchar_t chosen_wide[FREEHAND_PATH_CAPACITY];
    /* UTF-8 buffer for RPC reply payload. */
    char chosen_utf8[FREEHAND_PATH_CAPACITY];
    /* Optional suggested filename for saveAs. */
    char name_utf8[FREEHAND_SHORT_TEXT_CAPACITY];
    /* Wide filename for saveAs. */
    wchar_t name_wide[FREEHAND_SHORT_TEXT_CAPACITY];

    if (freehand_is_text_equal(action_name, "pickFolder", 64u)) {
        if (freehand_run_folder_dialog(bridge_state->window_handle, chosen_wide, (size_t)FREEHAND_PATH_CAPACITY)
                == FREEHAND_STATUS_OK) {
            (void)freehand_copy_wide_text(bridge_state->last_folder_path, (size_t)FREEHAND_PATH_CAPACITY, chosen_wide);
            freehand_save_persisted_folder(bridge_state);
            (void)freehand_convert_wide_to_utf8(chosen_wide, chosen_utf8, sizeof(chosen_utf8));
            return freehand_build_bridge_reply_json(request_id, chosen_utf8, false, response_out, response_capacity);
        }
        return freehand_build_bridge_reply_json(request_id, "", true, response_out, response_capacity);
    }
    if (freehand_is_text_equal(action_name, "saveAs", 64u)) {
        name_wide[0] = L'\0';
        if (freehand_extract_json_string_field(request_json, "name", name_utf8, sizeof(name_utf8)) == FREEHAND_STATUS_OK) {
            (void)freehand_convert_utf8_to_wide(name_utf8, name_wide, (size_t)FREEHAND_SHORT_TEXT_CAPACITY);
        }
        if (freehand_run_save_dialog(bridge_state->window_handle, name_wide, chosen_wide, (size_t)FREEHAND_PATH_CAPACITY)
                == FREEHAND_STATUS_OK) {
            (void)freehand_convert_wide_to_utf8(chosen_wide, chosen_utf8, sizeof(chosen_utf8));
            return freehand_build_bridge_reply_json(request_id, chosen_utf8, false, response_out, response_capacity);
        }
        return freehand_build_bridge_reply_json(request_id, "", true, response_out, response_capacity);
    }
    if (freehand_is_text_equal(action_name, "lastFolder", 64u)) {
        if (bridge_state->last_folder_path[0] != L'\0') {
            (void)freehand_convert_wide_to_utf8(bridge_state->last_folder_path, chosen_utf8, sizeof(chosen_utf8));
            return freehand_build_bridge_reply_json(request_id, chosen_utf8, false, response_out, response_capacity);
        }
        return freehand_build_bridge_reply_json(request_id, "", true, response_out, response_capacity);
    }
    if (freehand_is_text_equal(action_name, "restartService", 64u)) {
        if (bridge_state->server_state != NULL) {
            (void)freehand_windows_restart_server(bridge_state->server_state);
        }
        return freehand_build_bridge_reply_json(request_id, "restarting", false, response_out, response_capacity);
    }
    if (freehand_is_text_equal(action_name, "listFonts", 64u)) {
        return freehand_handle_list_fonts_rpc(request_id, response_out, response_capacity);
    }
    if (freehand_is_text_equal(action_name, "setShortcuts", 64u)) {
        return freehand_build_bridge_reply_json(request_id, "ok", false, response_out, response_capacity);
    }
    if (freehand_is_text_equal(action_name, "checkUpdates", 64u)) {
        (void)freehand_platform_open_external_url("https://github.com/nanvasilemarius/FreeHand-NVM/releases");
        return freehand_build_bridge_reply_json(
            request_id,
            "Opened FreeHand-NVM releases page in your browser.",
            false,
            response_out,
            response_capacity
        );
    }
    return freehand_build_bridge_reply_json(request_id, "", true, response_out, response_capacity);
}

static void freehand_dispatch_oneway_action(
    freehand_windows_bridge_t *bridge_state,
    const char *action_name,
    const char *request_json
)
{
    /* Folder string from rememberFolder. */
    char folder_utf8[FREEHAND_PATH_CAPACITY];
    /* Notification title UTF-8 buffer. */
    char title_utf8[FREEHAND_SHORT_TEXT_CAPACITY];
    /* Notification body UTF-8 buffer. */
    char body_utf8[FREEHAND_SHORT_TEXT_CAPACITY];
    /* Notification title UTF-16 buffer. */
    wchar_t title_wide[FREEHAND_SHORT_TEXT_CAPACITY];
    /* Notification body UTF-16 buffer. */
    wchar_t body_wide[FREEHAND_SHORT_TEXT_CAPACITY];

    if (freehand_is_text_equal(action_name, "rememberFolder", 64u)) {
        if (freehand_extract_json_string_field(request_json, "folder", folder_utf8, sizeof(folder_utf8))
                == FREEHAND_STATUS_OK) {
            (void)freehand_convert_utf8_to_wide(
                folder_utf8,
                bridge_state->last_folder_path,
                (size_t)FREEHAND_PATH_CAPACITY
            );
            freehand_save_persisted_folder(bridge_state);
        }
        return;
    }
    if (freehand_is_text_equal(action_name, "attention", 64u) && (bridge_state->window_handle != NULL)) {
        /* Win32 window flash configuration. */
        FLASHWINFO flash_info;

        (void)freehand_zero_memory(&flash_info, sizeof(flash_info), sizeof(flash_info));
        flash_info.cbSize = (UINT)sizeof(flash_info);
        flash_info.hwnd = bridge_state->window_handle;
        flash_info.dwFlags = FLASHW_ALL | FLASHW_TIMERNOFG;
        flash_info.uCount = 3u;
        (void)FlashWindowEx(&flash_info);
        return;
    }
    if (freehand_is_text_equal(action_name, "focus", 64u) && (bridge_state->window_handle != NULL)) {
        (void)ShowWindow(bridge_state->window_handle, SW_RESTORE);
        (void)SetForegroundWindow(bridge_state->window_handle);
        return;
    }
    if (freehand_is_text_equal(action_name, "notify", 64u)) {
        title_wide[0] = L'\0';
        body_wide[0] = L'\0';
        if (freehand_extract_json_string_field(request_json, "title", title_utf8, sizeof(title_utf8)) == FREEHAND_STATUS_OK) {
            (void)freehand_convert_utf8_to_wide(title_utf8, title_wide, (size_t)FREEHAND_SHORT_TEXT_CAPACITY);
        }
        if (freehand_extract_json_string_field(request_json, "body", body_utf8, sizeof(body_utf8)) == FREEHAND_STATUS_OK) {
            (void)freehand_convert_utf8_to_wide(body_utf8, body_wide, (size_t)FREEHAND_SHORT_TEXT_CAPACITY);
        }
        freehand_post_tray_notice(bridge_state, title_wide, body_wide);
    }
}

freehand_status_t freehand_windows_dispatch_bridge_json(
    freehand_windows_bridge_t *bridge_state,
    const char *request_json,
    char *response_json_out,
    size_t response_json_capacity,
    bool *has_response_out
)
{
    /* Action string parsed from incoming JSON. */
    char action_name[64];
    /* Optional correlation identifier for invoke RPCs. */
    char request_id[64];
    /* Extraction status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((bridge_state == NULL) || (request_json == NULL) || (response_json_out == NULL) || (has_response_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    *has_response_out = false;
    response_json_out[0] = '\0';
    status = freehand_extract_json_string_field(request_json, "action", action_name, sizeof(action_name));
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    if (freehand_extract_json_string_field(request_json, "id", request_id, sizeof(request_id)) == FREEHAND_STATUS_OK) {
        *has_response_out = true;
        return freehand_dispatch_invoke_rpc(
            bridge_state,
            action_name,
            request_id,
            request_json,
            response_json_out,
            response_json_capacity
        );
    }
    freehand_dispatch_oneway_action(bridge_state, action_name, request_json);
    return FREEHAND_STATUS_OK;
}

void freehand_windows_shutdown_bridge(freehand_windows_bridge_t *bridge_state)
{
    /* Shell icon descriptor used for NIM_DELETE cleanup. */
    NOTIFYICONDATAW icon_data;

    if ((bridge_state == NULL) || (!bridge_state->is_notify_icon_registered)) {
        return;
    }
    (void)freehand_zero_memory(&icon_data, sizeof(icon_data), sizeof(icon_data));
    icon_data.cbSize = (DWORD)sizeof(icon_data);
    icon_data.hWnd = bridge_state->window_handle;
    icon_data.uID = (UINT)FREEHAND_NOTIFY_ICON_ID;
    (void)Shell_NotifyIconW(NIM_DELETE, &icon_data);
    bridge_state->is_notify_icon_registered = false;
}
