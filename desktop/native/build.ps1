# File: desktop/native/build.ps1
# Created: 2026-12-10 | Modified: 2026-12-10
# License: MIT (FreeHand contributors)
# Summary: Builds FreeHand's modular pure ISO C99 Windows 11 native shell (desktop/native/dist/Freehand.exe),
#          syncs desktop/win/dist/Freehand.exe, writes CNSA 2.0 SHA-384 digest, and runs C99 unit tests.

param(
    [switch]$Test
)

$ErrorActionPreference = "Stop"
$NativeDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$DistDir = Join-Path $NativeDir "dist"
$ObjDir = Join-Path $NativeDir "build"
$LegacyDistDir = Join-Path (Split-Path -Parent $NativeDir) "win\dist"
New-Item -ItemType Directory -Force -Path $DistDir, $ObjDir, $LegacyDistDir | Out-Null

$Gcc = (Get-Command gcc -ErrorAction Stop).Source
$Windres = (Get-Command windres -ErrorAction Stop).Source

$RcFile = Join-Path $NativeDir "platform\windows\resources\freehand.rc"
$ResObj = Join-Path $ObjDir "freehand_res.o"
& $Windres $RcFile -O coff -o $ResObj
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$StrictFlags = @(
    "-std=c99", "-O2",
    "-Wall", "-Wextra", "-Werror", "-Wpedantic", "-Wshadow", "-Wconversion", "-Werror=vla",
    "-DUNICODE", "-D_UNICODE", "-D_WIN32_WINNT=0x0A00",
    "-I$(Join-Path $NativeDir 'core')",
    "-I$(Join-Path $NativeDir 'platform\windows')"
)

$CoreSources = @(
    (Join-Path $NativeDir "core\freehand_safe_memory.c"),
    (Join-Path $NativeDir "core\freehand_checked_math.c"),
    (Join-Path $NativeDir "core\freehand_wire_codec.c"),
    (Join-Path $NativeDir "core\freehand_memory_guard.c"),
    (Join-Path $NativeDir "core\freehand_bridge_protocol.c"),
    (Join-Path $NativeDir "core\freehand_context_budget.c"),
    (Join-Path $NativeDir "core\freehand_usage_guard.c"),
    (Join-Path $NativeDir "core\freehand_cache_stack.c"),
    (Join-Path $NativeDir "core\freehand_terminal_cleaner.c"),
    (Join-Path $NativeDir "core\freehand_offline_stack.c"),
    (Join-Path $NativeDir "core\freehand_ssd_bridge.c"),
    (Join-Path $NativeDir "core\freehand_vctx_bloom.c"),
    (Join-Path $NativeDir "core\freehand_vctx_index_codec.c"),
    (Join-Path $NativeDir "core\freehand_vctx_spider_graph.c"),
    (Join-Path $NativeDir "core\freehand_vctx_reliable_path.c"),
    (Join-Path $NativeDir "core\freehand_vctx_pager.c"),
    (Join-Path $NativeDir "core\freehand_stream_loop_guard.c"),
    (Join-Path $NativeDir "core\freehand_log_sanitizer.c"),
    (Join-Path $NativeDir "core\freehand_resource_guard.c"),
    (Join-Path $NativeDir "core\freehand_token_estimator.c"),
    (Join-Path $NativeDir "core\freehand_flash_io.c"),
    (Join-Path $NativeDir "core\freehand_c99_trace.c"),
    (Join-Path $NativeDir "core\freehand_native_abi.c")
)
$SharedSources = $CoreSources + @(
    (Join-Path $NativeDir "platform\windows\freehand_windows_encoding.c"),
    (Join-Path $NativeDir "platform\windows\freehand_windows_server.c"),
    (Join-Path $NativeDir "platform\windows\freehand_windows_dialogs.c"),
    (Join-Path $NativeDir "platform\windows\freehand_windows_webview.c")
)
$MainSource = Join-Path $NativeDir "platform\windows\freehand_windows_main.c"
$Libs = @("-luser32", "-lgdi32", "-lole32", "-lshell32", "-ladvapi32", "-ldwmapi", "-luuid")
$OutExe = Join-Path $DistDir "Freehand.exe"
$OutDll = Join-Path $DistDir "freehand_core.dll"
$StageExe = Join-Path $ObjDir "Freehand.stage.exe"
$StageDll = Join-Path $ObjDir "freehand_core.stage.dll"

function Install-LockedSafe([string]$Source, [string]$Dest) {
    try {
        Copy-Item -Force $Source $Dest -ErrorAction Stop
    } catch {
        $Old = "$Dest.old"
        if (Test-Path $Old) { Remove-Item -Force $Old -ErrorAction SilentlyContinue }
        try {
            Move-Item -Force $Dest $Old -ErrorAction Stop
            Copy-Item -Force $Source $Dest -ErrorAction Stop
            Write-Host "Hot-swapped in-use binary: $Dest (previous copy moved to .old)"
        } catch {
            Write-Warning "Skipped locked binary copy $Dest (still in use): $_"
        }
    }
}

& $Gcc @StrictFlags -DFREEHAND_BUILD_SHARED=1 -shared @CoreSources -o $StageDll
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $Gcc @StrictFlags -municode -mwindows @SharedSources $MainSource $ResObj -o $StageExe @Libs
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Install-LockedSafe $StageDll $OutDll
Install-LockedSafe $StageExe $OutExe
Install-LockedSafe $StageDll (Join-Path $LegacyDistDir "freehand_core.dll")
Install-LockedSafe $StageExe (Join-Path $LegacyDistDir "Freehand.exe")
$Hash = (Get-FileHash -Algorithm SHA384 -Path $OutExe).Hash.ToLowerInvariant()
$DllHash = (Get-FileHash -Algorithm SHA384 -Path $OutDll).Hash.ToLowerInvariant()
@("$Hash  Freehand.exe", "$DllHash  freehand_core.dll") | Set-Content -Encoding ascii (Join-Path $DistDir "SHA384SUMS-windows.txt")
$Hash256 = (Get-FileHash -Algorithm SHA256 -Path $OutExe).Hash.ToLowerInvariant()
$DllHash256 = (Get-FileHash -Algorithm SHA256 -Path $OutDll).Hash.ToLowerInvariant()
@("$Hash256  Freehand.exe", "$DllHash256  freehand_core.dll") | Set-Content -Encoding ascii (Join-Path $DistDir "SHA256SUMS-windows.txt")
$SizeKB = [math]::Round((Get-Item $OutExe).Length / 1024.0, 1)
$DllKB = [math]::Round((Get-Item $OutDll).Length / 1024.0, 1)
Write-Host "Built $OutExe ($SizeKB KB) + $OutDll ($DllKB KB) | SHA-384: $($Hash.Substring(0, 24))..."

if ($Test) {
    $TestSrc = Join-Path $NativeDir "tests\test_freehand_native_core.c"
    $TestExe = Join-Path $ObjDir "test_freehand_native_core.exe"
    & $Gcc @StrictFlags @SharedSources $TestSrc -o $TestExe @Libs
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
    & $TestExe
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}
