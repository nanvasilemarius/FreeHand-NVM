/**
 * @file desktop/native/platform/windows/freehand_windows_webview.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements Windows 11 Edge WebView2 hosting via EmbeddedBrowserWebView.dll (5-arg internal ABI)
 *   with WebView2Loader.dll fallback, strict COM QueryInterface IID checks, shared core bridge
 *   script injection, loopback origin confinement, and volatile token zeroization on shutdown.
 *
 * @role        windows-pal-webview
 * @invariants  zero heap | zero goto | strict COM IIDs | volatile URL/token wipe on shutdown
 * @connects    freehand_windows_webview.h & core/freehand_bridge_protocol.h -> this
 * @depends
 *   - freehand_windows_webview.h: public WebView2 host API.
 *   - core/freehand_bridge_protocol.h: shared origin check and JS bootstrap generator.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 Win64 COM STA; Documented Deviation D-6 for COM vtable callbacks
 */

#include "freehand_windows_webview.h"

#include "freehand_bridge_protocol.h"

typedef struct freehand_windows_webview_state {
    /* Main Win32 window hosting the WebView2 controller. */
    HWND parent_window;
    /* Bridge dispatcher handling incoming web messages. */
    freehand_windows_bridge_t *bridge_state;
    /* Dynamically loaded EmbeddedBrowserWebView.dll or WebView2Loader.dll. */
    HMODULE loader_module;
    /* Active WebView2 environment COM interface. */
    freehand_core_webview2_environment_t *environment;
    /* Active WebView2 controller COM interface. */
    freehand_core_webview2_controller_t *controller;
    /* Active WebView2 page COM interface. */
    freehand_core_webview2_t *webview;
    /* Pending or active local server URL (wiped with volatile zeroization on shutdown). */
    char target_url_utf8[FREEHAND_URL_CAPACITY];
    /* Allowed local loopback origin prefix enforced during navigation. */
    char allowed_origin_utf8[FREEHAND_URL_CAPACITY];
    /* True once WebView2 controller and page are initialized. */
    bool is_ready;
} freehand_windows_webview_t;

static freehand_windows_webview_t global_windows_webview;

