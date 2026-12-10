/**
 * @file desktop/native/platform/windows/freehand_windows_webview_abi.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Minimal pure ISO C99 COM ABI vtable declarations for Microsoft Edge WebView2 used by the
 *   Windows 11 backend, covering both EmbeddedBrowserWebView.dll (5-arg internal entry point) and
 *   WebView2Loader.dll (4-arg public wrapper).
 *
 * @role        windows-pal-com-abi
 * @invariants  exact Microsoft WebView2 vtable slot order | zero C++ dependencies | zero macros
 * @connects    <windows.h>, <objbase.h> -> this -> freehand_windows_webview.c
 * @depends
 *   - <windows.h>, <objbase.h>: Win32 HRESULT, RECT, HWND, COM IID types.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 Win64 COM ABI; Documented Deviation D-6 for COM vtable function pointers
 */

#ifndef FREEHAND_NATIVE_WINDOWS_WEBVIEW_ABI_H
#define FREEHAND_NATIVE_WINDOWS_WEBVIEW_ABI_H

#if !defined(WIN32_LEAN_AND_MEAN)
#define WIN32_LEAN_AND_MEAN (1)
#endif
#include <windows.h>
#include <objbase.h>
#include <stdint.h>

typedef struct freehand_event_registration_token {
    /* Opaque 64-bit event token returned by WebView2 subscription calls. */
    int64_t value;
} freehand_event_registration_token_t;

typedef struct freehand_core_webview2_environment freehand_core_webview2_environment_t;
typedef struct freehand_core_webview2_controller freehand_core_webview2_controller_t;
typedef struct freehand_core_webview2 freehand_core_webview2_t;
typedef struct freehand_core_webview2_settings freehand_core_webview2_settings_t;
typedef struct freehand_env_completed_handler freehand_env_completed_handler_t;
typedef struct freehand_controller_completed_handler freehand_controller_completed_handler_t;
typedef struct freehand_web_message_handler freehand_web_message_handler_t;
typedef struct freehand_web_message_args freehand_web_message_args_t;
typedef struct freehand_navigation_starting_handler freehand_navigation_starting_handler_t;
typedef struct freehand_navigation_starting_args freehand_navigation_starting_args_t;
typedef struct freehand_new_window_handler freehand_new_window_handler_t;
typedef struct freehand_new_window_args freehand_new_window_args_t;

typedef struct freehand_env_completed_handler_vtable {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(freehand_env_completed_handler_t *self, REFIID riid, void **object_out);
    ULONG (STDMETHODCALLTYPE *AddRef)(freehand_env_completed_handler_t *self);
    ULONG (STDMETHODCALLTYPE *Release)(freehand_env_completed_handler_t *self);
    HRESULT (STDMETHODCALLTYPE *Invoke)(
        freehand_env_completed_handler_t *self,
        HRESULT error_code,
        freehand_core_webview2_environment_t *created_environment
    );
} freehand_env_completed_handler_vtable_t;

struct freehand_env_completed_handler {
    /* Pointer to COM vtable for ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler. */
    const freehand_env_completed_handler_vtable_t *lpVtbl;
};

typedef struct freehand_controller_completed_handler_vtable {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(freehand_controller_completed_handler_t *self, REFIID riid, void **object_out);
    ULONG (STDMETHODCALLTYPE *AddRef)(freehand_controller_completed_handler_t *self);
    ULONG (STDMETHODCALLTYPE *Release)(freehand_controller_completed_handler_t *self);
    HRESULT (STDMETHODCALLTYPE *Invoke)(
        freehand_controller_completed_handler_t *self,
        HRESULT error_code,
        freehand_core_webview2_controller_t *created_controller
    );
} freehand_controller_completed_handler_vtable_t;

struct freehand_controller_completed_handler {
    /* Pointer to COM vtable for ICoreWebView2CreateCoreWebView2ControllerCompletedHandler. */
    const freehand_controller_completed_handler_vtable_t *lpVtbl;
};

typedef struct freehand_web_message_args_vtable {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(freehand_web_message_args_t *self, REFIID riid, void **object_out);
    ULONG (STDMETHODCALLTYPE *AddRef)(freehand_web_message_args_t *self);
    ULONG (STDMETHODCALLTYPE *Release)(freehand_web_message_args_t *self);
    HRESULT (STDMETHODCALLTYPE *get_Source)(freehand_web_message_args_t *self, LPWSTR *source_out);
    HRESULT (STDMETHODCALLTYPE *get_WebMessageAsJson)(freehand_web_message_args_t *self, LPWSTR *json_out);
    HRESULT (STDMETHODCALLTYPE *TryGetWebMessageAsString)(freehand_web_message_args_t *self, LPWSTR *text_out);
} freehand_web_message_args_vtable_t;

