# File: desktop/native/platform/android/CMakeLists.txt
# Created: 2026-12-10 | Modified: 2026-12-10
# License: MIT (FreeHand contributors)
# Summary: Android NDK CMake build for libfreehand_android_core.so (pure ISO C99 core + JNI bridge).

cmake_minimum_required(VERSION 3.20)
project(freehand_android_core LANGUAGES C)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

add_library(freehand_android_core SHARED
    ../../core/freehand_safe_memory.c
    ../../core/freehand_bridge_protocol.c
    freehand_android_jni.c
)
target_include_directories(freehand_android_core PRIVATE ../../core)
target_compile_options(freehand_android_core PRIVATE
    -std=c99 -O2 -Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion -Werror=vla
)