static const GUID FREEHAND_IID_IUNKNOWN = {
    0x00000000u, 0x0000u, 0x0000u, { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
static const GUID FREEHAND_IID_ENV_HANDLER = {
    0x4e8a3389u, 0xc9d8u, 0x4bd2u, { 0xb6u, 0xb5u, 0x12u, 0x4fu, 0xeeu, 0x6cu, 0xc1u, 0x4du }
};
static const GUID FREEHAND_IID_CTRL_HANDLER = {
    0x6c4819f3u, 0xc9b7u, 0x4260u, { 0x81u, 0x27u, 0xc9u, 0xf5u, 0xbdu, 0xe7u, 0xf6u, 0x8cu }
};
static const GUID FREEHAND_IID_MSG_HANDLER = {
    0x57213f19u, 0x00e6u, 0x49fau, { 0x8eu, 0x07u, 0x89u, 0x8eu, 0xa0u, 0x1eu, 0xcbu, 0xd2u }
};
static const GUID FREEHAND_IID_NAV_HANDLER = {
    0x9adbe429u, 0xf36du, 0x432bu, { 0x9du, 0xdcu, 0xf8u, 0x88u, 0x1fu, 0xbdu, 0x76u, 0xe3u }
};
static const GUID FREEHAND_IID_WIN_HANDLER = {
    0xd4c185feu, 0xc81cu, 0x4989u, { 0x97u, 0xafu, 0x2du, 0x3fu, 0xa7u, 0xabu, 0x56u, 0x51u }
};

static freehand_status_t freehand_probe_registry_version(
    HKEY root_key,
    const wchar_t *subkey_path,
    wchar_t *version_out,
    size_t version_capacity
)
{
    /* Opened registry key handle. */
    HKEY opened_key = NULL;
    /* Registry value type returned by RegQueryValueExW. */
    DWORD value_type = 0u;
    /* Buffer size in bytes passed to RegQueryValueExW. */
    DWORD byte_count = (DWORD)((version_capacity - 1u) * sizeof(wchar_t));
    /* Win32 registry status code. */
    LONG reg_status = ERROR_FILE_NOT_FOUND;

    version_out[0] = L'\0';
    reg_status = RegOpenKeyExW(root_key, subkey_path, 0u, KEY_READ, &opened_key);
    if (reg_status != ERROR_SUCCESS) {
        return FREEHAND_STATUS_NOT_FOUND;
    }
    reg_status = RegQueryValueExW(opened_key, L"pv", NULL, &value_type, (LPBYTE)version_out, &byte_count);
    (void)RegCloseKey(opened_key);
    if ((reg_status != ERROR_SUCCESS) || (value_type != REG_SZ) || (version_out[0] == L'\0')) {
        version_out[0] = L'\0';
        return FREEHAND_STATUS_NOT_FOUND;
    }
    version_out[version_capacity - 1u] = L'\0';
    return FREEHAND_STATUS_OK;
}

static freehand_status_t freehand_try_runtime_root(
    const wchar_t *env_var_name,
    const wchar_t *version_text,
    wchar_t *runtime_dir_out,
    size_t runtime_dir_capacity,
    wchar_t *dll_path_out,
    size_t dll_path_capacity
)
{
    /* Base installation root read from environment. */
    wchar_t base_root[FREEHAND_PATH_CAPACITY];
    /* Candidate versioned WebView2 directory. */
    wchar_t candidate_dir[FREEHAND_PATH_CAPACITY];
    /* Candidate EmbeddedBrowserWebView.dll path. */
    wchar_t candidate_dll[FREEHAND_PATH_CAPACITY];
    /* Length returned by GetEnvironmentVariableW. */
    DWORD env_len = GetEnvironmentVariableW(env_var_name, base_root, (DWORD)FREEHAND_PATH_CAPACITY);
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_NOT_FOUND;

    if ((env_len == 0u) || (env_len >= (DWORD)FREEHAND_PATH_CAPACITY)) {
        return FREEHAND_STATUS_NOT_FOUND;
    }
    status = freehand_copy_wide_text(candidate_dir, (size_t)FREEHAND_PATH_CAPACITY, base_root);
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_wide_text(candidate_dir, (size_t)FREEHAND_PATH_CAPACITY, L"\\Microsoft\\EdgeWebView\\Application\\");
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_wide_text(candidate_dir, (size_t)FREEHAND_PATH_CAPACITY, version_text);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_copy_wide_text(candidate_dll, (size_t)FREEHAND_PATH_CAPACITY, candidate_dir);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_wide_text(candidate_dll, (size_t)FREEHAND_PATH_CAPACITY, L"\\EBWebView\\x64\\EmbeddedBrowserWebView.dll");
    }
    if ((status == FREEHAND_STATUS_OK) && freehand_is_windows_file_present(candidate_dll)) {
        status = freehand_copy_wide_text(runtime_dir_out, runtime_dir_capacity, candidate_dir);
        if (status == FREEHAND_STATUS_OK) {
            status = freehand_copy_wide_text(dll_path_out, dll_path_capacity, candidate_dll);
        }
        return status;
    }
    return FREEHAND_STATUS_NOT_FOUND;
}

freehand_status_t freehand_windows_discover_webview2(
    wchar_t *runtime_directory_out,
    size_t runtime_directory_capacity,
    wchar_t *loader_dll_path_out,
    size_t loader_dll_path_capacity
)
{
    /* Evergreen Edge WebView2 version string from registry. */
    wchar_t version_text[FREEHAND_SHORT_TEXT_CAPACITY];
    /* WOW6432Node EdgeUpdate client key. */
    const wchar_t *wow64_key = L"SOFTWARE\\WOW6432Node\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
    /* Native EdgeUpdate client key. */
    const wchar_t *native_key = L"SOFTWARE\\Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}";
    /* Discovery status code. */
    freehand_status_t status = FREEHAND_STATUS_NOT_FOUND;

    if ((runtime_directory_out == NULL) || (loader_dll_path_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    runtime_directory_out[0] = L'\0';
    loader_dll_path_out[0] = L'\0';
    status = freehand_probe_registry_version(HKEY_LOCAL_MACHINE, wow64_key, version_text, (size_t)FREEHAND_SHORT_TEXT_CAPACITY);
    if (status != FREEHAND_STATUS_OK) {
        status = freehand_probe_registry_version(HKEY_LOCAL_MACHINE, native_key, version_text, (size_t)FREEHAND_SHORT_TEXT_CAPACITY);
    }
    if (status != FREEHAND_STATUS_OK) {
        status = freehand_probe_registry_version(HKEY_CURRENT_USER, native_key, version_text, (size_t)FREEHAND_SHORT_TEXT_CAPACITY);
    }
    if (status != FREEHAND_STATUS_OK) {
        return FREEHAND_STATUS_NOT_FOUND;
    }
    if (freehand_try_runtime_root(L"ProgramFiles(x86)", version_text, runtime_directory_out, runtime_directory_capacity,
            loader_dll_path_out, loader_dll_path_capacity) == FREEHAND_STATUS_OK) {
        return FREEHAND_STATUS_OK;
    }
    if (freehand_try_runtime_root(L"ProgramFiles", version_text, runtime_directory_out, runtime_directory_capacity,
            loader_dll_path_out, loader_dll_path_capacity) == FREEHAND_STATUS_OK) {
        return FREEHAND_STATUS_OK;
    }
    return freehand_try_runtime_root(L"LOCALAPPDATA", version_text, runtime_directory_out, runtime_directory_capacity,
        loader_dll_path_out, loader_dll_path_capacity);
}

/* Documented Deviation D-6: static COM handler vtable methods mandated by WebView2 COM ABI. */
static ULONG STDMETHODCALLTYPE freehand_static_add_ref(void *self)
{
    (void)self;
    return 1u;
}

static ULONG STDMETHODCALLTYPE freehand_static_release(void *self)
{
    (void)self;
    return 1u;
}

static HRESULT freehand_query_exact_iid(void *self, REFIID riid, const GUID *expected_iid, void **object_out)
{
    if (object_out == NULL) {
        return E_POINTER;
    }
    *object_out = NULL;
    if ((riid != NULL)
            && (freehand_is_memory_equal_constant_time(riid, &FREEHAND_IID_IUNKNOWN, sizeof(GUID))
                || freehand_is_memory_equal_constant_time(riid, expected_iid, sizeof(GUID)))) {
        *object_out = self;
        return S_OK;
    }
    return E_NOINTERFACE;
}

static HRESULT STDMETHODCALLTYPE freehand_qi_env(freehand_env_completed_handler_t *self, REFIID riid, void **out)
{
    return freehand_query_exact_iid(self, riid, &FREEHAND_IID_ENV_HANDLER, out);
}

static HRESULT STDMETHODCALLTYPE freehand_qi_ctrl(freehand_controller_completed_handler_t *self, REFIID riid, void **out)
{
    return freehand_query_exact_iid(self, riid, &FREEHAND_IID_CTRL_HANDLER, out);
}

static HRESULT STDMETHODCALLTYPE freehand_qi_msg(freehand_web_message_handler_t *self, REFIID riid, void **out)
{
    return freehand_query_exact_iid(self, riid, &FREEHAND_IID_MSG_HANDLER, out);
}

static HRESULT STDMETHODCALLTYPE freehand_qi_nav(freehand_navigation_starting_handler_t *self, REFIID riid, void **out)
{
    return freehand_query_exact_iid(self, riid, &FREEHAND_IID_NAV_HANDLER, out);
}

static HRESULT STDMETHODCALLTYPE freehand_qi_win(freehand_new_window_handler_t *self, REFIID riid, void **out)
{
    return freehand_query_exact_iid(self, riid, &FREEHAND_IID_WIN_HANDLER, out);
}

static HRESULT STDMETHODCALLTYPE freehand_on_web_message(
    freehand_web_message_handler_t *self,
    freehand_core_webview2_t *sender,
    freehand_web_message_args_t *arguments
)
{
    /* COM-allocated UTF-16 JSON payload from the page. */
    LPWSTR raw_json_wide = NULL;
    /* UTF-8 request JSON buffer. */
    char request_utf8[FREEHAND_MESSAGE_CAPACITY];
    /* UTF-8 reply JSON buffer. */
    char response_utf8[FREEHAND_MESSAGE_CAPACITY];
    /* UTF-16 reply JSON buffer posted back to WebView2. */
    wchar_t response_wide[FREEHAND_MESSAGE_CAPACITY];
    /* True when the request expects a JSON reply. */
    bool has_response = false;

    (void)self;
    if ((sender == NULL) || (arguments == NULL) || (global_windows_webview.bridge_state == NULL)) {
        return S_OK;
    }
    if (FAILED(arguments->lpVtbl->get_WebMessageAsJson(arguments, &raw_json_wide)) || (raw_json_wide == NULL)) {
        return S_OK;
    }
    if (freehand_convert_wide_to_utf8(raw_json_wide, request_utf8, sizeof(request_utf8)) == FREEHAND_STATUS_OK) {
        (void)freehand_windows_dispatch_bridge_json(
            global_windows_webview.bridge_state,
            request_utf8,
            response_utf8,
            sizeof(response_utf8),
            &has_response
        );
        if (has_response && (freehand_convert_utf8_to_wide(response_utf8, response_wide, (size_t)FREEHAND_MESSAGE_CAPACITY)
                == FREEHAND_STATUS_OK)) {
            (void)sender->lpVtbl->PostWebMessageAsJson(sender, response_wide);
        }
    }
    CoTaskMemFree(raw_json_wide);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE freehand_on_navigation_starting(
    freehand_navigation_starting_handler_t *self,
    freehand_core_webview2_t *sender,
    freehand_navigation_starting_args_t *arguments
)
{
    /* COM-allocated target URI. */
    LPWSTR uri_wide = NULL;
    /* UTF-8 conversion of target URI for core origin guard. */
    char uri_utf8[FREEHAND_URL_CAPACITY];

    (void)self;
    (void)sender;
    if (arguments == NULL) {
        return S_OK;
    }
    if (SUCCEEDED(arguments->lpVtbl->get_Uri(arguments, &uri_wide)) && (uri_wide != NULL)) {
        if (freehand_convert_wide_to_utf8(uri_wide, uri_utf8, sizeof(uri_utf8)) == FREEHAND_STATUS_OK) {
            if (!freehand_has_text_prefix(uri_utf8, "about:blank", sizeof(uri_utf8))
                    && !freehand_is_allowed_loopback_url_utf8(uri_utf8, global_windows_webview.allowed_origin_utf8)) {
                (void)arguments->lpVtbl->put_Cancel(arguments, TRUE);
                (void)freehand_platform_open_external_url(uri_utf8);
            }
        }
        CoTaskMemFree(uri_wide);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE freehand_on_new_window(
    freehand_new_window_handler_t *self,
    freehand_core_webview2_t *sender,
    freehand_new_window_args_t *arguments
)
{
    /* COM-allocated popup URI. */
    LPWSTR uri_wide = NULL;
    /* UTF-8 conversion of popup URI. */
    char uri_utf8[FREEHAND_URL_CAPACITY];

    (void)self;
    (void)sender;
    if (arguments == NULL) {
        return S_OK;
    }
    (void)arguments->lpVtbl->put_Handled(arguments, TRUE);
    if (SUCCEEDED(arguments->lpVtbl->get_Uri(arguments, &uri_wide)) && (uri_wide != NULL)) {
        if (freehand_convert_wide_to_utf8(uri_wide, uri_utf8, sizeof(uri_utf8)) == FREEHAND_STATUS_OK) {
            (void)freehand_platform_open_external_url(uri_utf8);
        }
        CoTaskMemFree(uri_wide);
    }
    return S_OK;
}

static const freehand_web_message_handler_vtable_t global_msg_vtable = {
    freehand_qi_msg,
    (ULONG (STDMETHODCALLTYPE *)(freehand_web_message_handler_t *))freehand_static_add_ref,
    (ULONG (STDMETHODCALLTYPE *)(freehand_web_message_handler_t *))freehand_static_release,
    freehand_on_web_message
};
static freehand_web_message_handler_t global_msg_handler = { &global_msg_vtable };

static const freehand_navigation_starting_handler_vtable_t global_nav_vtable = {
    freehand_qi_nav,
    (ULONG (STDMETHODCALLTYPE *)(freehand_navigation_starting_handler_t *))freehand_static_add_ref,
    (ULONG (STDMETHODCALLTYPE *)(freehand_navigation_starting_handler_t *))freehand_static_release,
    freehand_on_navigation_starting
};
static freehand_navigation_starting_handler_t global_nav_handler = { &global_nav_vtable };

static const freehand_new_window_handler_vtable_t global_win_vtable = {
    freehand_qi_win,
    (ULONG (STDMETHODCALLTYPE *)(freehand_new_window_handler_t *))freehand_static_add_ref,
    (ULONG (STDMETHODCALLTYPE *)(freehand_new_window_handler_t *))freehand_static_release,
    freehand_on_new_window
};
static freehand_new_window_handler_t global_win_handler = { &global_win_vtable };

static void freehand_inject_windows_bridge_script(freehand_core_webview2_t *webview)
{
    /* UTF-8 bootstrap script built by OS-independent core protocol. */
    char script_utf8[FREEHAND_MESSAGE_CAPACITY];
    /* UTF-16 bootstrap script passed to AddScriptToExecuteOnDocumentCreated. */
    wchar_t script_wide[FREEHAND_MESSAGE_CAPACITY];
    /* Assembly status code. */
    freehand_status_t status = freehand_build_bridge_bootstrap_script(
        freehand_platform_identifier(),
        "window.chrome.webview.postMessage(obj)",
        "window.chrome.webview.addEventListener('message',(e)=>window.__freehandReceive(e.data));",
        script_utf8,
        sizeof(script_utf8)
    );

    if ((status == FREEHAND_STATUS_OK)
            && (freehand_convert_utf8_to_wide(script_utf8, script_wide, (size_t)FREEHAND_MESSAGE_CAPACITY)
                == FREEHAND_STATUS_OK)) {
        (void)webview->lpVtbl->AddScriptToExecuteOnDocumentCreated(webview, script_wide, NULL);
    }
}

static HRESULT STDMETHODCALLTYPE freehand_on_controller_created(
    freehand_controller_completed_handler_t *self,
    HRESULT error_code,
    freehand_core_webview2_controller_t *created_controller
)
{
    /* WebView2 settings COM interface. */
    freehand_core_webview2_settings_t *settings = NULL;
    /* Event subscription registration token. */
    freehand_event_registration_token_t token;
    /* UTF-16 URL buffer when navigating immediately. */
    wchar_t url_wide[FREEHAND_URL_CAPACITY];

    (void)self;
    if (FAILED(error_code) || (created_controller == NULL)) {
        return S_OK;
    }
    global_windows_webview.controller = created_controller;
    (void)created_controller->lpVtbl->AddRef(created_controller);
    if (SUCCEEDED(created_controller->lpVtbl->get_CoreWebView2(created_controller, &global_windows_webview.webview))
            && (global_windows_webview.webview != NULL)) {
        if (SUCCEEDED(global_windows_webview.webview->lpVtbl->get_Settings(global_windows_webview.webview, &settings))
                && (settings != NULL)) {
            (void)settings->lpVtbl->put_IsScriptEnabled(settings, TRUE);
            (void)settings->lpVtbl->put_IsWebMessageEnabled(settings, TRUE);
            (void)settings->lpVtbl->put_IsStatusBarEnabled(settings, FALSE);
            (void)settings->lpVtbl->Release(settings);
        }
        freehand_inject_windows_bridge_script(global_windows_webview.webview);
        (void)global_windows_webview.webview->lpVtbl->add_WebMessageReceived(global_windows_webview.webview, &global_msg_handler, &token);
        (void)global_windows_webview.webview->lpVtbl->add_NavigationStarting(global_windows_webview.webview, &global_nav_handler, &token);
        (void)global_windows_webview.webview->lpVtbl->add_NewWindowRequested(global_windows_webview.webview, &global_win_handler, &token);
        global_windows_webview.is_ready = true;
        (void)created_controller->lpVtbl->put_IsVisible(created_controller, TRUE);
        freehand_windows_resize_webview(global_windows_webview.parent_window);
        if ((global_windows_webview.target_url_utf8[0] != '\0')
                && (freehand_convert_utf8_to_wide(global_windows_webview.target_url_utf8, url_wide, (size_t)FREEHAND_URL_CAPACITY)
                    == FREEHAND_STATUS_OK)) {
            (void)global_windows_webview.webview->lpVtbl->Navigate(global_windows_webview.webview, url_wide);
            (void)freehand_zero_memory(url_wide, sizeof(url_wide), sizeof(url_wide));
        }
    }
    return S_OK;
}

static const freehand_controller_completed_handler_vtable_t global_ctrl_vtable = {
    freehand_qi_ctrl,
    (ULONG (STDMETHODCALLTYPE *)(freehand_controller_completed_handler_t *))freehand_static_add_ref,
    (ULONG (STDMETHODCALLTYPE *)(freehand_controller_completed_handler_t *))freehand_static_release,
    freehand_on_controller_created
};
static freehand_controller_completed_handler_t global_ctrl_handler = { &global_ctrl_vtable };

static HRESULT STDMETHODCALLTYPE freehand_on_env_created(
    freehand_env_completed_handler_t *self,
    HRESULT error_code,
    freehand_core_webview2_environment_t *created_environment
)
{
    (void)self;
    if (FAILED(error_code) || (created_environment == NULL)) {
        return S_OK;
    }
    global_windows_webview.environment = created_environment;
    (void)created_environment->lpVtbl->AddRef(created_environment);
    (void)created_environment->lpVtbl->CreateCoreWebView2Controller(
        created_environment,
        global_windows_webview.parent_window,
        &global_ctrl_handler
    );
    return S_OK;
}

static const freehand_env_completed_handler_vtable_t global_env_vtable = {
    freehand_qi_env,
    (ULONG (STDMETHODCALLTYPE *)(freehand_env_completed_handler_t *))freehand_static_add_ref,
    (ULONG (STDMETHODCALLTYPE *)(freehand_env_completed_handler_t *))freehand_static_release,
    freehand_on_env_created
};
static freehand_env_completed_handler_t global_env_handler = { &global_env_vtable };

static void freehand_build_user_data_folder(wchar_t *folder_out, size_t folder_capacity)
{
    /* %LOCALAPPDATA% base path. */
    wchar_t local_app_data[FREEHAND_PATH_CAPACITY];
    /* Returned length from GetEnvironmentVariableW. */
    DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local_app_data, (DWORD)FREEHAND_PATH_CAPACITY);

    folder_out[0] = L'\0';
    if ((length > 0u) && (length < (DWORD)FREEHAND_PATH_CAPACITY)) {
        if (freehand_copy_wide_text(folder_out, folder_capacity, local_app_data) == FREEHAND_STATUS_OK) {
            (void)freehand_append_wide_text(folder_out, folder_capacity, L"\\Freehand\\WebView2");
        }
    }
}

freehand_status_t freehand_windows_initialize_webview(
    HWND parent_window,
    freehand_windows_bridge_t *bridge_state
)
{
    /* Discovered Evergreen runtime directory. */
    wchar_t runtime_dir[FREEHAND_PATH_CAPACITY];
    /* Discovered EmbeddedBrowserWebView.dll path. */
    wchar_t dll_path[FREEHAND_PATH_CAPACITY];
    /* WebView2 user profile directory. */
    wchar_t user_data[FREEHAND_PATH_CAPACITY];
    /* Public WebView2Loader.dll symbol if present. */
    FARPROC public_symbol = NULL;
    /* Internal EmbeddedBrowserWebView.dll symbol. */
    FARPROC internal_symbol = NULL;
    /* Typed 4-arg wrapper function pointer. */
    freehand_create_webview2_env_fn create_public = NULL;
    /* Typed 5-arg internal function pointer. */
    freehand_create_webview2_env_internal_fn create_internal = NULL;

    if ((parent_window == NULL) || (bridge_state == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_zero_memory(&global_windows_webview, sizeof(global_windows_webview), sizeof(global_windows_webview));
    global_windows_webview.parent_window = parent_window;
    global_windows_webview.bridge_state = bridge_state;

    if (freehand_windows_discover_webview2(runtime_dir, (size_t)FREEHAND_PATH_CAPACITY, dll_path, (size_t)FREEHAND_PATH_CAPACITY)
            == FREEHAND_STATUS_OK) {
        global_windows_webview.loader_module = LoadLibraryW(dll_path);
    }
    if (global_windows_webview.loader_module == NULL) {
        global_windows_webview.loader_module = LoadLibraryW(L"WebView2Loader.dll");
        runtime_dir[0] = L'\0';
    }
    if (global_windows_webview.loader_module == NULL) {
        return FREEHAND_STATUS_NOT_FOUND;
    }
    freehand_build_user_data_folder(user_data, (size_t)FREEHAND_PATH_CAPACITY);
    public_symbol = GetProcAddress(global_windows_webview.loader_module, "CreateCoreWebView2EnvironmentWithOptions");
    if (public_symbol != NULL) {
        (void)freehand_copy_memory(&create_public, sizeof(create_public), &public_symbol, sizeof(public_symbol));
        return SUCCEEDED(create_public(
            (runtime_dir[0] != L'\0') ? runtime_dir : NULL,
            (user_data[0] != L'\0') ? user_data : NULL,
            NULL,
            &global_env_handler)) ? FREEHAND_STATUS_OK : FREEHAND_STATUS_SYSTEM_ERROR;
    }
    internal_symbol = GetProcAddress(global_windows_webview.loader_module, "CreateWebViewEnvironmentWithOptionsInternal");
    if (internal_symbol == NULL) {
        (void)FreeLibrary(global_windows_webview.loader_module);
        global_windows_webview.loader_module = NULL;
        return FREEHAND_STATUS_NOT_FOUND;
    }
    (void)freehand_copy_memory(&create_internal, sizeof(create_internal), &internal_symbol, sizeof(internal_symbol));
    return SUCCEEDED(create_internal(
        TRUE,
        0,
        (user_data[0] != L'\0') ? user_data : NULL,
        NULL,
        &global_env_handler)) ? FREEHAND_STATUS_OK : FREEHAND_STATUS_SYSTEM_ERROR;
}

freehand_status_t freehand_windows_navigate_webview(
    const char *server_url_utf8,
    const char *allowed_origin_utf8
)
{
    /* UTF-16 URL buffer for WebView2 Navigate call. */
    wchar_t url_wide[FREEHAND_URL_CAPACITY];
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((server_url_utf8 == NULL) || (allowed_origin_utf8 == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (!freehand_is_allowed_loopback_url_utf8(server_url_utf8, allowed_origin_utf8)) {
        return FREEHAND_STATUS_ORIGIN_REJECTED;
    }
    status = freehand_copy_text(global_windows_webview.target_url_utf8, sizeof(global_windows_webview.target_url_utf8), server_url_utf8);
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_copy_text(global_windows_webview.allowed_origin_utf8, sizeof(global_windows_webview.allowed_origin_utf8), allowed_origin_utf8);
    }
    if ((status == FREEHAND_STATUS_OK) && global_windows_webview.is_ready && (global_windows_webview.webview != NULL)) {
        if (freehand_convert_utf8_to_wide(server_url_utf8, url_wide, (size_t)FREEHAND_URL_CAPACITY) == FREEHAND_STATUS_OK) {
            (void)global_windows_webview.webview->lpVtbl->Navigate(global_windows_webview.webview, url_wide);
            (void)freehand_zero_memory(url_wide, sizeof(url_wide), sizeof(url_wide));
        }
    }
    return status;
}

void freehand_windows_resize_webview(HWND parent_window)
{
    /* Client rectangle of the Win32 host window. */
    RECT client_bounds;

    if ((parent_window == NULL) || (global_windows_webview.controller == NULL)) {
        return;
    }
    if (GetClientRect(parent_window, &client_bounds) != FALSE) {
        (void)global_windows_webview.controller->lpVtbl->put_Bounds(global_windows_webview.controller, client_bounds);
    }
}

void freehand_windows_send_menu_command(const char *command_name)
{
    /* UTF-8 command JSON built by core protocol. */
    char payload_utf8[FREEHAND_SHORT_TEXT_CAPACITY];
    /* UTF-16 command JSON posted to WebView2. */
    wchar_t payload_wide[FREEHAND_SHORT_TEXT_CAPACITY];

    if ((command_name == NULL) || (!global_windows_webview.is_ready) || (global_windows_webview.webview == NULL)) {
        return;
    }
    if ((freehand_build_menu_command_json(command_name, payload_utf8, sizeof(payload_utf8)) == FREEHAND_STATUS_OK)
            && (freehand_convert_utf8_to_wide(payload_utf8, payload_wide, (size_t)FREEHAND_SHORT_TEXT_CAPACITY)
                == FREEHAND_STATUS_OK)) {
        (void)global_windows_webview.webview->lpVtbl->PostWebMessageAsJson(global_windows_webview.webview, payload_wide);
    }
}

void freehand_windows_reload_webview(void)
{
    if (global_windows_webview.is_ready && (global_windows_webview.webview != NULL)) {
        (void)global_windows_webview.webview->lpVtbl->Reload(global_windows_webview.webview);
    }
}

void freehand_windows_open_devtools(void)
{
    if (global_windows_webview.is_ready && (global_windows_webview.webview != NULL)) {
        (void)global_windows_webview.webview->lpVtbl->OpenDevToolsWindow(global_windows_webview.webview);
    }
}

void freehand_windows_shutdown_webview(void)
{
    global_windows_webview.is_ready = false;
    if (global_windows_webview.webview != NULL) {
        (void)global_windows_webview.webview->lpVtbl->Release(global_windows_webview.webview);
        global_windows_webview.webview = NULL;
    }
    if (global_windows_webview.controller != NULL) {
        (void)global_windows_webview.controller->lpVtbl->Close(global_windows_webview.controller);
        (void)global_windows_webview.controller->lpVtbl->Release(global_windows_webview.controller);
        global_windows_webview.controller = NULL;
    }
    if (global_windows_webview.environment != NULL) {
        (void)global_windows_webview.environment->lpVtbl->Release(global_windows_webview.environment);
        global_windows_webview.environment = NULL;
    }
    if (global_windows_webview.loader_module != NULL) {
        (void)FreeLibrary(global_windows_webview.loader_module);
        global_windows_webview.loader_module = NULL;
    }
    (void)freehand_zero_memory(global_windows_webview.target_url_utf8, sizeof(global_windows_webview.target_url_utf8), sizeof(global_windows_webview.target_url_utf8));
    (void)freehand_zero_memory(global_windows_webview.allowed_origin_utf8, sizeof(global_windows_webview.allowed_origin_utf8), sizeof(global_windows_webview.allowed_origin_utf8));
}