struct freehand_web_message_args {
    /* Pointer to COM vtable for ICoreWebView2WebMessageReceivedEventArgs. */
    const freehand_web_message_args_vtable_t *lpVtbl;
};

typedef struct freehand_web_message_handler_vtable {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(freehand_web_message_handler_t *self, REFIID riid, void **object_out);
    ULONG (STDMETHODCALLTYPE *AddRef)(freehand_web_message_handler_t *self);
    ULONG (STDMETHODCALLTYPE *Release)(freehand_web_message_handler_t *self);
    HRESULT (STDMETHODCALLTYPE *Invoke)(
        freehand_web_message_handler_t *self,
        freehand_core_webview2_t *sender,
        freehand_web_message_args_t *arguments
    );
} freehand_web_message_handler_vtable_t;

struct freehand_web_message_handler {
    /* Pointer to COM vtable for ICoreWebView2WebMessageReceivedEventHandler. */
    const freehand_web_message_handler_vtable_t *lpVtbl;
};

typedef struct freehand_navigation_starting_args_vtable {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(freehand_navigation_starting_args_t *self, REFIID riid, void **object_out);
    ULONG (STDMETHODCALLTYPE *AddRef)(freehand_navigation_starting_args_t *self);
    ULONG (STDMETHODCALLTYPE *Release)(freehand_navigation_starting_args_t *self);
    HRESULT (STDMETHODCALLTYPE *get_Uri)(freehand_navigation_starting_args_t *self, LPWSTR *uri_out);
    HRESULT (STDMETHODCALLTYPE *get_IsUserInitiated)(freehand_navigation_starting_args_t *self, BOOL *value_out);
    HRESULT (STDMETHODCALLTYPE *get_IsRedirected)(freehand_navigation_starting_args_t *self, BOOL *value_out);
    HRESULT (STDMETHODCALLTYPE *get_RequestHeaders)(freehand_navigation_starting_args_t *self, void **headers_out);
    HRESULT (STDMETHODCALLTYPE *get_Cancel)(freehand_navigation_starting_args_t *self, BOOL *cancel_out);
    HRESULT (STDMETHODCALLTYPE *put_Cancel)(freehand_navigation_starting_args_t *self, BOOL cancel_value);
    HRESULT (STDMETHODCALLTYPE *get_NavigationId)(freehand_navigation_starting_args_t *self, uint64_t *id_out);
} freehand_navigation_starting_args_vtable_t;

struct freehand_navigation_starting_args {
    /* Pointer to COM vtable for ICoreWebView2NavigationStartingEventArgs. */
    const freehand_navigation_starting_args_vtable_t *lpVtbl;
};

typedef struct freehand_navigation_starting_handler_vtable {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(freehand_navigation_starting_handler_t *self, REFIID riid, void **object_out);
    ULONG (STDMETHODCALLTYPE *AddRef)(freehand_navigation_starting_handler_t *self);
    ULONG (STDMETHODCALLTYPE *Release)(freehand_navigation_starting_handler_t *self);
    HRESULT (STDMETHODCALLTYPE *Invoke)(
        freehand_navigation_starting_handler_t *self,
        freehand_core_webview2_t *sender,
        freehand_navigation_starting_args_t *arguments
    );
} freehand_navigation_starting_handler_vtable_t;

struct freehand_navigation_starting_handler {
    /* Pointer to COM vtable for ICoreWebView2NavigationStartingEventHandler. */
    const freehand_navigation_starting_handler_vtable_t *lpVtbl;
};

typedef struct freehand_new_window_args_vtable {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(freehand_new_window_args_t *self, REFIID riid, void **object_out);
    ULONG (STDMETHODCALLTYPE *AddRef)(freehand_new_window_args_t *self);
    ULONG (STDMETHODCALLTYPE *Release)(freehand_new_window_args_t *self);
    HRESULT (STDMETHODCALLTYPE *get_Uri)(freehand_new_window_args_t *self, LPWSTR *uri_out);
    HRESULT (STDMETHODCALLTYPE *put_NewWindow)(freehand_new_window_args_t *self, freehand_core_webview2_t *new_window);
    HRESULT (STDMETHODCALLTYPE *get_NewWindow)(freehand_new_window_args_t *self, freehand_core_webview2_t **window_out);
    HRESULT (STDMETHODCALLTYPE *put_Handled)(freehand_new_window_args_t *self, BOOL handled_value);
    HRESULT (STDMETHODCALLTYPE *get_Handled)(freehand_new_window_args_t *self, BOOL *handled_out);
} freehand_new_window_args_vtable_t;

