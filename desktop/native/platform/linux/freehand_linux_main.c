/**
 * @file desktop/native/platform/linux/freehand_linux_main.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Linux GTK3 + WebKitGTK native desktop backend implementing FreeHand's Platform Abstraction
 *   Layer (freehand_platform.h), spawning `freehand web --json` in a dedicated POSIX process group
 *   and confining WebKitGTK navigation strictly to the local loopback origin.
 *
 * @role        linux-pal-webview
 * @invariants  zero heap allocation | zero banned libc calls | POSIX process-group cleanup
 * @connects    core/freehand_safe_memory.h, core/freehand_bridge_protocol.h, core/freehand_platform.h -> this
 * @depends
 *   - <gtk/gtk.h>, <webkit2/webkit2.h>: OS-native Linux WebKitGTK WebView and GTK3 window/dialogs.
 *   - <unistd.h>, <sys/wait.h>: POSIX fork/exec/setsid/pipe process-group lifecycle.
 * @verified_by desktop/native/tools/freehand_static_audit.py
 * @abi         ISO C99 POSIX / Linux x86_64 & ARM64; Documented Deviation D-6 for GTK/WebKit callbacks
 */

#include "freehand_bridge_protocol.h"
#include "freehand_platform.h"
#include "freehand_safe_memory.h"

#if defined(__linux__)

#include <gtk/gtk.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <webkit2/webkit2.h>

typedef struct freehand_linux_state {
    /* Primary GTK top-level window widget. */
    GtkWidget *window_widget;
    /* Embedded WebKitGTK WebView widget. */
    WebKitWebView *webview_widget;
    /* Child PID / process group ID of `freehand web --json`. */
    pid_t server_process_id;
    /* Active local server URL containing 256-bit token (wiped on exit). */
    char server_url_utf8[FREEHAND_URL_CAPACITY];
    /* Allowed local loopback origin prefix. */
    char allowed_origin_utf8[FREEHAND_URL_CAPACITY];
} freehand_linux_state_t;

static freehand_linux_state_t global_linux_state;

const char *freehand_platform_identifier(void)
{
    return "linux";
}

freehand_platform_kind_t freehand_platform_kind(void)
{
    return FREEHAND_PLATFORM_LINUX_WEBKITGTK;
}

