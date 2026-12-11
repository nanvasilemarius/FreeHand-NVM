# File: desktop/native/CMakeLists.txt
# Created: 2026-12-10 | Modified: 2026-12-10
# License: MIT (FreeHand contributors)
# Summary: Unified cross-platform CMake build for FreeHand's modular ISO C99 native desktop shell
#          supporting Windows 11 (WebView2), Linux (WebKitGTK), and macOS (WKWebView).

cmake_minimum_required(VERSION 3.20)
project(freehand_native_desktop LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(FREEHAND_CORE_SOURCES
    core/freehand_safe_memory.c
    core/freehand_checked_math.c
    core/freehand_wire_codec.c
    core/freehand_memory_guard.c
    core/freehand_bridge_protocol.c
    core/freehand_context_budget.c
    core/freehand_usage_guard.c
    core/freehand_cache_stack.c
    core/freehand_terminal_cleaner.c
    core/freehand_offline_stack.c
    core/freehand_ssd_bridge.c
    core/freehand_vctx_bloom.c
    core/freehand_vctx_index_codec.c
    core/freehand_vctx_spider_graph.c
    core/freehand_vctx_reliable_path.c
    core/freehand_vctx_pager.c
    core/freehand_stream_loop_guard.c
    core/freehand_log_sanitizer.c
    core/freehand_resource_guard.c
    core/freehand_token_estimator.c
    core/freehand_flash_io.c
    core/freehand_c99_trace.c
    core/freehand_native_abi.c
)

set(FREEHAND_STRICT_FLAGS
    -std=c99 -O2 -Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion -Werror=vla
)

add_library(freehand_core SHARED ${FREEHAND_CORE_SOURCES})
target_include_directories(freehand_core PRIVATE core)
target_compile_definitions(freehand_core PRIVATE FREEHAND_BUILD_SHARED=1)
target_compile_options(freehand_core PRIVATE ${FREEHAND_STRICT_FLAGS})

if(WIN32)
    add_executable(Freehand WIN32
        ${FREEHAND_CORE_SOURCES}
        platform/windows/freehand_windows_encoding.c
        platform/windows/freehand_windows_server.c
        platform/windows/freehand_windows_dialogs.c
        platform/windows/freehand_windows_webview.c
        platform/windows/freehand_windows_main.c
        platform/windows/resources/freehand.rc
    )
    target_include_directories(Freehand PRIVATE core platform/windows)
    target_compile_definitions(Freehand PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00)
    target_compile_options(Freehand PRIVATE ${FREEHAND_STRICT_FLAGS})
    target_link_libraries(Freehand PRIVATE user32 gdi32 ole32 shell32 advapi32 dwmapi uuid)

    enable_testing()
    add_executable(test_freehand_native_core
        tests/test_freehand_native_core.c
        ${FREEHAND_CORE_SOURCES}
        platform/windows/freehand_windows_encoding.c
        platform/windows/freehand_windows_server.c
        platform/windows/freehand_windows_dialogs.c
        platform/windows/freehand_windows_webview.c
    )
    target_include_directories(test_freehand_native_core PRIVATE core platform/windows)
    target_compile_definitions(test_freehand_native_core PRIVATE UNICODE _UNICODE _WIN32_WINNT=0x0A00)
    target_compile_options(test_freehand_native_core PRIVATE ${FREEHAND_STRICT_FLAGS})
    target_link_libraries(test_freehand_native_core PRIVATE user32 gdi32 ole32 shell32 advapi32 dwmapi uuid)
    add_test(NAME FreehandNativeCoreTests COMMAND test_freehand_native_core)
elseif(APPLE)
    enable_language(OBJC)
    add_executable(Freehand MACOSX_BUNDLE
        ${FREEHAND_CORE_SOURCES}
        platform/macos/freehand_macos_main.m
    )
    target_include_directories(Freehand PRIVATE core)
    target_link_libraries(Freehand PRIVATE "-framework Cocoa" "-framework WebKit")
elseif(UNIX)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(GTK3 REQUIRED gtk+-3.0)
    pkg_check_modules(WEBKIT2 REQUIRED webkit2gtk-4.1)
    add_executable(Freehand
        ${FREEHAND_CORE_SOURCES}
        platform/linux/freehand_linux_main.c
    )
    target_include_directories(Freehand PRIVATE core ${GTK3_INCLUDE_DIRS} ${WEBKIT2_INCLUDE_DIRS})
    target_compile_options(Freehand PRIVATE ${FREEHAND_STRICT_FLAGS})
    target_link_libraries(Freehand PRIVATE ${GTK3_LIBRARIES} ${WEBKIT2_LIBRARIES})
endif()