struct freehand_new_window_args {
    /* Pointer to COM vtable for ICoreWebView2NewWindowRequestedEventArgs. */
    const freehand_new_window_args_vtable_t *lpVtbl;
};

typedef struct freehand_new_window_handler_vtable {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(freehand_new_window_handler_t *self, REFIID riid, void **object_out);
    ULONG (STDMETHODCALLTYPE *AddRef)(freehand_new_window_handler_t *self);
    ULONG (STDMETHODCALLTYPE *Release)(freehand_new_window_handler_t *self);
    HRESULT (STDMETHODCALLTYPE *Invoke)(
        freehand_new_window_handler_t *self,
        freehand_core_webview2_t *sender,
        freehand_new_window_args_t *arguments
    );
} freehand_new_window_handler_vtable_t;

struct freehand_new_window_handler {
    /* Pointer to COM vtable for ICoreWebView2NewWindowRequestedEventHandler. */
    const freehand_new_window_handler_vtable_t *lpVtbl;
};

typedef struct freehand_core_webview2_environment_vtable {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(freehand_core_webview2_environment_t *self, REFIID riid, void **object_out);
    ULONG (STDMETHODCALLTYPE *AddRef)(freehand_core_webview2_environment_t *self);
    ULONG (STDMETHODCALLTYPE *Release)(freehand_core_webview2_environment_t *self);
    HRESULT (STDMETHODCALLTYPE *CreateCoreWebView2Controller)(
        freehand_core_webview2_environment_t *self,
        HWND parent_window,
        freehand_controller_completed_handler_t *handler
    );
} freehand_core_webview2_environment_vtable_t;

struct freehand_core_webview2_environment {
    /* Pointer to COM vtable for ICoreWebView2Environment. */
    const freehand_core_webview2_environment_vtable_t *lpVtbl;
};

typedef struct freehand_core_webview2_controller_vtable {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(freehand_core_webview2_controller_t *self, REFIID riid, void **object_out);
    ULONG (STDMETHODCALLTYPE *AddRef)(freehand_core_webview2_controller_t *self);
    ULONG (STDMETHODCALLTYPE *Release)(freehand_core_webview2_controller_t *self);
    HRESULT (STDMETHODCALLTYPE *get_IsVisible)(freehand_core_webview2_controller_t *self, BOOL *visible_out);
    HRESULT (STDMETHODCALLTYPE *put_IsVisible)(freehand_core_webview2_controller_t *self, BOOL visible_value);
    HRESULT (STDMETHODCALLTYPE *get_Bounds)(freehand_core_webview2_controller_t *self, RECT *bounds_out);
    HRESULT (STDMETHODCALLTYPE *put_Bounds)(freehand_core_webview2_controller_t *self, RECT bounds_value);
    HRESULT (STDMETHODCALLTYPE *get_ZoomFactor)(freehand_core_webview2_controller_t *self, double *zoom_out);
    HRESULT (STDMETHODCALLTYPE *put_ZoomFactor)(freehand_core_webview2_controller_t *self, double zoom_value);
    HRESULT (STDMETHODCALLTYPE *add_ZoomFactorChanged)(freehand_core_webview2_controller_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_ZoomFactorChanged)(freehand_core_webview2_controller_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *SetBoundsAndZoomFactor)(freehand_core_webview2_controller_t *self, RECT bounds_value, double zoom_value);
    HRESULT (STDMETHODCALLTYPE *MoveFocus)(freehand_core_webview2_controller_t *self, int reason);
    HRESULT (STDMETHODCALLTYPE *add_MoveFocusRequested)(freehand_core_webview2_controller_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_MoveFocusRequested)(freehand_core_webview2_controller_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *add_GotFocus)(freehand_core_webview2_controller_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_GotFocus)(freehand_core_webview2_controller_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *add_LostFocus)(freehand_core_webview2_controller_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_LostFocus)(freehand_core_webview2_controller_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *add_AcceleratorKeyPressed)(freehand_core_webview2_controller_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_AcceleratorKeyPressed)(freehand_core_webview2_controller_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *get_ParentWindow)(freehand_core_webview2_controller_t *self, HWND *parent_out);
    HRESULT (STDMETHODCALLTYPE *put_ParentWindow)(freehand_core_webview2_controller_t *self, HWND parent_window);
    HRESULT (STDMETHODCALLTYPE *NotifyParentWindowPositionChanged)(freehand_core_webview2_controller_t *self);
    HRESULT (STDMETHODCALLTYPE *Close)(freehand_core_webview2_controller_t *self);
    HRESULT (STDMETHODCALLTYPE *get_CoreWebView2)(freehand_core_webview2_controller_t *self, freehand_core_webview2_t **webview_out);
} freehand_core_webview2_controller_vtable_t;

