/**
 * @file desktop/native/platform/windows/freehand_windows_server.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Spawns and monitors `freehand web --json` inside a Windows KILL_ON_JOB_CLOSE Job Object on a
 *   dedicated worker thread, wiping authentication URLs with volatile zeroization on stop/shutdown.
 *
 * @role        windows-pal-process-manager
 * @invariants  zero heap | zero goto | <= 55 NLOC per function | volatile token wipe
 * @connects    freehand_windows_server.h & core/freehand_bridge_protocol.h -> this
 * @depends
 *   - freehand_windows_server.h: server process state and window message constants.
 *   - freehand_bridge_protocol.h: loopback origin extraction and validation.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 Win64 UCRT; Documented Deviation D-6 for LPTHREAD_START_ROUTINE
 */

#include "freehand_windows_server.h"

#include "freehand_bridge_protocol.h"

static freehand_status_t freehand_get_parent_directory(
    const wchar_t *input_path,
    wchar_t *parent_out,
    size_t parent_capacity
)
{
    /* Length of input_path copied into parent_out. */
    size_t length = 0u;
    /* Scan offset across characters. */
    size_t scan_index = 0u;
    /* Last separator offset found. */
    size_t slash_index = 0u;
    /* True when a path separator was found. */
    bool has_slash = false;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    status = freehand_copy_wide_text(parent_out, parent_capacity, input_path);
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_measure_wide_text_length(parent_out, parent_capacity, &length);
    }
    if ((status != FREEHAND_STATUS_OK) || (length == 0u)) {
        return FREEHAND_STATUS_NOT_FOUND;
    }
    for (scan_index = 0u; scan_index < length; scan_index++) {
        if ((parent_out[scan_index] == L'\\') || (parent_out[scan_index] == L'/')) {
            slash_index = scan_index;
            has_slash = true;
        }
    }
    if (!has_slash) {
        return FREEHAND_STATUS_NOT_FOUND;
    }
    parent_out[slash_index] = L'\0';
    return FREEHAND_STATUS_OK;
}

static freehand_status_t freehand_locate_repository_source(
    const wchar_t *start_directory,
    wchar_t *source_out,
    size_t source_capacity
)
{
    /* Directory currently probed while walking ancestors. */
    wchar_t current_directory[FREEHAND_PATH_CAPACITY];
    /* Candidate `src` directory path. */
    wchar_t candidate_source[FREEHAND_PATH_CAPACITY];
    /* Candidate `src\freehand\cli.py` probe path. */
    wchar_t probe_file[FREEHAND_PATH_CAPACITY];
    /* Bounded upward walk depth (max 6 levels). */
    uint32_t level_index = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    source_out[0] = L'\0';
    status = freehand_copy_wide_text(current_directory, (size_t)FREEHAND_PATH_CAPACITY, start_directory);
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    for (level_index = 0u; level_index < 6u; level_index++) {
        status = freehand_copy_wide_text(candidate_source, (size_t)FREEHAND_PATH_CAPACITY, current_directory);
        if (status == FREEHAND_STATUS_OK) {
            status = freehand_append_wide_text(candidate_source, (size_t)FREEHAND_PATH_CAPACITY, L"\\src");
        }
        if (status == FREEHAND_STATUS_OK) {
            status = freehand_copy_wide_text(probe_file, (size_t)FREEHAND_PATH_CAPACITY, candidate_source);
        }
        if (status == FREEHAND_STATUS_OK) {
            status = freehand_append_wide_text(probe_file, (size_t)FREEHAND_PATH_CAPACITY, L"\\freehand\\cli.py");
        }
        if ((status == FREEHAND_STATUS_OK) && freehand_is_windows_file_present(probe_file)) {
            return freehand_copy_wide_text(source_out, source_capacity, candidate_source);
        }
        if (freehand_get_parent_directory(current_directory, candidate_source, (size_t)FREEHAND_PATH_CAPACITY)
                != FREEHAND_STATUS_OK) {
            break;
        }
        if (freehand_copy_wide_text(current_directory, (size_t)FREEHAND_PATH_CAPACITY, candidate_source)
                != FREEHAND_STATUS_OK) {
            break;
        }
    }
    return FREEHAND_STATUS_NOT_FOUND;
}

