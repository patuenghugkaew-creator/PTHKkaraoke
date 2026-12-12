# Builds the phone app (debug APK) into app\build\outputs\apk\debug\app-debug.apk
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File build-apk.ps1 [-Release]
param([switch]$Release)
$ErrorActionPreference = 'Continue'
Set-Location $PSScriptRoot
# The Gradle JVM opens its loopback pipe in TEMP; a long or locked TEMP fails with
# "Unable to establish loopback connection", so use a short folder outside the repo.
$tmp = Join-Path (Split-Path (Split-Path (Split-Path $PSScriptRoot))) 'PTHK-Build\gtmp'
New-Item -ItemType Directory -Force $tmp | Out-Null
$env:TEMP = $tmp; $env:TMP = $tmp
$env:JAVA_TOOL_OPTIONS = "-Djdk.net.unixdomain.tmpdir=$tmp"
if (-not (Test-Path local.properties)) {
    $sdk = Join-Path $env:LOCALAPPDATA 'Android\Sdk'
    "sdk.dir=$($sdk -replace '\\','\\' -replace ':','\:')" | Set-Content -Encoding ascii local.properties
}
$task = if ($Release) { 'assembleRelease' } else { 'assembleDebug' }
& .\gradlew.bat $task --console=plain
exit $LASTEXITCODE
