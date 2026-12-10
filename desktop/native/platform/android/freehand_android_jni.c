/**
 * @file desktop/native/platform/android/freehand_android_jni.c
 * @created 2026-12-10
 * @modified 2026-12-10
 * @license MIT (FreeHand contributors)
 *
 * @summary
 *   Pure ISO C99 Android NDK JNI bridge exposing FreeHand's OS-independent origin validation,
 *   JSON RPC reply builder, and bridge bootstrap script generator to Android's native WebView
 *   activity (connecting to a local Termux or remote TLS 1.3 FreeHand server).
 *
 * @role        android-pal-jni
 * @invariants  zero heap allocation | zero banned libc calls | constant-time origin validation
 * @connects    core/freehand_safe_memory.h & core/freehand_bridge_protocol.h -> this -> FreehandWebViewActivity.kt
 * @depends
 *   - <jni.h>: Android NDK JNI function export ABI (compiled under __ANDROID__).
 *   - core/freehand_bridge_protocol.h & core/freehand_platform.h.
 * @verified_by desktop/native/tools/freehand_static_audit.py
 * @abi         ISO C99 Android NDK JNI (arm64-v8a / x86_64)
 */

#include "freehand_bridge_protocol.h"
#include "freehand_platform.h"
#include "freehand_safe_memory.h"

const char *freehand_platform_identifier(void)
{
    return "android";
}

freehand_platform_kind_t freehand_platform_kind(void)
{
    return FREEHAND_PLATFORM_ANDROID_WEBVIEW;
}

freehand_status_t freehand_platform_open_external_url(const char *external_url_utf8)
{
    if (external_url_utf8 == NULL) {
        return FREEHAND_STATUS_INVALID_ARGUMENT;
    }
    /* Android Intent dispatch is handled by FreehandWebViewActivity.kt after JNI origin check. */
    return FREEHAND_STATUS_OK;
}

#if defined(__ANDROID__)
#include <jni.h>

JNIEXPORT jboolean JNICALL Java_com_microsoft_freehand_FreehandNativeBridge_isAllowedOrigin(
    JNIEnv *jni_environment,
    jclass bridge_class,
    jstring candidate_url_java,
    jstring allowed_origin_java
)
{
    /* UTF-8 view of candidate_url_java. */
    const char *candidate_url = NULL;
    /* UTF-8 view of allowed_origin_java. */
    const char *allowed_origin = NULL;
    /* Validation outcome returned to Kotlin WebViewClient. */
    bool is_allowed = false;

    (void)bridge_class;
    if ((jni_environment == NULL) || (candidate_url_java == NULL) || (allowed_origin_java == NULL)) {
        return JNI_FALSE;
    }
    candidate_url = (*jni_environment)->GetStringUTFChars(jni_environment, candidate_url_java, NULL);
    allowed_origin = (*jni_environment)->GetStringUTFChars(jni_environment, allowed_origin_java, NULL);
    if ((candidate_url != NULL) && (allowed_origin != NULL)) {
        is_allowed = freehand_is_allowed_loopback_url_utf8(candidate_url, allowed_origin)
            || freehand_has_text_prefix(candidate_url, allowed_origin, (size_t)FREEHAND_URL_CAPACITY);
    }
    if (candidate_url != NULL) {
        (*jni_environment)->ReleaseStringUTFChars(jni_environment, candidate_url_java, candidate_url);
    }
    if (allowed_origin != NULL) {
        (*jni_environment)->ReleaseStringUTFChars(jni_environment, allowed_origin_java, allowed_origin);
    }
    return is_allowed ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL Java_com_microsoft_freehand_FreehandNativeBridge_buildBootstrapScript(
    JNIEnv *jni_environment,
    jclass bridge_class
)
{
    /* Static-bounded JS bootstrap buffer built by core protocol. */
    char script_utf8[FREEHAND_MESSAGE_CAPACITY];

    (void)bridge_class;
    if (jni_environment == NULL) {
        return NULL;
    }
    if (freehand_build_bridge_bootstrap_script(
            freehand_platform_identifier(),
            "window.FreehandAndroid.postMessage(JSON.stringify(obj))",
            "",
            script_utf8,
            sizeof(script_utf8)) != FREEHAND_STATUS_OK) {
        return NULL;
    }
    return (*jni_environment)->NewStringUTF(jni_environment, script_utf8);
}

#endif /* defined(__ANDROID__) */