struct freehand_core_webview2_controller {
    /* Pointer to COM vtable for ICoreWebView2Controller. */
    const freehand_core_webview2_controller_vtable_t *lpVtbl;
};

typedef struct freehand_core_webview2_settings_vtable {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(freehand_core_webview2_settings_t *self, REFIID riid, void **object_out);
    ULONG (STDMETHODCALLTYPE *AddRef)(freehand_core_webview2_settings_t *self);
    ULONG (STDMETHODCALLTYPE *Release)(freehand_core_webview2_settings_t *self);
    HRESULT (STDMETHODCALLTYPE *get_IsScriptEnabled)(freehand_core_webview2_settings_t *self, BOOL *value_out);
    HRESULT (STDMETHODCALLTYPE *put_IsScriptEnabled)(freehand_core_webview2_settings_t *self, BOOL value);
    HRESULT (STDMETHODCALLTYPE *get_IsWebMessageEnabled)(freehand_core_webview2_settings_t *self, BOOL *value_out);
    HRESULT (STDMETHODCALLTYPE *put_IsWebMessageEnabled)(freehand_core_webview2_settings_t *self, BOOL value);
    HRESULT (STDMETHODCALLTYPE *get_AreDefaultScriptDialogsEnabled)(freehand_core_webview2_settings_t *self, BOOL *value_out);
    HRESULT (STDMETHODCALLTYPE *put_AreDefaultScriptDialogsEnabled)(freehand_core_webview2_settings_t *self, BOOL value);
    HRESULT (STDMETHODCALLTYPE *get_IsStatusBarEnabled)(freehand_core_webview2_settings_t *self, BOOL *value_out);
    HRESULT (STDMETHODCALLTYPE *put_IsStatusBarEnabled)(freehand_core_webview2_settings_t *self, BOOL value);
    HRESULT (STDMETHODCALLTYPE *get_AreDevToolsEnabled)(freehand_core_webview2_settings_t *self, BOOL *value_out);
    HRESULT (STDMETHODCALLTYPE *put_AreDevToolsEnabled)(freehand_core_webview2_settings_t *self, BOOL value);
    HRESULT (STDMETHODCALLTYPE *get_AreDefaultContextMenusEnabled)(freehand_core_webview2_settings_t *self, BOOL *value_out);
    HRESULT (STDMETHODCALLTYPE *put_AreDefaultContextMenusEnabled)(freehand_core_webview2_settings_t *self, BOOL value);
} freehand_core_webview2_settings_vtable_t;

struct freehand_core_webview2_settings {
    /* Pointer to COM vtable for ICoreWebView2Settings. */
    const freehand_core_webview2_settings_vtable_t *lpVtbl;
};