static freehand_status_t freehand_format_binary_command(
    const wchar_t *binary_path,
    wchar_t *command_line_out,
    size_t command_line_capacity
)
{
    /* Intermediate status code across bounded appends. */
    freehand_status_t status = freehand_copy_wide_text(command_line_out, command_line_capacity, L"\"");

    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_wide_text(command_line_out, command_line_capacity, binary_path);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_wide_text(command_line_out, command_line_capacity, L"\" web --json");
    }
    return status;
}

freehand_status_t freehand_windows_resolve_server_command(
    wchar_t *command_line_out,
    size_t command_line_capacity,
    wchar_t *repository_source_out,
    size_t repository_source_capacity
)
{
    /* Full path of the running Freehand.exe binary. */
    wchar_t executable_path[FREEHAND_PATH_CAPACITY];
    /* Directory containing Freehand.exe. */
    wchar_t executable_directory[FREEHAND_PATH_CAPACITY];
    /* Candidate bundled PyInstaller freehand.exe path. */
    wchar_t bundled_binary[FREEHAND_PATH_CAPACITY];
    /* Optional explicit override from FREEHAND_BIN environment variable. */
    wchar_t override_binary[FREEHAND_PATH_CAPACITY];
    /* Length returned by GetModuleFileNameW / GetEnvironmentVariableW. */
    DWORD path_length = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((command_line_out == NULL) || (command_line_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    command_line_out[0] = L'\0';
    if ((repository_source_out != NULL) && (repository_source_capacity > 0u)) {
        repository_source_out[0] = L'\0';
    }
    path_length = GetEnvironmentVariableW(L"FREEHAND_BIN", override_binary, (DWORD)FREEHAND_PATH_CAPACITY);
    if ((path_length > 0u) && (path_length < (DWORD)FREEHAND_PATH_CAPACITY)
            && freehand_is_windows_file_present(override_binary)) {
        return freehand_format_binary_command(override_binary, command_line_out, command_line_capacity);
    }
    path_length = GetModuleFileNameW(NULL, executable_path, (DWORD)FREEHAND_PATH_CAPACITY);
    if ((path_length == 0u) || (path_length >= (DWORD)FREEHAND_PATH_CAPACITY)) {
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    status = freehand_get_parent_directory(executable_path, executable_directory, (size_t)FREEHAND_PATH_CAPACITY);
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    status = freehand_copy_wide_text(bundled_binary, (size_t)FREEHAND_PATH_CAPACITY, executable_directory);
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_wide_text(bundled_binary, (size_t)FREEHAND_PATH_CAPACITY, L"\\freehand\\freehand.exe");
    }
    if ((status == FREEHAND_STATUS_OK) && freehand_is_windows_file_present(bundled_binary)) {
        return freehand_format_binary_command(bundled_binary, command_line_out, command_line_capacity);
    }
    if ((repository_source_out != NULL) && (repository_source_capacity > 0u)) {
        (void)freehand_locate_repository_source(executable_directory, repository_source_out, repository_source_capacity);
    }
    return freehand_copy_wide_text(command_line_out, command_line_capacity, L"py -m freehand web --json");
}

freehand_status_t freehand_windows_initialize_server(
    freehand_windows_server_t *server_state,
    HWND target_window_handle
)
{
    /* Job Object extended limit struct enabling KILL_ON_JOB_CLOSE. */
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION job_limits;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if (server_state == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_zero_memory(server_state, sizeof(*server_state), sizeof(*server_state));
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    server_state->target_window_handle = target_window_handle;
    if (InitializeCriticalSectionAndSpinCount(&server_state->state_lock, 4000u) == FALSE) {
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    server_state->is_lock_initialized = true;
    server_state->job_object_handle = CreateJobObjectW(NULL, NULL);
    if (server_state->job_object_handle == NULL) {
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    (void)freehand_zero_memory(&job_limits, sizeof(job_limits), sizeof(job_limits));
    job_limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (SetInformationJobObject(
            server_state->job_object_handle,
            JobObjectExtendedLimitInformation,
            &job_limits,
            (DWORD)sizeof(job_limits)) == FALSE) {
        (void)CloseHandle(server_state->job_object_handle);
        server_state->job_object_handle = NULL;
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    return FREEHAND_STATUS_OK;
}

static freehand_status_t freehand_read_readiness_line(
    HANDLE stdout_read_handle,
    char *line_out,
    size_t line_capacity
)
{
    /* Count of bytes appended to line_out. */
    size_t total_bytes = 0u;
    /* Bounded loop counter preventing infinite pipe reads. */
    uint32_t iteration = 0u;
    /* Byte count returned by ReadFile. */
    DWORD bytes_read = 0u;
    /* Single byte read from readiness pipe. */
    char single_byte = '\0';

    if ((stdout_read_handle == NULL) || (line_out == NULL) || (line_capacity < 2u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    line_out[0] = '\0';
    for (iteration = 0u; iteration < (uint32_t)(line_capacity - 1u); iteration++) {
        if ((ReadFile(stdout_read_handle, &single_byte, 1u, &bytes_read, NULL) == FALSE) || (bytes_read == 0u)) {
            break;
        }
        if (single_byte == '\n') {
            line_out[total_bytes] = '\0';
            return (total_bytes > 0u) ? FREEHAND_STATUS_OK : FREEHAND_STATUS_SYSTEM_ERROR;
        }
        if (single_byte != '\r') {
            line_out[total_bytes] = single_byte;
            total_bytes++;
        }
    }
    line_out[total_bytes] = '\0';
    return (total_bytes > 0u) ? FREEHAND_STATUS_OK : FREEHAND_STATUS_SYSTEM_ERROR;
}

/* Documented Deviation D-6: Win32 CreateThread mandates LPTHREAD_START_ROUTINE callback signature. */
static DWORD WINAPI freehand_monitor_server_thread(LPVOID context_pointer)
{
    /* Managed server process state. */
    freehand_windows_server_t *server_state = (freehand_windows_server_t *)context_pointer;
    /* Raw readiness JSON line from stdout. */
    char json_line[FREEHAND_URL_CAPACITY];
    /* Extracted loopback URL with 256-bit token. */
    char url_utf8[FREEHAND_URL_CAPACITY];
    /* Extracted allowed origin prefix. */
    char origin_utf8[FREEHAND_URL_CAPACITY];
    /* Snapshot of read pipe handle. */
    HANDLE read_handle = NULL;
    /* Snapshot of child process handle. */
    HANDLE process_handle = NULL;
    /* Snapshot of UI notification window handle. */
    HWND notify_window = NULL;
    /* Snapshot of restart generation number. */
    uint32_t generation = 0u;
    /* Readiness parse status. */
    freehand_status_t status = FREEHAND_STATUS_SYSTEM_ERROR;

    if (server_state == NULL) {
        return 1u;
    }
    EnterCriticalSection(&server_state->state_lock);
    read_handle = server_state->stdout_read_handle;
    process_handle = server_state->child_process_handle;
    notify_window = server_state->target_window_handle;
    generation = server_state->generation_number;
    LeaveCriticalSection(&server_state->state_lock);

    status = freehand_read_readiness_line(read_handle, json_line, sizeof(json_line));
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_extract_json_string_field(json_line, "url", url_utf8, sizeof(url_utf8));
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_extract_loopback_origin_utf8(url_utf8, origin_utf8, sizeof(origin_utf8));
    }
    (void)freehand_zero_memory(json_line, sizeof(json_line), sizeof(json_line));
    if (status == FREEHAND_STATUS_OK) {
        EnterCriticalSection(&server_state->state_lock);
        if (server_state->generation_number == generation) {
            (void)freehand_copy_text(server_state->server_url_utf8, sizeof(server_state->server_url_utf8), url_utf8);
            (void)freehand_copy_text(server_state->allowed_origin_utf8, sizeof(server_state->allowed_origin_utf8), origin_utf8);
        }
        LeaveCriticalSection(&server_state->state_lock);
        (void)freehand_zero_memory(url_utf8, sizeof(url_utf8), sizeof(url_utf8));
        if (notify_window != NULL) {
            (void)PostMessageW(notify_window, (UINT)FREEHAND_WM_SERVER_READY, (WPARAM)generation, 0);
        }
        if (process_handle != NULL) {
            (void)WaitForSingleObject(process_handle, INFINITE);
        }
        if (notify_window != NULL) {
            (void)PostMessageW(notify_window, (UINT)FREEHAND_WM_SERVER_EXITED, (WPARAM)generation, 0);
        }
        return 0u;
    }
    (void)freehand_zero_memory(url_utf8, sizeof(url_utf8), sizeof(url_utf8));
    if (notify_window != NULL) {
        (void)PostMessageW(notify_window, (UINT)FREEHAND_WM_SERVER_FAILED, (WPARAM)generation, 0);
    }
    return 1u;
}

static void freehand_stop_active_child(freehand_windows_server_t *server_state)
{
    /* Detached child process handle to terminate. */
    HANDLE process_handle = NULL;
    /* Detached stdout pipe handle to close. */
    HANDLE pipe_handle = NULL;
    /* Detached worker thread handle to join. */
    HANDLE thread_handle = NULL;

    if ((server_state == NULL) || (!server_state->is_lock_initialized)) {
        return;
    }
    EnterCriticalSection(&server_state->state_lock);
    server_state->generation_number++;
    process_handle = server_state->child_process_handle;
    server_state->child_process_handle = NULL;
    pipe_handle = server_state->stdout_read_handle;
    server_state->stdout_read_handle = NULL;
    thread_handle = server_state->monitor_thread_handle;
    server_state->monitor_thread_handle = NULL;
    (void)freehand_zero_memory(server_state->server_url_utf8, sizeof(server_state->server_url_utf8), sizeof(server_state->server_url_utf8));
    (void)freehand_zero_memory(server_state->allowed_origin_utf8, sizeof(server_state->allowed_origin_utf8), sizeof(server_state->allowed_origin_utf8));
    LeaveCriticalSection(&server_state->state_lock);

    if (process_handle != NULL) {
        (void)TerminateProcess(process_handle, 0u);
        (void)WaitForSingleObject(process_handle, 2000u);
        (void)CloseHandle(process_handle);
    }
    if (pipe_handle != NULL) {
        (void)CloseHandle(pipe_handle);
    }
    if (thread_handle != NULL) {
        (void)WaitForSingleObject(thread_handle, 2000u);
        (void)CloseHandle(thread_handle);
    }
}

static freehand_status_t freehand_spawn_server_child(
    freehand_windows_server_t *server_state,
    wchar_t *command_line,
    const wchar_t *effective_directory,
    HANDLE *process_out,
    HANDLE *read_pipe_out
)
{
    /* Inheritable pipe security attributes. */
    SECURITY_ATTRIBUTES pipe_attributes;
    /* Startup info redirecting stdout to our readiness pipe. */
    STARTUPINFOW startup_info;
    /* Process and primary thread handles from CreateProcessW. */
    PROCESS_INFORMATION process_info;
    /* Read end of stdout pipe kept in parent. */
    HANDLE stdout_read_pipe = NULL;
    /* Write end of stdout pipe inherited by child. */
    HANDLE stdout_write_pipe = NULL;

    (void)freehand_zero_memory(&pipe_attributes, sizeof(pipe_attributes), sizeof(pipe_attributes));
    pipe_attributes.nLength = (DWORD)sizeof(pipe_attributes);
    pipe_attributes.bInheritHandle = TRUE;
    if (CreatePipe(&stdout_read_pipe, &stdout_write_pipe, &pipe_attributes, 0u) == FALSE) {
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    (void)SetHandleInformation(stdout_read_pipe, HANDLE_FLAG_INHERIT, 0u);
    (void)freehand_zero_memory(&startup_info, sizeof(startup_info), sizeof(startup_info));
    (void)freehand_zero_memory(&process_info, sizeof(process_info), sizeof(process_info));
    startup_info.cb = (DWORD)sizeof(startup_info);
    startup_info.dwFlags = STARTF_USESTDHANDLES;
    startup_info.hStdOutput = stdout_write_pipe;
    if (CreateProcessW(
            NULL,
            command_line,
            NULL,
            NULL,
            TRUE,
            CREATE_NO_WINDOW | CREATE_SUSPENDED,
            NULL,
            effective_directory,
            &startup_info,
            &process_info) == FALSE) {
        (void)CloseHandle(stdout_read_pipe);
        (void)CloseHandle(stdout_write_pipe);
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    (void)CloseHandle(stdout_write_pipe);
    if (server_state->job_object_handle != NULL) {
        (void)AssignProcessToJobObject(server_state->job_object_handle, process_info.hProcess);
    }
    (void)ResumeThread(process_info.hThread);
    (void)CloseHandle(process_info.hThread);
    *process_out = process_info.hProcess;
    *read_pipe_out = stdout_read_pipe;
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_windows_start_server(
    freehand_windows_server_t *server_state,
    const wchar_t *working_directory
)
{
    /* Command line passed to CreateProcessW. */
    wchar_t command_line[FREEHAND_COMMAND_LINE_CAPACITY];
    /* Repository src directory for PYTHONPATH during source-tree runs. */
    wchar_t repository_source[FREEHAND_PATH_CAPACITY];
    /* Spawned child process handle. */
    HANDLE child_process = NULL;
    /* Parent read end of readiness pipe. */
    HANDLE stdout_read_pipe = NULL;
    /* Background monitor thread handle. */
    HANDLE worker_thread = NULL;
    /* Validated working directory pointer or NULL. */
    const wchar_t *effective_directory = NULL;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((server_state == NULL) || (!server_state->is_lock_initialized)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    freehand_stop_active_child(server_state);
    if ((working_directory != NULL) && freehand_is_windows_directory_present(working_directory)) {
        (void)freehand_copy_wide_text(server_state->working_directory, (size_t)FREEHAND_PATH_CAPACITY, working_directory);
        effective_directory = server_state->working_directory;
    }
    status = freehand_windows_resolve_server_command(
        command_line,
        (size_t)FREEHAND_COMMAND_LINE_CAPACITY,
        repository_source,
        (size_t)FREEHAND_PATH_CAPACITY
    );
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    if (repository_source[0] != L'\0') {
        (void)SetEnvironmentVariableW(L"PYTHONPATH", repository_source);
    }
    status = freehand_spawn_server_child(
        server_state,
        command_line,
        effective_directory,
        &child_process,
        &stdout_read_pipe
    );
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    EnterCriticalSection(&server_state->state_lock);
    server_state->child_process_handle = child_process;
    server_state->stdout_read_handle = stdout_read_pipe;
    LeaveCriticalSection(&server_state->state_lock);
    worker_thread = CreateThread(NULL, 0u, freehand_monitor_server_thread, server_state, 0u, NULL);
    if (worker_thread == NULL) {
        freehand_stop_active_child(server_state);
        return FREEHAND_STATUS_SYSTEM_ERROR;
    }
    EnterCriticalSection(&server_state->state_lock);
    server_state->monitor_thread_handle = worker_thread;
    LeaveCriticalSection(&server_state->state_lock);
    return FREEHAND_STATUS_OK;
}

freehand_status_t freehand_windows_restart_server(freehand_windows_server_t *server_state)
{
    /* Snapshot of last working directory across child restart. */
    wchar_t saved_directory[FREEHAND_PATH_CAPACITY];

    if (server_state == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    (void)freehand_copy_wide_text(saved_directory, (size_t)FREEHAND_PATH_CAPACITY, server_state->working_directory);
    return freehand_windows_start_server(server_state, (saved_directory[0] != L'\0') ? saved_directory : NULL);
}

freehand_status_t freehand_windows_copy_server_address(
    freehand_windows_server_t *server_state,
    char *url_out_utf8,
    size_t url_capacity,
    char *origin_out_utf8,
    size_t origin_capacity
)
{
    /* Result status copied under state_lock. */
    freehand_status_t status = FREEHAND_STATUS_NOT_FOUND;

    if ((server_state == NULL) || (!server_state->is_lock_initialized)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    EnterCriticalSection(&server_state->state_lock);
    if (server_state->server_url_utf8[0] != '\0') {
        status = FREEHAND_STATUS_OK;
        if (url_out_utf8 != NULL) {
            status = freehand_copy_text(url_out_utf8, url_capacity, server_state->server_url_utf8);
        }
        if ((status == FREEHAND_STATUS_OK) && (origin_out_utf8 != NULL)) {
            status = freehand_copy_text(origin_out_utf8, origin_capacity, server_state->allowed_origin_utf8);
        }
    }
    LeaveCriticalSection(&server_state->state_lock);
    return status;
}

void freehand_windows_shutdown_server(freehand_windows_server_t *server_state)
{
    if (server_state == NULL) {
        return;
    }
    freehand_stop_active_child(server_state);
    if (server_state->job_object_handle != NULL) {
        (void)CloseHandle(server_state->job_object_handle);
        server_state->job_object_handle = NULL;
    }
    if (server_state->is_lock_initialized) {
        DeleteCriticalSection(&server_state->state_lock);
        server_state->is_lock_initialized = false;
    }
}