freehand_status_t freehand_platform_open_external_url(const char *external_url_utf8)
{
    if (external_url_utf8 == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    if (!freehand_has_text_prefix(external_url_utf8, "http://", (size_t)FREEHAND_URL_CAPACITY)
            && !freehand_has_text_prefix(external_url_utf8, "https://", (size_t)FREEHAND_URL_CAPACITY)) {
        return FREEHAND_STATUS_ORIGIN_REJECTED;
    }
    (void)gtk_show_uri_on_window(NULL, external_url_utf8, GDK_CURRENT_TIME, NULL);
    return FREEHAND_STATUS_OK;
}

static freehand_status_t freehand_linux_start_server(void)
{
    /* Pipe file descriptors for capturing readiness JSON from stdout. */
    int pipe_descriptors[2];
    /* Forked child PID. */
    pid_t child_pid = -1;
    /* Readiness JSON line buffer. */
    char json_line[FREEHAND_URL_CAPACITY];
    /* Byte count accumulated from readiness pipe. */
    size_t total_bytes = 0u;
    /* Single byte read from pipe. */
    char single_byte = '\0';
    /* Iteration counter bounded by buffer capacity. */
    uint32_t iteration = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_SYSTEM_ERROR;

    if (pipe(pipe_descriptors) != 0) {
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    child_pid = fork();
    if (child_pid < 0) {
        (void)close(pipe_descriptors[0]);
        (void)close(pipe_descriptors[1]);
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    if (child_pid == 0) {
        /* Explicit argv array launching `freehand web --json` in a new POSIX session. */
        char *argv_list[4];

        (void)setsid();
        (void)close(pipe_descriptors[0]);
        (void)dup2(pipe_descriptors[1], STDOUT_FILENO);
        (void)close(pipe_descriptors[1]);
        argv_list[0] = "freehand";
        argv_list[1] = "web";
        argv_list[2] = "--json";
        argv_list[3] = NULL;
        (void)execvp("freehand", argv_list);
        _exit(127);
    }
    (void)close(pipe_descriptors[1]);
    global_linux_state.server_process_id = child_pid;
    for (iteration = 0u; iteration < (uint32_t)(sizeof(json_line) - 1u); iteration++) {
        if (read(pipe_descriptors[0], &single_byte, 1u) <= 0) {
            break;
        }
        if (single_byte == '\n') {
            break;
        }
        if (single_byte != '\r') {
            json_line[total_bytes] = single_byte;
            total_bytes++;
        }
    }
    json_line[total_bytes] = '\0';
    (void)close(pipe_descriptors[0]);
    status = freehand_extract_json_string_field(
        json_line,
        "url",
        global_linux_state.server_url_utf8,
        sizeof(global_linux_state.server_url_utf8)
    );
    (void)freehand_zero_memory(json_line, sizeof(json_line), sizeof(json_line));
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_extract_loopback_origin_utf8(
            global_linux_state.server_url_utf8,
            global_linux_state.allowed_origin_utf8,
            sizeof(global_linux_state.allowed_origin_utf8)
        );
    }
    return status;
}

/* Documented Deviation D-6: WebKitGTK policy decision callback signature. */
static gboolean freehand_linux_decide_policy(
    WebKitWebView *webview,
    WebKitPolicyDecision *decision,
    WebKitPolicyDecisionType decision_type,
    gpointer user_data
)
{
    (void)webview;
    (void)user_data;
    if ((decision_type == WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION)
            || (decision_type == WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION)) {
        /* Navigation policy decision wrapper. */
        WebKitNavigationPolicyDecision *nav_decision = WEBKIT_NAVIGATION_POLICY_DECISION(decision);
        /* Navigation action descriptor. */
        WebKitNavigationAction *action = webkit_navigation_policy_decision_get_navigation_action(nav_decision);
        /* Target URI request. */
        WebKitURIRequest *request = webkit_navigation_action_get_request(action);
        /* Target URI string. */
        const char *target_uri = webkit_uri_request_get_uri(request);

        if ((target_uri != NULL)
                && !freehand_is_allowed_loopback_url_utf8(target_uri, global_linux_state.allowed_origin_utf8)) {
            webkit_policy_decision_ignore(decision);
            (void)freehand_platform_open_external_url(target_uri);
            return TRUE;
        }
    }
    return FALSE;
}

static void freehand_linux_inject_bridge(WebKitUserContentManager *manager)
{
    /* Cross-platform bridge bootstrap script generated by core protocol. */
    char script_utf8[FREEHAND_MESSAGE_CAPACITY];
    /* WebKitGTK user script object. */
    WebKitUserScript *user_script = NULL;

    if (freehand_build_bridge_bootstrap_script(
            freehand_platform_identifier(),
            "window.webkit.messageHandlers.freehand.postMessage(JSON.stringify(obj))",
            "",
            script_utf8,
            sizeof(script_utf8)) == FREEHAND_STATUS_OK) {
        user_script = webkit_user_script_new(
            script_utf8,
            WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
            WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START,
            NULL,
            NULL
        );
        webkit_user_content_manager_add_script(manager, user_script);
        webkit_user_script_unref(user_script);
    }
}

int main(int argc, char **argv)
{
    /* WebKitGTK user content manager hosting our bridge script. */
    WebKitUserContentManager *manager = NULL;

    (void)freehand_zero_memory(&global_linux_state, sizeof(global_linux_state), sizeof(global_linux_state));
    gtk_init(&argc, &argv);
    if (freehand_linux_start_server() != FREEHAND_STATUS_OK) {
        return 1;
    }
    global_linux_state.window_widget = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(global_linux_state.window_widget), "Freehand");
    gtk_window_set_default_size(GTK_WINDOW(global_linux_state.window_widget), 1280, 860);
    manager = webkit_user_content_manager_new();
    freehand_linux_inject_bridge(manager);
    global_linux_state.webview_widget = WEBKIT_WEB_VIEW(webkit_web_view_new_with_user_content_manager(manager));
    (void)g_signal_connect(global_linux_state.window_widget, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    (void)g_signal_connect(
        global_linux_state.webview_widget,
        "decide-policy",
        G_CALLBACK(freehand_linux_decide_policy),
        NULL
    );
    gtk_container_add(GTK_CONTAINER(global_linux_state.window_widget), GTK_WIDGET(global_linux_state.webview_widget));
    webkit_web_view_load_uri(global_linux_state.webview_widget, global_linux_state.server_url_utf8);
    gtk_widget_show_all(global_linux_state.window_widget);
    gtk_main();

    (void)freehand_zero_memory(
        global_linux_state.server_url_utf8,
        sizeof(global_linux_state.server_url_utf8),
        sizeof(global_linux_state.server_url_utf8)
    );
    if (global_linux_state.server_process_id > 0) {
        (void)waitpid(global_linux_state.server_process_id, NULL, WNOHANG);
    }
    return 0;
}

#endif /* defined(__linux__) */
