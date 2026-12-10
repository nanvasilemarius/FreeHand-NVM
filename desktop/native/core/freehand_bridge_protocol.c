/**
 * @file desktop/native/core/freehand_bridge_protocol.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Implements OS-independent loopback origin verification, `window.freehandDesktop` JSON RPC reply
 *   and menu command builders, and the cross-platform JavaScript bridge bootstrap script generator.
 *
 * @role        native-core-protocol
 * @invariants  zero OS headers | zero heap allocation | zero banned libc calls | <= 50 NLOC per function
 * @connects    freehand_bridge_protocol.h -> this -> Windows, Linux, macOS, and Android backends
 * @depends
 *   - freehand_bridge_protocol.h: public declarations and status codes.
 *   - freehand_safe_memory.h: bounded memory, text, constant-time comparison, and JSON escaping.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 freestanding-compatible core
 */

#include "freehand_bridge_protocol.h"

freehand_status_t freehand_extract_loopback_origin_utf8(
    const char *full_url_utf8,
    char *origin_out_utf8,
    size_t origin_capacity
)
{
    /* Byte length of full_url_utf8. */
    size_t url_length = 0u;
    /* Offset scanning from port start to '/' or '?'. */
    size_t scan_index = 0u;
    /* Length of the extracted scheme+host+port prefix. */
    size_t origin_length = 0u;
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((full_url_utf8 == NULL) || (origin_out_utf8 == NULL) || (origin_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    origin_out_utf8[0] = '\0';
    if (!freehand_has_text_prefix(full_url_utf8, "http://127.0.0.1:", (size_t)FREEHAND_URL_CAPACITY)) {
        return FREEHAND_STATUS_ORIGIN_REJECTED;
    }
    status = freehand_measure_text_length(full_url_utf8, (size_t)FREEHAND_URL_CAPACITY, &url_length);
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    origin_length = url_length;
    for (scan_index = 17u; scan_index < url_length; scan_index++) {
        /* Current byte inside port or path section. */
        char current_byte = full_url_utf8[scan_index];

        if ((current_byte == '/') || (current_byte == '?')) {
            origin_length = scan_index;
            break;
        }
        if ((current_byte < '0') || (current_byte > '9')) {
            return FREEHAND_STATUS_ORIGIN_REJECTED;
        }
    }
    if ((origin_length <= 17u) || ((origin_length + 1u) > origin_capacity)) {
        return FREEHAND_STATUS_ORIGIN_REJECTED;
    }
    status = freehand_copy_memory(origin_out_utf8, origin_capacity, full_url_utf8, origin_length);
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    origin_out_utf8[origin_length] = '\0';
    return FREEHAND_STATUS_OK;
}

bool freehand_is_allowed_loopback_url_utf8(
    const char *candidate_url_utf8,
    const char *allowed_origin_utf8
)
{
    /* Measured length of allowed_origin_utf8. */
    size_t origin_length = 0u;
    /* Byte immediately following allowed_origin_utf8 inside candidate_url_utf8. */
    char boundary_byte = '\0';
    /* Intermediate status code. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((candidate_url_utf8 == NULL) || (allowed_origin_utf8 == NULL)) {
        return false;
    }
    if (!freehand_has_text_prefix(candidate_url_utf8, "http://127.0.0.1:", (size_t)FREEHAND_URL_CAPACITY)) {
        return false;
    }
    status = freehand_measure_text_length(allowed_origin_utf8, (size_t)FREEHAND_URL_CAPACITY, &origin_length);
    if ((status != FREEHAND_STATUS_OK) || (origin_length <= 17u)) {
        return false;
    }
    if (!freehand_has_text_prefix(candidate_url_utf8, allowed_origin_utf8, (size_t)FREEHAND_URL_CAPACITY)) {
        return false;
    }
    boundary_byte = candidate_url_utf8[origin_length];
    return (boundary_byte == '\0') || (boundary_byte == '/') || (boundary_byte == '?');
}

freehand_status_t freehand_build_bridge_reply_json(
    const char *request_identifier,
    const char *string_value,
    bool is_null_value,
    char *response_json_out,
    size_t response_json_capacity
)
{
    /* Intermediate status code across bounded JSON appends. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((request_identifier == NULL) || (response_json_out == NULL) || (response_json_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_copy_text(response_json_out, response_json_capacity, "{\"replyId\":\"");
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_json_escaped_text(response_json_out, response_json_capacity, request_identifier);
    }
    if (status != FREEHAND_STATUS_OK) {
        return status;
    }
    if (is_null_value || (string_value == NULL)) {
        return freehand_append_text(response_json_out, response_json_capacity, "\",\"value\":null}");
    }
    status = freehand_append_text(response_json_out, response_json_capacity, "\",\"value\":\"");
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_json_escaped_text(response_json_out, response_json_capacity, string_value);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(response_json_out, response_json_capacity, "\"}");
    }
    return status;
}

freehand_status_t freehand_build_menu_command_json(
    const char *command_name,
    char *payload_json_out,
    size_t payload_json_capacity
)
{
    /* Intermediate status code across bounded JSON appends. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((command_name == NULL) || (payload_json_out == NULL) || (payload_json_capacity == 0u)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_copy_text(payload_json_out, payload_json_capacity, "{\"command\":\"");
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_json_escaped_text(payload_json_out, payload_json_capacity, command_name);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(payload_json_out, payload_json_capacity, "\"}");
    }
    return status;
}

freehand_status_t freehand_build_bridge_bootstrap_script(
    const char *platform_name,
    const char *post_message_expression,
    const char *add_listener_expression,
    char *script_out,
    size_t script_capacity
)
{
    /* Intermediate status code across script assembly. */
    freehand_status_t status = FREEHAND_STATUS_INVALID_ARGUMENT;

    if ((platform_name == NULL) || (post_message_expression == NULL)
            || (add_listener_expression == NULL) || (script_out == NULL)) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    status = freehand_copy_text(
        script_out,
        script_capacity,
        "(function(){if(window.freehandDesktop)return;const pending=new Map();const listeners=[];let nextId=1;"
        "function post(obj){"
    );
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(script_out, script_capacity, post_message_expression);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(
            script_out,
            script_capacity,
            ";}function invoke(action,extra){return new Promise((resolve)=>{const id=String(nextId++);"
            "pending.set(id,resolve);post(Object.assign({action,id},extra||{}));});}"
            "function send(action,extra){post(Object.assign({action},extra||{}));}"
            "window.__freehandReceive=function(data){if(!data||typeof data!=='object')return;"
            "if(data.replyId&&pending.has(data.replyId)){const fn=pending.get(data.replyId);"
            "pending.delete(data.replyId);fn(data.value);return;}"
            "if(data.command){for(const fn of listeners){try{fn(data.command,data.value);}catch(_){}}}};"
        );
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(script_out, script_capacity, add_listener_expression);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(script_out, script_capacity, "window.freehandDesktop={platform:'");
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(script_out, script_capacity, platform_name);
    }
    if (status == FREEHAND_STATUS_OK) {
        status = freehand_append_text(
            script_out,
            script_capacity,
            "',pickFolder:()=>invoke('pickFolder'),setShortcuts:(k)=>Promise.resolve(k||null),"
            "listFonts:()=>invoke('listFonts').then((s)=>typeof s==='string'?s.split('\\n').filter(Boolean):[]),"
            "saveAs:(n)=>invoke('saveAs',{name:String(n||'')}),restartService:()=>invoke('restartService'),"
            "checkUpdates:()=>invoke('checkUpdates'),"
            "saveUIState:(c)=>invoke('saveUIState',{changes:JSON.stringify(c||{})}),"
            "ackUIState:(c)=>invoke('ackUIState',{changes:JSON.stringify(c||{})}),"
            "lastFolder:()=>invoke('lastFolder'),"
            "rememberFolder:(f)=>send('rememberFolder',{folder:f===null?'':String(f)}),"
            "attention:()=>send('attention'),focus:()=>send('focus'),"
            "notify:(t,b,i)=>send('notify',{title:String(t||''),body:String(b||''),id:String(i||'')}),"
            "pathFor:()=>'',thumbnailFor:()=>Promise.resolve(''),"
            "onCommand:(fn)=>{if(typeof fn==='function')listeners.push(fn);}};})();"
        );
    }
    return status;
}
