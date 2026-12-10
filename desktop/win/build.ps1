# File: desktop/win/build.ps1
# Created: 2026-12-10 | Modified: 2026-12-10
# License: MIT (FreeHand contributors)
# Summary: Thin compatibility wrapper delegating Windows builds to desktop/native/build.ps1.

param(
    [switch]$Test
)

$ErrorActionPreference = "Stop"
$NativeScript = Join-Path (Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)) "native\build.ps1"
if ($Test) {
    & $NativeScript -Test
} else {
    & $NativeScript
}
exit $LASTEXITCODE
