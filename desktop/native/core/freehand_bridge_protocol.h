/**
 * @file desktop/native/core/freehand_bridge_protocol.h
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   OS-independent ISO C99 protocol layer shared across Windows, Linux, macOS, and Android:
 *   loopback origin extraction and validation, `window.freehandDesktop` RPC JSON response building,
 *   menu command JSON formatting, and the canonical cross-platform bridge bootstrap script.
 *
 * @role        native-core-protocol
 * @invariants  zero OS headers | zero heap allocation | constant-time origin verification
 * @connects    freehand_safe_memory.h -> this -> all platform webview backends
 * @depends
 *   - freehand_safe_memory.h: status codes, bounded text, JSON escaping, constant-time comparison.
 * @verified_by desktop/native/tests/test_freehand_native_core.c
 * @abi         ISO C99 freestanding-compatible core
 */

#ifndef FREEHAND_NATIVE_CORE_BRIDGE_PROTOCOL_H
#define FREEHAND_NATIVE_CORE_BRIDGE_PROTOCOL_H

#include "freehand_safe_memory.h"

/**
 * Extracts `http://127.0.0.1:<port>` origin prefix from a full loopback server URL.
 */
freehand_status_t freehand_extract_loopback_origin_utf8(
    const char *full_url_utf8,
    char *origin_out_utf8,
    size_t origin_capacity
);

/**
 * Returns true when candidate_url_utf8 strictly matches allowed_origin_utf8 at an origin boundary.
 */
bool freehand_is_allowed_loopback_url_utf8(
    const char *candidate_url_utf8,
    const char *allowed_origin_utf8
);

/**
 * Builds a JSON RPC reply `{"replyId":"<id>","value":<string|null>}` for `window.freehandDesktop`.
 */
freehand_status_t freehand_build_bridge_reply_json(
    const char *request_identifier,
    const char *string_value,
    bool is_null_value,
    char *response_json_out,
    size_t response_json_capacity
);

/**
 * Builds a JSON menu command payload `{"command":"<name>"}` for `window.freehandDesktop.onCommand`.
 */
freehand_status_t freehand_build_menu_command_json(
    const char *command_name,
    char *payload_json_out,
    size_t payload_json_capacity
);

/**
 * Builds the platform-aware `window.freehandDesktop` JavaScript bridge bootstrap script.
 */
freehand_status_t freehand_build_bridge_bootstrap_script(
    const char *platform_name,
    const char *post_message_expression,
    const char *add_listener_expression,
    char *script_out,
    size_t script_capacity
);

#endif /* FREEHAND_NATIVE_CORE_BRIDGE_PROTOCOL_H */