typedef struct freehand_core_webview2_vtable {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(freehand_core_webview2_t *self, REFIID riid, void **object_out);
    ULONG (STDMETHODCALLTYPE *AddRef)(freehand_core_webview2_t *self);
    ULONG (STDMETHODCALLTYPE *Release)(freehand_core_webview2_t *self);
    HRESULT (STDMETHODCALLTYPE *get_Settings)(freehand_core_webview2_t *self, freehand_core_webview2_settings_t **settings_out);
    HRESULT (STDMETHODCALLTYPE *get_Source)(freehand_core_webview2_t *self, LPWSTR *uri_out);
    HRESULT (STDMETHODCALLTYPE *Navigate)(freehand_core_webview2_t *self, LPCWSTR uri);
    HRESULT (STDMETHODCALLTYPE *NavigateToString)(freehand_core_webview2_t *self, LPCWSTR html_content);
    HRESULT (STDMETHODCALLTYPE *add_NavigationStarting)(freehand_core_webview2_t *self, freehand_navigation_starting_handler_t *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_NavigationStarting)(freehand_core_webview2_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *add_ContentLoading)(freehand_core_webview2_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_ContentLoading)(freehand_core_webview2_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *add_SourceChanged)(freehand_core_webview2_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_SourceChanged)(freehand_core_webview2_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *add_HistoryChanged)(freehand_core_webview2_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_HistoryChanged)(freehand_core_webview2_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *add_NavigationCompleted)(freehand_core_webview2_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_NavigationCompleted)(freehand_core_webview2_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *add_FrameNavigationStarting)(freehand_core_webview2_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_FrameNavigationStarting)(freehand_core_webview2_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *add_FrameNavigationCompleted)(freehand_core_webview2_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_FrameNavigationCompleted)(freehand_core_webview2_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *add_ScriptDialogOpening)(freehand_core_webview2_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_ScriptDialogOpening)(freehand_core_webview2_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *add_PermissionRequested)(freehand_core_webview2_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_PermissionRequested)(freehand_core_webview2_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *add_ProcessFailed)(freehand_core_webview2_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_ProcessFailed)(freehand_core_webview2_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *AddScriptToExecuteOnDocumentCreated)(freehand_core_webview2_t *self, LPCWSTR javascript_text, void *handler);
    HRESULT (STDMETHODCALLTYPE *RemoveScriptToExecuteOnDocumentCreated)(freehand_core_webview2_t *self, LPCWSTR id);
    HRESULT (STDMETHODCALLTYPE *ExecuteScript)(freehand_core_webview2_t *self, LPCWSTR javascript_text, void *handler);
    HRESULT (STDMETHODCALLTYPE *CapturePreview)(freehand_core_webview2_t *self, int image_format, void *image_stream, void *handler);
    HRESULT (STDMETHODCALLTYPE *Reload)(freehand_core_webview2_t *self);
    HRESULT (STDMETHODCALLTYPE *PostWebMessageAsJson)(freehand_core_webview2_t *self, LPCWSTR message_json);
    HRESULT (STDMETHODCALLTYPE *PostWebMessageAsString)(freehand_core_webview2_t *self, LPCWSTR message_text);
    HRESULT (STDMETHODCALLTYPE *add_WebMessageReceived)(freehand_core_webview2_t *self, freehand_web_message_handler_t *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_WebMessageReceived)(freehand_core_webview2_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *CallDevToolsProtocolMethod)(freehand_core_webview2_t *self, LPCWSTR method_name, LPCWSTR parameters_json, void *handler);
    HRESULT (STDMETHODCALLTYPE *get_BrowserProcessId)(freehand_core_webview2_t *self, UINT32 *process_id_out);
    HRESULT (STDMETHODCALLTYPE *get_CanGoBack)(freehand_core_webview2_t *self, BOOL *value_out);
    HRESULT (STDMETHODCALLTYPE *get_CanGoForward)(freehand_core_webview2_t *self, BOOL *value_out);
    HRESULT (STDMETHODCALLTYPE *GoBack)(freehand_core_webview2_t *self);
    HRESULT (STDMETHODCALLTYPE *GoForward)(freehand_core_webview2_t *self);
    HRESULT (STDMETHODCALLTYPE *GetDevToolsProtocolEventReceiver)(freehand_core_webview2_t *self, LPCWSTR event_name, void **receiver_out);
    HRESULT (STDMETHODCALLTYPE *Stop)(freehand_core_webview2_t *self);
    HRESULT (STDMETHODCALLTYPE *add_NewWindowRequested)(freehand_core_webview2_t *self, freehand_new_window_handler_t *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_NewWindowRequested)(freehand_core_webview2_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *add_DocumentTitleChanged)(freehand_core_webview2_t *self, void *handler, freehand_event_registration_token_t *token_out);
    HRESULT (STDMETHODCALLTYPE *remove_DocumentTitleChanged)(freehand_core_webview2_t *self, freehand_event_registration_token_t token);
    HRESULT (STDMETHODCALLTYPE *get_DocumentTitle)(freehand_core_webview2_t *self, LPWSTR *title_out);
    HRESULT (STDMETHODCALLTYPE *AddHostObjectToScript)(freehand_core_webview2_t *self, LPCWSTR name, void *object_variant);
    HRESULT (STDMETHODCALLTYPE *RemoveHostObjectFromScript)(freehand_core_webview2_t *self, LPCWSTR name);
    HRESULT (STDMETHODCALLTYPE *OpenDevToolsWindow)(freehand_core_webview2_t *self);
} freehand_core_webview2_vtable_t;

struct freehand_core_webview2 {
    /* Pointer to COM vtable for ICoreWebView2. */
    const freehand_core_webview2_vtable_t *lpVtbl;
};

typedef HRESULT (STDAPICALLTYPE *freehand_create_webview2_env_fn)(
    LPCWSTR browser_executable_folder,
    LPCWSTR user_data_folder,
    void *environment_options,
    freehand_env_completed_handler_t *environment_created_handler
);

typedef HRESULT (STDAPICALLTYPE *freehand_create_webview2_env_internal_fn)(
    BOOL check_running_instance,
    int runtime_type,
    LPCWSTR user_data_folder,
    void *environment_options,
    freehand_env_completed_handler_t *environment_created_handler
);

#endif /* FREEHAND_NATIVE_WINDOWS_WEBVIEW_ABI_H */
